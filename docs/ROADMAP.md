# VALKRYIE OS — Development Roadmap

**Priorities**
- **P0, essential.** The demo fails without it.
- **P1, important.** Planned; cut it if the schedule slips.
- **P2, stretch.** Only if we are ahead; otherwise it waits until after the prototype.

**Status values:** Not started · In progress · Done · Cut

**Definition of done:** builds with zero warnings (`-Werror`), the behaviour is
*observed* in QEMU (serial log, boot test, or a screenshot confirmed by the user),
and the evidence is noted in the task row. An interface or a document alone does
**not** count as done.

## Status summary

| Phase | Scope | Status |
|---|---|---|
| 0 | Repository, architecture, roadmap, environment audit | Done. Toolchain installation is carried into Day 1 (1.1, 1.2) |
| Day 1 | Environment, bootloader, first bootable kernel | In progress (1.1, 1.2 done) |
| Day 2 | Kernel init, terminal output, foundational services | Not started |
| Day 3 | Keyboard, framebuffer, interactive terminal | Not started |
| Day 4 | Physical memory, exceptions, interrupt handling | Not started |
| Day 5 | Shell and system commands | Not started |
| Day 6 | Graphical environment and desktop | Not started |
| Day 7 | Integration, testing, docs, ISO | Not started |

> **Dependency fix.** In the original plan the keyboard (Day 3) comes before
> interrupt handling (Day 4), but an IRQ-driven keyboard needs the IDT and the remapped
> PIC. So the **minimal** IDT, exception stubs and PIC remap move into Day 2, as
> part of "foundational kernel services". Day 4 completes exception handling
> (diagnostics, page faults, double fault/TSS) and adds the timer.

---

## Day 1 — Environment configuration, bootloader integration, first bootable kernel

| ID | Task | P | Status |
|---|---|---|---|
| 1.1 | Install WSL Ubuntu and the packages in [ENVIRONMENT.md](ENVIRONMENT.md) | P0 | Done 2026-12-06: Ubuntu 24.04.5; apt installed all 15 packages, no errors; versions in ENVIRONMENT.md |
| 1.2 | Build the `x86_64-elf` toolchain (`scripts/build-toolchain.sh`); `make check-toolchain` passes | P0 | Done 2026-12-06: GCC 15.2.0 + binutils 2.45, both signatures good; `make check-toolchain` exit 0 with the no-red-zone libgcc; smoke test 16/16 (QEMU boots a GRUB ISO to serial, GDB attaches) |
| 1.3 | Multiboot2 header; 32-bit `_start`: boot stack, magic check, CPUID long-mode check | P0 | Not started |
| 1.4 | Boot page tables, PAE, EFER.LME, PG; 64-bit GDT; far jump; jump to the higher half | P0 | Not started |
| 1.5 | `kmain` + serial COM1 output; `make iso`, `make run` | P0 | Not started |
| 1.6 | C++ runtime support: `memcpy/memset/memmove/memcmp`, `__cxa_pure_virtual`, halt loop | P0 | Not started |
| 1.7 | `make test`: headless boot test (serial marker + `isa-debug-exit`) | P0 | Not started |
| 1.8 | VS Code WSL extension + IntelliSense config for the cross compiler | P1 | Not started |

**Exit criteria:** `grub-file --is-x86-multiboot2` passes; a banner printed from 64-bit C++ appears on serial; `make test` passes.

## Day 2 — Kernel initialization, terminal output, foundational kernel services

| ID | Task | P | Status |
|---|---|---|---|
| 2.1 | Kernel logger with formatting (`%s %c %d %u %x %p`) fanned out to sinks | P0 | Not started |
| 2.2 | VGA text console: colours, scrolling, hardware cursor | P0 | Not started |
| 2.3 | Multiboot2 parser: memory map, cmdline, bootloader name, framebuffer, modules; print the memory map | P0 | Not started |
| 2.4 | `panic()` / `VALK_ASSERT` with register dump | P0 | Not started |
| 2.5 | Kernel GDT replacing the boot GDT | P0 | Not started |
| 2.6 | IDT + exception stubs 0–31 (report and halt) | P0 | Not started |
| 2.7 | PIC remap to 32–47, all lines masked; IRQ registration and dispatch | P0 | Not started |
| 2.8 | Host unit-test harness (`tests/unit/`) covering formatting and string utilities | P1 | Not started |

