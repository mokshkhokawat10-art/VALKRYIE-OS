#pragma once

// The keyboard for applications (ROADMAP 9.7, ARCHITECTURE.md §9): whole lines,
// edited and shown by the kernel's terminal, or single keys, which nothing shows.
//
//     ulib::print("Name: ");
//     char buffer[64];
//     lib::StringView name;
//     const ulib::Result<bool> read = ulib::read_line(buffer, name);
//     if (read.ok() && read.value()) { ... }
//
// One program has the keyboard at a time, the one in the foreground. A program
// started in the background gets kNotForeground from every call here, as does one
// whose own foreground child is still running. Ctrl+C is never read: it ends the
// program in the foreground. Keys typed before a program asks wait for it.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "syscall/abi.hpp"
#include "user/result.hpp"

namespace valk::ulib {

// read(kChannelInput): waits for the user to finish a line. `line` is then that
// line in `buffer`, without its end. True; false, with `line` empty, for the end
// of the input: Ctrl+D on an empty line. A line has at most 255 characters; what
// `buffer` is too small for is the next call's. kInvalidArgument for an empty
// `buffer`.
[[nodiscard]] Result<bool> read_line(lib::Span<char> buffer, lib::StringView& line);

using KeyCode = syscall::Key;

struct Key {
    KeyCode m_code = KeyCode::kUnknown;
    char m_character = 0;      // KeyCode::kCharacter: what it types; else 0
    uint8_t m_modifiers = 0;   // syscall::kKeyShift, kKeyCtrl, ...

    [[nodiscard]] constexpr bool is(char character) const {
        return m_code == KeyCode::kCharacter && m_character == character;
    }
    [[nodiscard]] constexpr bool ctrl() const { return (m_modifiers & syscall::kKeyCtrl) != 0; }
    [[nodiscard]] constexpr bool alt() const { return (m_modifiers & syscall::kKeyAlt) != 0; }
    [[nodiscard]] constexpr bool shift() const { return (m_modifiers & syscall::kKeyShift) != 0; }
};

// read_key(): waits for the next key press.
[[nodiscard]] Result<Key> read_key();

// The same for at most `timeout_ms` milliseconds (0: not at all; at most
// syscall::kMaxKeyTimeout): true with the key in `key`, false if none came.
[[nodiscard]] Result<bool> poll_key(uint64_t timeout_ms, Key& key);

// What is printed on the key; "character" for KeyCode::kCharacter.
[[nodiscard]] lib::StringView key_name(KeyCode code);

}  // namespace valk::ulib
