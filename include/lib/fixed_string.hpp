#pragma once

// A string of at most N characters in place, filled by appending or by the
// compile-time-checked formatter (lib/format.hpp). Longer text is cut at N.
// Header-only and allocation-free, so kernel code and system services
// (userspace/) can both use it, for labels such as a clock or a status line.

#include <stddef.h>

#include "lib/format.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"

namespace valk::lib {

template <size_t N>
class FixedString {
public:
    static_assert(N > 0);

    constexpr FixedString() = default;

    [[nodiscard]] constexpr StringView view() const { return StringView{m_data, m_size}; }
    [[nodiscard]] constexpr size_t size() const { return m_size; }
    [[nodiscard]] constexpr bool empty() const { return m_size == 0; }

    constexpr void clear() { m_size = 0; }

    constexpr void append(StringView text) {
        for (const char c : text) {
            if (m_size == N) {
                return;
            }
            m_data[m_size++] = c;
        }
    }

    // The formatter's output: format_to() calls it with each piece.
    constexpr void operator()(StringView text) { append(text); }

    // Appends formatted text.
    template <typename... Args>
    constexpr void append_format(FormatString<Args...> fmt, const Args&... args) {
        if constexpr (sizeof...(Args) == 0) {
            format_to(*this, fmt.view(), {});
        } else {
            const FormatArg packed[] = {make_format_arg(args)...};
            format_to(*this, fmt.view(), Span<const FormatArg>{packed});
        }
    }

    // Replaces the contents with formatted text.
    template <typename... Args>
    constexpr void format(FormatString<Args...> fmt, const Args&... args) {
        clear();
        append_format(fmt, args...);
    }

    friend constexpr bool operator==(const FixedString& a, const FixedString& b) {
        return a.view() == b.view();
    }

private:
    char m_data[N] = {};
    size_t m_size = 0;
};

}  // namespace valk::lib
