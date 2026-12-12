// The display's back buffer and its presentation (ROADMAP 6.4).

#include "gui/display.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "lib/span.hpp"
#include "memory/address.hpp"
#include "memory/frame_bitmap.hpp"
#include "memory/phys_map.hpp"
#include "memory/pmm.hpp"

namespace valk::gfx {

bool Display::init(drivers::fb::Framebuffer& framebuffer) {
    if (!framebuffer.ready()) {
        return false;
    }
    const auto width = static_cast<int32_t>(framebuffer.width());
    const auto height = static_cast<int32_t>(framebuffer.height());
    const uint64_t pixels = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    const uint64_t bytes = pixels * sizeof(Color);
    const size_t frames = static_cast<size_t>((bytes + mm::kFrameSize - 1) >> mm::kFrameShift);

    // Contiguous frames, as the architecture plans for the back buffer: one
    // block that a later DMA or a large-page mapping could use as it is.
    mm::PhysAddr physical;
    if (!pmm::alloc_frames(frames, mm::kFrameSize, physical)) {
        return false;
    }
    mm::VirtAddr virtual_address;
    if (!mm::phys_to_virt(physical, bytes, virtual_address)) {
        pmm::free_frames(physical, frames);
        return false;
    }
    const lib::Span<Color> buffer{virtual_address.as_ptr<Color>(), static_cast<size_t>(pixels)};
    m_back = Surface{buffer, width, height, width};
    if (!m_back.valid()) {
        pmm::free_frames(physical, frames);
        return false;
    }
    m_back_bytes = bytes;
    m_framebuffer = &framebuffer;
    m_dirty.clear();
    m_dirty.add(bounds());
    return true;
}

void Display::invalidate(const Rect& rect) {
    const Rect visible = rect.intersect(bounds());
    if (visible.empty()) {
        return;
    }
    const arch::InterruptGuard guard;
    m_dirty.add(visible);
    sched::wake_all(m_waiters);
}

void Display::take_dirty(DirtyRegion& out) {
    const arch::InterruptGuard guard;
    out = m_dirty;
    m_dirty.clear();
}

bool Display::has_dirty() const {
    const arch::InterruptGuard guard;
    return !m_dirty.empty();
}

void Display::wake() {
    sched::wake_all(m_waiters);
}

void Display::present(const Rect& rect) {
    if (m_framebuffer == nullptr) {
        return;
    }
    const Rect area = rect.intersect(bounds());
    if (area.empty()) {
        return;
    }
    const auto count = static_cast<size_t>(area.m_width);
    for (int32_t y = area.top(); y < area.bottom(); ++y) {
        const Color* const source = m_back.row(y) + area.left();
        m_framebuffer->write_rgb_row(static_cast<uint32_t>(area.left()), static_cast<uint32_t>(y),
                                     lib::Span<const uint32_t>{source, count});
    }
}

}  // namespace valk::gfx
