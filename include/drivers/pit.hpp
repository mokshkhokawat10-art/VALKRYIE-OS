#pragma once

// The 8254 programmable interval timer, channel 0, wired to IRQ0 (ROADMAP 4.2,
// ARCHITECTURE.md §7). The driver only sets the rate; the timer service
// (time/timer.hpp) owns the IRQ and counts the ticks.

#include <stdint.h>

namespace valk::drivers::pit {

// The PIT's input clock: 1.193182 MHz, a third of the PC's 3.579545 MHz.
inline constexpr uint32_t kInputFrequencyHz = 1'193'182;
// A 16-bit reload value, where 0 stands for 65536: about 18.2 Hz.
inline constexpr uint32_t kMaxDivisor = 65'536;

// The divisor whose rate comes closest to `hz`, clamped to 1-65536.
[[nodiscard]] constexpr uint32_t divisor_for(uint32_t hz) {
    if (hz == 0) {
        return kMaxDivisor;
    }
    const uint32_t divisor = (kInputFrequencyHz + hz / 2) / hz;
    if (divisor < 1) {
        return 1;
    }
    return divisor > kMaxDivisor ? kMaxDivisor : divisor;
}

// The rate that `divisor` gives, in millihertz. Precondition: divisor >= 1.
[[nodiscard]] constexpr uint64_t frequency_millihz(uint32_t divisor) {
    return uint64_t{kInputFrequencyHz} * 1000 / divisor;
}

static_assert(divisor_for(100) == 11'932, "100 Hz: 1193182 / 11932 = 99.998 Hz");
static_assert(frequency_millihz(divisor_for(100)) == 99'998);
static_assert(divisor_for(1) == kMaxDivisor && divisor_for(2'000'000) == 1);

// Programs channel 0 as a rate generator (mode 2): IRQ0 fires every `divisor`
// input cycles, from now on. Precondition: 1 <= divisor <= kMaxDivisor.
void start_periodic(uint32_t divisor);

// The divisor start_periodic() set; 0 before it ran.
[[nodiscard]] uint32_t current_divisor();

// Channel 0's current count, latched: in mode 2 it falls from the divisor to 1
// at kInputFrequencyHz and starts again, whether or not interrupts are on.
// 65536 reads as 0 and is returned as 65536.
[[nodiscard]] uint32_t read_count();

// Input cycles from a reading `earlier` to a reading `later` of a mode-2
// counter with `divisor` (both in 1..divisor), less than one period apart.
[[nodiscard]] constexpr uint32_t cycles_between(uint32_t earlier, uint32_t later,
                                                uint32_t divisor) {
    return later <= earlier ? earlier - later : earlier + (divisor - later);
}

static_assert(cycles_between(11'000, 10'000, 11'932) == 1'000);
static_assert(cycles_between(100, 11'832, 11'932) == 200, "across the reload");
static_assert(cycles_between(5, 5, 11'932) == 0);

// Elapsed time from channel 0's counter, for drivers' bounded waits, which
// may run before interrupts are on (the ATA driver probes at boot, ROADMAP
// 9.2), when no tick advances. Each elapsed_us() adds the cycles since the
// previous reading, so it must come at least once per period (10 ms at
// 100 Hz). A longer gap, such as a thread preempted between two polls, loses
// whole periods: a wait then lasts longer than asked, never shorter.
class Stopwatch {
public:
    // Starts measuring. Precondition: start_periodic() has run.
    void start();
    // Microseconds since start().
    [[nodiscard]] uint64_t elapsed_us();

private:
    uint32_t m_divisor = 0;
    uint32_t m_last = 0;
    uint64_t m_cycles = 0;
};

}  // namespace valk::drivers::pit
