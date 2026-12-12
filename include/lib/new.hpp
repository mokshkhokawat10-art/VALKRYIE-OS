#pragma once

// Placement new, which <new> would declare (CLAUDE.md: no hosted headers).
// Constructs an object in storage the caller owns, such as a kmalloc() block
// (memory/heap.hpp).

#include <stddef.h>

[[nodiscard]] inline void* operator new(size_t, void* where) noexcept {
    return where;
}

[[nodiscard]] inline void* operator new[](size_t, void* where) noexcept {
    return where;
}
