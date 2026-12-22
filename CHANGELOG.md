# Changelog

Notable changes to VALKRYIE OS, newest first. Every task's status and evidence
(what was implemented, what was demonstrated in QEMU, what was not run) is in
[docs/ROADMAP.md](docs/ROADMAP.md), which also keeps a detailed changelog per
task. This file started with Phase 9.5; earlier entries are summaries.

"Implemented" means built with zero warnings. "Demonstrated" means seen
working in QEMU, as recorded in the ROADMAP row. Neither means "tested": the
boot and compile-time test suites have not been run since the x86_64
migration.

## Unreleased: Phase 12 (2026-12-22, branch `x86_64-migration`)

Networking, after Phase 11. Status and evidence: the Phase 12 section of
[docs/ROADMAP.md](docs/ROADMAP.md); design: ARCHITECTURE.md §7, §9.

- **Card** (12.1–12.3): a network device interface, `PciDevice::add_netif()`, and the
  Intel 8254x driver (`e1000`: 82540EM, 82545EM) with DMA rings the driver owns, link
  state, detach and attach; interfaces `lo` and `eth0`…; a pool of 192 packet buffers;
  one `net` thread for reception and timers.
- **Protocols** (12.4–12.9): ARP with a cache; IPv4 with a default route; ICMP echo and
  destination unreachable; UDP; TCP (connect, listen, retransmission, flow control,
  zero-window probes, close); a DHCP client; a DNS resolver with a cache. `ip=`, `gw=`,
  `dns=` and `nodhcp` on the kernel command line.
- **Sockets** (12.10): system calls 24–33 (`socket_open`, `socket_bind`,
  `socket_connect`, `socket_listen`, `socket_accept`, `socket_send`, `socket_receive`,
  `socket_close`, `resolve`, `time_us`) and errors −26 to −33; the numbers and errors
  before them are unchanged. The user library's `user/net.hpp`; `ping`, `nslookup`,
  `netcat`, `echod`, `httpget` and `nettest` in `/bin`. A process's sockets are closed
  when it ends.
- **Management** (12.11): `sys/net.hpp`; `ifconfig`, `arp`, `netstat` and `netdiag` in the
  shell; the Network Manager on the desktop and in the start menu. Desktop icons go on
  in a second column when the first is full.
- Two TCP defects fixed before the first commit: an acknowledgment that arrived after a
  retransmission timeout was refused as "never sent", which could stall a connection for
  good; and a lost window update after a closed window hung the sender.
- Demonstrated in QEMU (i440FX and Q35, BIOS and UEFI): DHCP, ARP, ICMP, DNS, UDP, TCP in
  both directions, 32 MB through a cable pulled for three seconds, two VALKRYIE machines on
  one wire, the Network Manager. No test suite run.

## Unreleased: Phase 11 (2026-12-21 to 2026-12-22, branch `x86_64-migration`)

Storage drivers, after Phase 10. Status and evidence: the Phase 11 section of
[docs/ROADMAP.md](docs/ROADMAP.md); design: ARCHITECTURE.md §4, §7, §8.

- **Device memory** (11.1): PCI BARs above 4 GiB, as OVMF places 64-bit BARs on Q35,
  are mapped uncached in a region of their own (`mm::map_mmio()`); below 4 GiB the
  direct map serves them. `map_bar()` and the MSI-X table use it.
- **VirtIO** (11.2–11.5): the modern PCI transport (capabilities, status, reset),
  feature negotiation (VERSION_1 required), split virtqueues, and the `virtio-blk`
  driver: `vblk0`… with read, write, flush and the serial, 512- or 4096-byte sectors,
  read-only disks, MSI-X or INTx, reset and set-up again after a timeout, detach and
  attach. Legacy-only devices are refused.
- **Request engine** (11.6): one asynchronous, interrupt-driven engine for both DMA
  drivers: up to 8 requests in flight per disk, each through a 16 KiB bounce buffer
  the driver owns; callers sleep until the interrupt; boot-time I/O polls; timeouts
  (8 s) and stopped devices are recovered, and the requests in flight fail with the
  reason. `diskinfo` shows the queue, the completions, timeouts and resets.
