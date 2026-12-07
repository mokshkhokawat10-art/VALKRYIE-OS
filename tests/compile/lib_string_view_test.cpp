// Compile-time tests for include/lib/string_view.hpp (ROADMAP 1.5). Compiled,
// never linked or run, with the i686 and the x86_64 flags (make check-i686,
// make check-x86_64).

#include <stddef.h>

#include "lib/string_view.hpp"

namespace {

using valk::lib::StringView;

constexpr size_t size_of(StringView text) {
    return text.size();
}

constexpr size_t count_chars(StringView text) {
    size_t count = 0;
    for ([[maybe_unused]] const char c : text) {
        ++count;
    }
    return count;
}

// Empty views.
static_assert(StringView{}.empty() && StringView{}.size() == 0 && StringView{}.data() == nullptr);
static_assert(StringView{nullptr}.empty() && StringView{nullptr}.data() == nullptr);
static_assert(StringView{""}.empty() && StringView{""}.data() != nullptr);
static_assert(StringView{}.begin() == StringView{}.end());

// Length of a NUL-terminated string: up to the first NUL.
static_assert(StringView{"PANIC: "}.size() == 7);
static_assert(StringView{"a\0b"}.size() == 1);
static_assert(size_of("abc") == 3);  // implicit conversion from a literal

// Explicit length: the NUL is not looked for.
static_assert(StringView{"abc", 2}.size() == 2);
static_assert(StringView{"a\0b", 3}.size() == 3);

// Iteration covers exactly size() characters.
static_assert(count_chars("hello") == 5 && count_chars({}) == 0);
static_assert(count_chars(StringView{"hello", 2}) == 2);

// Equality compares characters, not pointers.
static_assert(StringView{"abc"} == StringView{"abc"});
static_assert(StringView{"abc", 2} == "ab");
static_assert(StringView{"abc"} != StringView{"abd"});
static_assert(StringView{"abc"} != StringView{"ab"});
static_assert(StringView{"ab"} != StringView{"abc"});
static_assert(StringView{} == StringView{""});
static_assert(StringView{"a\0b", 3} != StringView{"a\0c", 3});

}  // namespace
