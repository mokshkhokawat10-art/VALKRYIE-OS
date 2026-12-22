// The DHCP client (ROADMAP 12.5's interface addressing; RFC 2131, 2132): an
// interface without a static address gets one, with its netmask, router and DNS
// server, by DISCOVER, OFFER, REQUEST, ACK. Run by the net thread's timer.
//
// - Messages go out as broadcasts from 0.0.0.0 (or from the leased address when
//   renewing), built here down to the IPv4 header, since the interface has no
//   route yet; the broadcast flag asks the server to broadcast its answers,
//   which ip_input() takes for an unconfigured interface.
// - DISCOVER is repeated with growing intervals (2, 4, 8 s), six times; then the
//   interface stays unconfigured ("no answer") and tries again every 30 s.
// - At half the lease the client asks to renew (REQUEST with its address); if
//   the lease runs out unanswered, the address goes and DISCOVER starts again.
// - Only the options it needs are read: 1 (netmask), 3 (router), 6 (DNS
//   server, the first), 51 (lease), 53 (message type), 54 (server identifier).

#include <stddef.h>
#include <stdint.h>

#include "lib/bytes.hpp"
#include "lib/fixed_string.hpp"
#include "lib/inet.hpp"
#include "net/net.hpp"
#include "net/wire.hpp"
#include "net_internal.hpp"

