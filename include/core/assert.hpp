#pragma once

// VALK_ASSERT: checks an invariant (CLAUDE.md rule 6, ARCHITECTURE.md §2).
//
//   VALK_ASSERT(index < count);
//   VALK_ASSERT(frame.is_free(), "pmm: frame freed twice");
//
// If the condition is false, the kernel panics with the condition's text, the
// optional message and the file, line and function of the check:
//
//   PANIC: pmm: frame freed twice        PANIC: assertion failed: index < count
//     assertion failed: frame.is_free()    at kernel/..., in ...
//     at kernel/..., in ...                ...
//
// Always on: kernel invariants are checked in every build. A check that holds
// costs the condition and one branch; the failure path is a cold, out-of-line
// call whose strings and location are constants. The condition is evaluated
// exactly once. Usable in constexpr functions: a check that fails during
// constant evaluation is a compile error, because the failure path is not
// constexpr. A condition with an unparenthesized comma needs parentheses.

#include "lib/source_location.hpp"
#include "lib/string_view.hpp"

namespace valk::core::detail {

// VALK_ASSERT's failure path: panic_with_registers() with the registers at the
// check. Defined in kernel/core/panic.cpp.
[[noreturn, gnu::cold]] void assertion_failed(lib::StringView condition,
                                              lib::SourceLocation where,
                                              lib::StringView message = {});

}  // namespace valk::core::detail

#define VALK_ASSERT(condition, ...)                                                              \
    do {                                                                                         \
        if (!(condition)) [[unlikely]] {                                                         \
            ::valk::core::detail::assertion_failed(                                              \
                #condition, ::valk::lib::SourceLocation::current() __VA_OPT__(, ) __VA_ARGS__);  \
        }                                                                                        \
    } while (false)
