; VALKRYIE OS — Multiboot2 header (Multiboot2 specification 2.0, section 3.1)
;
; GRUB's `multiboot2` command searches the first 32 KiB of the kernel file for
; this header, 8-byte aligned; linker/kernel.ld places it first. GRUB loads the
; ELF segments itself, so the header needs no address tag. It asks for a linear
; framebuffer (ROADMAP 3.2); the request is optional, so a GRUB that cannot set
; the mode still boots the kernel, in VGA text mode, and the kernel then uses
; its VGA text console (ROADMAP 3.6).

bits 32

MB2_HEADER_MAGIC    equ 0xE85250D6
MB2_ARCH_I386       equ 0               ; enter in 32-bit protected mode
MB2_TAG_END         equ 0
MB2_TAG_FRAMEBUFFER equ 5
MB2_TAG_OPTIONAL    equ 1               ; flags bit 0: boot even if the request fails

; The framebuffer mode asked for. GRUB picks the closest mode it can set.
FB_WIDTH            equ 1024
FB_HEIGHT           equ 768
FB_DEPTH            equ 32              ; bits per pixel

section .multiboot2 progbits alloc noexec nowrite align=8

mb2_header:
    dd MB2_HEADER_MAGIC
    dd MB2_ARCH_I386
    dd mb2_header_end - mb2_header      ; header_length, tags included
    ; checksum: magic + architecture + header_length + checksum == 0 (mod 2^32).
    ; Written as 2^32 - sum so the value stays within an unsigned dword.
    dd 0x100000000 - (MB2_HEADER_MAGIC + MB2_ARCH_I386 + (mb2_header_end - mb2_header))

    ; Tags start 8-byte aligned (offset 16 here). Each is type, flags, size,
    ; then its fields.
    dw MB2_TAG_FRAMEBUFFER
    dw MB2_TAG_OPTIONAL
    dd 20
    dd FB_WIDTH
    dd FB_HEIGHT
    dd FB_DEPTH
    align 8, db 0                       ; the next tag starts 8-byte aligned

    dw MB2_TAG_END
    dw 0
    dd 8
mb2_header_end:
