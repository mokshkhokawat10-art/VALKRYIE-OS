/*
 * VALKRYIE OS — kernel linker script, 32-bit protected mode
 *
 * Until the x86_64 migration (docs/ARCHITECTURE.md §12) the kernel runs with
 * paging off, so every section is linked at the address it is loaded at,
 * starting at 1 MiB. GRUB (Multiboot2) loads each PT_LOAD segment at its
 * physical address (p_paddr) and jumps to ENTRY(_start) in 32-bit protected
 * mode. The migration restores the higher-half layout (see git history).
 */

OUTPUT_FORMAT("elf32-i386")
OUTPUT_ARCH(i386)
ENTRY(_start)

KERNEL_PHYS_BASE = 0x100000;   /* 1 MiB: above real-mode memory, the BIOS and VGA */

/* No PHDRS: ld derives the PT_LOAD segments from the section flags (header and
   code R-X, data RW-; GRUB zero-fills .bss). An explicit PHDRS segment that has
   no sections yet is still emitted, as a zero-size PT_LOAD at physical address
   0, so the boot test would reject it. */

SECTIONS
{
    . = KERNEL_PHYS_BASE;
    __kernel_phys_start = .;

    /* GRUB searches the first 32 KiB of the file for the 8-byte-aligned
       Multiboot2 header, so it is the first section of the first segment. */
    .multiboot2 :
    {
        KEEP(*(.multiboot2))
    }

    .text :
    {
        __kernel_text_start = .;
        *(.text .text.*)
        __kernel_text_end = .;
    }

    .rodata ALIGN(4K) :
    {
        __kernel_rodata_start = .;
        *(.rodata .rodata.*)
        /* Global constructors are forbidden (CLAUDE.md). They are collected
           here only so the ASSERT below can reject them. */
        . = ALIGN(4);
        __init_array_start = .;
        KEEP(*(.init_array .init_array.* .ctors .ctors.*))
        __init_array_end = .;
        __kernel_rodata_end = .;
    }

    .data ALIGN(4K) :
    {
        __kernel_data_start = .;
        *(.data .data.*)
    }

    .bss ALIGN(4K) :
    {
        __kernel_bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __kernel_bss_end = .;
    }

    . = ALIGN(4K);
    __kernel_phys_end = .;

    /DISCARD/ :
    {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame_hdr)
    }
}

ASSERT(__init_array_end == __init_array_start,
       "VALKRYIE: global constructors found; use constexpr/constinit or an explicit init()")
