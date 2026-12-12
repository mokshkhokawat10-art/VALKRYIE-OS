#pragma once

// The stack frame of an interrupt or exception, as the entry stubs in
// kernel/interrupts/isr_stubs.asm leave it (ARCHITECTURE.md §5). x86_64 only,
// like arch/x86/registers.hpp (ARCHITECTURE.md §12).

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/registers.hpp"

namespace valk::intr {

// Lowest address first. The CPU pushes the last five fields (and, for some
// exceptions, the error code), the vector's stub pushes the error code where the
// CPU pushes none and the vector, and the common stub pushes the general
// registers, RAX first.
struct InterruptFrame {
    uint64_t m_r15;
    uint64_t m_r14;
    uint64_t m_r13;
    uint64_t m_r12;
    uint64_t m_r11;
    uint64_t m_r10;
    uint64_t m_r9;
    uint64_t m_r8;
    uint64_t m_rbp;
    uint64_t m_rdi;
    uint64_t m_rsi;
    uint64_t m_rdx;
    uint64_t m_rcx;
    uint64_t m_rbx;
    uint64_t m_rax;
    uint64_t m_vector;
    uint64_t m_error_code;  // the CPU's, or 0
    uint64_t m_rip;         // the faulting instruction for a fault, the next one for a trap
    uint64_t m_cs;
    uint64_t m_rflags;
    uint64_t m_rsp;         // the interrupted code's stack pointer
    uint64_t m_ss;
};

// The stubs push exactly these 22 quadwords, in this order.
static_assert(sizeof(InterruptFrame) == 22 * 8, "InterruptFrame layout");
static_assert(offsetof(InterruptFrame, m_vector) == 15 * 8, "InterruptFrame layout");
static_assert(offsetof(InterruptFrame, m_rip) == 17 * 8, "InterruptFrame layout");
// In 64-bit mode the CPU aligns RSP to 16 bytes before it pushes its part, so a
// frame whose size is a multiple of 16 leaves RSP aligned for the call into C++.
static_assert(sizeof(InterruptFrame) % 16 == 0, "the frame keeps RSP 16-byte aligned");

// Whether the interrupted code ran in ring 3 (ROADMAP 8.4). The privilege level
// the code ran at is the RPL of its CS, which the CPU saved. From ring 3 the CPU
// switched to the TSS's RSP0, the current thread's kernel stack, and saved the
// user RSP and SS in the frame; from ring 0 it stayed on the current stack.
[[nodiscard]] constexpr bool from_user(const InterruptFrame& frame) {
    return (frame.m_cs & 3) == 3;
}

// The interrupted code's registers, for a report (core/panic.hpp): the frame's
// general registers, RIP, CS, RFLAGS, RSP and SS. The control registers and DS,
// ES, FS and GS are read now: an interrupt in 64-bit mode does not change them,
// and CR2 still holds a page fault's address if nothing has faulted since.
[[nodiscard]] inline arch::RegisterState to_register_state(const InterruptFrame& frame) {
    arch::RegisterState state;
    arch::capture_registers(state);
    state.m_rax = frame.m_rax;
    state.m_rbx = frame.m_rbx;
    state.m_rcx = frame.m_rcx;
    state.m_rdx = frame.m_rdx;
    state.m_rsi = frame.m_rsi;
    state.m_rdi = frame.m_rdi;
    state.m_rbp = frame.m_rbp;
    state.m_rsp = frame.m_rsp;
    state.m_r8 = frame.m_r8;
    state.m_r9 = frame.m_r9;
    state.m_r10 = frame.m_r10;
    state.m_r11 = frame.m_r11;
    state.m_r12 = frame.m_r12;
    state.m_r13 = frame.m_r13;
    state.m_r14 = frame.m_r14;
    state.m_r15 = frame.m_r15;
    state.m_rip = frame.m_rip;
    state.m_rflags = frame.m_rflags;
    state.m_cs = static_cast<uint16_t>(frame.m_cs);
    state.m_ss = static_cast<uint16_t>(frame.m_ss);
    return state;
}

}  // namespace valk::intr
