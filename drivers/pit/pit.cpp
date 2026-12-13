#include "drivers/pit.hpp"

#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/io.hpp"
#include "core/assert.hpp"

namespace valk::drivers::pit {

namespace {

constexpr uint16_t kChannel0Port = 0x40;
constexpr uint16_t kCommandPort = 0x43;

// Mode/command byte: channel 0 (bits 7-6 = 00), access low byte then high byte
// (bits 5-4 = 11), mode 2 rate generator (bits 3-1 = 010), binary (bit 0 = 0).
constexpr uint8_t kChannel0RateGenerator = 0x34;
// Counter latch command for channel 0 (bits 7-6 = 00, bits 5-4 = 00): the
// next two reads return the count at the moment of the latch, low byte first.
constexpr uint8_t kChannel0Latch = 0x00;

constinit uint32_t g_divisor = 0;

}  // namespace

void start_periodic(uint32_t divisor) {
    // 65536 does not fit the 16-bit reload register; the PIT reads 0 as 65536.
    const auto reload = static_cast<uint16_t>(divisor == kMaxDivisor ? 0 : divisor);
    arch::InterruptGuard guard;
    arch::outb(kCommandPort, kChannel0RateGenerator);
    arch::outb(kChannel0Port, static_cast<uint8_t>(reload & 0xFF));
    arch::outb(kChannel0Port, static_cast<uint8_t>(reload >> 8));
    g_divisor = divisor;
}

uint32_t current_divisor() {
    return g_divisor;
}

uint32_t read_count() {
    // The latch and its two reads belong together: no thread may come between.
    arch::InterruptGuard guard;
    arch::outb(kCommandPort, kChannel0Latch);
    const uint32_t low = arch::inb(kChannel0Port);
    const uint32_t high = arch::inb(kChannel0Port);
    const uint32_t count = low | (high << 8);
    return count == 0 ? kMaxDivisor : count;
}

void Stopwatch::start() {
    m_divisor = g_divisor;
    VALK_ASSERT(m_divisor != 0, "pit: stopwatch before start_periodic()");
    m_last = read_count();
    m_cycles = 0;
}

uint64_t Stopwatch::elapsed_us() {
    const uint32_t now = read_count();
    m_cycles += cycles_between(m_last, now, m_divisor);
    m_last = now;
    return m_cycles * 1'000'000 / kInputFrequencyHz;
}

}  // namespace valk::drivers::pit
