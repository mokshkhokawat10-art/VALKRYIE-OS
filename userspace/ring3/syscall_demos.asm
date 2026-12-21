; VALKRYIE OS — ring-3 system-call demonstrations (ROADMAP 8.5A)
;
; Eight small programs that run in ring 3 and use the system-call interface
; (include/syscall/abi.hpp, ARCHITECTURE.md §9). The kernel's demonstration
; runner (kernel/syscall/demos.cpp) starts them one after another, each as a
; process of its own, when "syscalldemo" is on the kernel command line, and
; checks how each one ended:
;
;   sc-getpid    getpid() through SYSCALL and INT 0x80; exit(PID) through INT 0x80
;   sc-write     write() through both entries, length 0, a channel that does not exist
;   sc-uptime    uptime() through both entries, advancing while it yields
;   sc-yield     100 yield() calls; every register checked after each one
;   sc-procinfo  get_process_info() of itself, and five requests it is refused
;   sc-exit      exit(42); the code after it must not run
;   sc-badcall   numbers that are no call, through both entries
;   sc-badptr    write() and get_process_info() with buffers ring 3 may not use
;
; Each prints what it saw through write() and exits with 0 (sc-getpid: its
; PID; sc-exit: 42). A check that fails prints "FAILED at check <n>" and exits
; with -<n>, so the runner's report names it.
;
; The kernel copies the whole blob, syscall_demos_start to syscall_demos_end,
; to user::kCodeBase in each program's address space (code pages: user, read
; and execute) and starts it at its own entry. The code is position-
; independent: it reaches its strings and tables only RIP-relative, so it runs
; wherever it is copied. In the kernel image it is data in .rodata and never
; runs there.
;
; Inside a program: R14 is the start of a line buffer on the user stack and
; R15 the end of the text in it (put_* append, flush_* write the line and
; empty it); the helpers preserve RBX, RBP, R12-R15 apart from R15's advance
; and clobber the other registers. RBX holds the number of the check that
; runs, for the failure report. The locals and the process record lie on the
; user stack above the line buffer.

bits 64
default rel

; syscall::Number, the errors, the channel and the ProcessRecord layout of
; include/syscall/abi.hpp; kernel/syscall/demos.cpp checks the C++ side
; against these values.
%define SYS_EXIT 0
%define SYS_WRITE 1
%define SYS_GETPID 2
%define SYS_YIELD 3
%define SYS_UPTIME 4
%define SYS_GET_PROCESS_INFO 5
%define CALL_COUNT 24              ; ROADMAP 10.9: device_info, hardware_info

%define E_NO_SUCH_CALL -1
%define E_INVALID_ARGUMENT -2
%define E_BAD_ADDRESS -3
%define E_NOT_PERMITTED -4
%define E_NOT_FOUND -5

%define CHANNEL_CONSOLE 1

%define RECORD_SIZE 64
%define R_PID 0
%define R_PARENT 4
%define R_STATE 8
%define R_THREADS 12
%define R_USER_THREADS 16
%define R_CHILDREN 20
%define R_CPU_TIME_MS 24
%define R_START_TIME_MS 32
%define R_NAME 40
%define R_NAME_SIZE 24
%define STATE_RUNNING 2

; The user stack frame: line buffer, locals, process record (448 bytes, a
; multiple of 16, so RSP stays as aligned as the kernel left it).
%define LINE_SIZE 256
%define LINE_LIMIT 240
%define LOCALS_SIZE 128
%define FRAME_SIZE (LINE_SIZE + LOCALS_SIZE + RECORD_SIZE)
%define LOCAL(i) qword [r14 + LINE_SIZE + 8 * (i)]
%define RECORD (r14 + LINE_SIZE + LOCALS_SIZE)

; Addresses that ring 3 may not pass as buffers.
%define KERNEL_DIRECT_MAP 0xFFFF800000000000      ; mm::kDirectMapBase
%define KERNEL_IMAGE 0xFFFFFFFF80100000           ; the kernel's code, 1 MiB physical
%define UNMAPPED_USER 0x0000000010000000          ; user region, nothing mapped there
%define USER_END 0x00007FFFFFFFF000               ; mm::kUserEnd, exclusive
%define NON_CANONICAL 0x0000800000000000          ; first address past the lower half

; The register values sc-yield plants before each yield.
%define PATTERN(n) (0x5A00000000000000 + (n) * 0x0001000100010001)

; Sets up the frame. The first instruction of every program.
%macro PROLOGUE 0
    sub rsp, FRAME_SIZE
    mov r14, rsp
    mov r15, rsp
