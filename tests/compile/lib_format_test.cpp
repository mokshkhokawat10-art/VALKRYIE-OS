// Compile-time tests for include/lib/format.hpp (ROADMAP 1.5). Compiled, never
// linked or run, with the i686 and the x86_64 flags (make check-i686,
// make check-x86_64).

#include <stddef.h>
#include <stdint.h>

#include "lib/format.hpp"

namespace {

using valk::lib::format_dec;
using valk::lib::format_hex;
using valk::lib::kMaxDecDigits;
using valk::lib::kMaxHexDigits;
using valk::lib::StringView;

constexpr bool hex_is(uint64_t value, size_t min_digits, StringView expected) {
    char buffer[kMaxHexDigits]{};
    return format_hex(value, min_digits, buffer) == expected;
}

constexpr bool dec_is(uint64_t value, StringView expected) {
    char buffer[kMaxDecDigits]{};
    return format_dec(value, buffer) == expected;
}

// ---- Hexadecimal ----------------------------------------------------------------

static_assert(hex_is(0, 1, "0"));
static_assert(hex_is(0, 0, "0"));  // always at least one digit
static_assert(hex_is(0xF, 1, "F"));
static_assert(hex_is(0x10, 1, "10"));
static_assert(hex_is(0xABCDEF, 1, "ABCDEF"));  // uppercase
static_assert(hex_is(0x36D76289, 8, "36D76289"));
static_assert(hex_is(0x106690, 8, "00106690"));  // zero-padded
static_assert(hex_is(0xABCDEF, 2, "ABCDEF"));  // min_digits never truncates
static_assert(hex_is(0xFFFF'FFFF, 8, "FFFFFFFF"));
static_assert(hex_is(0x1'0000'0000, 8, "100000000"));  // above 32 bits
static_assert(hex_is(UINT64_MAX, 1, "FFFFFFFFFFFFFFFF"));
static_assert(hex_is(0, 16, "0000000000000000"));
static_assert(hex_is(1, 40, "0000000000000001"));  // min_digits capped at 16

// ---- Decimal -------------------------------------------------------------------

static_assert(dec_is(0, "0"));
static_assert(dec_is(7, "7"));
static_assert(dec_is(9, "9"));
static_assert(dec_is(10, "10"));
static_assert(dec_is(100, "100"));
static_assert(dec_is(4294967295, "4294967295"));  // UINT32_MAX
static_assert(dec_is(4294967296, "4294967296"));  // above 32 bits
static_assert(dec_is(UINT64_MAX, "18446744073709551615"));

// ---- The view lies inside the caller's buffer, right-aligned -----------------------

constexpr bool right_aligned_in_buffer() {
    char buffer[24]{};
    const StringView dec = format_dec(123, buffer);
    if (dec.data() != buffer + 21 || dec.end() != buffer + 24) {
        return false;
    }
    char hex_buffer[16]{};
    const StringView hex = format_hex(UINT64_MAX, 1, hex_buffer);
    return hex.data() == hex_buffer && hex.size() == 16;
}
static_assert(right_aligned_in_buffer());

}  // namespace
