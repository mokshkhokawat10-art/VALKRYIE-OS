#pragma once

// Stops the kernel when an invariant is broken. Every layer may include this
// header and core/assert.hpp (ARCHITECTURE.md §2).

#include "lib/source_location.hpp"
#include "lib/string_view.hpp"

namespace valk::arch {
struct RegisterState;
}

namespace valk::core {

// What a panic report says, apart from the registers.
struct PanicReport {
    lib::StringView m_message;    // the headline; may be empty for a failed assertion
    lib::StringView m_assertion;  // the condition of a failed VALK_ASSERT, else empty
    lib::SourceLocation m_where;  // where the kernel gave up; unknown for an exception
};

// Stops the kernel for good. In order: captures the registers at the call,
// disables interrupts, writes the report to every log sink, flushes them, ends
// a test run with the failure status through isa-debug-exit and halts the CPU
// with interrupts off. Without the debug-exit device, as in `make run`, the
// machine stays halted. The report:
//
//   PANIC: <message>                     (light red on the console)
//     at <file>:<line>, in <function>    (the call; `where` fills itself in)
//     <dump_registers(), 8 lines>
//     System halted.
//
// In the dump, RIP is the return address into the caller, and RSP and RBP are
// the caller's at the call. The other general registers hold their values when
// panic() starts, so the caller-saved ones mostly hold its arguments.
//
// Safe from kmain's first line: if the log has no sink yet, only the report is
// lost. A panic while the report is written (a sink that panics, say) prints
// one line, "PANIC: nested panic: <message>", without registers; a third one
// halts without output.
[[noreturn, gnu::cold]] void panic(lib::StringView message,
                                   lib::SourceLocation where = lib::SourceLocation::current());

// The same with registers the caller captured: the state that an exception
// handler's stub saved (ROADMAP 2.6), so that the dump shows the interrupted
// code. panic() and VALK_ASSERT end here, and the CPU halts in this function.
[[noreturn, gnu::cold]] void panic_with_registers(const PanicReport& report,
                                                  const arch::RegisterState& registers);

// A function the first panic calls, with interrupts off, before it writes the
// report: kmain's puts the console back on a screen that shows it once the
// desktop, whose thread will not run again, has taken the display (ROADMAP
// 6.3). It must not block or allocate. A panic inside it is a nested panic.
using PanicHook = void (*)();
void set_panic_hook(PanicHook hook);

}  // namespace valk::core
