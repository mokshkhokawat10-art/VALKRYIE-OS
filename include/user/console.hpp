#pragma once

// Console output for applications (ROADMAP 8.5B, ARCHITECTURE.md §9): text to
// the kernel console, through write() on syscall::kChannelConsole, which the
// kernel shows on the serial port and the screen like its own log.
//
// - write(text): the text as it is, in as many calls as its length needs.
// - print(format, args...) and println(format, args...): printf-style
//   formatting with lib/format.hpp, checked at compile time like the kernel
//   log's: conversions %d %i %u %x %X %c %s %p and %%, flags '-' and '0', a
//   width; a mismatched argument is a compile error. A format string must be a
//   constant: print other text with print("%s", text) or write(text).
//
// print() and println() build their text in a ConsoleBuffer on the stack and
// write it with one call per ConsoleBuffer::kCapacity bytes, so a line up to
// that length reaches the console in one piece. They report no error: their
// buffer is the program's own stack and the channel the console, which leaves
// the kernel no reason to refuse. write() returns the result.

#include <stddef.h>
#include <stdint.h>

#include "lib/format.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "user/result.hpp"

namespace valk::ulib {

// Writes all of `text` to the console, in calls of at most
// syscall::kMaxWriteLength bytes. The number of bytes written (0 for empty
// text, without a call), or the first error.
[[nodiscard]] Result<size_t> write(lib::StringView text);

// Text collected on the caller's stack and written to the console when full,
// when flushed and when destroyed.
class ConsoleBuffer {
public:
    static constexpr size_t kCapacity = 256;

    ConsoleBuffer() = default;
    ConsoleBuffer(const ConsoleBuffer&) = delete;
    ConsoleBuffer& operator=(const ConsoleBuffer&) = delete;
    ~ConsoleBuffer();

    // Adds `text`, writing the buffer out each time it is full.
    void append(lib::StringView text);

    // The same, so that a ConsoleBuffer is an output for lib::format_to().
    void operator()(lib::StringView text) { append(text); }

    // Adds formatted text, as print() does.
    template <typename... Args>
    void append_format(lib::FormatString<Args...> format, const Args&... args) {
        if constexpr (sizeof...(Args) == 0) {
            vappend_format(format.view(), {});
        } else {
            const lib::FormatArg packed[] = {lib::make_format_arg(args)...};
            vappend_format(format.view(), packed);
        }
    }

    void vappend_format(lib::StringView format, lib::Span<const lib::FormatArg> args);

    // Writes what the buffer holds and empties it. The bytes written since it
    // was made or last flushed, or the first error in that time.
    Result<size_t> flush();

private:
    void write_out();

    char m_data[kCapacity];
    size_t m_size = 0;
    size_t m_written = 0;
    Error m_error{};
    bool m_failed = false;
};

// The non-template back end of print() and println().
void vprint(lib::StringView format, lib::Span<const lib::FormatArg> args, bool newline);

template <typename... Args>
void print(lib::FormatString<Args...> format, const Args&... args) {
    if constexpr (sizeof...(Args) == 0) {
        vprint(format.view(), {}, false);
    } else {
        const lib::FormatArg packed[] = {lib::make_format_arg(args)...};
        vprint(format.view(), packed, false);
    }
}

// print(), then a newline, in the same write() as long as the line fits a
// ConsoleBuffer.
template <typename... Args>
void println(lib::FormatString<Args...> format, const Args&... args) {
    if constexpr (sizeof...(Args) == 0) {
        vprint(format.view(), {}, true);
    } else {
        const lib::FormatArg packed[] = {lib::make_format_arg(args)...};
        vprint(format.view(), packed, true);
    }
}

}  // namespace valk::ulib
