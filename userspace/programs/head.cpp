// head (ROADMAP 9.8): the first `count` lines (default 10) of its standard
// input, then it ends, even if more would come: a writer before it in a pipe
// then has no reader and ends too (seq 100000 | head -n 3).
//
//     head [-n count]

#include "user/ulib.hpp"

using namespace valk;

int main() {
    uint64_t count = 10;
    if (ulib::argc() == 3 && lib::StringView{ulib::arg(1)} == "-n") {
        if (!ulib::parse_unsigned(ulib::arg(2), count)) {
            ulib::println("usage: head [-n count]");
            return 2;
        }
    } else if (ulib::argc() != 1) {
        ulib::println("usage: head [-n count]");
        return 2;
    }
    for (uint64_t n = 0; n < count; ++n) {
        char buffer[256];
        lib::StringView line;
        const ulib::Result<bool> read =
            ulib::read_line(lib::Span<char>{buffer, sizeof(buffer)}, line);
        if (!read.ok()) {
            ulib::println("head: cannot read the input: %s", ulib::error_name(read.error()));
            return 1;
        }
        if (!read.value()) {
            break;
        }
        ulib::println("%s", line);
    }
    return 0;
}
