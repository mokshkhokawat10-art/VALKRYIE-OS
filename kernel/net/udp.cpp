// UDP (ROADMAP 12.7, RFC 768): datagrams to and from sockets. The checksum is
// always sent, and checked on every datagram that carries one (0: none, which
// IPv4 allows). A datagram for a port no socket has is answered with ICMP port
// unreachable; one for a socket whose queue is full is dropped and counted.
// Port 68 goes to the DHCP client (dhcp.cpp).

#include <stddef.h>
#include <stdint.h>

#include "net/net.hpp"
#include "net/wire.hpp"
#include "net_internal.hpp"

namespace valk::net::internal {

void udp_input(Interface& iface, const wire::Ipv4Header& ip, Packet* p) {
    ++counters.m_udp_in;
    if (p->m_size < wire::kUdpHeader) {
        ++counters.m_udp_bad;
        packet_free(p);
        return;
    }
    const uint8_t* u = p->bytes();
    const uint16_t source_port = wire::load16(u);
    const uint16_t destination_port = wire::load16(u + 2);
    const uint16_t length = wire::load16(u + 4);
    const uint16_t checksum = wire::load16(u + 6);
    if (length < wire::kUdpHeader || length > p->m_size) {
        ++counters.m_udp_bad;
        packet_free(p);
        return;
    }
    p->trim(length);
    if (checksum != 0) {
        const uint32_t pseudo =
            wire::pseudo_sum(ip.m_source, ip.m_destination, wire::kProtocolUdp, length);
        if (wire::finish(wire::sum(u, length, pseudo)) != 0) {
            ++counters.m_udp_bad;
            packet_free(p);
            return;
        }
    }
    if (destination_port == kDhcpClientPort && !iface.m_loopback) {
        dhcp_input(iface, u + wire::kUdpHeader, length - wire::kUdpHeader);
        packet_free(p);
        return;
    }
    Socket* s = find_datagram_socket(SocketType::kUdp, destination_port, ip.m_destination,
                                     ip.m_source, source_port);
    if (s == nullptr) {
        ++counters.m_udp_no_port;
        // The original IPv4 header lies just before the UDP header.
        icmp_port_unreachable(ip, u - ip.m_header_bytes, size_t{ip.m_header_bytes} + length);
        packet_free(p);
        return;
    }
    if (s->m_queue.m_count >= kMaxDatagramQueue) {
        ++counters.m_udp_queue_full;
        packet_free(p);
        return;
    }
    p->pull(wire::kUdpHeader);
    p->m_from_address = ip.m_source;
    p->m_from_port = source_port;
    p->m_ttl = ip.m_ttl;
    p->m_time_us = time_us();
    s->m_queue.push(p);
    socket_wake(*s);
}

Status udp_output(Packet* p, uint32_t source, uint16_t source_port, uint32_t destination,
                  uint16_t destination_port) {
    if (p->m_size > kMaxDatagram) {
        packet_free(p);
        return Status::kTooLarge;
    }
    if (source == 0) {
        source = source_for(destination);
    }
    if (source == 0) {
        ++counters.m_ip_no_route;
        packet_free(p);
        return Status::kUnreachable;
    }
    if (!p->push(wire::kUdpHeader)) {
        packet_free(p);
        return Status::kNoBuffers;
    }
    uint8_t* u = p->bytes();
    const auto length = static_cast<uint16_t>(p->m_size);
    wire::store16(u, source_port);
    wire::store16(u + 2, destination_port);
    wire::store16(u + 4, length);
    wire::store16(u + 6, 0);
    const uint32_t pseudo = wire::pseudo_sum(source, destination, wire::kProtocolUdp, length);
    uint16_t checksum = wire::finish(wire::sum(u, length, pseudo));
    wire::store16(u + 6, checksum == 0 ? 0xFFFF : checksum);  // 0 would mean "none"
    ++counters.m_udp_out;
    return ip_output(p, source, destination, wire::kProtocolUdp);
}

}  // namespace valk::net::internal
