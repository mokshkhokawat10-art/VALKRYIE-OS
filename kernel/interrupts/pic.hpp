#pragma once

// The PC's two cascaded 8259A programmable interrupt controllers (ROADMAP 2.7,
// ARCHITECTURE.md §5). Module-private: only the IRQ module (irq.cpp) programs
// them; the rest of the kernel uses include/interrupts/irq.hpp.
//
// The slave's output drives the master's input 2 (the cascade), so IRQ n is the
// master's input n for n < 8 and the slave's input n - 8 otherwise. The
// functions take an IRQ number 0-15 and expect interrupts off; the IRQ module
// calls them so.

#include <stdint.h>

#include "interrupts/vectors.hpp"

namespace valk::pic {

inline constexpr uint16_t kMasterCommandPort = 0x20;
inline constexpr uint16_t kMasterDataPort = 0x21;
inline constexpr uint16_t kSlaveCommandPort = 0xA0;
inline constexpr uint16_t kSlaveDataPort = 0xA1;

inline constexpr uint8_t kLinesPerChip = 8;

// The master's input that the slave drives. It never raises a vector of its own.
inline constexpr uint8_t kCascadeIrq = 2;

inline constexpr uint8_t kMasterVectorBase = static_cast<uint8_t>(intr::kIrqVectorBase);
inline constexpr uint8_t kSlaveVectorBase = kMasterVectorBase + kLinesPerChip;

// Each chip's lowest-priority input, IRQ7 and IRQ15: the one a chip reports when
// a request goes away before the CPU acknowledges it (a spurious interrupt).
inline constexpr uint8_t kMasterSpuriousIrq = 7;
inline constexpr uint8_t kSlaveSpuriousIrq = kLinesPerChip + 7;

// The interrupt mask registers for a mask of the 16 lines (bit n set: IRQ n
// masked; bit 2 is ignored). The master's cascade input follows the slave: open
// while any slave line is, closed otherwise. A slave line is then masked in one
// place only, the slave's IMR, and a masked slave cannot reach the CPU.
[[nodiscard]] constexpr uint8_t master_imr(uint16_t line_mask) {
    constexpr uint8_t kCascadeBit = 1u << kCascadeIrq;
    const bool slave_open = (line_mask >> kLinesPerChip) != 0xFF;
    const auto master = static_cast<uint8_t>(line_mask);
    return slave_open ? static_cast<uint8_t>(master & ~kCascadeBit)
                      : static_cast<uint8_t>(master | kCascadeBit);
}

[[nodiscard]] constexpr uint8_t slave_imr(uint16_t line_mask) {
    return static_cast<uint8_t>(line_mask >> kLinesPerChip);
}

static_assert(master_imr(0xFFFF) == 0xFF && slave_imr(0xFFFF) == 0xFF, "all lines masked");
static_assert(master_imr(0xEFFF) == 0xFB && slave_imr(0xEFFF) == 0xEF, "IRQ12 opens the cascade");
static_assert(master_imr(0xFFFD) == 0xFD && slave_imr(0xFFFD) == 0xFF, "IRQ1 alone");

// Remaps the master to kMasterVectorBase and the slave to kSlaveVectorBase:
// cascaded through IRQ2, edge-triggered, 8086 mode, EOI by command (no
// auto-EOI). Every line ends up masked.
void init();

// Masks or unmasks one line (and the cascade input with it, see master_imr()).
// Precondition: irq < 16 and irq != kCascadeIrq.
void mask(uint8_t irq);
void unmask(uint8_t irq);

// Whether the vector of IRQ7 or IRQ15 is spurious: the chip's in-service
// register has no bit for that input, so no request is being served. False for
// every other line, which a chip raises only for a real request.
[[nodiscard]] bool is_spurious(uint8_t irq);

// Acknowledges a real request, once, with a specific EOI: for IRQ8-15 to the
// slave first, then for the cascade input to the master; for IRQ0-7 to the
// master only. Precondition: irq < 16 and irq != kCascadeIrq.
void end_of_interrupt(uint8_t irq);

// Acknowledges a spurious interrupt (is_spurious()). IRQ7: nothing, the master
// has nothing in service. IRQ15: the master's cascade input only; the master
// did serve a request from the slave, which then had none to give.
void end_of_spurious_interrupt(uint8_t irq);

}  // namespace valk::pic
