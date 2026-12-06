#pragma once

// x86 port I/O. The same instructions work in 32-bit and 64-bit mode.

#include <stdint.h>

namespace valk::arch {

inline void outb(uint16_t port, uint8_t value) {
    asm volatile("outb %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

}  // namespace valk::arch
