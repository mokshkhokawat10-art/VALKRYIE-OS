/*
 * VALKRYIE OS — kernel linker script, x86_64 higher half
 *
 * GRUB (Multiboot2) loads each PT_LOAD segment at its physical address
 * (p_paddr) and jumps to ENTRY(_start) in 32-bit protected mode with paging
 * off (docs/ARCHITECTURE.md §3, §12).
 *   - .multiboot2 (the Multiboot2 header), .boot (bootstrap code and its data)
 *     and .boot.bss (boot page tables, boot stack) are used before and right
 *     after paging is enabled, so they are linked at their physical addresses.
 *   - Everything else is linked in the top 2 GiB, as -mcmodel=kernel requires,
 *     at KERNEL_VIRT_BASE + its physical address, and loaded right after
 *     .boot.bss. The boot mapping (boot/entry32.asm) maps physical 0-1 GiB at
 *     both addresses (and, since ROADMAP 3.2, 0-4 GiB at the direct map, which
 *     the image does not use).
 */

OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

KERNEL_PHYS_BASE = 0x100000;             /* 1 MiB: above real-mode memory, the BIOS and VGA */
KERNEL_VIRT_BASE = 0xFFFFFFFF80000000;   /* -2 GiB; boot/boot.inc has the same value */
BOOT_MAP_LIMIT   = 0x40000000;           /* the identity and kernel maps cover physical 0-1 GiB */

/* No PHDRS: ld derives the PT_LOAD segments from the section flags and from the
   change of offset between virtual and physical addresses. An explicit PHDRS
   segment that has no sections is still emitted, as a zero-size PT_LOAD at
   physical address 0, which the boot tests reject. */

SECTIONS
{
    . = KERNEL_PHYS_BASE;
    __kernel_phys_start = .;

    /* GRUB searches the first 32 KiB of the file for the 8-byte-aligned
       Multiboot2 header, so it is the first section of the first segment. It
       stays a section of its own, which the boot tests look up by name. */
    .multiboot2 :
    {
        KEEP(*(.multiboot2))
    }

    .boot :
    {
        *(.boot.text)
        *(.boot.rodata)
    }

    /* Not NOLOAD: the section must stay inside a PT_LOAD segment, because
       GRUB keeps the boot information and modules out of loaded segments only.
       GRUB zero-fills it; the bootstrap zeroes the page tables itself anyway. */
    .boot.bss ALIGN(4K) :
    {
        *(.boot.bss)
    }

    . = ALIGN(4K);
    . += KERNEL_VIRT_BASE;

    .text ALIGN(4K) : AT(ADDR(.text) - KERNEL_VIRT_BASE)
    {
        __kernel_text_start = .;
        *(.text .text.*)
        __kernel_text_end = .;
    }

    .rodata ALIGN(4K) : AT(ADDR(.rodata) - KERNEL_VIRT_BASE)
    {
        __kernel_rodata_start = .;
        *(.rodata .rodata.*)
        /* Global constructors are forbidden (CLAUDE.md). They are collected
           here only so the ASSERT below can reject them. */
        . = ALIGN(8);
        __init_array_start = .;
        KEEP(*(.init_array .init_array.* .ctors .ctors.*))
        __init_array_end = .;
        __kernel_rodata_end = .;
    }

    .data ALIGN(4K) : AT(ADDR(.data) - KERNEL_VIRT_BASE)
    {
        __kernel_data_start = .;
        *(.data .data.*)
    }

    .bss ALIGN(4K) : AT(ADDR(.bss) - KERNEL_VIRT_BASE)
    {
        __kernel_bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __kernel_bss_end = .;
    }

    . = ALIGN(4K);
    __kernel_virt_end = .;
    __kernel_phys_end = . - KERNEL_VIRT_BASE;

    /DISCARD/ :
    {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame_hdr)
    }
}

ASSERT(__init_array_end == __init_array_start,
       "VALKRYIE: global constructors found; use constexpr/constinit or an explicit init()")
ASSERT(__kernel_phys_end <= BOOT_MAP_LIMIT,
       "VALKRYIE: the kernel image must end below 1 GiB, the end of the boot mapping")
ASSERT(kmain >= KERNEL_VIRT_BASE, "VALKRYIE: kmain must be linked in the higher half")
