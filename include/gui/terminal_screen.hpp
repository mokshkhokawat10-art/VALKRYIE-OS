#pragma once

// The terminal window's screen (ROADMAP 6.3, 7.2; ARCHITECTURE.md §10): a
// console::Screen whose cells are drawn into a window instead of the whole
// framebuffer. The kernel console attaches to it when the desktop starts, so
// the shell, the terminal's line editing and the log run unchanged inside the
// window, exactly as on the full-screen consoles.
//
// Like FramebufferScreen, it runs the VGA driver's TextGrid over a shadow array
// of cells and redraws only cells that change. Each write() ends with one
// present_rect() of the cells it touched, so the window shows whole updates.
//
// Threads. The console writes from any thread (and the log from interrupt
// handlers); the desktop thread resizes the window and blinks the cursor.
// Every operation runs with interrupts off, so they never interleave, and the
// screen draws into the window's canvas directly (wm::canvas()), fetching it
// again in resize(), which the window manager calls right after it replaced
// the buffers.
//
// Resizing re-lays the cells out for the new size: the rows up to the
// cursor's are kept, as many as fit (the oldest go first), each cut or
// padded to the new width; the rows below the cursor are cleared. Lines are
// not re-wrapped.

#include <stddef.h>
#include <stdint.h>

#include "console/console.hpp"
#include "drivers/vga_text.hpp"
#include "gui/color.hpp"
#include "gui/font.hpp"
#include "gui/geometry.hpp"
#include "gui/surface.hpp"
#include "gui/window_manager.hpp"
#include "lib/string_view.hpp"

namespace valk::gfx {

class TerminalScreen final : public console::Screen {
public:
    static constexpr size_t kMaxColumns = 240;
    static constexpr size_t kMaxRows = 80;
    static constexpr size_t kMaxCells = kMaxColumns * kMaxRows;
    static constexpr int32_t kPadding = 4;    // around the grid, inside the client area
    static constexpr uint64_t kBlinkMs = 500;  // the cursor's on and off times

    constexpr TerminalScreen() = default;

    // The client size of a terminal window of `columns` x `rows` cells.
    [[nodiscard]] static constexpr Point client_size(size_t columns, size_t rows) {
        return Point{static_cast<int32_t>(columns * kGlyphWidth) + 2 * kPadding,
                     static_cast<int32_t>(rows * kGlyphHeight) + 2 * kPadding};
    }

    // The cells that fit a client area `pixels` wide (or high): at least 1, at
    // most kMaxColumns (kMaxRows).
    [[nodiscard]] static constexpr size_t columns_for(int32_t pixels) {
        return cells_for(pixels, kGlyphWidth, kMaxColumns);
    }
    [[nodiscard]] static constexpr size_t rows_for(int32_t pixels) {
        return cells_for(pixels, kGlyphHeight, kMaxRows);
    }

    // Takes over `window`, whose client area must be client_size(columns,
    // rows) and which must not be closable, and clears it. False, and the
    // screen draws nothing, otherwise or if the grid is too large.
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

    // The window's new client size, from its wm::ResizeHandler: re-lays the
    // cells out (see above) and redraws the window.
    void resize(Point size);

    // Shows or hides the text cursor for the time `now_ms`: steady when
    // `blinking` is false (the window is not focused), otherwise on and off
    // every kBlinkMs, starting on at the last output. Desktop thread.
    void update_cursor(uint64_t now_ms, bool blinking);

    // Milliseconds from `now_ms` to the cursor's next change while blinking.
    [[nodiscard]] uint64_t next_blink_ms(uint64_t now_ms) const;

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

    [[nodiscard]] static constexpr size_t cells_for(int32_t pixels, size_t cell, size_t most) {
        const int32_t inner = pixels - 2 * kPadding;
        const size_t count = inner > 0 ? static_cast<size_t>(inner) / cell : 0;
        return count < 1 ? 1 : (count > most ? most : count);
    }

    void store_cell(size_t index, uint16_t cell);
    void move_cursor(size_t position);
    void draw_cell(size_t index);
    void redraw_all();
    // The cursor shows again, and its blink restarts: called on output.
    void touch();
    // Shows the cells drawn since the last flush.
    void flush();

    drivers::vga::TextGrid<Cells> m_grid{};
    Surface m_canvas;
    wm::WindowHandle m_window = wm::kNoWindow;
    Rect m_pending;  // canvas area drawn and not yet presented
    size_t m_cursor = 0;
    bool m_cursor_shown = true;
    uint64_t m_activity_ms = 0;  // the last output: the blink's phase starts here
    uint16_t m_shadow[kMaxCells] = {};
};

static_assert(TerminalScreen::columns_for(TerminalScreen::client_size(80, 25).m_x) == 80);
static_assert(TerminalScreen::rows_for(TerminalScreen::client_size(80, 25).m_y + 15) == 25);
static_assert(TerminalScreen::columns_for(0) == 1 && TerminalScreen::rows_for(100000) == 80);

}  // namespace valk::gfx
