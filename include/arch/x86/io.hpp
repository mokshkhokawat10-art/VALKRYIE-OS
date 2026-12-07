#pragma once

// x86 port I/O. The same instructions work in 32-bit and 64-bit mode.

#include <stdint.h>

namespace valk::arch {

inline void outb(uint16_t port, uint8_t value) {
    asm volatile("outb %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

// A port with no device behind it reads as 0xFF.
[[nodiscard]] inline uint8_t inb(uint16_t port) {
    uint8_t value;
    asm volatile("inb %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}

}  // namespace valk::arch
