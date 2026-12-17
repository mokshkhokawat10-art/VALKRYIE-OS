// spin (ROADMAP 9.7.5): computes without ever calling the kernel, so nothing but
// Ctrl+C, or whoever started it, can stop it. With "spin <seconds>" it looks at
// the clock now and then and ends by itself.

#include "user/ulib.hpp"

using namespace valk;

namespace {

constinit volatile uint64_t g_turns = 0;

void turn(uint32_t times) {
    for (uint32_t i = 0; i < times; ++i) {
        g_turns = g_turns + 1;
    }
}

}  // namespace

int main() {
    uint64_t seconds = 0;
    if (ulib::argc() > 1 &&
        (!ulib::parse_unsigned(ulib::arg(1), seconds) || seconds == 0 || seconds > 3600)) {
        ulib::println("usage: spin [seconds], 1 to 3600");
        return 2;
    }
    if (seconds == 0) {
        ulib::println("spin: process %u computes until it is stopped", ulib::getpid());
        for (;;) {
            turn(1'000'000);
        }
    }
    ulib::println("spin: process %u computes for %u s", ulib::getpid(), seconds);
    const uint64_t end = ulib::uptime_ms() + seconds * 1000;
    while (ulib::uptime_ms() < end) {
        turn(1'000'000);
    }
    ulib::println("spin: process %u is done", ulib::getpid());
    return 0;
}
