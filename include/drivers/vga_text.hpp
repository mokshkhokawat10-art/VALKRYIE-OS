#pragma once

// VGA text mode, 80x25 colour (ARCHITECTURE.md §7). Two layers:
// - TextGrid: the screen logic (cursor, line wrap, scrolling, colours) as
//   constexpr code over any cell store, so tests/compile/ checks it in both modes;
// - TextDisplay: the driver, which runs TextGrid on the VGA text buffer and moves
//   the hardware cursor.
// The driver gets the buffer already mapped: drivers do not translate addresses
// (ARCHITECTURE.md §7). It does not set a video mode; it relies on the colour text
// mode (mode 3) that the BIOS and GRUB leave behind.

#include <stddef.h>
#include <stdint.h>

#include "lib/string_view.hpp"
#include "memory/address.hpp"

namespace valk::drivers::vga {

inline constexpr size_t kColumns = 80;
inline constexpr size_t kRows = 25;
inline constexpr size_t kCellCount = kColumns * kRows;

// Physical address of the text buffer in colour text modes.
inline constexpr mm::PhysAddr kTextBufferPhys{0xB8000};

// The 16 colours of the default palette.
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

// Attribute byte: foreground in bits 0-3, background in bits 4-7. With the BIOS
// settings bit 7 makes the cell blink instead of brightening the background, so
// a bright background (kDarkGray to kWhite) shows as its dark colour, blinking.
[[nodiscard]] constexpr uint8_t make_attribute(Color fg, Color bg) {
    return static_cast<uint8_t>((static_cast<uint8_t>(bg) & 0x0F) << 4 |
                                (static_cast<uint8_t>(fg) & 0x0F));
}

inline constexpr uint8_t kDefaultAttribute = make_attribute(Color::kLightGray, Color::kBlack);

// One cell: the character (code page 437) in the low byte, its attribute in the
// high byte. The character goes through uint8_t: char is signed on x86, and a
// byte from 0x80 up would otherwise sign-extend over the attribute.
[[nodiscard]] constexpr uint16_t make_cell(char c, uint8_t attribute) {
    return static_cast<uint16_t>(attribute << 8 | static_cast<uint8_t>(c));
}

// The text buffer as the hardware lays it out: kRows rows of kColumns cells.
struct TextBuffer {
    uint16_t m_cells[kCellCount];
};
static_assert(sizeof(TextBuffer) == kCellCount * sizeof(uint16_t), "4000 bytes, no padding");

// What TextGrid needs from a cell store. Indices are below kCellCount; the
// cursor position is row * kColumns + column.
template <typename T>
concept CellStore = requires(T& cells, const T& const_cells, size_t index, uint16_t value) {
    requires __is_same(decltype(const_cells.load(index)), uint16_t);
    cells.store(index, value);
    cells.move_cursor(value);
};

// The screen logic. Invariant: the cursor is always on the screen (row < kRows,
// column < kColumns), so every index computed here is below kCellCount.
// - '\n' moves to column 0 of the next row, '\r' to column 0 of the current row;
//   every other byte is drawn as its code page 437 character.
// - After column kColumns - 1 the text wraps to the next row at once, so a line
//   of exactly kColumns characters followed by '\n' leaves an empty row.
// - Moving below the last row scrolls the screen up one row: characters move
//   with their colours, and the new last row is blank in the current colours.
// - The cursor store is told the cursor position once per call, not per character.
template <CellStore Cells>
class TextGrid {
public:
    constexpr TextGrid() = default;
    constexpr explicit TextGrid(const Cells& cells) : m_cells(cells) {}

    [[nodiscard]] constexpr size_t row() const { return m_row; }
    [[nodiscard]] constexpr size_t column() const { return m_column; }
    [[nodiscard]] constexpr uint8_t attribute() const { return m_attribute; }
    [[nodiscard]] constexpr Cells& cells() { return m_cells; }
    [[nodiscard]] constexpr const Cells& cells() const { return m_cells; }

