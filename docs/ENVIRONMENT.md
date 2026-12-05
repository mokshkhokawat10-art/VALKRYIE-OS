# VALKRYIE OS — Development Environment

Audit date: **2026-12-05** · Host: Windows 11 Home 10.0.26300, x64 ·
Method: version queries from Git Bash/PowerShell and `wsl.exe --status / -l -v / --version`.
Nothing was installed or modified during the audit.

## Audit results

| Tool | Why it is needed | Required version | Installed version | Status |
|---|---|---|---|---|
| WSL2 | Linux build environment on Windows | WSL 2 | WSL 3.0.5.0, kernel 6.18.58.1-1, WSLg 1.0.79, default version 2 | ✅ OK |
| Ubuntu (WSL distro) | Hosts the toolchain, GRUB, QEMU | 22.04+ (24.04 LTS recommended) | **Not installed.** Only `docker-desktop` (stopped) is registered. 22.04, 24.04 and 26.04 are available to install | ❌ Missing |
| x86_64-elf GCC (C/C++) | Freestanding C++20 kernel compiler | ≥ 13 (script builds 15.2.0) | Not found | ❌ Missing |
| x86_64-elf binutils | ELF64 linker and assembler for the kernel | ≥ 2.40 (script builds 2.45) | Not found | ❌ Missing |
| GCC (Windows) | Not used: MinGW targets PE/COFF, not ELF | — | MinGW-w64 GCC 15.1.0, ld 2.44 (emulations `i386pep`, `i386pe` only) | ⚪ Not usable for the kernel |
| NASM | Bootstrap, ISR stubs, context switch | ≥ 2.15 | Windows: 2.16.03 (MinGW). WSL: not available | ⚠️ Needed inside WSL |
| GNU Make | Build system | ≥ 4.3 | Windows: `mingw32-make` 4.4.1. WSL: not available | ⚠️ Needed inside WSL |
| QEMU (`qemu-system-x86_64`) | Emulator for all boot testing | ≥ 8.0 | Not found | ❌ Missing |
| GDB | Kernel debugging through the QEMU gdbstub | ≥ 12 | Windows: MinGW GDB 16.3. WSL: not available | ⚠️ Needed inside WSL |
| GRUB tools (`grub-mkrescue`, `grub-file`, `grub-pc-bin`) | Bootable ISO, Multiboot2 header check | GRUB ≥ 2.06 | Not found | ❌ Missing |
| xorriso | Used by `grub-mkrescue` to write the ISO | ≥ 1.5 | Not found | ❌ Missing |
| mtools | Used by `grub-mkrescue` for EFI images | ≥ 4.0 | Not found | ❌ Missing |
| Git | Version control | ≥ 2.30 | 2.55.0.windows.4 | ✅ OK |
| VS Code | IDE | ≥ 1.80 | 1.149.0, with C/C++ extension pack (`ms-vscode.cpptools`) | ✅ OK |
| VS Code WSL extension | Edit and build inside WSL from VS Code | any | `ms-vscode-remote.remote-wsl` **not installed** | ❌ Missing |
| Docker | Not required | — | 29.8.2 (Docker Desktop) | ⚪ Not used |

**Summary:** WSL2, Git and VS Code are ready. The entire Linux-side toolchain is
missing because no Ubuntu distro is installed. The Windows MinGW tools cannot build an ELF kernel.

## Installation plan (requires your approval; nothing has been run)

### 1. Ubuntu on WSL2 (Windows, interactive)

```powershell
wsl --install -d Ubuntu-24.04
```
The first launch asks you to create a UNIX user and password, so run it yourself
in a terminal. Ubuntu 24.04 LTS is recommended because it is the most widely used base in
OSDev guides. 26.04 LTS should also work.

### 2. Packages (inside Ubuntu)

```bash
sudo apt update
sudo apt install -y build-essential bison flex libgmp3-dev libmpc-dev libmpfr-dev \
    texinfo libisl-dev wget nasm qemu-system-x86 gdb \
    grub-pc-bin grub-common xorriso mtools
```

| Packages | Needed for |
|---|---|
| `build-essential bison flex libgmp3-dev libmpc-dev libmpfr-dev texinfo libisl-dev wget` | Building the cross compiler from source |
| `nasm`, `gdb`, `make` (from build-essential) | Assembling, debugging, building |
| `qemu-system-x86` | Running the OS |
| `grub-pc-bin grub-common xorriso mtools` | `grub-mkrescue` / `grub-file` to produce and check the BIOS-bootable ISO |
| `grub-efi-amd64-bin`, `ovmf` (optional, P2) | UEFI boot testing |

### 3. Cross compiler (inside Ubuntu, no root)

```bash
bash scripts/build-toolchain.sh
echo 'export PATH="$HOME/opt/cross/bin:$PATH"' >> ~/.bashrc && source ~/.bashrc
```
This downloads binutils 2.45 and GCC 15.2.0 from ftp.gnu.org, verifies their GNU
signatures, and builds into `~/opt/cross` (about 20–60 minutes). It adds a
`-mno-red-zone` libgcc multilib, which kernel code needs.

**Fallback if the build fails:** `make CROSS=` uses Ubuntu's own `g++` with the same
freestanding flags. It works for a prototype, but its libgcc is built with the red
zone, so avoid libgcc helpers in interrupt paths.

### 4. VS Code WSL integration (Windows)

```powershell
code --install-extension ms-vscode-remote.remote-wsl
```

## Verification after installation

```bash
make check-toolchain                 # every tool "ok"; libgcc path contains "no-red-zone"
x86_64-elf-g++ --version
qemu-system-x86_64 --version
grub-mkrescue --version
ls /dev/kvm 2>/dev/null && echo "KVM available" || echo "TCG only (fine for this kernel)"
```

The results should be recorded back into the table above.

## Workflow notes

- **Repository location.** The repo stays at `C:\Users\Admin\VALKRYIE` (WSL path
  `/mnt/c/Users/Admin/VALKRYIE`), so Claude Code on Windows and the WSL tools share it.
  If builds through `/mnt/c` become slow, move it into the WSL filesystem (`~/VALKRYIE`)
  and open it with VS Code's WSL extension.
- **Line endings.** `.gitattributes` forces LF. CRLF breaks Bash scripts and the Makefile.
- **QEMU display.** QEMU windows appear through WSLg (already installed). Automated
  tests run headless (`-display none`).
