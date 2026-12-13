#pragma once

// The system tick (ROADMAP 4.2, ARCHITECTURE.md §5): the PIT on IRQ0 at
// kTickHz, a 64-bit tick counter, uptime and sleeping. The scheduler (5.7) will
// hang its time slices on this tick.

#include <stdint.h>

namespace valk::timer {

inline constexpr uint32_t kTickHz = 100;

// Programs the PIT, registers the IRQ0 handler and unmasks IRQ0; ticks count
// from the first interrupt after interrupts are enabled. Once, after
// irq::init(), with interrupts off.
void init();

[[nodiscard]] bool ready();

// Ticks since init(). Any context, interrupt handlers included: a 64-bit load
// is atomic on x86_64, and the IRQ0 handler is the only writer.
[[nodiscard]] uint64_t ticks();

// Time since init(), from the ticks and the PIT's exact rate (99.998 Hz at
// kTickHz), so it does not drift by the rounding of the divisor.
[[nodiscard]] uint64_t uptime_ms();

// A number of ticks as milliseconds, at the same exact rate; 0 before init().
// For tick counts kept elsewhere, such as a process's CPU time (ROADMAP 8.5A).
[[nodiscard]] uint64_t ticks_to_ms(uint64_t count);

// The programmed PIT divisor and the tick rate it gives, in millihertz.
[[nodiscard]] uint32_t divisor();
[[nodiscard]] uint64_t frequency_millihz();

// Called on every tick, in the IRQ0 handler after the count, with interrupts
// off: the scheduler's preemption (ROADMAP 5.7). One handler; nullptr removes it.
using TickHandler = void (*)();
void set_tick_handler(TickHandler handler);

// Whole ticks that cover at least `ms` milliseconds, rounded up.
[[nodiscard]] uint64_t ticks_for_ms(uint64_t ms);

// Waits at least `ms` milliseconds, halting the CPU between ticks. Normal
// kernel code with interrupts on: with interrupts off no tick would wake it,
// so that is a bug and panics.
void sleep_ms(uint64_t ms);

}  // namespace valk::timer
