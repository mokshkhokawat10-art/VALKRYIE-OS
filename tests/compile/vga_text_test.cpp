// Compile-time tests for include/drivers/vga_text.hpp (ROADMAP 1.6). Every check
// is a static_assert. The file is compiled, never linked or run, with the i686
// flags (make check-i686) and the x86_64 flags (make check-x86_64).
//
// TextGrid runs here on ArrayCells, a plain array in place of the VGA buffer.
// Constant evaluation rejects an access outside an array, so any cell index
// TextGrid computes outside the screen fails the build as well.

#include <stddef.h>
#include <stdint.h>

#include "drivers/vga_text.hpp"
#include "lib/string_view.hpp"
#include "memory/address.hpp"
#include "memory/phys_map.hpp"

namespace {

using valk::drivers::vga::CellStore;
using valk::drivers::vga::Color;
using valk::drivers::vga::kCellCount;
using valk::drivers::vga::kColumns;
using valk::drivers::vga::kDefaultAttribute;
using valk::drivers::vga::kRows;
using valk::drivers::vga::kTextBufferPhys;
using valk::drivers::vga::make_attribute;
using valk::drivers::vga::make_cell;
using valk::drivers::vga::TextBuffer;
using valk::drivers::vga::TextGrid;
using valk::lib::StringView;

constexpr uint16_t kNoCursor = 0xFFFF;  // the cursor store was never told a position

struct ArrayCells {
    uint16_t m_cells[kCellCount] = {};
    uint16_t m_cursor = kNoCursor;
    size_t m_cursor_moves = 0;

