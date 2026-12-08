#pragma once

#include <stdint.h>

// Kernel entry from boot/entry64.asm, in the higher half, on the kernel stack
// (x86-64 System V: magic in EDI, boot_info_phys in ESI).
// magic:          EAX at the Multiboot2 handoff; must be 0x36D76289.
// boot_info_phys: EBX at the handoff; physical address of the boot information.
// The signature is the one Day 1's 32-bit kernel used (ARCHITECTURE.md §12).
extern "C" [[noreturn]] void kmain(uint32_t magic, uint32_t boot_info_phys);
