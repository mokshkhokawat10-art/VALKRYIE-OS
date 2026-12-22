// IPv4 and ICMP (ROADMAP 12.5, 12.6; RFC 791, 792): receiving (every header
// checked: version, lengths, checksum), routing, sending, and ICMP's echo and
// destination-unreachable messages.
//
// - Routing: 127.0.0.0/8 and the interfaces' own addresses go to the loopback
//   interface; an address inside an interface's subnet goes there directly; any
//   other to the first configured interface's gateway (the default route). No
//   routing table beyond that, no forwarding between interfaces.
// - Fragments: never made (every packet goes out with DF set and must fit the
//   1500-byte MTU: kTooLarge otherwise) and never reassembled: a received
//   fragment is dropped and counted.
// - IPv4 options of received packets are skipped; none are sent.

#include <stddef.h>
#include <stdint.h>

#include "lib/bytes.hpp"
#include "net/net.hpp"
#include "net/wire.hpp"
#include "net_internal.hpp"

namespace valk::net {

namespace {

using namespace internal;

constinit uint16_t ip_id = 1;

constexpr uint32_t kLoopbackNet = 0x7F00'0000u;
constexpr uint32_t kLoopbackMask = 0xFF00'0000u;

[[nodiscard]] bool subnet_broadcast(const Interface& iface, uint32_t address) {
    return iface.m_netmask != 0 && iface.m_netmask != wire::kBroadcast &&
           address == (iface.m_address | ~iface.m_netmask);
}

[[nodiscard]] Interface* first_ethernet(bool need_address) {
    for (size_t i = 1; i < kMaxInterfaces; ++i) {
        Interface& iface = interfaces[i];
        if (iface.usable() && (!need_address || iface.m_address != 0)) {
            return &iface;
        }
    }
    return nullptr;
}

void deliver_echo_reply(const wire::Ipv4Header& ip, Packet* p) {
    const uint16_t identifier = wire::load16(p->bytes() + 4);
    Socket* s = find_datagram_socket(SocketType::kIcmp, identifier, 0, ip.m_source, 0);
    if (s == nullptr || s->m_queue.m_count >= kMaxDatagramQueue) {
        packet_free(p);
        return;
    }
    p->m_from_address = ip.m_source;
    p->m_from_port = 0;
    p->m_ttl = ip.m_ttl;
    p->m_time_us = time_us();
    s->m_queue.push(p);
    socket_wake(*s);
}

// An ICMP error about a datagram we sent: the UDP socket it came from, if it is
// connected to that destination, learns that nothing listens there.
void deliver_unreachable(Packet* p) {
    const uint8_t* m = p->bytes();
    wire::Ipv4Header inner;
    const size_t rest = p->m_size - wire::kIcmpHeader;
    if (m[1] == wire::kIcmpCodePortUnreachable && rest >= wire::kIpv4Header &&
        (m[wire::kIcmpHeader] >> 4) == 4) {
        const uint8_t* o = m + wire::kIcmpHeader;
        const size_t header = size_t{o[0] & 0x0Fu} * 4;
        if (header >= wire::kIpv4Header && rest >= header + 4 && o[9] == wire::kProtocolUdp) {
            inner.m_destination = wire::load32(o + 16);
            const uint16_t source_port = wire::load16(o + header);
            const uint16_t destination_port = wire::load16(o + header + 2);
            Socket* s = find_datagram_socket(SocketType::kUdp, source_port, 0,
                                             inner.m_destination, destination_port);
            if (s != nullptr && s->m_connected) {
                s->m_error = Status::kRefused;
                socket_wake(*s);
            }
        }
    }
    packet_free(p);
}

}  // namespace

namespace internal {

uint16_t next_ip_id() {
    return ip_id++;
}

bool is_local_address(uint32_t address) {
    if ((address & kLoopbackMask) == kLoopbackNet) {
        return true;
    }
    for (const Interface& iface : interfaces) {
        if (iface.configured() && iface.m_address == address) {
            return true;
        }
    }
    return false;
}

bool route(uint32_t destination, Interface*& out, uint32_t& next_hop) {
    if (is_local_address(destination)) {
        out = &interfaces[kLoopback];
        next_hop = destination;
        return true;
    }
    if (destination == wire::kBroadcast) {
        out = first_ethernet(true);
        next_hop = destination;
        return out != nullptr;
    }
    for (size_t i = 1; i < kMaxInterfaces; ++i) {
        Interface& iface = interfaces[i];
        if (iface.configured() && iface.m_netmask != 0 &&
            ((destination ^ iface.m_address) & iface.m_netmask) == 0) {
            out = &iface;
            next_hop = destination;
            return true;
        }
    }
    for (size_t i = 1; i < kMaxInterfaces; ++i) {
        Interface& iface = interfaces[i];
        if (iface.configured() && iface.m_gateway != 0) {
            out = &iface;
            next_hop = iface.m_gateway;
            return true;
        }
    }
    return false;
}

uint32_t source_for(uint32_t destination) {
    Interface* iface = nullptr;
    uint32_t hop = 0;
    if (!route(destination, iface, hop)) {
        return 0;
    }
    if (iface->m_loopback) {
        return (destination & kLoopbackMask) == kLoopbackNet ? iface->m_address : destination;
    }
    return iface->m_address;
}

Status ip_output(Packet* p, uint32_t source, uint32_t destination, uint8_t protocol,
                 uint8_t ttl) {
    Interface* iface = nullptr;
    uint32_t hop = 0;
    if (!route(destination, iface, hop)) {
        ++counters.m_ip_no_route;
        packet_free(p);
        return Status::kUnreachable;
    }
    if (p->m_size + wire::kIpv4Header > wire::kMtu) {
        packet_free(p);
        return Status::kTooLarge;
    }
    if (!p->push(wire::kIpv4Header)) {
        packet_free(p);
        return Status::kNoBuffers;
    }
    wire::Ipv4Header h;
    h.m_total_length = static_cast<uint16_t>(p->m_size);
    h.m_id = next_ip_id();
    h.m_flags_fragment = wire::kFlagDontFragment;
    h.m_ttl = ttl;
    h.m_protocol = protocol;
    h.m_source = source != 0 ? source : source_for(destination);
    h.m_destination = destination;
    wire::build_ipv4(p->bytes(), h);
    ++counters.m_ip_out;
    if (iface->m_loopback) {
        loopback_output(p);
    } else {
        arp_send(*iface, hop, p);
    }
    return Status::kOk;
}

void ip_input(Interface& iface, Packet* p) {
    ++counters.m_ip_in;
    wire::Ipv4Header h;
    if (wire::parse_ipv4(p->bytes(), p->m_size, h) != wire::Ipv4Check::kOk) {
        ++counters.m_ip_bad;
        packet_free(p);
        return;
    }
    p->trim(h.m_total_length);  // an Ethernet frame's padding goes
    if (h.fragment()) {
        ++counters.m_ip_fragments;
        packet_free(p);
        return;
    }
    // Ours: to this interface's address, a broadcast, anything on lo; and,
    // before DHCP has given an address, UDP to the DHCP client.
    const bool ours = iface.m_loopback ? is_local_address(h.m_destination)
                      : iface.m_address == 0
                          ? h.m_protocol == wire::kProtocolUdp
                          : h.m_destination == iface.m_address ||
                                h.m_destination == wire::kBroadcast ||
                                subnet_broadcast(iface, h.m_destination);
    if (!ours) {
        ++counters.m_ip_not_ours;
        packet_free(p);
        return;
    }
    p->pull(h.m_header_bytes);
    switch (h.m_protocol) {
    case wire::kProtocolIcmp:
        icmp_input(iface, h, p);
        return;
    case wire::kProtocolUdp:
        udp_input(iface, h, p);
        return;
    case wire::kProtocolTcp:
        tcp_input(iface, h, p);
        return;
    default:
        ++counters.m_ip_unknown_protocol;
        packet_free(p);
        return;
    }
}

void icmp_input(Interface& iface, const wire::Ipv4Header& ip, Packet* p) {
    static_cast<void>(iface);
    ++counters.m_icmp_in;
    if (p->m_size < wire::kIcmpHeader || wire::finish(wire::sum(p->bytes(), p->m_size)) != 0) {
        ++counters.m_ip_bad;
        packet_free(p);
        return;
    }
    uint8_t* m = p->bytes();
    switch (m[0]) {
    case wire::kIcmpEchoRequest: {
        if (ip.m_destination == wire::kBroadcast || !is_local_address(ip.m_destination)) {
            packet_free(p);  // no answers to broadcast pings
            return;
        }
        // The same message back, as a reply: the identifier, sequence and data
        // stay; the packet's own buffer carries it.
        m[0] = wire::kIcmpEchoReply;
        m[1] = 0;
        wire::store16(m + 2, 0);
        wire::store16(m + 2, wire::finish(wire::sum(m, p->m_size)));
        ++counters.m_icmp_echo_answered;
        ++counters.m_icmp_out;
        static_cast<void>(ip_output(p, ip.m_destination, ip.m_source, wire::kProtocolIcmp));
        return;
    }
    case wire::kIcmpEchoReply:
        deliver_echo_reply(ip, p);
        return;
    case wire::kIcmpUnreachable:
        deliver_unreachable(p);
        return;
    default:
        packet_free(p);
        return;
    }
}

void icmp_port_unreachable(const wire::Ipv4Header& ip, const uint8_t* original, size_t size) {
    if (ip.m_source == 0 || ip.m_destination == wire::kBroadcast ||
        !is_local_address(ip.m_destination)) {
        return;
    }
    Packet* q = packet_alloc();
    if (q == nullptr) {
        return;
    }
    q->prepare_output();
    const size_t quoted = size < size_t{ip.m_header_bytes} + 8 ? size : size_t{ip.m_header_bytes} + 8;
    uint8_t* m = q->bytes();
    memset(m, 0, wire::kIcmpHeader);
    m[0] = wire::kIcmpUnreachable;
    m[1] = wire::kIcmpCodePortUnreachable;
    memcpy(m + wire::kIcmpHeader, original, quoted);
    q->m_size = wire::kIcmpHeader + quoted;
    wire::store16(m + 2, wire::finish(wire::sum(m, q->m_size)));
    ++counters.m_icmp_out;
    static_cast<void>(ip_output(q, ip.m_destination, ip.m_source, wire::kProtocolIcmp));
}

}  // namespace internal

}  // namespace valk::net