    constexpr uint16_t load(size_t index) const { return m_cells[index]; }
    constexpr void store(size_t index, uint16_t cell) { m_cells[index] = cell; }
    constexpr void move_cursor(uint16_t position) {
        m_cursor = position;
        ++m_cursor_moves;
    }
};
static_assert(CellStore<ArrayCells>);

using Grid = TextGrid<ArrayCells>;

constexpr uint8_t kGray = 0x07;  // light grey on black
constexpr uint16_t kBlank = 0x0720;

// ---- Helpers ------------------------------------------------------------------

constexpr uint16_t cell_at(const Grid& grid, size_t row, size_t column) {
    return grid.cells().m_cells[row * kColumns + column];
}

// A grid whose every cell holds a marker, as if earlier output were on screen.
constexpr Grid dirty_grid() {
    Grid grid;
    for (size_t i = 0; i < kCellCount; ++i) {
        grid.cells().m_cells[i] = make_cell('#', 0x4E);
    }
    return grid;
}

// Row `row` holds `text` in `text_attribute` from column 0, then blanks in
// `blank_attribute` (the colours the row was cleared with).
constexpr bool row_is(const Grid& grid, size_t row, StringView text, uint8_t text_attribute,
                      uint8_t blank_attribute = kGray) {
    for (size_t column = 0; column < kColumns; ++column) {
        const uint16_t expected = column < text.size()
                                      ? make_cell(text.data()[column], text_attribute)
                                      : make_cell(' ', blank_attribute);
        if (cell_at(grid, row, column) != expected) {
            return false;
        }
    }
    return true;
}

constexpr bool row_blank(const Grid& grid, size_t row, uint8_t attribute = kGray) {
    return row_is(grid, row, "", attribute, attribute);
}

// Every row from `first` to the last is blank.
constexpr bool rows_blank_from(const Grid& grid, size_t first, uint8_t attribute = kGray) {
    for (size_t row = first; row < kRows; ++row) {
        if (!row_blank(grid, row, attribute)) {
            return false;
        }
    }
    return true;
}

// The cursor is at (row, column), and the cursor store was told that position.
constexpr bool cursor_at(const Grid& grid, size_t row, size_t column) {
    return grid.row() == row && grid.column() == column &&
           grid.cells().m_cursor == row * kColumns + column;
}

// "L" and two digits, e.g. "L07": the marker of line n in the scrolling tests.
struct LineLabel {
    char m_text[3];
    constexpr StringView view() const { return StringView{m_text, 3}; }
};

constexpr LineLabel line_label(size_t n) {
    return LineLabel{{'L', static_cast<char>('0' + n / 10 % 10), static_cast<char>('0' + n % 10)}};
}

// Writes lines first..end-1, each its label and '\n', onto a cleared grid.
constexpr Grid grid_with_lines(size_t first, size_t end) {
    Grid grid;
    grid.clear();
    for (size_t n = first; n < end; ++n) {
        grid.write(line_label(n).view());
        grid.write("\n");
    }
    return grid;
}

// ---- Geometry and the text buffer ---------------------------------------------

static_assert(kColumns == 80 && kRows == 25 && kCellCount == 2000);
static_assert(sizeof(TextBuffer) == 4000);
static_assert(kTextBufferPhys == valk::mm::PhysAddr{0xB8000});

// ---- Address translation of the text buffer -----------------------------------

constexpr bool buffer_translates() {
    valk::mm::VirtAddr out{0xDEAD'BEEF};
    const bool ok = valk::mm::phys_to_virt(kTextBufferPhys, sizeof(TextBuffer), out);
    return ok && out.value() == valk::mm::kPhysMapOffset + 0xB8000;
}
static_assert(buffer_translates());
// The address the boot log's vga: line prints: the higher-half alias on x86_64
// (ROADMAP X.2), the identity on i686 (Day 1). The mapping constants themselves
// are checked in memory_address_test.cpp.
constexpr uintptr_t kTextBufferVirt =
    sizeof(void*) == 8 ? static_cast<uintptr_t>(0xFFFF'FFFF'800B'8000) : uintptr_t{0xB8000};
static_assert(valk::mm::kPhysMapOffset + 0xB8000 == kTextBufferVirt);
// The whole buffer lies below 1 GiB, inside the x86_64 boot mapping (ARCHITECTURE.md §3).
static_assert(kTextBufferPhys.value() + sizeof(TextBuffer) <= uint64_t{1} << 30);

// ---- Attributes and cells -----------------------------------------------------

static_assert(kDefaultAttribute == 0x07);
static_assert(make_attribute(Color::kLightGray, Color::kBlack) == 0x07);
static_assert(make_attribute(Color::kWhite, Color::kBlue) == 0x1F);
static_assert(make_attribute(Color::kYellow, Color::kRed) == 0x4E);
static_assert(make_attribute(Color::kBlack, Color::kLightGray) == 0x70);
static_assert(make_attribute(Color::kLightCyan, Color::kBlack) == 0x0B);
static_assert(make_attribute(Color::kLightRed, Color::kBlack) == 0x0C);
static_assert(make_attribute(Color::kWhite, Color::kWhite) == 0xFF);

constexpr bool all_attributes_encode() {
    for (uint8_t fg = 0; fg < 16; ++fg) {
        for (uint8_t bg = 0; bg < 16; ++bg) {
            if (make_attribute(static_cast<Color>(fg), static_cast<Color>(bg)) != (bg << 4 | fg)) {
                return false;
            }
        }
    }
    return true;
}
static_assert(all_attributes_encode());
// A value outside the enumeration cannot spill into the other nibble.
static_assert(make_attribute(static_cast<Color>(0x1F), Color::kBlack) == 0x0F);
static_assert(make_attribute(Color::kBlack, static_cast<Color>(0x12)) == 0x20);

static_assert(make_cell('A', 0x1F) == 0x1F41);
static_assert(make_cell(' ', 0x07) == kBlank);
static_assert(make_cell('\0', 0x07) == 0x0700);
// Bytes from 0x80 up (code page 437 graphics) must not sign-extend into the attribute.
static_assert(make_cell('\xDB', 0x07) == 0x07DB);
static_assert(make_cell('\xFF', 0x00) == 0x00FF);
static_assert(make_cell('\x80', 0x4E) == 0x4E80);

// ---- Initial state and clearing -----------------------------------------------

static_assert(Grid{}.row() == 0 && Grid{}.column() == 0 && Grid{}.attribute() == kGray);

constexpr bool clear_blanks_every_cell() {
    Grid grid = dirty_grid();
    grid.clear();
    return rows_blank_from(grid, 0) && cursor_at(grid, 0, 0);
}
static_assert(clear_blanks_every_cell());

constexpr bool clear_uses_current_colours() {
    Grid grid = dirty_grid();
    grid.set_color(Color::kYellow, Color::kBlue);
    grid.clear();
    return rows_blank_from(grid, 0, 0x1E) && grid.attribute() == 0x1E;
}
static_assert(clear_uses_current_colours());

constexpr bool clear_returns_cursor_home() {
    Grid grid;
    grid.clear();
    grid.write("abc\ndef");
    grid.clear();
    return rows_blank_from(grid, 0) && cursor_at(grid, 0, 0);
}
static_assert(clear_returns_cursor_home());

// ---- Characters and strings ---------------------------------------------------

constexpr bool write_places_characters() {
    Grid grid;
    grid.clear();
    grid.write("AB");
    return row_is(grid, 0, "AB", kGray) && rows_blank_from(grid, 1) && cursor_at(grid, 0, 2);
}
static_assert(write_places_characters());

constexpr bool writes_continue_at_cursor() {
    Grid grid;
    grid.clear();
    grid.write("VALK");
    grid.write("RYIE");
    grid.put('!');
    return row_is(grid, 0, "VALKRYIE!", kGray) && cursor_at(grid, 0, 9);
}
static_assert(writes_continue_at_cursor());

constexpr bool empty_write_changes_nothing() {
    Grid grid;
    grid.clear();
    grid.write("x");
    grid.write("");
    return row_is(grid, 0, "x", kGray) && cursor_at(grid, 0, 1);
}
static_assert(empty_write_changes_nothing());

constexpr bool high_bytes_are_glyphs() {
    Grid grid;
    grid.clear();
    grid.write("\xC9\xCD\xBB");
    return cell_at(grid, 0, 0) == 0x07C9 && cell_at(grid, 0, 1) == 0x07CD &&
           cell_at(grid, 0, 2) == 0x07BB && cursor_at(grid, 0, 3);
}
static_assert(high_bytes_are_glyphs());

// Only '\n' and '\r' are control characters; a tab is drawn as glyph 0x09.
constexpr bool other_control_bytes_are_glyphs() {
    Grid grid;
    grid.clear();
    grid.write("\t\x1B");
    return cell_at(grid, 0, 0) == 0x0709 && cell_at(grid, 0, 1) == 0x071B && cursor_at(grid, 0, 2);
}
static_assert(other_control_bytes_are_glyphs());

// ---- Colours ------------------------------------------------------------------

constexpr bool colours_apply_to_later_text_only() {
    Grid grid;
    grid.clear();
    grid.write("a");
    grid.set_color(Color::kLightRed, Color::kBlack);
    grid.write("b");
    grid.set_color(Color::kWhite, Color::kBlue);
    grid.write("c");
    return cell_at(grid, 0, 0) == make_cell('a', 0x07) &&
           cell_at(grid, 0, 1) == make_cell('b', 0x0C) &&
           cell_at(grid, 0, 2) == make_cell('c', 0x1F) && grid.attribute() == 0x1F &&
           cell_at(grid, 0, 3) == kBlank;
}
static_assert(colours_apply_to_later_text_only());

constexpr bool set_color_moves_nothing() {
    Grid grid;
    grid.clear();
    grid.write("ab");
    const size_t moves = grid.cells().m_cursor_moves;
    grid.set_color(Color::kGreen, Color::kBlack);
    return cursor_at(grid, 0, 2) && grid.cells().m_cursor_moves == moves &&
           row_is(grid, 0, "ab", kGray);
}
static_assert(set_color_moves_nothing());

// ---- Newline and carriage return ----------------------------------------------

constexpr bool newline_starts_next_row() {
    Grid grid;
    grid.clear();
    grid.write("ab\ncd");
    return row_is(grid, 0, "ab", kGray) && row_is(grid, 1, "cd", kGray) &&
           rows_blank_from(grid, 2) && cursor_at(grid, 1, 2);
}
static_assert(newline_starts_next_row());

constexpr bool newlines_write_no_cell() {
    Grid grid = dirty_grid();  // cursor at (0, 0)
    grid.write("\n\n\n");
    // The marker cells are untouched: a newline only moves the cursor.
    return cursor_at(grid, 3, 0) && cell_at(grid, 0, 0) == make_cell('#', 0x4E) &&
           cell_at(grid, 2, 79) == make_cell('#', 0x4E);
}
static_assert(newlines_write_no_cell());

constexpr bool carriage_return_rewinds_row() {
    Grid grid;
    grid.clear();
    grid.write("abc\rX");
    return row_is(grid, 0, "Xbc", kGray) && cursor_at(grid, 0, 1);
}
static_assert(carriage_return_rewinds_row());

constexpr bool crlf_acts_as_newline() {
    Grid grid;
    grid.clear();
    grid.write("ab\r\ncd");
    return row_is(grid, 0, "ab", kGray) && row_is(grid, 1, "cd", kGray) && cursor_at(grid, 1, 2);
}
static_assert(crlf_acts_as_newline());

// ---- Line wrap ----------------------------------------------------------------

constexpr char kFullRow[] =
    "0123456789012345678901234567890123456789012345678901234567890123456789012345678X";
static_assert(sizeof(kFullRow) - 1 == kColumns);

constexpr bool full_row_wraps_to_next() {
    Grid grid;
    grid.clear();
    grid.write(kFullRow);
    return row_is(grid, 0, kFullRow, kGray) && cursor_at(grid, 1, 0) && rows_blank_from(grid, 1);
}
static_assert(full_row_wraps_to_next());

constexpr bool character_after_full_row_starts_next_row() {
    Grid grid;
    grid.clear();
    grid.write(kFullRow);
    grid.write("Y");
    return row_is(grid, 1, "Y", kGray) && cursor_at(grid, 1, 1);
}
static_assert(character_after_full_row_starts_next_row());

// Documented behaviour: the wrap happens at once, so a following '\n' leaves an empty row.
constexpr bool full_row_then_newline_leaves_empty_row() {
    Grid grid;
    grid.clear();
    grid.write(kFullRow);
    grid.write("\nZ");
    return row_blank(grid, 1) && row_is(grid, 2, "Z", kGray) && cursor_at(grid, 2, 1);
}
static_assert(full_row_then_newline_leaves_empty_row());

// ---- Cursor positioning and limits --------------------------------------------

constexpr bool cursor_moves_inside_screen() {
    Grid grid;
    grid.clear();
    const bool corner = grid.set_cursor(24, 79) && cursor_at(grid, 24, 79);
    const bool origin = grid.set_cursor(0, 0) && cursor_at(grid, 0, 0);
    const bool middle = grid.set_cursor(12, 40) && cursor_at(grid, 12, 40);
    grid.write("Q");
    return corner && origin && middle && cell_at(grid, 12, 40) == make_cell('Q', kGray) &&
           cursor_at(grid, 12, 41);
}
static_assert(cursor_moves_inside_screen());

// Off-screen positions are refused; the cursor and the cursor store stay as they were.
constexpr bool rejects(size_t row, size_t column) {
    Grid grid;
    grid.clear();
    if (!grid.set_cursor(7, 9)) {
        return false;
    }
    const size_t moves = grid.cells().m_cursor_moves;
    return !grid.set_cursor(row, column) && cursor_at(grid, 7, 9) &&
           grid.cells().m_cursor_moves == moves;
}
static_assert(rejects(25, 0));
static_assert(rejects(0, 80));
static_assert(rejects(25, 80));
static_assert(rejects(24, 80));
static_assert(rejects(SIZE_MAX, 0));
static_assert(rejects(0, SIZE_MAX));
static_assert(rejects(SIZE_MAX, SIZE_MAX));

constexpr bool last_cell_is_writable() {
    Grid grid;
    grid.clear();
    if (!grid.set_cursor(23, 79)) {
        return false;
    }
    grid.write("E");
    return cell_at(grid, 23, 79) == make_cell('E', kGray) && cursor_at(grid, 24, 0);
}
static_assert(last_cell_is_writable());

// The cursor store hears the cursor position after every call, once per call.
constexpr bool cursor_store_follows_each_call() {
    Grid grid;
    grid.clear();
    const bool after_clear = grid.cells().m_cursor == 0 && grid.cells().m_cursor_moves == 1;
    grid.write("hello\nworld");
    const bool after_write =
        grid.cells().m_cursor == 1 * 80 + 5 && grid.cells().m_cursor_moves == 2;
    grid.put('!');
    const bool after_put = grid.cells().m_cursor == 86 && grid.cells().m_cursor_moves == 3;
    return after_clear && after_write && after_put;
}
static_assert(cursor_store_follows_each_call());

// ---- Scrolling ----------------------------------------------------------------

// 24 lines fill rows 0-23 and leave the cursor on row 24: no scroll yet.
constexpr bool no_scroll_until_last_row_is_left() {
    const Grid grid = grid_with_lines(0, 24);
    for (size_t row = 0; row < 24; ++row) {
        if (!row_is(grid, row, line_label(row).view(), kGray)) {
            return false;
        }
    }
    return row_blank(grid, 24) && cursor_at(grid, 24, 0);
}
static_assert(no_scroll_until_last_row_is_left());

// The 25th '\n' leaves row 24: everything moves up one row.
constexpr bool newline_on_last_row_scrolls() {
    const Grid grid = grid_with_lines(0, 25);
    for (size_t row = 0; row < 24; ++row) {
        if (!row_is(grid, row, line_label(row + 1).view(), kGray)) {
            return false;
        }
    }
    return row_blank(grid, 24) && cursor_at(grid, 24, 0);
}
static_assert(newline_on_last_row_scrolls());

// After 100 lines only the last 24 remain, in order.
constexpr bool many_lines_keep_the_last_ones() {
    const Grid grid = grid_with_lines(0, 100);
    for (size_t row = 0; row < 24; ++row) {
        if (!row_is(grid, row, line_label(76 + row).view(), kGray)) {
            return false;
        }
    }
    return row_blank(grid, 24) && cursor_at(grid, 24, 0);
}
static_assert(many_lines_keep_the_last_ones());

// Colours move with their characters; the new row takes the current colours.
constexpr bool scroll_moves_colours_and_blanks_in_current_colour() {
    Grid grid;
    grid.clear();
    grid.set_color(Color::kLightCyan, Color::kBlack);
    grid.write("first\n");
    grid.set_color(Color::kWhite, Color::kRed);
    if (!grid.set_cursor(24, 0)) {
        return false;
    }
    grid.write("last\n");
    return row_blank(grid, 0) && row_is(grid, 23, "last", 0x4F) && row_blank(grid, 24, 0x4F) &&
           cursor_at(grid, 24, 0) && cell_at(grid, 22, 0) == kBlank;
}
static_assert(scroll_moves_colours_and_blanks_in_current_colour());

constexpr bool scroll_moves_first_row_off_screen() {
    Grid grid;
    grid.clear();
    grid.set_color(Color::kLightCyan, Color::kBlack);
    grid.write("gone\nstays");
    grid.set_color(Color::kLightGray, Color::kBlack);
    if (!grid.set_cursor(24, 0)) {
        return false;
    }
    grid.write("\n");
    return row_is(grid, 0, "stays", 0x0B) && rows_blank_from(grid, 1) && cursor_at(grid, 24, 0);
}
static_assert(scroll_moves_first_row_off_screen());

// Wrapping off the last cell scrolls too.
constexpr bool wrap_on_last_cell_scrolls() {
    Grid grid;
    grid.clear();
    if (!grid.set_cursor(24, 79)) {
        return false;
    }
    grid.write("X");
    return cell_at(grid, 23, 79) == make_cell('X', kGray) && row_blank(grid, 24) &&
           cursor_at(grid, 24, 0);
}
static_assert(wrap_on_last_cell_scrolls());

constexpr bool long_text_wraps_and_scrolls() {
    Grid grid;
    grid.clear();
    // 26 full rows: the first two wrapped rows scroll off the top.
    for (size_t n = 0; n < 26; ++n) {
        grid.write(kFullRow);
    }
    for (size_t row = 0; row < 24; ++row) {
        if (!row_is(grid, row, kFullRow, kGray)) {
            return false;
        }
    }
    return row_blank(grid, 24) && cursor_at(grid, 24, 0);
}
static_assert(long_text_wraps_and_scrolls());

}  // namespace
