; VALKRYIE OS — the ring-3 applications in the kernel image (ROADMAP 8.5B,
; ARCHITECTURE.md §9). The C++ side is user_apps.cpp.
;
; Each application is a flat binary from the user-space build, <name>.bin:
; userspace/apps/<name>.cpp linked after crt0 and with the user-space library
; by linker/user.ld, to run at user::kCodeBase with its entry at offset 0. The
; Makefile assembles this file with NASM's include path at those binaries, and
; makes it depend on them. INCBIN copies each into .rodata unchanged: to the
; kernel an application is data, which spawn_flat() copies into a new address
; space.
;
; user_app_records holds one record per application, four quadwords: name,
; name length, image, image size (AppRecord in user_apps.cpp, which checks the
; size). user_app_count is the number of records.
;
; A new application needs its source file in userspace/apps/, which the
; Makefile finds, and its name in the APPS line at the end.

bits 64
default rel

global user_app_records
global user_app_count

; APPS name, ...: the table and, after it, each name and image.
%macro APPS 1-*
    align 8
user_app_count:
    dq %0
user_app_records:
    %rep %0
    dq app_name_%1, app_name_%1_end - app_name_%1, app_image_%1, app_image_%1_end - app_image_%1
    %rotate 1
    %endrep
    %rep %0
    %defstr APP_NAME_TEXT %1
    %strcat APP_IMAGE_FILE APP_NAME_TEXT, ".bin"
app_name_%1:
    db APP_NAME_TEXT
app_name_%1_end:
    align 16
app_image_%1:
    incbin APP_IMAGE_FILE
app_image_%1_end:
    %rotate 1
    %endrep
%endmacro

section .rodata progbits alloc noexec nowrite align=16

APPS hello, getpid, uptime, yield, procinfo, exit, errors, abort
