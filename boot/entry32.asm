; VALKRYIE OS — 32-bit kernel entry point
;
; GRUB jumps to _start in 32-bit protected mode with paging and interrupts off,
; EAX = Multiboot2 magic (0x36D76289) and EBX = physical address of the boot
; information (docs/ARCHITECTURE.md §3). ESP and GDTR are undefined.
;
; ROADMAP 1.3: _start leaves EAX and EBX untouched and halts, so the boot test
; can read GRUB's handoff from the registers. ROADMAP 1.4a adds the stack, the
; GDT and the call into kmain.

bits 32

section .text

global _start:function
_start:
    cli                     ; GRUB clears IF already; do not depend on it
.halt:
    hlt
    jmp .halt               ; an NMI resumes execution after hlt: halt again
