#pragma once

// The PCI module's own interface between its files (kernel/pci/). Not for other
// modules: they use include/pci/.

#include <stdint.h>

#include "lib/fixed_string.hpp"

namespace valk::pci {

// Configuration accesses refused so far (config.cpp).
[[nodiscard]] uint64_t refused_access_count();

// A size in bytes as text with a binary unit: "16 MiB", "4 KiB", "32 B"
// (enumerate.cpp). Exact multiples only take the larger unit.
void append_size(lib::FixedString<96>& out, uint64_t bytes);

}  // namespace valk::pci