%endmacro

; Appends literal text (a NASM string list) to the line.
%macro PUT 1+
    jmp %%skip
%%text:
    db %1
%%end:
%%skip:
    lea rsi, [%%text]
    mov ecx, %%end - %%text
    call put_str
%endmacro

; Appends a signed 64-bit value, in decimal.
%macro PUT_DEC 1
    mov rax, %1
    call put_dec
%endmacro

; The end of every program: on a failed check (RBX = its number) prints the
; failure and exits with -RBX.
%macro FAIL_HANDLER 1
.fail:
    mov r15, r14
    PUT %1, ": FAILED at check "
    PUT_DEC rbx
    PUT 10
    call flush_line
    mov edi, ebx
    neg edi
    jmp exit_with
%endmacro

; One sc-yield register check: EAX = the check's number if `register` does
; not hold PATTERN(index), then on to .done.
%macro EXPECT_REG 2
    mov eax, 10 + %2
    cmp %1, [reg_patterns + 8 * %2]
    jne .done
%endmacro

%macro SET_PATTERNS 0
    mov rbx, PATTERN(1)
    mov rbp, PATTERN(2)
    mov rsi, PATTERN(3)
    mov rdi, PATTERN(4)
    mov rdx, PATTERN(5)
    mov r8, PATTERN(6)
    mov r9, PATTERN(7)
    mov r10, PATTERN(8)
    mov r12, PATTERN(9)
    mov r13, PATTERN(10)
    mov r14, PATTERN(11)
    mov r15, PATTERN(12)
%endmacro

%macro EXPECT_PATTERNS 0
    EXPECT_REG rbx, 1
    EXPECT_REG rbp, 2
    EXPECT_REG rsi, 3
    EXPECT_REG rdi, 4
    EXPECT_REG rdx, 5
    EXPECT_REG r8, 6
    EXPECT_REG r9, 7
    EXPECT_REG r10, 8
    EXPECT_REG r12, 9
    EXPECT_REG r13, 10
    EXPECT_REG r14, 11
    EXPECT_REG r15, 12
%endmacro

; sc-badptr: write(console, address, length) through SYSCALL must return
; E_BAD_ADDRESS; the result goes to LOCAL(slot), check number slot + 1.
%macro BAD_WRITE 3
    mov rsi, %2
    mov edx, %3
    mov ebx, %1 + 1
    call write_syscall
    mov LOCAL(%1), rax
    cmp rax, E_BAD_ADDRESS
    jne .fail
%endmacro

global syscall_demos_start:data
global syscall_demos_end:data
global sc_demo_getpid:data
global sc_demo_write:data
global sc_demo_uptime:data
global sc_demo_yield:data
global sc_demo_procinfo:data
global sc_demo_exit:data
global sc_demo_badcall:data
global sc_demo_badptr:data

section .rodata progbits alloc noexec nowrite align=16

syscall_demos_start:

; ---------------------------------------------------------------------------
; Helpers
; ---------------------------------------------------------------------------

; put_str: appends RCX bytes from RSI to the line, as many as fit.
put_str:
    lea rax, [r14 + LINE_LIMIT]
    sub rax, r15                    ; room left
    cmp rcx, rax
    cmova rcx, rax
    mov rdi, r15
    rep movsb
    mov r15, rdi
    ret

; put_char: appends DL, if it fits.
put_char:
    lea rax, [r14 + LINE_LIMIT]
    cmp r15, rax
    jae .full
    mov [r15], dl
    inc r15
.full:
    ret

; put_cstr: appends the NUL-terminated text at RSI, at most R_NAME_SIZE bytes.
put_cstr:
    xor ecx, ecx
.length:
    cmp ecx, R_NAME_SIZE
    jae .put
    cmp byte [rsi + rcx], 0
    je .put
    inc ecx
    jmp .length
.put:
    jmp put_str

; put_dec: appends RAX, signed, in decimal.
put_dec:
    mov r8, rax
    test r8, r8
    jns .digits
    mov dl, '-'
    call put_char
    neg r8                          ; its magnitude, read as unsigned
.digits:
    sub rsp, 32                     ; up to 20 digits, right to left
    lea rdi, [rsp + 32]
    mov rax, r8
    mov r9, 10
.next:
    xor edx, edx
    div r9
    add dl, '0'
    dec rdi
    mov [rdi], dl
    test rax, rax
    jnz .next
    lea rcx, [rsp + 32]
    sub rcx, rdi
    mov rsi, rdi
    call put_str
    add rsp, 32
    ret

