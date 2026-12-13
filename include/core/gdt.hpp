#pragma once

// The kernel's GDT and TSS (ROADMAP 2.5, ARCHITECTURE.md §5). kmain loads them
// in place of the boot GDT; from then on they stay for the life of the kernel.
//
//   selector  entry  descriptor
//   0x00      0      null
//   0x08      1      kernel code, 64-bit, DPL 0
//   0x10      2      kernel data, DPL 0
//   0x1B      3      user data, DPL 3 (RPL 3 in the selector)
//   0x23      4      user code, 64-bit, DPL 3
//   0x28      5-6    the 64-bit TSS (a 16-byte system descriptor)

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/descriptors.hpp"
#include "memory/address.hpp"

namespace valk::gdt {

inline constexpr uint16_t kKernelCodeSelector = arch::selector(1, arch::Privilege::kKernel);
inline constexpr uint16_t kKernelDataSelector = arch::selector(2, arch::Privilege::kKernel);
inline constexpr uint16_t kUserDataSelector = arch::selector(3, arch::Privilege::kUser);
inline constexpr uint16_t kUserCodeSelector = arch::selector(4, arch::Privilege::kUser);
inline constexpr uint16_t kTssSelector = arch::selector(5, arch::Privilege::kKernel);

// Interrupt stack table slots of the TSS. An IDT gate names one in its IST
// field (ROADMAP 2.6), and the CPU then switches to that stack whatever it was
// running on; 0 in a gate means no switch.
inline constexpr uint8_t kDoubleFaultIst = 1;  // #DF: a known-good stack after a stack fault
// NMI and #MC (ROADMAP 8.5A): they can arrive at any instruction, also in the
// SYSCALL stub's first and last instructions, where RSP is still the
// program's. #MC needs CR4.MCE, which the kernel does not set but does not
// clear either.
inline constexpr uint8_t kNmiIst = 2;
inline constexpr uint8_t kMachineCheckIst = 3;

// Each IST stack's size; kernel stacks are 16 KiB (CLAUDE.md).
inline constexpr size_t kInterruptStackSize = 16 * 1024;

// Fills in the TSS and its descriptor, loads GDTR, reloads CS with
// kKernelCodeSelector and DS, ES, FS, GS and SS with kKernelDataSelector, and
// loads the task register. Call once, from kmain, with interrupts off: the TSS
// descriptor is busy after the first call, and loading it again would fault.
void init();

// True once init() has loaded the GDT and the task register.
[[nodiscard]] bool ready();

// The lowest address and the top of the #DF handler's IST stack, for the
// double-fault report (ROADMAP 4.4): it checks that it runs there.
[[nodiscard]] mm::VirtAddr double_fault_stack_bottom();
[[nodiscard]] mm::VirtAddr double_fault_stack_top();

// Sets RSP0, the stack the CPU switches to on an interrupt or exception in
// ring 3. The scheduler sets it to the top of the next thread's kernel stack
// on every switch (ROADMAP 8.4), so it always names the current thread's: a
// thread in ring 3 has nothing on its kernel stack, and each entry from ring 3
// starts at the top. In ring 0 the CPU does not use it: it stays on the
// current stack, or on an IST stack. `top` must be 16-byte aligned.
void set_kernel_stack(mm::VirtAddr top);

// The address of the TSS's RSP0 field. The SYSCALL entry stub, which the CPU
// leaves on the user stack, loads its stack pointer from there (ROADMAP 8.5A,
// kernel/interrupts/syscall_entry.asm): the same stack an interrupt from ring 3
// gets, kept current by set_kernel_stack().
[[nodiscard]] mm::VirtAddr kernel_stack_slot();

}  // namespace valk::gdt
