// The central interrupt dispatcher (ARCHITECTURE.md §5): every entry stub in
// isr_stubs.asm calls interrupt_dispatch() with the frame it built. Vectors
// 0-31 are CPU exceptions, 32-47 the PICs' IRQs; the two paths share nothing
// but the stubs.

#include "arch/x86/cpu.hpp"
#include "core/log.hpp"
#include "core/panic.hpp"
#include "exceptions.hpp"
#include "interrupts/apic.hpp"
#include "interrupts/interrupt_frame.hpp"
#include "interrupts/msi.hpp"
#include "interrupts/irq.hpp"
#include "interrupts/user_entry.hpp"
#include "interrupts/vectors.hpp"
#include "irq_dispatch.hpp"
#include "isr_stubs.hpp"

namespace valk::intr {

namespace {

// The handlers of the entries from ring 3 (interrupts/user_entry.hpp).
constinit UserExceptionHandler user_exception_handler = nullptr;
constinit SystemCallHandler system_call_handler = nullptr;

// A vector that no source of the kernel raises: 48-255 but the system-call
// gate (nothing in the kernel executes INT) and, with the local APIC on, the
// MSI vectors and the spurious vector (ROADMAP 10.4), INT kSystemCall from ring 0, the
// cascade's vector 34, or 32-47 before irq::init() has remapped the PICs
// (until then the BIOS mapping holds, 8-15 and 0x70-0x77, and interrupts are
// off). Each is a bug: ring 3 can raise no vector but the system call's.
[[noreturn]] void handle_unexpected_interrupt(const InterruptFrame& frame) {
    const arch::RegisterState registers = to_register_state(frame);
    log::error("cpu: unexpected interrupt, vector %u", frame.m_vector);
    core::panic_with_registers(core::PanicReport{"unexpected interrupt", {}, {}}, registers);
}

}  // namespace

void set_user_exception_handler(UserExceptionHandler handler) {
    user_exception_handler = handler;
}

void set_system_call_handler(SystemCallHandler handler) {
    system_call_handler = handler;
}

}  // namespace valk::intr

extern "C" void interrupt_dispatch(valk::intr::InterruptFrame* frame) {
    using namespace valk;
    const uint64_t vector = frame->m_vector;
    if (vector < intr::kExceptionCount) {
        // A ring-3 program's own fault ends its process (ROADMAP 8.4); every
        // other exception, and every one in ring 0, keeps the panic report.
        if (intr::from_user(*frame) && intr::is_program_fault(vector) &&
            intr::user_exception_handler != nullptr) {
            const uint64_t fault_address = vector == intr::kPageFault ? arch::read_cr2() : 0;
            intr::user_exception_handler(*frame, fault_address);
            core::panic("intr: the user exception handler returned");
        }
        intr::handle_exception(*frame);
    }
    if (vector == intr::kSystemCall && intr::from_user(*frame) &&
        intr::system_call_handler != nullptr) {
        intr::system_call_handler(*frame);
        return;
    }
    if (intr::is_irq_vector(vector) && irq::ready() && irq::dispatch(*frame)) {
        return;
    }
    // Message-signalled interrupts and the local APIC's spurious vector, once
    // the local APIC is on (ROADMAP 10.4). A spurious interrupt is not
    // acknowledged (Intel SDM Vol. 3, 11.9).
    if (msi::is_msi_vector(vector) && msi::dispatch(*frame)) {
        return;
    }
    if (vector == apic::kSpuriousVector && apic::ready()) {
        apic::count_spurious();
        return;
    }
    intr::handle_unexpected_interrupt(*frame);
}
