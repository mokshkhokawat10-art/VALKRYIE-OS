#pragma once

// x86_64 descriptors: segment and TSS descriptors, interrupt gates, the 64-bit
// TSS, the pseudo-descriptor that lgdt and lidt read, and the instructions
// that load them. The encoders are constexpr; the hardware layouts
// are fixed-width fields with their sizes asserted. x86_64 only, like
// arch/x86/registers.hpp: `make check-i686` checks its syntax only
// (ARCHITECTURE.md §12). The kernel's own tables: core/gdt.hpp.

#include <stddef.h>
#include <stdint.h>

namespace valk::arch {

// A descriptor's privilege level (DPL), or a selector's requested one (RPL).
enum class Privilege : uint8_t {
    kKernel = 0,
    kUser = 3,
};

// The selector of GDT entry `index` with requested privilege `rpl` (TI = 0).
[[nodiscard]] constexpr uint16_t selector(uint16_t index, Privilege rpl) {
    return static_cast<uint16_t>((index << 3) | static_cast<uint16_t>(rpl));
}

// ---- Segment descriptors (Intel SDM Vol. 3, 3.4.5) ---------------------------------

// The access byte: P, DPL, S and the type.
inline constexpr uint8_t kAccessPresent = 0x80;
inline constexpr uint8_t kAccessCodeOrData = 0x10;  // S = 1; 0 for a system segment
inline constexpr uint8_t kAccessExecutable = 0x08;
inline constexpr uint8_t kAccessReadWrite = 0x02;   // code: readable; data: writable
// Preset in the kernel's descriptors, so that loading a segment register does
// not make the CPU write to the table.
inline constexpr uint8_t kAccessAccessed = 0x01;
// System segment type 9: an available 64-bit TSS. ltr makes it busy (type 11).
inline constexpr uint8_t kSystemTypeTssAvailable = 0x09;

// The flags nibble: G, D/B, L, AVL.
inline constexpr uint8_t kFlagGranularity4K = 0x8;  // the limit counts 4 KiB pages
inline constexpr uint8_t kFlagSize32 = 0x4;         // D/B; must be 0 in a 64-bit code segment
inline constexpr uint8_t kFlagLongMode = 0x2;       // L: a 64-bit code segment

[[nodiscard]] constexpr uint8_t dpl_bits(Privilege dpl) {
    return static_cast<uint8_t>(static_cast<uint8_t>(dpl) << 5);
}

// An 8-byte descriptor. `limit` has 20 bits, `flags` 4.
[[nodiscard]] constexpr uint64_t segment_descriptor(uint32_t base, uint32_t limit, uint8_t access,
                                                    uint8_t flags) {
    return (uint64_t{limit} & 0xFFFF) | ((uint64_t{base} & 0xFF'FFFF) << 16) |
           (uint64_t{access} << 40) | (((uint64_t{limit} >> 16) & 0xF) << 48) |
           (uint64_t{flags & 0xFu} << 52) | (((uint64_t{base} >> 24) & 0xFF) << 56);
}

// Flat segments. 64-bit mode ignores the base and limit of code and data
// segments; they hold the flat 4 GiB values, as in the boot GDT.
inline constexpr uint32_t kFlatLimit = 0xF'FFFF;

// A 64-bit code segment: L = 1, D = 0, execute/read.
[[nodiscard]] constexpr uint64_t code_segment_64(Privilege dpl) {
    return segment_descriptor(0, kFlatLimit,
                              static_cast<uint8_t>(kAccessPresent | dpl_bits(dpl) |
                                                   kAccessCodeOrData | kAccessExecutable |
                                                   kAccessReadWrite | kAccessAccessed),
                              kFlagGranularity4K | kFlagLongMode);
}

// A read/write data segment.
[[nodiscard]] constexpr uint64_t data_segment(Privilege dpl) {
    return segment_descriptor(0, kFlatLimit,
                              static_cast<uint8_t>(kAccessPresent | dpl_bits(dpl) |
                                                   kAccessCodeOrData | kAccessReadWrite |
                                                   kAccessAccessed),
                              kFlagGranularity4K | kFlagSize32);
}

// A system descriptor in 64-bit mode (TSS, LDT) is 16 bytes: two GDT entries,
// the second holding bits 63-32 of the base.
struct SystemSegmentDescriptor {
    uint64_t m_low;
    uint64_t m_high;
};

// An available 64-bit TSS at `base`, DPL 0, byte granular.
[[nodiscard]] constexpr SystemSegmentDescriptor tss_descriptor(uint64_t base, uint32_t limit) {
    return SystemSegmentDescriptor{
        segment_descriptor(static_cast<uint32_t>(base), limit,
                           static_cast<uint8_t>(kAccessPresent | kSystemTypeTssAvailable), 0),
        base >> 32};
}

// ---- Gate descriptors (Intel SDM Vol. 3, 6.14.1) -----------------------------------

// System type 14: a 64-bit interrupt gate. The CPU clears IF when it enters one;
// a trap gate (15) would leave IF as it was.
inline constexpr uint8_t kSystemTypeInterruptGate = 0x0E;

// An IDT entry in 64-bit mode: 16 bytes.
struct GateDescriptor {
    uint64_t m_low;
    uint64_t m_high;
};

static_assert(sizeof(GateDescriptor) == 16, "64-bit gate descriptor layout");

// An interrupt gate to `handler` through the code segment `code_selector`. A
// nonzero `ist` (1-7) makes the CPU switch to that TSS interrupt stack on
// entry. `dpl` is the most privileged level that may raise the vector with an
// INT instruction; hardware interrupts and exceptions ignore it.
[[nodiscard]] constexpr GateDescriptor interrupt_gate(uint64_t handler, uint16_t code_selector,
                                                      uint8_t ist, Privilege dpl) {
    const uint8_t access =
        static_cast<uint8_t>(kAccessPresent | dpl_bits(dpl) | kSystemTypeInterruptGate);
    return GateDescriptor{(handler & 0xFFFF) | (uint64_t{code_selector} << 16) |
                              (uint64_t{ist & 0x7u} << 32) | (uint64_t{access} << 40) |
                              (((handler >> 16) & 0xFFFF) << 48),
                          handler >> 32};
}

// ---- Task state segment (Intel SDM Vol. 3, 8.7) ------------------------------------

// The 64-bit TSS. It holds no task state in long mode, only stack pointers:
// RSP0-RSP2 for an interrupt that raises the privilege level to ring 0-2, and
// IST1-IST7 for gates that name an interrupt stack (ROADMAP 2.6). Packed: the
// 64-bit fields are at offsets that are not multiples of 8. Assign the fields;
// do not take their address.
struct [[gnu::packed]] TaskStateSegment {
    uint32_t m_reserved0;
    uint64_t m_rsp[3];    // m_rsp[0] is RSP0
    uint64_t m_reserved1;
    uint64_t m_ist[7];    // m_ist[0] is IST1
    uint64_t m_reserved2;
    uint16_t m_reserved3;
    uint16_t m_iomap_base;  // offset of the I/O permission bitmap; at or past the limit: none
};

static_assert(sizeof(TaskStateSegment) == 104, "64-bit TSS layout");
static_assert(offsetof(TaskStateSegment, m_rsp) == 0x04, "64-bit TSS layout");
static_assert(offsetof(TaskStateSegment, m_ist) == 0x24, "64-bit TSS layout");
static_assert(offsetof(TaskStateSegment, m_iomap_base) == 0x66, "64-bit TSS layout");

// ---- Loading -----------------------------------------------------------------------

// The operand of lgdt and lidt in 64-bit mode: the table's size in bytes minus
// one, and its linear address.
struct [[gnu::packed]] DescriptorTablePointer {
    uint16_t m_limit;
    uint64_t m_base;
};

static_assert(sizeof(DescriptorTablePointer) == 10, "lgdt/lidt operand layout");

// Loads GDTR. The segment registers keep their cached descriptors until they
// are reloaded.
inline void load_gdt(const DescriptorTablePointer& pointer) {
    asm volatile("lgdt %0" : : "m"(pointer) : "memory");
}

// Loads IDTR.
inline void load_idt(const DescriptorTablePointer& pointer) {
    asm volatile("lidt %0" : : "m"(pointer) : "memory");
}

// Reloads CS with `code` and DS, ES, FS, GS and SS with `data`, from the
// current GDT. 64-bit mode cannot encode a far jump to an immediate address,
// and AMD CPUs have no far jump through a 16:64 pointer, so CS is loaded by a
// far return to the next instruction. Loading FS and GS sets their bases to 0.
// The kernel has no red zone, so the pushes overwrite nothing.
inline void reload_segments(uint16_t code, uint16_t data) {
    uintptr_t scratch;
    asm volatile("push %[code]\n\t"
                 "lea 1f(%%rip), %[scratch]\n\t"
                 "push %[scratch]\n\t"
                 "lretq\n"
                 "1:\n\t"
                 "mov %[data], %%ds\n\t"
                 "mov %[data], %%es\n\t"
                 "mov %[data], %%fs\n\t"
                 "mov %[data], %%gs\n\t"
                 "mov %[data], %%ss"
                 : [scratch] "=&r"(scratch)
                 : [code] "r"(static_cast<uintptr_t>(code)), [data] "r"(data)
                 : "memory");
}

// Loads the task register with the TSS descriptor at `tss`, which must be
// available (not busy): ltr marks it busy in the GDT, so the table must be
// writable, and a second ltr of the same descriptor raises #GP.
inline void load_task_register(uint16_t tss) {
    asm volatile("ltr %0" : : "r"(tss) : "memory");
}

}  // namespace valk::arch
