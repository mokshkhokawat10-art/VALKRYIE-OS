#pragma once

// Numbers from text (ROADMAP 9.7.2), for the shell and ring-3 programs alike.

#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::lib {

// A decimal number. False, `out` unchanged, if `text` is empty, has another
// character, or overflows.
[[nodiscard]] constexpr bool parse_unsigned(StringView text, uint64_t& out) {
    if (text.empty()) {
        return false;
    }
    uint64_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return false;
        }
        const auto digit = static_cast<uint64_t>(c - '0');
        if (value > (UINT64_MAX - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }
    out = value;
    return true;
}

}  // namespace valk::lib