; flush_line: write(console, line, length) through SYSCALL; empties the line.
; RAX = the result, RDX = the length (SYSCALL keeps RDX).
flush_line:
    mov rsi, r14
    mov rdx, r15
    sub rdx, r14
    mov edi, CHANNEL_CONSOLE
    mov eax, SYS_WRITE
    syscall
    mov r15, r14
    ret

; flush_line_int80: the same through INT 0x80.
flush_line_int80:
    mov rsi, r14
    mov rdx, r15
    sub rdx, r14
    mov edi, CHANNEL_CONSOLE
    mov eax, SYS_WRITE
    int 0x80
    mov r15, r14
    ret

; write_syscall: write(console, RSI, RDX) through SYSCALL; RAX = the result.
write_syscall:
    mov edi, CHANNEL_CONSOLE
    mov eax, SYS_WRITE
    syscall
    ret

; exit_with: exit(EDI) through SYSCALL. Does not return; ud2 if it does.
exit_with:
    mov eax, SYS_EXIT
    syscall
    ud2

; yield_syscall_check: one yield() through SYSCALL with PATTERN(1-12) in
; every register SYSCALL must keep. EAX = 0 if the result was 0, RCX the
; return address, R11 the RFLAGS SYSRET loaded, and every pattern intact;
; otherwise the number of the first check that failed. Keeps RBX, RBP and
; R12-R15.
yield_syscall_check:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    lea rax, [.after]
    push rax                        ; the RCX that SYSCALL must leave
    SET_PATTERNS
    mov eax, SYS_YIELD
    syscall
.after:
    pushfq                          ; RFLAGS as SYSRET loaded it from R11
    test rax, rax
    mov eax, 1
    jnz .done
    mov eax, 2
    cmp rcx, [rsp + 8]
    jne .done
    mov eax, 3
    cmp r11, [rsp]
    jne .done
    mov eax, 4
    bt r11, 9                       ; IF: SYSRET returns with interrupts on
    jnc .done
    EXPECT_PATTERNS
    xor eax, eax
.done:
    add rsp, 16
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

; yield_int80_check: the same through INT 0x80, which keeps RCX and R11 too.
yield_int80_check:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    SET_PATTERNS
    mov rcx, PATTERN(13)
    mov r11, PATTERN(14)
    mov eax, SYS_YIELD
    int 0x80
    test rax, rax
    mov eax, 1
    jnz .done
    EXPECT_REG rcx, 13
    EXPECT_REG r11, 14
    EXPECT_PATTERNS
    xor eax, eax
.done:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

align 8
reg_patterns:
%assign n 0
%rep 15
    dq PATTERN(n)
%assign n n + 1
%endrep

; The name the kernel gives sc-procinfo's process, NUL included.
procinfo_name:
    db "sc-procinfo", 0
procinfo_name_end:

; ---------------------------------------------------------------------------
; Demo 1: getpid
; ---------------------------------------------------------------------------
sc_demo_getpid:
    PROLOGUE
    mov eax, SYS_GETPID
    syscall
    mov r12, rax
    mov eax, SYS_GETPID
    int 0x80
    mov r13, rax
    PUT "sc-getpid: getpid() = "
    PUT_DEC r12
    PUT " through SYSCALL, "
    PUT_DEC r13
    PUT " through INT 0x80; exit(PID) through INT 0x80 next", 10
    call flush_line
    mov ebx, 1
    test r12, r12
    jle .fail                       ; process 0 is the kernel: a program's PID is positive
    mov ebx, 2
    cmp r12, r13
    jne .fail
    mov edi, r12d                   ; the runner checks the exit code against the PID it gave
    mov eax, SYS_EXIT
    int 0x80
    ud2
    FAIL_HANDLER "sc-getpid"

