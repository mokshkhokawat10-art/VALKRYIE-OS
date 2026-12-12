#pragma once

// The kernel's bitmap font (ROADMAP 3.3): 8x16 pixels per character, printable
// ASCII. The framebuffer console draws with it, and later the GUI (Day 6).
// The glyphs are original work for VALKRYIE OS, under the project's MIT
// license (LICENSE); gui/font8x16.cpp holds them and says so.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"

namespace valk::gfx {

inline constexpr size_t kGlyphWidth = 8;
inline constexpr size_t kGlyphHeight = 16;

// One character cell: kGlyphHeight rows from the top, one byte per row, bit 7
// the leftmost pixel. Capitals and digits span rows 2-12, the lower-case body
// rows 5-12 (12 is the baseline), descenders rows 13-15. Column 7 stays clear,
// so that neighbouring characters do not touch.
struct Glyph {
    uint8_t m_rows[kGlyphHeight];

    [[nodiscard]] constexpr lib::Span<const uint8_t> rows() const {
        return lib::Span<const uint8_t>{m_rows, kGlyphHeight};
    }
};

// The glyph for the byte `c`. Printable ASCII (0x20-0x7E) has its own; every
// other byte (control characters, code page 437 graphics) gets a hollow box.
[[nodiscard]] const Glyph& glyph(char c);

}  // namespace valk::gfx
