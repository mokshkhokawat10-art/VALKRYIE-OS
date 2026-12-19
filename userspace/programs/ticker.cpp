// ticker (ROADMAP 9.8): prints "ticker: tick <n>" every `interval` milliseconds
// (default 1000), `count` times (default 5), then ends. Started in the background
// (run -b ticker) it writes while the user types at the shell: the line being
// typed moves below each tick instead of being cut by it.
//
//     ticker [count] [interval_ms]

#include "user/ulib.hpp"

using namespace valk;

int main() {
    uint64_t count = 5;
    uint64_t interval = 1000;
    if (ulib::argc() > 3 || (ulib::argc() > 1 && !ulib::parse_unsigned(ulib::arg(1), count)) ||
        (ulib::argc() > 2 && !ulib::parse_unsigned(ulib::arg(2), interval)) || interval == 0 ||
        count > 10'000) {
        ulib::println("usage: ticker [count] [interval_ms]");
        return 2;
    }
    uint64_t next = ulib::uptime_ms() + interval;
    for (uint64_t n = 1; n <= count; ++n) {
        while (ulib::uptime_ms() < next) {
            ulib::yield();  // no sleep call: give the CPU away until it is time
        }
        next += interval;
        ulib::println("ticker: tick %u of %u", n, count);
    }
    return 0;
}