- **AHCI** (11.8, 11.9): the `ahci` driver for class `01:06:01`: AHCI mode, HBA reset,
  MSI or INTx, port probing; SATA disks `sata0`… by IDENTIFY, READ/WRITE DMA EXT and
  FLUSH CACHE, up to 8 commands per port (no NCQ); task-file errors and timeouts
  recover the port (COMRESET). CD drives and port multipliers are left alone.
- **Integration** (11.7, 11.10): the disks under their controllers in the device
  registry (live counters, the controller's interrupt), absent while detached and back
  under their names after an attach; their partitions scanned and FAT32 volumes
  mounted at boot and after an attach, read-only disks read-only; 32 block devices and
  16 partition devices; the Device Manager and System Information's storage rows.
  `diskdemo` on the kernel command line runs the kernel's demonstration.
- Demonstrated in QEMU (i440FX and Q35, BIOS and UEFI, MSI-X, MSI and INTx): the
  disk demonstration (67, 72, 45 and 72 kernel checks, 36 script checks with mtools
  on the host), the shell (70 of 70), timeouts and recovery (15 of 15), the reset
  latency (2 of 2) and the desktop (3 of 3, 7 screenshots). MSI-X, implemented in
  Phase 10, is now demonstrated. No test suite run.
- The first timeout demonstration (2026-12-21) stopped because the host entered
  standby and QEMU was then killed with its session; the kernel was not at fault. The
  rerun passed. Under QEMU a VirtIO reset waits for the requests in flight (24.8 s with
  a 30 s backend latency); see the ROADMAP.

## Unreleased: Phase 10 (2026-12-21, branch `x86_64-migration`)

Hardware discovery and device management, after 0.2.0. Status and evidence: the
Phase 10 section of [docs/ROADMAP.md](docs/ROADMAP.md); design: ARCHITECTURE.md §5,
§7, §9, §10.

- **PCI** (10.1–10.3): configuration access through ports `0xCF8`/`0xCFC` or ECAM
  (from ACPI's MCFG, checked against the ports), every access checked; enumeration
  of every configured bus, across PCI-to-PCI bridges, with BARs sized and
  capabilities walked; a table of functions with class, vendor and model names.
- **Interrupts** (10.4): the local APIC in virtual-wire mode for MSI; 64 MSI vectors
  (`0x40`–`0x7F`); shared IRQ lines; MSI-X, MSI or INTx for PCI functions, released
  cleanly; `nomsi` on the kernel command line.
- **ACPI** (10.5, 10.6): the RSDP from GRUB (BIOS and UEFI) or the BIOS areas,
  RSDT/XSDT, FADT, MADT, MCFG, HPET, DSDT, with checksums; ACPI mode, `\_S5`
  soft-off, the FADT's reset register, the PM timer, the SCI and the power button.
  `shutdown` and `reboot` sync the file systems and try ACPI first.
- **Drivers** (10.7): a driver framework (match tables; BARs as MMIO windows,
  interrupts, DMA buffers, `attach`/`start`/`detach`); a driver for QEMU's edu
  device with a self-test (MSI, factorial, DMA); system drivers for the chipset,
  the IDE controller and the display.
- **Device registry** (10.8): every device of every bus in one tree, with driver,
  state, resources and interrupt counts; detach and attach. Shell: `devices`,
  `devinfo`, `devctl`, `lspci`, `acpi`, `interrupts`, `drivers`.
- **Ring 3** (10.9): system calls 22 `device_info` and 23 `hardware_info`;
  `/bin/hwinfo`.
- **Desktop** (10.10): the Device Manager (Devices icon, start menu); System
  Information's Hardware section.
- Demonstrated in QEMU, 135 of 135 checks (i440FX and Q35, BIOS and UEFI); MSI-X
  not demonstrated; no test suite run.
- `make clean`, run for the clean build, deleted the git-ignored `build/dev/`
  (earlier phases' demonstration evidence) and `build/release/` (the 0.1.0 and
  0.2.0 release builds); see the ROADMAP's status summary.

## 0.2.0 (2026-12-19, branch `x86_64-migration`)

Everything after 0.1.0: processes and ring 3 (Phase 8), storage and FAT32,
interactive user programs (Phase 9.1–9.7), and Phase 9.8 below. Release notes:
`release/RELEASE-NOTES.txt`, copied into the release directory.

### Release (2026-12-19, `release: VALKRYIE OS 0.2.0`)

- `make release REQUIRE_UEFI=1 SOURCE_DATE_EPOCH=1797701883` built
  `build/release/valkryie-0.2.0-x86_64/` for BIOS and UEFI. 0.1.0's directory is
  untouched. Local only, never published. Details: [docs/RELEASE.md](docs/RELEASE.md).
- New `release/RELEASE-NOTES.txt`. `scripts/release.sh` copies it into the release
  directory.
- Demonstrated in QEMU with the release image: BIOS, UEFI and BIOS boots on one copy
  of the FAT32 disk, with 37 of 37 checks over the desktop applications, the shell,
  pipes, ring-3 programs and files kept across the boots, and a boot driven by mouse
  alone.
- Reproducibility compared: two builds gave the same kernel and initrd but different
  ISO bytes (from `grub-mkrescue`).
- Not run: `make test`, `make check-i686`, `make check-x86_64`; real hardware.

### Phase 9.8 — Shell, pipes, desktop applications (2026-12-18 to 2026-12-19, `56f5b7d`, `8f49343`)

#### Added

- A current directory per process, inherited by the programs it starts. Relative paths
  work in system calls; `cd` in the shell changes only the shell's.
- System calls 14–21: `change_directory`, `current_directory`, `read_directory`,
  `make_directory`, `remove`, `rename`, `pipe`, `set_stream`; errors −22 (broken pipe),
  −23 (exists), −24 (not empty), −25 (across file systems). User library wrappers in
  `user/file.hpp`.
- Pipes: 16 of 4 KiB in the kernel, with blocking reads and writes and end-of-data
  and broken-pipe handling. A ring-3 program that writes to a pipe nobody reads ends
  with exit code 141.
- Standard input and output per process: the keyboard and the console, or a file or a
  pipe end, inherited by children.
- Shell: `<`, `>`, `>>` and `|`, up to four stages, a built-in as the first stage. Ctrl+C
  ends every stage. Errors for misplaced operators.
- Programs in `/bin`: `seq`, `wc`, `grep [-i] [-v]`, `upper`, `head [-n N]`, `ticker`, and
  the self-checking `fstest` and `pipetest`.
- Desktop applications: **File Manager** (browse, preview, new file or folder, rename,
  delete; keyboard and mouse), **Applications** (start a desktop application or a
  `/bin` program with arguments, see its exit code), **System Information** (version,
  firmware, CPU, memory, display, disks, mounts, threads) and **Settings** (four
  wallpapers, restart, shut down). Desktop icons and start menu entries for each.
- `sys::gui::screen_size()`, `set_wallpaper()`, `wallpaper()`, `wallpaper_name()`,
  `wallpaper_colors()`; five icons; `include/apps/ui.hpp`, shared widgets.

#### Changed

- Output that arrives while a line is being typed (a background program, the kernel log)
  is printed above the line, which is drawn again below it. Before, it cut into the
  line and could be overwritten.
- The first program of a pipeline owns the keyboard.
- Version 0.2.0.

#### Fixed

- The System Monitor's uptime overlapped "last 32 seconds"; it now stands beside the CPU
  load.

#### Demonstrated

- In QEMU on 2026-12-19: the shell features and programs in the text console (BIOS); the
  four applications on the desktop (BIOS); a **UEFI boot** (OVMF) into the desktop, the
  first in this project; a FAT32 file written under BIOS, read and extended under UEFI,
  read again under BIOS. Details in the ROADMAP's 9.8 section. `make test` and the
  `check-*` targets were not run.

### Phase 9.7 — Interactive user programs (2026-12-16)

#### Added

- Shell: a name that is no command runs the program `/bin/<name>`, or the file at a
  path, with arguments, and shows how it ended; `run [-b] <program> [argument]...`;
  `kill <pid>`; PIDs in `ps`; `/bin` in `programs`.
- The program in the foreground owns the keyboard; Ctrl+C ends it and the programs it
  started. The shell and the kernel cannot be ended this way.
- System calls `spawn` (10), `wait` (11), `terminate` (12) and `read_key` (13);
  `read` on descriptor 0 returns a line typed on the terminal; errors −19 to −21.
- Program arguments: the ELF loader passes up to 15, with 2 KiB of text.
- User library: `argc()`, `arg()`, `parse_unsigned()`; `read_line()`, `read_key()`,
  `poll_key()`; `spawn()`, `run()`, `wait()`, `try_wait()`, `terminate()`.
- Programs `args`, `guess`, `keys`, `spin`, `launcher` and `spawntest`.

#### Changed

- One path for keys in both console modes. In the text console an `input` thread now
  reads the keyboard, so `ps` lists one more thread there.
- The exit of a program started by the shell or by a program is reported by them and no
  longer logged by the kernel as well.
- `read` on descriptor 0 gives −21 (not in the foreground) instead of −2 to a program
  that does not have the keyboard.
- Ring-3 programs may fill the process table only up to 8 slots below its end.

#### Fixed

- A process that had ended was freed only while the CPU was idle, so `proc::wait()`
  did not return as long as any thread kept the CPU busy. A reaper thread now frees
  ended threads; `ps` lists it.

#### Demonstrated

- In QEMU (BIOS), in the text console and on the desktop: see the README's Phase 9.7
  section and the ROADMAP. `make test` and the `check-*` targets were not run.

### Stabilization pass before Phase 9.7 (2026-12-16)

No new features. All defects were found by reading the code.

#### Fixed

- **FAT32, possible damage to a volume after a disk error:**
  - A truncation whose directory entry could not be written left the file in
    memory with the new size and, when emptied, without its first cluster. It now
    stays as it was.
  - Undoing a failed write freed clusters that the disk might still name. They
    are now freed only when the disk shows that nothing does.
  - A directory entry whose write is reported as failed is read back before
    anything is undone.
  - A cluster that was allocated but could not be linked is freed again.
- FAT32: a directory's entry count is not kept when a read error cut it short,
  and a directory with all 65536 slots in use is no longer called corrupt.
- ramfs: removing a file frees its contents, which were leaked before.
- The current directory cannot be removed, moved or unmounted under another
  spelling of its name (case or 8.3 alias).
- Shell: `ls` reports a directory that cannot be read, instead of showing it as
  shorter or empty. `ls -l`, `rm -r` and `mv` refuse a path that gets too long
  instead of using one cut short.

#### Changed

- Test expectations brought up to date with the direct map, the framebuffer
  console and today's boot log: `tests/compile/memory_address_test.cpp`,
  `tests/compile/vga_text_test.cpp`, `tests/boot/boot_test.sh`.

#### Demonstrated

In one QEMU boot (BIOS, `qemu64`) on a copy of the FAT32 disk, with chosen sectors
refused: the failed truncation and the failed first write of an empty file, each
followed by successful use of the same file; `ls` of an unreadable directory; the
current directory in another case; ordinary commands on both file systems. A checker
on the host found the volume consistent afterwards.

#### Implemented, not demonstrated

- The remaining fixes and their other branches (ROADMAP, stabilization pass).
- UEFI. `make test` and the full `make check-*` targets were not run; only the two
  changed compile-time tests were compiled, in both modes.

#### Known limitation

- A mount point inside a FAT32 volume is recognized only under the spelling it was
  mounted with.

### Phase 9.6 — Reliability and user-space file access (2026-12-15)

#### Fixed (the three known issues of 9.5)

- `rm -r` stops at mount points. A path with a file system mounted on it or
  below it (`/` and `/mnt` included) is refused as "in use" before anything in
  it is removed. `sys::stat()` reports such a path (`FileStat::m_holds_mount`).
- `mv` of a missing path onto itself reports "no such file or directory": the
  source is looked up before anything else is decided. `rm` of a missing file
  already did; it was checked, not changed.
- Moving a directory is safe against a disk write that fails part way. The old
  entry goes in one sector write, the commit point. Before it, a failure is
  undone completely, the directory's `..` included, and what is on the disk is
  read back to be sure. If the disk refuses the undoing too, the volume becomes
  read-only until it is mounted again, instead of going on with two entries for
  one directory.
- A sector whose write-through failed leaves the sector cache, so the cache no
  longer shows a change that the disk refused.
- Found on the way: when creating a file or directory failed at its last step,
  the new entry stayed on the disk while its cluster was freed. The entry is
  now taken back first.

#### Added

- **System calls** `open` (6), `read` (7), `close` (8) and `stat` (9), and
  `write` (1) to files as well as to the console. Error codes −6 to −18.
  Pointers, paths, flags and descriptors are checked; read-only mounts and
  files are respected. The existing calls, numbers and error codes are
  unchanged.
- **File descriptors per process**: 16 each, from 3, with their own position.
  The kernel's services use the same tables, which replace the one global
  table. What a process leaves open is closed when it ends.
- **Termination and the file system**: a process that is terminated inside a
  file operation finishes that operation first
  (`sched::defer_termination()`, `fs::VfsGuard`).
- **User library**: `user/file.hpp` with `open()`, `read()`, `close()`,
  `stat()` and `FileInfo`; `write()` to a descriptor, also of a whole
  `StringView`.
- Demonstration: the programs `/bin/files`, `/bin/fileshare` and
  `/bin/filewriter`, and the GRUB entry "VALKRYIE OS (user file demo)"
  (`filedemo`).

#### Demonstrated

In QEMU (BIOS, `qemu64`) on copies of the FAT32 development disk, 2026-12-15:

- The user file demonstration, 7 of 7 checks in each of two boots: a ring-3
  program read a file that mtools wrote, wrote and read back 10000 bytes, found
  the line that the previous boot's run had written, and was refused 32 invalid
  calls with the expected codes; three processes appended to one file at once
  without a broken line; a file that another process had open could not be
  removed, and could be once the three had ended without closing it; a writer
  was terminated five times, each time inside a file operation, and left a file
  that could be removed and the volume's free space as it was.
- The shell: the missing sources, `rm -r` on `/mnt`, `/mnt/ata0p1` and `/`, and
  `rm -r` of a directory with a file in it.
- Moves of a directory while QEMU refused writes to one chosen sector: the old
  entry's, the directory's `..`, and the new entry's. Each move failed with an
  I/O error and left everything as it was; two of them succeeded when repeated.
  With the undoing refused as well, the volume became read-only.
- A checker written for this on the host (not a full `fsck`) found each volume
  consistent afterwards, except, as intended, the one whose undoing was refused.
- Still passing with this kernel: the 9.4 FAT32 demonstration (133 checks), the
  8.5A system-call and the 8.5B user-library demonstrations (8 programs each).

#### Implemented, not demonstrated

- The same failures for an entry with a long name over several sectors, for a
  target directory that has to grow, and for a file instead of a directory; a
  failure while a file is created; a failure after the commit point.
- File access from ring 3 to the in-memory root file system; `kBusy`, `kNoSpace`,
  `kIo`, `kCorrupt`, `kFileTooLarge` and `kNoMemory` as seen by a ring-3 program.
- A process with several threads that ends while one is inside a file operation.
- UEFI. No test suite (`make test`, `make check-*`) was run.

Details: [docs/ROADMAP.md](docs/ROADMAP.md), task 9.6.

### Phase 9.5 — FAT32 file system services (2026-12-15, `2e07fd6`)

Implemented and demonstrated 2026-12-14, committed 2026-12-15.

#### Implemented

- **Metadata.** `fs::Node::metadata()` and `attributes()`. FAT32 reports its
  read-only, hidden, system and archive bits and its creation, modification
  and access times; ramfs reports neither. Writes and truncation keep the
  creation time and attributes, and update the modification time and access
  date. The creation time's tenths field now keeps the odd second.
  `sys::stat()` returns all of it, with the file system's type and whether it
  is mounted read-only.
- **Rename and move.** `fs::rename()` and `sys::rename()` for files and
  directories, within a directory and between directories of one file
  system. A moved FAT32 directory's `..` names its new parent. Long names,
  attributes and times are kept. The node keeps its identity, so open handles
  stay valid. Refused: a directory moved into itself, a move between two file
  systems, an existing target, mount points, the current directory.
- **Access control.** `include/fs/access.hpp`: one rule for every changing VFS
  call. A read-only mount refuses all changes, and FAT's read-only attribute
  refuses writes, truncation and removal. Mount points carry a read-only or
  read-write policy. There are no Unix owners or mode bits: FAT has none.
  `sys::set_attributes()` changes FAT attributes.
- **Directories.** FAT32 lookups ask the directory's cached nodes before they
  scan the disk. Shell: `rmdir`, `rm -r` and `mkdir -p`.
- **Sector cache.** `fs::SectorCache`: 32 KiB per mounted volume,
  least-recently-used replacement, write-through or write-back per sector,
  and explicit invalidation. FAT32's FAT and directory sectors go through it,
  replacing 9.4's one-sector caches. `sys::sync()` writes every volume out
  and, with `kSyncInvalidate`, drops the caches.
- **Shell:** `mv`, `stat`, `attrib`, `rmdir`, `sync`, `ls -l`, `rm -r`, `mkdir -p`.
- New statuses: `kCrossDevice` and `kPermissionDenied` in the file system and
  the service API, and `kInvalidMove` in the file system.

#### Demonstrated

One QEMU session, a single boot (BIOS, `qemu64`), with the Phase 9.5
development image (`build/dev/phase9.5/session-image/`) on a copy of the FAT32
development disk. It exercised `ls -l`, `stat`, `mkdir -p`, `write`, `mv` (a
file renamed into another directory, a directory moved up a level, another
renamed, a cycle and a cross-file-system move refused), `attrib +r` (write and
removal refused, rename allowed), a read-only mount (write and rename
refused), `rmdir` (non-empty directory and file refused), `rm -r` (on an empty
directory) and `sync -i`, with the cache's counters in the log. mtools then
read the result back on the host.

#### Implemented, not demonstrated

- `rm -r` of a directory with contents.
- Renames inside the ramfs, of an open file, and in case only; the refusals
  for an existing target, a mount point and the current directory.
- The content of a moved directory's `..` entry; a write to an existing file
  keeping its creation time.
- Truncation of a read-only file, clearing attributes, the hidden and system
  attributes; creation, removal and attribute changes on a read-only mount.
- Cache replacement, `sync` without `-i`, and every failure and undo path.
- A second boot on the changed disk, and UEFI. No test suite was run.

#### Known issues

Found by reading the code, not observed in a run. Fixed in 9.6.

- `mv` of a path onto itself reports success even if the path does not exist.
- `rm -r` descends into mounted volumes.
- After a device error, a failed directory move can leave the directory's
  `..` naming the new parent, and a directory sector whose write failed stays
  cached as if it had been stored.

Details: [docs/ROADMAP.md](docs/ROADMAP.md), task 9.5.

### Earlier

- 2026-12-14 `01c3c9e` Phase 9.4: FAT32 file system, VFS mount points, `mount`/`umount`/`df`/`write`/`rm`/`truncate`.
- 2026-12-14 `462cb22` Phase 9.3: storage I/O manager, MBR partitions.
- 2026-12-13 `610e5a1` Phase 9.2: ATA/IDE PIO driver.
- 2026-12-13 `f18ca8d` Phase 9.1: block device layer, RAM disks.
- 2026-12-13 `98bb78b` Phase 8.6: ELF64 loader.
- 2026-12-13 `d774ae4` Phase 8.5B: ring-3 C++ system-call library.
- 2026-12-13 `3b6199e` Phase 8.5A: system calls (`int 0x80`, `SYSCALL`).
- 2026-12-12 `197fe55` Phases 8.1–8.4: processes, address spaces, ring 3.

## 0.1.0 (2026-12-12, `1a85eed`)

The seven-day prototype: Multiboot2 boot into a higher-half x86_64 kernel,
memory management, interrupts, threads, a shell, a graphical desktop, and BIOS
and UEFI boot entries. Release notes: [docs/RELEASE.md](docs/RELEASE.md).
