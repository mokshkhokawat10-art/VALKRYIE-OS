#pragma once

// IPv4 and Ethernet addresses as text (ROADMAP 12): "10.0.2.15" to a 32-bit
// value in host byte order (10.0.2.15 is 0x0A00020F) and back, a prefix length
// to a netmask, six MAC bytes to "52:54:00:12:34:56". constexpr, shared by the
// kernel and ring-3 programs (both may include include/lib/); checked at compile
// time in kernel/net/net_checks.cpp.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::lib {

// Dotted-quad text: four decimal parts 0-255, at most three digits each, nothing
// else. True with the address in `out`.
[[nodiscard]] constexpr bool parse_ipv4(StringView text, uint32_t& out) {
    uint32_t value = 0;
    size_t i = 0;
    for (size_t part = 0; part < 4; ++part) {
        uint32_t number = 0;
        size_t digits = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            number = number * 10 + static_cast<uint32_t>(text[i] - '0');
            ++digits;
            ++i;
            if (digits > 3 || number > 255) {
                return false;
            }
        }
        if (digits == 0) {
            return false;
        }
        value = (value << 8) | number;
        if (part < 3) {
            if (i >= text.size() || text[i] != '.') {
                return false;
            }
            ++i;
        }
    }
    if (i != text.size()) {
        return false;
    }
    out = value;
    return true;
}

// The netmask of a prefix length 0-32 (24: 255.255.255.0).
[[nodiscard]] constexpr uint32_t prefix_mask(uint32_t prefix) {
    return prefix == 0 ? 0 : prefix >= 32 ? ~uint32_t{0} : ~uint32_t{0} << (32 - prefix);
}

// The prefix length of a netmask, or -1 if its ones are not contiguous.
[[nodiscard]] constexpr int32_t mask_prefix(uint32_t mask) {
    int32_t ones = 0;
    while (ones < 32 && (mask & (uint32_t{1} << (31 - ones))) != 0) {
        ++ones;
    }
    return prefix_mask(static_cast<uint32_t>(ones)) == mask ? ones : -1;
}

// "a.b.c.d/n" (or "a.b.c.d", prefix `default_prefix`). True with both parts.
[[nodiscard]] constexpr bool parse_ipv4_prefix(StringView text, uint32_t default_prefix,
                                               uint32_t& address, uint32_t& prefix) {
    size_t slash = 0;
    while (slash < text.size() && text[slash] != '/') {
        ++slash;
    }
    if (!parse_ipv4(text.substr(0, slash), address)) {
        return false;
    }
    if (slash == text.size()) {
        prefix = default_prefix;
        return default_prefix <= 32;
    }
    uint32_t n = 0;
    size_t digits = 0;
    for (size_t i = slash + 1; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9' || ++digits > 2) {
            return false;
        }
        n = n * 10 + static_cast<uint32_t>(text[i] - '0');
    }
    if (digits == 0 || n > 32) {
        return false;
    }
    prefix = n;
    return true;
}

// An address as text, for "%s": format_ipv4(a).view(). 15 characters at most.
struct Ipv4Text {
    char m_chars[16] = {};
    size_t m_size = 0;
    [[nodiscard]] constexpr StringView view() const { return StringView{m_chars, m_size}; }
};

[[nodiscard]] constexpr Ipv4Text format_ipv4(uint32_t address) {
    Ipv4Text t;
    for (int shift = 24; shift >= 0; shift -= 8) {
        const uint32_t part = (address >> shift) & 0xFF;
        if (part >= 100) {
            t.m_chars[t.m_size++] = static_cast<char>('0' + part / 100);
        }
        if (part >= 10) {
            t.m_chars[t.m_size++] = static_cast<char>('0' + (part / 10) % 10);
        }
        t.m_chars[t.m_size++] = static_cast<char>('0' + part % 10);
        if (shift != 0) {
            t.m_chars[t.m_size++] = '.';
        }
    }
    return t;
}

// Six bytes as "52:54:00:12:34:56".
struct MacText {
    char m_chars[18] = {};
    [[nodiscard]] constexpr StringView view() const { return StringView{m_chars, 17}; }
};

[[nodiscard]] constexpr MacText format_mac(const uint8_t (&bytes)[6]) {
    constexpr char kDigits[] = "0123456789abcdef";
    MacText t;
    for (size_t i = 0; i < 6; ++i) {
        t.m_chars[i * 3] = kDigits[bytes[i] >> 4];
        t.m_chars[i * 3 + 1] = kDigits[bytes[i] & 0xF];
        if (i < 5) {
            t.m_chars[i * 3 + 2] = ':';
        }
    }
    return t;
}

}  // namespace valk::lib
