#pragma once

// The interactive terminal (ROADMAP 3.5, 5.2, 5.4; ARCHITECTURE.md §7): key
// events in, an edited command line on the console out. begin_line() shows a
// prompt; handle_key() edits the line in a LineEditor and redraws the part of
// it that an edit moved, until Enter submits it. The caller (sys::read_line(),
// kernel/services/) then takes line(), runs the command, and asks for the next
// line. Between lines, keys are not consumed: they wait in the keyboard queue.
//
// Keys while editing: printable characters insert at the cursor; Backspace and
// Delete erase; Left, Right, Home and End (and Ctrl+A, Ctrl+E) move; Up and
// Down walk the history, keeping the line being typed; Ctrl+U clears the line;
// Enter submits; Ctrl+C drops the line; Ctrl+L clears the screen and redraws
// the line. Other keys are ignored.
//
// begin_input() edits a line for a ring-3 program instead (ROADMAP 9.7.4), with the
// same keys but: it starts where the cursor is, after the program's own prompt;
// there is no history, so a program's input does not mix with the commands;
// Ctrl+D on an empty line ends the input. Ctrl+C never gets here then: it ends
// the program (kernel/services/console_service.cpp).
//
// Normal kernel code only, one caller at a time: the terminal writes to the
// console, which is not safe against interrupts (core/log.hpp).

#include <stddef.h>

#include "console/console.hpp"
#include "drivers/keyboard.hpp"
#include "lib/string_view.hpp"
#include "terminal/history.hpp"
#include "terminal/line_editor.hpp"

namespace valk::terminal {

class Terminal {
public:
    // A longer prompt is cut.
    static constexpr size_t kMaxPrompt = 64;

    constexpr explicit Terminal(console::Console& console) : m_console(&console) {}

    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;

    // Starts a new, empty line: `prompt` on a fresh row, then editing.
    void begin_line(lib::StringView prompt);

    // Starts an empty line at the cursor, without prompt or history.
    void begin_input();

    // Handles one key. True when it was Enter: the line is finished, line()
    // holds it, it is in the history, and the cursor is on the next row. True
    // also for the Ctrl+D that ends a program's input: end_of_input() then.
    // Keys are ignored (false) when no line is being edited.
    [[nodiscard]] bool handle_key(const drivers::KeyEvent& event);

    [[nodiscard]] bool editing() const { return m_editing; }

    // Whether Ctrl+D finished the line of begin_input().
    [[nodiscard]] bool end_of_input() const { return m_end_of_input; }

    // The screen changed size (the desktop's terminal window, ROADMAP 7.2):
    // the line being edited, laid out for the old width, is shown again with
    // its prompt from the next row. Nothing happens between lines.
    void screen_resized();

    // Other output while a line is edited (ROADMAP 9.8): hide() takes the prompt
    // and the line off the screen and leaves the cursor where the prompt began, on
    // a row of its own, so that the output goes there; show() writes them again
    // below the output, where the editing goes on. A key typed while the line is
    // hidden shows it first. Neither does anything between lines.
    void hide();
    void show();
    [[nodiscard]] bool hidden() const { return m_hidden; }

    // Stops editing without touching the screen: the program the line was for has
    // been ended (Ctrl+C).
    void abandon();

    // The line being edited, or the one just submitted until begin_line().
    [[nodiscard]] lib::StringView line() const { return m_line.text(); }

    [[nodiscard]] const History& history() const { return m_history; }

private:
    void prompt();
    void submit();
    void cancel();
    void redraw_screen();
    void insert(char c);
    void erase_before();
    void erase_at();
    void move(bool moved);
    // Puts `text` in place of the line (history recall, Ctrl+U).
    void replace_line(lib::StringView text);
    [[nodiscard]] bool handle_control(char c);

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
    History m_history;
    char m_prompt[kMaxPrompt] = {};
    size_t m_prompt_size = 0;
    size_t m_start_row = 0;  // where the line's first character is
    size_t m_start_column = 0;
    bool m_editing = false;
    bool m_for_program = false;   // begin_input(), not begin_line()
    bool m_end_of_input = false;
    bool m_hidden = false;        // hide() took the line off the screen
};

}  // namespace valk::terminal
