// Compile-time tests for include/console/console.hpp (ROADMAP 2.2). Compiled,
// never linked or run, with the i686 and the x86_64 flags (make check-i686,
// make check-x86_64).
//
// The Console runs on GridScreen: the VGA screen logic (TextGrid) on a plain
// array, so wrap and scroll behave as on the real screen.

#include <stddef.h>
#include <stdint.h>

#include "console/console.hpp"
#include "drivers/vga_text.hpp"
#include "lib/string_view.hpp"

namespace {

namespace vga = valk::drivers::vga;
using valk::console::Color;
using valk::console::Console;
using valk::console::Screen;
using valk::lib::StringView;

struct ArrayCells {
    uint16_t m_cells[vga::kCellCount] = {};

    constexpr uint16_t load(size_t index) const { return m_cells[index]; }
    constexpr void store(size_t index, uint16_t cell) { m_cells[index] = cell; }
    constexpr void move_cursor(uint16_t) {}
};

class GridScreen final : public Screen {
public:
    constexpr GridScreen() { m_grid.clear(); }

    constexpr size_t columns() const override { return vga::kColumns; }
    constexpr size_t rows() const override { return vga::kRows; }
    constexpr size_t cursor_row() const override { return m_grid.row(); }
    constexpr size_t cursor_column() const override { return m_grid.column(); }
    constexpr void write(StringView text) override { m_grid.write(text); }
    constexpr void set_color(Color fg, Color bg) override {
        m_grid.set_color(static_cast<vga::Color>(fg), static_cast<vga::Color>(bg));
    }
    constexpr void clear() override { m_grid.clear(); }
    constexpr bool set_cursor(size_t row, size_t column) override {
        return m_grid.set_cursor(row, column);
    }

    constexpr uint16_t cell(size_t row, size_t column) const {
        return m_grid.cells().m_cells[row * vga::kColumns + column];
    }
    constexpr char char_at(size_t row, size_t column) const {
        return static_cast<char>(cell(row, column) & 0xFF);
    }

private:
    vga::TextGrid<ArrayCells> m_grid;
};

constexpr bool cursor_at(const Console& console, size_t row, size_t column) {
    return console.cursor_row() == row && console.cursor_column() == column;
}

// ---- Tab -----------------------------------------------------------------------

constexpr bool tab_moves_to_next_stop() {
    GridScreen screen;
    Console console;
    console.attach(screen);
    console.write("a\tb");
    for (size_t column = 1; column < 8; ++column) {
        if (screen.char_at(0, column) != ' ') {
            return false;
        }
    }
    return screen.char_at(0, 8) == 'b' && cursor_at(console, 0, 9);
}
static_assert(tab_moves_to_next_stop());

constexpr bool tab_on_a_stop_moves_a_full_stop() {
    GridScreen screen;
    Console console;
    console.attach(screen);
    console.write("12345678\tX");
    return screen.char_at(0, 16) == 'X' && cursor_at(console, 0, 17);
}
static_assert(tab_on_a_stop_moves_a_full_stop());

// The end of the row is a stop: the row fills and wraps, as any full row does.
constexpr bool tab_near_row_end_wraps() {
    GridScreen screen;
    Console console;
    console.attach(screen);
    if (!console.set_cursor(0, 75)) {
        return false;
    }
    console.put('\t');
    return screen.char_at(0, 79) == ' ' && cursor_at(console, 1, 0);
}
static_assert(tab_near_row_end_wraps());

// ---- Backspace -----------------------------------------------------------------

constexpr bool backspace_does_not_erase() {
    GridScreen screen;
    Console console;
    console.attach(screen);
    console.write("abc\b");
    return screen.char_at(0, 2) == 'c' && cursor_at(console, 0, 2);
}
static_assert(backspace_does_not_erase());

constexpr bool backspace_space_backspace_erases() {
    GridScreen screen;
    Console console;
    console.attach(screen);
    console.write("abc\b \b");
    return screen.char_at(0, 1) == 'b' && screen.char_at(0, 2) == ' ' && cursor_at(console, 0, 2);
}
static_assert(backspace_space_backspace_erases());

constexpr bool backspace_at_column_0_goes_to_row_above() {
    GridScreen screen;
    Console console;
    console.attach(screen);
    console.write("x\n\b");
    return cursor_at(console, 0, 79);
}
static_assert(backspace_at_column_0_goes_to_row_above());

constexpr bool backspace_stops_at_origin() {
    GridScreen screen;
    Console console;
    console.attach(screen);
    console.write("\b\b");
    return cursor_at(console, 0, 0);
}
static_assert(backspace_stops_at_origin());

// ---- The rest goes to the screen as it is -----------------------------------------

constexpr bool newline_return_and_other_bytes_reach_the_screen() {
    GridScreen screen;
    Console console;
    console.attach(screen);
    console.write("ab\rc\n\x1B");
    return screen.char_at(0, 0) == 'c' && screen.char_at(0, 1) == 'b' &&
           screen.char_at(1, 0) == '\x1B' && cursor_at(console, 1, 1);
}
static_assert(newline_return_and_other_bytes_reach_the_screen());

constexpr bool cursor_and_clear() {
    GridScreen screen;
    Console console;
    console.attach(screen);
    console.write("text");
    if (!console.set_cursor(3, 4) || !cursor_at(console, 3, 4) || console.set_cursor(25, 0) ||
        console.set_cursor(0, 80) || !cursor_at(console, 3, 4)) {
        return false;
    }
    console.clear();
    return screen.char_at(0, 0) == ' ' && cursor_at(console, 0, 0) &&
           console.columns() == 80 && console.rows() == 25;
}
static_assert(cursor_and_clear());

// ---- Colours and attaching ----------------------------------------------------------

// Colours set before attach() apply to the screen attached later.
constexpr bool colours_survive_attach() {
    Console console;
    console.set_color(Color::kYellow, Color::kBlue);
    GridScreen screen;
    console.attach(screen);
    console.write("y");
    return screen.cell(0, 0) == 0x1E79 && console.foreground() == Color::kYellow &&
           console.background() == Color::kBlue;
}
static_assert(colours_survive_attach());

constexpr bool detached_console_drops_output() {
    Console console;
    console.write("dropped\b\t");
    return !console.attached() && !console.set_cursor(0, 0) && cursor_at(console, 0, 0) &&
           console.columns() == 0;
}
static_assert(detached_console_drops_output());

}  // namespace
