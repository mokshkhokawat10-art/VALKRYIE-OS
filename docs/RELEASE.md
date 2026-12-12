# VALKRYIE OS — Release builds

How a release image is made (ROADMAP 7.3). `make release` has not been run yet:
this describes what `scripts/release.sh` does, not observed output.

## Prerequisites

The build tools of [ENVIRONMENT.md](ENVIRONMENT.md), with the cross compiler on
`PATH`. For an image that also boots on UEFI, GRUB's `x86_64-efi` platform:

```bash
sudo apt install grub-efi-amd64-bin
make check-toolchain     # "GRUB x86_64-efi  ok" when it is there
```

Without it the release still builds, BIOS only, with a warning.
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
/boot/initrd.tar          the initrd: initrd/ as a USTAR archive
/boot/grub/grub.cfg       boot/grub.cfg: "VALKRYIE OS", "VALKRYIE OS (text console)",
                          and on UEFI "UEFI firmware settings"
```

What `grub-mkrescue` adds, per GRUB platform installed: for `i386-pc`, GRUB's
modules under `/boot/grub/i386-pc/`, an El Torito BIOS boot image and a hybrid
MBR for USB sticks; for `x86_64-efi`, its modules under `/boot/grub/x86_64-efi/`
and an EFI system partition image (FAT) holding `\EFI\BOOT\BOOTX64.EFI`, which
UEFI firmware boots from the CD's El Torito EFI entry or from a USB stick.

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

**Not verified.** No two release builds have been compared yet. Possible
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
