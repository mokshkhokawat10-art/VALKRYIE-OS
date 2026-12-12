#include "console/framebuffer_screen.hpp"

#include <stddef.h>
#include <stdint.h>

#include "gui/font.hpp"

namespace valk::console {

namespace {

namespace vga = drivers::vga;
namespace fb = drivers::fb;

// The standard VGA palette, in console::Color order (CGA order): the colours
// the VGA text console shows, so both screens look alike.
constexpr fb::Rgb kPalette[] = {
    {0x00, 0x00, 0x00},  // kBlack
    {0x00, 0x00, 0xAA},  // kBlue
    {0x00, 0xAA, 0x00},  // kGreen
    {0x00, 0xAA, 0xAA},  // kCyan
    {0xAA, 0x00, 0x00},  // kRed
    {0xAA, 0x00, 0xAA},  // kMagenta
    {0xAA, 0x55, 0x00},  // kBrown
    {0xAA, 0xAA, 0xAA},  // kLightGray
    {0x55, 0x55, 0x55},  // kDarkGray
    {0x55, 0x55, 0xFF},  // kLightBlue
    {0x55, 0xFF, 0x55},  // kLightGreen
    {0x55, 0xFF, 0xFF},  // kLightCyan
    {0xFF, 0x55, 0x55},  // kLightRed
    {0xFF, 0x55, 0xFF},  // kLightMagenta
    {0xFF, 0xFF, 0x55},  // kYellow
    {0xFF, 0xFF, 0xFF},  // kWhite
};
static_assert(sizeof(kPalette) / sizeof(kPalette[0]) == 16);
static_assert(static_cast<uint8_t>(Color::kWhite) == 15);

// The cells use the VGA attribute byte; console::Color is in the same order.
vga::Color to_grid_color(Color color) {
    return static_cast<vga::Color>(static_cast<uint8_t>(color));
}

// The cursor: the glyph's last two rows.
constexpr uint32_t kCursorTop = gfx::kGlyphHeight - 2;
constexpr uint32_t kCursorHeight = 2;

}  // namespace

bool FramebufferScreen::init(fb::Framebuffer& framebuffer) {
    m_framebuffer = nullptr;
    if (!framebuffer.ready()) {
        return false;
    }
    size_t columns = framebuffer.width() / gfx::kGlyphWidth;
    size_t rows = framebuffer.height() / gfx::kGlyphHeight;
    columns = columns < kMaxColumns ? columns : kMaxColumns;
    rows = rows < kMaxRows ? rows : kMaxRows;
    if (columns == 0 || rows == 0) {
        return false;
    }
    static_assert(vga::TextGrid<Cells>::fits(kMaxColumns, kMaxRows));

    for (size_t i = 0; i < 16; ++i) {
        m_palette[i] = framebuffer.pack(kPalette[i]);
    }
    // The whole framebuffer black, the margins right and below the grid too;
    // the shadow then says what that shows: blanks in the default colours.
    framebuffer.fill_rect(0, 0, framebuffer.width(), framebuffer.height(),
                          m_palette[static_cast<uint8_t>(Color::kBlack)]);
    const uint16_t blank = vga::make_cell(' ', vga::kDefaultAttribute);
    for (size_t i = 0; i < columns * rows; ++i) {
        m_shadow[i] = blank;
    }

    m_framebuffer = &framebuffer;
    m_cursor = 0;
    m_grid = vga::TextGrid<Cells>{Cells{this}, columns, rows};
    m_grid.clear();  // draws only the cursor: every cell is blank already
    return true;
}

void FramebufferScreen::write(lib::StringView text) {
    if (m_framebuffer != nullptr) {
        m_grid.write(text);
    }
}

void FramebufferScreen::set_color(Color fg, Color bg) {
    m_grid.set_color(to_grid_color(fg), to_grid_color(bg));
}

void FramebufferScreen::clear() {
    if (m_framebuffer != nullptr) {
        m_grid.clear();
    }
}

bool FramebufferScreen::set_cursor(size_t row, size_t column) {
    return m_framebuffer != nullptr && m_grid.set_cursor(row, column);
}

uint16_t FramebufferScreen::Cells::load(size_t index) const {
    return index < kMaxCells ? m_screen->m_shadow[index] : 0;
}

void FramebufferScreen::Cells::store(size_t index, uint16_t cell) {
    m_screen->store_cell(index, cell);
}

void FramebufferScreen::Cells::move_cursor(uint16_t position) {
    m_screen->move_cursor(position);
}

void FramebufferScreen::store_cell(size_t index, uint16_t cell) {
    if (index >= m_grid.columns() * m_grid.rows() || m_shadow[index] == cell) {
        return;
    }
    m_shadow[index] = cell;
    draw_cell(index);
}

void FramebufferScreen::move_cursor(size_t position) {
    const size_t old = m_cursor;
    m_cursor = position;
    if (old != position) {
        draw_cell(old);  // without the cursor now
    }
    draw_cell(position);
}

void FramebufferScreen::draw_cell(size_t index) {
    const size_t columns = m_grid.columns();
    if (m_framebuffer == nullptr || index >= columns * m_grid.rows()) {
        return;
    }
    const uint16_t cell = m_shadow[index];
    const auto character = static_cast<char>(cell & 0xFF);
    const auto attribute = static_cast<uint8_t>(cell >> 8);
    const fb::Pixel fg = m_palette[attribute & 0x0F];
    const fb::Pixel bg = m_palette[attribute >> 4];

    const auto x = static_cast<uint32_t>(index % columns * gfx::kGlyphWidth);
    const auto y = static_cast<uint32_t>(index / columns * gfx::kGlyphHeight);
    m_framebuffer->draw_bitmap8(x, y, gfx::glyph(character).rows(), fg, bg);
    if (index == m_cursor) {
        m_framebuffer->fill_rect(x, y + kCursorTop, gfx::kGlyphWidth, kCursorHeight, fg);
    }
}

}  // namespace valk::console
