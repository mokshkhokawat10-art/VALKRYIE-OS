#pragma once

// A program's arguments (ROADMAP 9.7.2, ARCHITECTURE.md §9). Whoever starts a
// program gives it a list of strings (ulib::spawn(), the shell's command line);
// the kernel copies them to the top of the new program's own stack.
//
//     for (int i = 1; i < ulib::argc(); ++i) {
//         ulib::println("%s", ulib::arg(i));
//     }
//
// main() itself takes none. ELF programs (userspace/programs/) only: a flat
// application that calls argc() or arg() does not link.

#include <stdint.h>

#include "lib/parse.hpp"
#include "lib/string_view.hpp"

namespace valk::ulib {

// The number of arguments, the program's own path included: 1 or more.
[[nodiscard]] int argc();

// Argument `index`, NUL-terminated: arg(0) is the path the program was started
// from, arg(1) its first argument. nullptr outside 0 to argc() - 1.
[[nodiscard]] const char* arg(int index);

// parse_unsigned(text, out): a decimal number. False, `out` unchanged, if
// `text` is empty, has any other character, or does not fit 64 bits.
using lib::parse_unsigned;

}  // namespace valk::ulib
