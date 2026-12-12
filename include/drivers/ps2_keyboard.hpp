#pragma once

// PS/2 keyboard on the 8042 controller, IRQ1 (ROADMAP 3.1, ARCHITECTURE.md §7).
// Two layers:
// - ScancodeDecoder: scancode set 1 to key events, US layout, with Shift, Ctrl,
//   Alt, Caps Lock and Num Lock. constexpr logic, so tests/compile/ can check it.
// - Keyboard: the driver. init() programs the controller; the IRQ handler only
//   reads the byte and queues it; poll(), in normal kernel code, decodes the
//   queue into key events. The decoder's state is touched by poll() alone, so
//   it needs no locking (ARCHITECTURE.md §2).
// The keyboard sends scancode set 2; the controller translates it to set 1,
// which init() leaves on.

#include <stddef.h>
#include <stdint.h>

#include "drivers/keyboard.hpp"
#include "lib/ring_buffer.hpp"
#include "lib/string_view.hpp"

namespace valk::drivers::ps2 {

// ---- Scancode set 1 --------------------------------------------------------------------

namespace detail {

inline constexpr uint8_t kBreakBit = 0x80;        // set in the code of a key release
inline constexpr uint8_t kPrefixExtended = 0xE0;  // the next code is an extended key
inline constexpr uint8_t kPrefixPause = 0xE1;     // Pause: E1 1D 45 E1 9D C5
inline constexpr uint8_t kPauseBytesAfterPrefix = 2;  // E1 1D 45, twice

// Make codes 0x00-0x39 to characters, US layout; '\0' where the key types none.
// Separate literals, so that no "\0" runs into a following digit.
inline constexpr char kUsNormal[] =
    "\0\0"            // 0x00, 0x01 Escape
    "1234567890-="    // 0x02-0x0D
    "\0\0"            // 0x0E Backspace, 0x0F Tab
    "qwertyuiop[]"    // 0x10-0x1B
    "\0\0"            // 0x1C Enter, 0x1D Left Ctrl
    "asdfghjkl;'`"    // 0x1E-0x29
    "\0\\"            // 0x2A Left Shift, 0x2B
    "zxcvbnm,./"      // 0x2C-0x35
    "\0*\0 ";         // 0x36 Right Shift, 0x37 keypad *, 0x38 Left Alt, 0x39 space
inline constexpr char kUsShifted[] =
    "\0\0"
    "!@#$%^&*()_+"
    "\0\0"
    "QWERTYUIOP{}"
    "\0\0"
    "ASDFGHJKL:\"~"
    "\0|"
    "ZXCVBNM<>?"
    "\0*\0 ";
inline constexpr uint8_t kMainBlockEnd = 0x3A;  // first code past the tables
static_assert(sizeof(kUsNormal) == kMainBlockEnd + 1 && sizeof(kUsShifted) == kMainBlockEnd + 1,
              "one character per make code, plus the terminating NUL");

// The keypad, codes 0x47-0x53: digits with Num Lock on, navigation keys with it
// off. '-' and '+' type their character either way; '5' types nothing without
// Num Lock.
inline constexpr uint8_t kKeypadFirst = 0x47;
inline constexpr uint8_t kKeypadLast = 0x53;
inline constexpr char kKeypadCharacters[] = "789-456+1230.";
inline constexpr Key kKeypadNavigation[] = {
    Key::kHome, Key::kUp,      Key::kPageUp,    Key::kCharacter, Key::kLeft,
    Key::kUnknown, Key::kRight, Key::kCharacter, Key::kEnd,       Key::kDown,
    Key::kPageDown, Key::kInsert, Key::kDelete,
};
static_assert(sizeof(kKeypadCharacters) - 1 == kKeypadLast - kKeypadFirst + 1);
static_assert(sizeof(kKeypadNavigation) / sizeof(Key) == kKeypadLast - kKeypadFirst + 1);

inline constexpr uint8_t kFunctionKeyFirst = 0x3B;  // F1-F10: 0x3B-0x44
inline constexpr uint8_t kFunctionKeyLast = 0x44;

}  // namespace detail

class ScancodeDecoder {
public:
    constexpr ScancodeDecoder() = default;

