#include "core/gdt.hpp"

#include "core/assert.hpp"

namespace valk::gdt {

namespace {

using arch::Privilege;

// The TSS descriptor fills entries 5 and 6.
constexpr size_t kTssEntry = kTssSelector >> 3;
constexpr size_t kEntryCount = kTssEntry + 2;

// kmain runs with the boot GDT's selectors (boot/boot.inc) until init(), and
// the boot tests check them, so the kernel GDT keeps them.
static_assert(kKernelCodeSelector == 0x08 && kKernelDataSelector == 0x10,
              "the kernel GDT keeps the boot GDT's selectors");
// And its descriptors: boot_gdt in boot/entry32.asm.
static_assert(arch::code_segment_64(Privilege::kKernel) == 0x00AF'9B00'0000'FFFF &&
                  arch::data_segment(Privilege::kKernel) == 0x00CF'9300'0000'FFFF,
              "the kernel code and data descriptors equal the boot GDT's");
// SYSRET loads user SS and CS from consecutive entries, data first, and
// SYSCALL kernel CS and SS from consecutive entries, code first (ROADMAP 8.5A,
// kernel/interrupts/syscall_entry.cpp checks the STAR value against these).
static_assert(kUserCodeSelector == kUserDataSelector + 8, "user data right below user code");
static_assert(kKernelDataSelector == kKernelCodeSelector + 8,
              "kernel data right above kernel code");
static_assert(kTssSelector == 0x28 && kEntryCount == 7);

// The table is in .data, not .rodata: ltr writes the busy bit into the TSS
// descriptor. The code and data descriptors have their accessed bit preset, so
// the CPU writes nothing else. Its address is in the higher half, so it does
// not depend on the identity part of the boot mapping.
alignas(16) constinit uint64_t gdt_entries[kEntryCount] = {
    0,
    arch::code_segment_64(Privilege::kKernel),
    arch::data_segment(Privilege::kKernel),
    arch::data_segment(Privilege::kUser),
    arch::code_segment_64(Privilege::kUser),
    0,  // the TSS descriptor: init() writes it, because the TSS's address is
    0,  // known only at run time
};

// The TSS before init(): no stacks, and no I/O permission bitmap. The bitmap's
// offset is the TSS's size, at the limit, so ring 3 port I/O faults (IOPL is 0).
constexpr arch::TaskStateSegment initial_tss() {
    arch::TaskStateSegment initial{};
    initial.m_iomap_base = sizeof(arch::TaskStateSegment);
    return initial;
}

alignas(16) constinit arch::TaskStateSegment tss = initial_tss();

// The #DF stack (IST1), the NMI stack (IST2) and the #MC stack (IST3). In .bss.
alignas(16) constinit char double_fault_stack[kInterruptStackSize] = {};
alignas(16) constinit char nmi_stack[kInterruptStackSize] = {};
alignas(16) constinit char machine_check_stack[kInterruptStackSize] = {};

constinit bool loaded = false;

// The address of an object, as an integer for a descriptor or the TSS.
uintptr_t address_of(const void* object) {
    return reinterpret_cast<uintptr_t>(object);
}

}  // namespace

void init() {
    VALK_ASSERT(!loaded, "gdt: init() called twice");

    tss.m_ist[kDoubleFaultIst - 1] = address_of(double_fault_stack + sizeof(double_fault_stack));
    tss.m_ist[kNmiIst - 1] = address_of(nmi_stack + sizeof(nmi_stack));
    tss.m_ist[kMachineCheckIst - 1] =
        address_of(machine_check_stack + sizeof(machine_check_stack));

    const arch::SystemSegmentDescriptor tss_entry =
        arch::tss_descriptor(address_of(&tss), sizeof(tss) - 1);
    gdt_entries[kTssEntry] = tss_entry.m_low;
    gdt_entries[kTssEntry + 1] = tss_entry.m_high;

    const arch::DescriptorTablePointer pointer{sizeof(gdt_entries) - 1, address_of(gdt_entries)};
    arch::load_gdt(pointer);
    arch::reload_segments(kKernelCodeSelector, kKernelDataSelector);
    arch::load_task_register(kTssSelector);
    loaded = true;
}

bool ready() {
    return loaded;
}

mm::VirtAddr double_fault_stack_bottom() {
    return mm::VirtAddr{address_of(double_fault_stack)};
}

mm::VirtAddr double_fault_stack_top() {
    return mm::VirtAddr{address_of(double_fault_stack + sizeof(double_fault_stack))};
}

void set_kernel_stack(mm::VirtAddr top) {
    VALK_ASSERT((top.value() & 0xF) == 0, "gdt: kernel stack top not 16-byte aligned");
    tss.m_rsp[0] = top.value();
}

mm::VirtAddr kernel_stack_slot() {
    // offsetof, not &tss.m_rsp[0]: the TSS is packed and RSP0 is not 8-byte aligned.
    return mm::VirtAddr{address_of(&tss) + offsetof(arch::TaskStateSegment, m_rsp)};
}

}  // namespace valk::gdt
