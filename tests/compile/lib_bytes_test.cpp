// Compile-time tests for include/lib/bytes.hpp, the logic behind memcpy,
// memmove, memset and memcmp (ROADMAP 1.5). Compiled, never linked or run,
// with the i686 and the x86_64 flags (make check-i686, make check-x86_64).

#include <stddef.h>

#include "lib/bytes.hpp"

namespace {

using valk::lib::compare_bytes;
using valk::lib::copy_bytes_backward;
using valk::lib::copy_bytes_forward;
using valk::lib::fill_bytes;
using valk::lib::is_below;
using valk::lib::move_bytes;

enum class Copy { kMove, kForward, kBackward };

// Starts from the 8 bytes "abcdefgh", copies n bytes from offset src to offset
// dst within them, and compares the result with `expected`.
constexpr bool copy_gives(Copy how, size_t dst, size_t src, size_t n, const char (&expected)[9]) {
    unsigned char buffer[8] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'};
    switch (how) {
        case Copy::kMove:
            move_bytes(buffer + dst, buffer + src, n);
            break;
        case Copy::kForward:
            copy_bytes_forward(buffer + dst, buffer + src, n);
            break;
        case Copy::kBackward:
            copy_bytes_backward(buffer + dst, buffer + src, n);
            break;
    }
    for (size_t i = 0; i < 8; ++i) {
        if (buffer[i] != static_cast<unsigned char>(expected[i])) {
            return false;
        }
    }
    return true;
}

constexpr bool move_gives(size_t dst, size_t src, size_t n, const char (&expected)[9]) {
    return copy_gives(Copy::kMove, dst, src, n, expected);
}

// Same idea for fill_bytes: n bytes from offset `at` set to `value`.
constexpr bool fill_gives(size_t at, unsigned char value, size_t n, const char (&expected)[9]) {
    unsigned char buffer[8] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'};
    fill_bytes(buffer + at, value, n);
    for (size_t i = 0; i < 8; ++i) {
        if (buffer[i] != static_cast<unsigned char>(expected[i])) {
            return false;
        }
    }
    return true;
}

// compare_bytes on two 3-byte arrays, looking at the first n bytes.
constexpr int compare3(unsigned char a0, unsigned char a1, unsigned char a2, unsigned char b0,
                       unsigned char b1, unsigned char b2, size_t n) {
    const unsigned char a[3] = {a0, a1, a2};
    const unsigned char b[3] = {b0, b1, b2};
    return compare_bytes(a, b, n);
}

constexpr bool is_below_orders_addresses() {
    const unsigned char buffer[2] = {};
    return is_below(buffer, buffer + 1) && !is_below(buffer + 1, buffer) &&
           !is_below(buffer, buffer);
}

// ---- move_bytes (memcpy, memmove) ------------------------------------------------

static_assert(move_gives(0, 4, 4, "efghefgh"));  // disjoint
static_assert(move_gives(0, 2, 4, "cdefefgh"));  // overlap, dst below src
static_assert(move_gives(2, 0, 4, "ababcdgh"));  // overlap, dst above src
static_assert(move_gives(0, 1, 7, "bcdefghh"));  // whole buffer, shift down by one
static_assert(move_gives(1, 0, 7, "aabcdefg"));  // whole buffer, shift up by one
static_assert(move_gives(3, 3, 5, "abcdefgh"));  // dst == src: unchanged
static_assert(move_gives(5, 0, 0, "abcdefgh"));  // n == 0: nothing written
static_assert(move_gives(8, 0, 0, "abcdefgh"));  // n == 0 at one past the end
static_assert(move_gives(7, 0, 1, "abcdefga"));  // last byte only
static_assert(move_gives(0, 0, 8, "abcdefgh"));  // whole buffer onto itself

// Why the direction matters: each one-way copy smears an overlap the wrong way.
static_assert(copy_gives(Copy::kForward, 2, 0, 4, "abababgh"));
static_assert(copy_gives(Copy::kBackward, 0, 2, 4, "efefefgh"));
static_assert(copy_gives(Copy::kForward, 0, 2, 4, "cdefefgh"));
static_assert(copy_gives(Copy::kBackward, 2, 0, 4, "ababcdgh"));

static_assert(is_below_orders_addresses());

// ---- fill_bytes (memset) --------------------------------------------------------

static_assert(fill_gives(2, 'x', 3, "abxxxfgh"));
static_assert(fill_gives(0, 'z', 8, "zzzzzzzz"));
static_assert(fill_gives(7, 'x', 1, "abcdefgx"));  // last byte only
static_assert(fill_gives(4, 'x', 0, "abcdefgh"));  // n == 0
static_assert(fill_gives(8, 'x', 0, "abcdefgh"));  // n == 0 at one past the end

// ---- compare_bytes (memcmp) -------------------------------------------------------

static_assert(compare3(1, 2, 3, 1, 2, 3, 3) == 0);
static_assert(compare3(1, 2, 3, 1, 2, 4, 3) < 0);
static_assert(compare3(1, 2, 4, 1, 2, 3, 3) > 0);
static_assert(compare3(1, 2, 3, 1, 2, 4, 2) == 0);  // only the first n bytes count
static_assert(compare3(1, 2, 3, 9, 9, 9, 0) == 0);  // n == 0: equal
static_assert(compare3(5, 1, 0, 5, 0, 0xFF, 3) > 0);  // the first difference decides
static_assert(compare3(0x80, 0, 0, 0x7F, 0, 0, 1) > 0);  // unsigned: 0x80 > 0x7F
static_assert(compare3(0x00, 0, 0, 0xFF, 0, 0, 1) < 0);

}  // namespace
