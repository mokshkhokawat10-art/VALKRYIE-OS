#include "terminal/terminal.hpp"

#include <stddef.h>

namespace valk::terminal {

namespace {

using drivers::Key;
using drivers::KeyEvent;

constexpr lib::StringView kPrompt = "valkryie> ";
constexpr console::Color kPromptColor = console::Color::kLightGreen;
constexpr lib::StringView kSpaces = "        ";  // erasing, a few cells at a time

}  // namespace

void Terminal::set_line_handler(LineHandler handler, void* context) {
    m_handler = handler;
    m_context = context;
}

void Terminal::start() {
    if (m_console->cursor_column() != 0) {
        m_console->write("\n");
    }
    m_line.clear();
    prompt();
    m_started = true;
}

void Terminal::handle_key(const KeyEvent& event) {
    if (!m_started || !event.m_pressed) {
        return;
    }
    if (event.has(drivers::kModifierCtrl)) {
        if (event.m_key == Key::kCharacter) {
            switch (event.m_character) {
            case 'c':
            case 'C':
                cancel();
                break;
            case 'l':
            case 'L':
                redraw_screen();
                break;
            default:
                break;
            }
        }
        return;
    }
    switch (event.m_key) {
    case Key::kCharacter:
        if (!event.has(drivers::kModifierAlt)) {
            insert(event.m_character);
        }
        break;
    case Key::kEnter:
        submit();
        break;
    case Key::kBackspace:
        erase_before();
        break;
    case Key::kDelete:
        erase_at();
        break;
    case Key::kLeft:
        if (m_line.move_left()) {
            place_cursor(m_line.cursor());
        }
        break;
    case Key::kRight:
        if (m_line.move_right()) {
            place_cursor(m_line.cursor());
        }
        break;
    case Key::kHome:
        if (m_line.move_home()) {
            place_cursor(m_line.cursor());
        }
        break;
    case Key::kEnd:
        if (m_line.move_end()) {
            place_cursor(m_line.cursor());
        }
        break;
    default:
        break;  // Tab, Escape, the arrows up and down (history, ROADMAP 5.4), ...
    }
}

// The prompt in its colour; the line starts where it ends.
void Terminal::prompt() {
    const console::Color fg = m_console->foreground();
    const console::Color bg = m_console->background();
    m_console->set_color(kPromptColor, bg);
    m_console->write(kPrompt);
    m_console->set_color(fg, bg);
    m_start_row = m_console->cursor_row();
    m_start_column = m_console->cursor_column();
}

void Terminal::submit() {
    place_cursor(m_line.size());
    m_console->write("\n");
    if (m_handler != nullptr) {
        m_handler(m_line.text(), m_context);
    }
    m_line.clear();
    if (m_console->cursor_column() != 0) {
        m_console->write("\n");
    }
    prompt();
}

void Terminal::cancel() {
    place_cursor(m_line.size());
    m_console->write("^C\n");
    m_line.clear();
    prompt();
}

void Terminal::redraw_screen() {
    m_console->clear();
    prompt();
    m_console->write(m_line.text());
    follow_scroll(m_line.size());
    place_cursor(m_line.cursor());
}

void Terminal::insert(char c) {
    const size_t at = m_line.cursor();
    if (m_line.insert(c)) {
        redraw_from(at, 0);
    }
}

void Terminal::erase_before() {
    if (m_line.erase_before()) {
        redraw_from(m_line.cursor(), 1);
    }
}

void Terminal::erase_at() {
    if (m_line.erase_at()) {
        redraw_from(m_line.cursor(), 1);
    }
}

void Terminal::redraw_from(size_t position, size_t erase) {
    place_cursor(position);
    m_console->write(m_line.text().substr(position, m_line.size() - position));
    for (size_t left = erase; left > 0;) {
        const size_t count = left < kSpaces.size() ? left : kSpaces.size();
        m_console->write(kSpaces.substr(0, count));
        left -= count;
    }
    follow_scroll(m_line.size() + erase);
    place_cursor(m_line.cursor());
}

// Line position p is cell m_start_column + p counted from the start of
// m_start_row, row after row: the screen wraps at once after its last column.
void Terminal::place_cursor(size_t position) {
    const size_t columns = m_console->columns();
    if (columns == 0) {
        return;
    }
    const size_t cell = m_start_column + position;
    static_cast<void>(m_console->set_cursor(m_start_row + cell / columns, cell % columns));
}

void Terminal::follow_scroll(size_t end) {
    const size_t columns = m_console->columns();
    if (columns == 0) {
        return;
    }
    const size_t rows_below = (m_start_column + end) / columns;
    const size_t row = m_console->cursor_row();
    if (row < m_start_row + rows_below) {
        // A line taller than the screen has lost its first rows; the cursor
        // math then works from the top row.
        m_start_row = row >= rows_below ? row - rows_below : 0;
    }
}

}  // namespace valk::terminal
