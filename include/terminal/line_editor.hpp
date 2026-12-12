#pragma once

// The editable input line of the terminal (ROADMAP 3.5): a fixed buffer of
// printable characters with an insertion point. Pure logic, constexpr, no
// screen: the terminal draws what it holds. The Day 5 shell reuses it (5.2) and
// adds history (5.4).

#include <stddef.h>

#include "lib/string_view.hpp"

namespace valk::terminal {

class LineEditor {
public:
    // Characters in a line, at most. A longer input is refused, not truncated.
    static constexpr size_t kMaxLength = 255;

    constexpr LineEditor() = default;

    [[nodiscard]] constexpr lib::StringView text() const { return {m_text, m_size}; }
    [[nodiscard]] constexpr size_t size() const { return m_size; }
    [[nodiscard]] constexpr bool empty() const { return m_size == 0; }
    // The insertion point, 0 to size(): characters before it stay where they are.
    [[nodiscard]] constexpr size_t cursor() const { return m_cursor; }

    // Inserts printable ASCII (0x20-0x7E) at the cursor and moves past it.
    // False, line unchanged, for any other byte or when the line is full.
    [[nodiscard]] constexpr bool insert(char c) {
        if (c < 0x20 || c > 0x7E || m_size == kMaxLength) {
            return false;
        }
        for (size_t i = m_size; i > m_cursor; --i) {
            m_text[i] = m_text[i - 1];
        }
        m_text[m_cursor] = c;
        ++m_size;
        ++m_cursor;
        return true;
    }

    // Removes the character before the cursor (Backspace). False at the start.
    [[nodiscard]] constexpr bool erase_before() {
        if (m_cursor == 0) {
            return false;
        }
        --m_cursor;
        remove_at(m_cursor);
        return true;
    }

    // Removes the character at the cursor (Delete). False at the end.
    [[nodiscard]] constexpr bool erase_at() {
        if (m_cursor == m_size) {
            return false;
        }
        remove_at(m_cursor);
        return true;
    }

    // Cursor movement. False if the cursor did not move.
    [[nodiscard]] constexpr bool move_left() { return m_cursor > 0 && move_to(m_cursor - 1); }
    [[nodiscard]] constexpr bool move_right() { return m_cursor < m_size && move_to(m_cursor + 1); }
    [[nodiscard]] constexpr bool move_home() { return move_to(0); }
    [[nodiscard]] constexpr bool move_end() { return move_to(m_size); }

    // An empty line, cursor at 0.
    constexpr void clear() {
        m_size = 0;
        m_cursor = 0;
    }

    // Replaces the line with the printable characters of `text`, at most
    // kMaxLength of them (others are skipped), cursor at the end. For a line
    // recalled from the history (ROADMAP 5.4).
    constexpr void assign(lib::StringView text) {
        clear();
        for (size_t i = 0; i < text.size() && m_size < kMaxLength; ++i) {
            if (text[i] >= 0x20 && text[i] <= 0x7E) {
                m_text[m_size++] = text[i];
            }
        }
        m_cursor = m_size;
    }

private:
    constexpr bool move_to(size_t position) {
        const bool moved = position != m_cursor;
        m_cursor = position;
        return moved;
    }

    // Precondition: index < m_size.
    constexpr void remove_at(size_t index) {
        for (size_t i = index; i + 1 < m_size; ++i) {
            m_text[i] = m_text[i + 1];
        }
        --m_size;
    }

    char m_text[kMaxLength] = {};
    size_t m_size = 0;
    size_t m_cursor = 0;  // invariant: m_cursor <= m_size <= kMaxLength
};

}  // namespace valk::terminal
