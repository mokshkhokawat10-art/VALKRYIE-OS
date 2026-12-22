#pragma once

// Network services (ROADMAP 12.11): the network stack as plain data, its
// configuration, and probes (ping, DNS lookup, a diagnosis), for the shell and the
// Network Manager (userspace/). Like the rest of include/sys/, copies in and out.
// Ring-3 programs have sockets instead (system calls 24-33, user/net.hpp).
//
// Addresses are IPv4 in host byte order; lib/inet.hpp turns them into text.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "sys/types.hpp"

namespace valk::sys::net {

// ---- Interfaces ---------------------------------------------------------------------------

struct Interface {
    char m_name[8] = {};          // "lo", "eth0"
    char m_model[24] = {};        // "Intel 82540EM"
    char m_method[12] = {};       // how it got its address: "none", "static", "DHCP"
    char m_dhcp[12] = {};         // the DHCP client: "off", "selecting", "bound", ...
    bool m_loopback = false;
    bool m_present = false;       // false: its device was detached
    bool m_up = false;            // switched on (set_up())
    bool m_link = false;          // the cable, as the card sees it
    bool m_uses_dhcp = false;
    bool m_leased = false;        // holds a DHCP lease; the times below are its
    uint32_t m_speed_mbps = 0;    // 0: unknown
    uint32_t m_mtu = 0;
    uint8_t m_mac[6] = {};
    uint32_t m_address = 0;       // 0: none
    uint32_t m_netmask = 0;
    uint32_t m_gateway = 0;
    uint32_t m_dns = 0;
    uint32_t m_lease_s = 0;
    uint32_t m_lease_left_s = 0;
    uint64_t m_rx_packets = 0;
    uint64_t m_tx_packets = 0;
    uint64_t m_rx_bytes = 0;
    uint64_t m_tx_bytes = 0;
    uint64_t m_rx_dropped = 0;
    uint64_t m_tx_dropped = 0;
    uint64_t m_device_errors = 0;
    uint64_t m_device_missed = 0;
    uint64_t m_interrupts = 0;    // the card's
};

// Interface `index` (0 is lo). kNotFound past the last.
[[nodiscard]] Status interface_info(size_t index, Interface& out);

// A static address; stops DHCP. Gateway and DNS server may be 0.
[[nodiscard]] Status configure(lib::StringView name, uint32_t address, uint32_t netmask,
                               uint32_t gateway, uint32_t dns);
// Drops the address and asks DHCP for one again.
[[nodiscard]] Status start_dhcp(lib::StringView name);
[[nodiscard]] Status set_up(lib::StringView name, bool up);

// ---- Tables ---------------------------------------------------------------------------------

struct ArpEntry {
    uint32_t m_address = 0;
    uint8_t m_mac[6] = {};
    bool m_resolved = false;      // false: a request is out
    char m_interface[8] = {};
    uint32_t m_expires_s = 0;
};
[[nodiscard]] Status arp_entry(size_t index, ArpEntry& out);

struct SocketEntry {
    char m_type[8] = {};          // "tcp", "udp", "icmp"
    char m_state[16] = {};        // TCP: "ESTABLISHED", ...
    uint32_t m_process = 0;
    uint32_t m_local_address = 0;  // 0: any
    uint16_t m_local_port = 0;
    uint32_t m_remote_address = 0;
    uint16_t m_remote_port = 0;
    uint32_t m_received = 0;      // bytes (TCP) or datagrams waiting to be read
    uint32_t m_unsent = 0;        // TCP: bytes the peer has not acknowledged
};
[[nodiscard]] Status socket_entry(size_t index, SocketEntry& out);

struct DnsEntry {
    char m_name[64] = {};
    uint32_t m_address = 0;
    uint32_t m_expires_s = 0;
    bool m_negative = false;      // the name does not exist
};
[[nodiscard]] Status dns_entry(size_t index, DnsEntry& out);

// The stack's counters, each with its name.
struct Counter {
    char m_name[32] = {};
    uint64_t m_value = 0;
};
[[nodiscard]] Status counter(size_t index, Counter& out);

// ---- Probes -----------------------------------------------------------------------------------
//
// A probe runs in a thread of its own in the calling process, so that a window
// stays alive meanwhile; it leaves lines of text, which the caller polls. One at a
// time in the whole system.

enum class ProbeKind : uint8_t {
    kPing,      // four echo requests to the host
    kLookup,    // the host's addresses by DNS
    kDiagnose,  // interface, link, address, gateway, DNS, then the host
};

enum class LineKind : uint8_t { kPlain, kGood, kBad, kDim };

struct ProbeLine {
    char m_text[104] = {};
    LineKind m_kind = LineKind::kPlain;
};

// Starts a probe of `host` (a name or an address; empty for kDiagnose:
// "example.com"). kBusy while one runs.
[[nodiscard]] Status start_probe(ProbeKind kind, lib::StringView host);
// Asks the running probe to end; it does within its current step.
void stop_probe();
[[nodiscard]] bool probe_running();
// Line `index` of the last probe. kNotFound past the last so far.
[[nodiscard]] Status probe_line(size_t index, ProbeLine& out);

}  // namespace valk::sys::net
