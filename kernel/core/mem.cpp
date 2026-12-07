// C runtime memory functions. GCC may emit calls to them even in freestanding
// code (CLAUDE.md). They wrap the constexpr routines in lib/bytes.hpp, which the
// compile-time tests cover. The boot tests check that this object contains no
// call instruction: GCC must not turn a loop back into a call to these functions.

#include "lib/bytes.hpp"

namespace {

unsigned char* bytes(void* pointer) {
    return static_cast<unsigned char*>(pointer);
}

const unsigned char* bytes(const void* pointer) {
    return static_cast<const unsigned char*>(pointer);
}

}  // namespace

extern "C" {

// Overlapping ranges are undefined behaviour for memcpy in C. Here they are
// copied correctly, as memmove does, for the cost of one address comparison.
void* memcpy(void* dst, const void* src, size_t n) {
    valk::lib::move_bytes(bytes(dst), bytes(src), n);
    return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
    valk::lib::move_bytes(bytes(dst), bytes(src), n);
    return dst;
}

// As in C, value is converted to unsigned char: only its low 8 bits are used.
void* memset(void* dst, int value, size_t n) {
    valk::lib::fill_bytes(bytes(dst), static_cast<unsigned char>(value), n);
    return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
    return valk::lib::compare_bytes(bytes(a), bytes(b), n);
}

}  // extern "C"
