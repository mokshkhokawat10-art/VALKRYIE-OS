# VALKRYIE OS — Development Environment

Status: **toolchain installed and verified on 2026-12-06** (ROADMAP 1.1, 1.2).
Host: Windows 11 Home 10.0.26300, x64 · WSL 3.0.5.0, kernel 6.18.58.1, WSLg 1.0.79.
Canonical repository: **`/home/moksh/VALKRYIE-OS`** in the `Ubuntu-24.04` distro (ext4).

## Machine

| Item | Value |
|---|---|
| Distro | Ubuntu 24.04.5 LTS (noble), WSL2, systemd enabled, default user `moksh` |
| Resources visible to WSL | 16 threads, 7.6 GiB RAM, 2 GiB swap, ~955 GB free |
| Display | WSLg (`DISPLAY=:0`, Wayland); QEMU's `gtk` display backend is available |
| KVM | `/dev/kvm` exists, but the user is not in the `kvm` group, so QEMU uses TCG. Deferred (see workflow notes) |

## Installed tools (verified 2026-12-06)

| Tool | Why it is needed | Required | Installed | Source | Status |
|---|---|---|---|---|---|
| x86_64-elf GCC (C, C++) | Freestanding C++20 kernel compiler | ≥ 13 | 15.2.0 | Built from source into `~/opt/cross` | ✅ |
| x86_64-elf binutils | ELF64 assembler and linker | ≥ 2.40 | 2.45 | Built from source into `~/opt/cross` | ✅ |
| libgcc, `-mno-red-zone` multilib | libgcc helpers that are safe in interrupt context | present | `~/opt/cross/lib/gcc/x86_64-elf/15.2.0/no-red-zone/libgcc.a` | Built with GCC | ✅ |
| Host GCC | Builds the cross compiler; `make CROSS=` fallback | — | 13.3.0 | apt `build-essential` | ✅ |
| GNU Make | Build system | ≥ 4.3 | 4.3 | apt `build-essential` | ✅ |
| NASM | Bootstrap, ISR stubs, context switch | ≥ 2.15 | 2.16.01 | apt | ✅ |
| QEMU (`qemu-system-x86_64`) | Emulator for all boot testing | ≥ 8.0 | 8.2.2 | apt `qemu-system-x86` (+ `qemu-system-gui`) | ✅ |
| GRUB tools (`grub-mkrescue`, `grub-file`, i386-pc modules) | Bootable ISO, Multiboot2 header check | ≥ 2.06 | 2.12 | apt `grub-pc-bin`, `grub-common` | ✅ |
| xorriso | Used by `grub-mkrescue` to write the ISO | ≥ 1.5 | 1.5.6 | apt | ✅ |
| mtools | Used by `grub-mkrescue` for EFI images; since ROADMAP 9.4 also by `make fat-disk` (`mformat`, `mmd`, `mcopy`, `mshowfat`), which formats and fills the FAT32 development disk, and to read back what the kernel wrote (`mdir`, `mtype`, `minfo`) | ≥ 4.0 | 4.0.43 | apt | ✅ |
| GDB | Kernel debugging through the QEMU gdbstub | ≥ 12 | 15.1 | apt | ✅ |
| bison, flex, texinfo, GMP, MPFR, MPC, ISL | Cross-compiler build | — | 3.8.2, 2.6.4, 7.1, 6.3.0, 4.2.1, 1.3.1, 0.26 | apt | ✅ |
| Git (WSL / Windows) | Version control | ≥ 2.30 | 2.43.0 / 2.55.0.windows.4 | apt / Git for Windows | ✅ |
| VS Code | IDE | ≥ 1.80 | 1.149.0, with `ms-vscode.cpptools` | Windows | ✅ |
| VS Code WSL extension | Edit and build inside WSL (ROADMAP 1.8) | any | `ms-vscode-remote.remote-wsl` not installed | Windows | ❌ Pending |
| `grub-efi-amd64-bin` (GRUB `x86_64-efi` modules) | UEFI loader on the ISO (`make iso`, `make release`; ROADMAP 7.6) | 2.12 | 2.12-1ubuntu7.3, `/usr/lib/grub/x86_64-efi/` (installed by you 2026-12-12; the 0.1.0 release image has its UEFI boot entry) | apt | ✅ |
| `ovmf` | UEFI firmware for QEMU (`make run-uefi`) | any | 2024.02, `/usr/share/OVMF/OVMF_CODE_4M.fd` and `OVMF_VARS_4M.fd` (checked 2026-12-12) | apt | ✅ |

Windows MinGW tools (`gcc.exe`, `nasm.exe`, `gdb.exe`) are visible in WSL through the
appended Windows `PATH`, but only with the `.exe` suffix, so they never shadow the
Linux tools the Makefile calls.

## What was installed, and how

### 1. Ubuntu packages

```bash
sudo apt update
sudo apt install -y build-essential bison flex libgmp3-dev libmpc-dev libmpfr-dev \
    texinfo libisl-dev nasm qemu-system-x86 gdb \
    grub-pc-bin grub-common xorriso mtools
```

Run on 2026-12-06 as root through `wsl -d Ubuntu-24.04 -u root` (`sudo` needs an
interactive password). Result: 225 packages newly installed and 5 upgraded as
dependencies (`libc6`, `libc-bin`, `locales`, `libdw1t64`, `libelf1t64`), no errors.
`grub-pc`, the package that installs a real bootloader, is not installed. Keep APT
recommends enabled: they pull in `qemu-system-gui`, which `make run` needs for its window.

