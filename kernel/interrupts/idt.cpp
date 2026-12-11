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
        const uint8_t ist = vector == intr::kDoubleFault ? gdt::kDoubleFaultIst : 0;
        idt_table[vector] = arch::interrupt_gate(isr_stub_table[vector], gdt::kKernelCodeSelector,
                                                 ist, arch::Privilege::kKernel);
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
