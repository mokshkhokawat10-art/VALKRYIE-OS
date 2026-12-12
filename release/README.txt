VALKRYIE OS — x86_64 release image
==================================

VALKRYIE is an experimental hobby operating system written from scratch in
freestanding C++20 and NASM. It is a learning project: it is not stable or
secure, and it is not meant for real data. Try it in a virtual machine.

Files
-----
  valkryie-<version>-x86_64.iso  bootable CD/USB image (GRUB 2, Multiboot2)
  valkryie.elf                   the kernel with debug symbols (for GDB)
  BUILDINFO.txt                  source commit, build date, tool versions,
                                 and the firmware the image boots on
  SHA256SUMS                     check with: sha256sum -c SHA256SUMS
  LICENSE.txt                    MIT

Requirements
------------
  - An x86_64 CPU (64-bit long mode). A 32-bit-only CPU stops with a message.
  - 256 MiB of RAM, as `make run` gives QEMU (smaller amounts are untested).
  - BIOS firmware, or UEFI firmware when BUILDINFO.txt says "BIOS and UEFI".
    UEFI Secure Boot must be off: the image's boot loader is not signed.
  - A PS/2 keyboard (and a PS/2 mouse for the desktop); USB keyboards work
    where the firmware emulates PS/2. QEMU provides both.
  - A linear framebuffer for the desktop (GRUB sets 1024x768x32 when it can);
    without one the system runs its shell on the VGA text screen.

Running in QEMU
---------------
  BIOS:  qemu-system-x86_64 -m 256M -cdrom valkryie-<version>-x86_64.iso -serial stdio
  UEFI:  qemu-system-x86_64 -m 256M -serial stdio \
           -drive if=pflash,format=raw,unit=0,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
           -drive if=pflash,format=raw,unit=1,file=ovmf_vars.fd \
           -cdrom valkryie-<version>-x86_64.iso
         (ovmf_vars.fd: a writable copy of /usr/share/OVMF/OVMF_VARS_4M.fd)

The kernel log goes to the first serial port. At the GRUB menu (hold Shift or
Esc) "VALKRYIE OS (text console)" boots without the graphical desktop.

Using it
--------
  Desktop: the Start button (or Ctrl+Esc) opens the start menu with the
  Terminal, System Monitor and About. Drag windows by their title bar, resize
  the terminal from its edges and corners, Alt+Tab switches windows, Alt+F4
  closes an application window.
  Shell: type "help" for the commands; "run monitor" and "run about" start the
  applications from the terminal; "shutdown" powers off.

Source and documentation: README.md, docs/ARCHITECTURE.md and docs/ROADMAP.md
in the source tree.
