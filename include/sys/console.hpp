#pragma once

// Terminal I/O services (ROADMAP 5.1, 5.2): output to the console, mirrored
// to serial, and edited input lines from the keyboard.

#include <stddef.h>
#include <stdint.h>

#include "lib/format.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "sys/types.hpp"

namespace valk::sys {

// The console's 16 colours, in the same (CGA) order.
enum class Color : uint8_t {
    kBlack = 0,
    kBlue,
    kGreen,
    kCyan,
    kRed,
    kMagenta,
    kBrown,
    kLightGray,
    kDarkGray,
    kLightBlue,
    kLightGreen,
    kLightCyan,
    kLightRed,
    kLightMagenta,
    kYellow,
    kWhite,
};

// Writes `text` to the calling process's standard output (sys/fs.hpp): the
// console and serial, unless it was redirected. '\n' starts a new row.
void write(lib::StringView text);

// Writes `text` to the console and serial whatever the standard output is: for
// error messages, which a redirection should not hide (ROADMAP 9.8).
void write_console(lib::StringView text);

// Colours of the text written next (screen only).
void set_color(Color foreground, Color background = Color::kBlack);

// Clears the screen; the cursor goes to the top left.
void clear_screen();

// Starts a new row, unless the cursor is at the start of one: after a program's
// output, which may end anywhere (ROADMAP 9.7).
void fresh_line();

// The console's size in character cells.
[[nodiscard]] size_t screen_columns();
[[nodiscard]] size_t screen_rows();

// Shows `prompt` on a fresh row and lets the user edit one line: printable
// keys insert, Backspace and Delete erase, Left, Right, Home and End (and
// Ctrl+A, Ctrl+E) move, Up and Down walk the history, Ctrl+U clears the line,
// Ctrl+C abandons it, Ctrl+L clears the screen. Enter ends it: the text is
// copied into `buffer` (no NUL), `length` is set, and the line goes into the
// history. Blocks until then, and as long as a program in the foreground has the
// keyboard (sys/process.hpp). kInvalidArgument if `buffer` cannot hold the
// longest line (kMaxLine); kUnsupported without a keyboard.
inline constexpr size_t kMaxLine = 255;
[[nodiscard]] Status read_line(lib::StringView prompt, lib::Span<char> buffer, size_t& length);

namespace detail {

// Collects formatted output and hands it to write() in pieces of up to
// kCapacity characters, so print() costs few calls.
class PrintBuffer {
public:
    static constexpr size_t kCapacity = 128;

    // `console`: to write_console() instead of write().
    constexpr explicit PrintBuffer(bool console = false) : m_console(console) {}

    void operator()(lib::StringView text) {
        for (size_t i = 0; i < text.size(); ++i) {
            if (m_size == kCapacity) {
                flush();
            }
            m_data[m_size++] = text[i];
        }
    }

    void flush() {
        if (m_size != 0) {
            if (m_console) {
                write_console(lib::StringView{m_data, m_size});
            } else {
                write(lib::StringView{m_data, m_size});
            }
            m_size = 0;
        }
    }

private:
    char m_data[kCapacity] = {};
    size_t m_size = 0;
    bool m_console = false;
};

}  // namespace detail

// Formatted output (lib/format.hpp), checked at compile time, then write().
template <typename... Args>
void print(lib::FormatString<Args...> format, const Args&... args) {
    detail::PrintBuffer out;
    if constexpr (sizeof...(Args) == 0) {
        lib::format_to(out, format.view(), {});
    } else {
        const lib::FormatArg packed[] = {lib::make_format_arg(args)...};
        lib::format_to(out, format.view(), packed);
    }
    out.flush();
}

// The same, then write_console(): error messages (ROADMAP 9.8).
template <typename... Args>
void print_console(lib::FormatString<Args...> format, const Args&... args) {
    detail::PrintBuffer out{true};
    if constexpr (sizeof...(Args) == 0) {
        lib::format_to(out, format.view(), {});
    } else {
        const lib::FormatArg packed[] = {lib::make_format_arg(args)...};
        lib::format_to(out, format.view(), packed);
    }
    out.flush();
}

}  // namespace valk::sys
