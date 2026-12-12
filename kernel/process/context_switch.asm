; =============================================================================
; VALKRYIE OS — kernel thread context switch (ROADMAP 5.7, ARCHITECTURE.md §6)
;
; void context_switch(uint64_t* save_rsp, uint64_t load_rsp)
;   Saves the callee-saved registers (System V AMD64: RBX, RBP, R12-R15) on
;   the current stack, stores RSP in *save_rsp, loads load_rsp, and pops the
;   other thread's registers. The `ret` then returns into that thread, at the
;   point where it called context_switch, or into thread_start for a new one.
;   The caller-saved registers need no saving: the call clobbers them anyway.
;   Called with interrupts off.
;
; thread_start
;   Where a new thread begins: sched::spawn() builds its stack so that the
;   pops above load R12 with its Thread* and `ret` lands here, with RSP 16-byte
;   aligned. It calls the C++ entry, which never returns.
; =============================================================================

bits 64
default rel

section .text progbits alloc exec nowrite align=16

extern sched_thread_entry

global context_switch
global thread_start

context_switch:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [rdi], rsp
    mov rsp, rsi
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

thread_start:
    xor ebp, ebp                ; the end of the frame-pointer chain
    mov rdi, r12                ; the Thread*
    call sched_thread_entry     ; [[noreturn]]
    ud2
