// The system information and control services of include/sys/system.hpp
// (ROADMAP 5.1, 5.3, 5.6).

#include <stddef.h>
#include <stdint.h>

#include "acpi/power.hpp"
#include "arch/x86/cpu.hpp"
#include "arch/x86/cpuid.hpp"
#include "boot/boot_info.hpp"
#include "core/log.hpp"
#include "core/version.hpp"
#include "drivers/power.hpp"
#include "drivers/rtc.hpp"
#include "fs/mounts.hpp"
#include "fs/node.hpp"
#include "memory/frame_bitmap.hpp"
#include "memory/heap.hpp"
#include "memory/pmm.hpp"
#include "sys/system.hpp"
#include "time/timer.hpp"

namespace valk::sys {

namespace {

constexpr lib::StringView kArchitecture = "x86_64, 64-bit long mode";
constexpr lib::StringView kCompiler = "GCC " __VERSION__;
constexpr lib::StringView kBuildDate = __DATE__ " " __TIME__;

// CPUID leaf 1 and 0x80000001 feature bits.
struct FeatureBit {
    uint32_t m_register_bit;
    uint32_t m_flag;
};

constexpr FeatureBit kLeaf1Edx[] = {
    {0, kCpuFpu}, {4, kCpuTsc}, {6, kCpuPae}, {9, kCpuApic}, {25, kCpuSse}, {26, kCpuSse2},
};
constexpr FeatureBit kLeaf1Ecx[] = {
    {0, kCpuSse3}, {21, kCpuX2Apic}, {30, kCpuRdrand}, {31, kCpuHypervisor},
};
constexpr FeatureBit kExtendedEdx[] = {
    {20, kCpuNx}, {26, kCpuPage1G}, {29, kCpuLongMode},
};

template <size_t N>
[[nodiscard]] uint32_t decode_features(uint32_t value, const FeatureBit (&bits)[N]) {
    uint32_t flags = 0;
    for (const FeatureBit& bit : bits) {
        if ((value & (uint32_t{1} << bit.m_register_bit)) != 0) {
            flags |= bit.m_flag;
        }
    }
    return flags;
}

// Four characters of a CPUID string register, lowest byte first.
void put_register(char* out, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out[i] = static_cast<char>((value >> (8 * i)) & 0xFF);
    }
}

}  // namespace

Status memory_info(MemoryInfo& out) {
    if (!pmm::ready() || !heap::ready()) {
        return Status::kNotReady;
    }
    const pmm::Stats frames = pmm::stats();
    const heap::Stats heap_stats = heap::stats();
    out.m_available_bytes = frames.m_available_bytes;
    out.m_page_size = mm::kFrameSize;
    out.m_managed_bytes = frames.m_frame_count << mm::kFrameShift;
    out.m_free_bytes = frames.m_free_frames << mm::kFrameShift;
    out.m_ignored_bytes = frames.m_ignored_bytes;
    out.m_heap_mapped_bytes = heap_stats.m_mapped_bytes;
    out.m_heap_used_bytes = heap_stats.m_used_bytes;
    out.m_heap_allocations = heap_stats.m_allocations;
    out.m_heap_failures = heap_stats.m_failures;
    return Status::kOk;
}

Status time_info(TimeInfo& out) {
    if (!timer::ready()) {
        return Status::kNotReady;
    }
    out.m_uptime_ms = timer::uptime_ms();
    out.m_ticks = timer::ticks();
    out.m_tick_millihz = timer::frequency_millihz();
    return Status::kOk;
}

uint64_t uptime_ms() {
    return timer::uptime_ms();
}

Status version(VersionInfo& out) {
    copy_string(core::kOsName, out.m_name);
    copy_string(core::kOsVersion, out.m_version);
    copy_string(kArchitecture, out.m_architecture);
    copy_string(kCompiler, out.m_compiler);
    copy_string(kBuildDate, out.m_build_date);
    copy_string(boot::firmware_name(boot::info().firmware()), out.m_firmware);
    return Status::kOk;
}

