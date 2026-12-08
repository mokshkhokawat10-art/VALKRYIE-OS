# VALKRYIE OS

> [!WARNING]
> **VALKRYIE is an experimental hobby operating system under active development.**
> It is a learning and research project. It is not stable or secure and is not meant
> for real hardware or real data. Features below are **goals** unless the status
> column says otherwise.

VALKRYIE is an operating system for x86, written from scratch in freestanding
C++20 and NASM assembly. It boots as a 32-bit protected-mode kernel first and then
migrates to x86_64 long mode. GRUB boots it through Multiboot2, and it is developed
and tested in QEMU.

## Vision

A small, readable, monolithic kernel that boots to a working shell and a basic
graphical desktop. The design stays clear without excess abstraction, and every
feature is verified in an emulator before it is called done. The first milestone
is a demonstrable prototype built in a seven-day sprint.

## Features

| Feature | Priority | Status |
|---|---|---|
| Multiboot2 boot via GRUB into a 32-bit protected-mode kernel | P0 | Planned |
| x86_64 migration: own long-mode switch, higher-half kernel | P0 | In progress: long-mode switch (X.1) done; 64-bit higher-half `kmain` (X.2) implemented, test suite not yet run |
| Serial, VGA text and framebuffer consoles | P0 | In progress: serial and VGA text output |
| GDT, IDT, CPU exception reporting, PIC + PIT interrupts | P0 | Planned |
| PS/2 keyboard driver | P0 | Planned |
| Physical memory manager (bitmap) | P0 | Planned |
| Command-line shell with system commands | P0 | Planned |
| Basic graphical desktop with terminal window | P0 | Planned |
| Virtual memory, kernel heap | P1 | Planned |
| Kernel threads + preemptive scheduler | P1 | Planned |
| VFS + RAM filesystem (initrd) | P1 | Planned |
| Window manager + PS/2 mouse | P1 | Planned |
| User mode (ring 3), system calls, ELF loader | P2 | Planned |
| Disk driver + FAT16 | P2 | Planned |

P0 = essential · P1 = important · P2 = stretch. See [docs/ROADMAP.md](docs/ROADMAP.md).

## Technology stack

| Component | Technology |
|---|---|
| Language | C++20 (freestanding: no exceptions, no RTTI, no standard library) |
| Assembly | NASM |
| Architecture | x86: 32-bit protected mode first, then x86_64 |
| Bootloader / protocol | GRUB 2 / Multiboot2 |
| Compiler | `x86_64-elf` GCC cross compiler (`-mno-red-zone -mcmodel=kernel`; Day 1's 32-bit kernel, tag `day1-32bit`, used `-m32`) |
| Build | GNU Make |
| Environment | Windows 11 + WSL2 (Ubuntu) + Visual Studio Code |
| Emulator / debugger | QEMU / GDB |
| Version control | Git |
| AI tooling | Claude Code (engineering), Claude Design (UI mockups) |

## Architecture overview

```mermaid
flowchart TB
    SVC["System services: shell, desktop"] --> CORE
    subgraph CORE["Monolithic kernel, ring 0"]
        MM["Memory"]
        INT["Interrupts"]
        PROC["Processes"]
        FS["Filesystem"]
        GUI["Graphics"]
    end
    CORE --> DRV["Drivers: serial, VGA, framebuffer, PS/2, PIT"]
    DRV --> HAL["x86 hardware abstraction"]
    HAL --> HW["Hardware / QEMU"]
```

Boot path on Day 1: **BIOS → GRUB → Multiboot2 32-bit entry → 32-bit C++ `kmain`**.
After the x86_64 migration: **BIOS → GRUB → Multiboot2 32-bit entry → paging + long mode → 64-bit C++ `kmain`**.
Full design: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Development roadmap

| Day | Focus |
|---|---|
| 1 | Environment, bootloader integration, first bootable kernel (32-bit) |
| 1→2 | x86_64 migration: long mode, higher-half kernel |
| 2 | Kernel initialization, terminal output, foundational services (GDT, IDT, PIC) |
| 3 | Keyboard driver, framebuffer output, interactive terminal |
| 4 | Physical memory management, exceptions, timer and interrupt handling |
| 5 | Command-line shell and system commands |
| 6 | Graphical environment and desktop |
| 7 | Integration, testing, documentation, bootable ISO |

## Repository structure

```
VALKRYIE/
├── boot/            Multiboot2 entry, long-mode switch (from the migration), grub.cfg
├── kernel/
│   ├── core/        kmain, init, panic, logging, C++ runtime support, GDT
│   ├── memory/      physical/virtual memory, heap
│   ├── interrupts/  IDT, exceptions, PIC, IRQ dispatch
│   └── process/     tasks, scheduler
├── drivers/         serial, VGA, framebuffer, PS/2, PIT, RTC
├── filesystem/      VFS, ramfs, initrd
├── userspace/       shell and applications (via the system service API)
├── gui/             graphics primitives, compositor, desktop
├── include/         shared headers (arch, lib, service API)
├── linker/          kernel.ld
├── scripts/         build-toolchain.sh
├── docs/            ARCHITECTURE, ROADMAP, ENVIRONMENT
├── tests/           host unit tests, QEMU boot tests
├── Makefile
├── CLAUDE.md        engineering rules for Claude Code
└── LICENSE
```

## Build prerequisites

Linux, or Windows 11 with WSL2. On Ubuntu:

```bash
sudo apt install build-essential bison flex libgmp3-dev libmpc-dev libmpfr-dev \
                 texinfo libisl-dev wget nasm qemu-system-x86 gdb \
                 grub-pc-bin grub-common xorriso mtools
bash scripts/build-toolchain.sh          # x86_64-elf binutils + GCC into ~/opt/cross
export PATH="$HOME/opt/cross/bin:$PATH"
make check-toolchain
```

Build, test and run:

```bash
make test     # portability checks, then the headless boot tests (CPU models qemu64, qemu32)
make check-x86_64  # compile all kernel C++ for x86_64 as well (never linked)
make iso      # build/valkryie.iso
make run      # boot in QEMU (QEMU_CPU=qemu32: a CPU without long mode)
```

Details and the current machine audit: [docs/ENVIRONMENT.md](docs/ENVIRONMENT.md).

## Development status

**Phase 0 (foundation): complete.** The repository structure, build configuration,
architecture, roadmap and environment audit are in place.

**Day 1 (first bootable kernel): in progress.** GRUB loads the kernel through
Multiboot2. Its 32-bit entry point sets up a stack and a GDT and calls the C++
`kmain`. `kmain` sets up serial port COM1 and checks the Multiboot2 magic (a wrong
one stops the kernel through `panic()`). It then clears the VGA text screen and
prints a banner and the boot log on the screen and on serial: the serial port, the
display, the magic, and whether the CPU supports x86_64 long mode (the switch to
long mode comes later). It reports the result through QEMU's debug-exit device and
halts. All kernel C++ also compiles with the x86_64 flags (`make check-x86_64`),
which keeps it ready for that migration. `make test` verifies all of this
headlessly, including the contents of VGA memory.

## Future objectives

After the prototype: ring-3 processes with system calls and an ELF loader,
per-process address spaces, persistent storage (ATA + FAT), APIC and SMP, UEFI
boot, and eventually networking.

## License

MIT. See [LICENSE](LICENSE).
