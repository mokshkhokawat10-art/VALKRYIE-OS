/*
 * VALKRYIE OS — layout of a ring-3 ELF executable (ROADMAP 8.6, ARCHITECTURE.md §9)
 *
 * A static, position-dependent ELF64 executable (ET_EXEC) for the kernel's ELF
 * loader (exec::spawn_elf(), include/exec/loader.hpp), which maps each PT_LOAD
 * segment with its own permissions. Three segments, each starting on a page of
 * its own, so that no page needs two sets of permissions (the loader refuses
 * segments that share a page):
 *
 *   text    PF_R | PF_X   crt0's _start, then the code     from exec::kSegmentBase
 *   rodata  PF_R          constants and string literals
 *   data    PF_R | PF_W   .data from the file, then .bss, which the loader zero-fills
 *
 * plus PT_GNU_STACK without PF_X: the stack is never executable. No segment is
 * writable and executable. The entry point is _start (e_entry); it need not be
 * the first byte, but stays there, as in the flat programs of linker/user.ld.
 *
 * Writable globals are allowed here, unlike in a flat program. Constructors
 * are not (no dynamic initialization of globals, as in the kernel): the
 * runtime calls none, so the ASSERT refuses them. Thread-local storage needs a
 * PT_TLS segment, which the loader refuses: refused here first.
 */

OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

/* exec::kSegmentBase (include/exec/loader.hpp), mm::kUserBase. */
USER_ELF_BASE = 0x400000;
USER_PAGE_SIZE = 0x1000;

PHDRS
{
    text   PT_LOAD FLAGS(5);      /* PF_R | PF_X */
    rodata PT_LOAD FLAGS(4);      /* PF_R */
    data   PT_LOAD FLAGS(6);      /* PF_R | PF_W */
    stack  PT_GNU_STACK FLAGS(6); /* PF_R | PF_W: no executable stack */
}

SECTIONS
{
    . = USER_ELF_BASE;

    .text :
    {
        KEEP(*(.text.start))    /* crt0's _start (userspace/lib/crt0.asm) */
        *(.text .text.*)
    } :text

    . = ALIGN(USER_PAGE_SIZE);
    .rodata :
    {
        *(.rodata .rodata.*)
        /* Collected only so that the ASSERT below can refuse them. */
        __user_init_array_start = .;
        KEEP(*(.preinit_array .init_array .init_array.* .ctors .ctors.*))
        KEEP(*(.fini_array .fini_array.* .dtors .dtors.*))
        __user_init_array_end = .;
    } :rodata

    . = ALIGN(USER_PAGE_SIZE);
    .data :
    {
        *(.data .data.* .got .got.*)
    } :data

    .bss :
    {
        *(.bss .bss.*)
        *(COMMON)
    } :data

    /* Collected only so that the ASSERT below can refuse them. */
    .tdata : { *(.tdata .tdata.*) } :data
    .tbss : { *(.tbss .tbss.*) } :data

    /DISCARD/ :
    {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame_hdr)
    }
}

ASSERT(__user_init_array_end == __user_init_array_start,
       "VALKRYIE user ELF: global constructors or destructors found; use constexpr/constinit")
ASSERT(SIZEOF(.tdata) == 0 && SIZEOF(.tbss) == 0,
       "VALKRYIE user ELF: thread-local storage found; the ELF loader has no PT_TLS")
