; VALKRYIE OS — ring-3 program start-up (ROADMAP 8.5B, ARCHITECTURE.md §9)
;
; _start is every application's entry point. linker/user.ld puts .text.start
; first, at user::kCodeBase, where the kernel's flat-program loader starts the
; program (entry offset 0). The kernel enters it in ring 3 with RSP =
; user::kStackTop, 16-byte aligned, and promises nothing else: no arguments,
; no environment, no return address.
;
; It ends the chain of stack frames (RBP = 0, where a debugger's backtrace
; stops), aligns the stack as the C calling convention wants it before a call,
; and calls valk_runtime_start() (runtime.cpp), which runs main() and then
; exit(). That never returns; if it did, UD2 would end the program with an
; invalid-opcode fault instead of letting it run into whatever follows.

bits 64
default rel

extern valk_runtime_start

global _start

section .text.start progbits alloc exec nowrite align=16

_start:
    xor ebp, ebp
    and rsp, -16
    call valk_runtime_start
    ud2
