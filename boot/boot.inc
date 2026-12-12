; VALKRYIE OS — constants of the bootstrap (boot/entry32.asm, boot/entry64.asm)
;
; Each value mirrors one defined elsewhere, named in its comment. The boot tests
; check the ones a mismatch would break (tests/boot/boot_test.sh, ROADMAP X.1).

%ifndef VALK_BOOT_INC
%define VALK_BOOT_INC

; Memory layout (linker/kernel.ld).
KERNEL_VIRT_BASE     equ 0xFFFFFFFF80000000 ; KERNEL_VIRT_BASE
PAGE_SIZE            equ 4096

; The direct map of physical memory (include/memory/phys_map.hpp).
DIRECT_MAP_BASE      equ 0xFFFF800000000000 ; kPhysMapOffset
DIRECT_MAP_GIB       equ 4                  ; kPhysMapLimit, in GiB

; Selectors of boot_gdt (boot/entry32.asm); the kernel GDT keeps them
; (kKernelCodeSelector, kKernelDataSelector in include/core/gdt.hpp).
KERNEL_CODE_SELECTOR equ 0x08               ; entry 1: 64-bit code
KERNEL_DATA_SELECTOR equ 0x10               ; entry 2: data

; Stacks.
BOOT_STACK_SIZE      equ 4096               ; the bootstrap's own, in .boot.bss
KERNEL_STACK_SIZE    equ 16384              ; CLAUDE.md: kernel stacks are 16 KiB

; COM1 (drivers/serial/uart16550.cpp).
COM1_DATA            equ 0x3F8              ; THR
COM1_LINE_STATUS     equ 0x3FD              ; LSR
LSR_THR_EMPTY        equ 0x20               ; kLsrThrEmpty
SERIAL_MAX_POLLS     equ 1000000            ; kMaxStatusPolls

; isa-debug-exit (drivers/qemu/debug_exit.cpp, include/drivers/qemu_debug_exit.hpp).
DEBUG_EXIT_PORT      equ 0xF4               ; kDebugExitPort
DEBUG_EXIT_FAILURE   equ 0x11               ; DebugExitCode::kFailure: QEMU status 35

; VGA text mode (include/drivers/vga_text.hpp).
VGA_TEXT_BUFFER      equ 0xB8000            ; kTextBufferPhys
VGA_COLUMNS          equ 80                 ; kColumns
VGA_CELL_COUNT       equ VGA_COLUMNS * 25   ; kCellCount
VGA_BLANK_CELL       equ 0x0720             ; space, light grey on black (kDefaultAttribute)
VGA_ATTR_ERROR       equ 0x0C               ; light red on black

%endif