    // Feeds one byte from the keyboard. True, with `out` set, when the byte
    // completes a key event; false for a prefix, for the bytes of Pause, for
    // the fake Shift codes that surround some extended keys, and for the
    // keyboard's own replies (ACK, resend, echo, errors).
    [[nodiscard]] constexpr bool feed(uint8_t byte, KeyEvent& out) {
        if (m_skip > 0) {
            --m_skip;
            return false;
        }
        switch (byte) {
        case detail::kPrefixExtended:
            m_extended = true;
            return false;
        case detail::kPrefixPause:
            m_skip = detail::kPauseBytesAfterPrefix;
            m_extended = false;
            return false;
        case 0x00:  // key detection error or buffer overrun
        case 0xEE:  // echo
        case 0xFA:  // ACK
        case 0xFE:  // resend
        case 0xFF:  // key detection error or buffer overrun
            m_extended = false;
            return false;
        default:
            break;
        }

        const bool extended = m_extended;
        m_extended = false;
        const bool pressed = (byte & detail::kBreakBit) == 0;
        const auto code = static_cast<uint8_t>(byte & ~detail::kBreakBit);

        KeyEvent event;
        event.m_pressed = pressed;
        if (extended) {
            // E0 2A and E0 36: the fake Shifts around Print Screen and the
            // navigation keys. Not keys.
            if (code == 0x2A || code == 0x36) {
                return false;
            }
            event.m_key = extended_key(code, event.m_character);
        } else {
            event.m_key = base_key(code, event.m_character);
        }
        update_modifiers(event.m_key, pressed);
        event.m_modifiers = modifiers();
        out = event;
        return true;
    }

    [[nodiscard]] constexpr uint8_t modifiers() const {
        uint8_t value = 0;
        if (m_left_shift || m_right_shift) {
            value |= kModifierShift;
        }
        if (m_left_ctrl || m_right_ctrl) {
            value |= kModifierCtrl;
        }
        if (m_left_alt || m_right_alt) {
            value |= kModifierAlt;
        }
        if (m_caps_lock) {
            value |= kModifierCapsLock;
        }
        if (m_num_lock) {
            value |= kModifierNumLock;
        }
        return value;
    }

private:
    [[nodiscard]] static constexpr Key extended_key(uint8_t code, char& character) {
        switch (code) {
        case 0x1C:
            return Key::kEnter;  // keypad Enter
        case 0x1D:
            return Key::kRightCtrl;
        case 0x35:
            character = '/';  // keypad /
            return Key::kCharacter;
        case 0x38:
            return Key::kRightAlt;
        case 0x47:
            return Key::kHome;
        case 0x48:
            return Key::kUp;
        case 0x49:
            return Key::kPageUp;
        case 0x4B:
            return Key::kLeft;
        case 0x4D:
            return Key::kRight;
        case 0x4F:
            return Key::kEnd;
        case 0x50:
            return Key::kDown;
        case 0x51:
            return Key::kPageDown;
        case 0x52:
            return Key::kInsert;
        case 0x53:
            return Key::kDelete;
        default:
            return Key::kUnknown;  // Windows and menu keys, media keys
        }
    }

    [[nodiscard]] constexpr Key base_key(uint8_t code, char& character) const {
        switch (code) {
        case 0x01:
            return Key::kEscape;
        case 0x0E:
            return Key::kBackspace;
        case 0x0F:
            return Key::kTab;
        case 0x1C:
            return Key::kEnter;
        case 0x1D:
            return Key::kLeftCtrl;
        case 0x2A:
            return Key::kLeftShift;
        case 0x36:
            return Key::kRightShift;
        case 0x38:
            return Key::kLeftAlt;
        case 0x3A:
            return Key::kCapsLock;
        case 0x45:
            return Key::kNumLock;
        case 0x46:
            return Key::kScrollLock;
        case 0x57:
            return Key::kF11;
        case 0x58:
            return Key::kF12;
        default:
            break;
        }
        if (code >= detail::kFunctionKeyFirst && code <= detail::kFunctionKeyLast) {
            return static_cast<Key>(static_cast<uint8_t>(Key::kF1) +
                                    (code - detail::kFunctionKeyFirst));
        }
        if (code >= detail::kKeypadFirst && code <= detail::kKeypadLast) {
            const size_t index = code - detail::kKeypadFirst;
            const Key navigation = detail::kKeypadNavigation[index];
            if (m_num_lock || navigation == Key::kCharacter) {
                character = detail::kKeypadCharacters[index];
                return Key::kCharacter;
            }
            return navigation;
        }
        if (code < detail::kMainBlockEnd && detail::kUsNormal[code] != '\0') {
            const char normal = detail::kUsNormal[code];
            const bool shift = m_left_shift || m_right_shift;
            // Caps Lock inverts Shift for letters only.
            const bool letter = normal >= 'a' && normal <= 'z';
            const bool shifted = letter ? shift != m_caps_lock : shift;
            character = shifted ? detail::kUsShifted[code] : normal;
            return Key::kCharacter;
        }
        return Key::kUnknown;
    }

