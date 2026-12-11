#pragma once

// The VGA text-mode backend of the console: console::Screen over the VGA text
// display driver (drivers/vga_text.hpp), which does the drawing, wrapping,
// scrolling and the hardware cursor. 80x25 cells.

#include <stddef.h>

#include "console/console.hpp"
#include "drivers/vga_text.hpp"
#include "lib/string_view.hpp"

namespace valk::console {

class VgaScreen final : public Screen {
public:
    constexpr VgaScreen() = default;

    // Initializes the display on `buffer`, which the caller has mapped (drivers
    // do not translate addresses: ARCHITECTURE.md §7): cursor on, light grey on
    // black, screen cleared. Until then the screen draws nothing.
    void init(volatile drivers::vga::TextBuffer& buffer);

    [[nodiscard]] size_t columns() const override { return drivers::vga::kColumns; }
    [[nodiscard]] size_t rows() const override { return drivers::vga::kRows; }
    [[nodiscard]] size_t cursor_row() const override { return m_display.cursor_row(); }
    [[nodiscard]] size_t cursor_column() const override { return m_display.cursor_column(); }

    void write(lib::StringView text) override;
    void set_color(Color fg, Color bg) override;
    void clear() override;
    [[nodiscard]] bool set_cursor(size_t row, size_t column) override;

private:
    drivers::vga::TextDisplay m_display;
};

}  // namespace valk::console
