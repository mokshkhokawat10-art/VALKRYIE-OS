#pragma once

// x86 port I/O. The same instructions work in 32-bit and 64-bit mode.

#include <stddef.h>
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

// 16-bit port I/O (the ACPI power-management control register, ROADMAP 5.3;
// the ATA data register, ROADMAP 9.2).
inline void outw(uint16_t port, uint16_t value) {
    asm volatile("outw %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

[[nodiscard]] inline uint16_t inw(uint16_t port) {
    uint16_t value;
    asm volatile("inw %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}

// 32-bit port I/O (PCI configuration mechanism #1 at 0xCF8/0xCFC, the ACPI
// power-management timer, ROADMAP 10.1, 10.6).
inline void outl(uint16_t port, uint32_t value) {
    asm volatile("outl %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

[[nodiscard]] inline uint32_t inl(uint16_t port) {
    uint32_t value;
    asm volatile("inl %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}

// Reads `count` 16-bit words from `port` into `buffer` (rep insw: the ATA data
// register, ROADMAP 9.2). `buffer` needs room for 2 * count bytes and may be
// unaligned.
inline void insw(uint16_t port, void* buffer, size_t count) {
    asm volatile("rep insw" : "+D"(buffer), "+c"(count) : "d"(port) : "memory");
}

// Port 0x80 takes the BIOS POST codes; nothing reads it after boot.
inline constexpr uint16_t kIoDelayPort = 0x80;

// A short delay, about 1 µs, for devices that need time between accesses (the
// 8259 PIC during its initialization): one write to the POST port.
inline void io_wait() {
    outb(kIoDelayPort, 0);
}

}  // namespace valk::arch