    // Lock keys toggle on the first press only: holding one repeats its make code.
    constexpr void update_modifiers(Key key, bool pressed) {
        switch (key) {
        case Key::kLeftShift:
            m_left_shift = pressed;
            break;
        case Key::kRightShift:
            m_right_shift = pressed;
            break;
        case Key::kLeftCtrl:
            m_left_ctrl = pressed;
            break;
        case Key::kRightCtrl:
            m_right_ctrl = pressed;
            break;
        case Key::kLeftAlt:
            m_left_alt = pressed;
            break;
        case Key::kRightAlt:
            m_right_alt = pressed;
            break;
        case Key::kCapsLock:
            if (pressed && !m_caps_held) {
                m_caps_lock = !m_caps_lock;
            }
            m_caps_held = pressed;
            break;
        case Key::kNumLock:
            if (pressed && !m_num_held) {
                m_num_lock = !m_num_lock;
            }
            m_num_held = pressed;
            break;
        default:
            break;
        }
    }

    uint8_t m_skip = 0;  // bytes of a Pause sequence still to drop
    bool m_extended = false;
    bool m_left_shift = false;
    bool m_right_shift = false;
    bool m_left_ctrl = false;
    bool m_right_ctrl = false;
    bool m_left_alt = false;
    bool m_right_alt = false;
    bool m_caps_lock = false;
    bool m_caps_held = false;
    bool m_num_lock = false;
    bool m_num_held = false;
};

// ---- The driver ------------------------------------------------------------------------

enum class Status : uint8_t {
    kOk,
    kNoController,        // the status port reads 0xFF: no 8042
    kControllerTimeout,   // the controller stopped taking or giving bytes
    kSelfTestFailed,      // the controller's self-test did not answer 0x55
    kPortTestFailed,      // the first port's interface test failed
    kNoKeyboard,          // no ACK to "enable scanning"
};

[[nodiscard]] lib::StringView status_name(Status status);

class Keyboard {
public:
    // Raw bytes waiting for poll(). A burst of typing is a few bytes per key.
    static constexpr size_t kQueueSize = 256;

    constexpr Keyboard() = default;

    Keyboard(const Keyboard&) = delete;
    Keyboard& operator=(const Keyboard&) = delete;

    // Programs the controller: both ports off while it is set up, its
    // self-test and the first port's test, translation to set 1 on, the
    // keyboard's scanning on, the first port's interrupt on and the second
    // port (the mouse, ROADMAP 6.6) left off. Call with interrupts off and
    // IRQ1 masked; the caller registers irq_handler() and unmasks IRQ1 after.
    // Every wait is bounded, so a missing or dead controller fails, it does not hang.
    [[nodiscard]] Status init();

    // The IRQ1 handler, for irq::register_handler() with the Keyboard as the
    // context: reads the byte and queues it. A full queue drops it (dropped()).
    static void irq_handler(void* keyboard);

    // Decodes queued bytes until one completes a key event. False when the
    // queue runs out first. Normal kernel code only, one caller.
    [[nodiscard]] bool poll(KeyEvent& out);

    // Whether bytes are waiting. Normal kernel code only.
    [[nodiscard]] bool has_input() const { return !m_bytes.empty(); }

    // Bytes lost to a full queue since boot.
    [[nodiscard]] size_t dropped() const { return m_bytes.dropped(); }

private:
    void handle_irq();

    lib::RingBuffer<uint8_t, kQueueSize> m_bytes;
    ScancodeDecoder m_decoder;
};

}  // namespace valk::drivers::ps2
