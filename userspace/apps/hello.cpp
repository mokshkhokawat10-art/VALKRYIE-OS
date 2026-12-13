// hello (ROADMAP 8.5B): console output through the user-space library.
// write() with its result checked, print() and println() with formatting, and
// a ConsoleBuffer line longer than the buffer, which goes out in two write()
// calls and still arrives whole.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "user/ulib.hpp"

using namespace valk;

int main() {
    constexpr lib::StringView kGreeting = "hello: hello from ring 3, through ulib::write()\n";
    const ulib::Result<size_t> written = ulib::write(kGreeting);
    ulib::require(written.ok() && written.value() == kGreeting.size(),
                  "write() returns the length of its text");

    ulib::println("hello: println() formats integers: %d, %d, %u, 0x%X, 0x%x", 42, -42, UINT64_MAX,
                  0xC0FFEEu, 0xBEEFu);
    ulib::println("hello: and fields: [%6d] [%-6d] [%06d] [%c] [%s]", 123, 123, -123, 'v', "text");
    ulib::print("hello: print() leaves the line open, ");
    ulib::println("println() ends it");

    constexpr lib::StringView kPrefix = "hello: a long line, 26 x 10 digits: ";
    constexpr size_t kRepeats = 26;
    constexpr lib::StringView kDigits = "0123456789";
    ulib::ConsoleBuffer line;
    line.append(kPrefix);
    for (size_t i = 0; i < kRepeats; ++i) {
        line.append(kDigits);
    }
    line.append("\n");
    const ulib::Result<size_t> long_line = line.flush();
    const size_t long_length = kPrefix.size() + kRepeats * kDigits.size() + 1;
    ulib::require(long_line.ok() && long_line.value() == long_length,
                  "a line longer than the buffer is written in full");

    ulib::println("hello: write() returned %u, its text's length; the long line, %u bytes, "
                  "took two write() calls of at most %u",
                  written.value(), long_line.value(), ulib::ConsoleBuffer::kCapacity);
    return 0;
}
