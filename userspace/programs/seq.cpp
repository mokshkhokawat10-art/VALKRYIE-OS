// seq (ROADMAP 9.8): prints the numbers from `first` (default 1) to `last`, one
// per line, to its standard output: the console, a file (seq 5 > numbers) or a
// pipe (seq 100 | wc).
//
//     seq [first] last

#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr uint64_t kMaxNumbers = 100'000;

[[nodiscard]] int usage() {
    ulib::println("usage: seq [first] last (at most %u numbers)", kMaxNumbers);
    return 2;
}

}  // namespace

int main() {
    uint64_t first = 1;
    uint64_t last = 0;
    if (ulib::argc() == 2) {
        if (!ulib::parse_unsigned(ulib::arg(1), last)) {
            return usage();
        }
    } else if (ulib::argc() == 3) {
        if (!ulib::parse_unsigned(ulib::arg(1), first) ||
            !ulib::parse_unsigned(ulib::arg(2), last)) {
            return usage();
        }
    } else {
        return usage();
    }
    if (last >= first && last - first >= kMaxNumbers) {
        return usage();
    }
    for (uint64_t n = first; n <= last; ++n) {
        ulib::println("%u", n);
    }
    return 0;
}
