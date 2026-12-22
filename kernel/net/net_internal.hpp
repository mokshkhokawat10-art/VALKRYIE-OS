#pragma once

// The network stack's internals (ROADMAP 12, include/net/net.hpp), shared by
// kernel/net/*.cpp only.
//
// Locking: everything below is touched with interrupts off (Guard), the one
// lock of a one-CPU kernel. Functions marked "Locked" expect the caller to hold
// it; none of them waits. A thread that must wait (a socket call) sleeps on a
// wait queue with sched::wait_for(), which takes interrupts off as its
// precondition, and looks again when woken.
//
// Packets: a fixed pool of kPoolSize buffers of kPacketBytes from the heap.
// Received frames are copied into one by the net thread; a packet being sent is
// built from kHeadroom on, each layer prepending its header (push()). A function
// that takes a Packet* "consumes" it: it frees it, queues it or sends it.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "drivers/net_device.hpp"
#include "lib/span.hpp"
#include "net/net.hpp"
#include "net/wire.hpp"
#include "process/scheduler.hpp"

namespace valk::net {

namespace internal {

using Guard = arch::InterruptGuard;

inline constexpr size_t kPacketBytes = 2048;
inline constexpr size_t kHeadroom = 64;  // Ethernet, IPv4 and TCP with MSS: 58
inline constexpr size_t kPoolSize = 192;
inline constexpr size_t kMaxInterfaces = 5;  // lo and four Ethernet interfaces
inline constexpr size_t kLoopback = 0;

struct Packet {
    uint8_t m_data[kPacketBytes];
    size_t m_start = 0;
    size_t m_size = 0;
    Packet* m_next = nullptr;
    // A datagram waiting in a socket's queue: where it came from.
    uint32_t m_from_address = 0;
    uint16_t m_from_port = 0;
    uint8_t m_ttl = 0;
    uint64_t m_time_us = 0;

    [[nodiscard]] uint8_t* bytes() { return m_data + m_start; }
    [[nodiscard]] const uint8_t* bytes() const { return m_data + m_start; }
    [[nodiscard]] size_t tailroom() const { return kPacketBytes - m_start - m_size; }
    // Room for `n` header bytes in front: false if the headroom is gone.
    [[nodiscard]] bool push(size_t n) {
        if (m_start < n) {
            return false;
        }
        m_start -= n;
        m_size += n;
        return true;
    }
    // Drops `n` bytes from the front. Precondition: n <= m_size.
    void pull(size_t n) {
        m_start += n;
        m_size -= n;
    }
    // Keeps the first `n` bytes (an IPv4 total length shorter than the frame).
    void trim(size_t n) {
        if (n < m_size) {
            m_size = n;
        }
    }
    void prepare_output() {
        m_start = kHeadroom;
        m_size = 0;
        m_next = nullptr;
    }
};

struct PacketQueue {
    Packet* m_head = nullptr;
    Packet* m_tail = nullptr;
    uint32_t m_count = 0;

    void push(Packet* p) {
        p->m_next = nullptr;
        if (m_tail != nullptr) {
            m_tail->m_next = p;
        } else {
            m_head = p;
        }
        m_tail = p;
        ++m_count;
    }
    [[nodiscard]] Packet* pop() {
        Packet* p = m_head;
        if (p != nullptr) {
            m_head = p->m_next;
            if (m_head == nullptr) {
                m_tail = nullptr;
            }
            p->m_next = nullptr;
            --m_count;
        }
        return p;
    }
};

// Locked. nullptr when the pool is empty (counted).
[[nodiscard]] Packet* packet_alloc();
void packet_free(Packet* p);
void free_queue(PacketQueue& queue);

struct Interface {
    bool m_used = false;
    bool m_loopback = false;
    bool m_present = false;  // its device is registered
    bool m_up = true;
    drivers::net::NetDevice* m_device = nullptr;
    drivers::net::NetDevice* m_last_device = nullptr;  // for the same name after a detach
    char m_name[kMaxInterfaceName + 1] = {};
    uint8_t m_mac[wire::kMacBytes] = {};
    uint32_t m_address = 0;
    uint32_t m_netmask = 0;
    uint32_t m_gateway = 0;
    uint32_t m_dns = 0;
    Method m_method = Method::kNone;
    bool m_link = false;  // as last seen
    // DHCP (dhcp.cpp).
    DhcpState m_dhcp = DhcpState::kOff;
    uint32_t m_dhcp_xid = 0;
    uint32_t m_dhcp_server = 0;
    uint32_t m_dhcp_offer = 0;
    uint32_t m_dhcp_tries = 0;
    uint64_t m_dhcp_next_ms = 0;
    uint32_t m_lease_s = 0;
    uint64_t m_lease_start_ms = 0;
    // The stack's counters.
    uint64_t m_rx_packets = 0;
    uint64_t m_tx_packets = 0;
    uint64_t m_rx_bytes = 0;
    uint64_t m_tx_bytes = 0;
    uint64_t m_rx_dropped = 0;
    uint64_t m_tx_dropped = 0;

