// The network services of include/sys/net.hpp (ROADMAP 12.11): copies of what the
// stack (net/net.hpp) knows, and the probes.

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "lib/fixed_string.hpp"
#include "lib/format.hpp"
#include "lib/inet.hpp"
#include "lib/string_view.hpp"
#include "net/net.hpp"
#include "network.hpp"
#include "process/process_manager.hpp"
#include "process/scheduler.hpp"
#include "sys/net.hpp"
#include "sys/types.hpp"
#include "time/timer.hpp"

namespace valk::sys::net {

namespace {

namespace stack = ::valk::net;

[[nodiscard]] Status from_net(stack::Status status) {
    switch (status) {
    case stack::Status::kOk:
        return Status::kOk;
    case stack::Status::kInvalid:
        return Status::kInvalidArgument;
    case stack::Status::kNotReady:
        return Status::kNotReady;
    case stack::Status::kNoBuffers:
        return Status::kNoMemory;
    case stack::Status::kTooMany:
        return Status::kTooManyHandles;
    case stack::Status::kNotFound:
        return Status::kNotFound;
    case stack::Status::kNotPermitted:
        return Status::kPermissionDenied;
    case stack::Status::kTimedOut:
        return Status::kTimedOut;
    case stack::Status::kUnreachable:
    case stack::Status::kNoServer:
        return Status::kUnreachable;
    case stack::Status::kRefused:
        return Status::kRefused;
    case stack::Status::kReset:
        return Status::kConnectionReset;
    case stack::Status::kNotConnected:
        return Status::kNotConnected;
    case stack::Status::kAddressInUse:
        return Status::kAddressInUse;
    case stack::Status::kHostNotFound:
        return Status::kHostNotFound;
    case stack::Status::kTooLarge:
        return Status::kTooLarge;
    }
    return Status::kInvalidArgument;
}

template <size_t N, size_t M>
void copy_chars(const char (&from)[N], char (&to)[M]) {
    size_t n = 0;
    while (n < N && from[n] != '\0') {
        ++n;
    }
    copy_string(lib::StringView{from, n}, to);
}

// ---- The probe ----------------------------------------------------------------------------------

constexpr size_t kMaxLines = 16;
constexpr size_t kMaxHost = 253;
constexpr uint32_t kResolveMs = 6000;
constexpr uint32_t kReplyMs = 1000;
constexpr uint32_t kPings = 4;
constexpr uint64_t kPingIntervalMs = 1000;
constexpr uint64_t kStopPollMs = 100;
constexpr lib::StringView kDefaultHost = "example.com";

// Written with interrupts off, except the text of a line not yet counted.
struct Probe {
    bool m_running = false;
    bool m_stop = false;
    proc::ProcessId m_owner = 0;
    ProbeKind m_kind = ProbeKind::kPing;
    char m_host[kMaxHost + 1] = {};
    size_t m_host_size = 0;
    ProbeLine m_lines[kMaxLines] = {};
    size_t m_count = 0;
};

constinit Probe probe = {};

[[nodiscard]] lib::StringView probe_host() {
    return lib::StringView{probe.m_host, probe.m_host_size};
}

[[nodiscard]] bool stopped() {
    const arch::InterruptGuard guard;
    return probe.m_stop;
}

void add_line(LineKind kind, lib::StringView text) {
    const arch::InterruptGuard guard;
    if (probe.m_count < kMaxLines) {
        ProbeLine& line = probe.m_lines[probe.m_count++];
        copy_string(text, line.m_text);
        line.m_kind = kind;
    }
}

template <typename... Args>
void say(LineKind kind, lib::FormatString<Args...> format, const Args&... args) {
    lib::FixedString<sizeof(ProbeLine::m_text) - 1> text;
    text.format(format, args...);
    add_line(kind, text.view());
}

// The host's address, the lookup reported either way.
[[nodiscard]] bool look_up(lib::StringView host, uint32_t& address, bool every) {
    uint32_t addresses[stack::kMaxResolved] = {};
    size_t count = 0;
    const uint64_t start = stack::time_us();
    const stack::Status status =
        stack::resolve(host, proc::current_pid(), kResolveMs, addresses, count);
    const uint64_t took = stack::time_us() - start;
    if (status != stack::Status::kOk) {
        say(LineKind::kBad, "%s: %s", host, stack::status_name(status));
        return false;
    }
    address = addresses[0];
    for (size_t i = 0; every && i < count; ++i) {
        say(LineKind::kGood, "%s has address %s  (%u.%03u ms)", host,
            lib::format_ipv4(addresses[i]).view(), took / 1000, took % 1000);
    }
    return true;
}

void run_ping(lib::StringView host) {
    uint32_t address = 0;
    if (!look_up(host, address, false)) {
        return;
    }
    const lib::Ipv4Text text = lib::format_ipv4(address);
    say(LineKind::kPlain, "PING %s (%s): 56 data bytes", host, text.view());
    uint32_t sent = 0;
    uint32_t received = 0;
    uint64_t sum = 0;
    for (uint16_t i = 1; i <= kPings && !stopped(); ++i) {
        const uint64_t next = timer::uptime_ms() + kPingIntervalMs;
        stack::PingResult r;
        ++sent;
        const stack::Status status =
            stack::ping(address, proc::current_pid(), i, 56, kReplyMs, r);
        if (status == stack::Status::kOk) {
            ++received;
            sum += r.m_rtt_us;
            say(LineKind::kGood, "%u bytes from %s: icmp_seq=%u ttl=%u time=%u.%03u ms", r.m_bytes,
                text.view(), i, r.m_ttl, r.m_rtt_us / 1000, r.m_rtt_us % 1000);
        } else {
            say(LineKind::kBad, "icmp_seq=%u: %s", i, stack::status_name(status));
        }
        while (i < kPings && timer::uptime_ms() < next && !stopped()) {
            sched::sleep_ms(kStopPollMs);
        }
    }
    if (sent == 0) {
        return;
    }
    if (received == 0) {
        say(LineKind::kBad, "%u sent, none received", sent);
        return;
    }
    const uint64_t average = sum / received;
    say(received == sent ? LineKind::kGood : LineKind::kBad,
        "%u sent, %u received, average %u.%03u ms", sent, received, average / 1000,
        average % 1000);
}

// The first Ethernet interface that can be used, or any for its report.
[[nodiscard]] bool find_ethernet(stack::InterfaceInfo& out) {
    stack::InterfaceInfo info;
    bool any = false;
    for (size_t i = 0; stack::interface_info(i, info); ++i) {
        if (info.m_loopback) {
            continue;
        }
        if (!any) {
            out = info;
            any = true;
        }
        if (info.m_present && info.m_up && info.m_link && info.m_address != 0) {
            out = info;
            return true;
        }
    }
    return any;
}

[[nodiscard]] bool arp_knows(uint32_t address) {
    stack::ArpInfo entry;
    for (size_t i = 0; stack::arp_entry(i, entry); ++i) {
        if (entry.m_address == address && entry.m_state == stack::ArpState::kResolved) {
            return true;
        }
    }
    return false;
}

// Each step rests on the one before; the first that fails names the trouble.
void run_diagnosis(lib::StringView host) {
    stack::InterfaceInfo iface;
    if (!find_ethernet(iface)) {
        say(LineKind::kBad, "1. Interface: no network card with a driver");
        return;
    }
    const lib::StringView name{iface.m_name};
    if (!iface.m_present || !iface.m_up) {
        say(LineKind::kBad, "1. Interface: %s is %s", name,
            iface.m_present ? "switched off" : "detached");
        return;
    }
    say(LineKind::kGood, "1. Interface: %s, %s, %s", name, lib::StringView{iface.m_model},
        lib::format_mac(iface.m_mac).view());
    if (!iface.m_link) {
        say(LineKind::kBad, "2. Link: down (no cable?)");
        return;
    }
    say(LineKind::kGood, "2. Link: up, %u Mb/s", iface.m_speed_mbps);
    if (iface.m_address == 0) {
        say(LineKind::kBad, "3. Address: none (DHCP: %s)", stack::dhcp_state_name(iface.m_dhcp));
        return;
    }
    say(LineKind::kGood, "3. Address: %s/%d, %s", lib::format_ipv4(iface.m_address).view(),
        lib::mask_prefix(iface.m_netmask), stack::method_name(iface.m_method));
    stack::PingResult r;
    if (iface.m_gateway == 0) {
        say(LineKind::kBad, "4. Gateway: none; only the local network is reachable");
    } else {
        const lib::Ipv4Text gateway = lib::format_ipv4(iface.m_gateway);
        if (stack::ping(iface.m_gateway, proc::current_pid(), 1, 56, 2 * kReplyMs, r) ==
            stack::Status::kOk) {
            say(LineKind::kGood, "4. Gateway: %s answers in %u.%03u ms", gateway.view(),
                r.m_rtt_us / 1000, r.m_rtt_us % 1000);
        } else if (arp_knows(iface.m_gateway)) {
            say(LineKind::kPlain, "4. Gateway: %s is there (ARP), but answers no ping",
                gateway.view());
        } else {
            say(LineKind::kBad, "4. Gateway: %s does not answer", gateway.view());
            return;
        }
    }
    if (stopped()) {
        return;
    }
    if (iface.m_dns == 0) {
        say(LineKind::kBad, "5. DNS: no server configured");
        return;
    }
    uint32_t addresses[stack::kMaxResolved] = {};
    size_t count = 0;
    const lib::Ipv4Text server = lib::format_ipv4(iface.m_dns);
    if (const stack::Status status =
            stack::resolve(host, proc::current_pid(), kResolveMs, addresses, count);
        status != stack::Status::kOk) {
        say(LineKind::kBad, "5. DNS: %s, server %s: %s", host, server.view(),
            stack::status_name(status));
        return;
    }
    const lib::Ipv4Text target = lib::format_ipv4(addresses[0]);
    say(LineKind::kGood, "5. DNS: %s is %s (server %s)", host, target.view(), server.view());
    if (stopped()) {
        return;
    }
    if (stack::ping(addresses[0], proc::current_pid(), 2, 56, 2 * kReplyMs, r) ==
        stack::Status::kOk) {
        say(LineKind::kGood, "6. Host: %s answers in %u.%03u ms", target.view(),
            r.m_rtt_us / 1000, r.m_rtt_us % 1000);
    } else {
        // Not a fault by itself: firewalls and QEMU's user network drop pings.
        say(LineKind::kDim, "6. Host: %s answers no ping (many networks drop it)", target.view());
    }
}

void probe_thread(void*) {
    const lib::StringView host = probe_host();
    switch (probe.m_kind) {
    case ProbeKind::kPing:
        run_ping(host);
        break;
    case ProbeKind::kLookup: {
        uint32_t address = 0;
        static_cast<void>(look_up(host, address, true));
        break;
    }
    case ProbeKind::kDiagnose:
        run_diagnosis(host);
        break;
    }
    if (stopped()) {
        say(LineKind::kDim, "Stopped.");
    }
    const arch::InterruptGuard guard;
    probe.m_running = false;
}

}  // namespace

Status interface_info(size_t index, Interface& out) {
    stack::InterfaceInfo in;
    if (!stack::interface_info(index, in)) {
        return Status::kNotFound;
    }
    out = Interface{};
    copy_chars(in.m_name, out.m_name);
    copy_chars(in.m_model, out.m_model);
    copy_string(stack::method_name(in.m_method), out.m_method);
    copy_string(stack::dhcp_state_name(in.m_dhcp), out.m_dhcp);
    out.m_loopback = in.m_loopback;
    out.m_present = in.m_present;
    out.m_up = in.m_up;
    out.m_link = in.m_link;
    out.m_uses_dhcp = in.m_method == stack::Method::kDhcp;
    out.m_leased = out.m_uses_dhcp && (in.m_dhcp == stack::DhcpState::kBound ||
                                       in.m_dhcp == stack::DhcpState::kRenewing);
    out.m_speed_mbps = in.m_speed_mbps;
    out.m_mtu = in.m_mtu;
    for (size_t i = 0; i < sizeof(out.m_mac); ++i) {
        out.m_mac[i] = in.m_mac[i];
    }
    out.m_address = in.m_address;
    out.m_netmask = in.m_netmask;
    out.m_gateway = in.m_gateway;
    out.m_dns = in.m_dns;
    out.m_lease_s = in.m_lease_s;
    out.m_lease_left_s = in.m_lease_left_s;
    out.m_rx_packets = in.m_rx_packets;
    out.m_tx_packets = in.m_tx_packets;
    out.m_rx_bytes = in.m_rx_bytes;
    out.m_tx_bytes = in.m_tx_bytes;
    out.m_rx_dropped = in.m_rx_dropped;
    out.m_tx_dropped = in.m_tx_dropped;
    out.m_device_errors = in.m_device.m_rx_errors;
    out.m_device_missed = in.m_device.m_rx_missed;
    out.m_interrupts = in.m_device.m_interrupts;
    return Status::kOk;
}

Status configure(lib::StringView name, uint32_t address, uint32_t netmask, uint32_t gateway,
                 uint32_t dns) {
    return from_net(stack::configure(name, address, netmask, gateway, dns));
}

Status start_dhcp(lib::StringView name) {
    return from_net(stack::start_dhcp(name));
}

Status set_up(lib::StringView name, bool up) {
    return from_net(stack::set_up(name, up));
}

Status arp_entry(size_t index, ArpEntry& out) {
    stack::ArpInfo in;
    if (!stack::arp_entry(index, in)) {
        return Status::kNotFound;
    }
    out = ArpEntry{};
    out.m_address = in.m_address;
    for (size_t i = 0; i < sizeof(out.m_mac); ++i) {
        out.m_mac[i] = in.m_mac[i];
    }
    out.m_resolved = in.m_state == stack::ArpState::kResolved;
    copy_chars(in.m_interface, out.m_interface);
    out.m_expires_s = in.m_expires_s;
    return Status::kOk;
}

Status socket_entry(size_t index, SocketEntry& out) {
    stack::SocketInfo in;
    if (!stack::socket_info(index, in)) {
        return Status::kNotFound;
    }
    out = SocketEntry{};
    switch (in.m_type) {
    case stack::SocketType::kTcp:
        copy_string("tcp", out.m_type);
        copy_string(stack::tcp_state_name(in.m_state), out.m_state);
        break;
    case stack::SocketType::kUdp:
        copy_string("udp", out.m_type);
        break;
    case stack::SocketType::kIcmp:
        copy_string("icmp", out.m_type);
        break;
    }
    out.m_process = in.m_owner;
    out.m_local_address = in.m_local.m_address;
    out.m_local_port = in.m_local.m_port;
    out.m_remote_address = in.m_remote.m_address;
    out.m_remote_port = in.m_remote.m_port;
    out.m_received = in.m_received_queued;
    out.m_unsent = in.m_send_queued;
    return Status::kOk;
}

Status dns_entry(size_t index, DnsEntry& out) {
    stack::DnsCacheInfo in;
    if (!stack::dns_cache_entry(index, in)) {
        return Status::kNotFound;
    }
    out = DnsEntry{};
    copy_chars(in.m_name, out.m_name);
    out.m_address = in.m_address;
    out.m_expires_s = in.m_expires_s;
    out.m_negative = in.m_negative;
    return Status::kOk;
}

Status counter(size_t index, Counter& out) {
    struct Field {
        lib::StringView m_name;
        uint64_t stack::Stats::* m_value;
    };
    static constexpr Field kFields[] = {
        {"IPv4 packets in", &stack::Stats::m_ip_in},
        {"IPv4 packets out", &stack::Stats::m_ip_out},
        {"IPv4 malformed", &stack::Stats::m_ip_bad},
        {"IPv4 fragments dropped", &stack::Stats::m_ip_fragments},
        {"IPv4 not for us", &stack::Stats::m_ip_not_ours},
        {"IPv4 without a route", &stack::Stats::m_ip_no_route},
        {"IPv4 unknown protocol", &stack::Stats::m_ip_unknown_protocol},
        {"ARP packets in", &stack::Stats::m_arp_in},
        {"ARP requests sent", &stack::Stats::m_arp_requests},
        {"ARP replies sent", &stack::Stats::m_arp_replies},
        {"ARP without an answer", &stack::Stats::m_arp_failed},
        {"ICMP messages in", &stack::Stats::m_icmp_in},
        {"ICMP messages out", &stack::Stats::m_icmp_out},
        {"ICMP echo requests answered", &stack::Stats::m_icmp_echo_answered},
        {"UDP datagrams in", &stack::Stats::m_udp_in},
        {"UDP datagrams out", &stack::Stats::m_udp_out},
        {"UDP malformed", &stack::Stats::m_udp_bad},
        {"UDP to a closed port", &stack::Stats::m_udp_no_port},
        {"UDP dropped, queue full", &stack::Stats::m_udp_queue_full},
        {"TCP segments in", &stack::Stats::m_tcp_in},
        {"TCP segments out", &stack::Stats::m_tcp_out},
        {"TCP malformed", &stack::Stats::m_tcp_bad},
        {"TCP retransmission timeouts", &stack::Stats::m_tcp_retransmits},
        {"TCP resets sent", &stack::Stats::m_tcp_resets_sent},
        {"TCP connections opened", &stack::Stats::m_tcp_connects},
        {"TCP connections accepted", &stack::Stats::m_tcp_accepts},
        {"DHCP leases", &stack::Stats::m_dhcp_leases},
        {"DNS queries", &stack::Stats::m_dns_queries},
        {"DNS cache hits", &stack::Stats::m_dns_cache_hits},
        {"Out of packet buffers", &stack::Stats::m_no_buffers},
    };
    constexpr size_t kFieldCount = sizeof(kFields) / sizeof(kFields[0]);
    if (index > kFieldCount + 1) {
        return Status::kNotFound;
    }
    const stack::Stats all = stack::stats();
    out = Counter{};
    if (index < kFieldCount) {
        copy_string(kFields[index].m_name, out.m_name);
        out.m_value = all.*kFields[index].m_value;
    } else if (index == kFieldCount) {
        copy_string("Packet buffers free", out.m_name);
        out.m_value = all.m_packets_free;
    } else {
        copy_string("Packet buffers in all", out.m_name);
        out.m_value = all.m_packets_total;
    }
    return Status::kOk;
}

Status start_probe(ProbeKind kind, lib::StringView host) {
    if (!stack::ready()) {
        return Status::kNotReady;
    }
    if (host.empty() && kind == ProbeKind::kDiagnose) {
        host = kDefaultHost;
    }
    if (host.empty() || host.size() > kMaxHost) {
        return Status::kInvalidArgument;
    }
    {
        const arch::InterruptGuard guard;
        if (probe.m_running) {
            return Status::kBusy;
        }
        probe.m_running = true;
        probe.m_stop = false;
        probe.m_owner = proc::current_pid();
        probe.m_kind = kind;
        probe.m_count = 0;
        probe.m_host_size = host.size();
        copy_string(host, probe.m_host);
    }
    sched::ThreadId id = 0;
    if (!sched::spawn("net-probe", &probe_thread, nullptr, id)) {
        const arch::InterruptGuard guard;
        probe.m_running = false;
        return Status::kNoMemory;
    }
    return Status::kOk;
}

void stop_probe() {
    const arch::InterruptGuard guard;
    probe.m_stop = probe.m_running;
}

bool probe_running() {
    const arch::InterruptGuard guard;
    return probe.m_running;
}

Status probe_line(size_t index, ProbeLine& out) {
    const arch::InterruptGuard guard;
    if (index >= probe.m_count) {
        return Status::kNotFound;
    }
    out = probe.m_lines[index];
    return Status::kOk;
}

}  // namespace valk::sys::net

namespace valk::services::network {

void forget(proc::ProcessId pid) {
    net::close_sockets_of(pid);
    const arch::InterruptGuard guard;
    // Its threads are gone: a probe among them did not get to its own end.
    if (sys::net::probe.m_running && sys::net::probe.m_owner == pid) {
        sys::net::probe.m_running = false;
    }
}

}  // namespace valk::services::network
