# VALKRYIE OS — Release builds

How a release image is made (ROADMAP 7.3), and the current release.

## Current release: 0.1.0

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

All carry GRUB's BIOS and UEFI loaders, like the release; none has been
booted on UEFI. Rebuild one with `make iso ISO=<dir>/<name>.iso
ISO_ROOT=<dir>/iso_root GRUB_CFG=<dir>/grub.cfg`.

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
                          and on UEFI "UEFI firmware settings"; after 0.1.0 also
                          "VALKRYIE OS (ring 3 demo)" (Phase 8.4),
                          "VALKRYIE OS (system call demo)" (Phase 8.5A),
                          "VALKRYIE OS (user library demo)" (Phase 8.5B) and
                          "VALKRYIE OS (ELF demo)" (Phase 8.6)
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

**Not verified.** No two release builds have been compared yet (one 0.1.0
build exists; xorriso reported that it used `SOURCE_DATE_EPOCH`). Possible
sources of differences: the FAT timestamps inside `efi.img` (built by mtools)
and GRUB's own image builder. To check: build twice from the same commit and
compare the two `SHA256SUMS`.

## Booting a release image

- **QEMU, BIOS:** `qemu-system-x86_64 -m 256M -serial stdio -cdrom valkryie-<version>-x86_64.iso`
- **QEMU, UEFI:** `make run-uefi` from the source tree, or by hand with OVMF:
  `-drive if=pflash,format=raw,unit=0,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd`
  `-drive if=pflash,format=raw,unit=1,file=<writable copy of OVMF_VARS_4M.fd>`.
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
