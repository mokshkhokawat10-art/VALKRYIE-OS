# Changelog

Notable changes to VALKRYIE OS, newest first. Every task's status and evidence
(what was implemented, what was demonstrated in QEMU, what was not run) is in
[docs/ROADMAP.md](docs/ROADMAP.md), which also keeps a detailed changelog per
task. This file started with Phase 9.5; earlier entries are summaries.

"Implemented" means built with zero warnings. "Demonstrated" means seen
working in QEMU, as recorded in the ROADMAP row. Neither means "tested": the
boot and compile-time test suites have not been run since the x86_64
migration.

## Unreleased (branch `x86_64-migration`, after 0.1.0)

### Phase 9.5 — FAT32 file system services (2026-12-15)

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

Found by reading the code; not fixed, not observed in a run.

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
