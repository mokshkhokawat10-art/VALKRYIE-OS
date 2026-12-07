#include "drivers/vga_text.hpp"

#include "arch/x86/io.hpp"

namespace valk::drivers::vga {

namespace {

// CRT controller, colour mode: an index register selects the register that the
// data port then reads or writes. Monochrome adapters use 0x3B4/0x3B5 and are
// not supported (QEMU's VGA is in colour mode: Miscellaneous Output = 0x67).
constexpr uint16_t kCrtcIndex = 0x3D4;
constexpr uint16_t kCrtcData = 0x3D5;

constexpr uint8_t kCursorStart = 0x0A;     // bit 5: cursor off; bits 0-4: first scan line
constexpr uint8_t kCursorEnd = 0x0B;       // bits 0-4: last scan line; bits 5-6: skew
constexpr uint8_t kCursorLocationHigh = 0x0E;
constexpr uint8_t kCursorLocationLow = 0x0F;

// An underline in the 16-line character cell of mode 3.
constexpr uint8_t kCursorFirstScanLine = 14;
constexpr uint8_t kCursorLastScanLine = 15;

uint8_t read_crtc(uint8_t index) {
    arch::outb(kCrtcIndex, index);
    return arch::inb(kCrtcData);
}

void write_crtc(uint8_t index, uint8_t value) {
    arch::outb(kCrtcIndex, index);
    arch::outb(kCrtcData, value);
}

// Clears the cursor-off bit and sets the shape. The other bits of both registers
// are kept: bits 6-7 of Cursor Start are reserved, bits 5-7 of Cursor End are
// the skew and a reserved bit.
void enable_cursor() {
    write_crtc(kCursorStart,
               static_cast<uint8_t>((read_crtc(kCursorStart) & 0xC0) | kCursorFirstScanLine));
    write_crtc(kCursorEnd,
               static_cast<uint8_t>((read_crtc(kCursorEnd) & 0xE0) | kCursorLastScanLine));
}

}  // namespace

// Each access is one 16-bit volatile load or store, so a cell is never seen
// half written. TextGrid keeps every index below kCellCount.
uint16_t TextDisplay::HardwareCells::load(size_t index) const {
    return m_buffer->m_cells[index];
}

void TextDisplay::HardwareCells::store(size_t index, uint16_t cell) {
    m_buffer->m_cells[index] = cell;
}

void TextDisplay::HardwareCells::move_cursor(uint16_t position) {
    write_crtc(kCursorLocationLow, static_cast<uint8_t>(position & 0xFF));
    write_crtc(kCursorLocationHigh, static_cast<uint8_t>(position >> 8));
}

void TextDisplay::init(volatile TextBuffer& buffer) {
    m_grid = TextGrid<HardwareCells>{HardwareCells{&buffer}};
    enable_cursor();
    m_ready = true;
    m_grid.set_color(Color::kLightGray, Color::kBlack);
    m_grid.clear();
}

void TextDisplay::set_color(Color fg, Color bg) {
    if (m_ready) {
        m_grid.set_color(fg, bg);
    }
}

void TextDisplay::clear() {
    if (m_ready) {
        m_grid.clear();
    }
}

void TextDisplay::put(char c) {
    if (m_ready) {
        m_grid.put(c);
    }
}

void TextDisplay::write(lib::StringView text) {
    if (m_ready) {
        m_grid.write(text);
    }
}

bool TextDisplay::set_cursor(size_t row, size_t column) {
    return m_ready && m_grid.set_cursor(row, column);
}

}  // namespace valk::drivers::vga
