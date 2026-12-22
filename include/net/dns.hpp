#pragma once

// DNS messages (ROADMAP 12.9, RFC 1035): a standard query for the A records of
// a name, and the parts of a response a stub resolver needs. constexpr, with
// every offset checked against the message's size before it is read; compression
// pointers are followed only to skip names, with a bound on the hops.
// kernel/net/net_checks.cpp parses sample responses at compile time.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "net/wire.hpp"

namespace valk::net::dns {

inline constexpr uint16_t kPort = 53;
inline constexpr size_t kHeader = 12;
inline constexpr size_t kMaxMessage = 512;  // over UDP, without EDNS (RFC 1035 4.2.1)
inline constexpr size_t kMaxName = 253;     // as text, without a trailing dot
inline constexpr size_t kMaxLabel = 63;
inline constexpr uint16_t kTypeA = 1;
inline constexpr uint16_t kTypeCname = 5;
inline constexpr uint16_t kClassIn = 1;
inline constexpr uint16_t kFlagResponse = 0x8000;
inline constexpr uint16_t kFlagTruncated = 0x0200;
inline constexpr uint16_t kFlagRecursionDesired = 0x0100;
inline constexpr uint8_t kRcodeNameError = 3;  // NXDOMAIN
inline constexpr size_t kMaxAddresses = 4;

[[nodiscard]] constexpr bool label_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_';
}

// Whether `name` is a host name this resolver will ask for: labels of 1-63
// letters, digits, '-' or '_', separated by dots, 253 characters at most, one
// trailing dot allowed.
[[nodiscard]] constexpr bool valid_name(lib::StringView name) {
    if (!name.empty() && name[name.size() - 1] == '.') {
        name = name.substr(0, name.size() - 1);
    }
    if (name.empty() || name.size() > kMaxName) {
        return false;
    }
    size_t label = 0;
    for (size_t i = 0; i < name.size(); ++i) {
        if (name[i] == '.') {
            if (label == 0) {
                return false;
            }
            label = 0;
        } else if (!label_char(name[i]) || ++label > kMaxLabel) {
            return false;
        }
    }
    return label != 0;
}

// A query with id `id` for type `type` records of `name` into `out` (at least
// kMaxMessage bytes). Returns its length, or 0 for a name valid_name() refuses.
[[nodiscard]] constexpr size_t build_query(uint8_t* out, uint16_t id, lib::StringView name,
                                           uint16_t type = kTypeA) {
    if (!valid_name(name)) {
        return 0;
    }
    if (name[name.size() - 1] == '.') {
        name = name.substr(0, name.size() - 1);
    }
    wire::store16(out, id);
    wire::store16(out + 2, kFlagRecursionDesired);
    wire::store16(out + 4, 1);  // one question
    wire::store16(out + 6, 0);
    wire::store16(out + 8, 0);
    wire::store16(out + 10, 0);
    size_t at = kHeader;
    size_t start = 0;
    for (size_t i = 0; i <= name.size(); ++i) {
        if (i == name.size() || name[i] == '.') {
            out[at++] = static_cast<uint8_t>(i - start);
            for (size_t j = start; j < i; ++j) {
                out[at++] = static_cast<uint8_t>(name[j]);
            }
            start = i + 1;
        }
    }
    out[at++] = 0;
    wire::store16(out + at, type);
    wire::store16(out + at + 2, kClassIn);
    return at + 4;
}

// The offset just past the name at `offset`, or 0 if it runs off the message,
// has a reserved label type or more than 128 labels. A compression pointer
// ends the name in place.
[[nodiscard]] constexpr size_t skip_name(const uint8_t* msg, size_t size, size_t offset) {
    for (int labels = 0; labels < 128; ++labels) {
        if (offset >= size) {
            return 0;
        }
        const uint8_t length = msg[offset];
        if (length == 0) {
            return offset + 1;
        }
        if ((length & 0xC0) == 0xC0) {
            return offset + 2 <= size ? offset + 2 : 0;
        }
        if ((length & 0xC0) != 0) {
            return 0;
        }
        offset += 1 + size_t{length};
    }
    return 0;
}