; ---------------------------------------------------------------------------
; Demo 2: write
; ---------------------------------------------------------------------------
sc_demo_write:
    PROLOGUE
    PUT "sc-write: hello from ring 3; this line is write(1, buffer, length) through SYSCALL", 10
    call flush_line
    mov ebx, 1
    cmp rax, rdx                    ; every byte written
    jne .fail
    mov LOCAL(0), rax
    PUT "sc-write: and this one goes through INT 0x80", 10
    call flush_line_int80
    mov ebx, 2
    cmp rax, rdx
    jne .fail
    mov LOCAL(1), rax
    mov rsi, r14                    ; length 0: nothing to write, result 0
    xor edx, edx
    call write_syscall
    mov LOCAL(2), rax
    mov ebx, 3
    test rax, rax
    jnz .fail
    mov edi, 2                      ; channel 2 does not exist
    mov rsi, r14
    mov edx, 4
    mov eax, SYS_WRITE
    syscall
    mov LOCAL(3), rax
    mov ebx, 4
    cmp rax, E_INVALID_ARGUMENT
    jne .fail
    PUT "sc-write: write() returned "
    PUT_DEC LOCAL(0)
    PUT " (SYSCALL) and "
    PUT_DEC LOCAL(1)
    PUT " (INT 0x80), each its line's length; length 0 returned "
    PUT_DEC LOCAL(2)
    PUT ", channel 2 returned "
    PUT_DEC LOCAL(3)
    PUT " (invalid argument)", 10
    call flush_line
    xor edi, edi
    jmp exit_with
    FAIL_HANDLER "sc-write"

; ---------------------------------------------------------------------------
; Demo 3: uptime
; ---------------------------------------------------------------------------
sc_demo_uptime:
    PROLOGUE
    mov eax, SYS_UPTIME
    syscall
    mov r12, rax
    mov ebx, 1
    test rax, rax
    js .fail                        ; milliseconds, never an error
    mov ebp, 50000000               ; at most this many rounds of yield + uptime
.wait:
    mov eax, SYS_YIELD
    syscall
    mov eax, SYS_UPTIME
    syscall
    mov r13, rax
    sub rax, r12
    cmp rax, 100
    jae .waited
    dec ebp
    jnz .wait
    mov ebx, 2                      ; it never advanced by 100 ms
    jmp .fail
.waited:
    mov eax, SYS_UPTIME
    int 0x80
    mov LOCAL(0), rax
    mov ebx, 3
    cmp rax, r13
    jl .fail                        ; it never goes back
    PUT "sc-uptime: uptime() = "
    PUT_DEC r12
    PUT " ms; after yielding, "
    PUT_DEC r13
    PUT " ms (SYSCALL), then "
    PUT_DEC LOCAL(0)
    PUT " ms (INT 0x80)", 10
    call flush_line
    xor edi, edi
    jmp exit_with
    FAIL_HANDLER "sc-uptime"

; ---------------------------------------------------------------------------
; Demo 4: yield
; ---------------------------------------------------------------------------
sc_demo_yield:
    PROLOGUE
    mov eax, SYS_UPTIME
    syscall
    mov LOCAL(0), rax
    mov ebp, 50
.fast:
    call yield_syscall_check
    mov ebx, eax
    test eax, eax
    jnz .fail
    dec ebp
    jnz .fast
    mov ebp, 50
.gate:
    call yield_int80_check
    lea ebx, [rax + 100]            ; INT 0x80 checks are reported as 100 + n
    test eax, eax
    jnz .fail
    dec ebp
    jnz .gate
    mov eax, SYS_UPTIME
    syscall
    mov LOCAL(1), rax
    PUT "sc-yield: 100 yield() calls returned 0 and came back (50 through SYSCALL, 50 through INT 0x80); uptime "
    PUT_DEC LOCAL(0)
    PUT " -> "
    PUT_DEC LOCAL(1)
    PUT " ms", 10
    call flush_line
    PUT "sc-yield: after each, every register as it was; after SYSCALL, RCX = the return address and R11 = RFLAGS", 10
    call flush_line
    xor edi, edi
    jmp exit_with
    FAIL_HANDLER "sc-yield"

