#pragma once

// The x86_64 register state, for reports: panic() (ROADMAP 2.4) and the CPU
// exception handlers (ROADMAP 2.6). x86_64 only, unlike the rest of
// include/arch/x86/: the 32-bit register file has no R8-R15. `make check-i686`
// still compiles this header, which checks its syntax only (ARCHITECTURE.md §12).

#include <stdint.h>

#include "arch/x86/cpu.hpp"

namespace valk::arch {

// A record for a report, not a hardware layout. An exception handler fills it
// from the frame its stub saved.
struct RegisterState {
    uint64_t m_rax;
    uint64_t m_rbx;
    uint64_t m_rcx;
    uint64_t m_rdx;
    uint64_t m_rsi;
    uint64_t m_rdi;
    uint64_t m_rbp;
    uint64_t m_rsp;
    uint64_t m_r8;
    uint64_t m_r9;
    uint64_t m_r10;
    uint64_t m_r11;
    uint64_t m_r12;
    uint64_t m_r13;
    uint64_t m_r14;
    uint64_t m_r15;
    uint64_t m_rip;
    uint64_t m_rflags;
    uint64_t m_cr0;
    uint64_t m_cr2;
    uint64_t m_cr3;
    uint64_t m_cr4;
    uint16_t m_cs;
    uint16_t m_ss;
    uint16_t m_ds;
    uint16_t m_es;
    uint16_t m_fs;
    uint16_t m_gs;
};

// Fills every field of `state` with the registers where it runs. Always
// inlined, so they are the registers of the function that calls it: RIP is the
// address right after the capture's lea, RSP and RBP that function's. The
// general registers are stored first, each straight to memory, so the asm needs
// no register of its own and none changes before it is read. RFLAGS is read
// next; its arithmetic flags are whatever the calling function's code left.
[[gnu::always_inline]] inline void capture_registers(RegisterState& state) {
    asm volatile("mov %%rax, %0\n\t"
                 "mov %%rbx, %1\n\t"
                 "mov %%rcx, %2\n\t"
                 "mov %%rdx, %3\n\t"
                 "mov %%rsi, %4\n\t"
                 "mov %%rdi, %5\n\t"
                 "mov %%rbp, %6\n\t"
                 "mov %%rsp, %7\n\t"
                 "mov %%r8, %8\n\t"
                 "mov %%r9, %9\n\t"
                 "mov %%r10, %10\n\t"
                 "mov %%r11, %11\n\t"
                 "mov %%r12, %12\n\t"
                 "mov %%r13, %13\n\t"
                 "mov %%r14, %14\n\t"
                 "mov %%r15, %15"
                 : "=m"(state.m_rax), "=m"(state.m_rbx), "=m"(state.m_rcx), "=m"(state.m_rdx),
                   "=m"(state.m_rsi), "=m"(state.m_rdi), "=m"(state.m_rbp), "=m"(state.m_rsp),
                   "=m"(state.m_r8), "=m"(state.m_r9), "=m"(state.m_r10), "=m"(state.m_r11),
                   "=m"(state.m_r12), "=m"(state.m_r13), "=m"(state.m_r14), "=m"(state.m_r15));
    state.m_rflags = read_rflags();
    asm volatile("lea 0(%%rip), %0" : "=r"(state.m_rip));
    state.m_cr0 = read_cr0();
    state.m_cr2 = read_cr2();
    state.m_cr3 = read_cr3();
    state.m_cr4 = read_cr4();
    asm volatile("movw %%cs, %0\n\t"
                 "movw %%ss, %1\n\t"
                 "movw %%ds, %2\n\t"
                 "movw %%es, %3\n\t"
                 "movw %%fs, %4\n\t"
                 "movw %%gs, %5"
                 : "=m"(state.m_cs), "=m"(state.m_ss), "=m"(state.m_ds), "=m"(state.m_es),
                   "=m"(state.m_fs), "=m"(state.m_gs));
}

}  // namespace valk::arch
