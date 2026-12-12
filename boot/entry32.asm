; VALKRYIE OS — 32-bit kernel entry point and the switch to long mode
;
; GRUB jumps to _start in 32-bit protected mode with paging and interrupts off,
; EAX = Multiboot2 magic (0x36D76289) and EBX = physical address of the boot
; information (docs/ARCHITECTURE.md §3). ESP, GDTR and the EFLAGS bits other
; than IF and VM are undefined, so _start sets them before it uses them.
;
; This code runs at its physical address (linker/kernel.ld links .boot and
; .boot.bss at virtual = physical). It is 32-bit code inside the 64-bit object.
;
; Register contract up to kmain (ROADMAP X.2): from its first instructions
; _start keeps the Multiboot2 magic in EDI and the boot-information address in
; ESI, because CPUID and RDMSR overwrite EAX, EBX and EDX, and EDI and ESI carry
; kmain's two arguments in the x86-64 System V ABI. Every routine here
; preserves EDI and ESI.

bits 32

%include "boot/boot.inc"

extern long_mode_entry              ; boot/entry64.asm

CR0_PG          equ 1 << 31         ; paging
CR4_PAE         equ 1 << 5          ; physical address extension, required by long mode
MSR_EFER        equ 0xC0000080
EFER_LME        equ 1 << 8          ; long mode enable
TABLE_FLAGS     equ 0x03            ; PML4 and PDPT entries: present, writable
PAGE_2M_FLAGS   equ 0x83            ; PD entries: present, writable, 2 MiB page (PS)
PAGE_2M         equ 0x200000
PD_ENTRIES      equ 512             ; one PD maps 512 x 2 MiB = 1 GiB
PML4_INDEX_HIGH equ (KERNEL_VIRT_BASE >> 39) & 0x1FF   ; 511
PDPT_INDEX_HIGH equ (KERNEL_VIRT_BASE >> 30) & 0x1FF   ; 510
PML4_INDEX_DIRECT equ (DIRECT_MAP_BASE >> 39) & 0x1FF  ; 256
BOOT_TABLE_COUNT equ 4 + DIRECT_MAP_GIB ; PML4, 3 PDPTs, the PDs

section .boot.bss nobits alloc noexec write align=4096

; The boot page tables (filled in by _start) and the bootstrap's stack. The
; tables are contiguous: _start zeroes them in one pass.
boot_pml4:
    resb PAGE_SIZE
boot_pdpt_low:
    resb PAGE_SIZE
boot_pdpt_high:
    resb PAGE_SIZE
boot_pdpt_direct:
    resb PAGE_SIZE
boot_pd:                            ; DIRECT_MAP_GIB page directories, 1 GiB each
    resb DIRECT_MAP_GIB * PAGE_SIZE
boot_stack_bottom:
    resb BOOT_STACK_SIZE
global boot_stack_top
boot_stack_top:

section .boot.rodata progbits alloc noexec nowrite align=8

; Flat segments, ring 0. The code segment is 64-bit (L = 1, which requires
; D = 0). The accessed bit is preset (0x9B, 0x93) so the CPU never writes to
; the table. kmain replaces this GDT with the kernel's own (kernel/core/gdt.cpp,
; ROADMAP 2.5), which keeps these two selectors.
boot_gdt:
    dq 0                            ; null descriptor
    dq 0x00AF9B000000FFFF           ; 0x08: 64-bit code, execute/read
    dq 0x00CF93000000FFFF           ; 0x10: data, read/write
boot_gdt_end:

; lgdt reads 6 bytes in 32-bit mode (limit, low half of the base) and 10 bytes
; in 64-bit mode, so the one descriptor serves both.
boot_gdt_descriptor:
    dw boot_gdt_end - boot_gdt - 1  ; limit
    dq boot_gdt                     ; base (physical; also its identity-mapped address)

; tests/boot/boot_test.sh expects this text exactly.
no_long_mode_message:
    db 'PANIC: this CPU has no long mode; VALKRYIE needs an x86_64 CPU', 0

section .boot.text progbits alloc exec nowrite align=16

