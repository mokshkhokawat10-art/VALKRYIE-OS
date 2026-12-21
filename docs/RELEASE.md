# VALKRYIE OS — Release builds

How a release image is made (ROADMAP 7.3), and the releases so far.

> **2026-12-21: the local release builds are gone.** A `make clean` during Phase 10
> deleted `build/`, and with it `build/release/` (both release directories below)
> and the release demonstration's evidence in `build/dev/release-0.2.0/`. Nothing was
> published, so no copy exists. Either release can be rebuilt from its commit with
> `make release` and its `SOURCE_DATE_EPOCH`: the kernel and initrd come out
> byte-identical (their hashes are below), the ISO does not (*Reproducibility*).
> `make clean` removes all of `build/`: never run it with anything there worth keeping.

## Current release: 0.2.0

| | |
|---|---|
| Built | 2026-12-19, `make release REQUIRE_UEFI=1 SOURCE_DATE_EPOCH=1797701883` (2026-12-19 17:38:03 UTC), from the commit `release: VALKRYIE OS 0.2.0` on `x86_64-migration`. Its `BUILDINFO.txt` names that commit, with no uncommitted changes. The build gave zero compiler warnings (`-Werror`) |
| Location | `build/release/valkryie-0.2.0-x86_64/` in the local checkout, next to 0.1.0's directory, which the build does not touch. `build/` is not in git. The image has not been uploaded or published anywhere |
| Image | `valkryie-0.2.0-x86_64.iso`, 18,253,824 bytes. Its SHA-256 is in `SHA256SUMS` beside it. The image is not bit-for-bit reproducible (see *Reproducibility* below), so that checksum belongs to this one build |
| Kernel | `valkryie.elf`, SHA-256 `1c00f71c5acab0c236cf9e23cd8789c8ab574daadf7cd836bb4cc4e6be5aba5b`. Reproducible: every 0.2.0 build from these sources with this `SOURCE_DATE_EPOCH` gave this file |
| Initrd | `/boot/initrd.tar` on the image, SHA-256 `cc4f2695927692d48dd9f39520f674392037a1c4fc82b6b11c93098a0b154f7b`, also reproducible. It holds `/etc`, `/docs` and the 21 ring-3 programs in `/bin` |
| Firmware | BIOS and UEFI. The El Torito catalog lists entry 1, BIOS, `/boot/grub/i386-pc/eltorito.img`, and entry 2, UEFI, `/efi.img` |
| Tools | x86_64-elf-g++ 15.2.0, NASM 2.16.01, grub-mkrescue 2.12-1ubuntu7.3, xorriso 1.5.6, GNU tar 1.35 (from `BUILDINFO.txt`) |
| Files | The ISO, `valkryie.elf`, `README.txt`, `RELEASE-NOTES.txt` (new in 0.2.0, from `release/`), `LICENSE.txt`, `BUILDINFO.txt`, `SHA256SUMS` |
| Status | Generated and demonstrated in QEMU on BIOS and UEFI (below). The boot tests and the `check-*` targets have not been run (the release brief excluded them). Never booted on real hardware |

**Demonstrated** on 2026-12-19, headless in QEMU 8.2 (`qemu64`, 256 MiB). Keys and
mouse input went in through QMP, driven by `build/dev/release-0.2.0/scripts/demo_release.py`,
which is not in the repository. The ISO was the first build of these sources, from the
working tree just before the release commit (`BUILDINFO.txt`: `8f49343`, uncommitted
changes). Its kernel and initrd are the files above. Its ISO bytes differ from the
committed build's only where `grub-mkrescue` varies (see *Reproducibility*).
The disk was a copy of the FAT32 development disk (`make fat-disk`). The image and
`disks/` stayed unchanged. Logs and screenshots are in `build/dev/release-0.2.0/`.

- *Three boots of the image on one disk copy* (`demo_release.py`): 37 of 37 checks
  passed, and no `PANIC` or assertion appeared in any serial log.
  - **BIOS, desktop.**
    - `version` showed `VALKRYIE OS 0.2.0` and BIOS firmware.
    - Directory and file work on `/mnt/ata0p1`: `mkdir`, `cd`, `pwd`, `seq 5 > numbers.txt`,
      `>>`, `cat`, `wc <` (`6 6 14`), `mv`, `ls -l`.
    - Pipes: `seq 20 | grep 1 | wc` (`11 11 32`), `cat … | upper | grep SIX`.
    - The ring-3 self-checks `fstest` and `pipetest 50` passed.
    - The File Manager, started from the shell in the shell's directory, made a folder
      (F7) and a file (F4), and `ls` showed them.
    - The System Monitor opened.
    - Applications started `/bin/seq` with the argument `3`: the output appeared in the
      terminal, and the launcher showed exit code 0.
    - System Information and Settings opened; Settings changed the wallpaper.
    - The start menu opened with Ctrl+Esc.
    - A file was written and `sync` run.
  - **UEFI** (OVMF `OVMF_CODE_4M.fd`, a copy of `OVMF_VARS_4M.fd`): `version` showed UEFI
    firmware, and System Information showed `Firmware UEFI`. The BIOS boot's files were
    all there; one was read and extended.
  - **BIOS again:** both lines of that file read back, and a file was removed.
  - Afterwards mtools read the disk copy: `photos`, `counted.txt` (14 bytes) and
    `persist.txt` (39 bytes, both lines) were in `/release`, and `todo.txt` was gone.
