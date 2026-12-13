; VALKRYIE OS — SYSCALL entry (ROADMAP 8.5A, ARCHITECTURE.md §9)
;
; SYSCALL from ring 3 lands at syscall_entry (LSTAR) in ring 0 with:
;   RCX = the user RIP after the SYSCALL, R11 = the user RFLAGS,
;   CS/SS = the kernel selectors from STAR, RFLAGS masked by FMASK (IF = 0,
;   DF = 0, TF = 0), and RSP still the user's: an untrusted value.
;
; The stub moves to the current thread's kernel stack at once, the one the
; TSS's RSP0 names (the stack an interrupt from ring 3 gets; the scheduler sets
; it on every switch), and builds the same InterruptFrame that INT 0x80 does:
;
;   r15 ... rax                                   general registers
;   vector 0x80, error code 0
;   rip = RCX, cs = user code, rflags = R11, rsp = the user RSP, ss = user data
;
; Then syscall_entry_dispatch() runs it through interrupt_dispatch(), so that
; both entries share every check, and picks the return: SYSRET when the frame
; returns to the 64-bit user segments at a canonical RIP (it then has put RIP
; in the frame's RCX and sanitized RFLAGS in its R11), otherwise
; interrupt_return's iretq, which restores the frame exactly.
;
; Interrupts stay off from SYSCALL until the frame is on the kernel stack, and
; from the call's return until SYSRET, so the user RSP is in RSP only with
; IF = 0. One CPU, so the user RSP waits in one global for the two
; instructions until it is pushed. No SWAPGS: the kernel does not use GS.
; NMI and #MC run on IST stacks of their own, so even one in those windows
; never uses the program's RSP.

bits 64
default rel

; gdt::kUserDataSelector, gdt::kUserCodeSelector, intr::kSystemCall, and
; offsetof(InterruptFrame, m_rsp) - offsetof(InterruptFrame, m_rip); checked
; against these values in syscall_entry.cpp.
%define USER_DATA_SELECTOR 0x1B
%define USER_CODE_SELECTOR 0x23
%define SYSTEM_CALL_VECTOR 0x80
%define FRAME_RSP_FROM_RIP 24

extern interrupt_return             ; isr_stubs.asm
extern syscall_kernel_stack_slot    ; syscall_entry.cpp
extern syscall_entry_dispatch       ; syscall_entry.cpp
extern syscall_compat_unexpected    ; syscall_entry.cpp

global syscall_entry
global syscall_compat_entry

section .bss nobits alloc noexec write align=8

user_rsp: resq 1

section .text progbits alloc exec nowrite align=16

syscall_entry:
    mov [user_rsp], rsp
    mov rsp, [syscall_kernel_stack_slot]    ; &TSS.RSP0
    mov rsp, [rsp]                          ; the thread's kernel stack top, 16-byte aligned
    push qword USER_DATA_SELECTOR           ; ss
    push qword [user_rsp]                   ; rsp
    push r11                                ; rflags
    push qword USER_CODE_SELECTOR           ; cs
    push rcx                                ; rip
    push qword 0                            ; error code
    push qword SYSTEM_CALL_VECTOR           ; vector
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    cld                                     ; FMASK cleared DF already; as isr_common
    mov rdi, rsp                            ; the InterruptFrame, 176 bytes: RSP stays aligned
    call syscall_entry_dispatch
    cli                                     ; off until SYSRET or iretq
    test al, al
    jz interrupt_return                     ; iretq: the frame exactly as it is
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11                                 ; the RFLAGS for SYSRET
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx                                 ; the RIP for SYSRET
    pop rbx
    pop rax
    add rsp, 16                             ; the vector and the error code
    mov rsp, [rsp + FRAME_RSP_FROM_RIP]     ; the user RSP, with IF = 0
    o64 sysret                              ; CS 0x23, SS 0x1B, RIP = RCX, RFLAGS = R11

; SYSCALL from compatibility mode. No code segment allows compatibility mode
; (ARCHITECTURE.md §5), so this never runs; if it did, the same stack switch,
; then a panic, rather than a jump to an unset CSTAR.
syscall_compat_entry:
    mov [user_rsp], rsp
    mov rsp, [syscall_kernel_stack_slot]
    mov rsp, [rsp]
    call syscall_compat_unexpected
    ud2
