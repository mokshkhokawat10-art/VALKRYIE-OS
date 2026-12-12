#pragma once

// Events that the window manager delivers to a window (ROADMAP 6.5, ARCHITECTURE.md
// §10): keys while the window has the focus, the mouse over its client area,
// and changes to the window itself. Each window has its own queue; its owner
// reads it through the GUI service (include/sys/gui.hpp).

#include <stdint.h>

#include "drivers/keyboard.hpp"
#include "drivers/mouse.hpp"
#include "gui/geometry.hpp"

namespace valk::gfx {

enum class EventType : uint8_t {
    kNone,
    kKey,         // m_key: pressed or released, with the modifiers
    kMouseMove,   // m_position, m_buttons
    kMouseDown,   // m_position, m_button (the one pressed), m_buttons (all held)
    kMouseUp,     // m_position, m_button (the one released), m_buttons
    kMouseWheel,  // m_position, m_wheel
    kResize,      // m_size: the new client size; the canvas was cleared to the background
    kClose,       // the user asked to close the window (its close button, Alt+F4)
    kFocusIn,
    kFocusOut,
};

struct Event {
    EventType m_type = EventType::kNone;
    drivers::KeyEvent m_key;
    Point m_position;        // client coordinates
    uint8_t m_buttons = 0;   // drivers::kMouseLeft and so on, held after the event
    uint8_t m_button = 0;    // the button that changed
    int8_t m_wheel = 0;      // positive: scrolled towards the user
    Point m_size;            // kResize: width in m_x, height in m_y
};

}  // namespace valk::gfx
