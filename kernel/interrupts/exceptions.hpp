#pragma once

// CPU exception reports (vectors 0-31). Module-private: dispatch.cpp calls them.

#include <stdint.h>

#include "interrupts/interrupt_frame.hpp"
#include "lib/string_view.hpp"

namespace valk::intr {

// "#PF page fault"; for a reserved vector "reserved exception 22". Empty for a
// vector of 32 or more.
[[nodiscard]] lib::StringView exception_name(uint64_t vector);

// Reports the exception in `frame` and stops the kernel through
// core::panic_with_registers() with the interrupted code's registers. Before
// the panic report, one log line gives the vector, the name and the error code
// (for the exceptions that have one). #DF takes a path of its own. An exception
// raised while an earlier one is being reported goes straight to the panic,
// without that line. Precondition: frame.m_vector < kExceptionCount.
[[noreturn]] void handle_exception(const InterruptFrame& frame);

}  // namespace valk::intr