global _start:function
_start:
    cli                             ; GRUB clears IF already; do not depend on it
    mov edi, eax                    ; Multiboot2 magic
    mov esi, ebx                    ; boot information, physical address
    mov esp, boot_stack_top

    push 0                          ; EFLAGS := 0 (bit 1 reads as 1): DF = 0 for
    popfd                           ; rep stos and the C++ ABI, IF stays 0

    ; Long mode: leaf 0x80000000 reports the highest extended leaf, which must
    ; reach 0x80000001, whose EDX bit 29 is LM. The same check as
    ; valk::arch::cpu_has_long_mode() (include/arch/x86/cpuid.hpp). CPUID itself
    ; is not probed (EFLAGS.ID): the kernel targets i686 and later CPUs, which
    ; all have it, as does every QEMU CPU model. Every long-mode CPU has PAE.
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb no_long_mode
    mov eax, 0x80000001
    cpuid
    test edx, 1 << 29
    jz no_long_mode

    ; Boot mapping (ARCHITECTURE.md §3, §4), 2 MiB pages:
    ; - physical 0-1 GiB at the same virtual addresses, because the next
    ;   instructions keep running at their physical addresses once paging is on;
    ; - physical 0-1 GiB at KERNEL_VIRT_BASE, where the kernel is linked;
    ; - physical 0-4 GiB at DIRECT_MAP_BASE, the direct map that phys_to_virt()
    ;   uses: it reaches the framebuffer and other MMIO below 4 GiB.
    ; The page directories are shared; the first one maps physical 0-1 GiB:
    ;   PML4[0]   -> boot_pdpt_low[0]      -> boot_pd
    ;   PML4[511] -> boot_pdpt_high[510]   -> boot_pd
    ;   PML4[256] -> boot_pdpt_direct[0-3] -> boot_pd + 0-3 pages
    ; GRUB zero-fills .boot.bss; the tables are zeroed here anyway, so that the
    ; mapping does not depend on the loader. Nothing is mapped at or above
    ; 4 GiB, so only the low dword of each entry is written.
    push edi
    mov edi, boot_pml4
    xor eax, eax
    mov ecx, BOOT_TABLE_COUNT * PAGE_SIZE / 4
    rep stosd
    pop edi

    mov dword [boot_pml4 + 0 * 8], boot_pdpt_low + TABLE_FLAGS
    mov dword [boot_pml4 + PML4_INDEX_HIGH * 8], boot_pdpt_high + TABLE_FLAGS
    mov dword [boot_pml4 + PML4_INDEX_DIRECT * 8], boot_pdpt_direct + TABLE_FLAGS
    mov dword [boot_pdpt_low + 0 * 8], boot_pd + TABLE_FLAGS
    mov dword [boot_pdpt_high + PDPT_INDEX_HIGH * 8], boot_pd + TABLE_FLAGS

    mov ebx, boot_pdpt_direct       ; entry i -> page directory i
    mov eax, boot_pd + TABLE_FLAGS
    mov ecx, DIRECT_MAP_GIB
.fill_pdpt_direct:
    mov [ebx], eax
    add eax, PAGE_SIZE
    add ebx, 8
    loop .fill_pdpt_direct

    mov ebx, boot_pd                ; the page directories are contiguous:
    mov eax, PAGE_2M_FLAGS          ; entry i maps physical i * 2 MiB
    mov ecx, DIRECT_MAP_GIB * PD_ENTRIES
.fill_pd:
    mov [ebx], eax
    add eax, PAGE_2M
    add ebx, 8
    loop .fill_pd

    ; Long mode: PAE, the PML4, EFER.LME, then paging. With CR0.PG set the CPU
    ; is in compatibility mode (EFER.LMA = 1), still running this 32-bit code.
    mov eax, cr4
    or eax, CR4_PAE
    mov cr4, eax
    mov eax, boot_pml4
    mov cr3, eax
    mov ecx, MSR_EFER
    rdmsr
    or eax, EFER_LME
    wrmsr
    mov eax, cr0
    or eax, CR0_PG
    mov cr0, eax

    ; The far jump loads the 64-bit code segment: 64-bit mode from its target.
    lgdt [boot_gdt_descriptor]
    jmp KERNEL_CODE_SELECTOR:long_mode_entry

; The CPU cannot run the kernel: the error goes to the screen and to COM1, then
; the failure status to isa-debug-exit, as panic() does, and the CPU halts.
; Paging is never enabled on this path.
no_long_mode:
    mov ebx, no_long_mode_message
    call vga_show_error
    mov ebx, no_long_mode_message
    call serial_write_line
no_long_mode_exit:                  ; the boot tests stop here
    mov al, DEBUG_EXIT_FAILURE
    out DEBUG_EXIT_PORT, al         ; QEMU exits with status 35 if the device exists
no_long_mode_halt:
    cli
    hlt
    jmp no_long_mode_halt

; Clears the VGA text screen and writes the NUL-terminated string at EBX on row
; 0 in light red, up to the end of the row. Paging is off: the buffer is at its
; physical address. Clobbers EAX, EBX, ECX; preserves EDI and ESI.
vga_show_error:
    push edi
    mov edi, VGA_TEXT_BUFFER
    mov ecx, VGA_CELL_COUNT
    mov ax, VGA_BLANK_CELL
    rep stosw                       ; DF = 0 since _start
    mov edi, VGA_TEXT_BUFFER
    mov ah, VGA_ATTR_ERROR
.next:
    mov al, [ebx]
    test al, al
    jz .done
    cmp edi, VGA_TEXT_BUFFER + VGA_COLUMNS * 2
    jae .done
    mov [edi], ax
    add edi, 2
    inc ebx
    jmp .next
.done:
    pop edi
    ret

; Writes the NUL-terminated string at EBX to COM1, then CR LF. The UART is not
; programmed: QEMU's 16550 transmits without it, and on real hardware the
; firmware's settings apply (real-hardware validation is out of scope,
; ROADMAP). Clobbers EAX, EBX, ECX, EDX; preserves EDI and ESI.
serial_write_line:
.next:
    mov al, [ebx]
    test al, al
    jz .end
    call serial_write_byte
    inc ebx
    jmp .next
.end:
    mov al, 13
    call serial_write_byte
    mov al, 10
    jmp serial_write_byte

; Writes AL to COM1 once the transmitter takes a byte. Like the UART driver
; (Uart16550::write_byte), it gives up after SERIAL_MAX_POLLS line-status reads
; and drops the byte, so a dead UART cannot hang the bootstrap. Without a UART
; the port reads 0xFF and the byte goes nowhere. Clobbers EAX, ECX, EDX.
serial_write_byte:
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
