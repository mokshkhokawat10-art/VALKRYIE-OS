#pragma once

// The terminal window's screen (ROADMAP 6.3, ARCHITECTURE.md §10): a
// console::Screen whose cells are drawn into a window instead of the whole
// framebuffer. The kernel console attaches to it when the desktop starts, so
// the shell, the terminal's line editing and the log run unchanged inside the
// window, exactly as on the full-screen consoles.
//
// Like FramebufferScreen, it runs the VGA driver's TextGrid over a shadow array
// of cells and redraws only cells that change. Each write() ends with one
// present_rect() of the cells it touched, so the window shows whole updates.
// The window is a fixed-size one (wm::fixed_canvas()): it is never resized or
// closed, which is what lets the console draw into it from any thread.

#include <stddef.h>
#include <stdint.h>

#include "console/console.hpp"
#include "drivers/vga_text.hpp"
#include "gui/color.hpp"
#include "gui/geometry.hpp"
#include "gui/surface.hpp"
#include "gui/window_manager.hpp"
#include "lib/string_view.hpp"

namespace valk::gfx {

class TerminalScreen final : public console::Screen {
public:
    static constexpr size_t kMaxColumns = 120;
    static constexpr size_t kMaxRows = 50;
    static constexpr size_t kMaxCells = kMaxColumns * kMaxRows;
    static constexpr int32_t kPadding = 4;  // around the grid, inside the client area

    constexpr TerminalScreen() = default;

    // The client size of a terminal window of `columns` x `rows` cells.
    [[nodiscard]] static constexpr Point client_size(size_t columns, size_t rows) {
        return Point{static_cast<int32_t>(columns * kGlyphWidth) + 2 * kPadding,
                     static_cast<int32_t>(rows * kGlyphHeight) + 2 * kPadding};
    }

    // Takes over `window`, whose client area must be client_size(columns,
    // rows), and clears it. False, and the screen draws nothing, if the window
    // is not a fixed-size one or the grid is too large.
    [[nodiscard]] bool init(wm::WindowHandle window, size_t columns, size_t rows);

    [[nodiscard]] wm::WindowHandle window() const { return m_window; }

    [[nodiscard]] size_t columns() const override { return m_grid.columns(); }
    [[nodiscard]] size_t rows() const override { return m_grid.rows(); }
    [[nodiscard]] size_t cursor_row() const override { return m_grid.row(); }
    [[nodiscard]] size_t cursor_column() const override { return m_grid.column(); }

    void write(lib::StringView text) override;
    void set_color(console::Color fg, console::Color bg) override;
    void clear() override;
    [[nodiscard]] bool set_cursor(size_t row, size_t column) override;

private:
    // TextGrid's cell store: forwards to the screen that owns it.
    class Cells {
    public:
        constexpr Cells() = default;
        constexpr explicit Cells(TerminalScreen* screen) : m_screen(screen) {}

        [[nodiscard]] uint16_t load(size_t index) const;
        void store(size_t index, uint16_t cell);
        void move_cursor(uint16_t position);

    private:
        TerminalScreen* m_screen = nullptr;
    };

    void store_cell(size_t index, uint16_t cell);
    void move_cursor(size_t position);
    void draw_cell(size_t index);
    // Shows the cells drawn since the last flush.
    void flush();

    drivers::vga::TextGrid<Cells> m_grid{};
    Surface m_canvas;
    wm::WindowHandle m_window = wm::kNoWindow;
    Rect m_pending;  // canvas area drawn and not yet presented
    size_t m_cursor = 0;
    uint16_t m_shadow[kMaxCells] = {};
};

}  // namespace valk::gfx
