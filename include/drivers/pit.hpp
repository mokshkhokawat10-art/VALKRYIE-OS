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

}  // namespace valk::drivers::pit
