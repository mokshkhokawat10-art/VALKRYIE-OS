; VALKRYIE OS — interrupt and exception entry stubs (ROADMAP 2.6)
;
; One stub per vector, 0-255; idt::init() points gate N at isr_stub_N through
; isr_stub_table. The CPU enters a stub through an interrupt gate, so IF = 0, on
; the current stack or, for #DF, on the IST1 stack. In 64-bit mode it aligns RSP
; to 16 bytes, then pushes SS, RSP, RFLAGS, CS and RIP, and for some exceptions
; an error code. The stub makes the frame uniform: a 0 where the CPU pushes no
; error code, then the vector. isr_common pushes the 15 general registers and
; calls interrupt_dispatch() with a pointer to the result, an InterruptFrame
; (include/interrupts/interrupt_frame.hpp), lowest address first:
;
;   r15 r14 r13 r12 r11 r10 r9 r8 rbp rdi rsi rdx rcx rbx rax   (isr_common)
;   vector error_code                                           (the vector's stub)
;   rip cs rflags rsp ss                                        (the CPU)
;
; 22 quadwords, 176 bytes: a multiple of 16, so RSP is 16-byte aligned at the
; call, as the System V ABI requires, because the CPU aligned it first.
;
; From ring 3 (ROADMAP 8.4) the CPU first switches to the TSS's RSP0, the top
; of the current thread's kernel stack, and the frame is the same. The return
; half, interrupt_return, is also how a user thread first enters ring 3: its
; kernel stack starts with a frame of its initial user context at the top and
; a context_switch frame below that returns here (sched::detail::
; spawn_user_in()). iretq then loads the user CS, RIP, RFLAGS, RSP and SS
; from the frame, and leaves the kernel stack empty.

bits 64

extern interrupt_dispatch           ; kernel/interrupts/dispatch.cpp
global interrupt_return

%define VECTOR_COUNT 256

; The exceptions that push an error code: #DF, #TS, #NP, #SS, #GP, #PF, #AC,
; #CP, #VC, #SX. exception_has_error_code() in include/interrupts/vectors.hpp
; lists the same vectors.
%define HAS_ERROR_CODE(v) ((v) == 8 || ((v) >= 10 && (v) <= 14) || (v) == 17 || (v) == 21 || (v) == 29 || (v) == 30)

section .text progbits alloc exec nowrite align=16

; Saves the general registers, calls interrupt_dispatch(frame), restores them,
; drops the vector and the error code, and returns to the interrupted code.
; The CPU state that the C++ code may change but must not leak: the general
; registers are restored here; RFLAGS by iretq. No SSE or x87 state: the kernel
; is built with -mgeneral-regs-only.
isr_common:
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
    cld                             ; the ABI needs DF = 0; the interrupted code may have set it
    mov rdi, rsp                    ; the InterruptFrame
    call interrupt_dispatch
; RSP points at an InterruptFrame; returns to the code it describes.
interrupt_return:
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16                     ; the vector and the error code
    iretq

%assign vector 0
%rep VECTOR_COUNT
isr_stub_%+vector:
%if !HAS_ERROR_CODE(vector)
    push qword 0                    ; the CPU pushed no error code
%endif
    push qword vector
    jmp isr_common
%assign vector vector + 1
%endrep

section .rodata progbits alloc noexec nowrite align=8

; The stubs' addresses, by vector.
global isr_stub_table:data
isr_stub_table:
%assign vector 0
%rep VECTOR_COUNT
    dq isr_stub_%+vector
%assign vector vector + 1
%endrep
