#include "terminal/terminal.hpp"

#include <stddef.h>

namespace valk::terminal {

namespace {

using drivers::Key;
using drivers::KeyEvent;

constexpr console::Color kPromptColor = console::Color::kLightGreen;
constexpr lib::StringView kSpaces = "        ";  // erasing, a few cells at a time

}  // namespace

void Terminal::begin_line(lib::StringView text) {
    m_prompt_size = text.size() < kMaxPrompt ? text.size() : kMaxPrompt;
    for (size_t i = 0; i < m_prompt_size; ++i) {
        m_prompt[i] = text[i];
    }
    if (m_console->cursor_column() != 0) {
        m_console->write("\n");
    }
    m_line.clear();
    m_history.stop_browsing();
    prompt();
    m_for_program = false;
    m_end_of_input = false;
    m_hidden = false;
    m_editing = true;
}

void Terminal::begin_input() {
    m_prompt_size = 0;
    m_line.clear();
    m_history.stop_browsing();
    prompt();  // an empty one: only notes where the line starts
    m_for_program = true;
    m_end_of_input = false;
    m_hidden = false;
    m_editing = true;
}

void Terminal::hide() {
    const size_t columns = m_console->columns();
    const size_t rows = m_console->rows();
    if (!m_editing || m_hidden || columns == 0 || rows == 0) {
        return;
    }
    const size_t line_cell = m_start_row * columns + m_start_column;
    const size_t first = line_cell >= m_prompt_size ? line_cell - m_prompt_size : 0;
    size_t last = line_cell + m_line.size();  // one past the line's end
    // Not the screen's last cell: a character there would scroll the screen.
    if (last > rows * columns - 1) {
        last = rows * columns - 1;
    }
    static_cast<void>(m_console->set_cursor(first / columns, first % columns));
    for (size_t left = last > first ? last - first : 0; left > 0;) {
        const size_t count = left < kSpaces.size() ? left : kSpaces.size();
        m_console->write(kSpaces.substr(0, count));
        left -= count;
    }
    static_cast<void>(m_console->set_cursor(first / columns, first % columns));
    if (first % columns != 0) {
        m_console->write("\n");  // after a program's own prompt: the output below it
    }
    m_hidden = true;
}

void Terminal::show() {
    if (!m_editing || !m_hidden) {
        return;
    }
    m_hidden = false;
    if (m_console->cursor_column() != 0) {
        m_console->write("\n");
    }
    prompt();
    m_console->write(m_line.text());
    follow_scroll(m_line.size());
    place_cursor(m_line.cursor());
}

void Terminal::abandon() {
    m_editing = false;
    m_hidden = false;
    m_line.clear();
}

bool Terminal::handle_key(const KeyEvent& event) {
    if (!m_editing || !event.m_pressed) {
        return false;
    }
    show();  // output came after the line's last key: the line below it again
    if (event.has(drivers::kModifierCtrl)) {
        return event.m_key == Key::kCharacter && handle_control(event.m_character);
    }
    switch (event.m_key) {
    case Key::kCharacter:
        if (!event.has(drivers::kModifierAlt)) {
            insert(event.m_character);
        }
        break;
    case Key::kEnter:
        submit();
        return true;
    case Key::kBackspace:
        erase_before();
        break;
    case Key::kDelete:
        erase_at();
        break;
    case Key::kLeft:
        move(m_line.move_left());
        break;
    case Key::kRight:
        move(m_line.move_right());
        break;
    case Key::kHome:
        move(m_line.move_home());
        break;
    case Key::kEnd:
        move(m_line.move_end());
        break;
    case Key::kUp: {
        lib::StringView recalled;
        if (!m_for_program && m_history.older(m_line.text(), recalled)) {
            replace_line(recalled);
        }
        break;
    }
    case Key::kDown: {
        lib::StringView recalled;
        if (!m_for_program && m_history.newer(recalled)) {
            replace_line(recalled);
        }
        break;
    }
    default:
        break;  // Tab, Escape, Page Up/Down, function keys, ...
    }
    return false;
}

// True if it finished the line.
bool Terminal::handle_control(char c) {
    switch (c) {
    case 'a':
    case 'A':
        move(m_line.move_home());
        break;
    case 'e':
    case 'E':
        move(m_line.move_end());
        break;
    case 'u':
    case 'U':
        m_history.stop_browsing();
        replace_line({});
        break;
    case 'c':
    case 'C':
        cancel();
        break;
    case 'd':
    case 'D':
        if (m_for_program && m_line.empty()) {
            m_console->write("\n");
            m_end_of_input = true;
            m_editing = false;
            return true;
        }
        break;
    case 'l':
    case 'L':
        redraw_screen();
        break;
    default:
        break;
    }
    return false;
}

// The prompt in its colour; the line starts where it ends.
void Terminal::prompt() {
    const console::Color fg = m_console->foreground();
    const console::Color bg = m_console->background();
    m_console->set_color(kPromptColor, bg);
    m_console->write(lib::StringView{m_prompt, m_prompt_size});
    m_console->set_color(fg, bg);
    m_start_row = m_console->cursor_row();
    m_start_column = m_console->cursor_column();
}

void Terminal::submit() {
    place_cursor(m_line.size());
    m_console->write("\n");
    if (!m_for_program) {
        m_history.add(m_line.text());
    }
    m_editing = false;
}

void Terminal::cancel() {
    place_cursor(m_line.size());
    m_console->write("^C\n");
    m_line.clear();
    m_history.stop_browsing();
    prompt();
}

void Terminal::redraw_screen() {
    m_console->clear();
    prompt();
    m_console->write(m_line.text());
    follow_scroll(m_line.size());
    place_cursor(m_line.cursor());
}

void Terminal::screen_resized() {
    if (!m_editing) {
        return;
    }
    if (m_hidden) {
        show();
        return;
    }
    // The screen kept the rows up to the cursor's and cleared the ones below,
    // so the next row is free for a fresh copy of the line.
    m_console->write("\n");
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

void Terminal::move(bool moved) {
    if (moved) {
        place_cursor(m_line.cursor());
    }
}

void Terminal::replace_line(lib::StringView text) {
    const size_t old_size = m_line.size();
    m_line.assign(text);
    const size_t new_size = m_line.size();
    redraw_from(0, old_size > new_size ? old_size - new_size : 0);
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
