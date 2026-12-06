; VALKRYIE OS — 32-bit kernel entry point
;
; GRUB jumps to _start in 32-bit protected mode with paging and interrupts off,
; EAX = Multiboot2 magic (0x36D76289) and EBX = physical address of the boot
; information (docs/ARCHITECTURE.md §3). ESP, GDTR and the EFLAGS bits other
; than IF and VM are undefined, so _start sets them before calling C++.

bits 32

KERNEL_STACK_SIZE    equ 16384      ; CLAUDE.md: kernel stacks are 16 KiB
KERNEL_CODE_SELECTOR equ 0x08       ; boot_gdt entry 1
KERNEL_DATA_SELECTOR equ 0x10       ; boot_gdt entry 2

extern kmain                        ; kernel/core/kmain.hpp

section .bss nobits alloc noexec write align=16

kernel_stack_bottom:
    resb KERNEL_STACK_SIZE
kernel_stack_top:

section .rodata progbits alloc noexec nowrite align=8

; Flat segments: base 0, limit 4 GiB (G=1, D=1), ring 0. The accessed bit is
; preset (0x9B, 0x93) so the CPU never writes to the table. ROADMAP 2.5
; replaces this GDT with the kernel's own.
boot_gdt:
    dq 0                            ; null descriptor
    dq 0x00CF9B000000FFFF           ; 0x08: code, execute/read
    dq 0x00CF93000000FFFF           ; 0x10: data, read/write
boot_gdt_end:

boot_gdt_descriptor:
    dw boot_gdt_end - boot_gdt - 1  ; limit
    dd boot_gdt                     ; base (physical = virtual: paging is off)

section .text

global _start:function
_start:
    cli                             ; GRUB clears IF already; do not depend on it
    mov esp, kernel_stack_top       ; EAX and EBX stay untouched until the call

    lgdt [boot_gdt_descriptor]
    jmp KERNEL_CODE_SELECTOR:.reload_segments
.reload_segments:
    mov cx, KERNEL_DATA_SELECTOR
    mov ds, cx
    mov es, cx
    mov fs, cx
    mov gs, cx
    mov ss, cx

    push 0                          ; EFLAGS := 0 (bit 1 reads as 1): DF = 0 as
    popfd                           ; the C++ ABI requires, IF stays 0

    ; kmain(magic, boot_info_phys), cdecl. The i386 System V ABI wants ESP
    ; 16-byte aligned at the call: 8 bytes of padding + 2 arguments = 16.
    sub esp, 8
    push ebx
    push eax
    call kmain

.halt:                              ; kmain never returns; halt if it does
    cli
    hlt
    jmp .halt
