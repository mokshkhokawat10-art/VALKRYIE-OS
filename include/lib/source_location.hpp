#pragma once

// A place in the source: file, line and function. The freestanding counterpart
// of std::source_location, whose header the kernel cannot include (CLAUDE.md).
// A parameter declared `SourceLocation where = SourceLocation::current()`
// receives the location of its caller: GCC evaluates the __builtin_FILE,
// __builtin_LINE and __builtin_FUNCTION in current()'s default arguments where
// the outer call is written. panic() and VALK_ASSERT use it (ROADMAP 2.4).

#include <stdint.h>

#include "lib/string_view.hpp"

namespace valk::lib {

class SourceLocation {
public:
    // An unknown location: empty file and function, line 0.
    constexpr SourceLocation() = default;

    // The location of the call; see above for its use as a default argument.
    // __builtin_FUNCTION gives the function's name without its scope or
    // parameters, as __func__ does.
    [[nodiscard]] static consteval SourceLocation current(const char* file = __builtin_FILE(),
                                                          int line = __builtin_LINE(),
                                                          const char* function = __builtin_FUNCTION()) {
        return SourceLocation{file, line < 0 ? 0u : static_cast<uint32_t>(line), function};
    }

    // The path as the compiler was given it, relative to the repository root
    // in a kernel build (kernel/core/kmain.cpp).
    [[nodiscard]] constexpr StringView file() const { return m_file; }
    [[nodiscard]] constexpr uint32_t line() const { return m_line; }
    [[nodiscard]] constexpr StringView function() const { return m_function; }

    [[nodiscard]] constexpr bool known() const { return !file().empty(); }

private:
    constexpr SourceLocation(const char* file, uint32_t line, const char* function)
        : m_file(file), m_function(function), m_line(line) {}

    const char* m_file = "";
    const char* m_function = "";
    uint32_t m_line = 0;
};

}  // namespace valk::lib
