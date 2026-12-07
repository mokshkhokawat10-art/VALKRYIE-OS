#pragma once

// Stops the kernel when an invariant is broken (ARCHITECTURE.md §2). Minimal
// version from ROADMAP 1.5: the message goes to the log; the register dump and
// VALK_ASSERT arrive in ROADMAP 2.4.

#include "lib/string_view.hpp"

namespace valk::core {

// Disables interrupts, writes "PANIC: <message>" on a line of its own to the
// log, ends a test run with the failure status through isa-debug-exit, and halts
// the CPU for good. Without the debug-exit device, as in `make run`, the machine
// stays halted. Safe from kmain's first line: if the log is off, only the
// message is lost.
[[noreturn]] void panic(lib::StringView message);

}  // namespace valk::core
