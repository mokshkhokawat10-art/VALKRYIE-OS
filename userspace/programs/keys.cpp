// keys (ROADMAP 9.7.4): shows each key press as a program gets it, for single-key
// input. 'q' or Escape ends it; with "keys <seconds>" so does that long without a
// key. Exit code 0, 1 for the time, 3 if the keyboard is not its own.

#include "user/ulib.hpp"

using namespace valk;

int main() {
    uint64_t seconds = 0;
    if (ulib::argc() > 1 &&
        (!ulib::parse_unsigned(ulib::arg(1), seconds) || seconds == 0 || seconds > 3600)) {
        ulib::println("usage: keys [seconds], 1 to 3600");
        return 2;
    }
    const uint64_t timeout = seconds == 0 ? syscall::kWaitForever : seconds * 1000;
    ulib::println("Press keys; q or Escape ends.");
    for (uint32_t count = 1;; ++count) {
        ulib::Key key;
        const ulib::Result<bool> pressed = ulib::poll_key(timeout, key);
        if (!pressed.ok()) {
            ulib::println("keys: cannot read the keyboard: %s (%d)",
                          ulib::error_name(pressed.error()), ulib::error_code(pressed.error()));
            return 3;
        }
        if (!pressed.value()) {
            ulib::println("No key for %u s.", seconds);
            return 1;
        }
        ulib::ConsoleBuffer out;
        out.append_format("%3u: %s%s%s", count, key.ctrl() ? "Ctrl+" : "", key.alt() ? "Alt+" : "",
                          key.shift() ? "Shift+" : "");
        if (key.m_code == ulib::KeyCode::kCharacter) {
            out.append_format("'%c'\n", key.m_character);
        } else {
            out.append_format("%s\n", ulib::key_name(key.m_code));
        }
        if (key.is('q') || key.m_code == ulib::KeyCode::kEscape) {
            return 0;
        }
    }
}
