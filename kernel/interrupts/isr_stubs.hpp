#pragma once

// The interface between the entry stubs, kernel/interrupts/isr_stubs.asm and
// syscall_entry.asm, and C++.

#include <stdint.h>

#include "interrupts/interrupt_frame.hpp"
#include "interrupts/vectors.hpp"

extern "C" {

// The entry stubs' addresses, by vector (isr_stubs.asm).
extern const uintptr_t isr_stub_table[valk::intr::kVectorCount];

// Called by every stub with interrupts off and the frame it built (dispatch.cpp).
// When it returns, the stub restores the registers from the frame and returns
// from the interrupt.
void interrupt_dispatch(valk::intr::InterruptFrame* frame);

// SYSCALL's target from 64-bit mode, LSTAR (syscall_entry.asm, ROADMAP 8.5A).
void syscall_entry();

// SYSCALL's target from compatibility mode, CSTAR: unreachable, since no code
// segment runs in compatibility mode; it panics (syscall_entry.asm).
void syscall_compat_entry();

// The address of the TSS's RSP0 field, where syscall_entry loads its stack
// pointer from; set by intr::enable_syscall_instruction() (syscall_entry.cpp).
extern uint64_t syscall_kernel_stack_slot;

// Called by syscall_entry with interrupts off and the frame it built, the same
// as INT 0x80's: dispatches it, then prepares the return. True: the frame's
// RCX and R11 hold RIP and RFLAGS for SYSRET. False: return through
// interrupt_return, which restores the frame as it is (syscall_entry.cpp).
bool syscall_entry_dispatch(valk::intr::InterruptFrame* frame);

// Called by syscall_compat_entry on the kernel stack; panics.
[[noreturn]] void syscall_compat_unexpected();

}  // extern "C"
