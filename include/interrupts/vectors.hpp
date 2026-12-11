#pragma once

// Interrupt vectors (ARCHITECTURE.md §5). 0-31 are the CPU's exceptions (Intel
// SDM Vol. 3, table 6-1; AMD APM Vol. 2, 8.2); 32-255 are free for hardware
// interrupts (the PIC from 32, ROADMAP 2.7) and software interrupts.

#include <stddef.h>
#include <stdint.h>

namespace valk::intr {

inline constexpr size_t kVectorCount = 256;
inline constexpr size_t kExceptionCount = 32;

// The exception vectors that the kernel treats specially.
inline constexpr uint64_t kDoubleFault = 8;
inline constexpr uint64_t kPageFault = 14;

// Whether the CPU pushes an error code for exception `vector`: #DF, #TS, #NP,
// #SS, #GP, #PF, #AC, #CP, #VC and #SX. HAS_ERROR_CODE in
// kernel/interrupts/isr_stubs.asm lists the same vectors.
[[nodiscard]] constexpr bool exception_has_error_code(uint64_t vector) {
    switch (vector) {
    case 8: case 10: case 11: case 12: case 13: case 14: case 17: case 21: case 29: case 30:
        return true;
    default:
        return false;
    }
}

}  // namespace valk::intr
