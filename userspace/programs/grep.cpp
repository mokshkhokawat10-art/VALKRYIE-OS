// grep (ROADMAP 9.8): the lines of its standard input, or of the files it is
// given, that contain `text`. -i ignores case, -v keeps the other lines. Exit
// code 0 if a line was printed, 1 if none, 2 on an error.
//
//     grep [-i] [-v] <text> [file]...     e.g. ls /bin | grep s, grep -i error < log

#include "user/ulib.hpp"

using namespace valk;

namespace {

struct Options {
    lib::StringView m_text;
    bool m_ignore_case = false;
    bool m_invert = false;
};

[[nodiscard]] constexpr char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] constexpr bool contains(lib::StringView line, lib::StringView text, bool fold) {
    if (text.size() > line.size()) {
        return false;
    }
    for (size_t start = 0; start + text.size() <= line.size(); ++start) {
        size_t i = 0;
        while (i < text.size() && (fold ? lower(line[start + i]) == lower(text[i])
                                        : line[start + i] == text[i])) {
            ++i;
        }
        if (i == text.size()) {
            return true;
        }
    }
    return false;
}

static_assert(contains("hello world", "o w", false));
static_assert(contains("Hello", "hEL", true) && !contains("Hello", "hEL", false));
static_assert(contains("x", "", false) && !contains("", "x", false));

// The lines of standard input (descriptor kChannelInput: one line per read) or a file.
class LineReader {
public:
    explicit LineReader(ulib::FileDescriptor descriptor) : m_descriptor(descriptor) {}

    // The next line without its '\n'; false at the end. A line longer than the
    // buffer comes in pieces.
    [[nodiscard]] ulib::Result<bool> next(lib::StringView& line) {
        size_t size = 0;
        for (;;) {
            if (m_start == m_end) {
                const ulib::Result<size_t> got =
                    ulib::read(m_descriptor, m_data, sizeof(m_data));
                if (!got.ok()) {
                    return got.error();
                }
                m_start = 0;
                m_end = got.value();
                if (m_end == 0) {
                    line = lib::StringView{m_line, size};
                    return size > 0;
                }
            }
            while (m_start < m_end) {
                const char c = m_data[m_start++];
                if (c == '\n') {
                    line = lib::StringView{m_line, size};
                    return true;
                }
                m_line[size++] = c;
                if (size == sizeof(m_line)) {
                    line = lib::StringView{m_line, size};
                    return true;
                }
            }
        }
    }

private:
    ulib::FileDescriptor m_descriptor;
    char m_data[256] = {};
    size_t m_start = 0;
    size_t m_end = 0;
    char m_line[256] = {};
};

// Prints the matching lines; how many, or -1 on an error.
[[nodiscard]] int64_t search(ulib::FileDescriptor descriptor, const char* name,
                             const Options& options) {
    LineReader reader{descriptor};
    int64_t matches = 0;
    for (;;) {
        lib::StringView line;
        const ulib::Result<bool> more = reader.next(line);
        if (!more.ok()) {
            ulib::println("grep: %s: %s", name, ulib::error_name(more.error()));
            return -1;
        }
        if (!more.value()) {
            return matches;
        }
        if (contains(line, options.m_text, options.m_ignore_case) != options.m_invert) {
            ulib::println("%s", line);
            ++matches;
        }
    }
}

}  // namespace

int main() {
    Options options;
    int index = 1;
    for (; index < ulib::argc(); ++index) {
        const lib::StringView word{ulib::arg(index)};
        if (word == "-i") {
            options.m_ignore_case = true;
        } else if (word == "-v") {
            options.m_invert = true;
        } else {
            break;
        }
    }
    if (index >= ulib::argc()) {
        ulib::println("usage: grep [-i] [-v] <text> [file]...");
        return 2;
    }
    options.m_text = lib::StringView{ulib::arg(index++)};
    int64_t total = 0;
    bool failed = false;
    if (index == ulib::argc()) {
        const int64_t found = search(syscall::kChannelInput, "input", options);
        failed = found < 0;
        total = found < 0 ? 0 : found;
    }
    for (; index < ulib::argc(); ++index) {
        const ulib::Result<ulib::FileDescriptor> file =
            ulib::open(ulib::arg(index), ulib::kOpenRead);
        if (!file.ok()) {
            ulib::println("grep: %s: %s", ulib::arg(index), ulib::error_name(file.error()));
            failed = true;
            continue;
        }
        const int64_t found = search(file.value(), ulib::arg(index), options);
        static_cast<void>(ulib::close(file.value()));
        if (found < 0) {
            failed = true;
        } else {
            total += found;
        }
    }
    if (failed) {
        return 2;
    }
    return total > 0 ? 0 : 1;
}
