#include "drivers/pit.hpp"

#include <stdint.h>

#include "arch/x86/io.hpp"

namespace valk::drivers::pit {

namespace {

constexpr uint16_t kChannel0Port = 0x40;
constexpr uint16_t kCommandPort = 0x43;

// Mode/command byte: channel 0 (bits 7-6 = 00), access low byte then high byte
// (bits 5-4 = 11), mode 2 rate generator (bits 3-1 = 010), binary (bit 0 = 0).
constexpr uint8_t kChannel0RateGenerator = 0x34;

}  // namespace

void start_periodic(uint32_t divisor) {
    // 65536 does not fit the 16-bit reload register; the PIT reads 0 as 65536.
    const auto reload = static_cast<uint16_t>(divisor == kMaxDivisor ? 0 : divisor);
    arch::outb(kCommandPort, kChannel0RateGenerator);
    arch::outb(kChannel0Port, static_cast<uint8_t>(reload & 0xFF));
    arch::outb(kChannel0Port, static_cast<uint8_t>(reload >> 8));
}

}  // namespace valk::drivers::pit
