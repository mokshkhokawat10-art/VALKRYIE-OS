#pragma once

// A view of a contiguous array of T: a pointer and an element count, owning
// nothing. The bounds-carrying replacement for separate (T*, size_t) arguments
// (CLAUDE.md rule 6). Span<const T> is the read-only view.

#include <stddef.h>

namespace valk::lib {

template <typename T>
class Span {
public:
    constexpr Span() = default;

    constexpr Span(T* data, size_t size) : m_data(data), m_size(size) {}

    // A whole array, whose size is part of its type. Implicit, so an array can be
    // passed wherever a Span is expected.
    template <size_t N>
    constexpr Span(T (&array)[N]) : m_data(array), m_size(N) {}

    [[nodiscard]] constexpr T* data() const { return m_data; }
    [[nodiscard]] constexpr size_t size() const { return m_size; }
    [[nodiscard]] constexpr bool empty() const { return m_size == 0; }
    [[nodiscard]] constexpr T* begin() const { return m_data; }
    [[nodiscard]] constexpr T* end() const { return m_data + m_size; }

    // Precondition: index < size(). Callers check it; nothing here does.
    [[nodiscard]] constexpr T& operator[](size_t index) const { return m_data[index]; }

    // At most `count` elements from `offset`, clamped to the span: an `offset`
    // past the end gives an empty span at the end.
    [[nodiscard]] constexpr Span subspan(size_t offset, size_t count) const {
        if (offset > m_size) {
            offset = m_size;
        }
        if (count > m_size - offset) {
            count = m_size - offset;
        }
        return Span{m_data + offset, count};
    }

private:
    T* m_data = nullptr;
    size_t m_size = 0;
};

}  // namespace valk::lib
