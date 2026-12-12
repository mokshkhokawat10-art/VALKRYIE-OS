#pragma once

// The user-mode execution context (ROADMAP 8.4, ARCHITECTURE.md §9): the
// registers a thread enters ring 3 with, and the InterruptFrame they become.
// That frame is what the entry stubs' return half (interrupt_return in
// kernel/interrupts/isr_stubs.asm) pops and hands to iretq, so the layout the
// first entry uses is the one every later return to ring 3 uses. x86_64 only,
// like interrupts/interrupt_frame.hpp (ARCHITECTURE.md §12).

#include <stdint.h>

#include "core/gdt.hpp"
#include "interrupts/interrupt_frame.hpp"
#include "memory/address.hpp"
#include "memory/layout.hpp"

namespace valk::vmm {
class AddressSpace;
}

namespace valk::user {

// RFLAGS bits (Intel SDM Vol. 1, 3.4.3).
inline constexpr uint64_t kRflagsCarry = uint64_t{1} << 0;
inline constexpr uint64_t kRflagsReserved1 = uint64_t{1} << 1;  // always 1
inline constexpr uint64_t kRflagsParity = uint64_t{1} << 2;
inline constexpr uint64_t kRflagsAdjust = uint64_t{1} << 4;
inline constexpr uint64_t kRflagsZero = uint64_t{1} << 6;
inline constexpr uint64_t kRflagsSign = uint64_t{1} << 7;
inline constexpr uint64_t kRflagsInterrupt = uint64_t{1} << 9;
inline constexpr uint64_t kRflagsDirection = uint64_t{1} << 10;
inline constexpr uint64_t kRflagsOverflow = uint64_t{1} << 11;

// What a thread enters ring 3 with: interrupts on, so that the timer preempts
// it; IOPL 0, so that in, out, cli, sti and hlt fault; TF, DF, NT, AC and VM
// clear.
inline constexpr uint64_t kInitialRflags = kRflagsInterrupt | kRflagsReserved1;

// The RFLAGS a context may carry: the status flags, DF, IF and the reserved 1.
// Never IOPL above 0, TF, NT, RF, VM, AC, VIF or VIP.
inline constexpr uint64_t kAllowedRflags = kRflagsCarry | kRflagsReserved1 | kRflagsParity |
                                           kRflagsAdjust | kRflagsZero | kRflagsSign |
                                           kRflagsInterrupt | kRflagsDirection | kRflagsOverflow;

// The System V ABI's alignment of RSP at a program's entry.
inline constexpr uint64_t kStackAlignment = 16;

// The registers a thread enters ring 3 with. Every general register that is
// not an argument starts at 0, so no kernel value, a kernel stack address
// included, reaches ring 3. DS, ES, FS and GS are not part of it: iretq to
// ring 3 nulls those that hold a kernel selector, and 64-bit mode ignores the
// bases of DS and ES; FS and GS have base 0, which ring 3 cannot change (no
// system call for it, CR4.FSGSBASE off).
struct UserContext {
    mm::VirtAddr m_rip;  // the first instruction, in the user half
    mm::VirtAddr m_rsp;  // the initial stack pointer: kStackAlignment-aligned, in the user half
    uint64_t m_rflags = kInitialRflags;
    uint16_t m_code_selector = gdt::kUserCodeSelector;   // CS: 64-bit user code, RPL 3
    uint16_t m_stack_selector = gdt::kUserDataSelector;  // SS: user data, RPL 3
    uint64_t m_arguments[3] = {};                        // RDI, RSI and RDX at entry
};

// Whether `context` is fit to enter ring 3 with: RIP in the user half, RSP
// aligned and in it (the stack grows down from RSP, which may be kUserEnd),
// the user selectors, and only kAllowedRflags with IF and bit 1 set. It does
// not say whether the pages are mapped: entry_is_mapped().
[[nodiscard]] constexpr bool is_valid_context(const UserContext& context) {
    const uint64_t rip = context.m_rip.value();
    const uint64_t rsp = context.m_rsp.value();
    const uint64_t required = kRflagsInterrupt | kRflagsReserved1;
    return rip >= mm::kUserBase && rip < mm::kUserEnd && rsp > mm::kUserBase &&
           rsp <= mm::kUserEnd && rsp % kStackAlignment == 0 &&
           context.m_code_selector == gdt::kUserCodeSelector &&
           context.m_stack_selector == gdt::kUserDataSelector &&
           (context.m_rflags & ~kAllowedRflags) == 0 && (context.m_rflags & required) == required;
}

// The frame interrupt_return turns into `context`: the arguments, then RIP,
// CS, RFLAGS, RSP and SS for iretq; everything else 0.
[[nodiscard]] constexpr intr::InterruptFrame to_frame(const UserContext& context) {
    intr::InterruptFrame frame{};
    frame.m_rdi = context.m_arguments[0];
    frame.m_rsi = context.m_arguments[1];
    frame.m_rdx = context.m_arguments[2];
    frame.m_rip = context.m_rip.value();
    frame.m_cs = context.m_code_selector;
    frame.m_rflags = context.m_rflags;
    frame.m_rsp = context.m_rsp.value();
    frame.m_ss = context.m_stack_selector;
    return frame;
}

// Whether `space` maps what `context` needs to start in ring 3: RIP's page
// present, user and executable, and the page below RSP present, user and
// writable, with every level of both walks allowing user access
// (kernel/process/user_mode.cpp).
[[nodiscard]] bool entry_is_mapped(const vmm::AddressSpace& space, const UserContext& context);

}  // namespace valk::user
