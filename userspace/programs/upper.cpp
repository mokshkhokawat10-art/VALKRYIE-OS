// upper (ROADMAP 9.8): copies its standard input to its standard output in
// capital letters, line by line, until the input ends (Ctrl+D at the keyboard).
// A filter for pipes: echo hello | upper, upper < notes.txt > NOTES.TXT

#include "user/ulib.hpp"

using namespace valk;

int main() {
    for (;;) {
        char buffer[256];
        lib::StringView line;
        const ulib::Result<bool> read =
            ulib::read_line(lib::Span<char>{buffer, sizeof(buffer)}, line);
        if (!read.ok()) {
            ulib::println("upper: cannot read the input: %s", ulib::error_name(read.error()));
            return 1;
        }
        if (!read.value()) {
            return 0;
        }
        for (size_t i = 0; i < line.size(); ++i) {
            if (buffer[i] >= 'a' && buffer[i] <= 'z') {
                buffer[i] = static_cast<char>(buffer[i] - 'a' + 'A');
            }
        }
        ulib::println("%s", line);
    }
}
