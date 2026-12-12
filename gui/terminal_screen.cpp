// The terminal window's screen (ROADMAP 6.3).

#include "gui/terminal_screen.hpp"

#include <stddef.h>
#include <stdint.h>

#include "gui/font.hpp"

namespace valk::gfx {

namespace {

namespace vga = drivers::vga;

// The VGA palette in console::Color order, as on the other consoles, with a
// slightly softer black and grey to sit in the dark window theme.
constexpr Color kPalette[16] = {
    rgb(0x0C, 0x10, 0x18),  // kBlack: the window's background
    rgb(0x1D, 0x4E, 0xD8),  // kBlue
    rgb(0x16, 0xA3, 0x4A),  // kGreen
    rgb(0x08, 0x91, 0xB2),  // kCyan
    rgb(0xB9, 0x1C, 0x1C),  // kRed
    rgb(0xA2, 0x1C, 0xAF),  // kMagenta
    rgb(0xB4, 0x53, 0x09),  // kBrown
    rgb(0xC8, 0xCE, 0xD8),  // kLightGray
    rgb(0x64, 0x74, 0x8B),  // kDarkGray
    rgb(0x60, 0xA5, 0xFA),  // kLightBlue
    rgb(0x4A, 0xDE, 0x80),  // kLightGreen
    rgb(0x22, 0xD3, 0xEE),  // kLightCyan
    rgb(0xF8, 0x71, 0x71),  // kLightRed
    rgb(0xE8, 0x79, 0xF9),  // kLightMagenta
    rgb(0xFA, 0xCC, 0x15),  // kYellow
    rgb(0xFF, 0xFF, 0xFF),  // kWhite
};

constexpr int32_t kTextCursorTop = static_cast<int32_t>(kGlyphHeight) - 2;
constexpr int32_t kTextCursorHeight = 2;

[[nodiscard]] vga::Color to_grid_color(console::Color color) {
    return static_cast<vga::Color>(static_cast<uint8_t>(color));
}

}  // namespace

bool TerminalScreen::init(wm::WindowHandle window, size_t columns, size_t rows) {
    m_window = wm::kNoWindow;
    if (columns == 0 || rows == 0 || columns > kMaxColumns || rows > kMaxRows) {
        return false;
    }
    static_assert(vga::TextGrid<Cells>::fits(kMaxColumns, kMaxRows));
    Surface canvas;
    if (wm::fixed_canvas(window, canvas) != wm::Status::kOk) {
        return false;
    }
    const Point size = client_size(columns, rows);
    if (canvas.width() != size.m_x || canvas.height() != size.m_y) {
        return false;
    }
    m_canvas = canvas;
    m_canvas.fill(kPalette[0]);
    const uint16_t blank = vga::make_cell(' ', vga::kDefaultAttribute);
    for (size_t i = 0; i < columns * rows; ++i) {
        m_shadow[i] = blank;
    }
    m_window = window;
    m_cursor = 0;
    m_pending = m_canvas.bounds();
    m_grid = vga::TextGrid<Cells>{Cells{this}, columns, rows};
    m_grid.clear();
    flush();
    return true;
}

void TerminalScreen::write(lib::StringView text) {
    if (m_window != wm::kNoWindow) {
        m_grid.write(text);
        flush();
    }
}

void TerminalScreen::set_color(console::Color fg, console::Color bg) {
    m_grid.set_color(to_grid_color(fg), to_grid_color(bg));
}

void TerminalScreen::clear() {
    if (m_window != wm::kNoWindow) {
        m_grid.clear();
        flush();
    }
}

bool TerminalScreen::set_cursor(size_t row, size_t column) {
    if (m_window == wm::kNoWindow || !m_grid.set_cursor(row, column)) {
        return false;
    }
    flush();
    return true;
}

uint16_t TerminalScreen::Cells::load(size_t index) const {
    return index < kMaxCells ? m_screen->m_shadow[index] : 0;
}

void TerminalScreen::Cells::store(size_t index, uint16_t cell) {
    m_screen->store_cell(index, cell);
}

void TerminalScreen::Cells::move_cursor(uint16_t position) {
    m_screen->move_cursor(position);
}

void TerminalScreen::store_cell(size_t index, uint16_t cell) {
    if (index >= m_grid.columns() * m_grid.rows() || m_shadow[index] == cell) {
        return;
    }
    m_shadow[index] = cell;
    draw_cell(index);
}

void TerminalScreen::move_cursor(size_t position) {
    const size_t old = m_cursor;
    m_cursor = position;
    if (old != position) {
        draw_cell(old);
    }
    draw_cell(position);
}

void TerminalScreen::draw_cell(size_t index) {
    const size_t columns = m_grid.columns();
    if (m_window == wm::kNoWindow || index >= columns * m_grid.rows()) {
        return;
    }
    const uint16_t cell = m_shadow[index];
    const auto character = static_cast<char>(cell & 0xFF);
    const auto attribute = static_cast<uint8_t>(cell >> 8);
    const Color fg = kPalette[attribute & 0x0F];
    const Color bg = kPalette[attribute >> 4];
    const int32_t x = kPadding + static_cast<int32_t>(index % columns * kGlyphWidth);
    const int32_t y = kPadding + static_cast<int32_t>(index / columns * kGlyphHeight);
    m_canvas.draw_glyph_opaque(Point{x, y}, character, fg, bg);
    if (index == m_cursor) {
        const auto width = static_cast<int32_t>(kGlyphWidth);
        m_canvas.fill_rect(Rect{x, y + kTextCursorTop, width, kTextCursorHeight}, fg);
    }
    m_pending = m_pending.unite(Rect{x, y, static_cast<int32_t>(kGlyphWidth),
                                     static_cast<int32_t>(kGlyphHeight)});
}

void TerminalScreen::flush() {
    if (m_window == wm::kNoWindow || m_pending.empty()) {
        return;
    }
    static_cast<void>(wm::present_rect(m_window, m_pending));
    m_pending = Rect{};
}

}  // namespace valk::gfx
