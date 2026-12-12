#include "core/panic.hpp"

#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/registers.hpp"
#include "core/assert.hpp"
#include "core/log.hpp"
#include "core/register_dump.hpp"
#include "drivers/qemu_debug_exit.hpp"

namespace valk::core {

namespace {

using log::Level;

// How many times panic_with_registers() has been entered. It disables
// interrupts first and there is one CPU, so a plain counter is enough.
constinit uint32_t panic_depth = 0;

constinit PanicHook panic_hook = nullptr;

// Captures the registers for a report about the call to the function this is
// inlined into, then disables interrupts. RFLAGS is read before the cli, so it
// shows whether interrupts were on. RIP, RSP and RBP are then replaced by the
// caller's, through the frame pointer: the kernel is built with
// -fno-omit-frame-pointer, so RBP points at the caller's saved RBP, with the
// return address above it and the caller's stack above that.
[[gnu::always_inline]] inline void capture_call_site(arch::RegisterState& registers) {
    arch::capture_registers(registers);
    arch::disable_interrupts();
    const auto* const frame = static_cast<const uintptr_t*>(__builtin_frame_address(0));
    registers.m_rbp = frame[0];
    registers.m_rip = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    registers.m_rsp = reinterpret_cast<uintptr_t>(frame + 2);
}

// The text after "PANIC: ". A failed assertion without a message is named by
// its condition.
void write_headline(const PanicReport& report) {
    if (!report.m_message.empty()) {
        log::write(Level::kError, report.m_message);
    } else if (!report.m_assertion.empty()) {
        log::write(Level::kError, "assertion failed: ");
        log::write(Level::kError, report.m_assertion);
    } else {
        log::write(Level::kError, "no message");
    }
}

void write_report(const PanicReport& report, const arch::RegisterState& registers) {
    log::ensure_line_start();
    log::write(Level::kError, "PANIC: ");
    write_headline(report);
    log::write("\n");

    // With a message, the headline does not name the condition.
    if (!report.m_message.empty() && !report.m_assertion.empty()) {
        log::print("  assertion failed: %s\n", report.m_assertion);
    }
    const lib::SourceLocation& where = report.m_where;
    if (where.known()) {
        if (where.function().empty()) {
            log::print("  at %s:%u\n", where.file(), where.line());
        } else {
            log::print("  at %s:%u, in %s\n", where.file(), where.line(), where.function());
        }
    }
    dump_registers(registers);
    log::write("  System halted.\n");
}

}  // namespace

void panic(lib::StringView message, lib::SourceLocation where) {
    arch::RegisterState registers;
    capture_call_site(registers);
    panic_with_registers(PanicReport{message, {}, where}, registers);
}

void panic_with_registers(const PanicReport& report, const arch::RegisterState& registers) {
    // Interrupts off before anything else, so nothing runs between the broken
    // invariant and the halt. panic() and VALK_ASSERT have done it already; an
    // exception handler runs with interrupts off through its interrupt gate.
    arch::disable_interrupts();
    ++panic_depth;

    if (panic_depth == 1) {
        if (panic_hook != nullptr) {
            panic_hook();
        }
        write_report(report, registers);
        log::flush();
    } else if (panic_depth == 2) {
        // A panic while the first report was written: the log or one of its
        // sinks may be what broke, so one line and no register dump.
        log::ensure_line_start();
        log::write(Level::kError, "PANIC: nested panic: ");
        write_headline(report);
        log::write("\n");
        log::flush();
    }
    // Deeper, the nested line failed too: stop without output.

    drivers::qemu_debug_exit(drivers::DebugExitCode::kFailure);
    // cli; hlt in a loop: an NMI resumes after hlt and finds the next one.
    arch::halt_forever();
}

void set_panic_hook(PanicHook hook) {
    const arch::InterruptGuard guard;
    panic_hook = hook;
}

namespace detail {

void assertion_failed(lib::StringView condition, lib::SourceLocation where,
                      lib::StringView message) {
    arch::RegisterState registers;
    capture_call_site(registers);
    panic_with_registers(PanicReport{message, condition, where}, registers);
}

}  // namespace detail

}  // namespace valk::core
