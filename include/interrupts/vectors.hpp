#pragma once

// Interrupt vectors (ARCHITECTURE.md §5). 0-31 are the CPU's exceptions (Intel
// SDM Vol. 3, table 6-1; AMD APM Vol. 2, 8.2); 32-47 are the 8259 PICs' IRQs
// (ROADMAP 2.7); 48-255 are free for software interrupts.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::intr {

inline constexpr size_t kVectorCount = 256;
inline constexpr size_t kExceptionCount = 32;

// "#PF page fault"; for a reserved vector "reserved exception 22". Empty for a
// vector of 32 or more (kernel/interrupts/exceptions.cpp).
[[nodiscard]] lib::StringView exception_name(uint64_t vector);

// The exception vectors that the kernel treats specially.
inline constexpr uint64_t kNmi = 2;
inline constexpr uint64_t kDoubleFault = 8;
inline constexpr uint64_t kGeneralProtection = 13;
inline constexpr uint64_t kPageFault = 14;
inline constexpr uint64_t kMachineCheck = 18;

// The system-call gate (ROADMAP 8.4, ARCHITECTURE.md §9): the only gate with
// DPL 3, so the only vector that ring 3 may raise with INT. Every other INT
// from ring 3 is a #GP.
inline constexpr uint64_t kSystemCall = 0x80;

// Whether exception `vector`, raised while ring 3 ran, comes from the program's
// own instructions, so that ending the program deals with it (ROADMAP 8.4).
// Not NMI and #MC (the hardware), #DF (the kernel could not deliver an
// exception), #VE, #HV, #VC, #SX (the hypervisor or the platform) and the
// reserved vectors: those panic wherever they happen.
[[nodiscard]] constexpr bool is_program_fault(uint64_t vector) {
    switch (vector) {
    case 0: case 1: case 3: case 4: case 5: case 6: case 7: case 10: case 11: case 12: case 13:
    case 14: case 16: case 17: case 19: case 21:
        return true;
    default:
        return false;
    }
}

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

// The 16 IRQ lines of the two cascaded 8259 PICs, remapped to the vectors right
// after the exceptions: IRQ0-7 (master) to 32-39, IRQ8-15 (slave) to 40-47. The
// BIOS leaves the master at vector 8, where IRQ0 would look like a #DF.
inline constexpr size_t kIrqCount = 16;
inline constexpr uint64_t kIrqVectorBase = 32;

static_assert(kIrqVectorBase >= kExceptionCount, "IRQ vectors overlap the CPU exceptions");
static_assert(kIrqVectorBase + kIrqCount <= kVectorCount, "IRQ vectors past the IDT");
// The 8259 takes its base vector without the low 3 bits (ICW2, 8086 mode).
static_assert(kIrqVectorBase % 8 == 0, "an 8259 base vector is a multiple of 8");

[[nodiscard]] constexpr bool is_irq_vector(uint64_t vector) {
    return vector >= kIrqVectorBase && vector < kIrqVectorBase + kIrqCount;
}

// Precondition: is_irq_vector(vector).
[[nodiscard]] constexpr uint8_t vector_to_irq(uint64_t vector) {
    return static_cast<uint8_t>(vector - kIrqVectorBase);
}

// Precondition: irq < kIrqCount.
[[nodiscard]] constexpr uint64_t irq_to_vector(uint8_t irq) {
    return kIrqVectorBase + irq;
}

}  // namespace valk::intr
