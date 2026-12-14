#pragma once

// ramfs (ROADMAP 5.5, ARCHITECTURE.md §8): files and directories kept in the
// kernel heap. Directories hold their entries in a list sorted by name; files
// keep their bytes in one heap block that grows by doubling. Since ROADMAP 9.4
// remove() unlinks an entry; the node is never freed, so a pointer to it
// stays valid.

#include <stdint.h>

#include "fs/node.hpp"

namespace valk::fs::ramfs {

// A new, empty root directory; nullptr when the heap is exhausted.
[[nodiscard]] Node* create_root();

struct Stats {
    uint64_t m_files = 0;
    uint64_t m_directories = 0;  // the roots included
    uint64_t m_bytes = 0;        // file contents
};

[[nodiscard]] Stats stats();

}  // namespace valk::fs::ramfs
