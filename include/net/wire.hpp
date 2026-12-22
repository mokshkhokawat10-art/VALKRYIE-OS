#pragma once

// Network wire formats (ROADMAP 12.1-12.8, ARCHITECTURE.md §7): Ethernet II,
// ARP, IPv4, ICMP, UDP and TCP headers as byte offsets, network byte order
// read and written byte by byte (no packed structs, no alignment assumed), the
// Internet checksum, and parsers that check every length before they read.
// constexpr throughout; kernel/net/net_checks.cpp runs them on sample packets
// at compile time. Sources: RFC 791 (IPv4), 792 (ICMP), 768 (UDP), 793 and 9293
// (TCP), 826 (ARP), 1071 (checksum), IEEE 802.3 (Ethernet II framing).

#include <stddef.h>
#include <stdint.h>

namespace valk::net::wire {

// ---- Byte order -------------------------------------------------------------------------------

[[nodiscard]] constexpr uint16_t load16(const uint8_t* p) {
    return static_cast<uint16_t>((uint32_t{p[0]} << 8) | p[1]);
}

[[nodiscard]] constexpr uint32_t load32(const uint8_t* p) {
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
}

constexpr void store16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v);
}

constexpr void store32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}

// ---- The Internet checksum (RFC 1071) ---------------------------------------------------------
//
// sum() adds 16-bit big-endian words (an odd last byte padded with zero) to a
// running 32-bit sum; finish() folds the carries and complements. A header
// whose checksum field is filled in sums to 0xFFFF: finish() of it is 0.

