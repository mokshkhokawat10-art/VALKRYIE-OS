#pragma once

// Byte-range routines behind the C runtime functions memcpy, memmove, memset
// and memcmp (defined in kernel/core/mem.cpp as thin wrappers). constexpr, so
// tests/compile/ checks them in both modes.

#include <stddef.h>
#include <stdint.h>

namespace valk::lib {

// Copies n bytes, lowest address first. Correct for overlapping ranges only
// when dst is below src.
constexpr void copy_bytes_forward(unsigned char* dst, const unsigned char* src, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        dst[i] = src[i];
    }
}

// Copies n bytes, highest address first. Correct for overlapping ranges only
// when dst is above src.
constexpr void copy_bytes_backward(unsigned char* dst, const unsigned char* src, size_t n) {
    for (size_t i = n; i > 0; --i) {
        dst[i - 1] = src[i - 1];
    }
}

// True if a is at a lower address than b. A constant expression may compare
// only pointers into the same array; at run time the addresses are compared
// as integers, which is defined for any two pointers.
constexpr bool is_below(const unsigned char* a, const unsigned char* b) {
    if (__builtin_is_constant_evaluated()) {
        return a < b;
    }
    return reinterpret_cast<uintptr_t>(a) < reinterpret_cast<uintptr_t>(b);
}

// Copies n bytes so that dst holds src's original bytes even when the ranges
// overlap: forward when dst is below src, backward when it is above, nothing
// when they are the same.
constexpr void move_bytes(unsigned char* dst, const unsigned char* src, size_t n) {
    if (is_below(dst, src)) {
        copy_bytes_forward(dst, src, n);
    } else if (dst != src) {
        copy_bytes_backward(dst, src, n);
    }
}

constexpr void fill_bytes(unsigned char* dst, unsigned char value, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        dst[i] = value;
    }
}

// Negative, zero or positive as the first differing byte of a is below, equal
// to or above b's, comparing bytes as unsigned char (as C's memcmp does).
constexpr int compare_bytes(const unsigned char* a, const unsigned char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) {
            return a[i] < b[i] ? -1 : 1;
        }
    }
    return 0;
}

}  // namespace valk::lib

// The C runtime functions GCC may call even in freestanding code (CLAUDE.md).
extern "C" {
void* memcpy(void* dst, const void* src, size_t n);
void* memmove(void* dst, const void* src, size_t n);
void* memset(void* dst, int value, size_t n);
int memcmp(const void* a, const void* b, size_t n);
}