    [[nodiscard]] bool usable() const { return m_used && m_up && (m_loopback || m_present); }
    [[nodiscard]] bool configured() const { return usable() && m_address != 0; }
};

extern Interface interfaces[kMaxInterfaces];
extern Stats counters;
extern Config boot_config;

[[nodiscard]] uint64_t now_ms();
// Wakes the net thread. Any context.
void wake();
// A log line from the net thread, printed once the lock is released (Locked).
void note(lib::StringView text);

// ---- Ethernet (core.cpp) -------------------------------------------------------------------

inline constexpr uint8_t kBroadcastMac[wire::kMacBytes] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Locked. Prepends the Ethernet header, pads to 60 bytes, transmits; consumes p.
void eth_output(Interface& iface, const uint8_t (&destination)[wire::kMacBytes], uint16_t type,
                Packet* p);
// Locked. Hands an IPv4 packet to the loopback interface's queue; consumes p.
void loopback_output(Packet* p);

// ---- ARP (arp.cpp) ---------------------------------------------------------------------------

void arp_input(Interface& iface, Packet* p);
// Locked. Sends the IPv4 packet `p` to `next_hop` on `iface`: at once if its
// address is known, else after an ARP request (queued, up to 4 per address).
void arp_send(Interface& iface, uint32_t next_hop, Packet* p);
void arp_announce(Interface& iface);
void arp_tick(uint64_t now);
void arp_forget(const Interface& iface);

// ---- IPv4 and ICMP (ip.cpp) ------------------------------------------------------------------

void ip_input(Interface& iface, Packet* p);
// Locked. Prepends the IPv4 header to `p` (its payload: the transport header
// and data) and sends it; consumes p. `source` 0: the outgoing interface's.
[[nodiscard]] Status ip_output(Packet* p, uint32_t source, uint32_t destination,
                               uint8_t protocol, uint8_t ttl = wire::kDefaultTtl);
// The interface and next hop for `destination`: false without a route.
[[nodiscard]] bool route(uint32_t destination, Interface*& out, uint32_t& next_hop);
// The source address for packets to `destination`, 0 without a route.
[[nodiscard]] uint32_t source_for(uint32_t destination);
[[nodiscard]] bool is_local_address(uint32_t address);
void icmp_input(Interface& iface, const wire::Ipv4Header& ip, Packet* p);
// An ICMP destination-unreachable (port) for the packet whose IPv4 header and
// first bytes are at `original`.
void icmp_port_unreachable(const wire::Ipv4Header& ip, const uint8_t* original, size_t size);
[[nodiscard]] uint16_t next_ip_id();

// ---- UDP (udp.cpp) ---------------------------------------------------------------------------

void udp_input(Interface& iface, const wire::Ipv4Header& ip, Packet* p);
// Locked. `p` holds the payload; consumes it.
[[nodiscard]] Status udp_output(Packet* p, uint32_t source, uint16_t source_port,
                                uint32_t destination, uint16_t destination_port);

// ---- DHCP (dhcp.cpp) -------------------------------------------------------------------------

inline constexpr uint16_t kDhcpClientPort = 68;
inline constexpr uint16_t kDhcpServerPort = 67;

void dhcp_start(Interface& iface);
void dhcp_stop(Interface& iface);
// A UDP datagram to port 68 (`payload`, its length): the DHCP client's.
void dhcp_input(Interface& iface, const uint8_t* payload, size_t size);
void dhcp_tick(uint64_t now);

// ---- Sockets and TCP (socket.cpp, tcp.cpp) ----------------------------------------------------

// A byte ring in heap memory: the TCP send and receive buffers.
struct ByteRing {
    uint8_t* m_data = nullptr;
    uint32_t m_capacity = 0;
    uint32_t m_head = 0;
    uint32_t m_size = 0;

    [[nodiscard]] uint32_t room() const { return m_capacity - m_size; }
    // Appends from `source` at `offset`: the bytes taken (0 if the source failed).
    uint32_t append(Source& source, size_t offset, uint32_t count);
    uint32_t append(const uint8_t* data, uint32_t count);
    // Copies `count` bytes from `offset` (offset + count <= m_size).
    void peek(uint32_t offset, uint8_t* out, uint32_t count) const;
    bool peek_into(uint32_t offset, Sink& sink, size_t sink_offset, uint32_t count) const;
    void drop(uint32_t count);
};

inline constexpr uint32_t kTcpBufferBytes = 16 * 1024;
inline constexpr uint16_t kTcpMss = static_cast<uint16_t>(wire::kMtu - wire::kIpv4Header -
                                                          wire::kTcpHeader);  // 1460

struct Tcb {
    TcpState m_state = TcpState::kClosed;
    uint32_t m_iss = 0;
    uint32_t m_snd_una = 0;
    uint32_t m_snd_nxt = 0;
    uint32_t m_snd_max = 0;  // the highest m_snd_nxt so far: a timeout moves that back
    uint32_t m_snd_wnd = 0;
    uint32_t m_snd_wl1 = 0;
    uint32_t m_snd_wl2 = 0;
    uint32_t m_buf_seq = 0;  // the sequence number of m_send's first byte
    uint16_t m_mss = 536;    // the most data per segment we send
    uint32_t m_cwnd = 0;
    uint32_t m_irs = 0;
    uint32_t m_rcv_nxt = 0;
    uint32_t m_advertised = 0;  // the window last advertised
    bool m_close_queued = false;  // FIN once the queued data is out
    bool m_fin_sent = false;
    uint32_t m_fin_seq = 0;
    bool m_peer_fin = false;
    uint64_t m_rto_ms = 1000;
    uint64_t m_retransmit_at = 0;  // 0: no timer
    uint32_t m_retries = 0;
    uint64_t m_deadline = 0;  // TIME_WAIT and FIN_WAIT_2 end
    bool m_timing = false;    // an RTT sample is running (Karn: never on a retransmission)
    uint32_t m_timed_seq = 0;
    uint64_t m_timed_at_us = 0;
    uint64_t m_srtt_us = 0;
    uint64_t m_rttvar_us = 0;
    uint64_t m_retransmits = 0;
    ByteRing m_send;
    ByteRing m_receive;
};

struct Socket {
    bool m_used = false;
    SocketType m_type = SocketType::kUdp;
    SocketId m_id = kNoSocket;
    uint32_t m_owner = 0;
    uint32_t m_generation = 0;
    uint16_t m_local_port = 0;
    uint32_t m_local_address = 0;  // 0: any
    Endpoint m_remote;
    bool m_connected = false;
    PacketQueue m_queue;  // UDP datagrams, ICMP echo replies
    sched::WaitQueue m_waiters;
    Status m_error = Status::kOk;  // TCP: why the connection ended
    bool m_orphan = false;         // closed by its owner; TCP finishing
    bool m_listening = false;
    uint32_t m_backlog = 0;
    SocketId m_listener = kNoSocket;  // a passive open not accepted yet
    bool m_acceptable = false;        // ... and established
    Tcb m_tcb;
};

inline constexpr uint32_t kMaxDatagramQueue = 32;

extern Socket sockets[kMaxSockets];

// Locked.
[[nodiscard]] Socket* find_socket(SocketId id);
[[nodiscard]] Socket* socket_alloc(SocketType type, uint32_t owner);
void socket_release(Socket& s);
void socket_wake(Socket& s);
[[nodiscard]] uint16_t ephemeral_port(SocketType type);
[[nodiscard]] Socket* find_datagram_socket(SocketType type, uint16_t port,
                                           uint32_t local_address, uint32_t remote_address,
                                           uint16_t remote_port);

// tcp.cpp, Locked.
void tcp_input(Interface& iface, const wire::Ipv4Header& ip, Packet* p);
void tcp_tick(uint64_t now);
[[nodiscard]] Status tcp_connect(Socket& s, Endpoint to);
[[nodiscard]] Status tcp_listen_child_accept_ready(Socket& listener, Socket*& out);
// The app took bytes out of the receive buffer: a window update if it grew.
void tcp_after_read(Socket& s);
// Data appended to the send buffer, or the window opened: sends what it can.
void tcp_output(Socket& s);
// The owner closed it: FIN after the data, or at once for a socket that never
// connected. May release the socket.
void tcp_close(Socket& s);
// Ends the connection at once (RST if it was synchronized).
void tcp_abort(Socket& s, Status reason);

}  // namespace internal
}  // namespace valk::net
