// wc (ROADMAP 9.8): counts the lines, words and bytes of its standard input, or
// of the files it is given, and prints "<lines> <words> <bytes>" for each.
//
//     wc [file]...         e.g. seq 10 | wc, wc < notes.txt, wc a.txt b.txt

#include "user/ulib.hpp"

using namespace valk;

namespace {

struct Counts {
    uint64_t m_lines = 0;
    uint64_t m_words = 0;
    uint64_t m_bytes = 0;
    bool m_in_word = false;

    void add(lib::StringView text) {
        for (const char c : text) {
            ++m_bytes;
            if (c == '\n') {
                ++m_lines;
            }
            const bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r';
            if (!space && !m_in_word) {
                ++m_words;
            }
            m_in_word = !space;
        }
    }
};

// Everything `descriptor` gives until its end. False, with the reason printed, on an error.
[[nodiscard]] bool count(ulib::FileDescriptor descriptor, const char* name, Counts& counts) {
    char buffer[256];
    for (;;) {
        const ulib::Result<size_t> got = ulib::read(descriptor, buffer, sizeof(buffer));
        if (!got.ok()) {
            ulib::println("wc: %s: %s", name, ulib::error_name(got.error()));
            return false;
        }
        if (got.value() == 0) {
            return true;
        }
        counts.add(lib::StringView{buffer, got.value()});
    }
}

}  // namespace

int main() {
    if (ulib::argc() < 2) {
        Counts counts;
        if (!count(syscall::kChannelInput, "input", counts)) {
            return 1;
        }
        ulib::println("%u %u %u", counts.m_lines, counts.m_words, counts.m_bytes);
        return 0;
    }
    int result = 0;
    for (int i = 1; i < ulib::argc(); ++i) {
        const ulib::Result<ulib::FileDescriptor> file = ulib::open(ulib::arg(i), ulib::kOpenRead);
        if (!file.ok()) {
            ulib::println("wc: %s: %s", ulib::arg(i), ulib::error_name(file.error()));
            result = 1;
            continue;
        }
        Counts counts;
        if (count(file.value(), ulib::arg(i), counts)) {
            ulib::println("%u %u %u %s", counts.m_lines, counts.m_words, counts.m_bytes,
                          ulib::arg(i));
        } else {
            result = 1;
        }
        static_cast<void>(ulib::close(file.value()));
    }
    return result;
}
