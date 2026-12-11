#pragma once

// A read-only view of characters: a pointer and a length, owning nothing and
// needing no NUL terminator. The bounds-carrying replacement for separate
// (const char*, size_t) arguments (CLAUDE.md rule 6).

#include <stddef.h>

namespace valk::lib {

class StringView {
public:
    constexpr StringView() = default;

    // A NUL-terminated string; nullptr gives an empty view. Implicit, so a
    // string literal can be passed wherever a StringView is expected.
    constexpr StringView(const char* text) : m_data(text), m_size(length_of(text)) {}

    constexpr StringView(const char* data, size_t size) : m_data(data), m_size(size) {}

    [[nodiscard]] constexpr const char* data() const { return m_data; }
    [[nodiscard]] constexpr size_t size() const { return m_size; }
    [[nodiscard]] constexpr bool empty() const { return m_size == 0; }
    [[nodiscard]] constexpr const char* begin() const { return m_data; }
    [[nodiscard]] constexpr const char* end() const { return m_data + m_size; }

    // Precondition: index < size(). Callers check it; nothing here does.
    [[nodiscard]] constexpr char operator[](size_t index) const { return m_data[index]; }

    // At most `count` characters from `pos`, clamped to the view: a `pos` past
    // the end gives an empty view at the end.
    [[nodiscard]] constexpr StringView substr(size_t pos, size_t count) const {
        if (pos > m_size) {
            pos = m_size;
        }
        if (count > m_size - pos) {
            count = m_size - pos;
        }
        return StringView{m_data + pos, count};
    }

    // Same characters; where the views point does not matter.
    friend constexpr bool operator==(StringView a, StringView b) {
        if (a.m_size != b.m_size) {
            return false;
        }
        for (size_t i = 0; i < a.m_size; ++i) {
            if (a.m_data[i] != b.m_data[i]) {
                return false;
            }
        }
        return true;
    }

private:
    static constexpr size_t length_of(const char* text) {
        size_t length = 0;
        if (text != nullptr) {
            while (text[length] != '\0') {
                ++length;
            }
        }
        return length;
    }

    const char* m_data = nullptr;
    size_t m_size = 0;
};

}  // namespace valk::lib
