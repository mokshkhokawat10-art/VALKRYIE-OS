#include "interrupts/irq.hpp"

#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "core/assert.hpp"
#include "interrupts/idt.hpp"
#include "interrupts/interrupt_frame.hpp"
#include "interrupts/vectors.hpp"
#include "irq_dispatch.hpp"
#include "pic.hpp"

namespace valk::irq {

namespace {

static_assert(kCascade == pic::kCascadeIrq, "the cascade line is the PIC's");

struct Line {
    Handler m_handler;
    void* m_context;
    Stats m_stats;
};

// One entry per IRQ. Changed only outside interrupt context and with interrupts
// off (InterruptGuard); read by dispatch(), which runs with interrupts off. One
// CPU: the dispatcher never sees an entry half written.
constinit Line lines[intr::kIrqCount] = {};
constinit bool initialized = false;

// IRQ handlers running: 0 or 1, since they run with interrupts off.
constinit uint32_t handler_depth = 0;

[[nodiscard]] Status check_line(uint8_t irq) {
    if (irq >= intr::kIrqCount) {
        return Status::kInvalidIrq;
    }
    if (irq == kCascade) {
        return Status::kReservedIrq;
    }
    return Status::kOk;
}

// The handler table changes only in normal kernel code, where an InterruptGuard
// is enough to keep the dispatcher out.
void check_not_in_handler() {
    VALK_ASSERT(handler_depth == 0, "irq: handler table changed in interrupt context");
}

}  // namespace

lib::StringView status_name(Status status) {
    switch (status) {
    case Status::kOk:
        return "ok";
    case Status::kInvalidIrq:
        return "no such IRQ";
    case Status::kReservedIrq:
        return "IRQ reserved for the PIC cascade";
    case Status::kInvalidHandler:
        return "null handler";
    case Status::kAlreadyRegistered:
        return "IRQ already has a handler";
    case Status::kNotRegistered:
        return "handler not registered";
    }
    return "unknown status";
}

void init() {
    VALK_ASSERT(!initialized, "irq: init() called twice");
    // Once remapped, a line that opens raises vectors 32-47: they need gates.
    VALK_ASSERT(idt::ready(), "irq: init() before idt::init()");
    VALK_ASSERT(!arch::interrupts_enabled(), "irq: init() with interrupts on");
    pic::init();
    initialized = true;
}

bool ready() {
    return initialized;
}

Status register_handler(uint8_t irq, Handler handler, void* context) {
    check_not_in_handler();
    if (const Status status = check_line(irq); status != Status::kOk) {
        return status;
    }
    if (handler == nullptr) {
        return Status::kInvalidHandler;
    }

    const arch::InterruptGuard guard;
    Line& line = lines[irq];
    if (line.m_handler != nullptr) {
        return Status::kAlreadyRegistered;
    }
    line.m_handler = handler;
    line.m_context = context;
    return Status::kOk;
}

Status unregister_handler(uint8_t irq, Handler handler) {
    check_not_in_handler();
    if (const Status status = check_line(irq); status != Status::kOk) {
        return status;
    }

    const arch::InterruptGuard guard;
    Line& line = lines[irq];
    if (handler == nullptr || line.m_handler != handler) {
        return Status::kNotRegistered;
    }
    // The line closes first. A request the PIC raised before arrives, if at
    // all, as a spurious IRQ7 or IRQ15; dispatch() copes with either.
    if (initialized) {
        pic::mask(irq);
    }
    line.m_handler = nullptr;
    line.m_context = nullptr;
    return Status::kOk;
}

Status unmask(uint8_t irq) {
    VALK_ASSERT(initialized, "irq: unmask() before init()");
    if (const Status status = check_line(irq); status != Status::kOk) {
        return status;
    }

    const arch::InterruptGuard guard;
    if (lines[irq].m_handler == nullptr) {
        return Status::kNotRegistered;
    }
    pic::unmask(irq);
    return Status::kOk;
}

Status mask(uint8_t irq) {
    VALK_ASSERT(initialized, "irq: mask() before init()");
    if (const Status status = check_line(irq); status != Status::kOk) {
        return status;
    }

    const arch::InterruptGuard guard;
    pic::mask(irq);
    return Status::kOk;
}

bool in_interrupt() {
    return handler_depth != 0;
}

uint32_t nesting() {
    return handler_depth;
}

void set_nesting(uint32_t depth) {
    VALK_ASSERT(!arch::interrupts_enabled(), "irq: set_nesting() with interrupts on");
    handler_depth = depth;
}

Stats stats(uint8_t irq) {
    VALK_ASSERT(irq < intr::kIrqCount, "irq: no such IRQ");
    const arch::InterruptGuard guard;
    return lines[irq].m_stats;
}

bool dispatch(const intr::InterruptFrame& frame) {
    const uint8_t irq = intr::vector_to_irq(frame.m_vector);
    // The master hands its cascade input's requests to the slave, which supplies
    // the vector: vector 34 comes only from an INT instruction.
    if (irq == kCascade) {
        return false;
    }
    Line& line = lines[irq];

    if (pic::is_spurious(irq)) {
        ++line.m_stats.m_spurious;
        pic::end_of_spurious_interrupt(irq);
        return true;
    }

    const Handler handler = line.m_handler;
    if (handler == nullptr) {
        // unmask() opens only lines with a handler, so the request was in
        // flight when its handler went, or the hardware misbehaves. The line
        // closes so that it cannot repeat; the count records it. No log line:
        // the log is not safe in interrupt context (core/log.hpp).
        pic::mask(irq);
        ++line.m_stats.m_unhandled;
        pic::end_of_interrupt(irq);
        return true;
    }

    // Acknowledged before the handler runs. The interrupt gate keeps interrupts
    // off until iretq, so the PIC can only latch the line's next request, not
    // deliver it. And a handler that does not return at once (the scheduler's
    // switch away from the timer IRQ, ROADMAP 5.7) does not leave its line, and
    // every line of lower priority, blocked at the PIC meanwhile.
    pic::end_of_interrupt(irq);
    ++line.m_stats.m_handled;
    ++handler_depth;
    handler(line.m_context);
    --handler_depth;
    return true;
}

}  // namespace valk::irq