[[nodiscard]] constexpr uint32_t sum(const uint8_t* data, size_t size, uint32_t running = 0) {
    size_t i = 0;
    for (; i + 1 < size; i += 2) {
        running += (uint32_t{data[i]} << 8) | data[i + 1];
        if ((running & 0x8000'0000u) != 0) {  // fold early: no overflow on any length
            running = (running & 0xFFFF) + (running >> 16);
        }
    }
    if (i < size) {
        running += uint32_t{data[i]} << 8;
    }
    return running;
}

[[nodiscard]] constexpr uint16_t finish(uint32_t running) {
    while ((running >> 16) != 0) {
        running = (running & 0xFFFF) + (running >> 16);
    }
    return static_cast<uint16_t>(~running & 0xFFFF);
}

// The pseudo-header of UDP and TCP over IPv4: addresses, protocol, length.
[[nodiscard]] constexpr uint32_t pseudo_sum(uint32_t source, uint32_t destination,
                                            uint8_t protocol, uint16_t length) {
    return (source >> 16) + (source & 0xFFFF) + (destination >> 16) + (destination & 0xFFFF) +
           protocol + length;
}

// ---- Ethernet II ------------------------------------------------------------------------------

inline constexpr size_t kMacBytes = 6;
inline constexpr size_t kEthernetHeader = 14;  // destination, source, type
inline constexpr size_t kEthernetMinFrame = 60;  // without the CRC; shorter frames are padded
inline constexpr size_t kEthernetMaxFrame = 1514;
inline constexpr size_t kMtu = 1500;
inline constexpr uint16_t kEtherTypeIpv4 = 0x0800;
inline constexpr uint16_t kEtherTypeArp = 0x0806;

inline constexpr size_t kEthDestination = 0;
inline constexpr size_t kEthSource = 6;
inline constexpr size_t kEthType = 12;

// ---- ARP over Ethernet for IPv4 (RFC 826) -----------------------------------------------------

inline constexpr size_t kArpBytes = 28;
inline constexpr uint16_t kArpRequest = 1;
inline constexpr uint16_t kArpReply = 2;

struct ArpPacket {
    uint16_t m_operation = 0;
    uint8_t m_sender_mac[kMacBytes] = {};
    uint32_t m_sender_ip = 0;
    uint8_t m_target_mac[kMacBytes] = {};
    uint32_t m_target_ip = 0;
};

// An ARP packet for Ethernet and IPv4 (hardware type 1, protocol 0x0800, sizes
// 6 and 4). False for anything else or too short.
[[nodiscard]] constexpr bool parse_arp(const uint8_t* p, size_t size, ArpPacket& out) {
    if (size < kArpBytes || load16(p) != 1 || load16(p + 2) != kEtherTypeIpv4 || p[4] != 6 ||
        p[5] != 4) {
        return false;
    }
    out.m_operation = load16(p + 6);
    for (size_t i = 0; i < kMacBytes; ++i) {
        out.m_sender_mac[i] = p[8 + i];
        out.m_target_mac[i] = p[18 + i];
    }
    out.m_sender_ip = load32(p + 14);
    out.m_target_ip = load32(p + 24);
    return true;
}

constexpr void build_arp(uint8_t* p, const ArpPacket& a) {
    store16(p, 1);
    store16(p + 2, kEtherTypeIpv4);
    p[4] = 6;
    p[5] = 4;
    store16(p + 6, a.m_operation);
    for (size_t i = 0; i < kMacBytes; ++i) {
        p[8 + i] = a.m_sender_mac[i];
        p[18 + i] = a.m_target_mac[i];
    }
    store32(p + 14, a.m_sender_ip);
    store32(p + 24, a.m_target_ip);
}

// ---- IPv4 (RFC 791) ---------------------------------------------------------------------------

inline constexpr size_t kIpv4Header = 20;  // without options
inline constexpr uint8_t kProtocolIcmp = 1;
inline constexpr uint8_t kProtocolTcp = 6;
inline constexpr uint8_t kProtocolUdp = 17;
inline constexpr uint16_t kFlagDontFragment = 0x4000;
inline constexpr uint16_t kFlagMoreFragments = 0x2000;
inline constexpr uint16_t kFragmentOffsetMask = 0x1FFF;
inline constexpr uint8_t kDefaultTtl = 64;
inline constexpr uint32_t kBroadcast = 0xFFFF'FFFFu;

struct Ipv4Header {
    uint8_t m_header_bytes = kIpv4Header;  // 20-60
    uint8_t m_tos = 0;
    uint16_t m_total_length = 0;  // header and payload
    uint16_t m_id = 0;
    uint16_t m_flags_fragment = 0;
    uint8_t m_ttl = kDefaultTtl;
    uint8_t m_protocol = 0;
    uint32_t m_source = 0;
    uint32_t m_destination = 0;

    [[nodiscard]] constexpr bool fragment() const {
        return (m_flags_fragment & (kFlagMoreFragments | kFragmentOffsetMask)) != 0;
    }
};

enum class Ipv4Check : uint8_t {
    kOk,
    kTooShort,         // less than a header, or than the header says
    kBadVersion,       // not 4
    kBadHeaderLength,  // IHL below 5
    kBadTotalLength,   // shorter than the header, or longer than the frame
    kBadChecksum,
};

// The header of the packet at `p`, `size` bytes as received (an Ethernet
// payload may carry padding after the packet: the total length decides).
[[nodiscard]] constexpr Ipv4Check parse_ipv4(const uint8_t* p, size_t size, Ipv4Header& out) {
    if (size < kIpv4Header) {
        return Ipv4Check::kTooShort;
    }
    if ((p[0] >> 4) != 4) {
        return Ipv4Check::kBadVersion;
    }
    const size_t header = size_t{p[0] & 0x0Fu} * 4;
    if (header < kIpv4Header) {
        return Ipv4Check::kBadHeaderLength;
    }
    if (header > size) {
        return Ipv4Check::kTooShort;
    }
    const uint16_t total = load16(p + 2);
    if (total < header || total > size) {
        return Ipv4Check::kBadTotalLength;
    }
    if (finish(sum(p, header)) != 0) {
        return Ipv4Check::kBadChecksum;
    }
    out.m_header_bytes = static_cast<uint8_t>(header);
    out.m_tos = p[1];
    out.m_total_length = total;
    out.m_id = load16(p + 4);
    out.m_flags_fragment = load16(p + 6);
    out.m_ttl = p[8];
    out.m_protocol = p[9];
    out.m_source = load32(p + 12);
    out.m_destination = load32(p + 16);
    return Ipv4Check::kOk;
}

// A 20-byte header without options, its checksum computed.
constexpr void build_ipv4(uint8_t* p, const Ipv4Header& h) {
    p[0] = 0x45;
    p[1] = h.m_tos;
    store16(p + 2, h.m_total_length);
    store16(p + 4, h.m_id);
    store16(p + 6, h.m_flags_fragment);
    p[8] = h.m_ttl;
    p[9] = h.m_protocol;
    store16(p + 10, 0);
    store32(p + 12, h.m_source);
    store32(p + 16, h.m_destination);
    store16(p + 10, finish(sum(p, kIpv4Header)));
}

// ---- ICMP (RFC 792) ---------------------------------------------------------------------------

inline constexpr size_t kIcmpHeader = 8;  // type, code, checksum, identifier, sequence
inline constexpr uint8_t kIcmpEchoReply = 0;
inline constexpr uint8_t kIcmpUnreachable = 3;
inline constexpr uint8_t kIcmpEchoRequest = 8;
inline constexpr uint8_t kIcmpTimeExceeded = 11;
inline constexpr uint8_t kIcmpCodePortUnreachable = 3;

// ---- UDP (RFC 768) ----------------------------------------------------------------------------

inline constexpr size_t kUdpHeader = 8;  // source port, destination port, length, checksum

// ---- TCP (RFC 793, 9293) ----------------------------------------------------------------------

inline constexpr size_t kTcpHeader = 20;  // without options
inline constexpr size_t kTcpMaxHeader = 60;
inline constexpr uint8_t kTcpFin = 0x01;
inline constexpr uint8_t kTcpSyn = 0x02;
inline constexpr uint8_t kTcpRst = 0x04;
inline constexpr uint8_t kTcpPsh = 0x08;
inline constexpr uint8_t kTcpAck = 0x10;
inline constexpr uint8_t kTcpUrg = 0x20;
inline constexpr uint8_t kTcpOptionEnd = 0;
inline constexpr uint8_t kTcpOptionNop = 1;
inline constexpr uint8_t kTcpOptionMss = 2;

struct TcpHeader {
    uint16_t m_source_port = 0;
    uint16_t m_destination_port = 0;
    uint32_t m_sequence = 0;
    uint32_t m_acknowledgment = 0;
    uint8_t m_header_bytes = kTcpHeader;
    uint8_t m_flags = 0;
    uint16_t m_window = 0;
    uint16_t m_mss = 0;  // the MSS option's value; 0: none
};

// The segment's header at `p`, `size` bytes of segment. False if the data
// offset is below 5 or past the segment, or an option runs past the header.
// Options other than MSS are skipped.
[[nodiscard]] constexpr bool parse_tcp(const uint8_t* p, size_t size, TcpHeader& out) {
    if (size < kTcpHeader) {
        return false;
    }
    const size_t header = static_cast<size_t>(p[12] >> 4) * 4;
    if (header < kTcpHeader || header > size) {
        return false;
    }
    out.m_source_port = load16(p);
    out.m_destination_port = load16(p + 2);
    out.m_sequence = load32(p + 4);
    out.m_acknowledgment = load32(p + 8);
    out.m_header_bytes = static_cast<uint8_t>(header);
    out.m_flags = static_cast<uint8_t>(p[13] & 0x3F);
    out.m_window = load16(p + 14);
    out.m_mss = 0;
    size_t i = kTcpHeader;
    while (i < header) {
        const uint8_t kind = p[i];
        if (kind == kTcpOptionEnd) {
            break;
        }
        if (kind == kTcpOptionNop) {
            ++i;
            continue;
        }
        if (i + 1 >= header) {
            return false;
        }
        const size_t length = p[i + 1];
        if (length < 2 || i + length > header) {
            return false;
        }
        if (kind == kTcpOptionMss && length == 4) {
            out.m_mss = load16(p + i + 2);
        }
        i += length;
    }
    return true;
}

// A header, with the MSS option if h.m_mss is not 0; returns its length (20
// or 24). The checksum field is left 0: it covers the pseudo-header and the
// payload, which the caller adds.
constexpr size_t build_tcp(uint8_t* p, const TcpHeader& h) {
    const size_t header = h.m_mss != 0 ? kTcpHeader + 4 : kTcpHeader;
    store16(p, h.m_source_port);
    store16(p + 2, h.m_destination_port);
    store32(p + 4, h.m_sequence);
    store32(p + 8, h.m_acknowledgment);
    p[12] = static_cast<uint8_t>((header / 4) << 4);
    p[13] = h.m_flags;
    store16(p + 14, h.m_window);
    store16(p + 16, 0);
    store16(p + 18, 0);
    if (h.m_mss != 0) {
        p[20] = kTcpOptionMss;
        p[21] = 4;
        store16(p + 22, h.m_mss);
    }
    return header;
}

// Sequence-number comparisons modulo 2^32 (RFC 793 3.3).
[[nodiscard]] constexpr bool seq_lt(uint32_t a, uint32_t b) {
    return static_cast<int32_t>(a - b) < 0;
}
[[nodiscard]] constexpr bool seq_le(uint32_t a, uint32_t b) {
    return static_cast<int32_t>(a - b) <= 0;
}

}  // namespace valk::net::wire
