# VALKRYIE OS

> [!WARNING]
> **VALKRYIE is an experimental hobby operating system.** It is a learning and
> research project. It is not stable or secure and is not meant for real hardware
> or real data. Run it in QEMU.

VALKRYIE is an operating system for x86_64, written from scratch in freestanding
C++20 and NASM assembly. GRUB 2 boots it through Multiboot2 from BIOS or UEFI
firmware; its own bootstrap switches from 32-bit protected mode to 64-bit long
mode and runs a higher-half monolithic kernel. It boots to a graphical desktop
with a terminal running its shell, a File Manager, an application launcher, a
System Monitor, System Information, Settings, a Network Manager and About, or to a
full-screen text shell. Ring-3 programs run from `/bin` with arguments, redirection
and pipes, and files persist on FAT32 disks: IDE, SATA (AHCI) or VirtIO. An e1000
network card, an IPv4 stack (DHCP, DNS, ICMP, UDP, TCP) and sockets connect them.

## Status

Version **0.2.0**, released 2026-12-19 ([release notes](release/RELEASE-NOTES.txt),
[docs/RELEASE.md](docs/RELEASE.md)), on branch `x86_64-migration`. It follows
0.1.0, the result of a seven-day prototype sprint ([docs/ROADMAP.md](docs/ROADMAP.md)).

Where the project stands on 2026-12-22. None of these states means "tested":

| State | What it covers |
|---|---|
| **Implemented**: written, builds with zero warnings, committed | Day 1 to Phase 9.8, the stabilization pass after 9.6, Phase 10 (hardware discovery and device management), Phase 11 (storage drivers) and Phase 12 (networking), except the tasks under "Not started" |
| **Demonstrated in QEMU**: seen working | The boot to the desktop with the shell and the System Monitor (0.1.0); ring 3, system calls, the user library, the ELF loader (8.4–8.6); RAM disks, ATA disks, storage I/O and partitions, FAT32 and its services, files from ring 3 (9.1–9.6); interactive user programs (9.7); directories, pipes, redirection and the four new desktop applications (9.8); five of the ten stabilization fixes, in part or whole. **UEFI boot** since 2026-12-19; everything else on BIOS. The 0.2.0 release image on BIOS and UEFI (below). Phase 10 on QEMU's i440FX and Q35 machines, BIOS and UEFI (below). Phase 11's VirtIO and SATA disks on the same machines, with MSI-X, MSI and INTx (below). Phase 12's networking with QEMU's e1000 cards on i440FX and Q35, BIOS and UEFI (below) |
| **Implemented, not yet demonstrated** | The VGA text console as a fallback when GRUB grants no framebuffer; most window operations of the desktop; the failure paths listed per phase in the roadmap's backlogs; real hardware. The boot tests and the full compile-only checks have not been run on the current kernel |
| **Not started** | Roadmap tasks 1.8 (editor configuration), 2.8 and 4.7 (host unit tests), all P1. Nothing is planned after Phase 12 |

By stage:

| Stage | State |
|---|---|
| Day 1: first bootable 32-bit kernel; x86_64 migration (X.1) | Done and tested |
| X.2 and Days 2–6: kernel, drivers, memory, threads, shell, desktop | Implemented and committed (Days 3–6: `2a1f58b`, `16070c2`, `158e5b7`, `9038201`). They build with zero warnings. They booted as part of release 0.1.0 (BIOS, below); the boot test suite has not been run since X.1 |
| Day 7: integration, release build, documentation, UEFI | Implemented and committed (`1a85eed`). Booted on BIOS as release 0.1.0; **UEFI boot not demonstrated**; no tests run |
| Release image 0.1.0 | Generated 2026-12-12 from `1a85eed`, built for BIOS and UEFI (both El Torito boot entries present). **Booted on BIOS** in QEMU 2026-12-12 into the graphical desktop, where the shell and the System Monitor were explored interactively. **UEFI boot not demonstrated yet**. Not published |
| Phase 8.1: process control block and process manager | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-12. Exercised only as far as the ring 3 demonstration goes (it creates and runs two processes); not verified otherwise |
| Phase 8.2: private process address spaces, CR3 switching | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-12. Exercised by the ring 3 demonstration: each program ran on its own PML4; not verified otherwise |
| Phase 8.3: process lifecycle (exit, terminate, wait, zombies, orphans, cleanup) | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-12. Exercised: ending a process with an exit code (the `exit` call and a fault). Not exercised then: `terminate()` (since exercised by the 9.6 demonstration), `wait()`, zombies, orphans |
| Phase 8.4: ring 3 foundation (TSS RSP0, user context, `iretq` entry, user faults, `int 0x80` gate with `exit`, demo behind `ring3demo`) | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-12. **Ring 3 demonstration exercised** 2026-12-12 in QEMU with the Phase 8.4 development ISO (below). Not exercised: timer preemption in ring 3, `terminate()`, other user faults |
| Phase 8.5A: kernel system-call infrastructure (dispatcher; `exit`, `write`, `getpid`, `yield`, `uptime`, `get_process_info`; checked user-memory copies; `SYSCALL`/`SYSRET` beside `int 0x80`) | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-13. **Demonstrated** 2026-12-13 in QEMU with the Phase 8.5A development ISO (below): eight ring-3 programs used every call through `SYSCALL` and `int 0x80`, and unknown numbers and invalid pointers were refused. Not exercised: the boot and compile-time test suites, `SYSCALL` on a CPU without it, multi-threaded `exit`. Design: [ARCHITECTURE.md §9](docs/ARCHITECTURE.md) |
| Phase 8.5B: user-space system-call library (C++ wrappers, `Result`/`Error`, process information, `print`/`println`, start-up and exit runtime, separate user build) and eight C++ applications, demo behind `userlibdemo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-13. **Demonstrated** 2026-12-13 in QEMU with the Phase 8.5B development ISO (below): all eight applications ended as expected, every call through the library. Not exercised: the boot and compile-time test suites, the library's rarer error paths, UEFI. Design: [ARCHITECTURE.md §9](docs/ARCHITECTURE.md) |
| Phase 8.6: ELF64 executable loader (static ET_EXEC files from the file system into processes of their own: checks, per-segment permissions, W^X, zero-filled .bss, user stack with a guard) and four ELF programs in the initrd's `/bin`, demo behind `elfdemo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-13. **Demonstrated** 2026-12-13 in QEMU with the Phase 8.6 development ISO (below): 31 of 31 checks in each of three boots; 23 bad files and paths refused with no memory left behind; the four programs loaded, ran and exited as expected. Not exercised: the boot and compile-time test suites, the loader's out-of-memory clean-up, UEFI. Design: [ARCHITECTURE.md §9](docs/ARCHITECTURE.md) |
| Phase 9.1: block device subsystem (generic `BlockDevice` interface with checked requests, device registry with stable ids, RAM-backed device, `fs::Volume` boundary for future file systems), demo behind `blkdemo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-13. **Demonstrated** 2026-12-13 in QEMU with the Phase 9.1 development ISO (below): 69 of 69 checks in each of two boots. Nothing persists on a RAM disk. Not exercised: the boot and compile-time test suites, UEFI. Design: [ARCHITECTURE.md §7, §8](docs/ARCHITECTURE.md) |
| Phase 9.2: ATA/IDE PIO driver (legacy primary and secondary channels, IDENTIFY DEVICE, LBA28 PIO reads and writes with bounded waits, FLUSH CACHE, read-only disks, a lock per channel; disks registered as `ata0`…), a persistent development disk for QEMU (`make disk`, `make run-disk`), shell commands `lsblk` and `readsec`, demo behind `atademo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-13. **Demonstrated** 2026-12-13 in QEMU with the Phase 9.2 development ISO and the development disk (below): 48 of 48 checks in each boot with the disk, writes found intact by the next boot, read-only mode and a boot without a disk as expected; `lsblk` and `readsec` used in the shell. Seen only with QEMU's emulated IDE disk as primary master. Not exercised: slave and secondary-channel disks, timeouts, real hardware, the boot and compile-time test suites, UEFI. Design: [ARCHITECTURE.md §7](docs/ARCHITECTURE.md) |
| Phase 9.3: storage I/O manager (multi-sector and byte-range reads and writes, all arguments checked before any I/O, one sleeping lock per disk shared by its partitions, counters and error records), MBR partition tables (constexpr parser; primary partitions registered as block devices `ata0p1`…, with partition-relative I/O), a partitioned development disk (`make part-disk`, `make run-part-disk`), shell commands `disks`, `partitions`, `diskinfo` and `readsector`, demo behind `iodemo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-14. **Demonstrated** 2026-12-14 in QEMU with the Phase 9.3 development ISO (below): 93 of 93 and 94 of 94 checks with the partitioned disk; 96 of 96 in both runs with a second disk as primary slave; each of five runs found the previous run's writes; 27 of 29 without a disk, where the two failed checks need a disk. The new shell commands were used. Seen only with QEMU's emulated IDE disks on the primary channel. Not exercised: logical partitions, GPT disks beyond detection, the secondary channel, real hardware, the boot and compile-time test suites, UEFI. Design: [ARCHITECTURE.md §7](docs/ARCHITECTURE.md) |
| Phase 9.4: FAT32 file system (boot sector and BPB checks, FAT and cluster management with free-cluster tracking and checks against loops and bad or reserved links, 8.3 and long names, subdirectories, files over many clusters: create, read, write, append, truncate, delete), VFS mount points and a VFS lock, mount and unmount with detection (every FAT32 volume mounted on `/mnt/<device>` at boot), shell commands `write`, `rm`, `truncate`, `mount`, `umount` and `df`, a FAT32 development disk made by mtools (`make fat-disk`, `make run-fat-disk`), demo behind `fatdemo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-14. **Demonstrated** 2026-12-14 in QEMU with the Phase 9.4 development ISO (below): 130 of 130 checks on the fresh disk, then 133 of 133 in each of four more runs, each finding the previous run's files; nothing mounted without a disk; the new shell commands used; mtools on the host read back what the kernel wrote; the 8.6 and 9.3 demonstrations still pass. Seen only with QEMU's emulated IDE disk as primary master. Not exercised: other sector and cluster sizes, a volume reaching 4 GiB files or full directories, failing devices, the boot and compile-time test suites, UEFI. Design: [ARCHITECTURE.md §8](docs/ARCHITECTURE.md) |
| Phase 9.5: FAT32 file system services: metadata (attributes, creation, modification and access times; `stat`, `ls -l`), rename and move of files and directories (`mv`), access control (read-only and read-write mount policies, FAT's read-only attribute, `attrib`; no invented Unix permissions), directory management (lookup through cached entries, `rmdir`, `rm -r`, `mkdir -p`), a bounded sector cache with explicit invalidation (`sync`, `sync -i`), service calls `rename`, `set_attributes`, `sync` and a richer `stat` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-15. **Demonstrated in one QEMU session only** (one boot, 2026-12-14) with the Phase 9.5 development image on a copy of the FAT32 disk: the new commands and the refusals listed below; mtools read the result back. **Implemented but not demonstrated**: listed below, among them `rm -r` of a directory with contents, renames in the ramfs, of open files and in case only, and cache replacement. Not run: the boot and compile-time test suites, UEFI. Design: [ARCHITECTURE.md §8](docs/ARCHITECTURE.md) |
| Phase 9.6: file system reliability (recursive removal stops at mount points, moving a missing path reports it, directory moves undone or stopped safely when the disk refuses a write) and user-space file access: system calls `open`, `read`, `write`, `close` and `stat`, file descriptors per process, closed when the process ends, and the user library's wrappers; demo behind `filedemo` | Implemented after 0.1.0; builds with zero warnings; committed 2026-12-15. **Demonstrated** 2026-12-15 in QEMU (BIOS) on copies of the FAT32 disk: 7 of 7 checks in each of two boots, the shell fixes, and directory moves with injected disk errors (below). Not run: the boot and compile-time test suites, UEFI. Design: [ARCHITECTURE.md §6, §8, §9](docs/ARCHITECTURE.md) |
| Stabilization pass before Phase 9.7: FAT32 error handling, ramfs, file services, shell, outdated test expectations | Implemented 2026-12-16; builds with zero warnings. **Demonstrated in part** 2026-12-16 in one QEMU boot (BIOS) with injected disk errors (below). The updated boot tests have not been run; UEFI not demonstrated |
| Phase 9.7: interactive user programs: the shell runs ELF programs from `/bin` or a disk by name, with arguments; programs read the keyboard, start, wait for and end other programs; Ctrl+C ends the program in the foreground; exit statuses are shown; system calls `spawn`, `wait`, `terminate` and `read_key`, keyboard input through `read`, the user library's wrappers; six programs (`args`, `guess`, `keys`, `spin`, `launcher`, `spawntest`) | Implemented 2026-12-16, after 0.1.0; builds with zero warnings; **committed 2026-12-17**. **Demonstrated** 2026-12-16 in QEMU (BIOS) in the text console and on the desktop (below). Not run: the boot and compile-time test suites, UEFI. Design: [ARCHITECTURE.md §6, §7, §9](docs/ARCHITECTURE.md) |
| Phase 9.8: a current directory per process; system calls 14–21 (directories, `rename`, `pipe`, `set_stream`); pipes and standard streams; the shell's `<`, `>`, `>>` and `\|`; `seq`, `wc`, `grep`, `upper`, `head`, `ticker`, `fstest`, `pipetest`; File Manager, Applications, System Information, Settings | Implemented 2026-12-18 to 2026-12-19; builds with zero warnings; committed (`56f5b7d`, `8f49343`). **Demonstrated** 2026-12-19 in QEMU on BIOS and **UEFI**, with a FAT32 file kept across BIOS and UEFI boots (the ROADMAP's 9.8 section). No test suite run |
| Phase 10: hardware discovery and device management: PCI configuration access, enumeration and identification; the local APIC for MSI, MSI vectors, shared IRQ lines, PCI interrupt routing; ACPI tables and fixed-hardware power management (S5, reset register, power button); a driver framework (with a driver for QEMU's edu device); a device registry with detach and attach; `/bin/hwinfo`; the Device Manager | Implemented 2026-12-21, after 0.2.0; a clean build with zero warnings; one local commit. **Demonstrated** 2026-12-21 in QEMU: 135 of 135 checks on i440FX and Q35, BIOS and UEFI (below). MSI-X not demonstrated then (since Phase 11 it is); no test suite run; not in a release |
| Phase 11: storage drivers: PCI BARs above 4 GiB mapped uncached; the VirtIO PCI transport, feature negotiation, virtqueues and block driver; an asynchronous, interrupt-driven request engine with DMA bounce buffers; the AHCI driver and its SATA disks; the new disks in the device registry, the Device Manager and System Information; their partitions and FAT32 volumes mounted at boot and after an attach | Implemented 2026-12-21, finished 2026-12-22, after 0.2.0; a clean build with zero warnings; one local commit. **Demonstrated** 2026-12-21 and 2026-12-22 in QEMU on i440FX and Q35, BIOS and UEFI, with MSI-X, MSI and INTx: disks, shell, timeouts and recovery, desktop (below). No test suite run; not in a release |
| Phase 12: networking: a network device interface and the Intel 8254x (e1000) driver; Ethernet, ARP, IPv4, ICMP, UDP, TCP, a DHCP client and a DNS resolver; sockets with system calls 24–33 and the user library's wrappers; `ping`, `nslookup`, `netcat`, `echod`, `httpget`, `nettest`; `ifconfig`, `arp`, `netstat`, `netdiag`; the Network Manager | Implemented 2026-12-22, after 0.2.0; builds with zero warnings; one local commit. **Demonstrated** 2026-12-22 in QEMU on i440FX and Q35, BIOS and UEFI (below). No test suite run; not in a release |
| Release image 0.2.0 | Generated 2026-12-19 with `make release REQUIRE_UEFI=1`, for BIOS and UEFI. **Demonstrated** the same day in QEMU: BIOS, UEFI and BIOS boots on one copy of the FAT32 disk, 37 of 37 checks, and a boot driven by mouse alone (below). No test suite run; never on real hardware |

"Not run" and "not verified" are literal: the boot test suite (`make test`) and
the systematic checks of Days 3–8 are in the verification backlog in
[docs/ROADMAP.md](docs/ROADMAP.md). "Exercised" means the path was seen working in
QEMU, not that it was tested systematically. Expect bugs.

### Networking (Phase 12, 2026-12-22, after 0.2.0)

An IPv4 network stack in the kernel, from the card to sockets in ring 3:

- **Card**: `e1000`, QEMU's default 82540EM (and `e1000-82545em`), as `eth0`; it can be
  detached and attached. `lo` is always there.
- **Protocols**: Ethernet, ARP, IPv4, ICMP, UDP, TCP, a DHCP client that runs at boot, a
  DNS resolver with a cache. `ip=10.0.2.50/24 gw=10.0.2.2 dns=10.0.2.3` on the kernel
  command line sets a static address, `nodhcp` leaves the card without one.
- **Ring 3**: ten system calls (24–33) for UDP, TCP and ICMP echo sockets, names and a
  microsecond clock, wrapped by `include/user/net.hpp`. In `/bin`: `ping`, `nslookup`,
  `netcat` (a TCP or UDP client), `echod` (an echo server), `httpget` (HTTP/1.0, no TLS)
  and `nettest`, which checks the socket calls over loopback.
- **Shell**: `ifconfig`, `arp`, `netstat` (`-s` counters, `-d` the DNS cache), `netdiag`.
- **Desktop**: the Network icon opens the Network Manager: interfaces with MAC, address,
  link, DHCP lease and traffic; the ARP and DNS caches, sockets and counters; ping, DNS
  lookup and a step-by-step diagnosis; renew the lease, switch an interface off or on.
- **Try it**: `make run` has the card already (QEMU's default). Then `ping 10.0.2.2`,
  `nslookup example.com`, `httpget example.com`. For connections from the host:
  `make run QEMU_EXTRA="-nic user,model=e1000,hostfwd=tcp:127.0.0.1:5007-:7"`, `echod 7` in
  the shell, `nc 127.0.0.1 5007` on the host.

QEMU's user network answers pings to 10.0.2.2 itself but usually passes none to other
hosts, so `ping example.com` times out there while TCP and DNS work. Details, evidence
and limits: the Phase 12 section of [docs/ROADMAP.md](docs/ROADMAP.md); design:
[ARCHITECTURE.md §7, §9](docs/ARCHITECTURE.md).

### Storage drivers (Phase 11, 2026-12-21 to 2026-12-22, after 0.2.0)

Disks beyond the legacy IDE ports, on the Phase 10 driver framework:

- **VirtIO block** (`virtio-blk`): QEMU's `virtio-blk-pci` disks as `vblk0`, `vblk1`…,
  through the modern VirtIO 1.x interface (transitional devices included; legacy-only
  devices are refused), 512- or 4096-byte sectors, read-only disks, flush, the serial.
- **AHCI** (`ahci`): SATA disks behind an AHCI controller (QEMU's `ich9-ahci`, and Q35's
  built-in one) as `sata0`, `sata1`…, LBA48 DMA, FLUSH CACHE; CD drives and port
  multipliers are left alone.
- **How they work**: DMA into bounce buffers that the driver owns, up to 8 requests in
  flight per disk, completions by MSI-X, MSI or INTx (`nomsi`), the calling thread
  asleep meanwhile; a request that takes over 8 s resets the device (VirtIO) or the
  port (AHCI) and fails with "device timeout"; device errors come back as errors.
  64-bit BARs above 4 GiB (OVMF puts the virtio BARs there on Q35) are mapped uncached.
- **Files**: their MBR partitions (`vblk0p1`, `sata0p1`…) and FAT32 volumes are mounted
  on `/mnt/<device>` at boot, next to the IDE disk's, and again after `devctl attach`;
  read-only disks are mounted read-only.
- **Where to look**: `disks`, `diskinfo <device>` (DMA, interrupts, the request queue,
  timeouts and resets), `devices` (each disk under its controller), `devctl detach`
  (refused while a volume is mounted), `hwinfo`; on the desktop the Device Manager and
  System Information's storage rows ("DMA + IRQ").
- **Try it** with copies of the FAT32 disk (`make fat-disk`), never the original:
  `make run QEMU_EXTRA="-drive if=none,id=v0,file=<copy1>,format=raw -device
  virtio-blk-pci,drive=v0 -device ich9-ahci,id=ahci -drive
  if=none,id=s0,file=<copy2>,format=raw -device ide-hd,drive=s0,bus=ahci.0"`.
  `diskdemo` on the kernel command line (GRUB's editor) runs the kernel's
  demonstration, which writes to disks whose sector 0 says `VALKRYIE-SCRATCH v1` and
  to every FAT32 volume on a VirtIO or SATA disk: use disposable images.

Details, evidence and limits: the Phase 11 section of [docs/ROADMAP.md](docs/ROADMAP.md);
design: [ARCHITECTURE.md §4, §7, §8](docs/ARCHITECTURE.md).

### Hardware discovery and device management (Phase 10, 2026-12-21, after 0.2.0)

What the kernel now finds on its own, and how to look at it:

- **At boot** the log shows the ACPI tables (RSDP from GRUB, RSDT or XSDT, FADT, MADT,
  HPET, MCFG on Q35), the local APIC switched on for MSI, every PCI function with its
  class, names, BARs, interrupt and capabilities (ECAM on Q35, mechanism #1 on the
  i440FX), ACPI mode and the power button, then which driver took each PCI function
  (`dev: 00:01.1 bound to ata: ...`) and which have none yet (`no network driver yet`).
- **Shell**: `devices` (the device tree), `devices -l`, `devinfo <id>`, `lspci -v`,
  `acpi`, `interrupts`, `drivers`, and `devctl detach|attach <id>` for a driver that
  can let go of its device.
- **Ring 3**: `hwinfo`, `hwinfo pci`, `hwinfo irq`, `hwinfo <id>` read the same
  registry through system calls 22 and 23.
- **Desktop**: the Devices icon opens the Device Manager (tree, details, live interrupt
  counters, Detach and Attach); System Information has a Hardware section.
- **Power**: `shutdown` and the machine's power button (`system_powerdown` in QEMU's
  monitor) sync the disks and power off through ACPI S5; `reboot` uses the FADT's reset
  register where there is one (Q35).
- **Try it** with QEMU's edu test device, which the edu driver drives with MSI and DMA:
  `make run QEMU_EXTRA="-device edu"`, or `-M q35` for ECAM. `nomsi` on the kernel
  command line puts PCI on INTx.

Details, evidence and limits: the Phase 10 section of [docs/ROADMAP.md](docs/ROADMAP.md);
design: [ARCHITECTURE.md §5, §7](docs/ARCHITECTURE.md).

### Release 0.2.0

`make release REQUIRE_UEFI=1 SOURCE_DATE_EPOCH=1797701883`, from the commit
`release: VALKRYIE OS 0.2.0`, produced in the local build directory (`build/` is
not in git, and nothing has been uploaded):

```
build/release/valkryie-0.2.0-x86_64/
├── valkryie-0.2.0-x86_64.iso   18,253,824 bytes, BIOS + UEFI
├── valkryie.elf                kernel with debug symbols
├── README.txt  RELEASE-NOTES.txt  LICENSE.txt  BUILDINFO.txt
└── SHA256SUMS                  checksums of the ISO and the kernel
```

Boot it with a copy of the FAT32 development disk (`make fat-disk`), so that files
persist:

```bash
cp disks/valkryie-fat-disk.img /tmp/disk.img
qemu-system-x86_64 -m 256M -serial stdio \
    -cdrom build/release/valkryie-0.2.0-x86_64/valkryie-0.2.0-x86_64.iso \
    -drive file=/tmp/disk.img,format=raw,if=ide,index=0,media=disk -boot order=d
```

On 2026-12-19 the image booted headless in QEMU, driven by a script.
- **BIOS:** directory and file work on `/mnt/ata0p1`, redirection and pipes, the
  ring-3 self-checks `fstest` and `pipetest`, and every desktop application: the
  File Manager made a folder and a file, and Applications started `/bin/seq 3`.
- **UEFI:** the same files were read and extended.
- **BIOS again:** everything read back.
- 37 of 37 checks passed. A fourth boot drove the desktop by mouse alone.

The kernel and the initrd are reproducible from the same sources and
`SOURCE_DATE_EPOCH`, but the ISO is not: `grub-mkrescue` adds the wall-clock time
and random serial numbers. What was released and how it was checked:
[docs/RELEASE.md](docs/RELEASE.md). What changed:
[release/RELEASE-NOTES.txt](release/RELEASE-NOTES.txt) and [CHANGELOG.md](CHANGELOG.md).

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

### Interactive user programs (Phase 9.7, 2026-12-16, after 0.1.0)

Type the name of a program in `/bin`, with arguments, at the shell's prompt:

```
valkryie:/> args one "two words"
args: argc is 3
args:   arg(0) = "/bin/args"
args:   arg(1) = "one"
args:   arg(2) = "two words"
args: exited with code 2
valkryie:/> spin
spin: process 8 computes until it is stopped
^C
spin: interrupted by Ctrl+C, exit code 130
```

A program in the foreground has the keyboard until it ends; Ctrl+C ends it and the
programs it has started. `run -b <program>` starts one in the background, `ps` shows the
PIDs, `kill <pid>` ends a program, and a path such as `/mnt/ata0p1/args` runs a file
from a disk. The programs to try:

| Program | Shows |
|---|---|
| `args [text]...` | the arguments it was given; exits with their number |
| `guess [limit]` | a number game: line input |
| `keys [seconds]` | each key press as a program gets it |
| `spin [seconds]` | a busy loop that never calls the kernel, for Ctrl+C |
| `launcher` | a command prompt in ring 3 that starts other programs, `&` for the background |
| `spawntest` | checks the calls and their refusals by itself |

`hello`, `sysinfo`, `procdemo` and `perms` (ends with a page fault, on purpose) of
Phase 8.6 run from the shell too. In a program:

```cpp
#include "user/ulib.hpp"
using namespace valk;

int main() {
    ulib::print("Program to run: ");
    char buffer[64];
    lib::StringView line;
    const ulib::Result<bool> read = ulib::read_line(buffer, line);
    if (read.ok() && read.value() && line == "args") {
        const char* const arguments[] = {"from", "ring 3"};
        const ulib::Result<ulib::ExitStatus> status = ulib::run("/bin/args", arguments);
        if (status.ok()) {
            ulib::println("it exited with code %d", status.value().m_code);
        }
    }
    return ulib::argc() - 1;
}
```

The development ISO `build/dev/phase9.7/valkryie-phase9.7-dev.iso` is local only, not a
release. **Demonstrated** in QEMU (BIOS, `qemu64`, 256 MiB), in the text console and on
the desktop, with keys sent by a script:

- programs from `/bin` and from a copy of the FAT32 disk, with up to 15 arguments;
  exit codes, a crash and an interruption shown by the shell;
- unknown names, a text file, a directory and damaged ELF files refused with a message;
- line input with Backspace, Ctrl+D and typing ahead; single keys with Shift and Ctrl,
  arrows and function keys;
- Ctrl+C on a busy loop, on a program inside `launcher`, on a launcher inside a
  launcher, on a launcher with two programs in the background, and at twelve moments of
  a program that was starting and ending others: each time the shell came back and
  no process was left;
- 53 programs at once and the next one refused, 100 more one after another, heap blocks
  equal before and after;
- the desktop, the System Monitor, and the demonstrations of 8.4 to 8.6 and 9.6.

**Implemented, not demonstrated**: listed in [docs/ROADMAP.md](docs/ROADMAP.md), section
9.7, among them running out of memory while a program starts, a full key queue, and UEFI.

### Stabilization pass (2026-12-16, after Phase 9.6)

A review of the file system, storage I/O, memory, process and system-call code
before Phase 9.7, with no new features. The device drivers (ATA included) and the
desktop were not part of it. It found ten defects, all by reading the code, and
fixed them:

- **FAT32:** a truncation or a write that the disk refuses half-way no longer
  leaves the file in memory at odds with its clusters on the disk; an entry
  write reported as failed is read back before anything is undone; a cluster
  that could not be linked is freed again; a directory cut short by a read
  error is counted again; a completely full directory is accepted.
- **ramfs:** removing a file frees its contents.
- **File services:** the current directory is recognized under another spelling
  (case or 8.3 alias), so it cannot be removed, moved or unmounted that way.
- **Shell:** `ls` reports a directory it cannot read instead of calling it
  empty, and a path that grows too long is refused instead of cut short.

The compile-time tests and the boot tests still expected addresses and log lines
from before the direct map (3.2) and the framebuffer console (3.4). They now
expect today's.

**Seen in one boot** (BIOS, `qemu64`, text console, a copy of the FAT32 disk on
which QEMU refused two chosen writes and every read of one sector):

- A `write` over a 3040-byte file failed with an I/O error and left the file as
  it was; appending to it and truncating it then worked.
- The first write to an empty file failed and left it empty; the next succeeded.
- `ls` of the unreadable directory said `I/O error`.
- `rmdir` and `mv` of the current directory under another case were refused.
- Ordinary commands on the ramfs and the FAT32 volume worked, and a checker on
  the host found the volume consistent afterwards.

**Not demonstrated:** the other fixes and branches, listed in
[docs/ROADMAP.md](docs/ROADMAP.md). The old kernel was not booted to reproduce
the defects. `make test` and the full `make check-*` targets were not run.

### User-space file access (Phase 9.6 development image, after 0.1.0)

Ring-3 programs can use files, through the same VFS, mounts and access rules as
the shell:

```cpp
#include "user/ulib.hpp"
using namespace valk;

int main() {
    const auto file = ulib::open("/mnt/ata0p1/notes.txt",
                                 ulib::kOpenWrite | ulib::kOpenCreate | ulib::kOpenAppend);
    if (!file.ok()) {
        ulib::println("cannot open it: %s", ulib::error_name(file.error()));
        return 1;
    }
    ulib::require(ulib::write(file.value(), "a line\n").ok(), "the line is written");
    return ulib::close(file.value()).ok() ? 0 : 1;
}
```

- **System calls.** `open(path, flags)`, `read`, `write`, `close` and
  `stat(path, record, size)` (`include/syscall/abi.hpp`). Every pointer, path,
  flag and descriptor is checked; a refusal is a negative code, never a fault in
  the kernel. Read-only mounts and FAT's read-only attribute apply.
- **Descriptors** belong to the process: up to 16, from 3, each with its own
  position. What a process leaves open is closed when it ends, however it ends.
  A file that any process has open cannot be removed.
- **Termination.** A process terminated in the middle of a file operation
  finishes that operation first, so no file or directory is left half-changed.
- **Reliability.** `rm -r` refuses a path with a file system mounted on it or
  below it. A directory move whose disk write fails is undone; if the disk
  refuses that too, the volume becomes read-only and says so.

**Demonstrated** 2026-12-15 in QEMU (BIOS, `qemu64`) on copies of the FAT32
development disk:

- "VALKRYIE OS (user file demo)", two boots, 7 of 7 checks each: `/bin/files`
  read what mtools had written, read back the 10000 bytes it wrote, found the
  line of the boot before, and had 32 invalid calls refused with the expected
  codes; three `/bin/fileshare` at once appended 60 unbroken lines to one file;
  `/bin/filewriter`, terminated five times inside a file operation, left the
  volume's free space as it was.
- In the shell: `mv` and `rm` of missing paths, `rm -r` on `/`, `/mnt` and a
  mounted volume refused, `rm -r` of a directory with a file in it.
- Directory moves while QEMU refused writes to one chosen sector (three
  different ones): each reported an I/O error and left both directories as they
  were. With the undoing refused as well, the volume became read-only.
- A host-side checker written for this read every volume afterwards: all
  consistent, except, as intended, the one whose undoing was refused.

**Not demonstrated:** such failures with long names over several sectors or in a
directory that has to grow, a failure while a file is created, ring-3 access to
files of the in-memory root, and UEFI. No test suite was run.

Logs and screendumps are in `build/dev/phase9.6/` (local only). Evidence:
[docs/ROADMAP.md](docs/ROADMAP.md), task 9.6; [CHANGELOG.md](CHANGELOG.md).

### FAT32 file system services (Phase 9.5 development image, after 0.1.0)

Phase 9.5 extends the Phase 9.4 FAT32 file system into a more complete
storage service. The block layer, the ATA driver and the storage I/O manager
are unchanged.

- **Metadata.** `stat` and `ls -l` show a file's size, attributes and
  creation, modification and access times, as FAT keeps them; ramfs keeps no
  times. Writes and truncation update the modification time and keep the
  creation time and attributes. Rename keeps everything.
- **Rename and move** (`mv`, `sys::rename()`). Files and directories can be
  renamed in place, moved between directories of one volume, or both. A moved
  directory's `..` is updated, long names are written again for the new
  name, and open files stay open.
  - Refused: a directory moved into itself, a move between two file systems
    (nothing is copied), an existing target, a mount point, and the current
    directory.
- **Access control** (`include/fs/access.hpp`). One rule, asked by every
  changing VFS call: a read-only mount refuses every change, and FAT's
  read-only attribute refuses writes, truncation and removal (but not
  renaming). There are no owners, groups or Unix permission bits: FAT has
  none, and VALKRYIE does not pretend otherwise. `attrib` shows and changes
  the read-only, hidden, system and archive attributes.
- **Directories.** Lookups ask the directory's cached entries before they scan
  the disk. `rmdir` removes empty directories only, `rm -r` removes a tree,
  and `mkdir -p` creates the missing parents.
- **Sector cache** (`include/fs/sector_cache.hpp`). 32 KiB per mounted volume,
  least-recently-used replacement. It holds the FAT (written back on commit,
  to both FAT copies) and the directories (written through). File data
  bypasses it, and every data write invalidates the cached sectors it covers.
  `sync` writes every volume out; `sync -i` also drops the caches.

The list above is what is implemented. What was seen working is narrower.

**Demonstrated**, in one QEMU session (a single boot on 2026-12-14, BIOS,
`qemu64`) on a copy of the FAT32 development disk. The shell showed:

- `ls -l` and `stat` on the files mtools wrote, with their times;
- `mkdir -p`, `write`, then `mv` of the new file into a subdirectory under a
  long name, with the same creation time afterwards;
- a directory moved up a level, another renamed;
- `mv` of a directory into itself refused (`invalid argument`), and of a ramfs
  file onto the FAT32 volume refused (`cannot move between file systems`);
- `attrib +r`: then `write -a` and `rm` were refused (`permission denied`),
  `mv` worked, and `attrib` still showed the bit;
- a read-only mount refusing `write` and `mv` (`read-only file system`), with
  `stat` reporting it;
- `rmdir` refusing a non-empty directory and a file, then `rm -r` and
  `rmdir` each removing a directory that was empty by then;
- `sync -i` logging each volume's cache counters (on the first volume 532
  hits, 11 misses).

mtools then read the disk on the host: the renamed directory and the moved
file with their long names, the read-only and archive attributes, the file's
contents, identical FAT copies, a free-cluster count that agrees with
FSInfo's, and unchanged sectors outside the volumes. Screendumps and logs are
in `build/dev/phase9.5/`. The final development ISO there
(`valkryie-phase9.5-dev.iso`, local only, not a release) was built after the
session and was not booted itself; its kernel differs from the demonstrated
one (`session-image/`) in debug information only.

**Implemented, not demonstrated:**

- `rm -r` of a directory that still has contents;
- renaming inside the in-memory root, renaming an open file, a case-only
  rename;
- the refusals for an existing target, a mount point and the current
  directory;
- the content of a moved directory's `..` entry (written, not inspected);
- a later write to an existing file keeping its creation time;
- truncating a read-only file, clearing an attribute, the hidden and system
  attributes, and creating, removing or changing attributes on a read-only
  mount;
- cache replacement (the session used at most 11 of 64 slots) and `sync`
  without `-i`;
- a second boot that finds the changes again (only mtools on the host read
  them back).

No test suite was run.

Evidence: [docs/ROADMAP.md](docs/ROADMAP.md), task 9.5; [CHANGELOG.md](CHANGELOG.md).

### FAT32 file system demonstration (Phase 9.4 development image, after 0.1.0)

Phase 9.4 adds the first disk file system, FAT32, on the Phase 9.1–9.3
storage stack. That stack itself is unchanged: the driver reads and writes
only through the storage I/O manager, and only inside its partition.

- **FAT32 driver** (`include/fs/fat32.hpp`, `filesystem/fat32/`; the on-disk
  format is the constexpr `include/fs/fat32_format.hpp`, with 89
  compile-time checks).
  - **Boot sector and BPB** are parsed field by field and checked. Volumes
    with fewer than 65525 clusters are FAT12/16 and are refused.
  - **FSInfo and free clusters.** At mount the whole FAT is scanned for free
    and bad clusters; FSInfo is only a hint, and is kept current after every
    change.
  - **Cluster chains.** Allocation and freeing, with every link checked
    before use: a loop, a free, bad or reserved value inside a chain, or a
    cluster number past the volume makes the file "corrupt", and it is then
    neither read nor freed.
  - **Names.** 8.3 short names (with Windows NT's lower-case flags) and long
    names (checksums, numeric tails such as `LONGFI~1.TXT`), compared without
    regard to case.
  - **Directories and files.** The root and subdirectories. Files over any
    number of clusters can be created, read, written, appended to, truncated
    and deleted.
  - **All or nothing.** A write takes every cluster it needs first, so a full
    volume stores nothing of it.
  - **Durability.** Every change ends with the FAT (both copies), FSInfo and
    a cache flush on the disk.
- **VFS** (`include/fs/vfs.hpp`). Mount points let a FAT32 volume cover a
  directory of the in-memory root. A sleeping VFS lock replaces "interrupts
  off", because disk I/O waits. `fs::Node` gains `remove`, a sized `truncate`
  and the statuses a disk can return.
- **Mounting** (`include/fs/mounts.hpp`). Detection and mounting by device
  name. At boot every FAT32 volume found is mounted on `/mnt/<device>`.
- **Shell.** `ls`, `cat`, `cd`, `pwd`, `mkdir` and `touch` work across mount
  points unchanged. New commands:
  - `write [-a] <file> [text]...`
  - `rm <path>...`
  - `truncate <file> <bytes>`
  - `mount [-r] [device] [directory]`
  - `umount <directory>`
  - `df`

`make fat-disk` creates the FAT32 development disk
`disks/valkryie-fat-disk.img` with `scripts/make-fat-disk.sh`. It is 128 MiB
raw, ignored by Git, and never overwritten once it exists. mtools formats and
fills it, and the same tools later read back what the kernel wrote. Its MBR
has:

- **Entry 1:** FAT32 `VALKFAT32`, 1 KiB clusters, with mtools' test files:
  short, lower-case and long names, nested directories, a 31-cluster file, an
  empty file and a directory of 40 entries.
- **Entry 2:** FAT32 `VALKFULL`, with exactly 64 clusters free and three files
  whose cluster chains are broken on purpose: a loop, a reserved value and a
  bad cluster.
- **Entry 3:** a Linux partition with text markers. No FAT32 operation may
  touch it, nor the gap before entry 1 or the sectors after entry 3.

`make run-fat-disk` boots the ISO with this disk as primary IDE master.

The development ISO `build/dev/phase9.4/valkryie-phase9.4-dev.iso` (local only,
not a release) boots "VALKRYIE OS (FAT32 demo)" (`fatdemo`) by default. Its
serial logs, screendumps and host checks are in `build/dev/phase9.4/`. Results
in QEMU (BIOS, `qemu64`):

- **The FAT32 disk as primary master:** 130 of 130 checks on the fresh disk,
  then 133 of 133 in each of four more runs. The extra checks are the
  previous run's files, which every run found intact.
- **No disk** (the CD-ROM only, as with `make run`): nothing is mounted, and
  the demonstration reports that the development disk is missing.
- **What the checks covered:**
  - Detection: the MBR and the Linux partition are not taken for FAT32.
  - The BPB and FSInfo against mtools' figures.
  - Mount, unmount and the refusals: the same device twice, no file system,
    an open file, the current directory inside the mount.
  - Reading every file mtools wrote, by long name, short name and in any
    case.
  - Creating, writing in pieces across sectors and clusters, appending,
    overwriting, truncating and removing files and directories. Every
    cluster came back afterwards.
  - Invalid, taken and too long names refused.
  - Two threads writing at once.
  - The three broken chains reported as corrupt and never freed.
  - A full volume refusing a write without storing any of it, then filled
    exactly.
  - A read-only mount refusing changes.
  - Every marker outside the volumes unchanged, and both FAT copies
    identical.
- **Shell:** `mount`, `df`, `ls`, `cd`, `pwd`, `mkdir`, `touch`, `write`,
  `write -a`, `cat`, `truncate`, `rm`, `umount`, `mount -r` and their
  refusals, plus the older commands (`ls /`, `cat /etc/motd`, `version`,
  `lsblk`, `help`), in 11 screendumps.
- **Independent check:** mtools on the host listed and printed the files and
  long names the kernel wrote, followed their cluster chains, agreed on the
  free space, and found both FAT copies identical. A 25500-byte file equals a
  copy the host regenerated. Every sector outside the two volumes is
  byte-identical to the fresh image.
- **Regression:** the Phase 8.6 ELF demonstration (31 of 31) and the Phase 9.3
  storage I/O demonstration (94 of 94) still pass on this kernel.
- **Build:** a full rebuild completed with zero warnings.

Evidence: [docs/ROADMAP.md](docs/ROADMAP.md), task 9.4.

### Storage I/O and partition demonstration (Phase 9.3 development image, after 0.1.0)

Phase 9.3 adds a storage I/O manager over the Phase 9.1 block layer and MBR
partitions on top of it. The ATA driver (9.2) is unchanged:

- **Storage I/O manager** (`include/storage/io.hpp`). This is the one way for
  kernel code to read and write a registered device:
  - Whole sectors, any number per call up to 4 MiB, split into requests of
    at most 128 sectors.
  - Byte ranges at any offset. Partly covered sectors are read, patched and
    written back (read-modify-write).
  - Flush.
  - Every argument is checked before the first request, so a refused call
    reaches neither the device nor the buffer.
  - Each result names what failed, at which sector, and how much was done
    before the failure.
- **Synchronization.** One sleeping lock per physical disk, shared by its
  partitions, is held for a whole call, so two calls on one disk never
  interleave. A waiting thread gives up after a timeout, and the lock of a
  thread that ended is taken over. `DeviceGuard` holds the lock across several
  calls of one thread.
- **MBR parsing** (`include/storage/mbr.hpp`, constexpr, with compile-time
  checks). It reads the disk signature and four entries. A non-MBR sector, a
  protective MBR (GPT) and a missing table are told apart. Entries that are
  empty, overlap, cover sector 0 or extend past the disk are rejected.
  Extended partitions are recorded, but the logical partitions inside them are
  not read.
- **Partition registry** (`include/storage/partitions.hpp`). At boot every disk
  is scanned. Each primary partition becomes a block device of its own,
  `ata0p1` to `ata0p4`. I/O on it is partition-relative (sector 0 is the
  partition's first sector), and a request past its end is refused. While
  partitions exist, the disk cannot be removed.
- **Shell** (read-only):
  - `disks`: disks and their partitions.
  - `partitions`: each scanned disk's table.
  - `diskinfo <device>`: geometry, position on the disk, counters, lock and
    last error.
  - `readsector <device> <sector> [bytes] [offset]`: part of a sector in hex
    and ASCII, through the I/O manager.

`make part-disk` creates the partitioned development disk
`disks/valkryie-part-disk.img`. It is 64 MiB raw, ignored by Git, and never
overwritten once it exists. Its MBR has:

- Entry 1: bootable, type 0x0C, unformatted.
- Entry 2: type 0x83.
- Entry 3: an extended partition with an empty EBR.

Text markers sit in the partitions' first and last sectors. `make
run-part-disk` boots the ISO with this disk as primary IDE master. The Phase 9.2
disk is a separate file and is not touched.

The development ISO `build/dev/phase9.3/valkryie-phase9.3-dev.iso` (local only,
not a release) boots "VALKRYIE OS (storage I/O demo)" (`iodemo`) by default.
Its serial logs and screendumps are in `build/dev/phase9.3/`. Results in QEMU
(BIOS, `qemu64`):

- **Partitioned disk as primary master:** 93 of 93 checks, then 94 of 94 (the
  extra check is the previous run's data).
- **Partitioned disk plus a copy of the Phase 9.2 disk as primary slave:** 96
  of 96 checks in both runs. The slave was found as `ata1`. Its copy was only
  read, and its SHA-256 was unchanged afterwards.
- **Persistence:** over five runs on the partitioned disk, each run found the
  300 sectors the previous run had written inside `ata0p2` intact.
- **No disk** (the CD-ROM only, as with `make run`): 27 of 29. The two failed
  checks need an ATA disk and report that none is attached. They are not
  implementation failures.
- **What the checks covered:**
  - The table was found (`ata0p1`, `ata0p2`, the extended entry recorded).
  - Partition-relative reads equal the disk's sectors at the partition's
    offset.
  - Multi-sector reads and writes: 300 sectors in one call, as 3 requests.
  - Byte ranges across sector boundaries, with every byte around them
    unchanged.
  - Requests past and across a partition's end were refused, and the
    sectors beyond it were unchanged.
  - The lock: a reader of `ata0p1` waited while `ata0p2` was held, a wait
    timed out, a lock left by an ended thread was taken over, and two threads
    doing 256 read-modify-writes each on one sector lost nothing.
  - A RAM disk that fails mid-transfer reported the failing sector and the
    work done before it.
  - RAM disks with overlapping, extended, non-MBR and GPT tables, and with
    4096-byte sectors.
- **Shell:** `disks`, `partitions`, `diskinfo` and `readsector` showed the
  disks, the table, the markers and the previous run's record. An unknown
  device and a sector past a partition's end were refused.
- **Build:** a full rebuild completed with zero warnings.

Evidence: [docs/ROADMAP.md](docs/ROADMAP.md), task 9.3.

### ATA disk demonstration (Phase 9.2 development image, after 0.1.0)

Phase 9.2 adds the first driver for real (emulated) storage hardware, an
ATA/IDE PIO driver under the Phase 9.1 block layer:

- **Channels** (`include/drivers/ata.hpp`): the two legacy IDE channels,
  primary at `0x1F0`/`0x3F6` and secondary at `0x170`/`0x376`, each with a
  master and a slave, in one configuration table. Commands are polled (the
  channel's interrupt is off), every wait has a time limit, and a sleeping
  lock per channel keeps two threads from mixing commands on shared registers.
- **Detection and IDENTIFY DEVICE**: at boot the kernel resets each channel,
  tells ATA disks from ATAPI and SATA devices by their signatures, and asks
  each ATA disk for its IDENTIFY data: model, serial number, firmware, sector
  count, LBA28/LBA48 support, logical sector size, write cache. Each ATA disk
  becomes a block device, `ata0`, `ata1`, …; other devices (QEMU's CD-ROM
  drive) are logged and left alone. Absent drives are reported at once; a
  drive that stops answering costs at most its timeout.
- **LBA28 PIO reads and writes** of up to 128 sectors per request, FLUSH CACHE,
  read-only disks (`ataro` on the kernel command line), and errors as status
  codes: out-of-range requests are refused before the drive sees them, and a
  drive's own error (ERR, with its error register) or a timeout comes back as
  `I/O error` or `timeout`.
- **Shell**: `lsblk` lists the block devices; `readsec <device> <sector>
  [bytes]` shows the start of a sector in hex and ASCII (read-only).

`make disk` creates the development disk `disks/valkryie-dev-disk.img` (32 MiB,
raw, ignored by Git; never overwritten once it exists) and `make run-disk`
boots the ISO with it as the primary IDE master; QEMU writes to the file
directly, so the disk keeps its contents between launches.

The development ISO `build/dev/phase9.2/valkryie-phase9.2-dev.iso` (local
only, not a release) boots "VALKRYIE OS (ATA disk demo)" (`atademo`) by
default. In QEMU (BIOS, `qemu64`) with the development disk attached, each boot
ended with `ata-demo: all 48 checks passed`:

- The disk was found as primary master and registered as `ata0`: `"QEMU
  HARDDISK"`, serial `QM00001`, 65536 sectors of 512 bytes (32 MiB), LBA28 and
  LBA48, write cache with FLUSH CACHE. The CD-ROM drive was recognized as
  ATAPI and not registered.
- Sectors written and read back byte for byte: 8 sectors, then 128 in one
  command; sector 0 and the last valid sector (65535) written, read back and
  restored. What one boot wrote, the next boot found intact.
- 10 invalid requests (past the end, crossing it, LBA 2^28, zero or 129
  sectors, wrong buffer sizes, null and user-space buffers) were refused
  without a command reaching the drive; a read past the end sent to the drive
  itself came back as the drive's own error, and the next command worked.
- Two threads wrote and read on the same channel at once, 24 rounds each, all
  verified; a RAM disk still worked beside the ATA disk.
- Without a disk, the kernel found no ATA drive and booted normally. With
  `ataro` (on a copy of the disk), every write was refused and the copy was
  unchanged.
- In the shell: `lsblk`, then `readsec ata0 1 128`, `readsec ata0 65535 64`
  and `readsec ata0 0 64` showed the demonstration's record, the footer and
  the disk's header; `readsec ata0 65536` was refused.

Evidence: [docs/ROADMAP.md](docs/ROADMAP.md), task 9.2.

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
| CPU | GDT + TSS (double fault on its own stack), IDT, exception reports with a register dump, 8259 PIC, PIT at 100 Hz; the local APIC in virtual-wire mode for MSI and MSI-X, shared IRQ lines (Phase 10) |
| Memory | Bitmap frame allocator (RAM below 4 GiB), kernel page tables with a 4 GiB direct map and per-section permissions (NX, W^X), kernel heap; device memory above 4 GiB mapped uncached (Phase 11) |
| Threads | Kernel threads, preemptive round-robin scheduler (10 ms), sleeping, wait queues with timeouts |
| Drivers | Serial COM1 (kernel log), VGA text, linear framebuffer, PS/2 keyboard and mouse, CMOS RTC, reboot and power off (ACPI S5 and reset register since Phase 10), ATA/IDE disks (polled PIO, LBA28; Phase 9.2), QEMU's edu device (Phase 10), VirtIO block disks and SATA disks behind AHCI (DMA, MSI-X/MSI/INTx; Phase 11), Intel 82540EM/82545EM Ethernet (Phase 12) |
| Hardware | ACPI tables (RSDT/XSDT, FADT, MADT, MCFG, HPET) and fixed-hardware power management (ACPI mode, S5, reset register, PM timer, power button); PCI configuration access (mechanism #1 or ECAM), enumeration across bridges, names; MSI-X, MSI and INTx for PCI functions; a driver framework (match tables, BARs, interrupts, DMA buffers); one device registry for every bus, with detach and attach (Phase 10) |
| Files | VFS with an in-memory filesystem, filled at boot from an initrd (USTAR); mount points, and FAT32 volumes on disk partitions mounted on `/mnt/<device>` at boot (Phase 9.4); metadata, rename and move, read-only mount policies and attributes, a sector cache (Phase 9.5); system calls on files and descriptors per process for ring-3 programs (Phase 9.6); a current directory per process, directory calls, pipes, standard input and output per process (Phase 9.8) |
| Storage | Block device interface with checked sector requests, a device registry, RAM disks, volumes for future disk file systems (Phase 9.1); ATA/IDE disks as block devices `ata0`…, found at boot (Phase 9.2); a storage I/O manager (multi-sector and byte-range transfers, a lock per disk) and MBR primary partitions as block devices `ata0p1`… (Phase 9.3); FAT32 on a partition or a whole disk: 8.3 and long names, subdirectories, files over many clusters, create, read, write, append, truncate, remove, mount and unmount, read-only mounts (Phase 9.4); timestamps and attributes, rename and move, a bounded sector cache (Phase 9.5); VirtIO and SATA disks as `vblk0`… and `sata0`…, with an asynchronous request engine (several requests in flight, interrupts, timeouts and device recovery), their partitions and FAT32 volumes like the IDE disk's (Phase 11) |
| Network | Interfaces `lo` and `eth0`…, Ethernet, ARP cache, IPv4 with a default route, ICMP echo and errors, UDP, TCP (client and server, retransmission, flow control), DHCP client, DNS resolver with a cache; UDP, TCP and ICMP echo sockets per process (Phase 12) |
| Shell | Line editing and history; redirection `<`, `>`, `>>` and pipelines of up to four commands with `\|` (Phase 9.8); `help`, `clear`, `echo`, `version`, `meminfo`, `uptime`, `date`, `cpuinfo`, `ps`, `programs`, `run [-b]`, `kill`, `sleep`, `ls`, `cat`, `pwd`, `cd`, `mkdir`, `touch`, `write`, `rm [-r]`, `truncate`, `mv`, `stat`, `attrib`, `rmdir`, `mkdir -p`, `ls -l`, `mount`, `umount`, `df`, `sync`, `lsblk`, `readsec`, `disks`, `partitions`, `diskinfo`, `readsector`, `devices`, `devinfo`, `devctl`, `lspci`, `acpi`, `interrupts`, `drivers` (Phase 10), `ifconfig`, `arp`, `netstat`, `netdiag` (Phase 12), `reboot`, `shutdown` |
| Programs | Static ELF64 executables in ring 3 (Phase 8.6), each a process with its own address space; started from the shell by name with arguments, or by other programs; keyboard input, Ctrl+C, background programs, exit statuses (Phase 9.7); pipes and redirection, `seq`, `wc`, `grep`, `upper`, `head`, `ticker` among the programs in `/bin` (Phase 9.8); `hwinfo` (Phase 10); `ping`, `nslookup`, `netcat`, `echod`, `httpget`, `nettest` (Phase 12), 28 programs in all; 34 system calls and a C++ library |
| Desktop | Double-buffered compositor with dirty rectangles; window manager (move, resize, minimize, maximize, close, focus, Alt+Tab); wallpaper, icons, taskbar with clock and CPU/RAM use, start menu; resizable terminal window with a blinking cursor; File Manager, Applications (a launcher), System Monitor, System Information, the Device Manager (Phase 10), the Network Manager (Phase 12), Settings (four wallpapers, restart, shut down) and About |

The shell and the desktop applications use only a system service API
(`include/sys/`) shaped like system calls, though they still run in ring 0
([docs/ARCHITECTURE.md §9](docs/ARCHITECTURE.md)).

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
| `make release` | `build/release/valkryie-<version>-x86_64/` (now `valkryie-0.2.0-x86_64/`): the ISO, kernel symbols, README, release notes, BUILDINFO, SHA256SUMS; other versions' directories are left alone ([docs/RELEASE.md](docs/RELEASE.md)) |
| `make disk` | `disks/valkryie-dev-disk.img`: a 32 MiB raw development disk for the ATA driver (Phase 9.2), created only if it does not exist; ignored by Git and kept by `make clean` |
| `make part-disk` | `disks/valkryie-part-disk.img`: a 64 MiB raw development disk with an MBR partition table (Phase 9.3), created only if it does not exist; ignored by Git and kept by `make clean` |
| `make fat-disk` | `disks/valkryie-fat-disk.img`: a 128 MiB raw development disk with two FAT32 partitions formatted and filled by mtools (Phase 9.4, `scripts/make-fat-disk.sh`), created only if it does not exist; ignored by Git and kept by `make clean` |
| `make test` | Portability checks, then the headless boot tests |
| `make clean` | Removes `build/` |

Details of the environment: [docs/ENVIRONMENT.md](docs/ENVIRONMENT.md).

## Running

```bash
make run        # BIOS (SeaBIOS) in QEMU; serial log in the terminal
make run-uefi   # UEFI (OVMF) in QEMU; needs the UEFI-capable ISO and the ovmf package
make run-disk   # like make run, with the development disk as primary IDE master (makes it first)
make run-part-disk  # like make run, with the partitioned development disk instead (makes it first)
make run-fat-disk   # like make run, with the FAT32 development disk instead (makes it first)
make debug      # paused, with a GDB stub on :1234
```

Or boot a release image directly:
`qemu-system-x86_64 -m 256M -serial stdio -cdrom valkryie-0.2.0-x86_64.iso`, with a
disk as in [Release 0.2.0](#release-020) for files that persist.

The GRUB menu is hidden; hold Shift or Esc while GRUB starts for **"VALKRYIE OS
(text console)"**, which skips the desktop. On the desktop, Ctrl+Esc opens the start
menu (Terminal, File Manager, Applications, System Monitor, System Information,
the Device Manager, the Network Manager, Settings, About), the desktop icons start the same, Alt+Tab switches windows and
Alt+F4 closes an application window. In the shell, `help` lists the commands,
`run filemanager` (or `monitor`, `apps`, `systeminfo`, `netmgr`, `settings`, `about`) opens an
application, and `programs` lists the programs you can start by name; `seq 20 | grep
1 | wc` and `seq 5 > numbers.txt` show pipes and redirection. A guided tour:
[docs/DEMO.md](docs/DEMO.md).

With `make run-disk` the shell's `lsblk` and `readsec` reach the development
disk. The menu entry **"VALKRYIE OS (ATA disk demo)"** runs the Phase 9.2
demonstration, which writes to test sectors of the development disk (and only
to a disk carrying its header); add `ataro` to the kernel command line in
GRUB's editor to register ATA disks read-only.

With `make run-part-disk` the kernel finds the partitioned disk's table at
boot and registers `ata0p1` and `ata0p2`. The shell's `disks`, `partitions`,
`diskinfo` and `readsector` show them. The menu entry **"VALKRYIE OS (storage
I/O demo)"** runs the Phase 9.3 demonstration. It writes only to a disk
carrying the partitioned disk's header, and there only in the gap before
partition 1 and inside partition 2.

At every boot the kernel mounts each FAT32 volume it finds on `/mnt/<device>`.
With `make run-fat-disk` these are `/mnt/ata0p1` (`VALKFAT32`, with test files
from mtools) and `/mnt/ata0p2` (`VALKFULL`, nearly full on purpose). `ls`,
`cat`, `cd`, `mkdir`, `touch`, `write`, `rm`, `truncate`, `mount`, `umount`
and `df` work on them. The menu entry **"VALKRYIE OS (FAT32 demo)"** runs the
Phase 9.4 demonstration. It writes only to a disk carrying the FAT disk's
header, and there only through the file system. The menu entry **"VALKRYIE OS
(user file demo)"** runs the Phase 9.6 demonstration: ring-3 programs that keep
a few files of their own on `/mnt/ata0p1`.

## Limitations

- **Lightly exercised.** Nothing has been tested systematically; each feature has
  only been seen working in demonstration sessions (see Status). The boot test
  suite has not been run since X.1.
  - Days 3–7 booted on BIOS as release 0.1.0 (desktop, shell, System Monitor).
  - Of Phase 8, the ring 3 (8.4), system call (8.5A), user library (8.5B) and ELF
    loader (8.6) demonstrations.
  - Of Phase 9: the block device (9.1), ATA disk (9.2), storage I/O and partition
    (9.3), FAT32 (9.4) and user file (9.6) demonstrations; shell sessions of the
    FAT32 services (9.5, 9.6, the stabilization pass) and of the user programs
    (9.7); the 9.8 sessions on BIOS and UEFI; and the 0.2.0 release image on BIOS
    and UEFI.
  - Phase 10: four demonstration scripts on QEMU's i440FX and Q35, BIOS and UEFI.
  - Phase 11: five demonstration scripts (disks, shell, timeouts, reset latency,
    desktop) on QEMU's i440FX and Q35, BIOS and UEFI.
  - Phase 12: scripted sessions with QEMU's e1000 cards (below, *Networking*).
- **Hardware (Phase 10).** Only QEMU's firmware and devices have been seen. No AML
  is interpreted: interrupt routing is the firmware's, the only sleep state is S5,
  general-purpose ACPI events are off. One processor; the I/O APIC is not used.
  PCI keeps the firmware's bus numbers and BARs; RAM and ECAM above 4 GiB are out of
  reach (memory BARs there are mapped since Phase 11). No USB or audio driver yet,
  though the framework is ready for them.
- **Networking (Phase 12).** Seen only with QEMU's `e1000` and `e1000-82545em`; no other
  card has a driver (no VirtIO network, no Wi-Fi).
  - IPv4 only. No fragmentation or reassembly: datagrams up to 1472 bytes. One default
    route; no forwarding, no firewall, no multicast.
  - TCP is simple: 16 KiB buffers and no window scaling, segments out of order are
    dropped and sent again, no fast retransmit, no SACK, no keep-alive. Initial
    sequence numbers are not unpredictable. **Do not expose it to a hostile network.**
  - No TLS, so no HTTPS. DNS asks one server for A records over UDP; no DNSSEC.
  - 32 sockets in all, 12 per process; no socket options, no non-blocking connect, no
    waiting for several sockets at once, so a program serves one connection at a time.
  - Ring-3 programs cannot configure interfaces; the shell and the Network Manager can.
- **Storage drivers (Phase 11).** Seen only with QEMU's `virtio-blk-pci` (transitional
  devices) and ICH9 AHCI.
  - DMA goes through bounce buffers: one copy per transfer, 16 KiB per request, 8
    requests per disk in flight. No NCQ; one VirtIO queue, without indirect
    descriptors, DISCARD or WRITE_ZEROES.
  - No CD drives or port multipliers on AHCI, no hot plug (a lost link takes the disk
    offline), no GPT.
  - Under QEMU a VirtIO reset after a timeout waits until the request in flight
    finishes (QEMU drains it); a backend that never finishes would hang the CPU in
    that reset. Measured: 24.8 s with a 30 s backend latency.
  - Not seen: modern-only VirtIO devices, LBA28-only or 4 KiB-sector SATA disks, an
    AHCI detach that succeeds, link loss, the offline path (ROADMAP's Phase 11
    backlog).
  - At most 8 VirtIO devices, 4 AHCI controllers with 8 disks each, 32 block
    devices and 16 partition devices.
- Seen in the Phase 8 demonstrations: log lines from two threads can interleave in
  the middle of a line. In the same demonstrations the shell redrew its input line
  and output at its first prompt's row, over messages printed after that prompt.
  Since 9.8, output that arrives while a line is typed is printed above the line,
  but whether that also cures this case has not been checked.
- The shell and the desktop applications run in **ring 0** as kernel threads, each
  in a kernel process of its own. The programs in `/bin` run in ring 3.
- User programs (Phases 9.7, 9.8):
  - Pipes and redirection exist since 9.8. Only the first program of a pipeline gets
    the keyboard, and a background program that reads it is told "not in the
    foreground". A child inherits only its current directory and its standard input
    and output; other descriptors are neither inherited nor shared.
  - No signals: a program cannot catch Ctrl+C or clean up before it ends.
  - No job control: a program cannot move between foreground and background.
  - A program that ends by itself, or through `kill`, leaves those it started
    running; Ctrl+C ends them with it.
  - At most 15 arguments and 2 KiB of text; 56 processes before programs are refused.
    One thread per program, no heap, no environment. No user accounts: any program
    may run any file.
  - Only the kernel's shell has `kill` for every program; a program can end only
    its own children. Flat 8.5B applications have no arguments.
  - 16 pipes of 4 KiB in all; no `dup`, no non-blocking pipes.
- File system calls (Phases 9.6, 9.8): at most 4096 bytes per `read` or `write`, no
  seek, and paths of at most 255 characters. Relative paths resolve against the
  caller's current directory. `rename` works within one file system only (−25
  otherwise).
- Desktop applications (Phase 9.8): programs started from Applications run in the
  background, and their output goes to the terminal. One File Manager at a time.
  The wallpaper choice is not saved.
- The ELF loader takes static ET_EXEC executables only: no position-independent
  executables, dynamic linking, shared libraries or thread-local storage; a
  fixed 64 KiB stack; files up to 4 MiB, read whole into memory first.
- One CPU; no USB or sound. The local APIC serves MSI only, and ACPI
  only its tables and fixed hardware (Phase 10). Disks: IDE (Phase 9.2), SATA
  behind AHCI and VirtIO block (Phase 11); no NVMe or SCSI.
- Files in the root file system (ramfs) live in memory only and are lost at
  reboot. Only files on a mounted FAT32 volume persist.
- Block devices: RAM disks (Phase 9.1, made only by the demonstrations),
  ATA/IDE disks (Phase 9.2), and VirtIO and SATA disks (Phase 11, above). The
  ATA driver is polled PIO with LBA28 only (at
  most 128 GiB of a disk, no DMA or interrupts), probes once at boot (no hot
  plug), and has been seen working only with QEMU's emulated IDE disks on the
  primary channel (master, and since 9.3 slave). The shell writes to a disk
  only through a mounted file system (Phase 9.4), never raw sectors, and no
  system call reaches block devices. Requests are synchronous.
- Partitions (Phase 9.3):
  - MBR primary partitions only. Logical partitions inside an extended
    partition are not read. GPT disks are recognized and left alone.
  - No partition editing, and disks are scanned at boot only, or when a storage
    driver attaches (no rescan command).
  - At most 16 partition devices and 32 block devices in all (8 and 16 before
    Phase 11).
  - One lock per disk serializes every call on the disk and its partitions.
  - A transfer that fails part way leaves the sectors before the failure
    written.
  - `fs::Volume` (9.1) still bypasses the I/O manager and its lock; the
    FAT32 driver does not use it.
- FAT32 (Phase 9.4):
  - FAT32 only: FAT12, FAT16 and exFAT volumes are recognized as "not FAT32"
    and not mounted. The sector size must be the device's.
  - Names are ASCII. A long name with other characters, or over 63 characters
    (the VFS limit), shows as its 8.3 short name.
  - Rename and move (Phase 9.5) work within one volume only: no copy between
    file systems, and no rename replaces an existing entry. A crash between
    writing the new entry and deleting the old one leaves both (as with other
    FAT implementations). A disk error there is undone (Phase 9.6); if it
    cannot be, the volume is read-only until it is mounted again and needs a
    FAT repair tool, which VALKRYIE does not have.
  - A file's cluster chain must be exactly as long as its size. Anything else,
    including the lost clusters a crash can leave, is reported as corrupt, and
    such a file is neither read nor freed. There is no fsck and no journal.
  - Every change still ends with the FAT, FSInfo and a FLUSH CACHE. The
    sector cache (Phase 9.5) holds metadata only (32 KiB per volume); file
    data is never cached, so many small writes remain slow over PIO. The cache
    belongs to the file system, not the disk: raw sector writes to a mounted
    volume are not seen until `sync -i`.
  - Directories list in on-disk order, not sorted. Times have FAT's
    resolution: 2 seconds for modification, 10 ms for creation, a day for
    access. Reading does not update the access date. The "dirty volume" flag
    in FAT[1] is not maintained.
  - Permissions are FAT's read-only attribute and the mount's policy, nothing
    more: no users, owners or mode bits. The hidden and system attributes are
    kept and shown but change nothing.
  - The node cache grows with every file visited until unmount.
  - A mount point inside a FAT32 volume is recognized only under the spelling it
    was mounted with. Another case or the 8.3 alias of the name reaches the
    directory underneath.
  - If the disk refuses a write and also its undoing, a file can keep clusters
    beyond its size. Its next write uses them, but after a remount the file
    counts as corrupt (see the cluster chain rule above).
  - 16 open files per process (Phase 9.6). Since 9.8 each process has its own
    current directory.
- RAM and framebuffers above 4 GiB are not used; the kernel is fixed at 1 MiB
  physical. UEFI runtime services are not used (power off uses QEMU's ports).
- The terminal window can be resized but not closed, and does not re-wrap lines
  when resized. The desktop runs at the resolution GRUB sets.
- Release builds are partly reproducible: two 0.2.0 builds from the same sources
  and `SOURCE_DATE_EPOCH` gave the same kernel and initrd but different ISO bytes,
  because `grub-mkrescue` uses the wall-clock time and random serial numbers
  ([docs/RELEASE.md](docs/RELEASE.md)).

## Repository structure

```
VALKRYIE/
├── boot/            Multiboot2 header, 32-bit entry, long-mode switch, grub.cfg
├── kernel/          core (kmain, log, panic, GDT), memory, interrupts (PIC, local
│                    APIC, MSI), process, syscall, exec (ELF loader), acpi, pci,
│                    devices (registry, driver framework), storage (block device registry,
│                    RAM disks, ATA disks, I/O manager, MBR partitions), boot info,
│                    console, terminal, time, net (the IPv4 stack, sockets), services
│                    (system service API)
├── drivers/         serial, VGA, framebuffer, PS/2 keyboard and mouse, PIT, RTC, power,
│                    block (block device interface, RAM disk, partition device, the
│                    DMA request engine), ata (ATA/IDE PIO), edu (QEMU edu device),
│                    virtio (PCI transport, virtqueue, block driver), ahci (AHCI, SATA),
│                    net (e1000 Ethernet)
├── filesystem/      VFS (mount points), ramfs, initrd, volumes, the mount layer,
│                    fat32/ (the FAT32 driver)
├── gui/             surfaces, display, window manager, desktop, terminal window
├── userspace/       shell, File Manager, Applications, System Monitor, System
│                    Information, Device Manager, Network Manager, Settings, About
│                    (service API only);
│                    ring3/ (8.5A demo programs), lib/ (ring-3 user-space library),
│                    apps/ (ring-3 C++ applications), programs/ (ELF executables
│                    for the initrd's /bin)
├── include/         headers (arch, lib, sys = the service API, user = the
│                    ring-3 library, exec = the ELF format and loader, storage =
│                    the block device registry, I/O manager, MBR, partitions,
│                    subsystems)
├── initrd/          files packed into the initrd (plus bin/, built)
├── disks/           development disk images (`make disk`, `make part-disk`,
│                    `make fat-disk`; not in Git)
├── release/         files copied into release builds (README.txt, RELEASE-NOTES.txt)
├── linker/          kernel.ld, user.ld (ring-3 applications), user_elf.ld (ELF
│                    executables)
├── scripts/         build-toolchain.sh, release.sh, check-user-headers.sh,
│                    make-fat-disk.sh
├── tests/           compile-time tests, QEMU boot tests
├── docs/            ARCHITECTURE, ROADMAP, ENVIRONMENT, RELEASE, DEMO
├── CHANGELOG.md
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
- [CHANGELOG.md](CHANGELOG.md): notable changes, newest first.

## Future objectives

Nothing is planned after Phase 12. Possible directions, none started: more drivers on
the Phase 10 framework (VirtIO network, USB, audio, NVMe), direct DMA into callers'
pages instead of bounce buffers, the shell and the desktop applications in ring 3,
signals and job control, the I/O APIC and SMP, an AML interpreter, IPv6 and TLS.

## License

MIT. See [LICENSE](LICENSE).
