#include "exceptions.hpp"

#include <stdint.h>

#include "arch/x86/paging.hpp"
#include "arch/x86/registers.hpp"
#include "core/gdt.hpp"
#include "core/log.hpp"
#include "core/panic.hpp"
#include "interrupts/vectors.hpp"
#include "memory/address.hpp"
#include "memory/kernel_image.hpp"
#include "memory/stacks.hpp"
#include "memory/vmm.hpp"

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

// The class of each exception (same tables). A fault saves the address of the
// faulting instruction, a trap the next one, an abort may not save a usable one.
constexpr lib::StringView kExceptionClasses[kExceptionCount] = {
    "fault", "fault or trap", "interrupt", "trap",  "trap",  "fault", "fault",  "fault",
    "abort", "fault",         "fault",     "fault", "fault", "fault", "fault",  "reserved",
    "fault", "fault",         "abort",     "fault", "fault", "fault", "reserved", "reserved",
    "reserved", "reserved",   "reserved",  "reserved", "fault", "fault", "fault", "reserved",
};

constexpr uint64_t kInvalidTss = 10;
constexpr uint64_t kStackSegmentFault = 12;
constexpr uint64_t kGeneralProtection = 13;
constexpr uint64_t kNullPageEnd = 0x1000;  // accesses below this are null-pointer dereferences

// How many exceptions have been entered. They all end in a panic, so a second
// one means the report of the first faulted: it skips its own lines, which may
// be what faults. Interrupts are off and there is one CPU.
constinit uint32_t exception_depth = 0;

// Whether `address` is in an unmapped guard below a kernel stack: the page
// below kmain's (thread 0's) stack, or a thread stack's guard (ROADMAP 5.7).
// An access there is a kernel stack overflow.
[[nodiscard]] bool in_stack_guard(uint64_t address) {
    return mm::kernel_stack_guard().contains(address) || mm::stacks::in_guard(address);
}

// The selector error code of #TS, #NP, #SS and #GP (Intel SDM Vol. 3, 6.13):
// bit 0 EXT (an event external to the program), bit 1 IDT, bit 2 TI (LDT
// rather than GDT, when not IDT), bits 3-15 the descriptor index.
void report_selector_error(uint64_t vector, uint64_t error_code) {
    if (error_code == 0) {
        if (vector == kGeneralProtection || vector == kStackSegmentFault) {
            log::error("cpu: error code 0: not caused by a segment selector (for example a "
                       "non-canonical address or a privileged instruction)");
        } else {
            log::error("cpu: error code 0: the null selector");
        }
        return;
    }
    const bool external = (error_code & 1) != 0;
    const bool idt = (error_code & 2) != 0;
    const bool ldt = !idt && (error_code & 4) != 0;
    const uint64_t index = (error_code >> 3) & 0x1FFF;
    const lib::StringView origin = external ? ", during delivery of an external event" : "";
    if (idt) {
        log::error("cpu: error code 0x%X: IDT entry %u (interrupt vector %u)%s", error_code,
                   index, index, origin);
    } else {
        log::error("cpu: error code 0x%X: %s entry %u, selector 0x%02X%s", error_code,
                   ldt ? lib::StringView{"LDT"} : lib::StringView{"GDT"}, index,
                   error_code & 0xFFF8, origin);
    }
    if (vector == kInvalidTss) {
        log::error("cpu: the TSS or a segment it names is invalid");
    }
}

// #PF: what was accessed, how, and what the page tables hold for it.
void report_page_fault(uint64_t error_code, uint64_t address) {
    const bool present = (error_code & arch::kPageFaultPresent) != 0;
    const bool write = (error_code & arch::kPageFaultWrite) != 0;
    const bool user = (error_code & arch::kPageFaultUser) != 0;
    const bool fetch = (error_code & arch::kPageFaultInstructionFetch) != 0;
    const lib::StringView access = fetch ? "instruction fetch" : (write ? "write" : "read");
    log::error("cpu: page fault: %s of 0x%016X in %s mode, %s", access, address,
               user ? lib::StringView{"user"} : lib::StringView{"kernel"},
               present ? lib::StringView{"protection violation (the page is mapped)"}
                       : lib::StringView{"the page is not mapped"});
    if ((error_code & arch::kPageFaultReservedBit) != 0) {
        log::error("cpu: a paging entry has a reserved bit set (corrupt page tables, or NX "
                   "without EFER.NXE)");
    }
    if ((error_code & arch::kPageFaultProtectionKey) != 0) {
        log::error("cpu: protection-key violation");
    }
    if ((error_code & arch::kPageFaultShadowStack) != 0) {
        log::error("cpu: shadow-stack access");
    }
    if ((error_code & arch::kPageFaultSgx) != 0) {
        log::error("cpu: SGX access-control violation");
    }
    if (address < kNullPageEnd) {
        log::error("cpu: the address is in the first page: a null pointer dereference");
    } else if (in_stack_guard(address)) {
        log::error("cpu: the address is the kernel stack's guard page: kernel stack overflow");
    } else if (present && fetch) {
        log::error("cpu: the page is mapped no-execute");
    } else if (present && write) {
        log::error("cpu: the page is mapped read-only");
    }

    // The walk through the active tables, level by level.
    const vmm::Translation walk = vmm::translate(mm::VirtAddr{address});
    constexpr lib::StringView kLevelNames[4] = {"PML4E", "PDPTE", "PDE", "PTE"};
    for (uint8_t level = 0; level < walk.m_levels; ++level) {
        const uint64_t entry = walk.m_entries[level];
        log::error("cpu:   %s 0x%016X%s", kLevelNames[level], entry,
                   (entry & arch::kPtePresent) != 0 ? lib::StringView{}
                                                    : lib::StringView{" (not present)"});
    }
}

// The first bytes of the instruction at RIP, when its page is mapped: enough
// to recognise a ud2 (0F 0B) or a privileged instruction.
void report_code_at(uint64_t rip) {
    constexpr uint64_t kBytes = 8;
    if (!vmm::is_mapped(mm::VirtAddr{rip}) || !vmm::is_mapped(mm::VirtAddr{rip + kBytes - 1})) {
        log::error("cpu: RIP 0x%016X is not mapped", rip);
        return;
    }
    const auto* const code = mm::VirtAddr{rip}.as_ptr<const volatile uint8_t>();
    uint8_t bytes[kBytes];
    for (uint64_t i = 0; i < kBytes; ++i) {
        bytes[i] = code[i];
    }
    log::error("cpu: code at RIP: %02X %02X %02X %02X %02X %02X %02X %02X", bytes[0], bytes[1],
               bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7]);
}

// Double fault: an exception while the CPU delivered another, often on a broken
// stack. Its gate switches to the IST1 stack, so this runs even when the
// interrupted stack is unusable. The saved RIP is undefined for #DF (Intel SDM
// Vol. 3, 6.15) and the error code is always 0, so the report says so instead
// of decoding them; the register dump still shows the interrupted RSP.
[[noreturn]] void handle_double_fault(const InterruptFrame& frame,
                                      const arch::RegisterState& registers, bool report) {
    if (report) {
        log::error("cpu: exception %u (%s, abort); the saved RIP is undefined", kDoubleFault,
                   kExceptionNames[kDoubleFault]);
        // The handler's own stack: any local's address will do.
        const uint64_t handler_rsp = reinterpret_cast<uintptr_t>(&frame);
        const uint64_t ist_bottom = gdt::double_fault_stack_bottom().value();
        const uint64_t ist_top = gdt::double_fault_stack_top().value();
        const bool on_ist = handler_rsp >= ist_bottom && handler_rsp < ist_top;
        log::error("cpu: handler on the IST%u stack 0x%016X-0x%016X: %s", gdt::kDoubleFaultIst,
                   ist_bottom, ist_top,
                   on_ist ? lib::StringView{"yes"} : lib::StringView{"NO, the IST switch failed"});
        log::error("cpu: interrupted RSP 0x%016X, CR2 0x%016X", frame.m_rsp, registers.m_cr2);
        const mm::VirtRange stack = mm::kernel_stack();
        if (in_stack_guard(frame.m_rsp) || in_stack_guard(registers.m_cr2) ||
            (frame.m_rsp < stack.m_start.value() &&
             stack.m_start.value() - frame.m_rsp <= arch::kPageSize)) {
            log::error("cpu: the stack reached the kernel stack's guard page: kernel stack "
                       "overflow (the page fault could not be delivered on that stack)");
        } else {
            log::error("cpu: probably an exception raised while delivering another (a bad "
                       "stack, IDT entry or TSS); CR2 holds the last page-fault address");
        }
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
        handle_double_fault(frame, registers, report);
    }

    const lib::StringView name = exception_name(vector);
    if (report) {
        const lib::StringView kind = kExceptionClasses[vector];
        if (exception_has_error_code(vector)) {
            log::error("cpu: exception %u (%s, %s), error code 0x%X", vector, name, kind,
                       frame.m_error_code);
        } else {
            log::error("cpu: exception %u (%s, %s)", vector, name, kind);
        }
        log::error("cpu: at RIP 0x%016X, CS 0x%02X, RSP 0x%016X, RFLAGS 0x%X", frame.m_rip,
                   frame.m_cs, frame.m_rsp, frame.m_rflags);
        if (vector == kPageFault) {
            report_page_fault(frame.m_error_code, registers.m_cr2);
        } else if (vector >= kInvalidTss && vector <= kGeneralProtection) {
            report_selector_error(vector, frame.m_error_code);
        }
        if (in_stack_guard(frame.m_rsp)) {
            log::error("cpu: RSP is in the kernel stack's guard page: kernel stack overflow");
        }
        // The instruction, unless it is the thing that could not be fetched.
        const bool fetch_fault = vector == kPageFault &&
                                 (frame.m_error_code & arch::kPageFaultInstructionFetch) != 0;
        if (!fetch_fault) {
            report_code_at(frame.m_rip);
        }
    }
    core::panic_with_registers(core::PanicReport{name, {}, {}}, registers);
}

}  // namespace valk::intr
