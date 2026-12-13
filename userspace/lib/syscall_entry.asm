; VALKRYIE OS — the user-space library's system-call instruction (ROADMAP 8.5B,
; ARCHITECTURE.md §9): the only SYSCALL in an application.
;
;   int64_t valk_syscall(uint64_t number, uint64_t a1, uint64_t a2, uint64_t a3,
;                        uint64_t a4, uint64_t a5, uint64_t a6);
;
; It moves the arguments from the C calling convention's registers (System V
; AMD64) to the system-call ABI's (syscall/abi.hpp) and executes SYSCALL. The
; kernel's result, in RAX, is the function's:
;
;   argument    number  a1   a2   a3   a4   a5   a6
;   C call      RDI     RSI  RDX  RCX  R8   R9   [RSP + 8]
;   SYSCALL     RAX     RDI  RSI  RDX  R10  R8   R9
;
; SYSCALL overwrites RCX and R11, and the kernel returns every other register
; as it was. RCX and R11 are scratch registers in the C convention, as are the
; argument registers moved here, so nothing needs saving: RBX, RBP, R12-R15 and
; RSP, which a caller keeps, are not touched. RFLAGS comes back as the program
; had it, DF clear as the convention requires. The kernel reads and writes only
; memory that the arguments name, which the compiler assumes of any call.

bits 64
default rel

global valk_syscall

section .text progbits alloc exec nowrite align=16

valk_syscall:
    mov rax, rdi
    mov rdi, rsi
    mov rsi, rdx
    mov rdx, rcx
    mov r10, r8
    mov r8, r9
    mov r9, [rsp + 8]
    syscall
    ret
