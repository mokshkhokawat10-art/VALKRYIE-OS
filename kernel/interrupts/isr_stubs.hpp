#pragma once

// The interface between kernel/interrupts/isr_stubs.asm and C++.

#include <stdint.h>

#include "interrupts/interrupt_frame.hpp"
#include "interrupts/vectors.hpp"

extern "C" {

// The entry stubs' addresses, by vector (isr_stubs.asm).
extern const uintptr_t isr_stub_table[valk::intr::kVectorCount];

// Called by every stub with interrupts off and the frame it built (dispatch.cpp).
// When it returns, the stub restores the registers from the frame and returns
// from the interrupt.
void interrupt_dispatch(valk::intr::InterruptFrame* frame);

}  // extern "C"
