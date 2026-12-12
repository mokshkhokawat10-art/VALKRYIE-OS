#pragma once

// Key events (ARCHITECTURE.md §7: the input event stream). A keyboard driver
// produces them and the terminal, later the GUI, consumes them; neither side
// depends on how the keyboard is attached (PS/2 today).

#include <stdint.h>

namespace valk::drivers {

enum class Key : uint8_t {
    kUnknown,    // a key the layout does not name
    kCharacter,  // a key that types a character: KeyEvent::m_character
    kEnter,
    kBackspace,
    kTab,
    kEscape,
    kUp,
    kDown,
    kLeft,
    kRight,
    kHome,
    kEnd,
    kPageUp,
    kPageDown,
    kInsert,
    kDelete,
    kF1,
    kF2,
    kF3,
    kF4,
    kF5,
    kF6,
    kF7,
    kF8,
    kF9,
    kF10,
    kF11,
    kF12,
    kLeftShift,
    kRightShift,
    kLeftCtrl,
    kRightCtrl,
    kLeftAlt,
    kRightAlt,
    kCapsLock,
    kNumLock,
    kScrollLock,
};

// KeyEvent::m_modifiers: the state after the event (a Shift press carries
// kModifierShift).
inline constexpr uint8_t kModifierShift = 1u << 0;     // either Shift key held
inline constexpr uint8_t kModifierCtrl = 1u << 1;      // either Ctrl key held
inline constexpr uint8_t kModifierAlt = 1u << 2;       // either Alt key held
inline constexpr uint8_t kModifierCapsLock = 1u << 3;  // Caps Lock on
inline constexpr uint8_t kModifierNumLock = 1u << 4;   // Num Lock on

struct KeyEvent {
    Key m_key = Key::kUnknown;
    // For Key::kCharacter: the printable ASCII character (0x20-0x7E) with the
    // layout, Shift and Caps Lock applied; Ctrl and Alt are not applied, they
    // are in m_modifiers. 0 for every other key.
    char m_character = 0;
    bool m_pressed = false;  // false: released
    uint8_t m_modifiers = 0;

    [[nodiscard]] constexpr bool has(uint8_t modifier) const {
        return (m_modifiers & modifier) != 0;
    }
};

}  // namespace valk::drivers
