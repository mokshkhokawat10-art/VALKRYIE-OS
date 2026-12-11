// C++ ABI support that GCC may reference from freestanding code (CLAUDE.md).

#include "core/panic.hpp"

extern "C" {

// The vtable slot of a pure virtual function (log::Sink, ROADMAP 2.1). Reached
// only through a call during the construction or destruction of an abstract
// base, which is a bug.
[[noreturn]] void __cxa_pure_virtual();

void __cxa_pure_virtual() {
    valk::core::panic("pure virtual function called");
}

}  // extern "C"