; ---------------------------------------------------------------------------
; Demo 5: get_process_info
; ---------------------------------------------------------------------------
sc_demo_procinfo:
    PROLOGUE
    mov eax, SYS_GETPID
    syscall
    mov r12, rax                    ; its own PID
    mov eax, SYS_GET_PROCESS_INFO
    xor edi, edi                    ; 0: the caller
    lea rsi, [RECORD]
    mov edx, RECORD_SIZE
    syscall
    mov ebx, 1
    cmp rax, RECORD_SIZE
    jne .fail
    mov ebx, 2
    mov eax, [RECORD + R_PID]
    cmp rax, r12
    jne .fail
    mov ebx, 3
    cmp byte [RECORD + R_STATE], STATE_RUNNING
    jne .fail
    mov ebx, 4
    cmp dword [RECORD + R_USER_THREADS], 1
    jne .fail
    mov ebx, 5
    lea rsi, [procinfo_name]
    lea rdi, [RECORD + R_NAME]
    mov ecx, procinfo_name_end - procinfo_name
    repe cmpsb
    jne .fail
    PUT "sc-procinfo: get_process_info(0) = 64 bytes: pid "
    mov eax, [RECORD + R_PID]
    call put_dec
    PUT ", parent "
    mov eax, [RECORD + R_PARENT]
    call put_dec
    PUT ", state "
    movzx eax, byte [RECORD + R_STATE]
    call put_dec
    PUT " (running), threads "
    mov eax, [RECORD + R_THREADS]
    call put_dec
    PUT " (in ring 3: "
    mov eax, [RECORD + R_USER_THREADS]
    call put_dec
    PUT "), children "
    mov eax, [RECORD + R_CHILDREN]
    call put_dec
    PUT ', name "'
    lea rsi, [RECORD + R_NAME]
    call put_cstr
    PUT '", CPU time '
    mov rax, [RECORD + R_CPU_TIME_MS]
    call put_dec
    PUT " ms, started at "
    mov rax, [RECORD + R_START_TIME_MS]
    call put_dec
    PUT " ms", 10
    call flush_line
    ; Its parent's record: neither its own nor a child's.
    mov edi, [RECORD + R_PARENT]
    lea rsi, [RECORD]
    mov edx, RECORD_SIZE
    mov eax, SYS_GET_PROCESS_INFO
    syscall
    mov LOCAL(0), rax
    mov ebx, 6
    cmp rax, E_NOT_PERMITTED
    jne .fail
    ; A buffer one byte short of a record.
    mov rdi, r12
    lea rsi, [RECORD]
    mov edx, RECORD_SIZE - 1
    mov eax, SYS_GET_PROCESS_INFO
    syscall
    mov LOCAL(1), rax
    mov ebx, 7
    cmp rax, E_INVALID_ARGUMENT
    jne .fail
    ; A buffer it may read but not write: its own code.
    mov rdi, r12
    lea rsi, [sc_demo_procinfo]
    mov edx, RECORD_SIZE
    mov eax, SYS_GET_PROCESS_INFO
    syscall
    mov LOCAL(2), rax
    mov ebx, 8
    cmp rax, E_BAD_ADDRESS
    jne .fail
    ; A PID no process has.
    mov edi, 60000
    lea rsi, [RECORD]
    mov edx, RECORD_SIZE
    mov eax, SYS_GET_PROCESS_INFO
    syscall
    mov LOCAL(3), rax
    mov ebx, 9
    cmp rax, E_NOT_FOUND
    jne .fail
    ; Its own PID with bit 32 set: PIDs are 32-bit.
    mov rdi, r12
    bts rdi, 32
    lea rsi, [RECORD]
    mov edx, RECORD_SIZE
    mov eax, SYS_GET_PROCESS_INFO
    syscall
    mov LOCAL(4), rax
    mov ebx, 10
    cmp rax, E_INVALID_ARGUMENT
    jne .fail
    PUT "sc-procinfo: refused: its parent's record "
    PUT_DEC LOCAL(0)
    PUT " (not permitted), a 63-byte buffer "
    PUT_DEC LOCAL(1)
    PUT ", a read-only buffer "
    PUT_DEC LOCAL(2)
    PUT ", PID 60000 "
    PUT_DEC LOCAL(3)
    PUT ", a PID above 32 bits "
    PUT_DEC LOCAL(4)
    PUT 10
    call flush_line
    xor edi, edi
    jmp exit_with
    FAIL_HANDLER "sc-procinfo"

; ---------------------------------------------------------------------------
; Demo 6: exit
; ---------------------------------------------------------------------------
sc_demo_exit:
    PROLOGUE
    PUT "sc-exit: calling exit(42) through SYSCALL; nothing after it may run", 10
    call flush_line
    mov edi, 42
    mov eax, SYS_EXIT
    syscall
    PUT "sc-exit: FAILED, exit() returned "
    PUT_DEC rax
    PUT 10
    call flush_line
    ud2

