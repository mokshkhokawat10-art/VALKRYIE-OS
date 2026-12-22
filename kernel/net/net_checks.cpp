// Compile-time checks of the network wire formats (ROADMAP 12; lib/inet.hpp,
// net/wire.hpp, net/dns.hpp), on sample packets. Built by `make` with the kernel:
// a broken parser or builder fails the build.

#include <stddef.h>
#include <stdint.h>

#include "lib/inet.hpp"
#include "lib/string_view.hpp"
#include "net/dns.hpp"
#include "net/wire.hpp"

namespace valk::net::checks {

namespace {

using lib::StringView;

// ---- Addresses as text --------------------------------------------------------------------

constexpr bool parses(StringView text, uint32_t expected) {
    uint32_t value = 0;
    return lib::parse_ipv4(text, value) && value == expected;
}

constexpr bool refuses(StringView text) {
    uint32_t value = 0;
    return !lib::parse_ipv4(text, value);
}

static_assert(parses("10.0.2.15", 0x0A00'020Fu));
static_assert(parses("0.0.0.0", 0));
static_assert(parses("255.255.255.255", 0xFFFF'FFFFu));
static_assert(refuses("256.1.1.1") && refuses("1.2.3") && refuses("1.2.3.4.5") &&
              refuses("1..2.3") && refuses("1.2.3.4 ") && refuses("") && refuses("0001.2.3.4"));
static_assert(lib::format_ipv4(0x0A00'020Fu).view() == "10.0.2.15");
static_assert(lib::format_ipv4(0xC0A8'6401u).view() == "192.168.100.1");
static_assert(lib::format_ipv4(0).view() == "0.0.0.0");
static_assert(lib::prefix_mask(24) == 0xFFFF'FF00u && lib::prefix_mask(0) == 0 &&
              lib::prefix_mask(32) == 0xFFFF'FFFFu);
static_assert(lib::mask_prefix(0xFFFF'FF00u) == 24 && lib::mask_prefix(0) == 0 &&
              lib::mask_prefix(0xFF00'FF00u) == -1);

constexpr bool prefix_parses() {
    uint32_t address = 0;
    uint32_t prefix = 0;
    return lib::parse_ipv4_prefix("10.0.2.15/24", 32, address, prefix) && address == 0x0A00'020Fu &&
           prefix == 24 && lib::parse_ipv4_prefix("10.0.2.15", 24, address, prefix) &&
           prefix == 24 && !lib::parse_ipv4_prefix("10.0.2.15/33", 32, address, prefix) &&
           !lib::parse_ipv4_prefix("10.0.2.15/", 32, address, prefix);
}
static_assert(prefix_parses());

constexpr uint8_t kMac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
static_assert(lib::format_mac(kMac).view() == "52:54:00:12:34:56");

// ---- IPv4 -----------------------------------------------------------------------------------

// A header with a known checksum (0xB861), padded to its total length (0x73).
constexpr bool ipv4_sample() {
    uint8_t packet[0x73] = {0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11,
                            0xB8, 0x61, 0xC0, 0xA8, 0x00, 0x01, 0xC0, 0xA8, 0x00, 0xC7};
    wire::Ipv4Header h;
    if (wire::parse_ipv4(packet, sizeof(packet), h) != wire::Ipv4Check::kOk) {
        return false;
    }
    if (h.m_protocol != wire::kProtocolUdp || h.m_source != 0xC0A8'0001u ||
        h.m_destination != 0xC0A8'00C7u || h.m_total_length != 0x73 || h.fragment()) {
        return false;
    }
    packet[10] = 0xB8;
    packet[11] = 0x62;  // a wrong checksum
    if (wire::parse_ipv4(packet, sizeof(packet), h) != wire::Ipv4Check::kBadChecksum) {
        return false;
    }
    packet[11] = 0x61;
    // Shorter than its total length; a bad version; a bad header length.
    if (wire::parse_ipv4(packet, 0x72, h) != wire::Ipv4Check::kBadTotalLength) {
        return false;
    }
    packet[0] = 0x65;
    if (wire::parse_ipv4(packet, sizeof(packet), h) != wire::Ipv4Check::kBadVersion) {
        return false;
    }
    packet[0] = 0x44;
    return wire::parse_ipv4(packet, sizeof(packet), h) == wire::Ipv4Check::kBadHeaderLength;
}
static_assert(ipv4_sample());

constexpr bool ipv4_round_trip() {
    uint8_t packet[60] = {};
    wire::Ipv4Header out;
    out.m_total_length = 60;
    out.m_id = 0x1234;
    out.m_flags_fragment = wire::kFlagDontFragment;
    out.m_protocol = wire::kProtocolTcp;
    out.m_source = 0x0A00'020Fu;
    out.m_destination = 0x5DB8'D70Eu;
    wire::build_ipv4(packet, out);
    wire::Ipv4Header in;
    return wire::parse_ipv4(packet, sizeof(packet), in) == wire::Ipv4Check::kOk &&
           in.m_id == 0x1234 && in.m_protocol == wire::kProtocolTcp && in.m_ttl == 64 &&
           in.m_source == out.m_source && in.m_destination == out.m_destination &&
           !in.fragment();
}
static_assert(ipv4_round_trip());

constexpr bool fragment_flags() {
    wire::Ipv4Header h;
    h.m_flags_fragment = wire::kFlagMoreFragments;
    const bool first = h.fragment();
    h.m_flags_fragment = 185;  // offset 1480
    const bool later = h.fragment();
    h.m_flags_fragment = wire::kFlagDontFragment;
    return first && later && !h.fragment();
}
static_assert(fragment_flags());

// ---- Checksums ------------------------------------------------------------------------------

constexpr bool odd_length_sum() {
    constexpr uint8_t kBytes[] = {0x01, 0x02, 0x03};
    return wire::sum(kBytes, 3) == 0x0102 + 0x0300;
}
static_assert(odd_length_sum());
static_assert(wire::finish(0x1'FFFEu) == 0x0000);  // folds the carry, then complements

// ---- ARP ------------------------------------------------------------------------------------

constexpr bool arp_round_trip() {
    uint8_t packet[wire::kArpBytes] = {};
    wire::ArpPacket out;
    out.m_operation = wire::kArpRequest;
    for (size_t i = 0; i < 6; ++i) {
        out.m_sender_mac[i] = kMac[i];
    }
    out.m_sender_ip = 0x0A00'020Fu;
    out.m_target_ip = 0x0A00'0202u;
    wire::build_arp(packet, out);
    wire::ArpPacket in;
    const bool ok = wire::parse_arp(packet, sizeof(packet), in) &&
                    in.m_operation == wire::kArpRequest && in.m_sender_ip == out.m_sender_ip &&
                    in.m_target_ip == out.m_target_ip && in.m_sender_mac[5] == 0x56;
    packet[4] = 8;  // not Ethernet's address size
    return ok && !wire::parse_arp(packet, sizeof(packet), in) &&
           !wire::parse_arp(packet, wire::kArpBytes - 1, in);
}
static_assert(arp_round_trip());

// ---- TCP ------------------------------------------------------------------------------------

constexpr bool tcp_round_trip() {
    uint8_t segment[24] = {};
    wire::TcpHeader out;
    out.m_source_port = 49152;
    out.m_destination_port = 80;
    out.m_sequence = 0x0102'0304u;
    out.m_flags = wire::kTcpSyn;
    out.m_window = 16384;
    out.m_mss = 1460;
    if (wire::build_tcp(segment, out) != 24) {
        return false;
    }
    wire::TcpHeader in;
    if (!wire::parse_tcp(segment, sizeof(segment), in) || in.m_mss != 1460 ||
        in.m_header_bytes != 24 || in.m_flags != wire::kTcpSyn ||
        in.m_sequence != 0x0102'0304u || in.m_destination_port != 80) {
        return false;
    }
    segment[21] = 0;  // an option of length 0: malformed
    if (wire::parse_tcp(segment, sizeof(segment), in)) {
        return false;
    }
    segment[21] = 4;
    segment[12] = 0x70;  // a data offset past the segment
    return !wire::parse_tcp(segment, sizeof(segment), in);
}
static_assert(tcp_round_trip());
static_assert(wire::seq_lt(0xFFFF'FFF0u, 0x10u) && !wire::seq_lt(0x10u, 0xFFFF'FFF0u) &&
              wire::seq_le(5, 5));

// ---- DNS ------------------------------------------------------------------------------------

static_assert(dns::valid_name("example.com") && dns::valid_name("example.com.") &&
              dns::valid_name("a-b_c.d"));
static_assert(!dns::valid_name("") && !dns::valid_name(".") && !dns::valid_name("a..b") &&
              !dns::valid_name("exa mple.com") && !dns::valid_name(".com"));

constexpr bool query_layout() {
    uint8_t out[dns::kMaxMessage] = {};
    const size_t size = dns::build_query(out, 0x1234, "example.com");
    constexpr uint8_t kExpected[] = {0x12, 0x34, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
                                     0x00, 0x00, 7,    'e',  'x',  'a',  'm',  'p',  'l',  'e',
                                     3,    'c',  'o',  'm',  0,    0x00, 0x01, 0x00, 0x01};
    if (size != sizeof(kExpected)) {
        return false;
    }
    for (size_t i = 0; i < size; ++i) {
        if (out[i] != kExpected[i]) {
            return false;
        }
    }
    return dns::build_query(out, 1, "bad..name") == 0;
}
static_assert(query_layout());

// A response with a CNAME and then the A record, both names compressed.
constexpr uint8_t kResponse[] = {
    0x12, 0x34, 0x81, 0x80, 0x00, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00,
    7,    'e',  'x',  'a',  'm',  'p',  'l',  'e',  3,    'c',  'o',  'm',  0, 0x00, 0x01, 0x00, 0x01,
    0xC0, 0x0C, 0x00, 0x05, 0x00, 0x01, 0x00, 0x00, 0x01, 0x2C, 0x00, 0x06, 3, 'w', 'w', 'w', 0xC0, 0x0C,
    0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x78, 0x00, 0x04, 0x5D, 0xB8, 0xD7, 0x0E,
};

constexpr bool response_parses() {
    dns::Answer a;
    return dns::parse_response(kResponse, sizeof(kResponse), 0x1234, a) == dns::Parse::kOk &&
           a.m_count == 1 && a.m_addresses[0] == 0x5DB8'D70Eu && a.m_ttl == 120 &&
           a.m_answers == 2 &&
           dns::parse_response(kResponse, sizeof(kResponse), 0x4321, a) == dns::Parse::kWrongId &&
           dns::parse_response(kResponse, sizeof(kResponse) - 1, 0x1234, a) ==
               dns::Parse::kTooShort;
}
static_assert(response_parses());

constexpr bool name_error() {
    uint8_t m[sizeof(kResponse)] = {};
    for (size_t i = 0; i < sizeof(kResponse); ++i) {
        m[i] = kResponse[i];
    }
    m[3] = 0x83;  // RCODE 3
    dns::Answer a;
    const bool nx = dns::parse_response(m, sizeof(m), 0x1234, a) == dns::Parse::kNameError;
    m[3] = 0x80;
    m[2] = 0x01;  // QR clear: a query, not an answer
    return nx && dns::parse_response(m, sizeof(m), 0x1234, a) == dns::Parse::kNotResponse;
}
static_assert(name_error());

// A compression pointer that points at itself is only skipped, never followed.
constexpr bool pointer_loop_is_bounded() {
    constexpr uint8_t kLoop[] = {0xC0, 0x00};
    return dns::skip_name(kLoop, sizeof(kLoop), 0) == 2 &&
           dns::skip_name(kLoop, 1, 0) == 0;  // a pointer cut short
}
static_assert(pointer_loop_is_bounded());

}  // namespace

}  // namespace valk::net::checks
