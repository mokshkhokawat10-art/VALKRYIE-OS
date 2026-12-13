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
| X.2 and Days 2–6: kernel, drivers, memory, threads, shell, desktop | Implemented and committed (Days 3–6: `2a1f58b`, `16070c2`, `158e5b7`, `9038201`). They build with zero warnings. They booted as part of release 0.1.0 (BIOS, below); the boot test suite has not been run since X.1 |
| Day 7: integration, release build, documentation, UEFI | Implemented and committed (`1a85eed`). Booted on BIOS as release 0.1.0; **UEFI boot not demonstrated**; no tests run |
| Release image 0.1.0 | Generated 2026-12-12 from `1a85eed`, built for BIOS and UEFI (both El Torito boot entries present). **Booted on BIOS** in QEMU 2026-12-12 into the graphical desktop, where the shell and the System Monitor were explored interactively. **UEFI boot not demonstrated yet**. Not published |
| Phase 8.1: process control block and process manager | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-12. Exercised only as far as the ring 3 demonstration goes (it creates and runs two processes); not verified otherwise |
| Phase 8.2: private process address spaces, CR3 switching | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-12. Exercised by the ring 3 demonstration: each program ran on its own PML4; not verified otherwise |
| Phase 8.3: process lifecycle (exit, terminate, wait, zombies, orphans, cleanup) | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-12. Exercised: ending a process with an exit code (the `exit` call and a fault). Not exercised: `terminate()`, `wait()`, zombies, orphans |
| Phase 8.4: ring 3 foundation (TSS RSP0, user context, `iretq` entry, user faults, `int 0x80` gate with `exit`, demo behind `ring3demo`) | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-12. **Ring 3 demonstration exercised** 2026-12-12 in QEMU with the Phase 8.4 development ISO (below). Not exercised: timer preemption in ring 3, `terminate()`, other user faults |
| Phase 8.5A: kernel system-call infrastructure (dispatcher; `exit`, `write`, `getpid`, `yield`, `uptime`, `get_process_info`; checked user-memory copies; `SYSCALL`/`SYSRET` beside `int 0x80`) | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-13. **Demonstrated** 2026-12-13 in QEMU with the Phase 8.5A development ISO (below): eight ring-3 programs used every call through `SYSCALL` and `int 0x80`, and unknown numbers and invalid pointers were refused. Not exercised: the boot and compile-time test suites, `SYSCALL` on a CPU without it, multi-threaded `exit`. Design: [ARCHITECTURE.md §9](docs/ARCHITECTURE.md) |
| Phase 8.5B: user-space system-call library (C++ wrappers, `Result`/`Error`, process information, `print`/`println`, start-up and exit runtime, separate user build) and eight C++ applications, demo behind `userlibdemo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-13. **Demonstrated** 2026-12-13 in QEMU with the Phase 8.5B development ISO (below): all eight applications ended as expected, every call through the library. Not exercised: the boot and compile-time test suites, the library's rarer error paths, UEFI. Design: [ARCHITECTURE.md §9](docs/ARCHITECTURE.md) |
| Phase 8.6: ELF64 executable loader (static ET_EXEC files from the file system into processes of their own: checks, per-segment permissions, W^X, zero-filled .bss, user stack with a guard) and four ELF programs in the initrd's `/bin`, demo behind `elfdemo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-13. **Demonstrated** 2026-12-13 in QEMU with the Phase 8.6 development ISO (below): 31 of 31 checks in each of three boots; 23 bad files and paths refused with no memory left behind; the four programs loaded, ran and exited as expected. Not exercised: the boot and compile-time test suites, the loader's out-of-memory clean-up, UEFI. Design: [ARCHITECTURE.md §9](docs/ARCHITECTURE.md) |
| Phase 9.1: block device subsystem (generic `BlockDevice` interface with checked requests, device registry with stable ids, RAM-backed device, `fs::Volume` boundary for future file systems), demo behind `blkdemo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-13. **Demonstrated** 2026-12-13 in QEMU with the Phase 9.1 development ISO (below): 69 of 69 checks in each of two boots. No hardware storage driver yet; nothing persists. Not exercised: the boot and compile-time test suites, UEFI. Design: [ARCHITECTURE.md §7, §8](docs/ARCHITECTURE.md) |

"Not run" and "not verified" are literal: the boot test suite (`make test`), a
UEFI boot and the systematic checks of Days 3–8 are in the verification backlog
in [docs/ROADMAP.md](docs/ROADMAP.md). "Exercised" means the path was seen
working in QEMU, not that it was tested systematically. Expect bugs.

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
(GRUB `x86_64-efi`, `/efi.img`). On 2026-12-12 it booted through the BIOS entry in
QEMU into the graphical desktop, where the shell and the System Monitor were
explored interactively; the UEFI entry has not been booted yet. Run `make
release` again to rebuild it; whether the rebuild is bit-for-bit identical has
not been checked. Details: [docs/RELEASE.md](docs/RELEASE.md).

### Ring 3 demonstration (Phase 8.4 development image, after 0.1.0)

Phase 8.4 was exercised on 2026-12-12 with a development ISO, not a release:
`build/dev/phase8.4/valkryie-phase8.4-dev.iso` (local only), built from the
Phase 8 working tree before it was committed, from the same sources. It is
`make iso`'s image with its own copy of the GRUB configuration: a visible
5-second menu whose default is "VALKRYIE OS (ring 3 demo)" (kernel command line
`ring3demo`). `boot/grub.cfg` is unchanged. Two boots in QEMU (BIOS, CPU model
`qemu64`) showed:

- `ring3-exit` executed in ring 3 (QEMU's interrupt log shows its `int 0x80`
  calls at CPL 3), got −1 back from an unknown system call and exited with code 55.
- `ring3-fault` read kernel memory (`0xFFFF800000000000`) and triggered a
  user-mode page fault; the kernel ended the process with exit code 142.
- The kernel went on without a panic or triple fault: the desktop kept running,
  and the shell still ran commands afterwards (`uptime`).

This shows the demonstration paths only. Timer preemption of a ring-3 program,
`terminate()`, other user faults and the boot test suite have not been exercised.
Evidence: [docs/ROADMAP.md](docs/ROADMAP.md), task 8.4.

### System call demonstration (Phase 8.5A development image, after 0.1.0)

Phase 8.5A was demonstrated on 2026-12-13 with another development ISO, not a
release: `build/dev/phase8.5a/valkryie-phase8.5a-dev.iso` (local only). It is
`make iso`'s image with its own copy of the GRUB configuration: a visible
5-second menu whose default is "VALKRYIE OS (system call demo)" (kernel command
line `syscalldemo`). The repository's `boot/grub.cfg` has the same entry, hidden
behind its zero timeout like the others. The kernel then runs eight ring-3
programs one after another, each a process of its own. Two boots in QEMU (BIOS,
CPU model `qemu64`) showed, in the serial log and the terminal window:

- `getpid` returned the program's PID through both `SYSCALL` and `int 0x80`.
- `write` printed lines from ring 3 through both entries and returned their lengths.
- `uptime` returned milliseconds that advanced while the program yielded.
- 100 `yield` calls returned 0 and came back with every register intact.
- `get_process_info` returned the caller's own record and refused its parent's
  record, a short buffer, a read-only buffer and unknown PIDs.
- `exit(42)` ended the program, and the kernel recorded exit code 42.
- Unknown call numbers returned −1, and ten invalid user pointers (kernel
  addresses, null, unmapped, non-canonical, wrapping) returned −3.
- The kernel kept running: the desktop, the shell (`uptime`, `ps`) and the clock
  worked afterwards.

The first boot's QEMU exited right after the demonstration, for a reason not
found; the second stayed up. Evidence: [docs/ROADMAP.md](docs/ROADMAP.md), task 8.5A.

### User-space library demonstration (Phase 8.5B development image, after 0.1.0)

Phase 8.5B adds a C++ library for ring-3 programs (`include/user/`,
`userspace/lib/`): an application includes `user/ulib.hpp`, defines
`int main()`, and calls functions instead of issuing system calls:

```cpp
#include "user/ulib.hpp"
using namespace valk;

