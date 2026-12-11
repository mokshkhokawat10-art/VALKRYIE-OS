#include "exceptions.hpp"

#include "arch/x86/registers.hpp"
#include "core/gdt.hpp"
#include "core/log.hpp"
#include "core/panic.hpp"
#include "interrupts/vectors.hpp"

namespace valk::intr {

namespace {

// Mnemonic and name, by vector (Intel SDM Vol. 3, table 6-1; AMD APM Vol. 2,
// 8.2). Each is a literal: it becomes the panic headline, which is a StringView.
constexpr lib::StringView kExceptionNames[kExceptionCount] = {
    "#DE divide error",
    "#DB debug",
    "NMI non-maskable interrupt",
    "#BP breakpoint",
    "#OF overflow",
    "#BR bound range exceeded",
    "#UD invalid opcode",
    "#NM device not available",
    "#DF double fault",
    "coprocessor segment overrun (reserved)",
    "#TS invalid TSS",
    "#NP segment not present",
    "#SS stack-segment fault",
    "#GP general protection fault",
    "#PF page fault",
    "reserved exception 15",
    "#MF x87 floating-point exception",
    "#AC alignment check",
    "#MC machine check",
    "#XM SIMD floating-point exception",
    "#VE virtualization exception",
    "#CP control protection exception",
    "reserved exception 22",
    "reserved exception 23",
    "reserved exception 24",
    "reserved exception 25",
    "reserved exception 26",
    "reserved exception 27",
    "#HV hypervisor injection exception",
    "#VC VMM communication exception",
    "#SX security exception",
    "reserved exception 31",
};

// How many exceptions have been entered. They all end in a panic, so a second
// one means the report of the first faulted: it skips its own log line, which
// may be what faults. Interrupts are off and there is one CPU.
constinit uint32_t exception_depth = 0;

// Double fault: an exception while the CPU delivered another, often on a broken
// stack. Its gate switches to the IST1 stack, so this runs even when the
// interrupted stack is unusable. The saved RIP is undefined for #DF (Intel SDM
// Vol. 3, 6.15) and the error code is always 0, so the line says so instead of
// printing them; the register dump still shows the interrupted RSP.
[[noreturn]] void handle_double_fault(const arch::RegisterState& registers, bool report) {
    if (report) {
        log::error("cpu: exception %u (%s) on the IST%u stack; the saved RIP is undefined",
                   kDoubleFault, kExceptionNames[kDoubleFault], gdt::kDoubleFaultIst);
    }
    core::panic_with_registers(core::PanicReport{kExceptionNames[kDoubleFault], {}, {}},
                               registers);
}

}  // namespace

lib::StringView exception_name(uint64_t vector) {
    return vector < kExceptionCount ? kExceptionNames[vector] : lib::StringView{};
}

void handle_exception(const InterruptFrame& frame) {
    // First, before any other code can fault and change CR2.
    const arch::RegisterState registers = to_register_state(frame);
    ++exception_depth;
    const bool report = exception_depth == 1;

    const uint64_t vector = frame.m_vector;
    if (vector == kDoubleFault) {
        handle_double_fault(registers, report);
    }

    const lib::StringView name = exception_name(vector);
    if (report) {
        if (exception_has_error_code(vector)) {
            log::error("cpu: exception %u (%s), error code 0x%X", vector, name,
                       frame.m_error_code);
        } else {
            log::error("cpu: exception %u (%s)", vector, name);
        }
    }
    core::panic_with_registers(core::PanicReport{name, {}, {}}, registers);
}

}  // namespace valk::intr