Added on 2026-12-12 for UEFI (ROADMAP 7.6): `grub-efi-amd64-bin` (installed by you;
version 2.12-1ubuntu7.3), which gives `grub-mkrescue` the `x86_64-efi` platform, and
`ovmf` (2024.02, already present), the UEFI firmware that `make run-uefi` gives QEMU.
The signed `x86_64-efi-signed` loader directory also appeared, but the Makefile does not
use it: Secure Boot is not supported.

### 2. Cross compiler

```bash
JOBS=8 bash scripts/build-toolchain.sh
```

- Built on 2026-12-06 in 16 min 17 s. It used 8 jobs: 16 threads are available, but
  RAM is 7.6 GiB. The log, sources and build trees are in `~/src/valkryie-toolchain/`
  (`build.log`).
- Signatures (`gpgv` against the GNU keyring), both **Good signature**:
  - `binutils-2.45.tar.xz`: Nick Clifton, RSA key `3A24BC1E8FB409FA9F14371813FCEF89DD9E3C4F`
  - `gcc-15.2.0.tar.xz`: Richard Guenther, RSA key `7F74F97C103468EE5D750B583AB00996FC26A641`
- Keyring cross-check: `gnu-keyring.gpg` from ftp.gnu.org and from mirrors.kernel.org
  are identical (SHA-256 `4ca09b53f83528ed6b73d2e212f03f659fedc7e16da6369f0ae7b6da5c0acf82`).
- Configure prints *"This configuration is not supported in the following
  subdirectories"*. That is expected: target libraries such as libstdc++ need a C
  library, and the script builds only `gcc` and `libgcc`.

### 3. PATH

Appended to `~/.bashrc`:

```bash
export PATH="$HOME/opt/cross/bin:$PATH"
```

`~/.bashrc` is read only by interactive shells. Non-interactive commands started from
Windows must set `PATH` themselves:

```powershell
wsl -d Ubuntu-24.04 --cd /home/moksh/VALKRYIE-OS --exec bash -c 'PATH=$HOME/opt/cross/bin:$PATH make check-toolchain'
```

`--exec` matters. Without it WSL runs the command through a login shell that expands
`$PATH` first, and Windows entries such as `Program Files (x86)` break the inner command.

## Verification (2026-12-06)

`make check-toolchain`: exit 0. All eight tools report `ok`, and the libgcc path contains
`no-red-zone`.

Functional smoke test: 16/16 checks pass. It uses throwaway files outside the
repository and no kernel code.

| Check | Result |
|---|---|
| Compile C++20 with the Makefile's `CXXFLAGS` and `WARNINGS` (including `-Werror`) | Pass |
| Link `-nostdlib … -lgcc` at `0xffffffff80100000` (`-mcmodel=kernel`): ELF64 x86-64, `__udivti3` resolved from the no-red-zone libgcc | Pass |
| `nasm -f elf64` produces an `elf64-x86-64` object; `x86_64-elf-ld` links it | Pass |
| `grub-file --is-x86-multiboot2` accepts an image with a Multiboot2 header and rejects one without | Pass |
| `grub-mkrescue` builds a BIOS ISO (5.1 MB); `xorriso` reads it back | Pass |
| QEMU (TCG, headless) boots the ISO; GRUB prints a marker on serial and powers off (exit 0) | Pass |
| GDB connects to QEMU's gdbstub; the CPU is at the reset vector (`rip = 0xfff0`) | Pass |
| `mformat` creates a FAT image; `mdir` lists it | Pass |

Since ROADMAP 1.3, building the kernel and GRUB's handoff to it are verified by
`make test`. The `make run` window through WSLg was confirmed in ROADMAP 1.6. Since
ROADMAP 1.7, `make test` also boots `make run`'s QEMU configuration headlessly, under
`-cpu qemu64` and `-cpu qemu32`.

## Workflow notes

- **Repository location.** The canonical repository is `/home/moksh/VALKRYIE-OS` (ext4).
  The Phase 0 copy at `C:\Users\Admin\VALKRYIE` (`/mnt/c/Users/Admin/VALKRYIE`) is kept
  untouched as a backup. Do not develop in it: the two copies are not synchronised.
- **Git identity** is set per repository (`git config --local`), not globally.
- **File modes.** Files copied from Windows are mode 777 and `core.filemode=false`. There
  is no blanket reset; fix individual files when a tool needs it.
- **Line endings.** `.gitattributes` forces LF. CRLF breaks Bash scripts and the Makefile.
- **QEMU and stdin.** With `-serial stdio`, QEMU reads stdin. In scripts redirect it
  (`< /dev/null`), or QEMU consumes the script's own input.
- **QEMU display.** QEMU windows appear through WSLg. Automated tests run headless (`-display none`).
- **KVM (deferred).** To enable it later: `sudo usermod -aG kvm moksh`, then
  `wsl --terminate Ubuntu-24.04` from Windows.
- **Pending on Windows:** `code --install-extension ms-vscode-remote.remote-wsl` (ROADMAP 1.8).
- **Fallback.** `make CROSS=` uses the host GCC 13.3 with the same flags. Its libgcc is
  built with the red zone, so avoid libgcc helpers in interrupt paths if you use it.
