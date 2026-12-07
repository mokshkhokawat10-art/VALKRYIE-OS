#pragma once

// Integers as text, without a format string (the formatter arrives in ROADMAP
// 2.1). The digits are written right-aligned into an array the caller owns,
// whose size is part of its type, so nothing can be written past its end. The
// result is a view of the digits inside that array: valid as long as the array.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::lib {

inline constexpr size_t kMaxHexDigits = 16;  // FFFFFFFFFFFFFFFF
inline constexpr size_t kMaxDecDigits = 20;  // 18446744073709551615

// Uppercase hexadecimal without a prefix, zero-padded to at least min_digits
// digits (at most kMaxHexDigits). Zero is "0".
template <size_t N>
[[nodiscard]] constexpr StringView format_hex(uint64_t value, size_t min_digits,
                                              char (&buffer)[N]) {
    static_assert(N >= kMaxHexDigits, "format_hex: the buffer must hold 16 digits");
    constexpr char kDigits[] = "0123456789ABCDEF";
    if (min_digits > kMaxHexDigits) {
        min_digits = kMaxHexDigits;
    }
    size_t pos = N;
    size_t count = 0;
    do {
        buffer[--pos] = kDigits[value & 0xF];
        value >>= 4;
        ++count;
    } while (value != 0 || count < min_digits);
    return StringView{buffer + pos, N - pos};
}

// Decimal. Division by the constant 10 compiles inline on i686: no libgcc
// helper (checked 2026-12-06).
template <size_t N>
[[nodiscard]] constexpr StringView format_dec(uint64_t value, char (&buffer)[N]) {
    static_assert(N >= kMaxDecDigits, "format_dec: the buffer must hold 20 digits");
    size_t pos = N;
    do {
        buffer[--pos] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0);
    return StringView{buffer + pos, N - pos};
}

}  // namespace valk::lib
