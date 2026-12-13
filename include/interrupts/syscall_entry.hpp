#pragma once

// The SYSCALL entry from ring 3 (ROADMAP 8.5A, ARCHITECTURE.md §9), next to
// the INT 0x80 gate (ROADMAP 8.4). Both build the same InterruptFrame (vector
// intr::kSystemCall) and reach the same system-call handler through
// interrupt_dispatch() (interrupts/user_entry.hpp), so a program may use
// either. SYSCALL returns through SYSRET, or through iretq for a frame that
// SYSRET cannot restore.

#include <stdint.h>

namespace valk::intr {

// Turns SYSCALL on: STAR (the kernel and user selectors), LSTAR (the entry
// stub), CSTAR (a stub that panics: no compatibility-mode code exists), FMASK
// (IF, TF, DF, IOPL, NT, RF and AC cleared on entry), then EFER.SCE. False,
// with nothing changed, if the CPU has no SYSCALL in 64-bit mode; INT 0x80
// stays the only entry then. Once, after gdt::init() and after the
// system-call handler is set, with interrupts off.
[[nodiscard]] bool enable_syscall_instruction();

// True once enable_syscall_instruction() has turned SYSCALL on.
[[nodiscard]] bool syscall_instruction_enabled();

// How many times ring 3 has entered the kernel through SYSCALL since boot.
// Read with interrupts off for a value consistent with other counters.
[[nodiscard]] uint64_t syscall_instruction_entries();

}  // namespace valk::intr
