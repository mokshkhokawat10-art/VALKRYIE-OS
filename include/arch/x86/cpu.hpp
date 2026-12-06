#pragma once

// x86 CPU control. Valid in 32-bit and 64-bit mode.

namespace valk::arch {

// Disables interrupts and halts the CPU for good. hlt also resumes after an
// NMI, hence the loop.
[[noreturn]] inline void halt_forever() {
    for (;;) {
        asm volatile("cli\n\thlt" : : : "memory");
    }
}

}  // namespace valk::arch
