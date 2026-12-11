#pragma once

// The IRQ module's entry from the interrupt dispatcher. Module-private:
// dispatch.cpp calls it.

#include "interrupts/interrupt_frame.hpp"

namespace valk::irq {

// Handles the IRQ in `frame`: a spurious IRQ7 or IRQ15 is counted and
// acknowledged as such; a line without a handler is masked, counted and
// acknowledged; any other IRQ is acknowledged at the PIC and given to its
// handler. Returns false, having done nothing, for the cascade's vector 34,
// which the PICs never raise: the caller reports it as an unexpected interrupt.
// Precondition: ready() and intr::is_irq_vector(frame.m_vector).
[[nodiscard]] bool dispatch(const intr::InterruptFrame& frame);

}  // namespace valk::irq