- *The mouse alone* (`demo_mouse.py`, a fourth boot, BIOS):
  - A double click on the Files icon opened the File Manager in `/`.
  - The Start button opened the start menu, headed "VALKRYIE OS 0.2.0".
  - A double click on the Monitor icon opened the System Monitor.
  - Screenshots only, no serial checks. In the first script the mouse step missed its
    icon, because steps above the desktop's acceleration threshold moved the pointer
    farther than intended. That step was then fixed in the script.

Not run: `make test`, `make check-i686`, `make check-x86_64` (not authorized), real
hardware, and the text console entry on UEFI.

## Previous release: 0.1.0

| | |
|---|---|
| Built | 2026-12-12, `make release REQUIRE_UEFI=1`, from the clean commit `1a85eed` on `x86_64-migration` (`SOURCE_DATE_EPOCH=1797056811`, 2026-12-12 06:26:51 UTC) |
| Location | `build/release/valkryie-0.1.0-x86_64/` in the local checkout. `build/` is not in git, and the image has not been uploaded or published anywhere |
| Image | `valkryie-0.1.0-x86_64.iso`, 13,807,616 bytes, SHA-256 `ffb0aac2c021b325872a28be1883204ee14e29c9d1bd6968f2d0ca976eaccf97` |
| Kernel | `valkryie.elf`, SHA-256 `ab47837f66944b74726a746e6771a63c780651ca8c249b38bc1c704e3e785d3e` |
| Firmware | BIOS and UEFI. The El Torito catalog (`xorriso -report_el_torito plain`) lists entry 1, BIOS, `/boot/grub/i386-pc/eltorito.img`, and entry 2, UEFI, `/efi.img` |
| Tools | x86_64-elf-g++ 15.2.0, NASM 2.16.01, grub-mkrescue 2.12-1ubuntu7.3, xorriso 1.5.6, GNU tar 1.35 (from `BUILDINFO.txt`) |
| Status | Generated. Booted on BIOS in QEMU, 2026-12-12 (ROADMAP, Day 7); **UEFI boot not demonstrated**; the boot tests have not been run; a second build to confirm reproducibility has not been made |

## Development images (not releases)

Phase demonstrations after 0.1.0 use development ISOs. They are `make iso`'s
image built into their own directory under `build/dev/` (local only, not in
git, never published), each with its own copy of `boot/grub.cfg` that shows a
5-second menu and boots that phase's demonstration entry by default. They
neither replace nor touch the 0.1.0 release directory, and each keeps its own
`DEVINFO.txt`, `SHA256SUMS`, build log and the serial logs and screenshots of
its boots.

