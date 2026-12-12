// Drawing primitives on a Surface (ROADMAP 6.2, ARCHITECTURE.md §10). Every
// primitive reduces to clipped spans of one row, so clipping is done once per
// span; per-pixel checks remain only in lines, circle outlines and glyphs.

#include "gui/surface.hpp"

#include <stddef.h>
#include <stdint.h>

namespace valk::gfx {

namespace {

// Integer square root: the largest r with r * r <= n (Newton's method).
[[nodiscard]] constexpr int32_t isqrt(int32_t n) {
    if (n <= 0) {
        return 0;
    }
    int32_t x = n;
    int32_t y = (x + 1) / 2;
    while (y < x) {
        x = y;
        y = (x + n / x) / 2;
    }
    return x;
}
static_assert(isqrt(0) == 0 && isqrt(1) == 1 && isqrt(15) == 3 && isqrt(16) == 4);

[[nodiscard]] constexpr int32_t abs32(int32_t v) { return v < 0 ? -v : v; }

// x on the edge from `p` to `q` at row `y`. Precondition: p.m_y != q.m_y.
[[nodiscard]] constexpr int32_t edge_x(Point p, Point q, int32_t y) {
    return p.m_x + (q.m_x - p.m_x) * (y - p.m_y) / (q.m_y - p.m_y);
}

}  // namespace

Surface::Surface(lib::Span<Color> pixels, int32_t width, int32_t height, int32_t stride) {
    if (width <= 0 || height <= 0 || stride < width || pixels.data() == nullptr) {
        return;
    }
    const uint64_t needed =
        static_cast<uint64_t>(stride) * static_cast<uint64_t>(height - 1) +
        static_cast<uint64_t>(width);
    if (pixels.size() < needed) {
        return;
    }
    m_pixels = pixels.data();
    m_width = width;
    m_height = height;
    m_stride = stride;
    m_clip = bounds();
}

Color Surface::pixel(int32_t x, int32_t y) const {
    if (!bounds().contains(Point{x, y})) {
        return 0;
    }
    return row(y)[x];
}

void Surface::put_pixel(int32_t x, int32_t y, Color color) {
    if (m_clip.contains(Point{x, y})) {
        row(y)[x] = color;
    }
}

void Surface::blend_pixel(int32_t x, int32_t y, Color color, uint8_t alpha) {
    if (m_clip.contains(Point{x, y})) {
        Color& target = row(y)[x];
        target = blend(color, target, alpha);
    }
}

void Surface::fill_rect(const Rect& rect, Color color) {
    const Rect area = rect.intersect(m_clip);
    for (int32_t y = area.top(); y < area.bottom(); ++y) {
        Color* const line = row(y) + area.left();
        for (int32_t i = 0; i < area.m_width; ++i) {
            line[i] = color;
        }
    }
}

void Surface::blend_rect(const Rect& rect, Color color, uint8_t alpha) {
    const Rect area = rect.intersect(m_clip);
    for (int32_t y = area.top(); y < area.bottom(); ++y) {
        Color* const line = row(y) + area.left();
        for (int32_t i = 0; i < area.m_width; ++i) {
            line[i] = blend(color, line[i], alpha);
        }
    }
}

void Surface::draw_hline(int32_t x, int32_t y, int32_t length, Color color) {
    fill_rect(Rect{x, y, length, 1}, color);
}

void Surface::draw_vline(int32_t x, int32_t y, int32_t length, Color color) {
    fill_rect(Rect{x, y, 1, length}, color);
}

void Surface::draw_line(Point from, Point to, Color color) {
    if (from.m_y == to.m_y) {
        const int32_t left = from.m_x < to.m_x ? from.m_x : to.m_x;
        draw_hline(left, from.m_y, abs32(to.m_x - from.m_x) + 1, color);
        return;
    }
    if (from.m_x == to.m_x) {
        const int32_t top = from.m_y < to.m_y ? from.m_y : to.m_y;
        draw_vline(from.m_x, top, abs32(to.m_y - from.m_y) + 1, color);
        return;
    }
    const int32_t dx = abs32(to.m_x - from.m_x);
    const int32_t dy = -abs32(to.m_y - from.m_y);
    const int32_t step_x = from.m_x < to.m_x ? 1 : -1;
    const int32_t step_y = from.m_y < to.m_y ? 1 : -1;
    int32_t error = dx + dy;
    int32_t x = from.m_x;
    int32_t y = from.m_y;
    for (;;) {
        put_pixel(x, y, color);
        if (x == to.m_x && y == to.m_y) {
            return;
        }
        const int32_t twice = 2 * error;
        if (twice >= dy) {
            error += dy;
            x += step_x;
        }
        if (twice <= dx) {
            error += dx;
            y += step_y;
        }
    }
}

void Surface::draw_rect(const Rect& rect, Color color) {
    draw_frame(rect, 1, color);
}

void Surface::draw_frame(const Rect& rect, int32_t thickness, Color color) {
    if (rect.empty() || thickness <= 0) {
        return;
    }
    if (2 * thickness >= rect.m_width || 2 * thickness >= rect.m_height) {
        fill_rect(rect, color);
        return;
    }
    fill_rect(Rect{rect.m_x, rect.m_y, rect.m_width, thickness}, color);
    fill_rect(Rect{rect.m_x, rect.bottom() - thickness, rect.m_width, thickness}, color);
    const int32_t inner = rect.m_height - 2 * thickness;
    fill_rect(Rect{rect.m_x, rect.m_y + thickness, thickness, inner}, color);
    fill_rect(Rect{rect.right() - thickness, rect.m_y + thickness, thickness, inner}, color);
}

void Surface::draw_bevel(const Rect& rect, Color light, Color dark) {
    if (rect.empty()) {
        return;
    }
    draw_hline(rect.m_x, rect.m_y, rect.m_width, light);
    draw_vline(rect.m_x, rect.m_y, rect.m_height, light);
    draw_hline(rect.m_x, rect.bottom() - 1, rect.m_width, dark);
    draw_vline(rect.right() - 1, rect.m_y, rect.m_height, dark);
}

void Surface::fill_gradient_v(const Rect& rect, Color top, Color bottom) {
    const Rect area = rect.intersect(m_clip);
    const int32_t steps = rect.m_height > 1 ? rect.m_height - 1 : 1;
    for (int32_t y = area.top(); y < area.bottom(); ++y) {
        fill_rect(Rect{area.m_x, y, area.m_width, 1},
                  interpolate(top, bottom, y - rect.m_y, steps));
    }
}

void Surface::fill_gradient_h(const Rect& rect, Color left, Color right) {
    const Rect area = rect.intersect(m_clip);
    const int32_t steps = rect.m_width > 1 ? rect.m_width - 1 : 1;
    for (int32_t x = area.left(); x < area.right(); ++x) {
        const Color color = interpolate(left, right, x - rect.m_x, steps);
        for (int32_t y = area.top(); y < area.bottom(); ++y) {
            row(y)[x] = color;
        }
    }
}

void Surface::fill_circle(Point center, int32_t radius, Color color) {
    if (radius < 0) {
        return;
    }
    for (int32_t dy = -radius; dy <= radius; ++dy) {
        const int32_t dx = isqrt(radius * radius - dy * dy);
        draw_hline(center.m_x - dx, center.m_y + dy, 2 * dx + 1, color);
    }
}

void Surface::draw_circle(Point center, int32_t radius, Color color) {
    if (radius < 0) {
        return;
    }
    // Midpoint circle: one octant computed, eight plotted.
    int32_t x = radius;
    int32_t y = 0;
    int32_t error = 1 - radius;
    while (x >= y) {
        const int32_t cx = center.m_x;
        const int32_t cy = center.m_y;
        put_pixel(cx + x, cy + y, color);
        put_pixel(cx - x, cy + y, color);
        put_pixel(cx + x, cy - y, color);
        put_pixel(cx - x, cy - y, color);
        put_pixel(cx + y, cy + x, color);
        put_pixel(cx - y, cy + x, color);
        put_pixel(cx + y, cy - x, color);
        put_pixel(cx - y, cy - x, color);
        ++y;
        if (error < 0) {
            error += 2 * y + 1;
        } else {
            --x;
            error += 2 * (y - x) + 1;
        }
    }
}

void Surface::fill_rounded_rect(const Rect& rect, int32_t radius, Color color) {
    if (rect.empty()) {
        return;
    }
    const int32_t limit = (rect.m_width < rect.m_height ? rect.m_width : rect.m_height) / 2;
    if (radius > limit) {
        radius = limit;
    }
    if (radius <= 0) {
        fill_rect(rect, color);
        return;
    }
    // The rows of the top and bottom arcs, each inset by where the arc is.
    for (int32_t i = 0; i < radius; ++i) {
        const int32_t d = radius - 1 - i;
        const int32_t inset = radius - isqrt(radius * radius - d * d);
        const int32_t width = rect.m_width - 2 * inset;
        draw_hline(rect.m_x + inset, rect.m_y + i, width, color);
        draw_hline(rect.m_x + inset, rect.bottom() - 1 - i, width, color);
    }
    fill_rect(Rect{rect.m_x, rect.m_y + radius, rect.m_width, rect.m_height - 2 * radius}, color);
}

void Surface::fill_triangle(Point a, Point b, Point c, Color color) {
    // Sort by y: a on top, c at the bottom.
    if (b.m_y < a.m_y) {
        const Point t = a;
        a = b;
        b = t;
    }
    if (c.m_y < a.m_y) {
        const Point t = a;
        a = c;
        c = t;
    }
    if (c.m_y < b.m_y) {
        const Point t = b;
        b = c;
        c = t;
    }
    if (a.m_y == c.m_y) {
        int32_t left = a.m_x < b.m_x ? a.m_x : b.m_x;
        left = left < c.m_x ? left : c.m_x;
        int32_t right = a.m_x > b.m_x ? a.m_x : b.m_x;
        right = right > c.m_x ? right : c.m_x;
        draw_hline(left, a.m_y, right - left + 1, color);
        return;
    }
    const int32_t top = a.m_y > m_clip.top() ? a.m_y : m_clip.top();
    const int32_t bottom = c.m_y < m_clip.bottom() - 1 ? c.m_y : m_clip.bottom() - 1;
    for (int32_t y = top; y <= bottom; ++y) {
        const int32_t x_long = edge_x(a, c, y);
        int32_t x_short = 0;
        if (y < b.m_y) {
            x_short = edge_x(a, b, y);
        } else if (b.m_y == c.m_y) {
            x_short = b.m_x;
        } else {
            x_short = edge_x(b, c, y);
        }
        const int32_t left = x_long < x_short ? x_long : x_short;
        const int32_t right = x_long < x_short ? x_short : x_long;
        draw_hline(left, y, right - left + 1, color);
    }
}

int32_t Surface::draw_text(Point at, lib::StringView text, Color color, int32_t scale) {
    if (scale < 1) {
        scale = 1;
    }
    const int32_t advance = static_cast<int32_t>(kGlyphWidth) * scale;
    int32_t x = at.m_x;
    for (const char c : text) {
        draw_glyph(Point{x, at.m_y}, c, color, scale);
        x += advance;
    }
    return x - at.m_x;
}

void Surface::draw_glyph(Point at, char c, Color color, int32_t scale) {
    if (scale < 1) {
        scale = 1;
    }
    const auto glyph_width = static_cast<int32_t>(kGlyphWidth);
    const auto glyph_height = static_cast<int32_t>(kGlyphHeight);
    const Rect cell{at.m_x, at.m_y, glyph_width * scale, glyph_height * scale};
    if (!cell.intersects(m_clip)) {
        return;
    }
    const lib::Span<const uint8_t> rows = glyph(c).rows();
    for (int32_t gy = 0; gy < glyph_height; ++gy) {
        const uint8_t bits = rows[static_cast<size_t>(gy)];
        if (bits == 0) {
            continue;
        }
        for (int32_t gx = 0; gx < glyph_width; ++gx) {
            if ((bits & (0x80u >> gx)) == 0) {
                continue;
            }
            if (scale == 1) {
                put_pixel(at.m_x + gx, at.m_y + gy, color);
            } else {
                fill_rect(Rect{at.m_x + gx * scale, at.m_y + gy * scale, scale, scale}, color);
            }
        }
    }
}

void Surface::draw_glyph_opaque(Point at, char c, Color fg, Color bg) {
    const auto glyph_width = static_cast<int32_t>(kGlyphWidth);
    const auto glyph_height = static_cast<int32_t>(kGlyphHeight);
    const Rect cell{at.m_x, at.m_y, glyph_width, glyph_height};
    const Rect area = cell.intersect(m_clip);
    if (area.empty()) {
        return;
    }
    const lib::Span<const uint8_t> rows = glyph(c).rows();
    for (int32_t y = area.top(); y < area.bottom(); ++y) {
        const uint8_t bits = rows[static_cast<size_t>(y - at.m_y)];
        Color* const line = row(y);
        for (int32_t x = area.left(); x < area.right(); ++x) {
            line[x] = (bits & (0x80u >> (x - at.m_x))) != 0 ? fg : bg;
        }
    }
}

void Surface::blit(const Surface& source, const Rect& from, Point to) {
    if (!source.valid()) {
        return;
    }
    const Rect src = from.intersect(source.bounds());
    const Rect dst_full{to.m_x + (src.m_x - from.m_x), to.m_y + (src.m_y - from.m_y),
                        src.m_width, src.m_height};
    const Rect dst = dst_full.intersect(m_clip);
    if (dst.empty()) {
        return;
    }
    const int32_t src_x = src.m_x + (dst.m_x - dst_full.m_x);
    const int32_t src_y = src.m_y + (dst.m_y - dst_full.m_y);
    const size_t bytes = static_cast<size_t>(dst.m_width) * sizeof(Color);
    // Bottom-up when the source lies above the destination in the same buffer,
    // so that overlapping rows are read before they are overwritten.
    const bool bottom_up = source.m_pixels == m_pixels && src_y < dst.m_y;
    for (int32_t i = 0; i < dst.m_height; ++i) {
        const int32_t line = bottom_up ? dst.m_height - 1 - i : i;
        __builtin_memmove(row(dst.m_y + line) + dst.m_x, source.row(src_y + line) + src_x, bytes);
    }
}

}  // namespace valk::gfx
