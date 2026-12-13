// The system-call layer's connection to ring 3 (ROADMAP 8.5A): the handler
// that both entries reach through interrupt_dispatch(), and init().

#include "syscall/syscall.hpp"

#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "interrupts/interrupt_frame.hpp"
#include "interrupts/syscall_entry.hpp"
#include "interrupts/user_entry.hpp"

namespace valk::syscall {

namespace {

constinit bool initialized = false;

// Changed with interrupts off only (one CPU).
constinit Stats counters{};

void count_result(int64_t result) {
    if (result == kErrorNoSuchCall) {
        ++counters.m_no_such_call;
    } else if (result == kErrorBadAddress) {
        ++counters.m_bad_address;
    } else if (result < 0) {
        ++counters.m_other_errors;
    }
}

// The system-call handler (intr::SystemCallHandler), for INT 0x80 and SYSCALL
// alike: both stubs built the frame with vector intr::kSystemCall and the
// caller's registers. It runs on the calling thread's kernel stack. Only the
// frame's RAX changes; after SYSCALL the return path also sets RCX and R11.
void on_system_call(intr::InterruptFrame& frame) {
    ++counters.m_calls;  // the stubs enter with interrupts off
    Request request;
    request.m_number = frame.m_rax;
    request.m_args[0] = frame.m_rdi;
    request.m_args[1] = frame.m_rsi;
    request.m_args[2] = frame.m_rdx;
    request.m_args[3] = frame.m_r10;
    request.m_args[4] = frame.m_r8;
    request.m_args[5] = frame.m_r9;
    // Like any kernel code of the thread: interrupts on, so the call may block
    // and the timer may preempt it.
    arch::enable_interrupts();
    const int64_t result = dispatch(request);
    arch::disable_interrupts();  // as the stub entered: its return pops the frame
    count_result(result);
    frame.m_rax = static_cast<uint64_t>(result);
}

}  // namespace

void init() {
    VALK_ASSERT(!initialized, "syscall: init() called twice");
    VALK_ASSERT(!arch::interrupts_enabled(), "syscall: init() with interrupts on");
    // The handler first: SYSCALL leads to it as soon as EFER.SCE is set.
    intr::set_system_call_handler(&on_system_call);
    // Without SYSCALL in the CPU, INT 0x80 stays the only entry.
    static_cast<void>(intr::enable_syscall_instruction());
    initialized = true;
}

bool ready() {
    return initialized;
}

Stats stats() {
    const arch::InterruptGuard guard;
    Stats copy = counters;
    copy.m_syscall_entries = intr::syscall_instruction_entries();
    return copy;
}

}  // namespace valk::syscall