; ---------------------------------------------------------------------------
; Demo 7: numbers that are no system call
; ---------------------------------------------------------------------------
sc_demo_badcall:
    PROLOGUE
    mov edi, 2                      ; a bad channel, should a number ever reach write()
    mov eax, CALL_COUNT             ; the first number past the table
    syscall
    mov LOCAL(0), rax
    mov ebx, 1
    cmp rax, E_NO_SUCH_CALL
    jne .fail
    mov eax, 1000
    syscall
    mov LOCAL(1), rax
    mov ebx, 2
    cmp rax, E_NO_SUCH_CALL
    jne .fail
    mov rax, 0x100000000 + SYS_GETPID   ; getpid in the low 32 bits only
    syscall
    mov LOCAL(2), rax
    mov ebx, 3
    cmp rax, E_NO_SUCH_CALL
    jne .fail
    mov rax, 0x8000000000000000 + SYS_WRITE
    syscall
    mov LOCAL(3), rax
    mov ebx, 4
    cmp rax, E_NO_SUCH_CALL
    jne .fail
    mov rax, -1
    syscall
    mov LOCAL(4), rax
    mov ebx, 5
    cmp rax, E_NO_SUCH_CALL
    jne .fail
    mov eax, 1000
    int 0x80
    mov LOCAL(5), rax
    mov ebx, 6
    cmp rax, E_NO_SUCH_CALL
    jne .fail
    PUT "sc-badcall: refused as no such call: "
    PUT_DEC CALL_COUNT
    PUT " -> "
    PUT_DEC LOCAL(0)
    PUT ", 1000 -> "
    PUT_DEC LOCAL(1)
    PUT ", 0x100000002 -> "
    PUT_DEC LOCAL(2)
    PUT ", 0x8000000000000001 -> "
    PUT_DEC LOCAL(3)
    PUT ", 0xFFFFFFFFFFFFFFFF -> "
    PUT_DEC LOCAL(4)
    PUT " (SYSCALL); 1000 -> "
    PUT_DEC LOCAL(5)
    PUT " (INT 0x80)", 10
    call flush_line
    xor edi, edi
    jmp exit_with
    FAIL_HANDLER "sc-badcall"

; ---------------------------------------------------------------------------
; Demo 8: buffers that ring 3 may not use
; ---------------------------------------------------------------------------
sc_demo_badptr:
    PROLOGUE
    BAD_WRITE 0, KERNEL_DIRECT_MAP, 16
    BAD_WRITE 1, KERNEL_IMAGE, 16
    BAD_WRITE 2, 0, 16                       ; null
    BAD_WRITE 3, UNMAPPED_USER, 16
    ; From the last 8 bytes of its code pages into the unmapped page after them.
    lea rsi, [syscall_demos_end]
    add rsi, 4095
    and rsi, -4096
    sub rsi, 8
    BAD_WRITE 4, rsi, 16
    BAD_WRITE 5, USER_END - 8, 16            ; past the end of the user region
    BAD_WRITE 6, NON_CANONICAL, 16
    BAD_WRITE 7, -16, 32                     ; 0xFFFFFFFFFFFFFFF0: wraps past 2^64
    ; Kernel memory through INT 0x80.
    mov edi, CHANNEL_CONSOLE
    mov rsi, KERNEL_DIRECT_MAP
    mov edx, 16
    mov eax, SYS_WRITE
    int 0x80
    mov LOCAL(8), rax
    mov ebx, 9
    cmp rax, E_BAD_ADDRESS
    jne .fail
    ; A process record written into kernel memory.
    xor edi, edi
    mov rsi, KERNEL_DIRECT_MAP
    mov edx, RECORD_SIZE
    mov eax, SYS_GET_PROCESS_INFO
    syscall
    mov LOCAL(9), rax
    mov ebx, 10
    cmp rax, E_BAD_ADDRESS
    jne .fail
    PUT "sc-badptr: write() refused with -3 (bad address): kernel direct map "
    PUT_DEC LOCAL(0)
    PUT ", kernel image "
    PUT_DEC LOCAL(1)
    PUT ", null "
    PUT_DEC LOCAL(2)
    PUT ", unmapped user page "
    PUT_DEC LOCAL(3)
    PUT ", running off its code "
    PUT_DEC LOCAL(4)
    PUT 10
    call flush_line
    PUT "sc-badptr: past the user region "
    PUT_DEC LOCAL(5)
    PUT ", non-canonical "
    PUT_DEC LOCAL(6)
    PUT ", wrapping past 2^64 "
    PUT_DEC LOCAL(7)
    PUT "; kernel memory through INT 0x80 "
    PUT_DEC LOCAL(8)
    PUT "; get_process_info() into kernel memory "
    PUT_DEC LOCAL(9)
    PUT 10
    call flush_line
    PUT "sc-badptr: all 10 refused; this line comes from a valid buffer after them", 10
    call flush_line
    xor edi, edi
    jmp exit_with
    FAIL_HANDLER "sc-badptr"

syscall_demos_end:
