#pragma once

// The network stack (ROADMAP 12.1-12.10, ARCHITECTURE.md §7): interfaces over
// the NIC drivers (drivers/net_device.hpp), ARP, IPv4 with routing, ICMP, UDP,
// TCP, a DHCP client, a DNS stub resolver and sockets. Core layer
// (kernel/net/): the services (sys/net.hpp) and the system calls use it; the
// drivers reach it only through PciDevice::add_netif().
//
// - One thread, "net", receives frames, runs the protocols' timers (ARP retries,
//   TCP retransmission, DHCP) and answers ARP and ICMP echo. A NIC's interrupt
//   only wakes it.
// - The stack's state is guarded with interrupts off (one CPU): every change is
//   short and never waits. Callers that wait (connect, receive, a DNS answer)
//   sleep on their socket's wait queue outside that state.
// - Packets live in a fixed pool of 2 KiB buffers. A frame larger than the MTU
//   is never sent (no fragmentation); received fragments are dropped and
//   counted (no reassembly).
// - Sockets belong to a process (`owner`, its PID): only it may use them, and
//   its end closes them (close_sockets_of()).
//
// Normal kernel code; nothing here may be called in interrupt context.

#include <stddef.h>
#include <stdint.h>

#include "drivers/net_device.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::net {

enum class Status : uint8_t {
    kOk,
    kInvalid,        // a malformed argument, or an operation this socket type lacks
    kNotReady,       // init() has not run
    kNoBuffers,      // the packet pool or a socket's buffers are exhausted
    kTooMany,        // no free socket or interface
    kNotFound,       // no such socket or interface
    kNotPermitted,   // another process's socket
    kTimedOut,
    kUnreachable,    // no route, no address configured, or the next hop did not answer ARP
    kRefused,        // TCP: the peer answered with RST
    kReset,          // TCP: the connection was reset
    kNotConnected,
    kAddressInUse,
    kHostNotFound,   // DNS: the name does not exist, or has no address
    kTooLarge,       // beyond the MTU: no fragmentation
    kNoServer,       // DNS: no server configured
};

[[nodiscard]] lib::StringView status_name(Status status);

// ---- Start-up -------------------------------------------------------------------------------

struct Config {
    // From the kernel command line: ip=a.b.c.d/n gw=a.b.c.d dns=a.b.c.d.
    // Without ip=, interfaces configure themselves by DHCP (unless nodhcp).
    bool m_static = false;
    bool m_dhcp = true;
    uint32_t m_address = 0;
    uint32_t m_netmask = 0;
    uint32_t m_gateway = 0;
    uint32_t m_dns = 0;
};

// Before the PCI drivers attach (kmain step 12b): the packet pool, the loopback
// interface. Interrupts off.
void init(const Config& config);
// The "net" thread, once the scheduler exists. False without memory.
[[nodiscard]] bool start();
[[nodiscard]] bool ready();

// Microseconds since boot, finer than the timer tick (the PIT's counter
// between ticks). Monotonic.
[[nodiscard]] uint64_t time_us();

// ---- Interfaces -----------------------------------------------------------------------------

// For kernel/devices (PciDevice::add_netif()). `name` gets "eth0"....
[[nodiscard]] Status register_device(drivers::net::NetDevice& device, lib::StringView& name);
void unregister_device(drivers::net::NetDevice& device);

enum class Method : uint8_t { kNone, kStatic, kDhcp };
enum class DhcpState : uint8_t { kOff, kSelecting, kRequesting, kBound, kRenewing, kFailed };

[[nodiscard]] lib::StringView method_name(Method method);
[[nodiscard]] lib::StringView dhcp_state_name(DhcpState state);

inline constexpr size_t kMaxInterfaceName = 7;
inline constexpr size_t kMaxModel = 23;

struct InterfaceInfo {
    char m_name[kMaxInterfaceName + 1] = {};
    char m_model[kMaxModel + 1] = {};
    bool m_loopback = false;
    bool m_present = true;   // false: its device was detached
    bool m_up = false;       // administratively
    bool m_link = false;
    bool m_interrupts = false;
    uint32_t m_speed_mbps = 0;
    uint32_t m_mtu = 0;
    uint8_t m_mac[drivers::net::kMacBytes] = {};
    uint32_t m_address = 0;
    uint32_t m_netmask = 0;
    uint32_t m_gateway = 0;
    uint32_t m_dns = 0;
    Method m_method = Method::kNone;
    DhcpState m_dhcp = DhcpState::kOff;
    uint32_t m_lease_s = 0;
    uint32_t m_lease_left_s = 0;
    uint64_t m_rx_packets = 0;  // frames the stack took in
    uint64_t m_tx_packets = 0;
    uint64_t m_rx_bytes = 0;
    uint64_t m_tx_bytes = 0;
    uint64_t m_rx_dropped = 0;  // not for us, malformed, or no buffer
    uint64_t m_tx_dropped = 0;  // ring full, link down
    drivers::net::Counters m_device;
};

// Interface `index` (0 is lo): false past the last.
[[nodiscard]] bool interface_info(size_t index, InterfaceInfo& out);
[[nodiscard]] Status interface_by_name(lib::StringView name, InterfaceInfo& out);
// A static address (netmask, gateway and DNS server may be 0); stops DHCP.
[[nodiscard]] Status configure(lib::StringView name, uint32_t address, uint32_t netmask,
                               uint32_t gateway, uint32_t dns);
// Starts DHCP again on the interface.
[[nodiscard]] Status start_dhcp(lib::StringView name);
[[nodiscard]] Status set_up(lib::StringView name, bool up);

// ---- ARP cache ------------------------------------------------------------------------------

enum class ArpState : uint8_t { kIncomplete, kResolved };

struct ArpInfo {
    uint32_t m_address = 0;
    uint8_t m_mac[drivers::net::kMacBytes] = {};
    ArpState m_state = ArpState::kIncomplete;
    char m_interface[kMaxInterfaceName + 1] = {};
    uint32_t m_expires_s = 0;  // resolved: seconds left
    uint32_t m_waiting = 0;    // incomplete: packets queued for it
};

[[nodiscard]] bool arp_entry(size_t index, ArpInfo& out);

// ---- Counters -------------------------------------------------------------------------------

struct Stats {
    uint64_t m_ip_in = 0;
    uint64_t m_ip_out = 0;
    uint64_t m_ip_bad = 0;           // version, lengths, checksum
    uint64_t m_ip_fragments = 0;     // dropped: no reassembly
    uint64_t m_ip_not_ours = 0;
    uint64_t m_ip_no_route = 0;
    uint64_t m_ip_unknown_protocol = 0;
    uint64_t m_icmp_in = 0;
    uint64_t m_icmp_out = 0;
    uint64_t m_icmp_echo_answered = 0;
    uint64_t m_udp_in = 0;
    uint64_t m_udp_out = 0;
    uint64_t m_udp_bad = 0;          // length or checksum
    uint64_t m_udp_no_port = 0;
    uint64_t m_udp_queue_full = 0;
    uint64_t m_tcp_in = 0;
    uint64_t m_tcp_out = 0;
    uint64_t m_tcp_bad = 0;
    uint64_t m_tcp_retransmits = 0;
    uint64_t m_tcp_resets_sent = 0;
    uint64_t m_tcp_connects = 0;     // active opens that reached ESTABLISHED
    uint64_t m_tcp_accepts = 0;      // passive opens
    uint64_t m_arp_in = 0;
    uint64_t m_arp_requests = 0;
    uint64_t m_arp_replies = 0;
    uint64_t m_arp_failed = 0;       // resolutions given up
    uint64_t m_dhcp_leases = 0;
    uint64_t m_dns_queries = 0;
    uint64_t m_dns_cache_hits = 0;
    uint64_t m_no_buffers = 0;
    uint32_t m_packets_free = 0;
    uint32_t m_packets_total = 0;
};

[[nodiscard]] Stats stats();

// ---- Sockets --------------------------------------------------------------------------------

using SocketId = uint32_t;
inline constexpr SocketId kNoSocket = 0;
inline constexpr size_t kMaxSockets = 32;
inline constexpr size_t kMaxSocketsPerOwner = 12;
inline constexpr size_t kMaxDatagram = 1472;  // UDP payload in one 1500-byte packet
inline constexpr uint32_t kForever = 0xFFFF'FFFFu;

enum class SocketType : uint8_t { kUdp = 1, kTcp = 2, kIcmp = 3 };

struct Endpoint {
    uint32_t m_address = 0;
    uint16_t m_port = 0;
};

// What socket_receive() learns about a datagram or an echo reply.
struct Received {
    Endpoint m_from;
    uint8_t m_ttl = 0;
    uint64_t m_time_us = 0;  // time_us() when the stack took it in
};

[[nodiscard]] Status socket_open(SocketType type, uint32_t owner, SocketId& out);
// Port 0: an ephemeral one (49152-65535). TCP and UDP.
[[nodiscard]] Status socket_bind(SocketId id, uint32_t owner, uint16_t port);
// TCP: the three-way handshake, waiting at most `timeout_ms`. UDP: the
// destination of send() without one, and the only source receive() accepts.
[[nodiscard]] Status socket_connect(SocketId id, uint32_t owner, Endpoint to,
                                    uint32_t timeout_ms);
[[nodiscard]] Status socket_listen(SocketId id, uint32_t owner, uint32_t backlog);
[[nodiscard]] Status socket_accept(SocketId id, uint32_t owner, uint32_t timeout_ms,
                                   SocketId& out);
// TCP: as many bytes as fit the send buffer (waiting for room at most
// `timeout_ms` when none fits). UDP: one datagram (`to` or the connected
// destination). ICMP: one echo request, `data` from its 8-byte header on; the
// stack fills in the identifier and the checksum.
[[nodiscard]] Status socket_send(SocketId id, uint32_t owner, lib::Span<const uint8_t> data,
                                 const Endpoint* to, uint32_t timeout_ms, size_t& sent);
// TCP: what has arrived, up to `buffer`'s size; 0 bytes once the peer closed.
// UDP, ICMP: one datagram, cut to `buffer`'s size. Waits at most `timeout_ms`.
[[nodiscard]] Status socket_receive(SocketId id, uint32_t owner, lib::Span<uint8_t> buffer,
                                    uint32_t timeout_ms, size_t& received, Received* info);
// Bytes for a send, pulled with the stack's lock held (kernel memory, or a
// program's: kernel/syscall/net_calls.cpp).
class Source {
public:
    [[nodiscard]] virtual size_t size() const = 0;
    [[nodiscard]] virtual bool read(size_t offset, uint8_t* out, size_t count) = 0;

protected:
    ~Source() = default;
};

// Room for a receive, filled with the lock held.
class Sink {
public:
    [[nodiscard]] virtual size_t capacity() const = 0;
    [[nodiscard]] virtual bool write(size_t offset, const uint8_t* data, size_t count) = 0;

protected:
    ~Sink() = default;
};

// The socket calls with a Source or a Sink; the span forms above use these.
[[nodiscard]] Status socket_send_from(SocketId id, uint32_t owner, Source& data,
                                      const Endpoint* to, uint32_t timeout_ms, size_t& sent);
[[nodiscard]] Status socket_receive_into(SocketId id, uint32_t owner, Sink& out,
                                         uint32_t timeout_ms, size_t& received, Received* info);

// TCP: sends FIN after the queued data; the connection finishes on its own.
[[nodiscard]] Status socket_close(SocketId id, uint32_t owner);
// Every socket of process `owner` (its end).
void close_sockets_of(uint32_t owner);

enum class TcpState : uint8_t {
    kClosed,
    kListen,
    kSynSent,
    kSynReceived,
    kEstablished,
    kFinWait1,
    kFinWait2,
    kCloseWait,
    kClosing,
    kLastAck,
    kTimeWait,
};

[[nodiscard]] lib::StringView tcp_state_name(TcpState state);

struct SocketInfo {
    SocketId m_id = kNoSocket;
    SocketType m_type = SocketType::kUdp;
    uint32_t m_owner = 0;
    Endpoint m_local;
    Endpoint m_remote;
    TcpState m_state = TcpState::kClosed;  // TCP
    bool m_orphan = false;                  // closed by its owner, finishing
    uint32_t m_received_queued = 0;         // bytes or datagrams waiting to be read
    uint32_t m_send_queued = 0;             // TCP: bytes not yet acknowledged
    uint64_t m_retransmits = 0;
};

[[nodiscard]] bool socket_info(size_t index, SocketInfo& out);

// ---- DNS ------------------------------------------------------------------------------------

inline constexpr size_t kMaxResolved = 4;

// The addresses of `name`: a dotted quad as it is, "localhost", the cache, or
// a query to the first interface's DNS server (UDP, three tries).
[[nodiscard]] Status resolve(lib::StringView name, uint32_t owner, uint32_t timeout_ms,
                             uint32_t (&addresses)[kMaxResolved], size_t& count);

struct DnsCacheInfo {
    char m_name[64] = {};
    uint32_t m_address = 0;
    uint32_t m_expires_s = 0;
    bool m_negative = false;  // the name does not exist
};

[[nodiscard]] bool dns_cache_entry(size_t index, DnsCacheInfo& out);

// ---- Ping, for the kernel's own services ----------------------------------------------------

struct PingResult {
    uint32_t m_rtt_us = 0;
    uint8_t m_ttl = 0;
    uint32_t m_bytes = 0;  // of the echo reply's ICMP message
};

// One echo request with `payload` bytes of data to `address`, waiting at most
// `timeout_ms` for its reply.
[[nodiscard]] Status ping(uint32_t address, uint32_t owner, uint16_t sequence, uint16_t payload,
                          uint32_t timeout_ms, PingResult& out);

}  // namespace valk::net