**Exit criteria:** the banner and memory map appear on VGA and serial; a deliberate `ud2` reports #UD and halts with no triple fault.

## Day 3 — Keyboard driver, framebuffer output, interactive terminal

| ID | Task | P | Status |
|---|---|---|---|
| 3.1 | PS/2 keyboard on IRQ1: scancode set 1, Shift/Ctrl/Caps, US layout, event ring buffer | P0 | Not started |
| 3.2 | Multiboot2 framebuffer request (1024×768×32) + framebuffer driver (pitch/format aware) | P0 | Not started |
| 3.3 | 8×16 bitmap font (license recorded) + framebuffer text console | P0 | Not started |
| 3.4 | Console backend switch VGA → framebuffer; serial mirror kept | P0 | Not started |
| 3.5 | Interactive terminal: echo, backspace, enter, scrolling | P0 | Not started |
| 3.6 | Fall back to VGA text if GRUB provides no framebuffer | P1 | Not started |

**Exit criteria:** text typed in the QEMU window appears on the framebuffer console, and serial mirrors the output.

## Day 4 — Basic physical memory management, CPU exceptions, interrupt handling

| ID | Task | P | Status |
|---|---|---|---|
| 4.1 | PMM bitmap allocator; reserve low 1 MiB, kernel, boot info, modules, framebuffer | P0 | Not started |
| 4.2 | PIT at 100 Hz: tick counter, uptime, `sleep_ms` | P0 | Not started |
| 4.3 | Full exception reports: names, error codes, #PF CR2 decode, RIP/RSP | P0 | Not started |
| 4.4 | TSS + IST1 stack for #DF | P1 | Not started |
| 4.5 | VMM: map/unmap 4 KiB pages, direct map at `0xFFFF800000000000` | P1 | Not started |
| 4.6 | Kernel heap (first-fit) + `operator new/delete` | P1 | Not started |
| 4.7 | Host unit tests for the PMM bitmap and the heap | P1 | Not started |

**Exit criteria:** reported total and free memory match QEMU `-m`; an allocate/free stress test passes; a deliberate #PF reports the faulting address.

## Day 5 — Custom command-line shell and system commands

| ID | Task | P | Status |
|---|---|---|---|
| 5.1 | System service API (`include/sys/`) used by `userspace/` | P0 | Not started |
| 5.2 | Line editor, tokenizer, command table | P0 | Not started |
| 5.3 | Commands: `help clear echo version meminfo uptime cpuinfo reboot halt` | P0 | Not started |
| 5.4 | History (↑/↓) and cursor movement (←/→) | P1 | Not started |
| 5.5 | VFS + ramfs + initrd (USTAR module) → `ls`, `cat` | P1 | Not started |
| 5.6 | `date` via CMOS RTC | P1 | Not started |
| 5.7 | Kernel threads + round-robin scheduler; `ps` | P1 | Not started |

`reboot` uses the keyboard-controller reset (`0x64 ← 0xFE`). `halt` uses QEMU's ACPI
port (`0x604 ← 0x2000`); that only works in QEMU, and real ACPI is P2.

**Exit criteria:** every P0 command demonstrated in QEMU; unknown commands report an error; 100+ consecutive commands run without corruption.

## Day 6 — Basic graphical environment and desktop interface