int main() {
    ulib::println("my PID is %u", ulib::getpid());
    const ulib::Result<ulib::ProcessInfo> self = ulib::self_info();
    if (!self.ok()) {
        ulib::println("refused: %s", ulib::error_name(self.error()));
        return 1;
    }
    return 0;  // becomes the exit code
}
```

Each file in `userspace/apps/` becomes a program of its own, built apart from
the kernel and embedded in it. The development ISO
`build/dev/phase8.5b/valkryie-phase8.5b-dev.iso` (local only, not a release)
boots "VALKRYIE OS (user library demo)" (`userlibdemo`) by default, which runs
the eight applications one after another. One boot in QEMU (BIOS, `qemu64`)
showed:

- `hello`: `write()`, `print()` and `println()` with formatted numbers and
  strings, and a 297-byte line written whole.
- `getpid`: the PID, the same through `get_process_info()`, returned from
  `main()` as the exit code.
- `uptime` and `yield`: the uptime advancing while the program yields; 100
  `yield()` calls coming back with the program's values intact.
- `procinfo`: the program's own process record; its parent's refused.
- `exit`: `exit(42)` ending the program from a nested function.
- `errors`: seven failing calls, each reported by name and code
  (invalid argument, bad address, not found, no such call).
- `abort`: using the value of a failed call aborts the program with a message
  (exit code 127).
- All 261,962 system calls went through the library's single `SYSCALL`; the
  desktop and the shell kept running afterwards.

Evidence: [docs/ROADMAP.md](docs/ROADMAP.md), task 8.5B.

### ELF executable demonstration (Phase 8.6 development image, after 0.1.0)

Phase 8.6 adds an ELF loader (`include/exec/`, `kernel/exec/`):
`exec::spawn_elf("/bin/hello", pid, thread)` reads a static ELF64 executable
from the file system, checks it completely, maps each PT_LOAD segment into a
new address space with the segment's permissions (code read and execute, data
read and write, never both writable and executable), copies the file's bytes
and zero-fills the rest (.bss), maps a 64 KiB stack below a 1 MiB unmapped
guard, and starts the program in ring 3 at its entry point as a process of
its own. Any failure frees everything it took.

Programs are ordinary 8.5B applications in `userspace/programs/`, linked by
`linker/user_elf.ld` into real ELF executables (with writable globals) and
stored, stripped, in the initrd as `/bin/<name>`. The development ISO
`build/dev/phase8.6/valkryie-phase8.6-dev.iso` (local only, not a release)
boots "VALKRYIE OS (ELF demo)" (`elfdemo`) by default. Three boots in QEMU
(BIOS, `qemu64`) each ended with `elf-demo: all 31 checks passed`:

- 23 refusals, each with the expected reason: a missing file, a relative path,
  a directory, a text file, and copies of `/bin/hello` with one field damaged
  (32-bit, big-endian, i386, a shared object, truncated headers, segments in
  the kernel half, the null page or the stack guard, writable code, sizes and
  offsets outside the file, bad alignment, overlap, 1 TiB of memory, an entry
  point outside the code, PT_INTERP, PT_TLS, an executable stack); free
  frames and heap blocks the same before and after.
- `hello`: `Welcome to VALKRYIE OS! I am /bin/hello, an ELF64 executable,
  running in ring 3 as process 3.`, its code and data at the addresses its
  file gave; exit code 0.
- `sysinfo`: uptime, its own process record, an initialized global read from
  the file and 12 KiB of .bss found zeroed, both writable; exit code 0.
- `procdemo`, three copies at once: the same global addresses holding each
  copy's own PID through five interleaved rounds; each exited with its PID.
- `perms`: `write()` from a kernel address refused; its write to its
  read-only data ended it with a page fault (exit code 142), and the kernel
  went on.
- Afterwards every frame and heap block was back, and the desktop and the
  shell kept running (`uptime`, `ps`, `ls /bin`).

Evidence: [docs/ROADMAP.md](docs/ROADMAP.md), task 8.6.

### Block device demonstration (Phase 9.1 development image, after 0.1.0)

Phase 9.1 adds the block device subsystem, the base for persistent file
systems:

- **Interface** (`include/drivers/block_device.hpp`): a device is an array of
  512- to 4096-byte sectors with a 64-bit LBA. `init()`, `read()`, `write()` and
  `flush()` are the same for every backend and check each request before the
  backend sees it: the device is up, a write does not go to a read-only
  device, the sectors lie inside the device (no overflow), at most 128 sectors,
  and the buffer is exactly `count × sector size` bytes of kernel memory that
  does not wrap. Kinds and capabilities are already defined for ATA/IDE,
  AHCI/SATA and VirtIO block drivers to come.
- **Registry** (`include/storage/registry.hpp`): a fixed table of 8 devices.
  It initializes each device, refuses duplicates and devices whose init fails,
  and names them `ram0`, `ram1`, … with ids that are never reused during a boot.
  Lookup by id or name, enumeration in id order, and `open()`/`close()`, so an
  open device cannot be unregistered.
- **RAM disk** (`include/drivers/ram_disk.hpp`): a backend over memory the
  kernel provides, read-write or read-only. `storage::create_ram_disk()` makes
  zero-filled disks in the kernel heap.
- **Volume** (`include/fs/volume.hpp`): what a future disk file system will see
  of its device. It offers whole sectors, plus bytes at any offset through a
  caller-provided scratch sector. The VFS itself is unchanged.

The development ISO `build/dev/phase9.1/valkryie-phase9.1-dev.iso` (local
only, not a release) boots "VALKRYIE OS (block device demo)" (`blkdemo`) by
default. Two boots in QEMU (BIOS, `qemu64`) each ended with
`blk-demo: all 69 checks passed`:

- A 1 MiB RAM disk (`ram0`) and a read-only disk over a prepared 8 KiB image
  with 4096-byte sectors (`ram1`) registered. Five disks with bad geometry or
  no storage, and a second registration of `ram1`, were refused. Enumeration
  and lookups by id and name worked.
- Sectors written and read back byte for byte, including the last sector.
- 17 invalid requests refused with the expected reason: past the end,
  crossing the end, an LBA that overflows, zero or 129 sectors, wrong buffer
  sizes, null, user-space and wrapping buffers, a buffer inside the disk's own
  storage, and writes to the read-only disk. None changed the buffer, the guard
  bytes around it or the disks.
- Byte I/O through a volume across sector boundaries, range checks, and
  unregistration refused while the volume was open.
- After the disks were removed, their ids and names were not reused. Every
  frame and heap block came back; afterwards QEMU still reported the machine
  running, and a screendump showed the desktop.

Evidence: [docs/ROADMAP.md](docs/ROADMAP.md), task 9.1.

## Features

| Area | What there is |
|---|---|
| Boot | GRUB 2, Multiboot2, 32-bit entry, own long-mode switch, higher-half kernel at `0xFFFFFFFF80000000`; BIOS, and UEFI when the ISO carries GRUB's EFI loader |
| CPU | GDT + TSS (double fault on its own stack), IDT, exception reports with a register dump, 8259 PIC, PIT at 100 Hz |
| Memory | Bitmap frame allocator (RAM below 4 GiB), kernel page tables with a 4 GiB direct map and per-section permissions (NX, W^X), kernel heap |
| Threads | Kernel threads, preemptive round-robin scheduler (10 ms), sleeping, wait queues with timeouts |
| Drivers | Serial COM1 (kernel log), VGA text, linear framebuffer, PS/2 keyboard and mouse, CMOS RTC, reboot and power off |
| Files | VFS with an in-memory filesystem, filled at boot from an initrd (USTAR) |
| Storage | Block device interface with checked sector requests, a device registry, RAM disks, volumes for future disk file systems (Phase 9.1; no disk driver yet) |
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
| `make` | `build/valkryie.elf`, the kernel, with the ring-3 applications embedded, and the ELF programs `build/user/programs/<name>.elf` |
| `make user` | Only the ring-3 applications: `build/user/bin/<name>.bin` (and `.elf`, `.map`), and the ELF programs |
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

- **Lightly exercised:** Days 3–7 have booted on BIOS as release 0.1.0 (desktop,
  shell, System Monitor); UEFI boot, the boot test suite and the other features are
  not verified. Of Phase 8, only the ring 3 (8.4), system call (8.5A),
  user library (8.5B) and ELF loader (8.6) demonstration paths have been
  exercised, and of Phase 9 the block device demonstration (9.1) (see Status).
- Seen in the Phase 8 demonstrations, not fixed: log lines from
  two threads can interleave in the middle of a line, and the shell redraws its
  input line and output at its first prompt's row, over messages printed after
  that prompt, which then vanish from the terminal window (the serial log keeps
  them).
- The shell and the applications run in **ring 0** as kernel threads. Since
  Phase 8.1 (after 0.1.0) each is a kernel process with, since 8.2, a private
  address space. Phase 8.4 adds the ring-3 foundation, used so far only by two
  demonstration programs (the GRUB entry "VALKRYIE OS (ring 3 demo)").
  Phase 8.5A adds six system calls through `int 0x80` and `SYSCALL`, 8.5B a
  C++ library over them, and 8.6 an ELF loader. Ring-3 programs exist so far
  only as demonstrations (the GRUB entries "VALKRYIE OS (system call demo)",
  "VALKRYIE OS (user library demo)" and "VALKRYIE OS (ELF demo)"); only the
  kernel starts them: no shell command or system call starts a program.
  A flat 8.5B application has no writable globals; an ELF program has them.
  Neither reads arguments, and there is no heap and no input yet.
- The ELF loader takes static ET_EXEC executables only: no position-independent
  executables, dynamic linking, shared libraries or thread-local storage; a
  fixed 64 KiB stack; files up to 4 MiB, read whole into memory first.
- One CPU; no APIC, ACPI, USB, disks, networking or sound.
- Files live in memory only and are lost at reboot.
- Block devices (Phase 9.1) are RAM disks only, made by the demonstration. No
  driver reaches a real disk (ATA, AHCI and VirtIO are prepared, not written),
  no file system runs on a block device yet, and no shell command or system call
  reaches them. Requests are synchronous and polled, with one user at a time
  per device.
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
│                    syscall, exec (ELF loader), storage (block device registry,
│                    RAM disks), boot info, console, terminal, time, services
│                    (system service API)
├── drivers/         serial, VGA, framebuffer, PS/2 keyboard and mouse, PIT, RTC, power,
│                    block (block device interface, RAM disk)
├── filesystem/      VFS, ramfs, initrd, volumes (block devices for file systems)
├── gui/             surfaces, display, window manager, desktop, terminal window
├── userspace/       shell, System Monitor, About (system service API only);
│                    ring3/ (8.5A demo programs), lib/ (ring-3 user-space library),
│                    apps/ (ring-3 C++ applications), programs/ (ELF executables
│                    for the initrd's /bin)
├── include/         headers (arch, lib, sys = the service API, user = the
│                    ring-3 library, exec = the ELF format and loader, storage =
│                    the block device registry, subsystems)
├── initrd/          files packed into the initrd (plus bin/, built)
├── release/         files copied into release builds
├── linker/          kernel.ld, user.ld (ring-3 applications), user_elf.ld (ELF
│                    executables)
├── scripts/         build-toolchain.sh, release.sh, check-user-headers.sh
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
persistent storage (disk drivers under the Phase 9.1 block layer, then a FAT
file system on a volume), APIC and SMP, and eventually networking.

## License

MIT. See [LICENSE](LICENSE).