namespace valk::net {

namespace {

using namespace internal;

constexpr size_t kFixed = 236;  // op ... file, before the magic cookie
constexpr size_t kOptions = 240;
constexpr size_t kMinMessage = 300;  // BOOTP's minimum, which some servers insist on
constexpr uint32_t kMagic = 0x6382'5363u;
constexpr uint8_t kDiscover = 1;
constexpr uint8_t kOffer = 2;
constexpr uint8_t kRequest = 3;
constexpr uint8_t kAck = 5;
constexpr uint8_t kNak = 6;
constexpr uint32_t kMaxDiscovers = 6;
constexpr uint32_t kMaxRequests = 4;
constexpr uint64_t kRetryAfterFailureMs = 30'000;
constexpr uint32_t kDefaultLease = 3600;

[[nodiscard]] uint32_t new_xid(const Interface& iface) {
    const uint64_t t = time_us();
    return static_cast<uint32_t>(t ^ (t >> 32)) ^
           (uint32_t{iface.m_mac[2]} << 24 | uint32_t{iface.m_mac[3]} << 16 |
            uint32_t{iface.m_mac[4]} << 8 | iface.m_mac[5]);
}

void put_option(uint8_t* m, size_t& at, uint8_t code, uint32_t value) {
    m[at++] = code;
    m[at++] = 4;
    wire::store32(m + at, value);
    at += 4;
}

void send_message(Interface& iface, uint8_t type, uint32_t requested, uint32_t server,
                  uint32_t client_address) {
    if (!iface.m_present || iface.m_device == nullptr) {
        return;
    }
    Packet* p = packet_alloc();
    if (p == nullptr) {
        return;
    }
    p->prepare_output();
    uint8_t* m = p->bytes();
    memset(m, 0, kMinMessage);
    m[0] = 1;  // BOOTREQUEST
    m[1] = 1;  // Ethernet
    m[2] = wire::kMacBytes;
    wire::store32(m + 4, iface.m_dhcp_xid);
    wire::store16(m + 10, 0x8000);  // broadcast replies
    wire::store32(m + 12, client_address);
    for (size_t i = 0; i < wire::kMacBytes; ++i) {
        m[28 + i] = iface.m_mac[i];
    }
    wire::store32(m + kFixed, kMagic);
    size_t at = kOptions;
    m[at++] = 53;
    m[at++] = 1;
    m[at++] = type;
    if (requested != 0) {
        put_option(m, at, 50, requested);
    }
    if (server != 0) {
        put_option(m, at, 54, server);
    }
    constexpr uint8_t kWanted[] = {1, 3, 6, 51};
    m[at++] = 55;
    m[at++] = sizeof(kWanted);
    for (uint8_t code : kWanted) {
        m[at++] = code;
    }
    constexpr char kHostName[] = "valkryie";
    m[at++] = 12;
    m[at++] = sizeof(kHostName) - 1;
    for (size_t i = 0; i + 1 < sizeof(kHostName); ++i) {
        m[at++] = static_cast<uint8_t>(kHostName[i]);
    }
    m[at++] = 255;
    p->m_size = at < kMinMessage ? kMinMessage : at;

    // UDP 68 to 67, then IPv4 to the broadcast address, by hand: no route yet.
    if (!p->push(wire::kUdpHeader)) {
        packet_free(p);
        return;
    }
    uint8_t* u = p->bytes();
    const auto length = static_cast<uint16_t>(p->m_size);
    wire::store16(u, kDhcpClientPort);
    wire::store16(u + 2, kDhcpServerPort);
    wire::store16(u + 4, length);
    wire::store16(u + 6, 0);
    const uint32_t pseudo =
        wire::pseudo_sum(client_address, wire::kBroadcast, wire::kProtocolUdp, length);
    const uint16_t checksum = wire::finish(wire::sum(u, length, pseudo));
    wire::store16(u + 6, checksum == 0 ? 0xFFFF : checksum);
    if (!p->push(wire::kIpv4Header)) {
        packet_free(p);
        return;
    }
    wire::Ipv4Header h;
    h.m_total_length = static_cast<uint16_t>(p->m_size);
    h.m_id = next_ip_id();
    h.m_protocol = wire::kProtocolUdp;
    h.m_source = client_address;
    h.m_destination = wire::kBroadcast;
    wire::build_ipv4(p->bytes(), h);
    ++counters.m_ip_out;
    ++counters.m_udp_out;
    eth_output(iface, kBroadcastMac, wire::kEtherTypeIpv4, p);
}

void discover(Interface& iface, uint64_t now) {
    if (iface.m_dhcp_tries == 0) {
        iface.m_dhcp_xid = new_xid(iface);
    }
    send_message(iface, kDiscover, 0, 0, 0);
    ++iface.m_dhcp_tries;
    const uint64_t backoff = uint64_t{2000} << (iface.m_dhcp_tries < 3 ? iface.m_dhcp_tries - 1 : 2);
    iface.m_dhcp_next_ms = now + backoff;
}

void lost_lease(Interface& iface) {
    arp_forget(iface);
    iface.m_address = 0;
    iface.m_netmask = 0;
    iface.m_gateway = 0;
    iface.m_dns = 0;
    iface.m_lease_s = 0;
}

struct Offer {
    uint8_t m_type = 0;
    uint32_t m_server = 0;
    uint32_t m_netmask = 0;
    uint32_t m_router = 0;
    uint32_t m_dns = 0;
    uint32_t m_lease = 0;
};

// The options from offset 240 on, each checked against the message's end.
void parse_options(const uint8_t* m, size_t size, Offer& out) {
    size_t at = kOptions;
    while (at < size) {
        const uint8_t code = m[at];
        if (code == 0) {
            ++at;
            continue;
        }
        if (code == 255 || at + 1 >= size) {
            return;
        }
        const size_t length = m[at + 1];
        const uint8_t* value = m + at + 2;
        if (at + 2 + length > size) {
            return;
        }
        switch (code) {
        case 53:
            if (length >= 1) {
                out.m_type = value[0];
            }
            break;
        case 54:
            if (length >= 4) {
                out.m_server = wire::load32(value);
            }
            break;
        case 1:
            if (length >= 4) {
                out.m_netmask = wire::load32(value);
            }
            break;
        case 3:
            if (length >= 4) {
                out.m_router = wire::load32(value);
            }
            break;
        case 6:
            if (length >= 4) {
                out.m_dns = wire::load32(value);
            }
            break;
        case 51:
            if (length >= 4) {
                out.m_lease = wire::load32(value);
            }
            break;
        default:
            break;
        }
        at += 2 + length;
    }
}

}  // namespace

namespace internal {

void dhcp_start(Interface& iface) {
    iface.m_method = Method::kDhcp;
    iface.m_dhcp = DhcpState::kSelecting;
    iface.m_dhcp_tries = 0;
    iface.m_dhcp_server = 0;
    iface.m_dhcp_offer = 0;
    iface.m_dhcp_next_ms = 0;  // at the next tick
}

void dhcp_stop(Interface& iface) {
    iface.m_dhcp = DhcpState::kOff;
}

void dhcp_input(Interface& iface, const uint8_t* m, size_t size) {
    const bool waiting = iface.m_dhcp == DhcpState::kSelecting ||
                         iface.m_dhcp == DhcpState::kRequesting ||
                         iface.m_dhcp == DhcpState::kRenewing;
    if (!waiting || size < kOptions || m[0] != 2 || wire::load32(m + 4) != iface.m_dhcp_xid ||
        wire::load32(m + kFixed) != kMagic) {
        return;
    }
    for (size_t i = 0; i < wire::kMacBytes; ++i) {
        if (m[28 + i] != iface.m_mac[i]) {
            return;
        }
    }
    Offer o;
    parse_options(m, size, o);
    const uint32_t yiaddr = wire::load32(m + 16);
    const uint64_t now = now_ms();
    if (o.m_type == kOffer && iface.m_dhcp == DhcpState::kSelecting && yiaddr != 0) {
        iface.m_dhcp_offer = yiaddr;
        iface.m_dhcp_server = o.m_server;
        iface.m_dhcp = DhcpState::kRequesting;
        iface.m_dhcp_tries = 1;
        send_message(iface, kRequest, yiaddr, o.m_server, 0);
        iface.m_dhcp_next_ms = now + 2000;
        return;
    }
    if (o.m_type == kAck && yiaddr != 0 &&
        (iface.m_dhcp == DhcpState::kRequesting || iface.m_dhcp == DhcpState::kRenewing)) {
        const bool renewed = iface.m_dhcp == DhcpState::kRenewing && yiaddr == iface.m_address;
        if (!renewed) {
            arp_forget(iface);
        }
        iface.m_address = yiaddr;
        iface.m_netmask = o.m_netmask != 0 && lib::mask_prefix(o.m_netmask) >= 0 ? o.m_netmask
                                                                                 : 0xFFFF'FF00u;
        iface.m_gateway = o.m_router;
        iface.m_dns = o.m_dns;
        iface.m_lease_s = o.m_lease != 0 ? o.m_lease : kDefaultLease;
        iface.m_lease_start_ms = now;
        if (o.m_server != 0) {
            iface.m_dhcp_server = o.m_server;
        }
        iface.m_dhcp = DhcpState::kBound;
        iface.m_method = Method::kDhcp;
        ++counters.m_dhcp_leases;
        lib::FixedString<160> text;
        text.format("net: %s: DHCP %s %s/%u, gateway %s", lib::StringView{iface.m_name},
                    renewed ? lib::StringView{"renewed"} : lib::StringView{"lease"},
                    lib::format_ipv4(iface.m_address).view(), lib::mask_prefix(iface.m_netmask),
                    lib::format_ipv4(iface.m_gateway).view());
        text.append_format(", DNS %s, %u s from %s", lib::format_ipv4(iface.m_dns).view(),
                           iface.m_lease_s, lib::format_ipv4(iface.m_dhcp_server).view());
        note(text.view());
        if (!renewed) {
            arp_announce(iface);
        }
        return;
    }
    if (o.m_type == kNak) {
        lib::FixedString<96> text;
        text.format("net: %s: DHCP: refused (NAK); asking again", lib::StringView{iface.m_name});
        note(text.view());
        lost_lease(iface);
        dhcp_start(iface);
    }
}

void dhcp_tick(uint64_t now) {
    for (size_t i = 1; i < kMaxInterfaces; ++i) {
        Interface& iface = interfaces[i];
        if (!iface.m_used || !iface.m_present || !iface.m_up || iface.m_method != Method::kDhcp) {
            continue;
        }
        switch (iface.m_dhcp) {
        case DhcpState::kOff:
            break;
        case DhcpState::kSelecting:
            if (now >= iface.m_dhcp_next_ms) {
                if (iface.m_dhcp_tries >= kMaxDiscovers) {
                    iface.m_dhcp = DhcpState::kFailed;
                    iface.m_dhcp_next_ms = now + kRetryAfterFailureMs;
                    lib::FixedString<120> text;
                    text.format("net: %s: DHCP: no answer to %u requests; unconfigured "
                                "(ifconfig sets an address)",
                                lib::StringView{iface.m_name}, iface.m_dhcp_tries);
                    note(text.view());
                } else {
                    discover(iface, now);
                }
            }
            break;
        case DhcpState::kRequesting:
            if (now >= iface.m_dhcp_next_ms) {
                if (iface.m_dhcp_tries >= kMaxRequests) {
                    dhcp_start(iface);
                } else {
                    send_message(iface, kRequest, iface.m_dhcp_offer, iface.m_dhcp_server, 0);
                    ++iface.m_dhcp_tries;
                    iface.m_dhcp_next_ms = now + 2000;
                }
            }
            break;
        case DhcpState::kBound:
            if (iface.m_lease_s != 0xFFFF'FFFFu &&
                now - iface.m_lease_start_ms >= uint64_t{iface.m_lease_s} * 500) {
                iface.m_dhcp = DhcpState::kRenewing;
                iface.m_dhcp_xid = new_xid(iface);
                iface.m_dhcp_tries = 1;
                send_message(iface, kRequest, 0, 0, iface.m_address);
                iface.m_dhcp_next_ms = now + 4000;
            }
            break;
        case DhcpState::kRenewing:
            if (now - iface.m_lease_start_ms >= uint64_t{iface.m_lease_s} * 1000) {
                lost_lease(iface);
                dhcp_start(iface);
            } else if (now >= iface.m_dhcp_next_ms) {
                send_message(iface, kRequest, 0, 0, iface.m_address);
                ++iface.m_dhcp_tries;
                iface.m_dhcp_next_ms = now + 8000;
            }
            break;
        case DhcpState::kFailed:
            if (now >= iface.m_dhcp_next_ms) {
                dhcp_start(iface);
            }
            break;
        }
    }
}

}  // namespace internal

}  // namespace valk::net
