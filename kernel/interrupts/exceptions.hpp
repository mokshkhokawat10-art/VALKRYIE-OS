#pragma once

// CPU exception reports (vectors 0-31). Module-private: dispatch.cpp calls them.

#include <stdint.h>

#include "interrupts/interrupt_frame.hpp"

namespace valk::intr {

// Reports the exception in `frame` and stops the kernel through
// core::panic_with_registers() with the interrupted code's registers (ROADMAP
// 4.3). Before the panic report, log lines give the vector, name, class and
// error code, where it happened, the decoded error code (a selector for #TS,
// #NP, #SS and #GP; CR2, the access and the page-table walk for #PF), a stack
// overflow into the guard page, and the code bytes at RIP. #DF takes a path of
// its own on the IST1 stack (4.4). An exception raised while an earlier one is
// being reported goes straight to the panic, without those lines.
// Precondition: frame.m_vector < kExceptionCount. A ring-3 program's own fault
// does not come here: the dispatcher ends its process (ROADMAP 8.4).
[[noreturn]] void handle_exception(const InterruptFrame& frame);

}  // namespace valk::intr
