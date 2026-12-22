// The shell's network commands (ROADMAP 12.11): interfaces, the ARP and DNS caches,
// sockets and counters, and the diagnosis the Network Manager also has. System
// service API only (sys/net.hpp). ping, nslookup, netcat, echod and httpget are
// programs in /bin, on sockets.

#include <stddef.h>
#include <stdint.h>

#include "commands.hpp"
#include "lib/fixed_string.hpp"
#include "lib/inet.hpp"
#include "lib/string_view.hpp"
#include "sys/sys.hpp"

namespace valk::shell {

namespace {

namespace net = sys::net;

constexpr uint64_t kProbePollMs = 50;

void print_interface(const net::Interface& i) {
    sys::print("%s: %s, %s, link %s", lib::StringView{i.m_name}, lib::StringView{i.m_model},
               !i.m_present ? "detached" : i.m_up ? "up" : "down", i.m_link ? "up" : "down");
    if (i.m_link && i.m_speed_mbps != 0) {
        sys::print(" %u Mb/s", i.m_speed_mbps);
    }
    sys::print(", MTU %u\n", i.m_mtu);
    if (!i.m_loopback) {
        sys::print("    MAC %s, %u interrupts\n", lib::format_mac(i.m_mac).view(),
                   i.m_interrupts);
    }
    if (i.m_address == 0) {
        sys::print("    no IPv4 address");
    } else {
        sys::print("    IPv4 %s/%d", lib::format_ipv4(i.m_address).view(),
                   lib::mask_prefix(i.m_netmask));
    }
    if (i.m_gateway != 0) {
        sys::print(", gateway %s", lib::format_ipv4(i.m_gateway).view());
    }
    if (i.m_dns != 0) {
        sys::print(", DNS %s", lib::format_ipv4(i.m_dns).view());
    }
    sys::print("\n    %s", lib::StringView{i.m_method});
    if (i.m_uses_dhcp) {
        sys::print(": %s", lib::StringView{i.m_dhcp});
        if (i.m_leased) {
            sys::print(", lease %u s, %u s left", i.m_lease_s, i.m_lease_left_s);
        }
    }
    sys::print("\n    received %u packets, %u bytes, %u dropped\n", i.m_rx_packets, i.m_rx_bytes,
               i.m_rx_dropped);
    sys::print("    sent     %u packets, %u bytes, %u dropped\n", i.m_tx_packets, i.m_tx_bytes,
               i.m_tx_dropped);
}

void ifconfig_usage() {
    report("ifconfig", "usage: ifconfig [interface [dhcp | up | down | "
                       "address[/prefix] [gateway [dns]]]]");
}

// kNotFound speaks of files elsewhere.
void report_interface(lib::StringView name, sys::Status status) {
    if (status == sys::Status::kNotFound) {
        lib::FixedString<64> line;
        line.format("%s: no such interface", name);
        report("ifconfig", line.view());
    } else {
        report("ifconfig", name, status);
    }
}

// "10.0.2.15:80", or "*:80" without an address.
[[nodiscard]] lib::FixedString<24> endpoint(uint32_t address, uint16_t port) {
    lib::FixedString<24> out;
    if (address == 0) {
        out.append("*");
    } else {
        out.append(lib::format_ipv4(address).view());
    }
    if (port == 0) {
        out.append(":*");
    } else {
        out.append_format(":%u", port);
    }
    return out;
}

}  // namespace

void run_ifconfig(const Arguments& args) {
    if (args.size() <= 2) {
        net::Interface i;
        bool any = false;
        for (size_t n = 0; net::interface_info(n, i) == sys::Status::kOk; ++n) {
            if (args.size() == 1 || args[1] == lib::StringView{i.m_name}) {
                print_interface(i);
                any = true;
            }
        }
        if (!any) {
            report_interface(args[1], sys::Status::kNotFound);  // lo is always there
        }
        return;
    }
    sys::Status status = sys::Status::kOk;
    if (args[2] == "dhcp" || args[2] == "up" || args[2] == "down") {
        if (args.size() != 3) {
            ifconfig_usage();
            return;
        }
        status = args[2] == "dhcp" ? net::start_dhcp(args[1])
                                   : net::set_up(args[1], args[2] == "up");
    } else {
        uint32_t address = 0;
        uint32_t prefix = 0;
        uint32_t gateway = 0;
        uint32_t dns = 0;
        if (args.size() > 5 || !lib::parse_ipv4_prefix(args[2], 24, address, prefix) ||
            prefix == 0 || (args.size() > 3 && !lib::parse_ipv4(args[3], gateway)) ||
            (args.size() > 4 && !lib::parse_ipv4(args[4], dns))) {
            ifconfig_usage();
            return;
        }
        status = net::configure(args[1], address, lib::prefix_mask(prefix), gateway, dns);
    }
    if (status != sys::Status::kOk) {
        report_interface(args[1], status);
    }
}

void run_arp(const Arguments& /*args*/) {
    net::ArpEntry e;
    size_t n = 0;
    for (; net::arp_entry(n, e) == sys::Status::kOk; ++n) {
        sys::print("%-15s  %-17s  %s", lib::format_ipv4(e.m_address).view(),
                   e.m_resolved ? lib::format_mac(e.m_mac).view() : lib::StringView{"(asking)"},
                   lib::StringView{e.m_interface});
        if (e.m_resolved) {
            sys::print("  %u s left", e.m_expires_s);
        }
        sys::print("\n");
    }
    if (n == 0) {
        sys::print("the ARP cache is empty\n");
    }
}

void run_netstat(const Arguments& args) {
    if (args.size() == 2 && args[1] == "-s") {
        net::Counter c;
        for (size_t n = 0; net::counter(n, c) == sys::Status::kOk; ++n) {
            sys::print("  %-28s %u\n", lib::StringView{c.m_name}, c.m_value);
        }
        return;
    }
    if (args.size() == 2 && args[1] == "-d") {
        net::DnsEntry d;
        size_t n = 0;
        for (; net::dns_entry(n, d) == sys::Status::kOk; ++n) {
            sys::print("%-32s %-15s %u s left\n", lib::StringView{d.m_name},
                       d.m_negative ? lib::StringView{"(no such name)"}
                                    : lib::format_ipv4(d.m_address).view(),
                       d.m_expires_s);
        }
        if (n == 0) {
            sys::print("the DNS cache is empty\n");
        }
        return;
    }
    if (args.size() != 1) {
        report("netstat", "usage: netstat [-s | -d]");
        return;
    }
    sys::print("type  local                  remote                 state         process\n");
    net::SocketEntry s;
    for (size_t n = 0; net::socket_entry(n, s) == sys::Status::kOk; ++n) {
        sys::print("%-4s  %-21s  %-21s  %-12s  %u\n", lib::StringView{s.m_type},
                   endpoint(s.m_local_address, s.m_local_port).view(),
                   endpoint(s.m_remote_address, s.m_remote_port).view(),
                   lib::StringView{s.m_state}, s.m_process);
    }
}

void run_netdiag(const Arguments& args) {
    if (args.size() > 2) {
        report("netdiag", "usage: netdiag [host]");
        return;
    }
    const sys::Status status = net::start_probe(
        net::ProbeKind::kDiagnose, args.size() > 1 ? args[1] : lib::StringView{});
    if (status != sys::Status::kOk) {
        report("netdiag", "cannot start", status);
        return;
    }
    size_t shown = 0;
    for (bool running = true; running;) {
        running = net::probe_running();
        net::ProbeLine line;
        while (net::probe_line(shown, line) == sys::Status::kOk) {
            sys::print("%s\n", lib::StringView{line.m_text});
            ++shown;
        }
        if (running) {
            sys::sleep_ms(kProbePollMs);
        }
    }
}

}  // namespace valk::shell
