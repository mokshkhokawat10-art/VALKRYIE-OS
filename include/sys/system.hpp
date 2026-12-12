#pragma once

// System information and control services (ROADMAP 5.1, 5.3, 5.6): memory,
// time, version, CPU, the real-time clock, reboot and shutdown.

#include <stdint.h>

#include "sys/types.hpp"

namespace valk::sys {

struct MemoryInfo {
    uint64_t m_available_bytes = 0;  // RAM the boot loader reported free, all of it
    uint64_t m_managed_bytes = 0;    // RAM the frame allocator manages (below 4 GiB)
    uint64_t m_free_bytes = 0;       // of those, not allocated
    uint64_t m_ignored_bytes = 0;    // available RAM above the managed range
    uint64_t m_page_size = 0;
    uint64_t m_heap_mapped_bytes = 0;  // the kernel heap's pages
    uint64_t m_heap_used_bytes = 0;    // in allocated blocks, headers included
    uint64_t m_heap_allocations = 0;   // blocks allocated now
    uint64_t m_heap_failures = 0;      // allocations refused so far
};

[[nodiscard]] Status memory_info(MemoryInfo& out);

struct TimeInfo {
    uint64_t m_uptime_ms = 0;
    uint64_t m_ticks = 0;          // timer interrupts since boot
    uint64_t m_tick_millihz = 0;   // their rate, in thousandths of a hertz
};

[[nodiscard]] Status time_info(TimeInfo& out);

// Milliseconds since the timer started.
[[nodiscard]] uint64_t uptime_ms();

struct VersionInfo {
    char m_name[24] = {};          // "VALKRYIE OS"
    char m_version[16] = {};       // "0.1.0"
    char m_architecture[32] = {};  // "x86_64, 64-bit long mode"
    char m_compiler[48] = {};      // the compiler that built the kernel
    char m_build_date[24] = {};    // "Dec 11 2026 12:34:56"
    char m_firmware[8] = {};       // what booted it: "BIOS" or "UEFI"
};

[[nodiscard]] Status version(VersionInfo& out);

// A calendar date and time of day, as the real-time clock keeps it (on a PC
// and in QEMU, usually UTC).
struct DateTime {
    uint16_t m_year = 0;    // e.g. 2026
    uint8_t m_month = 0;    // 1-12
    uint8_t m_day = 0;      // 1-31
    uint8_t m_hour = 0;     // 0-23
    uint8_t m_minute = 0;   // 0-59
    uint8_t m_second = 0;   // 0-59
    uint8_t m_weekday = 0;  // 0 = Sunday
};

// kUnsupported if the RTC is absent or gave an impossible date.
[[nodiscard]] Status date_time(DateTime& out);

// CPU features the kernel reports, bits of CpuInfo::m_features.
inline constexpr uint32_t kCpuFpu = 1u << 0;
inline constexpr uint32_t kCpuTsc = 1u << 1;
inline constexpr uint32_t kCpuPae = 1u << 2;
inline constexpr uint32_t kCpuApic = 1u << 3;
inline constexpr uint32_t kCpuSse = 1u << 4;
inline constexpr uint32_t kCpuSse2 = 1u << 5;
inline constexpr uint32_t kCpuSse3 = 1u << 6;
inline constexpr uint32_t kCpuX2Apic = 1u << 7;
inline constexpr uint32_t kCpuRdrand = 1u << 8;
inline constexpr uint32_t kCpuHypervisor = 1u << 9;
inline constexpr uint32_t kCpuNx = 1u << 10;
inline constexpr uint32_t kCpuPage1G = 1u << 11;
inline constexpr uint32_t kCpuLongMode = 1u << 12;

struct CpuInfo {
    char m_vendor[13] = {};  // "GenuineIntel", "AuthenticAMD", ...
    char m_brand[49] = {};   // the brand string; empty if the CPU has none
    uint32_t m_family = 0;
    uint32_t m_model = 0;
    uint32_t m_stepping = 0;
    uint32_t m_features = 0;  // kCpu... bits
};

[[nodiscard]] Status cpu_info(CpuInfo& out);

// Resets the machine: the keyboard controller's reset line, and a triple fault
// if that does not work.
[[noreturn]] void reboot();

// Powers the machine off through the mechanisms the kernel knows (the ACPI
// power-management ports of QEMU, Bochs and VirtualBox; real ACPI is P2). If
// the machine is still on afterwards, stops the CPU with interrupts off.
[[noreturn]] void shutdown();

}  // namespace valk::sys
