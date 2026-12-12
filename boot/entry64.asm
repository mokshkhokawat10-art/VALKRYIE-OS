; VALKRYIE OS — 64-bit bootstrap: from the identity map to kmain in the higher half
;
; _start (boot/entry32.asm) far-jumps to long_mode_entry with CS = 0x08, a
; 64-bit code segment. The CPU is then in 64-bit mode and still runs at its
; physical address, through the identity part of the boot mapping. EDI holds
; the Multiboot2 magic and ESI the boot-information address.

bits 64

%include "boot/boot.inc"

extern boot_stack_top               ; boot/entry32.asm
extern kmain                        ; kernel/core/kmain.cpp

section .bss nobits alloc noexec write align=4096

; The kernel stack, in the higher half with the rest of the kernel's data, and
; one page below it that the VMM leaves unmapped (ROADMAP 4.4): an overflow
; then page-faults, the fault cannot be delivered on the full stack, and the
; double fault runs on its own IST1 stack and reports the overflow. Until the
; VMM switches page tables the guard page is ordinary .bss. The section is
; page-aligned so that the guard is exactly one page. kernel/memory/
; kernel_image.cpp reads the three labels.
global kernel_stack_guard
global kernel_stack_bottom
global kernel_stack_top
kernel_stack_guard:
    resb PAGE_SIZE
kernel_stack_bottom:
    resb KERNEL_STACK_SIZE
kernel_stack_top:

section .boot.text progbits alloc exec nowrite align=16

global long_mode_entry:function
long_mode_entry:
    mov ax, KERNEL_DATA_SELECTOR
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; The upper halves of the general registers are undefined after 32-bit code
    ; (Intel SDM Vol. 1, 3.4.1.1). A write to a 32-bit register clears bits
    ; 63-32: RSP gets the boot stack, RDI and RSI the zero-extended Multiboot2
    ; values, kmain's two arguments.
    mov esp, boot_stack_top
    mov edi, edi
    mov esi, esi

    ; To the kernel's link address. The higher half is about -2 GiB away from
    ; this code, at the edge of a 32-bit relative jump, so the jump goes through
    ; an absolute 64-bit address and does not depend on the layout.
    mov rax, higher_half_entry
    jmp rax

section .text

; The first instruction at the kernel's link address. Switches to the kernel
; stack and calls kmain(magic, boot_info_phys) with the x86-64 System V
; convention: EDI and ESI, RSP 16-byte aligned at the call (ARCHITECTURE.md §12).
higher_half_entry:
    lea rsp, [rel kernel_stack_top] ; 16-byte aligned (page-aligned section, 4 + 16 KiB)
    xor ebp, ebp                    ; ends the frame-pointer chain for backtraces
    call kmain
.halt:                              ; kmain does not return; a guard if it ever did
    cli
    hlt
    jmp .halt
