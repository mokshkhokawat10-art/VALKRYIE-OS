#include "interrupts/idt.hpp"

#include <stdint.h>

#include "arch/x86/descriptors.hpp"
#include "core/assert.hpp"
#include "core/gdt.hpp"
#include "interrupts/vectors.hpp"
#include "isr_stubs.hpp"

namespace valk::idt {

namespace {

// In .bss; init() fills it. The CPU never writes to the IDT.
alignas(16) constinit arch::GateDescriptor idt_table[intr::kVectorCount] = {};

constinit bool loaded = false;

}  // namespace

void init() {
    // The #DF gate names IST1, which the CPU reads from the TSS that
    // gdt::init() loads; without it a double fault would triple-fault.
    VALK_ASSERT(gdt::ready(), "idt: init() before gdt::init()");

    for (size_t vector = 0; vector < intr::kVectorCount; ++vector) {
        // #DF, NMI and #MC on stacks of their own; NMI and #MC because they
        // can arrive while the SYSCALL stub still runs on the program's stack
        // (ROADMAP 8.5A).
        uint8_t ist = 0;
        if (vector == intr::kDoubleFault) {
            ist = gdt::kDoubleFaultIst;
        } else if (vector == intr::kNmi) {
            ist = gdt::kNmiIst;
        } else if (vector == intr::kMachineCheck) {
            ist = gdt::kMachineCheckIst;
        }
        // Only the system-call gate lets ring 3 raise its vector with INT
        // (ROADMAP 8.4). An INT from ring 3 to any other gate is a #GP, so a
        // program cannot fake an exception or an IRQ. Hardware interrupts and
        // exceptions ignore the DPL.
        const arch::Privilege dpl = vector == intr::kSystemCall ? arch::Privilege::kUser
                                                                : arch::Privilege::kKernel;
        idt_table[vector] = arch::interrupt_gate(isr_stub_table[vector], gdt::kKernelCodeSelector,
                                                 ist, dpl);
    }

    const arch::DescriptorTablePointer pointer{sizeof(idt_table) - 1,
                                               reinterpret_cast<uintptr_t>(idt_table)};
    arch::load_idt(pointer);
    loaded = true;
}

bool ready() {
    return loaded;
}

}  // namespace valk::idt
