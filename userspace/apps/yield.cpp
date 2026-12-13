// yield (ROADMAP 8.5B): scheduler yielding. Each yield() returns once the
// other ready threads have had their turn, and what the program keeps across
// the calls (a counter and a running checksum, which the compiler keeps in
// registers that a call must preserve, or on the stack) comes back intact.

#include <stdint.h>

#include "user/ulib.hpp"

using namespace valk;

namespace {

// The checksum the loop below computes, without the yields.
constexpr uint64_t checksum(uint32_t rounds) {
    uint64_t sum = 0;
    for (uint32_t i = 0; i < rounds; ++i) {
        sum = sum * 31 + i;
    }
    return sum;
}

}  // namespace

int main() {
    constexpr uint32_t kRounds = 100;
    const uint64_t before = ulib::uptime_ms();
    uint64_t sum = 0;
    for (uint32_t i = 0; i < kRounds; ++i) {
        ulib::yield();
        sum = sum * 31 + i;
    }
    const uint64_t after = ulib::uptime_ms();
    ulib::require(sum == checksum(kRounds), "values kept across yield() survive it");
    ulib::println("yield: %u yield() calls returned; the checksum kept across them is right "
                  "(0x%X); uptime %u -> %u ms",
                  kRounds, sum, before, after);
    return 0;
}
