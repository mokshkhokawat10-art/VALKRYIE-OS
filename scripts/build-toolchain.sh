#!/usr/bin/env bash
# =============================================================================
# Build the x86_64-elf cross toolchain for VALKRYIE: binutils + GCC (C, C++)
# + libgcc, including a libgcc multilib built with -mno-red-zone (kernel code
# runs in interrupt context, where the red zone would be clobbered).
#
# - Installs into $PREFIX (default $HOME/opt/cross). No root, nothing system-wide.
# - Verifies GNU release signatures (gnu-keyring.gpg) before building.
# - Expect 20–60 minutes depending on CPU.
#
# Prerequisites (Ubuntu): see docs/ENVIRONMENT.md
#   sudo apt install build-essential bison flex libgmp3-dev libmpc-dev \
#                    libmpfr-dev texinfo libisl-dev wget
#
# Usage:
#   bash scripts/build-toolchain.sh
#   BINUTILS_VERSION=2.45 GCC_VERSION=15.2.0 JOBS=8 bash scripts/build-toolchain.sh
# =============================================================================
set -euo pipefail

BINUTILS_VERSION="${BINUTILS_VERSION:-2.45}"
GCC_VERSION="${GCC_VERSION:-15.2.0}"
TARGET="x86_64-elf"
PREFIX="${PREFIX:-$HOME/opt/cross}"
WORK_DIR="${WORK_DIR:-$HOME/src/valkryie-toolchain}"
JOBS="${JOBS:-$(nproc)}"
GNU_MIRROR="${GNU_MIRROR:-https://ftp.gnu.org/gnu}"

log() { printf '\n==> %s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

for tool in wget gpgv tar make gcc g++ bison flex makeinfo; do
    command -v "$tool" >/dev/null 2>&1 || die "'$tool' not found; install the prerequisites (docs/ENVIRONMENT.md)"
done

mkdir -p "$WORK_DIR" "$PREFIX"
cd "$WORK_DIR"

# fetch <base-url> <file>: download a release tarball and verify its signature.
fetch() {
    local url="$1" file="$2"
    [[ -f "$file" ]]     || wget -q --show-progress "$url/$file"
    [[ -f "$file.sig" ]] || wget -q "$url/$file.sig"
    gpgv --keyring "$WORK_DIR/gnu-keyring.gpg" "$file.sig" "$file" \
        || die "signature verification failed for $file"
}

log "Fetching sources (binutils $BINUTILS_VERSION, gcc $GCC_VERSION)"
[[ -f gnu-keyring.gpg ]] || wget -q "$GNU_MIRROR/gnu-keyring.gpg"
fetch "$GNU_MIRROR/binutils" "binutils-$BINUTILS_VERSION.tar.xz"
fetch "$GNU_MIRROR/gcc/gcc-$GCC_VERSION" "gcc-$GCC_VERSION.tar.xz"

[[ -d "binutils-$BINUTILS_VERSION" ]] || tar xf "binutils-$BINUTILS_VERSION.tar.xz"

if [[ ! -d "gcc-$GCC_VERSION" ]]; then
    tar xf "gcc-$GCC_VERSION.tar.xz"
    log "Adding the no-red-zone libgcc multilib"
    cat > "gcc-$GCC_VERSION/gcc/config/i386/t-x86_64-elf" <<'EOF'
# VALKRYIE: extra libgcc variant without red-zone usage, for kernel code.
MULTILIB_OPTIONS  += mno-red-zone
MULTILIB_DIRNAMES += no-red-zone
EOF
    sed -i 's|^x86_64-\*-elf\*)$|&\n\ttmake_file="${tmake_file} i386/t-x86_64-elf"|' \
        "gcc-$GCC_VERSION/gcc/config.gcc"
fi
grep -q 'i386/t-x86_64-elf' "gcc-$GCC_VERSION/gcc/config.gcc" \
    || die "could not patch gcc/config.gcc for the no-red-zone multilib (GCC layout changed?)"

log "Building binutils"
rm -rf build-binutils && mkdir build-binutils && cd build-binutils
"../binutils-$BINUTILS_VERSION/configure" --target="$TARGET" --prefix="$PREFIX" \
    --with-sysroot --disable-nls --disable-werror
make -j"$JOBS"
make install
cd ..

export PATH="$PREFIX/bin:$PATH"
command -v "$TARGET-as" >/dev/null || die "$TARGET-as not found after install"

log "Building GCC (C, C++) and libgcc"
rm -rf build-gcc && mkdir build-gcc && cd build-gcc
"../gcc-$GCC_VERSION/configure" --target="$TARGET" --prefix="$PREFIX" \
    --disable-nls --enable-languages=c,c++ --without-headers
make -j"$JOBS" all-gcc
make -j"$JOBS" all-target-libgcc
make install-gcc
make install-target-libgcc
cd ..

log "Verifying"
"$TARGET-g++" --version | head -n1
"$TARGET-ld" --version | head -n1
libgcc_nrz="$("$TARGET-gcc" -mno-red-zone -print-libgcc-file-name)"
[[ "$libgcc_nrz" == *no-red-zone* ]] || die "no-red-zone libgcc not selected (got: $libgcc_nrz)"
echo "libgcc (-mno-red-zone): $libgcc_nrz"

cat <<EOF

Toolchain installed in $PREFIX
Add it to PATH (e.g. append to ~/.bashrc):
    export PATH="$PREFIX/bin:\$PATH"
Then run: make check-toolchain
EOF
