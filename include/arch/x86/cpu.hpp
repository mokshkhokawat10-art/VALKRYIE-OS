#pragma once

// x86 CPU control. Valid in 32-bit and 64-bit mode: register-sized values are
// uintptr_t, and the mnemonics take their operand size from the mode.

#include <stdint.h>

namespace valk::arch {

inline void disable_interrupts() {
    asm volatile("cli" : : : "memory");
}

inline void enable_interrupts() {
    asm volatile("sti" : : : "memory");
}

// Enables interrupts and halts until the next one. sti takes effect only after
// the following instruction, so no interrupt can arrive between the two: code
// that found nothing to do with interrupts off cannot miss the wake-up.
inline void enable_interrupts_and_halt() {
    asm volatile("sti\n\thlt" : : : "memory");
}

// RFLAGS (EFLAGS in 32-bit mode), through the stack: no instruction moves it
// to a register. The kernel has no red zone, so the push overwrites nothing.
[[nodiscard]] inline uintptr_t read_rflags() {
    uintptr_t value;
    asm volatile("pushf\n\tpop %0" : "=r"(value));
    return value;
}

// RFLAGS.IF: the CPU accepts maskable interrupts.
inline constexpr uintptr_t kRflagsInterruptEnable = uintptr_t{1} << 9;

[[nodiscard]] inline bool interrupts_enabled() {
    return (read_rflags() & kRflagsInterruptEnable) != 0;
}

// A critical section against interrupt handlers (ARCHITECTURE.md §2): disables
// interrupts for its lifetime, then restores IF as it found it, so guards nest
// and a guard in code that already runs with interrupts off changes nothing.
// One CPU, so that is all the exclusion the kernel needs.
class InterruptGuard {
public:
    InterruptGuard() : m_was_enabled(interrupts_enabled()) { disable_interrupts(); }
    ~InterruptGuard() {
        if (m_was_enabled) {
            enable_interrupts();
        }
    }

    InterruptGuard(const InterruptGuard&) = delete;
    InterruptGuard& operator=(const InterruptGuard&) = delete;

private:
    bool m_was_enabled;
};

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
