#pragma once

// The interrupt descriptor table (ROADMAP 2.6, ARCHITECTURE.md §5): 256
// interrupt gates, one per vector, each to its entry stub in
// kernel/interrupts/isr_stubs.asm. The stubs call the C++ dispatcher, which
// reports a CPU exception (vectors 0-31) and halts.

namespace valk::idt {

// Fills the table and loads IDTR. All gates go through the kernel code segment
// (gdt::kKernelCodeSelector) with DPL 0, except the system-call gate
// (intr::kSystemCall), DPL 3 (ROADMAP 8.4); the #DF gate switches to the IST1
// stack (gdt::kDoubleFaultIst). Call after gdt::init(), which loads the TSS
// that holds that stack. Interrupts stay as they are: off during kmain.
void init();

// True once init() has loaded IDTR.
[[nodiscard]] bool ready();

}  // namespace valk::idt
