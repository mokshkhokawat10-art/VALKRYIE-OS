#pragma once

// Kernel text console (ARCHITECTURE.md §7): a front end that kernel code writes
// to, over a replaceable backend, the Screen. Two layers:
// - Screen: a grid of character cells with a cursor. It draws text, moves to
//   the next row on '\n' and at the end of a row, goes to column 0 on '\r',
//   and scrolls up when the cursor would leave the last row. VgaScreen
//   (console/vga_screen.hpp) is the VGA text-mode screen; a framebuffer screen
//   can replace it (ROADMAP 3.4).
// - Console: adds what does not depend on the screen: backspace and tab, colour
//   state that survives a change of screen, and formatted output. Its logic is
//   constexpr, so tests/compile/ checks it in both modes.
// Polled and synchronous, like the log: no allocation, usable with interrupts
// off. Not yet safe against interrupts (core/log.hpp explains why).

#include <stddef.h>
#include <stdint.h>

#include "lib/format.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::console {

// The 16 colours of the console palette, in the CGA order that VGA text mode
// uses, so the VGA screen converts by value. A framebuffer screen maps them to RGB.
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

// Tab stops are every kTabWidth columns; the end of a row is a stop too.
inline constexpr size_t kTabWidth = 8;

// The backend of a Console. Positions are (row, column), from (0, 0) at the top
// left; the cursor is always on the screen. Every byte other than '\n' and '\r'
// is drawn as a character: the Console handles '\b' and '\t' itself.
class Screen {
public:
    [[nodiscard]] virtual size_t columns() const = 0;
    [[nodiscard]] virtual size_t rows() const = 0;
    [[nodiscard]] virtual size_t cursor_row() const = 0;
    [[nodiscard]] virtual size_t cursor_column() const = 0;

    // Draws `text` at the cursor in the current colours, wrapping and scrolling.
    virtual void write(lib::StringView text) = 0;

    // Colours of the text, clears and scrolls that follow.
    virtual void set_color(Color fg, Color bg) = 0;

    // Fills the screen with spaces in the current colours; cursor to (0, 0).
    virtual void clear() = 0;

    // False, cursor unchanged, if (row, column) is off the screen.
    [[nodiscard]] virtual bool set_cursor(size_t row, size_t column) = 0;

    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;

protected:
    constexpr Screen() = default;
    // Not virtual: screens are never deleted through a Screen pointer (no heap).
    ~Screen() = default;
};

// The console. Until attach(), output is dropped and the cursor reads (0, 0).
// '\n' and '\r' and line wrap are the screen's; '\b' moves the cursor one cell
// back without erasing (so "\b \b" erases), from column 0 to the end of the
// row above, and not past (0, 0); '\t' writes spaces up to the next tab stop.
class Console {
public:
    constexpr Console() = default;

    Console(const Console&) = delete;
    Console& operator=(const Console&) = delete;

    // Sends all output to `screen` from now on and gives it the console's
    // colours. The screen keeps its contents and its cursor, so switching
    // screens does not clear anything.
    constexpr void attach(Screen& screen) {
        m_screen = &screen;
        m_screen->set_color(m_fg, m_bg);
    }

    constexpr void detach() { m_screen = nullptr; }

    [[nodiscard]] constexpr bool attached() const { return m_screen != nullptr; }

    [[nodiscard]] constexpr size_t columns() const {
        return m_screen != nullptr ? m_screen->columns() : 0;
    }
    [[nodiscard]] constexpr size_t rows() const {
        return m_screen != nullptr ? m_screen->rows() : 0;
    }
    [[nodiscard]] constexpr size_t cursor_row() const {
        return m_screen != nullptr ? m_screen->cursor_row() : 0;
    }
    [[nodiscard]] constexpr size_t cursor_column() const {
        return m_screen != nullptr ? m_screen->cursor_column() : 0;
    }

    constexpr void put(char c) { write(lib::StringView{&c, 1}); }

    constexpr void write(lib::StringView text) {
        if (m_screen == nullptr) {
            return;
        }
        // Runs of text go to the screen as they are; '\b' and '\t' are done here.
        size_t start = 0;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] != '\b' && text[i] != '\t') {
                continue;
            }
            write_run(text.substr(start, i - start));
            if (text[i] == '\b') {
                backspace();
            } else {
                tab();
            }
            start = i + 1;
        }
        write_run(text.substr(start, text.size() - start));
    }

    // Formatted text (lib/format.hpp), checked at compile time like the log's.
    // Screen only: unlike log::print, nothing goes to serial.
    template <typename... Args>
    void print(lib::FormatString<Args...> format, const Args&... args) {
        if constexpr (sizeof...(Args) == 0) {
            vprint(format.view(), {});
        } else {
            const lib::FormatArg packed[] = {lib::make_format_arg(args)...};
            vprint(format.view(), packed);
        }
    }

    // Fills the screen with spaces in the current colours; cursor to (0, 0).
    constexpr void clear() {
        if (m_screen != nullptr) {
            m_screen->clear();
        }
    }

    // False, cursor unchanged, if (row, column) is off the screen or no screen
    // is attached.
    [[nodiscard]] constexpr bool set_cursor(size_t row, size_t column) {
        return m_screen != nullptr && m_screen->set_cursor(row, column);
    }

    // Colours of the text, clears and scrolls that follow. Light grey on black
    // at first. Kept across attach(), so they apply to any screen.
    constexpr void set_color(Color fg, Color bg) {
        m_fg = fg;
        m_bg = bg;
        if (m_screen != nullptr) {
            m_screen->set_color(fg, bg);
        }
    }

    [[nodiscard]] constexpr Color foreground() const { return m_fg; }
    [[nodiscard]] constexpr Color background() const { return m_bg; }

private:
    constexpr void write_run(lib::StringView text) {
        if (!text.empty()) {
            m_screen->write(text);
        }
    }

    constexpr void backspace() {
        const size_t row = m_screen->cursor_row();
        const size_t column = m_screen->cursor_column();
        if (column > 0) {
            static_cast<void>(m_screen->set_cursor(row, column - 1));
        } else if (row > 0) {
            static_cast<void>(m_screen->set_cursor(row - 1, m_screen->columns() - 1));
        }
    }

    constexpr void tab() {
        constexpr lib::StringView kSpaces = "        ";
        static_assert(kSpaces.size() == kTabWidth);
        const size_t column = m_screen->cursor_column();
        const size_t to_row_end = m_screen->columns() - column;
        const size_t to_stop = kTabWidth - column % kTabWidth;
        write_run(kSpaces.substr(0, to_stop < to_row_end ? to_stop : to_row_end));
    }

    // The back end of print(): formats into write().
    void vprint(lib::StringView format, lib::Span<const lib::FormatArg> args);

    Screen* m_screen = nullptr;
    Color m_fg = Color::kLightGray;
    Color m_bg = Color::kBlack;
};

}  // namespace valk::console
