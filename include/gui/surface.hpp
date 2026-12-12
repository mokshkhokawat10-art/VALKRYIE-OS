#pragma once

// Drawing surfaces and primitives (ROADMAP 6.2, ARCHITECTURE.md §10). A Surface
// is a view of a pixel buffer that it does not own (rows of `stride` pixels in
// 0x00RRGGBB form, gui/color.hpp) plus a clip rectangle. Every drawing call
// clips to that rectangle, which always lies inside the buffer, so no
// coordinate, however wrong, writes outside it. The same code draws into the
// back buffer (gui/display.hpp), a window's canvas and the desktop's layers.
//
// Surfaces are plain memory: the framebuffer itself is reached only through
// the display's present step, never through a Surface.

#include <stddef.h>
#include <stdint.h>

#include "gui/color.hpp"
#include "gui/font.hpp"
#include "gui/geometry.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::gfx {

class Surface {
public:
    constexpr Surface() = default;

    // `pixels` holds `height` rows of `stride` pixels, of which the first
    // `width` are visible. The clip starts as the whole surface. If the buffer
    // is too small or the sizes make no sense the surface is invalid: it has
    // no pixels and draws nothing.
    Surface(lib::Span<Color> pixels, int32_t width, int32_t height, int32_t stride);

    [[nodiscard]] bool valid() const { return m_pixels != nullptr; }
    [[nodiscard]] int32_t width() const { return m_width; }
    [[nodiscard]] int32_t height() const { return m_height; }
    [[nodiscard]] int32_t stride() const { return m_stride; }
    [[nodiscard]] Rect bounds() const { return Rect{0, 0, m_width, m_height}; }

    // The clip: drawing outside it does nothing. Always inside bounds().
    [[nodiscard]] const Rect& clip() const { return m_clip; }
    void set_clip(const Rect& clip) { m_clip = clip.intersect(bounds()); }
    void reset_clip() { m_clip = bounds(); }

    // Row `y` of the buffer. Precondition: 0 <= y < height().
    [[nodiscard]] Color* row(int32_t y) { return m_pixels + offset_of_row(y); }
    [[nodiscard]] const Color* row(int32_t y) const { return m_pixels + offset_of_row(y); }

    // The pixel at (x, y); 0 outside the surface (the clip does not matter).
    [[nodiscard]] Color pixel(int32_t x, int32_t y) const;

    // ---- Primitives: all clip to clip() ------------------------------------------------

    void put_pixel(int32_t x, int32_t y, Color color);
    void blend_pixel(int32_t x, int32_t y, Color color, uint8_t alpha);

    void fill(Color color) { fill_rect(bounds(), color); }
    void fill_rect(const Rect& rect, Color color);
    // A translucent fill: `color` over what is there, with opacity `alpha`.
    void blend_rect(const Rect& rect, Color color, uint8_t alpha);

    void draw_hline(int32_t x, int32_t y, int32_t length, Color color);
    void draw_vline(int32_t x, int32_t y, int32_t length, Color color);
    // Any direction (Bresenham), both end points included.
    void draw_line(Point from, Point to, Color color);

    // A one-pixel outline just inside `rect`.
    void draw_rect(const Rect& rect, Color color);
    // An outline `thickness` pixels wide just inside `rect`.
    void draw_frame(const Rect& rect, int32_t thickness, Color color);
    // A raised border: `light` on the top and left edges, `dark` on the bottom
    // and right ones (sunken with the colours swapped).
    void draw_bevel(const Rect& rect, Color light, Color dark);

    // Gradients from the first colour (top or left) to the second.
    void fill_gradient_v(const Rect& rect, Color top, Color bottom);
    void fill_gradient_h(const Rect& rect, Color left, Color right);

    void fill_circle(Point center, int32_t radius, Color color);
    void draw_circle(Point center, int32_t radius, Color color);
    void fill_rounded_rect(const Rect& rect, int32_t radius, Color color);
    void fill_triangle(Point a, Point b, Point c, Color color);

    // ---- Text: the 8x16 font (gui/font.hpp) ----------------------------------------------

    // The width of `text` on one line at `scale`.
    [[nodiscard]] static constexpr int32_t text_width(lib::StringView text, int32_t scale = 1) {
        return static_cast<int32_t>(text.size()) * static_cast<int32_t>(kGlyphWidth) * scale;
    }
    [[nodiscard]] static constexpr int32_t text_height(int32_t scale = 1) {
        return static_cast<int32_t>(kGlyphHeight) * scale;
    }

    // One line of text with its top left corner at `at`: the glyphs' set pixels
    // in `color`, each font pixel a `scale` x `scale` square (scale >= 1). The
    // background shows through. Control characters show the font's box glyph.
    // Returns the width drawn.
    int32_t draw_text(Point at, lib::StringView text, Color color, int32_t scale = 1);
    void draw_glyph(Point at, char c, Color color, int32_t scale = 1);
    // One glyph cell, every pixel written: set ones in `fg`, clear ones in `bg`.
    void draw_glyph_opaque(Point at, char c, Color fg, Color bg);

    // ---- Copies ------------------------------------------------------------------------

    // Copies the `from` part of `source` so that its top left corner lands on
    // `to`. Clipped to `source`'s bounds and to this surface's clip; the two
    // buffers may overlap.
    void blit(const Surface& source, const Rect& from, Point to);

private:
    [[nodiscard]] size_t offset_of_row(int32_t y) const {
        return static_cast<size_t>(y) * static_cast<size_t>(m_stride);
    }

    Color* m_pixels = nullptr;
    int32_t m_width = 0;
    int32_t m_height = 0;
    int32_t m_stride = 0;
    Rect m_clip;
};

// Narrows a surface's clip to `rect` for the scope, then restores it.
class ClipScope {
public:
    ClipScope(Surface& surface, const Rect& rect) : m_surface(surface), m_saved(surface.clip()) {
        surface.set_clip(m_saved.intersect(rect));
    }
    ~ClipScope() { m_surface.set_clip(m_saved); }

    ClipScope(const ClipScope&) = delete;
    ClipScope& operator=(const ClipScope&) = delete;

private:
    Surface& m_surface;
    Rect m_saved;
};

}  // namespace valk::gfx
