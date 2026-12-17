// The keyboard (ROADMAP 9.7, user/input.hpp).

#include "user/input.hpp"

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/file.hpp"
#include "user/result.hpp"
#include "user/syscall.hpp"

namespace valk::ulib {

Result<bool> read_line(lib::Span<char> buffer, lib::StringView& line) {
    line = {};
    if (buffer.empty()) {
        return Error::kInvalidArgument;  // read() of 0 bytes would look like the end
    }
    const Result<size_t> count = read(syscall::kChannelInput, buffer.data(), buffer.size());
    if (!count.ok()) {
        return count.error();
    }
    size_t length = count.value();
    if (length == 0) {
        return false;
    }
    if (buffer[length - 1] == '\n') {
        --length;
    }
    line = lib::StringView{buffer.data(), length};
    return true;
}

Result<bool> poll_key(uint64_t timeout_ms, Key& key) {
    syscall::KeyRecord record{};
    const int64_t raw = raw_syscall(syscall::Number::kReadKey,
                                    reinterpret_cast<uintptr_t>(&record), sizeof(record),
                                    timeout_ms);
    if (raw < 0) {
        return static_cast<Error>(raw);
    }
    if (raw == 0) {
        return false;
    }
    key.m_code = static_cast<KeyCode>(record.m_key);
    key.m_character = record.m_character;
    key.m_modifiers = record.m_modifiers;
    return true;
}

Result<Key> read_key() {
    Key key;
    const Result<bool> pressed = poll_key(syscall::kWaitForever, key);
    if (!pressed.ok()) {
        return pressed.error();
    }
    if (!pressed.value()) {
        return Error::kBadResult;  // it was to wait for one
    }
    return key;
}

lib::StringView key_name(KeyCode code) {
    constexpr const char* kNames[] = {
        "unknown", "character", "Enter",  "Backspace", "Tab",  "Escape", "Up",
        "Down",    "Left",      "Right",  "Home",      "End",  "Page Up", "Page Down",
        "Insert",  "Delete",    "F1",     "F2",        "F3",   "F4",     "F5",
        "F6",      "F7",        "F8",     "F9",        "F10",  "F11",    "F12",
    };
    constexpr size_t kCount = sizeof(kNames) / sizeof(kNames[0]);
    static_assert(kCount == static_cast<size_t>(KeyCode::kF12) + 1, "one name per key");
    const auto index = static_cast<size_t>(code);
    return lib::StringView{kNames[index < kCount ? index : 0]};
}

}  // namespace valk::ulib
