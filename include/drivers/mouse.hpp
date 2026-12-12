#pragma once

// Mouse events (ARCHITECTURE.md §7: the input event stream), the mouse's
// counterpart of drivers/keyboard.hpp. A mouse driver produces them (PS/2
// today, drivers/ps2_mouse.hpp) and the desktop consumes them.

#include <stdint.h>

namespace valk::drivers {

// MouseEvent::m_buttons: the buttons held after the event.
inline constexpr uint8_t kMouseLeft = 1u << 0;
inline constexpr uint8_t kMouseRight = 1u << 1;
inline constexpr uint8_t kMouseMiddle = 1u << 2;

// One report: a relative movement and the button state.
struct MouseEvent {
    int16_t m_dx = 0;  // to the right, in mouse counts
    int16_t m_dy = 0;  // downwards: screen direction (PS/2 reports upwards; the decoder flips it)
    int8_t m_wheel = 0;     // positive: scrolled towards the user
    uint8_t m_buttons = 0;  // kMouseLeft, kMouseRight, kMouseMiddle
};

}  // namespace valk::drivers