| ID | Task | P | Status |
|---|---|---|---|
| 6.1 | UI mockup (Claude Design): palette, layout, metrics | P0 | Not started |
| 6.2 | Surface + primitives: fill, rect, line, blit, text, clipping | P0 | Not started |
| 6.3 | Desktop: wallpaper, taskbar with uptime/clock, terminal window hosting the shell | P0 | Not started |
| 6.4 | Double-buffered compositor (back buffer from contiguous PMM frames) | P1 | Not started |
| 6.5 | Window manager: z-order, focus, decorations, keyboard window switching | P1 | Not started |
| 6.6 | PS/2 mouse, cursor, window dragging | P1 | Not started |
| 6.7 | Second application window (system monitor) | P2 | Not started |

**Exit criteria:** the desktop renders at the reported resolution and the shell is usable in the terminal window.

## Day 7 — Integration, testing, debugging, documentation, bootable ISO

| ID | Task | P | Status |
|---|---|---|---|
| 7.1 | Boot test suite covers each subsystem milestone (`make test`) | P0 | Not started |
| 7.2 | Bug bash: every command, sustained typing, long uptime | P0 | Not started |
| 7.3 | Release ISO from a clean checkout (`make clean iso`) | P0 | Not started |
| 7.4 | Docs: README status, architecture deviations, known limitations | P0 | Not started |
| 7.5 | Demo script | P1 | Not started |
| 7.6 | UEFI boot via OVMF | P2 | Not started |

**Exit criteria:** a fresh clone plus the documented commands produce an ISO that boots in QEMU to the shell and desktop.

---

## Feature classification

| Priority | Features |
|---|---|
| **P0** | Multiboot2 boot + long-mode switch + higher-half kernel · serial log · VGA text and framebuffer consoles · GDT/IDT/exceptions · PIC + PIT · PS/2 keyboard · PMM · in-kernel shell with system commands · basic desktop with terminal window · bootable ISO · headless boot test |
| **P1** | TSS/IST · VMM + direct map · kernel heap · kernel threads + preemptive scheduler · VFS + ramfs + initrd · shell history/editing, `ls`/`cat`/`date`/`ps` · double buffering · window manager · PS/2 mouse · host unit tests |
| **P2** | Ring 3 processes, `int 0x80` syscalls, ELF loader · per-process address spaces · ATA PIO + FAT16 · APIC · UEFI boot · second GUI app |
| **Out of scope** | SMP, networking, USB, sound, full ACPI, swap, dynamic linking, real-hardware validation, security hardening |

Realistic outcome for 7 days: all P0 items and some P1 items. P2 items are
listed so the architecture leaves room for them, not as commitments.

## Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Cross-compiler build fails or is slow | Blocks Day 1 | `make CROSS=` fallback to host GCC with identical flags |
| Triple fault during the long-mode switch | No output | `make run QEMU_EXTRA="-d int,cpu_reset"`, `-no-reboot`, early serial, GDB |
| GDB confused by the 32→64-bit mode change | Slower debugging | Hardware-break on 64-bit code, then reconnect with `set architecture i386:x86-64` |
| GRUB does not set a framebuffer mode | Day 3 blocked | Check the Multiboot2 tag; VGA text fallback (3.6) |
| GUI scope overruns | Weak demo | P0 desktop is static and keyboard-driven; mouse and WM are P1 |
| Builds slow on `/mnt/c` | Slow iteration | Resolved 2026-12-06: the canonical repo is on ext4 (`/home/moksh/VALKRYIE-OS`) |

## Changelog

- 2026-12-06 — Day 1 tasks 1.1 and 1.2 done: Ubuntu packages installed; `x86_64-elf` toolchain (GCC 15.2.0, binutils 2.45) built with signatures checked; `make check-toolchain` and a QEMU/GRUB/GDB smoke test pass. Canonical repo moved to `/home/moksh/VALKRYIE-OS`; CLAUDE.md and ENVIRONMENT.md updated. No kernel code yet.
- 2026-12-05 — Phase 0: repository structure, build configuration (Makefile, linker script, GRUB config, toolchain script), architecture, roadmap, environment audit. No kernel code yet.
