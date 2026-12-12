#pragma once

// The interactive terminal (ROADMAP 3.5, ARCHITECTURE.md §7): key events in, an
// edited command line on the console out. It shows a prompt, echoes what is
// typed into a LineEditor and redraws the part of the line that an edit moved.
// Enter hands the finished line to a line handler (the Day 5 shell) and starts
// a new prompt.
//
// Keys: printable characters insert at the cursor; Backspace and Delete erase;
// Left, Right, Home and End move; Enter submits; Ctrl+C drops the line; Ctrl+L
// clears the screen and redraws the line. Other keys are ignored.
//
// Normal kernel code only, one caller: the terminal writes to the console,
// which is not safe against interrupts (core/log.hpp).

#include <stddef.h>

#include "console/console.hpp"
#include "drivers/keyboard.hpp"
#include "lib/string_view.hpp"
#include "terminal/line_editor.hpp"

namespace valk::terminal {

// Called with each submitted line, on the row after it; whatever it writes
// appears before the next prompt. `context` is the value given with it.
using LineHandler = void (*)(lib::StringView line, void* context);

class Terminal {
public:
    constexpr explicit Terminal(console::Console& console) : m_console(&console) {}

    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;

    // The handler for submitted lines; nullptr: lines are dropped.
    void set_line_handler(LineHandler handler, void* context = nullptr);

    // Writes the first prompt, on a fresh row. Keys before start() are ignored.
    void start();

    void handle_key(const drivers::KeyEvent& event);

private:
    void prompt();
    void submit();
    void cancel();
    void redraw_screen();
    void insert(char c);
    void erase_before();
    void erase_at();

    // Rewrites the line from `position` to its end, then `erase` spaces over
    // cells it no longer covers, and puts the cursor back.
    void redraw_from(size_t position, size_t erase);
    // The console cursor at line position `position` (0 to size()).
    void place_cursor(size_t position);
    // After writing up to line position `end`: if the console scrolled, the
    // line's first row moved up with it.
    void follow_scroll(size_t end);

    console::Console* m_console;
    LineEditor m_line;
    LineHandler m_handler = nullptr;
    void* m_context = nullptr;
    size_t m_start_row = 0;  // where the line's first character is
    size_t m_start_column = 0;
    bool m_started = false;
};

}  // namespace valk::terminal