    // Colours for the text, clears and scrolls that follow.
    constexpr void set_color(Color fg, Color bg) { m_attribute = make_attribute(fg, bg); }

    // Fills the screen with spaces in the current colours; cursor to (0, 0).
    constexpr void clear() {
        fill(0, kCellCount);
        m_row = 0;
        m_column = 0;
        sync_cursor();
    }

    // Moves the cursor. False, cursor unchanged, if (row, column) is off the screen.
    [[nodiscard]] constexpr bool set_cursor(size_t row, size_t column) {
        if (row >= kRows || column >= kColumns) {
            return false;
        }
        m_row = row;
        m_column = column;
        sync_cursor();
        return true;
    }

    constexpr void put(char c) {
        draw(c);
        sync_cursor();
    }

    constexpr void write(lib::StringView text) {
        for (const char c : text) {
            draw(c);
        }
        sync_cursor();
    }

private:
    constexpr void draw(char c) {
        if (c == '\n') {
            new_line();
            return;
        }
        if (c == '\r') {
            m_column = 0;
            return;
        }
        m_cells.store(m_row * kColumns + m_column, make_cell(c, m_attribute));
        if (++m_column == kColumns) {
            new_line();
        }
    }

    constexpr void new_line() {
        m_column = 0;
        if (m_row + 1 < kRows) {
            ++m_row;
        } else {
            scroll();
        }
    }

    // Rows 1 to kRows - 1 move up one row; the last row becomes blank.
    constexpr void scroll() {
        for (size_t i = kColumns; i < kCellCount; ++i) {
            m_cells.store(i - kColumns, m_cells.load(i));
        }
        fill(kCellCount - kColumns, kCellCount);
    }

    // Spaces in the current colours into cells [first, end).
    constexpr void fill(size_t first, size_t end) {
        const uint16_t blank = make_cell(' ', m_attribute);
        for (size_t i = first; i < end; ++i) {
            m_cells.store(i, blank);
        }
    }

    constexpr void sync_cursor() {
        m_cells.move_cursor(static_cast<uint16_t>(m_row * kColumns + m_column));
    }

    Cells m_cells{};
    size_t m_row = 0;
    size_t m_column = 0;
    uint8_t m_attribute = kDefaultAttribute;
};

// The VGA text display driver: TextGrid on the mapped text buffer, plus the
// hardware cursor (CRTC registers, colour mode ports 0x3D4/0x3D5). Polled, no
// interrupts. Until init(), every call does nothing.
class TextDisplay {
public:
    constexpr TextDisplay() = default;

    // Takes the text buffer, already mapped by the caller. Turns the hardware
    // cursor on (an underline, scan lines 14-15; GRUB leaves it off), selects
    // light grey on black and clears the screen.
    void init(volatile TextBuffer& buffer);

    void set_color(Color fg, Color bg);
    void clear();
    void put(char c);
    void write(lib::StringView text);

    // False, cursor unchanged, if (row, column) is off the screen or the display
    // is not initialized.
    [[nodiscard]] bool set_cursor(size_t row, size_t column);

    [[nodiscard]] size_t cursor_row() const { return m_grid.row(); }
    [[nodiscard]] size_t cursor_column() const { return m_grid.column(); }

private:
    // TextGrid's cell store: the VGA text buffer and the CRTC cursor registers.
    // Defined in drivers/vga/vga_text.cpp, the only code that touches them.
    class HardwareCells {
    public:
        constexpr HardwareCells() = default;
        constexpr explicit HardwareCells(volatile TextBuffer* buffer) : m_buffer(buffer) {}

        [[nodiscard]] uint16_t load(size_t index) const;
        void store(size_t index, uint16_t cell);
        void move_cursor(uint16_t position);

    private:
        volatile TextBuffer* m_buffer = nullptr;
    };

    TextGrid<HardwareCells> m_grid{};
    bool m_ready = false;
};

}  // namespace valk::drivers::vga
