#pragma once

// Screen geometry of the graphical environment (ROADMAP 6.1, ARCHITECTURE.md §10):
// points and rectangles in pixels.
//
// Screen coordinates start at (0, 0), the top left pixel of the framebuffer; x
// grows to the right, y downwards. A window's client coordinates start at the
// top left pixel of its client area. Coordinates are signed: a window may hang
// off the left or top edge of the screen, and a rectangle may lie partly
// outside the surface it is drawn on. Drawing clips it (gfx::Surface).
//
// A Rect is half-open: it covers x in [m_x, m_x + m_width) and y in
// [m_y, m_y + m_height). One with no width or no height is empty.

#include <stdint.h>

namespace valk::gfx {

struct Point {
    int32_t m_x = 0;
    int32_t m_y = 0;

    friend constexpr bool operator==(const Point&, const Point&) = default;
};

struct Rect {
    int32_t m_x = 0;
    int32_t m_y = 0;
    int32_t m_width = 0;
    int32_t m_height = 0;

    [[nodiscard]] constexpr int32_t left() const { return m_x; }
    [[nodiscard]] constexpr int32_t top() const { return m_y; }
    [[nodiscard]] constexpr int32_t right() const { return m_x + m_width; }    // exclusive
    [[nodiscard]] constexpr int32_t bottom() const { return m_y + m_height; }  // exclusive
    [[nodiscard]] constexpr Point origin() const { return Point{m_x, m_y}; }

    [[nodiscard]] constexpr bool empty() const { return m_width <= 0 || m_height <= 0; }

    [[nodiscard]] constexpr int64_t area() const {
        return empty() ? 0 : int64_t{m_width} * m_height;
    }

    [[nodiscard]] constexpr bool contains(Point p) const {
        return p.m_x >= m_x && p.m_x < right() && p.m_y >= m_y && p.m_y < bottom();
    }

    // Whether `other` lies inside this rectangle. An empty `other` always does.
    [[nodiscard]] constexpr bool contains(const Rect& other) const {
        return other.empty() || (other.m_x >= m_x && other.m_y >= m_y &&
                                 other.right() <= right() && other.bottom() <= bottom());
    }

    [[nodiscard]] constexpr bool intersects(const Rect& other) const {
        return !empty() && !other.empty() && other.m_x < right() && m_x < other.right() &&
               other.m_y < bottom() && m_y < other.bottom();
    }

    // The common part; an empty rectangle if there is none.
    [[nodiscard]] constexpr Rect intersect(const Rect& other) const {
        if (!intersects(other)) {
            return Rect{};
        }
        const int32_t l = m_x > other.m_x ? m_x : other.m_x;
        const int32_t t = m_y > other.m_y ? m_y : other.m_y;
        const int32_t r = right() < other.right() ? right() : other.right();
        const int32_t b = bottom() < other.bottom() ? bottom() : other.bottom();
        return Rect{l, t, r - l, b - t};
    }

    // The smallest rectangle covering both. An empty one does not count.
    [[nodiscard]] constexpr Rect unite(const Rect& other) const {
        if (empty()) {
            return other.empty() ? Rect{} : other;
        }
        if (other.empty()) {
            return *this;
        }
        const int32_t l = m_x < other.m_x ? m_x : other.m_x;
        const int32_t t = m_y < other.m_y ? m_y : other.m_y;
        const int32_t r = right() > other.right() ? right() : other.right();
        const int32_t b = bottom() > other.bottom() ? bottom() : other.bottom();
        return Rect{l, t, r - l, b - t};
    }

    [[nodiscard]] constexpr Rect translated(int32_t dx, int32_t dy) const {
        return Rect{m_x + dx, m_y + dy, m_width, m_height};
    }

    // `d` pixels smaller on every side (larger for a negative `d`).
    [[nodiscard]] constexpr Rect inset(int32_t d) const {
        return Rect{m_x + d, m_y + d, m_width - 2 * d, m_height - 2 * d};
    }

    friend constexpr bool operator==(const Rect&, const Rect&) = default;
};

// The rectangle from its edges; `right` and `bottom` are exclusive.
[[nodiscard]] constexpr Rect rect_from_edges(int32_t left, int32_t top, int32_t right,
                                             int32_t bottom) {
    return Rect{left, top, right - left, bottom - top};
}

}  // namespace valk::gfx
