# VALKRYIE OS

> [!WARNING]
> **VALKRYIE is an experimental hobby operating system.** It is a learning and
> research project. It is not stable or secure and is not meant for real hardware
> or real data. Run it in QEMU.

VALKRYIE is an operating system for x86_64, written from scratch in freestanding
C++20 and NASM assembly. GRUB 2 boots it through Multiboot2 from BIOS or UEFI
firmware; its own bootstrap switches from 32-bit protected mode to 64-bit long
mode and runs a higher-half monolithic kernel. It boots to a graphical desktop
with a terminal running its shell, a System Monitor and an About window, or to a
full-screen text shell.

## Status

Version **0.1.0**, the result of a seven-day prototype sprint
([docs/ROADMAP.md](docs/ROADMAP.md)), on branch `x86_64-migration`.

| Stage | State |
|---|---|
| Day 1: first bootable 32-bit kernel; x86_64 migration (X.1) | Done and tested |
| X.2 and Days 2–6: kernel, drivers, memory, threads, shell, desktop | Implemented and committed (Days 3–6: `2a1f58b`, `16070c2`, `158e5b7`, `9038201`). They build with zero warnings, but the boot test suite has not been run since X.1, and Days 3–6 have **never been booted** |
| Day 7: integration, release build, documentation, UEFI | Implemented and committed (`1a85eed`); **not run or tested** |
| Release image 0.1.0 | Generated 2026-12-12 from `1a85eed`, built for BIOS and UEFI (both El Torito boot entries present); **not booted yet**, not published |

"Not run" is literal: the boot test suite (`make test`) and QEMU boots of Days
3–7 are in the verification backlog in [docs/ROADMAP.md](docs/ROADMAP.md). Expect bugs.

### Release 0.1.0

`make release REQUIRE_UEFI=1` at commit `1a85eed` produced, in the local build
directory (`build/` is not in git, and nothing has been uploaded):

```
build/release/valkryie-0.1.0-x86_64/
├── valkryie-0.1.0-x86_64.iso   13,807,616 bytes, BIOS + UEFI
├── valkryie.elf                kernel with debug symbols
├── README.txt  LICENSE.txt  BUILDINFO.txt
└── SHA256SUMS                  ISO: ffb0aac2c021b325872a28be1883204ee14e29c9d1bd6968f2d0ca976eaccf97
```

The image's El Torito catalog has a BIOS entry (GRUB `i386-pc`) and a UEFI entry
(GRUB `x86_64-efi`, `/efi.img`). Run `make release` again to rebuild it; whether
the rebuild is bit-for-bit identical has not been checked. Details:
[docs/RELEASE.md](docs/RELEASE.md).

## Features

| Area | What there is |
|---|---|
| Boot | GRUB 2, Multiboot2, 32-bit entry, own long-mode switch, higher-half kernel at `0xFFFFFFFF80000000`; BIOS, and UEFI when the ISO carries GRUB's EFI loader |
| CPU | GDT + TSS (double fault on its own stack), IDT, exception reports with a register dump, 8259 PIC, PIT at 100 Hz |
| Memory | Bitmap frame allocator (RAM below 4 GiB), kernel page tables with a 4 GiB direct map and per-section permissions (NX, W^X), kernel heap |
| Threads | Kernel threads, preemptive round-robin scheduler (10 ms), sleeping, wait queues with timeouts |
| Drivers | Serial COM1 (kernel log), VGA text, linear framebuffer, PS/2 keyboard and mouse, CMOS RTC, reboot and power off |
| Files | VFS with an in-memory filesystem, filled at boot from an initrd (USTAR) |
| Shell | Line editing and history; `help`, `clear`, `echo`, `version`, `meminfo`, `uptime`, `date`, `cpuinfo`, `ps`, `programs`, `run`, `sleep`, `ls`, `cat`, `pwd`, `cd`, `mkdir`, `touch`, `reboot`, `shutdown` |
| Desktop | Double-buffered compositor with dirty rectangles; window manager (move, resize, minimize, maximize, close, focus, Alt+Tab); wallpaper, icons, taskbar with clock and CPU/RAM use, start menu; resizable terminal window with a blinking cursor; System Monitor and About applications |

The shell and the applications use only a system service API
(`include/sys/`) shaped like future system calls, though everything runs in ring 0
for now ([docs/ARCHITECTURE.md §9](docs/ARCHITECTURE.md)).

## Boot requirements

- An **x86_64 CPU**. A CPU without long mode stops with a message.
- **256 MiB of RAM** (what `make run` gives QEMU; smaller amounts are untested).
  Only RAM below 4 GiB is used.
- **Firmware:** BIOS, or UEFI with **Secure Boot off** (the boot loader is not
  signed). UEFI needs an ISO built with GRUB's `x86_64-efi` platform
  (`grub-efi-amd64-bin`); `make iso` says which kind it built.
- **Display:** a linear framebuffer (GRUB asks for 1024×768×32) for the desktop.
  Without one, on BIOS, the shell runs on the VGA text screen. The kernel log
  always goes to the first serial port.
