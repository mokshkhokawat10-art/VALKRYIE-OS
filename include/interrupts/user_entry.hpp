#pragma once

// The kernel's entries from ring 3 (ROADMAP 8.4, ARCHITECTURE.md §5 and §9).
// Ring 3 reaches the kernel only through the entry stubs, in three ways: a
// hardware interrupt, which the IRQ path handles as in ring 0; an exception of
// the program's own (is_program_fault()); and INT kSystemCall. The dispatcher
// (kernel/interrupts/dispatch.cpp) hands the last two to the handlers set
// here, which the ring-3 module (process/user_mode.hpp) provides. Without a
// handler, or for an exception that is not the program's, the kernel panics as
// it does for ring 0.
//
// Both handlers run on the current thread's kernel stack, in that thread, with
// interrupts off and irq::in_interrupt() false: the event is the thread's own,
// not an interrupt of something else.

#include <stdint.h>

#include "interrupts/interrupt_frame.hpp"

namespace valk::intr {

// An exception of a ring-3 program. `fault_address` is CR2 for #PF, read before
// anything else could fault, and 0 for the others. It must not return: it ends
// the program's process.
using UserExceptionHandler = void (*)(InterruptFrame& frame, uint64_t fault_address);

// A system call. It may change the frame (the result in RAX) and returns to
// ring 3 through it, or ends the calling thread.
using SystemCallHandler = void (*)(InterruptFrame& frame);

// Set once, before the first ring-3 thread runs.
void set_user_exception_handler(UserExceptionHandler handler);
void set_system_call_handler(SystemCallHandler handler);

}  // namespace valk::intr
