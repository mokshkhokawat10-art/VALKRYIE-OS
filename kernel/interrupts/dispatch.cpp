// The central interrupt dispatcher (ARCHITECTURE.md §5): every entry stub in
// isr_stubs.asm calls interrupt_dispatch() with the frame it built. Vectors
// 0-31 are CPU exceptions, 32-47 the PICs' IRQs; the two paths share nothing
// but the stubs.

#include "core/log.hpp"
#include "core/panic.hpp"
#include "exceptions.hpp"
#include "interrupts/interrupt_frame.hpp"
#include "interrupts/irq.hpp"
#include "interrupts/vectors.hpp"
#include "irq_dispatch.hpp"
#include "isr_stubs.hpp"

namespace valk::intr {

namespace {

// A vector that no source of the kernel raises: 48-255 (nothing executes INT;
// system calls are P2), the cascade's vector 34, or 32-47 before irq::init()
// has remapped the PICs (until then the BIOS mapping holds, 8-15 and
// 0x70-0x77, and interrupts are off). Each is a bug.
[[noreturn]] void handle_unexpected_interrupt(const InterruptFrame& frame) {
    const arch::RegisterState registers = to_register_state(frame);
    log::error("cpu: unexpected interrupt, vector %u", frame.m_vector);
    core::panic_with_registers(core::PanicReport{"unexpected interrupt", {}, {}}, registers);
}

}  // namespace

}  // namespace valk::intr

extern "C" void interrupt_dispatch(valk::intr::InterruptFrame* frame) {
    using namespace valk;
    const uint64_t vector = frame->m_vector;
    if (vector < intr::kExceptionCount) {
        intr::handle_exception(*frame);
    }
    if (intr::is_irq_vector(vector) && irq::ready() && irq::dispatch(*frame)) {
        return;
    }
    intr::handle_unexpected_interrupt(*frame);
}