| Image | Built from | Default entry | Status |
|---|---|---|---|
| `build/dev/phase8.4/valkryie-phase8.4-dev.iso`, SHA-256 `5239cb97d0b9c7780abfbba1317c6599a035dbd68c3db43ed14210fc401ce7fa` | the Phase 8.1–8.4 working tree, committed unchanged afterwards | "VALKRYIE OS (ring 3 demo)", `ring3demo` | Booted twice on BIOS, 2026-12-12 (ROADMAP 8.4) |
| `build/dev/phase8.5a/valkryie-phase8.5a-dev.iso`, SHA-256 `98df9d4dc79f720189bdf14ef896d8a3ce05b33e2a8cca722303d26f506261aa` (kernel `3e25fdf5f21a2e85fe3bdaa650a81ff2fd6a822b9dc8992c7aa2216ae3e50e9f`) | the Phase 8.5A working tree, committed unchanged afterwards (only the documents changed) | "VALKRYIE OS (system call demo)", `syscalldemo` | Booted on BIOS, 2026-12-13, run 2 (ROADMAP 8.5A). Run 1 used an earlier build of the same day (ISO `63a5afce…`, checksums in `SHA256SUMS-run1`), before the demonstration runner's log-ordering change |
| `build/dev/phase8.5b/valkryie-phase8.5b-dev.iso`, SHA-256 `44cf33418c8477c6bc964d9602a453529dcdcddb955f0c1d5be284857fd2c896` (kernel `aebeb8c8ea083558dd389ce8371302595a452d381d6eb69d63939ef02cd4167f`; the eight application binaries' checksums are in its `SHA256SUMS`) | the Phase 8.5B working tree, committed unchanged afterwards (only the documents changed) | "VALKRYIE OS (user library demo)", `userlibdemo` | Booted on BIOS, 2026-12-13, run 1 (ROADMAP 8.5B) |
| `build/dev/phase8.6/valkryie-phase8.6-dev.iso`, SHA-256 `f8ae0e76b1f7f2562e505ab107b7120ea6fcd276d8c0667db08103c0d67be764` (kernel `ee240daac5d731ef5811d7f34627fcb946ee21d5de005df742335b9852a49d02`, initrd `dc13a5ea1dfa0aa56eeed659c5be114308df48eef7da2447f81adfb17a05eed7`; the four programs' checksums are in its `SHA256SUMS`) | the Phase 8.6 working tree, committed unchanged afterwards (only the documents changed) | "VALKRYIE OS (ELF demo)", `elfdemo` | Booted on BIOS three times, 2026-12-13 (ROADMAP 8.6) |

Phases 9.1 to 9.8 kept their development images and evidence in
`build/dev/phase9.1/` to `build/dev/phase9.8/` (described in ROADMAP.md, task by
task), and the 0.2.0 release demonstration in `build/dev/release-0.2.0/`.

All carry GRUB's BIOS and UEFI loaders, like the releases. Of the development
images only Phase 9.8's has been booted on UEFI (2026-12-19). Rebuild one with
`make iso ISO=<dir>/<name>.iso ISO_ROOT=<dir>/iso_root GRUB_CFG=<dir>/grub.cfg`.

## Prerequisites

The build tools of [ENVIRONMENT.md](ENVIRONMENT.md), with the cross compiler on
`PATH`. For an image that also boots on UEFI, GRUB's `x86_64-efi` platform
(installed on the development machine since 2026-12-12):

```bash
sudo apt install grub-efi-amd64-bin
make check-toolchain     # "GRUB x86_64-efi  ok" when it is there
```

On a machine without it the release still builds, BIOS only, with a warning.
`make release REQUIRE_UEFI=1` turns that warning into an error, for official
releases.

## Making a release

```bash
git status               # commit first: BUILDINFO records the commit and a dirty flag
make release
```

Output, in `build/release/valkryie-<version>-x86_64/` (version from
`kOsVersion` in `include/core/version.hpp`):

| File | Contents |
|---|---|
| `valkryie-<version>-x86_64.iso` | Bootable image (CD or USB): GRUB 2 for BIOS and, if available, UEFI |
| `valkryie.elf` | The kernel, with debug symbols, for GDB against a running image |
| `README.txt` | What the image is, requirements, how to boot it (`release/README.txt`) |
| `RELEASE-NOTES.txt` | What is new, what was demonstrated, limitations and known issues (`release/RELEASE-NOTES.txt`, since 0.2.0; update it for each release) |
| `LICENSE.txt` | MIT |
| `BUILDINFO.txt` | Version, commit, uncommitted-changes flag, source date, boot firmware, tool versions |
| `SHA256SUMS` | Checksums of the ISO and the kernel; `sha256sum -c SHA256SUMS` |

The intermediate build is in `build/release/obj/`, apart from the development
build in `build/`, and starts from nothing each time.

## Image layout

`grub-mkrescue` builds a hybrid ISO 9660 image (`xorriso`). What `make iso` puts
in it:

```
/boot/valkryie.elf        the kernel (Multiboot2)
/boot/initrd.tar          the initrd: initrd/ as a USTAR archive, since Phase 8.6
                          with the ELF programs in bin/
/boot/grub/grub.cfg       boot/grub.cfg: "VALKRYIE OS", "VALKRYIE OS (text console)",
                          and on UEFI "UEFI firmware settings"; since 0.2.0 also
                          the demonstration entries "VALKRYIE OS (ring 3 demo)"
                          (Phase 8.4), "(system call demo)" (8.5A), "(user library
                          demo)" (8.5B), "(ELF demo)" (8.6), "(block device demo)"
                          (9.1), "(ATA disk demo)" (9.2), "(storage I/O demo)"
                          (9.3), "(FAT32 demo)" (9.4) and "(user file demo)" (9.6).
                          The menu is hidden; the first entry, the desktop, boots
                          at once (hold Shift or Esc for the menu)
```

What `grub-mkrescue` adds, per GRUB platform installed: for `i386-pc`, GRUB's
modules under `/boot/grub/i386-pc/`, an El Torito BIOS boot image and a hybrid
MBR for USB sticks; for `x86_64-efi`, its modules under `/boot/grub/x86_64-efi/`
and an EFI system partition image (FAT) holding `\EFI\BOOT\BOOTX64.EFI`, which
UEFI firmware boots from the CD's El Torito EFI entry or from a USB stick. In the
0.1.0 image these are El Torito entry 1 (BIOS, `/boot/grub/i386-pc/eltorito.img`)
and entry 2 (UEFI, `/efi.img`); the `.EFI` loader is inside `efi.img`, not in the
ISO 9660 file tree. xorriso also wrote GRUB's `boot_hybrid.img` into the system
area, for booting from USB on BIOS.

`make iso` verifies the kernel's Multiboot2 header with `grub-file` first.

## Reproducibility

The aim is that the same commit and the same tool versions give the same files.
What the build does for it:

- **One timestamp.** `SOURCE_DATE_EPOCH` (default: the last commit's time, from
  `git log -1 --format=%ct`) is exported to the whole build. GCC uses it for
  `__DATE__`/`__TIME__` (the kernel's build date, shown by `version` and About),
  xorriso for the ISO's volume dates, and the script for the release files'
  modification times. Set it yourself to rebuild an older release exactly:
  `make release SOURCE_DATE_EPOCH=<seconds>`.
- **No paths.** With `SOURCE_DATE_EPOCH` set, the Makefile adds
  `-ffile-prefix-map=<checkout>=.`, so where the tree was checked out does not
  enter the debug information.
- **Deterministic inputs.** The initrd archive has sorted names, owner 0 and
  mtime 0. The link has no build ID (`--build-id=none`).
- **Recorded tools.** BUILDINFO.txt lists the versions of GCC, NASM,
  grub-mkrescue, xorriso and tar. Different versions give different bytes.

**Compared for 0.2.0 (2026-12-19).** Two builds of the same tree with the same
`SOURCE_DATE_EPOCH`, 92 seconds apart: one into `build/release/`, the other into
`build/dev/release-0.2.0/repro/`.
- **Identical:** the kernel `valkryie.elf` and the initrd `/boot/initrd.tar`.
  So every input this repository controls is reproducible.
- **Different:** the ISO, in 7,425 bytes, all of them from `grub-mkrescue`.
  - It names the image after the wall-clock time, not `SOURCE_DATE_EPOCH`: the file
    `/.disk/<date-time>.uuid` and the GPT disk and partition GUIDs come from that time.
  - The GRUB loaders it builds differ: `/efi/boot/bootx64.efi`,
    `/System/Library/CoreServices/boot.efi` and the EFI system partition `/efi.img`,
    whose FAT volume serial number is also new each time.
- So a rebuild of a release gives the same kernel and initrd, but an ISO with its own
  checksum. Making the ISO reproducible would need options passed to
  `grub-mkrescue`/xorriso, and none are passed yet.
- 0.1.0 was built only once, so it has not been compared.

## Booting a release image

- **QEMU, BIOS:** `qemu-system-x86_64 -m 256M -serial stdio -cdrom valkryie-<version>-x86_64.iso`
- **QEMU, UEFI:** `make run-uefi` from the source tree, or by hand with OVMF:
  `-drive if=pflash,format=raw,unit=0,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd`
  `-drive if=pflash,format=raw,unit=1,file=<writable copy of OVMF_VARS_4M.fd>`.
- **With a FAT32 disk,** so that files persist (0.2.0's storage features need
  one): add
  `-drive file=<copy of disks/valkryie-fat-disk.img>,format=raw,if=ide,index=0,media=disk -boot order=d`.
  The image carries no disk; `make fat-disk` makes one.
- **USB stick:** the ISO is hybrid, so `dd` writes a bootable stick. Real
  hardware is not a supported target (ARCHITECTURE.md, ROADMAP feature table);
  Secure Boot must be off.

## Checklist for a release

1. `make check-toolchain` (with `x86_64-efi` for a UEFI image).
2. `make clean test`: every check and boot test passes.
3. Commit; then `make release REQUIRE_UEFI=1`.
4. Boot the ISO with `make run` and `make run-uefi`; follow [DEMO.md](DEMO.md).
5. Build again from the same commit and compare `SHA256SUMS`.
6. Tag the commit `v<version>` (only when the maintainer asks; never pushed automatically).

For 0.2.0:
- Done:
  - 1 (`make check-toolchain`: every tool found, `x86_64-efi` included).
  - 3, with a fixed `SOURCE_DATE_EPOCH`.
  - 4, as a scripted headless boot on BIOS and UEFI, not `make run`.
  - 5: the kernel and initrd matched, the ISO did not (see *Reproducibility*).
- Not done:
  - 2, which the release brief excluded.
  - 6, because no tag was asked for.
