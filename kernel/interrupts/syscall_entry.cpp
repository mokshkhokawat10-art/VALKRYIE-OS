// The SYSCALL entry's C++ half (ROADMAP 8.5A): the MSR setup and the choice of
// the return path. The stub is syscall_entry.asm.

#include "interrupts/syscall_entry.hpp"

#include <stddef.h>
#include <stdint.h>

#include "arch/x86/cpu.hpp"
#include "arch/x86/cpuid.hpp"
#include "arch/x86/syscall.hpp"
#include "core/assert.hpp"
#include "core/gdt.hpp"
#include "core/panic.hpp"
#include "interrupts/interrupt_frame.hpp"
#include "interrupts/vectors.hpp"
#include "isr_stubs.hpp"

extern "C" {

constinit uint64_t syscall_kernel_stack_slot = 0;

}  // extern "C"

namespace valk::intr {

namespace {

// SYSRET's base: user SS is base + 8, user CS base + 16.
constexpr uint16_t kSysretBase =
    static_cast<uint16_t>((gdt::kUserDataSelector & ~uint16_t{3}) - 8);
constexpr uint64_t kStar = arch::star_value(gdt::kKernelCodeSelector, kSysretBase);

static_assert(arch::syscall_code_selector(kStar) == gdt::kKernelCodeSelector &&
                  arch::syscall_stack_selector(kStar) == gdt::kKernelDataSelector,
              "SYSCALL loads the kernel's code and data selectors");
static_assert(arch::sysret_code_selector(kStar) == gdt::kUserCodeSelector &&
                  arch::sysret_stack_selector(kStar) == gdt::kUserDataSelector,
              "SYSRET loads the user code and data selectors");

// The values syscall_entry.asm hard-codes.
static_assert(gdt::kUserDataSelector == 0x1B && gdt::kUserCodeSelector == 0x23 &&
                  kSystemCall == 0x80,
              "syscall_entry.asm pushes these selectors and this vector");
static_assert(offsetof(InterruptFrame, m_rsp) - offsetof(InterruptFrame, m_rip) == 24,
              "syscall_entry.asm reads the user RSP 24 bytes above the frame's RIP");
static_assert(sizeof(InterruptFrame) == 176, "syscall_entry.asm builds 22 quadwords");

constinit bool enabled = false;

// SYSCALL entries since boot; changed with interrupts off only (one CPU).
constinit uint64_t entries = 0;

// A function's address, for an MSR.
template <typename Function>
uint64_t address_of(Function* function) {
    return reinterpret_cast<uintptr_t>(function);
}

}  // namespace

bool enable_syscall_instruction() {
    VALK_ASSERT(!enabled, "syscall: enable_syscall_instruction() called twice");
    VALK_ASSERT(gdt::ready(), "syscall: SYSCALL set up before gdt::init()");
    VALK_ASSERT(!arch::interrupts_enabled(), "syscall: SYSCALL set up with interrupts on");
    if (!arch::cpu_has_syscall()) {
        return false;
    }
    syscall_kernel_stack_slot = gdt::kernel_stack_slot().value();
    arch::write_msr(arch::kMsrStar, kStar);
    arch::write_msr(arch::kMsrLstar, address_of(&syscall_entry));
    arch::write_msr(arch::kMsrCstar, address_of(&syscall_compat_entry));
    arch::write_msr(arch::kMsrFmask, arch::kSyscallMaskedRflags);
    // Last: SYSCALL works from here on, and everything it uses is in place.
    arch::write_msr(arch::kMsrEfer, arch::read_msr(arch::kMsrEfer) | arch::kEferSyscallEnable);
    enabled = true;
    return true;
}

bool syscall_instruction_enabled() {
    return enabled;
}

uint64_t syscall_instruction_entries() {
    return entries;
}

}  // namespace valk::intr

extern "C" bool syscall_entry_dispatch(valk::intr::InterruptFrame* frame) {
    using namespace valk;
    ++intr::entries;  // the stub calls with interrupts off
    // Vector kSystemCall from ring 3: the system-call handler, as for INT 0x80.
    interrupt_dispatch(frame);
    arch::disable_interrupts();  // the handler returns with them off; make sure

    // SYSRET loads fixed user selectors, so it suits only a frame that returns
    // to them; any other frame takes iretq, which restores what it says.
    if (frame->m_cs != gdt::kUserCodeSelector || frame->m_ss != gdt::kUserDataSelector) {
        return false;
    }
    // RIP is the address after the program's SYSCALL instruction, which ran in
    // a user page, so it is canonical. Checked anyway, because SYSRET to a
    // non-canonical RIP would fault in ring 0 on the program's stack: such a
    // return ends the program instead, as the #GP it would have been. The
    // user exception handler does not return.
    if (!arch::sysret_safe_rip(frame->m_rip)) {
        frame->m_vector = intr::kGeneralProtection;
        frame->m_error_code = 0;
        interrupt_dispatch(frame);
        core::panic("syscall: a return to a non-canonical RIP was not ended");
    }
    frame->m_rcx = frame->m_rip;
    frame->m_r11 = arch::sysret_rflags(frame->m_rflags);
    return true;
}

extern "C" void syscall_compat_unexpected() {
    valk::core::panic("syscall: SYSCALL from compatibility mode, which no code segment allows");
}