- **Input:** a PS/2 keyboard (and a PS/2 mouse for the desktop), or USB devices
  that the firmware emulates as PS/2. QEMU provides both.
- Tested target: QEMU's `qemu-system-x86_64`, CPU model `qemu64`. Real hardware
  is out of scope.

## Building

Linux, or Windows 11 with WSL2 (Ubuntu 24.04). Install the tools, then build the
cross compiler once:

```bash
sudo apt install build-essential bison flex libgmp3-dev libmpc-dev libmpfr-dev \
                 texinfo libisl-dev wget nasm qemu-system-x86 gdb \
                 grub-pc-bin grub-common xorriso mtools
sudo apt install grub-efi-amd64-bin ovmf   # optional: UEFI image and UEFI firmware for QEMU
bash scripts/build-toolchain.sh             # x86_64-elf binutils + GCC into ~/opt/cross
export PATH="$HOME/opt/cross/bin:$PATH"
make check-toolchain
```

| Command | Result |
|---|---|
| `make` | `build/valkryie.elf`, the kernel |
| `make iso` | `build/valkryie.iso`: BIOS, plus UEFI if GRUB's `x86_64-efi` platform is installed |
| `make release` | `build/release/valkryie-0.1.0-x86_64/`: the ISO, kernel symbols, README, BUILDINFO, SHA256SUMS ([docs/RELEASE.md](docs/RELEASE.md)) |
| `make test` | Portability checks, then the headless boot tests |
| `make clean` | Removes `build/` |

Details of the environment: [docs/ENVIRONMENT.md](docs/ENVIRONMENT.md).

## Running

```bash
make run        # BIOS (SeaBIOS) in QEMU; serial log in the terminal
make run-uefi   # UEFI (OVMF) in QEMU; needs the UEFI-capable ISO and the ovmf package
make debug      # paused, with a GDB stub on :1234
```

Or boot a release image directly:
`qemu-system-x86_64 -m 256M -serial stdio -cdrom valkryie-0.1.0-x86_64.iso`.

The GRUB menu is hidden; hold Shift or Esc while GRUB starts for **"VALKRYIE OS
(text console)"**, which skips the desktop. On the desktop, Ctrl+Esc opens the start
menu, Alt+Tab switches windows and Alt+F4 closes an application window; in the
shell, `help` lists the commands and `run monitor` opens the System Monitor. A guided
tour: [docs/DEMO.md](docs/DEMO.md).

## Limitations

- **Days 3–7 have never been booted** (see Status), on BIOS or on UEFI.
- Everything, applications included, runs in **ring 0** as kernel threads: there
  are no processes, no address-space isolation and no system calls yet.
- One CPU; no APIC, ACPI, USB, disks, networking or sound.
- Files live in memory only and are lost at reboot.
- RAM and framebuffers above 4 GiB are not used; the kernel is fixed at 1 MiB
  physical. UEFI runtime services are not used (power off uses QEMU's ports).
- The terminal window can be resized but not closed, and does not re-wrap lines
  when resized. The desktop runs at the resolution GRUB sets.
- Release builds aim to be reproducible (`SOURCE_DATE_EPOCH`); that has not been
  verified.

## Repository structure

```
VALKRYIE/
├── boot/            Multiboot2 header, 32-bit entry, long-mode switch, grub.cfg
├── kernel/          core (kmain, log, panic, GDT), memory, interrupts, process,
│                    boot info, console, terminal, time, services (system service API)
├── drivers/         serial, VGA, framebuffer, PS/2 keyboard and mouse, PIT, RTC, power
├── filesystem/      VFS, ramfs, initrd
├── gui/             surfaces, display, window manager, desktop, terminal window
├── userspace/       shell, System Monitor, About (system service API only)
├── include/         headers (arch, lib, sys = the service API, subsystems)
├── initrd/          files packed into the initrd
├── release/         files copied into release builds
├── linker/          kernel.ld
├── scripts/         build-toolchain.sh, release.sh
├── tests/           compile-time tests, QEMU boot tests
├── docs/            ARCHITECTURE, ROADMAP, ENVIRONMENT, RELEASE, DEMO
├── Makefile
└── CLAUDE.md        engineering rules for Claude Code
```

## Documentation

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): design, boot sequence (BIOS and UEFI),
  memory, interrupts, threads, drivers, filesystem, services, desktop.
- [docs/ROADMAP.md](docs/ROADMAP.md): plan, status with evidence, verification backlog.
- [docs/ENVIRONMENT.md](docs/ENVIRONMENT.md): tools and versions.
- [docs/RELEASE.md](docs/RELEASE.md): release build and image layout.
- [docs/DEMO.md](docs/DEMO.md): demonstration script.

## Future objectives

Ring-3 processes with system calls and an ELF loader, per-process address spaces,
persistent storage (ATA + FAT), APIC and SMP, and eventually networking.

## License

MIT. See [LICENSE](LICENSE).
