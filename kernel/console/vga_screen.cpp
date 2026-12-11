#include "console/vga_screen.hpp"

namespace valk::console {

namespace {

// The console palette is in the VGA order, so a colour converts by value.
static_assert(static_cast<uint8_t>(Color::kBrown) ==
              static_cast<uint8_t>(drivers::vga::Color::kBrown));
static_assert(static_cast<uint8_t>(Color::kLightGray) ==
              static_cast<uint8_t>(drivers::vga::Color::kLightGray));
static_assert(static_cast<uint8_t>(Color::kWhite) ==
              static_cast<uint8_t>(drivers::vga::Color::kWhite));

drivers::vga::Color to_vga(Color color) {
    return static_cast<drivers::vga::Color>(static_cast<uint8_t>(color));
}

}  // namespace

void VgaScreen::init(volatile drivers::vga::TextBuffer& buffer) {
    m_display.init(buffer);
}

void VgaScreen::write(lib::StringView text) {
    m_display.write(text);
}

void VgaScreen::set_color(Color fg, Color bg) {
    m_display.set_color(to_vga(fg), to_vga(bg));
}

void VgaScreen::clear() {
    m_display.clear();
}

bool VgaScreen::set_cursor(size_t row, size_t column) {
    return m_display.set_cursor(row, column);
}

}  // namespace valk::console