enum class Parse : uint8_t {
    kOk,
    kTooShort,        // shorter than its header or than its counts need
    kNotResponse,     // QR clear
    kWrongId,         // not the answer to our query
    kTruncated,       // TC set: the answer did not fit 512 bytes (no TCP fallback)
    kBadName,         // a malformed name
    kNameError,       // NXDOMAIN: the name does not exist
    kServerFailure,   // another RCODE
    kNoAddress,       // the name exists, but has no A record
};

[[nodiscard]] constexpr lib::StringView parse_name(Parse p) {
    switch (p) {
    case Parse::kOk:
        return "ok";
    case Parse::kTooShort:
        return "message too short";
    case Parse::kNotResponse:
        return "not a response";
    case Parse::kWrongId:
        return "wrong id";
    case Parse::kTruncated:
        return "truncated response";
    case Parse::kBadName:
        return "malformed name";
    case Parse::kNameError:
        return "no such name (NXDOMAIN)";
    case Parse::kServerFailure:
        return "server failure";
    case Parse::kNoAddress:
        return "no address record";
    }
    return "unknown";
}

struct Answer {
    uint32_t m_addresses[kMaxAddresses] = {};
    size_t m_count = 0;
    uint32_t m_ttl = 0;     // the smallest TTL of the A records, seconds
    uint16_t m_answers = 0; // the answer section's records (CNAMEs included)
    uint8_t m_rcode = 0;
};

// The A records (class IN, 4 bytes of data) of the answer section of the
// response at `msg` to query `id`. CNAME records are skipped; the A records of
// the name they lead to follow them in a recursive server's answer.
[[nodiscard]] constexpr Parse parse_response(const uint8_t* msg, size_t size, uint16_t id,
                                             Answer& out) {
    out = Answer{};
    if (size < kHeader) {
        return Parse::kTooShort;
    }
    const uint16_t flags = wire::load16(msg + 2);
    if ((flags & kFlagResponse) == 0) {
        return Parse::kNotResponse;
    }
    if (wire::load16(msg) != id) {
        return Parse::kWrongId;
    }
    out.m_rcode = static_cast<uint8_t>(flags & 0x0F);
    if (out.m_rcode == kRcodeNameError) {
        return Parse::kNameError;
    }
    if (out.m_rcode != 0) {
        return Parse::kServerFailure;
    }
    if ((flags & kFlagTruncated) != 0) {
        return Parse::kTruncated;
    }
    const uint16_t questions = wire::load16(msg + 4);
    out.m_answers = wire::load16(msg + 6);
    size_t at = kHeader;
    for (uint16_t q = 0; q < questions; ++q) {
        at = skip_name(msg, size, at);
        if (at == 0) {
            return Parse::kBadName;
        }
        if (at + 4 > size) {
            return Parse::kTooShort;
        }
        at += 4;
    }
    bool have_ttl = false;
    for (uint16_t a = 0; a < out.m_answers; ++a) {
        at = skip_name(msg, size, at);
        if (at == 0) {
            return Parse::kBadName;
        }
        if (at + 10 > size) {
            return Parse::kTooShort;
        }
        const uint16_t type = wire::load16(msg + at);
        const uint16_t record_class = wire::load16(msg + at + 2);
        const uint32_t ttl = wire::load32(msg + at + 4);
        const uint16_t length = wire::load16(msg + at + 8);
        at += 10;
        if (at + length > size) {
            return Parse::kTooShort;
        }
        if (type == kTypeA && record_class == kClassIn && length == 4 &&
            out.m_count < kMaxAddresses) {
            out.m_addresses[out.m_count++] = wire::load32(msg + at);
            out.m_ttl = !have_ttl || ttl < out.m_ttl ? ttl : out.m_ttl;
            have_ttl = true;
        }
        at += length;
    }
    return out.m_count != 0 ? Parse::kOk : Parse::kNoAddress;
}

}  // namespace valk::net::dns
