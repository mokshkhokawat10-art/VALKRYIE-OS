#pragma once

// x86 CPU control. Valid in 32-bit and 64-bit mode: register-sized values are
// uintptr_t, and the mnemonics take their operand size from the mode.

#include <stdint.h>

namespace valk::arch {

inline void disable_interrupts() {
    asm volatile("cli" : : : "memory");
}

// RFLAGS (EFLAGS in 32-bit mode), through the stack: no instruction moves it
// to a register. The kernel has no red zone, so the push overwrites nothing.
[[nodiscard]] inline uintptr_t read_rflags() {
    uintptr_t value;
    asm volatile("pushf\n\tpop %0" : "=r"(value));
    return value;
}

// The control registers. CR2 holds the address of the last page fault.
[[nodiscard]] inline uintptr_t read_cr0() {
    uintptr_t value;
    asm volatile("mov %%cr0, %0" : "=r"(value));
    return value;
}

[[nodiscard]] inline uintptr_t read_cr2() {
    uintptr_t value;
    asm volatile("mov %%cr2, %0" : "=r"(value));
    return value;
}

[[nodiscard]] inline uintptr_t read_cr3() {
    uintptr_t value;
    asm volatile("mov %%cr3, %0" : "=r"(value));
    return value;
}

[[nodiscard]] inline uintptr_t read_cr4() {
    uintptr_t value;
    asm volatile("mov %%cr4, %0" : "=r"(value));
    return value;
}

// Disables interrupts and halts the CPU for good. hlt also resumes after an
// NMI, hence the loop.
[[noreturn]] inline void halt_forever() {
    for (;;) {
        asm volatile("cli\n\thlt" : : : "memory");
    }
}

}  // namespace valk::arch
