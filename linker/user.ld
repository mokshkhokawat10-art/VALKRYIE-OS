/*
 * VALKRYIE OS — layout of a ring-3 application (ROADMAP 8.5B, ARCHITECTURE.md §9)
 *
 * An application is linked into a flat binary for the kernel's flat-program
 * loader (user::spawn_flat(), include/process/user_mode.hpp): code and
 * read-only data, linked to run at user::kCodeBase, with the entry point at
 * the first byte. The Makefile turns the ELF into that binary with
 * `objcopy -O binary`, which keeps the allocated sections and nothing else.
 *
 * The loader maps the image user, read and execute, never writable. So a
 * program may have no writable data: .data and .bss must be empty (state lives
 * on the stack), and so must the constructor tables, as in the kernel (no
 * dynamic initialization of globals). The ASSERTs below refuse such a link
 * rather than produce a program that would fault on its first write.
 */

OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)

/* user::kCodeBase and user::kMaxCodeSize (include/process/user_mode.hpp). */
USER_CODE_BASE     = 0x400000;
USER_MAX_CODE_SIZE = 0x10000;

SECTIONS
{
    . = USER_CODE_BASE;

    .text :
    {
        KEEP(*(.text.start))    /* crt0's _start (userspace/lib/crt0.asm): offset 0 */
        *(.text .text.*)
    }

    .rodata :
    {
        *(.rodata .rodata.*)
        /* Collected only so that the ASSERT below can refuse them. */
        __user_init_array_start = .;
        KEEP(*(.preinit_array .init_array .init_array.* .ctors .ctors.*))
        KEEP(*(.fini_array .fini_array.* .dtors .dtors.*))
        __user_init_array_end = .;
    }

    __user_image_end = .;

    .data :
    {
        *(.data .data.* .tdata .tdata.* .got .got.*)
    }

    .bss :
    {
        *(.bss .bss.* .tbss .tbss.*)
        *(COMMON)
    }

    /DISCARD/ :
    {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame_hdr)
    }
}

ASSERT(_start == USER_CODE_BASE,
       "VALKRYIE user: _start must be the first byte; link userspace/lib/crt0.asm first")
ASSERT(__user_init_array_end == __user_init_array_start,
       "VALKRYIE user: global constructors or destructors found; use constexpr/constinit")
ASSERT(SIZEOF(.data) == 0,
       "VALKRYIE user: writable data found; a flat program's image is read-only, keep state on the stack")
ASSERT(SIZEOF(.bss) == 0,
       "VALKRYIE user: zero-initialized globals found; a flat program's image is read-only, keep state on the stack")
ASSERT(__user_image_end - USER_CODE_BASE <= USER_MAX_CODE_SIZE,
       "VALKRYIE user: the program is larger than user::kMaxCodeSize")
