// fileshare (ROADMAP 9.6): run three times at once. Each process appends lines to
// one shared file and keeps a private one, and gets the same descriptor numbers
// as the others for its own files. It ends without closing anything: the kernel
// does. The runner (kernel/syscall/file_demos.cpp) checks the shared file.

#include <stddef.h>
#include <stdint.h>

#include "lib/format.hpp"
#include "lib/string_view.hpp"
#include "user/ulib.hpp"

using namespace valk;

namespace {

constexpr char kShared[] = "/mnt/ata0p1/SHARED.TXT";
constexpr uint32_t kLines = 20;  // the runner counts on it

// "p00012 line 07\n", always 15 characters, so that a broken line shows.
struct Line {
    char m_text[16] = {};
    size_t m_size = 0;

    void operator()(lib::StringView text) {
        for (const char c : text) {
            if (m_size < sizeof(m_text)) {
                m_text[m_size++] = c;
            }
        }
    }
    [[nodiscard]] lib::StringView view() const { return lib::StringView{m_text, m_size}; }
};

[[nodiscard]] Line make_line(ulib::ProcessId pid, uint32_t number) {
    Line line;
    const lib::FormatArg args[] = {lib::make_format_arg(pid), lib::make_format_arg(number)};
    lib::format_to(line, "p%05u line %02u\n", lib::Span<const lib::FormatArg>{args});
    return line;
}

}  // namespace

int main() {
    const ulib::ProcessId pid = ulib::getpid();
    // Its own file: /mnt/ata0p1/OWN<last two digits of the PID>.TXT.
    char own_path[] = "/mnt/ata0p1/OWN00.TXT";
    own_path[15] = static_cast<char>('0' + pid / 10 % 10);
    own_path[16] = static_cast<char>('0' + pid % 10);

    const ulib::Result<ulib::FileDescriptor> shared =
        ulib::open(kShared, ulib::kOpenWrite | ulib::kOpenCreate | ulib::kOpenAppend);
    ulib::require(shared.ok(), "the shared file opens");
    const ulib::Result<ulib::FileDescriptor> own =
        ulib::open(own_path, ulib::kOpenRead | ulib::kOpenWrite | ulib::kOpenCreate |
                                 ulib::kOpenTruncate);
    ulib::require(own.ok(), "its own file opens");
    ulib::println("fileshare: process %u has descriptors %u (%s) and %u (%s)", pid, shared.value(),
                  kShared, own.value(), own_path);

    const uint64_t start = ulib::uptime_ms();
    for (uint32_t i = 0; i < kLines; ++i) {
        const Line line = make_line(pid, i);
        ulib::require(ulib::write(shared.value(), line.view()).ok(), "a line to the shared file");
        ulib::require(ulib::write(own.value(), line.view()).ok(), "a line to its own file");
        ulib::yield();
    }
    // Its own file holds its own lines and nothing else.
    const ulib::Result<ulib::FileDescriptor> check = ulib::open(own_path, ulib::kOpenRead);
    ulib::require(check.ok(), "its own file opens again");
    for (uint32_t i = 0; i < kLines; ++i) {
        const Line expected = make_line(pid, i);
        char text[16] = {};
        const ulib::Result<size_t> count = ulib::read(check.value(), text, expected.m_size);
        ulib::require(count.ok() && lib::StringView{text, count.value()} == expected.view(),
                      "its own file holds what it wrote");
    }
    // Open long enough for the runner to find the shared file in use.
    while (ulib::uptime_ms() < start + 400) {
        ulib::yield();
    }
    ulib::println("fileshare: process %u wrote %u lines to each; its own file is right; ends with "
                  "3 files open",
                  pid, kLines);
    return 0;
}
