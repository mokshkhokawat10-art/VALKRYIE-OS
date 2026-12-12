#pragma once

// The parts of the screen that changed since the last frame (ROADMAP 6.4,
// ARCHITECTURE.md §10): a short list of rectangles. A new rectangle that
// overlaps listed ones absorbs them (it becomes their bounding box), and when
// the list is full everything collapses into one bounding box. The region
// therefore always covers every change, sometimes a little more, and the
// compositor redraws and presents only those rectangles. constexpr logic:
// no hardware, no allocation.

#include <stddef.h>

#include "gui/geometry.hpp"

namespace valk::gfx {

class DirtyRegion {
public:
    static constexpr size_t kMaxRects = 16;

    constexpr DirtyRegion() = default;

    constexpr void add(const Rect& rect) {
        if (rect.empty()) {
            return;
        }
        Rect merged = rect;
        // The grown rectangle may now overlap others: repeat until it does not.
        bool absorbed = true;
        while (absorbed) {
            absorbed = false;
            for (size_t i = 0; i < m_count;) {
                if (m_rects[i].intersects(merged)) {
                    merged = merged.unite(m_rects[i]);
                    m_rects[i] = m_rects[--m_count];
                    absorbed = true;
                } else {
                    ++i;
                }
            }
        }
        if (m_count == kMaxRects) {
            merged = merged.unite(bounds());
            m_count = 0;
        }
        m_rects[m_count++] = merged;
    }

    constexpr void clear() { m_count = 0; }

    [[nodiscard]] constexpr bool empty() const { return m_count == 0; }
    [[nodiscard]] constexpr size_t size() const { return m_count; }

    // Precondition: index < size().
    [[nodiscard]] constexpr const Rect& operator[](size_t index) const { return m_rects[index]; }

    // The bounding box of the whole region.
    [[nodiscard]] constexpr Rect bounds() const {
        Rect box;
        for (size_t i = 0; i < m_count; ++i) {
            box = box.unite(m_rects[i]);
        }
        return box;
    }

private:
    Rect m_rects[kMaxRects] = {};
    size_t m_count = 0;
};

}  // namespace valk::gfx
