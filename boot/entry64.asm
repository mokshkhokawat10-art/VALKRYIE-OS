; VALKRYIE OS — 64-bit bootstrap code and the kernel stack
;
; _start (boot/entry32.asm) far-jumps to long_mode_entry with CS = 0x08, a
; 64-bit code segment. The CPU is then in 64-bit mode and still runs at its
; physical address, through the identity part of the boot mapping. EDI holds
; the Multiboot2 magic and ESI the boot-information address.

bits 64

%include "boot/boot.inc"

extern boot_stack_top               ; boot/entry32.asm

section .bss nobits alloc noexec write align=16

; The kernel stack lies in the higher half with the rest of the kernel's data;
; ROADMAP X.2 switches to it before calling kmain.
kernel_stack_bottom:
    resb KERNEL_STACK_SIZE
kernel_stack_top:

section .boot.rodata progbits alloc noexec nowrite align=8

; tests/boot/boot_test.sh expects this text exactly.
long_mode_message:
    db 'boot: long mode active', 0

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
    ; values, as kmain's arguments need them in ROADMAP X.2.
    mov esp, boot_stack_top
    mov edi, edi
    mov esi, esi

    ; ROADMAP X.1 only: the marker and the halt below show that 64-bit code
    ; runs. X.2 replaces them with the switch to the kernel stack and the jump
    ; to kmain in the higher half.
    lea rbx, [rel long_mode_message]
    call serial_write_line64
long_mode_halt:
    cli
    hlt
    jmp long_mode_halt

; 64-bit forms of serial_write_line and serial_write_byte (boot/entry32.asm),
; with the same behaviour: the NUL-terminated string at RBX, then CR LF; at most
; SERIAL_MAX_POLLS line-status reads per byte. Clobbers RAX, RBX, RCX, RDX;
; preserves RDI and RSI.
serial_write_line64:
.next:
    mov al, [rbx]
    test al, al
    jz .end
    call serial_write_byte64
    inc rbx
    jmp .next
.end:
    mov al, 13
    call serial_write_byte64
    mov al, 10
    jmp serial_write_byte64

serial_write_byte64:
    mov ah, al
    mov ecx, SERIAL_MAX_POLLS
    mov dx, COM1_LINE_STATUS
.wait:
    in al, dx
    test al, LSR_THR_EMPTY
    jnz .send
    loop .wait
    ret
.send:
    mov al, ah
    mov dx, COM1_DATA
    out dx, al
    ret
