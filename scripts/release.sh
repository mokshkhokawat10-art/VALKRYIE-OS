#!/usr/bin/env bash
# VALKRYIE OS — release build (ROADMAP 7.3, docs/RELEASE.md).
#
# Usage: make release [REQUIRE_UEFI=1] [SOURCE_DATE_EPOCH=<seconds>]
#
# Builds the kernel and the ISO from scratch in their own directory, then
# assembles build/release/valkryie-<version>-x86_64/:
#   valkryie-<version>-x86_64.iso  the bootable image (BIOS; UEFI too when GRUB's
#                                  x86_64-efi platform is installed)
#   valkryie.elf                   the kernel with its symbols, for debugging
#   README.txt, LICENSE.txt        what the image is, how to boot it
#   RELEASE-NOTES.txt              what changed, limitations (release/, since 0.2.0)
#   BUILDINFO.txt                 version, commit, timestamps, tool versions
#   SHA256SUMS                     checksums of the image and the kernel
#
# Reproducibility: every timestamp comes from SOURCE_DATE_EPOCH (default: the
# last commit's time), which GCC (__DATE__, __TIME__) and xorriso honour; the
# initrd archive is already deterministic, and the Makefile maps the checkout's
# path out of the debug information. The same sources and tool versions should
# give the same files; compare SHA256SUMS of two builds to confirm.

set -euo pipefail
cd "$(dirname "$0")/.."

RELEASE_DIR=${RELEASE_DIR:-build/release}
GRUB_EFI_DIR=${GRUB_EFI_DIR:-/usr/lib/grub/x86_64-efi}
REQUIRE_UEFI=${REQUIRE_UEFI:-0}
MAKE=${MAKE:-make}
CROSS=${CROSS-x86_64-elf-}
CXX="${CROSS}g++"

warn() { echo "release: warning: $*" >&2; }
fail() { echo "release: error: $*" >&2; exit 1; }

version=$(sed -n 's/.*kOsVersion = "\([^"]*\)".*/\1/p' include/core/version.hpp)
[ -n "$version" ] || fail "no kOsVersion in include/core/version.hpp"

# The firmware the image boots on follows the GRUB platforms installed:
# grub-mkrescue adds a loader for each one it finds.
if [ -f "$GRUB_EFI_DIR/modinfo.sh" ]; then
    firmware="BIOS and UEFI (x86_64)"
elif [ "$REQUIRE_UEFI" = 1 ]; then
    fail "GRUB's x86_64-efi platform is missing ($GRUB_EFI_DIR): install grub-efi-amd64-bin"
else
    firmware="BIOS only"
    warn "GRUB's x86_64-efi platform is missing: the image will boot on BIOS only" \
         "(install grub-efi-amd64-bin for UEFI; REQUIRE_UEFI=1 makes this an error)"
fi

# All timestamps from one point in time, in UTC.
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH=$(git log -1 --format=%ct 2>/dev/null || true)
    [ -n "$SOURCE_DATE_EPOCH" ] || fail "no git history: set SOURCE_DATE_EPOCH"
fi
export SOURCE_DATE_EPOCH
export TZ=UTC LC_ALL=C

commit=$(git rev-parse --short=12 HEAD 2>/dev/null || echo unknown)
dirty=no
if [ -n "$(git status --porcelain 2>/dev/null)" ]; then
    dirty=yes
    warn "the working tree has uncommitted changes: BUILDINFO.txt records commit $commit as dirty"
fi

name="valkryie-$version-x86_64"
out="$RELEASE_DIR/$name"
work="$RELEASE_DIR/obj"
rm -rf "$out" "$work"
mkdir -p "$out"

# A clean build in its own directory: nothing from a development build leaks in.
"$MAKE" --no-print-directory BUILD_DIR="$work" CROSS="$CROSS" iso

cp "$work/valkryie.iso" "$out/$name.iso"
cp "$work/valkryie.elf" "$out/valkryie.elf"
cp release/README.txt "$out/README.txt"
cp release/RELEASE-NOTES.txt "$out/RELEASE-NOTES.txt"
cp LICENSE "$out/LICENSE.txt"

first_line() { "$@" 2>&1 < /dev/null | head -n 1 || true; }

cat > "$out/BUILDINFO.txt" <<EOF
VALKRYIE OS $version, x86_64 release build

Source commit      $commit (uncommitted changes: $dirty)
Source date        $(date -u -d "@$SOURCE_DATE_EPOCH" '+%Y-%m-%d %H:%M:%S UTC') (SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH)
Boot firmware      $firmware
Boot protocol      Multiboot2, GRUB 2 (grub.cfg: boot/grub/grub.cfg on the image)

Compiler           $(first_line "$CXX" --version)
Assembler          $(first_line nasm -v)
ISO tool           $(first_line grub-mkrescue --version)
                   $(first_line xorriso -version)
Archiver           $(first_line tar --version)
EOF

touch -d "@$SOURCE_DATE_EPOCH" "$out"/*
(cd "$out" && sha256sum "$name.iso" valkryie.elf > SHA256SUMS)
touch -d "@$SOURCE_DATE_EPOCH" "$out/SHA256SUMS"

echo "release: $out"
echo "release:   $name.iso ($firmware), valkryie.elf, README.txt, RELEASE-NOTES.txt, LICENSE.txt, BUILDINFO.txt, SHA256SUMS"