Status date_time(DateTime& out) {
    drivers::rtc::DateTime now;
    if (drivers::rtc::read(now) != drivers::rtc::Status::kOk) {
        return Status::kUnsupported;
    }
    out.m_year = now.m_year;
    out.m_month = now.m_month;
    out.m_day = now.m_day;
    out.m_hour = now.m_hour;
    out.m_minute = now.m_minute;
    out.m_second = now.m_second;
    out.m_weekday = drivers::rtc::weekday(now.m_year, now.m_month, now.m_day);
    return Status::kOk;
}

Status cpu_info(CpuInfo& out) {
    out = CpuInfo{};
    const arch::CpuidRegisters vendor = arch::cpuid(0);
    put_register(out.m_vendor, vendor.m_ebx);
    put_register(out.m_vendor + 4, vendor.m_edx);
    put_register(out.m_vendor + 8, vendor.m_ecx);
    out.m_vendor[12] = '\0';

    if (vendor.m_eax >= 1) {
        const arch::CpuidRegisters leaf1 = arch::cpuid(1);
        const uint32_t base_family = (leaf1.m_eax >> 8) & 0xF;
        out.m_family = base_family;
        out.m_model = (leaf1.m_eax >> 4) & 0xF;
        out.m_stepping = leaf1.m_eax & 0xF;
        if (base_family == 0xF) {
            out.m_family += (leaf1.m_eax >> 20) & 0xFF;
        }
        if (base_family == 0x6 || base_family == 0xF) {
            out.m_model |= ((leaf1.m_eax >> 16) & 0xF) << 4;
        }
        out.m_features |= decode_features(leaf1.m_edx, kLeaf1Edx);
        out.m_features |= decode_features(leaf1.m_ecx, kLeaf1Ecx);
    }

    const uint32_t max_extended = arch::cpuid(0x8000'0000).m_eax;
    if (max_extended >= 0x8000'0001) {
        out.m_features |= decode_features(arch::cpu_extended_features_edx(), kExtendedEdx);
    }
    if (max_extended >= 0x8000'0004) {
        char brand[48] = {};
        for (uint32_t leaf = 0; leaf < 3; ++leaf) {
            const arch::CpuidRegisters r = arch::cpuid(0x8000'0002 + leaf);
            char* const part = brand + 16 * leaf;
            put_register(part, r.m_eax);
            put_register(part + 4, r.m_ebx);
            put_register(part + 8, r.m_ecx);
            put_register(part + 12, r.m_edx);
        }
        // Leading spaces pad some brand strings; a NUL may end it early.
        size_t start = 0;
        while (start < sizeof(brand) && brand[start] == ' ') {
            ++start;
        }
        size_t end = start;
        while (end < sizeof(brand) && brand[end] != '\0') {
            ++end;
        }
        copy_string(lib::StringView{brand + start, end - start}, out.m_brand);
    }
    return Status::kOk;
}

namespace {

// Before the machine goes off or restarts: what the file systems still hold
// in their caches goes to the disks (ROADMAP 10.6). A failure is logged and
// does not stop the power-off; there is nobody left to retry.
void sync_disks() {
    if (const fs::Status status = fs::sync_all(false); status != fs::Status::kOk) {
        log::warn("system: syncing the file systems failed: %s", fs::status_name(status));
        return;
    }
    log::info("system: file systems synced");
}

}  // namespace

void reboot() {
    log::info("system: restarting");
    sync_disks();
    log::flush();
    arch::disable_interrupts();
    // The FADT's reset register first (ROADMAP 10.6), then the 8042 and a triple fault.
    acpi::power::reset();
    drivers::power::reset_via_keyboard_controller();
    drivers::power::reset_via_triple_fault();
}

void shutdown() {
    log::info("system: powering off");
    sync_disks();
    log::flush();
    arch::disable_interrupts();
    // ACPI S5 where the FADT and the DSDT allow it (ROADMAP 10.6), then the
    // emulators' ports, as before.
    acpi::power::power_off();
    drivers::power::power_off_emulator();
    log::warn("system: no known power-off port answered; halted, safe to switch off");
    log::flush();
    arch::halt_forever();
}

}  // namespace valk::sys
