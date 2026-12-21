// The local APIC in virtual-wire mode, for MSI, and the I/O APICs' probe
// (ROADMAP 10.4, include/interrupts/apic.hpp). Register offsets and LVT bits:
// Intel SDM Vol. 3, chapter 11 (table 11-1 for xAPIC, 11-6 for x2APIC); the
// I/O APIC: Intel 82093AA datasheet, 3.0.

#include "interrupts/apic.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/cpuid.hpp"
#include "arch/x86/mmio.hpp"
#include "core/assert.hpp"
#include "memory/address.hpp"
#include "memory/phys_map.hpp"

namespace valk::apic {

namespace {

constexpr uint32_t kMsrApicBase = 0x1B;
constexpr uint64_t kApicBaseBsp = uint64_t{1} << 8;
constexpr uint64_t kApicBaseX2Apic = uint64_t{1} << 10;
constexpr uint64_t kApicBaseEnable = uint64_t{1} << 11;
constexpr uint64_t kApicBaseAddressMask = 0x000F'FFFF'FFFF'F000u;
constexpr uint32_t kMsrX2ApicBase = 0x800;  // + register offset / 16
constexpr uint32_t kCpuidApicBit = 1u << 9;  // CPUID.1:EDX

// Register offsets (xAPIC MMIO; x2APIC MSR = kMsrX2ApicBase + offset / 16).
constexpr size_t kRegId = 0x020;
constexpr size_t kRegVersion = 0x030;
constexpr size_t kRegTaskPriority = 0x080;
constexpr size_t kRegEoi = 0x0B0;
constexpr size_t kRegSpurious = 0x0F0;
constexpr size_t kRegErrorStatus = 0x280;
constexpr size_t kRegLvtCmci = 0x2F0;
constexpr size_t kRegLvtTimer = 0x320;
constexpr size_t kRegLvtThermal = 0x330;
constexpr size_t kRegLvtPerformance = 0x340;
constexpr size_t kRegLvtLint0 = 0x350;
constexpr size_t kRegLvtLint1 = 0x360;
constexpr size_t kRegLvtError = 0x370;
constexpr size_t kRegisterPage = 0x1000;

constexpr uint32_t kSpuriousEnable = 1u << 8;  // APIC software enable
constexpr uint32_t kLvtMasked = 1u << 16;
constexpr uint32_t kDeliveryNmi = 0x4u << 8;
constexpr uint32_t kDeliveryExtInt = 0x7u << 8;

// The I/O APIC: an index register and a data window.
constexpr size_t kIoApicSelect = 0x00;
constexpr size_t kIoApicWindow = 0x10;
constexpr size_t kIoApicSize = 0x20;
constexpr uint32_t kIoApicRegId = 0x00;
constexpr uint32_t kIoApicRegVersion = 0x01;

constinit Info the_info = {};
constinit arch::MmioWindow registers = {};

[[nodiscard]] uint32_t x2apic_msr(size_t offset) {
    return kMsrX2ApicBase + static_cast<uint32_t>(offset >> 4);
}

[[nodiscard]] uint32_t read(size_t offset) {
    if (the_info.m_x2apic) {
        return static_cast<uint32_t>(arch::read_msr(x2apic_msr(offset)));
    }
    return registers.read32(offset);
}

void write(size_t offset, uint32_t value) {
    if (the_info.m_x2apic) {
        arch::write_msr(x2apic_msr(offset), value);
        return;
    }
    registers.write32(offset, value);
}

}  // namespace

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kNoApic:
        return "the CPU has no local APIC";
    case Status::kDisabled:
        return "the local APIC was disabled by the firmware";
    case Status::kNotMapped:
        return "the local APIC's registers are outside the direct map";
    }
    return "unknown status";
}

