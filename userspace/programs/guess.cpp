// guess (ROADMAP 9.7.4): a number game, for line input from the keyboard.
// guess [limit]: numbers from 1 to `limit` (default 100). Exit code 0 when the
// number is found, 1 when the player gives up with Ctrl+D or "quit".

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr uint64_t kDefaultLimit = 100;
constexpr uint64_t kMaxLimit = 1'000'000;

// Not random, only hard to foresee: the time since boot, stirred (SplitMix64).
[[nodiscard]] uint64_t pick(uint64_t limit) {
    uint64_t value = ulib::uptime_ms() + (uint64_t{ulib::getpid()} << 32);
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EB;
    return (value ^ (value >> 31)) % limit + 1;
}

}  // namespace

int main() {
    uint64_t limit = kDefaultLimit;
    if (ulib::argc() > 1 && (!ulib::parse_unsigned(ulib::arg(1), limit) || limit == 0 ||
                             limit > kMaxLimit)) {
        ulib::println("usage: guess [limit], a limit from 1 to %u", kMaxLimit);
        return 2;
    }
    const uint64_t number = pick(limit);
    ulib::println("I have a number from 1 to %u. Ctrl+D or \"quit\" gives up.", limit);
    for (uint32_t tries = 1;; ++tries) {
        ulib::print("Your guess: ");
        char buffer[32];
        lib::StringView line;
        const ulib::Result<bool> read = ulib::read_line(buffer, line);
        if (!read.ok()) {
            ulib::println("guess: cannot read the keyboard: %s", ulib::error_name(read.error()));
            return 3;
        }
        if (!read.value() || line == "quit") {
            ulib::println("It was %u.", number);
            return 1;
        }
        uint64_t guess = 0;
        if (!ulib::parse_unsigned(line, guess)) {
            ulib::println("\"%s\" is not a number.", line);
        } else if (guess < number) {
            ulib::println("Higher than %u.", guess);
        } else if (guess > number) {
            ulib::println("Lower than %u.", guess);
        } else {
            ulib::println("Right, %u, after %u %s.", number, tries,
                          lib::StringView{tries == 1 ? "try" : "tries"});
            return 0;
        }
    }
}
