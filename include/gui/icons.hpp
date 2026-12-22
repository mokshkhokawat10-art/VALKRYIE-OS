#pragma once

// Icons and the mouse pointer (ROADMAP 6.2, ARCHITECTURE.md §10).
//
// The icons are drawn from shapes (rounded rectangles, circles, triangles,
// thick lines) laid out on a 32-unit grid, not stored as bitmaps, so one
// description gives the 32-pixel desktop icons and the 16-pixel menu and
// taskbar icons alike. They are original work for VALKRYIE OS.

#include <stdint.h>

#include "gui/geometry.hpp"
#include "gui/surface.hpp"

namespace valk::gfx {

enum class Icon : uint8_t {
    kApplication,  // a generic window
    kTerminal,
    kMonitor,
    kAbout,
    kPower,
    kReboot,
    kLogo,  // the system's mark, on the start button
    // ROADMAP 9.8: the desktop applications added for the release.
    kFolder,
    kFile,
    kSettings,
    kSystemInfo,
    kApplications,
    // ROADMAP 10.10: the Device Manager.
    kHardware,
    // ROADMAP 12.11: the Network Manager.
    kNetwork,
};

// Draws `icon` in the `size` x `size` square whose top left corner is `at`.
// Sizes of 16 and more look as intended.
void draw_icon(Surface& surface, Icon icon, Point at, int32_t size);

// The mouse pointer: an arrow whose tip, the hot spot, is its top left pixel.
inline constexpr int32_t kCursorWidth = 12;
inline constexpr int32_t kCursorHeight = 19;

// Draws the pointer with its hot spot at `hot_spot`.
void draw_cursor(Surface& surface, Point hot_spot);

// The screen area the pointer covers when its hot spot is at `hot_spot`.
[[nodiscard]] constexpr Rect cursor_rect(Point hot_spot) {
    return Rect{hot_spot.m_x, hot_spot.m_y, kCursorWidth, kCursorHeight};
}

}  // namespace valk::gfx
