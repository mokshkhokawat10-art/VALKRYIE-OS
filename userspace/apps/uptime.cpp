// uptime (ROADMAP 8.5B): uptime retrieval. uptime_ms() advances while the
// program yields, and never goes back.

#include <stdint.h>

#include "user/ulib.hpp"

using namespace valk;

int main() {
    constexpr uint64_t kWaitMs = 100;
    const uint64_t start = ulib::uptime_ms();
    uint64_t now = start;
    uint64_t yields = 0;
    while (now - start < kWaitMs) {
        ulib::yield();
        ++yields;
        const uint64_t later = ulib::uptime_ms();
        ulib::require(later >= now, "uptime_ms() never goes back");
        now = later;
    }
    ulib::println("uptime: uptime_ms() = %u; %u yield() calls later it is %u, %u ms on", start,
                  yields, now, now - start);
    return 0;
}
