// The central interrupt dispatcher (ARCHITECTURE.md §5): every entry stub in
// isr_stubs.asm calls interrupt_dispatch() with the frame it built.

#include "core/log.hpp"
#include "core/panic.hpp"
#include "exceptions.hpp"
#include "interrupts/interrupt_frame.hpp"
#include "interrupts/vectors.hpp"
#include "isr_stubs.hpp"

namespace valk::intr {

namespace {

// A vector of 32 or more. Nothing raises one yet: interrupts stay off, the PIC
// is not set up and nothing executes INT. Until ROADMAP 2.7 routes the PIC's
// IRQs here, one is a bug.
[[noreturn]] void handle_unexpected_interrupt(const InterruptFrame& frame) {
    const arch::RegisterState registers = to_register_state(frame);
    log::error("cpu: unexpected interrupt, vector %u", frame.m_vector);
    core::panic_with_registers(core::PanicReport{"unexpected interrupt", {}, {}}, registers);
}

}  // namespace

}  // namespace valk::intr

extern "C" void interrupt_dispatch(valk::intr::InterruptFrame* frame) {
    using namespace valk::intr;
    if (frame->m_vector < kExceptionCount) {
        handle_exception(*frame);
    }
    handle_unexpected_interrupt(*frame);
}
