; VALKRYIE OS — Multiboot2 header (Multiboot2 specification 2.0, section 3.1)
;
; GRUB's `multiboot2` command searches the first 32 KiB of the kernel file for
; this header, 8-byte aligned; linker/kernel.ld places it first. The header
; carries only the end tag: GRUB loads the ELF segments itself, and requesting
; no framebuffer keeps the display in VGA text mode.

bits 32

MB2_HEADER_MAGIC equ 0xE85250D6
MB2_ARCH_I386    equ 0                  ; enter in 32-bit protected mode
MB2_TAG_END      equ 0

section .multiboot2 progbits alloc noexec nowrite align=8

mb2_header:
    dd MB2_HEADER_MAGIC
    dd MB2_ARCH_I386
    dd mb2_header_end - mb2_header      ; header_length, tags included
    ; checksum: magic + architecture + header_length + checksum == 0 (mod 2^32).
    ; Written as 2^32 - sum so the value stays within an unsigned dword.
    dd 0x100000000 - (MB2_HEADER_MAGIC + MB2_ARCH_I386 + (mb2_header_end - mb2_header))

    ; Tags start 8-byte aligned (offset 16 here). End tag: type, flags, size.
    dw MB2_TAG_END
    dw 0
    dd 8
mb2_header_end:
