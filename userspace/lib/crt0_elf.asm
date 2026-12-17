; VALKRYIE OS — start-up of an ELF program (ROADMAP 9.7.2, ARCHITECTURE.md §9)
;
; _start is the entry point of every program in userspace/programs/
; (linker/user_elf.ld). The kernel's ELF loader (exec/loader.hpp) enters it in
; ring 3 with RSP at the System V initial process stack, 16-byte aligned:
;
;   [RSP]             argc, 1 or more
;   [RSP + 8]         argv[0], the program's path; argv[1] ... argv[argc - 1]
;   ...               NULL (the end of argv), then the environment, empty
;
; It passes argc and the address of argv[0] to valk_runtime_start_program()
; (arguments.cpp), which keeps them for ulib::argc() and ulib::arg(), runs
; main() and then exit(). The flat programs of ROADMAP 8.5B start at a bare stack
; instead, where reading argc would fault: they keep crt0.asm.

bits 64
default rel

extern valk_runtime_start_program

global _start

section .text.start progbits alloc exec nowrite align=16

_start:
    mov rdi, [rsp]
    lea rsi, [rsp + 8]
    xor ebp, ebp                ; the end of the chain of stack frames
    and rsp, -16                ; as the C calling convention wants it before a call
    call valk_runtime_start_program
    ud2                         ; it never returns
