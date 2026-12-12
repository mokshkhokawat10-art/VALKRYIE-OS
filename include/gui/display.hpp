#pragma once

// The display: double buffering for the GUI (ROADMAP 6.4, ARCHITECTURE.md §10).
//
// Two buffers: the back buffer, in RAM, where the compositor draws each frame,
// and the front buffer, the framebuffer itself, which shows. The back buffer
// is physically contiguous frames from the PMM, reached through the direct
// map, in 0x00RRGGBB pixels. Drawing never touches the framebuffer: present()
// copies finished rectangles to it, converted to the mode's format, so the
// screen never shows a half-drawn frame and framebuffer memory, slow to read,
// is only written.
//
// Changes are tracked as a DirtyRegion. invalidate() adds a rectangle, from any
// thread; the desktop thread takes the region once per frame, recomposes only
// those rectangles in the back buffer and presents only them. Nothing dirty,
// nothing drawn.

#include <stdint.h>

#include "drivers/framebuffer.hpp"
#include "gui/dirty_region.hpp"
#include "gui/geometry.hpp"
#include "gui/surface.hpp"
#include "process/scheduler.hpp"

namespace valk::gfx {

class Display {
public:
    constexpr Display() = default;

    Display(const Display&) = delete;
    Display& operator=(const Display&) = delete;

    // Takes an initialized framebuffer and allocates a back buffer of its size.
    // False, and nothing allocated, if the framebuffer is not ready or there is
    // no contiguous run of frames for the back buffer. The whole screen starts
    // dirty. Normal kernel code, once.
    [[nodiscard]] bool init(drivers::fb::Framebuffer& framebuffer);

    [[nodiscard]] bool ready() const { return m_framebuffer != nullptr; }
    [[nodiscard]] int32_t width() const { return m_back.width(); }
    [[nodiscard]] int32_t height() const { return m_back.height(); }
    [[nodiscard]] Rect bounds() const { return m_back.bounds(); }
    [[nodiscard]] uint64_t back_buffer_bytes() const { return m_back_bytes; }

    // The back buffer. The desktop thread only.
    [[nodiscard]] Surface& back_buffer() { return m_back; }

    // Marks `rect` (screen coordinates, clipped to the screen) for the next
    // frame. Any thread; interrupts are off inside.
    void invalidate(const Rect& rect);
    void invalidate_all() { invalidate(bounds()); }

    // Moves the changes so far into `out` and starts a new, empty region.
    // Interrupts are off inside.
    void take_dirty(DirtyRegion& out);

    // Whether anything is waiting to be drawn.
    [[nodiscard]] bool has_dirty() const;

    // The desktop thread sleeps here between frames (ROADMAP 7.2): invalidate()
    // and wake() end the sleep. wake() is for input; any context.
    [[nodiscard]] sched::WaitQueue& waiters() { return m_waiters; }
    void wake();

    // Copies `rect` of the back buffer to the framebuffer. The desktop thread only.
    void present(const Rect& rect);

private:
    drivers::fb::Framebuffer* m_framebuffer = nullptr;
    Surface m_back;
    uint64_t m_back_bytes = 0;
    DirtyRegion m_dirty;
    sched::WaitQueue m_waiters;
};

}  // namespace valk::gfx
