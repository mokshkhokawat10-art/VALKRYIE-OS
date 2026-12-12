#pragma once

// The framebuffer backend of the console (ROADMAP 3.3, ARCHITECTURE.md §7):
// console::Screen on a linear framebuffer, with the 8x16 font. The VGA
// driver's TextGrid does the text logic (cursor, wrap, scroll, colours) on a
// grid of width / 8 by height / 16 cells; this screen keeps those cells in a
// shadow array and turns each changed cell into pixels. The shadow makes reads
// cheap (scrolling reads every cell, and framebuffer memory is slow to read)
// and lets a store skip a cell that did not change.
//
// The cursor is drawn in software: an underline in the cell's foreground
// colour on the glyph's last two rows, like the VGA cursor.

#include <stddef.h>
#include <stdint.h>

#include "console/console.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/vga_text.hpp"
#include "lib/string_view.hpp"

namespace valk::console {

class FramebufferScreen final : public Screen {
public:
    // The largest grid: 1920x1200 pixels. A larger mode uses its top left part.
    static constexpr size_t kMaxColumns = 240;
    static constexpr size_t kMaxRows = 75;
    static constexpr size_t kMaxCells = kMaxColumns * kMaxRows;

    constexpr FramebufferScreen() = default;

    // Takes an initialized framebuffer: fills it with black, selects light grey
    // on black and puts the cursor at (0, 0). False, and the screen draws
    // nothing, if the framebuffer is not ready or smaller than one cell.
    [[nodiscard]] bool init(drivers::fb::Framebuffer& framebuffer);

    [[nodiscard]] size_t columns() const override { return m_grid.columns(); }
    [[nodiscard]] size_t rows() const override { return m_grid.rows(); }
    [[nodiscard]] size_t cursor_row() const override { return m_grid.row(); }
    [[nodiscard]] size_t cursor_column() const override { return m_grid.column(); }

    void write(lib::StringView text) override;
    void set_color(Color fg, Color bg) override;
    void clear() override;
    [[nodiscard]] bool set_cursor(size_t row, size_t column) override;

private:
    // TextGrid's cell store: forwards to the screen that owns it.
    class Cells {
    public:
        constexpr Cells() = default;
        constexpr explicit Cells(FramebufferScreen* screen) : m_screen(screen) {}

        [[nodiscard]] uint16_t load(size_t index) const;
        void store(size_t index, uint16_t cell);
        void move_cursor(uint16_t position);

    private:
        FramebufferScreen* m_screen = nullptr;
    };

    void store_cell(size_t index, uint16_t cell);
    void move_cursor(size_t position);
    // Draws cell `index` from the shadow, with the cursor if it is there.
    void draw_cell(size_t index);

    drivers::vga::TextGrid<Cells> m_grid{};
    drivers::fb::Framebuffer* m_framebuffer = nullptr;
    drivers::fb::Pixel m_palette[16] = {};  // console::Color to pixels
    size_t m_cursor = 0;                    // row * columns + column
    uint16_t m_shadow[kMaxCells] = {};      // what each cell shows
};

}  // namespace valk::console
