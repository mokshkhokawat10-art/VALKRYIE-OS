#pragma once

#include <stdint.h>

// Kernel entry from boot/entry32.asm (cdecl, arguments on the stack).
// magic:          EAX at the Multiboot2 handoff; must be 0x36D76289.
// boot_info_phys: EBX at the handoff; physical address of the boot information.
// The signature stays the same after the x86_64 migration (ARCHITECTURE.md §12).
extern "C" [[noreturn]] void kmain(uint32_t magic, uint32_t boot_info_phys);
