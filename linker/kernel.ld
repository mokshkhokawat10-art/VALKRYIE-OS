/*
 * VALKRYIE OS — kernel linker script (x86_64, higher-half)
 *
 * Contract with boot/ and GRUB (docs/ARCHITECTURE.md §3–4):
 *   - GRUB (Multiboot2) loads each PT_LOAD segment at its physical address
 *     (LMA / p_paddr) and jumps to ENTRY(_start) in 32-bit protected mode
 *     with paging disabled.
 *   - .boot holds the Multiboot2 header and the 32-bit -> 64-bit bootstrap.
 *     It runs before paging is enabled, so it is linked with VMA == LMA.
 *   - Everything else is linked in the top 2 GiB (required by -mcmodel=kernel)
 *     and loaded physically right after .boot. 32-bit bootstrap code must
 *     reference higher-half symbols as (symbol - KERNEL_VIRT_BASE).
 */

OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

KERNEL_PHYS_BASE = 0x100000;             /* 1 MiB */
KERNEL_VIRT_BASE = 0xFFFFFFFF80000000;   /* -2 GiB */

PHDRS
{
    boot   PT_LOAD FLAGS(5);   /* R-X  Multiboot2 header + bootstrap (identity-mapped) */
    text   PT_LOAD FLAGS(5);   /* R-X */
    rodata PT_LOAD FLAGS(4);   /* R-- */
    data   PT_LOAD FLAGS(6);   /* RW-  .data + .bss (GRUB zero-fills memsz - filesz) */
}

SECTIONS
{
    . = KERNEL_PHYS_BASE;
    __kernel_phys_start = .;

    .boot :
    {
        KEEP(*(.multiboot2))   /* must lie in the first 32 KiB of the file, 8-byte aligned */
        *(.boot.text)
        *(.boot.rodata)
    } :boot

    . += KERNEL_VIRT_BASE;

    .text ALIGN(4K) : AT(ADDR(.text) - KERNEL_VIRT_BASE)
    {
        __kernel_text_start = .;
        *(.text .text.*)
        __kernel_text_end = .;
    } :text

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
    } :rodata

    .data ALIGN(4K) : AT(ADDR(.data) - KERNEL_VIRT_BASE)
    {
        __kernel_data_start = .;
        *(.data .data.*)
    } :data

    .bss ALIGN(4K) : AT(ADDR(.bss) - KERNEL_VIRT_BASE)
    {
        __kernel_bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __kernel_bss_end = .;
    } :data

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