Status init(uint64_t madt_address) {
    VALK_ASSERT(!the_info.m_enabled, "apic: init() called twice");
    VALK_ASSERT(!arch::interrupts_enabled(), "apic: init() with interrupts on");
    the_info.m_madt_base = madt_address;
    if ((arch::cpuid(1).m_edx & kCpuidApicBit) == 0) {
        return Status::kNoApic;
    }
    the_info.m_present = true;
    const uint64_t base = arch::read_msr(kMsrApicBase);
    the_info.m_base = base & kApicBaseAddressMask;
    the_info.m_bsp = (base & kApicBaseBsp) != 0;
    if ((base & kApicBaseEnable) == 0) {
        // Enabling it now would reset every LVT entry to masked, LINT0 with
        // them, and cut the PICs off: left as the firmware chose.
        return Status::kDisabled;
    }
    the_info.m_x2apic = (base & kApicBaseX2Apic) != 0;
    if (!the_info.m_x2apic) {
        mm::VirtAddr virt;
        if (!mm::phys_to_virt(mm::PhysAddr{the_info.m_base}, kRegisterPage, virt)) {
            return Status::kNotMapped;
        }
        registers = arch::MmioWindow{virt.as_ptr<volatile uint8_t>(), kRegisterPage};
    }

    const uint32_t id = read(kRegId);
    the_info.m_id = the_info.m_x2apic ? id : id >> 24;
    const uint32_t version = read(kRegVersion);
    the_info.m_version = static_cast<uint8_t>(version);
    the_info.m_lvt_entries = static_cast<uint8_t>(((version >> 16) & 0xFF) + 1);

    // Every local source masked but the two pins; then LINT0 as ExtINT (the
    // 8259s), LINT1 as NMI, as the firmware's virtual-wire setup has them.
    write(kRegLvtTimer, kLvtMasked);
    if (the_info.m_lvt_entries >= 5) {
        write(kRegLvtThermal, kLvtMasked);
    }
    if (the_info.m_lvt_entries >= 4) {
        write(kRegLvtPerformance, kLvtMasked);
    }
    if (the_info.m_lvt_entries >= 7) {
        write(kRegLvtCmci, kLvtMasked);
    }
    write(kRegLvtError, kLvtMasked);
    the_info.m_lint0 = kDeliveryExtInt;
    the_info.m_lint1 = kDeliveryNmi;
    write(kRegLvtLint0, the_info.m_lint0);
    write(kRegLvtLint1, the_info.m_lint1);
    write(kRegTaskPriority, 0);  // accept every priority class
    write(kRegSpurious, kSpuriousEnable | kSpuriousVector);
    // The error status register latches on a write; clear what the firmware left.
    if (!the_info.m_x2apic) {
        write(kRegErrorStatus, 0);
    }
    write(kRegEoi, 0);  // nothing in service may stay so from before
    the_info.m_enabled = true;
    return Status::kOk;
}

bool ready() {
    return the_info.m_enabled;
}

Info info() {
    const arch::InterruptGuard guard;
    return the_info;
}

void end_of_interrupt() {
    write(kRegEoi, 0);
}

void count_spurious() {
    ++the_info.m_spurious;
}

bool probe_io_apic(uint64_t address, IoApicInfo& out) {
    mm::VirtAddr virt;
    if (address == 0 || !mm::phys_to_virt(mm::PhysAddr{address}, kIoApicSize, virt)) {
        return false;
    }
    const arch::MmioWindow window{virt.as_ptr<volatile uint8_t>(), kIoApicSize};
    const arch::InterruptGuard guard;
    window.write32(kIoApicSelect, kIoApicRegId);
    const uint32_t id = window.read32(kIoApicWindow);
    window.write32(kIoApicSelect, kIoApicRegVersion);
    const uint32_t version = window.read32(kIoApicWindow);
    if (version == 0xFFFF'FFFFu) {
        return false;
    }
    out.m_id = static_cast<uint8_t>((id >> 24) & 0x0F);
    out.m_version = static_cast<uint8_t>(version);
    out.m_redirection_entries = static_cast<uint8_t>(((version >> 16) & 0xFF) + 1);
    return true;
}

}  // namespace valk::apic
