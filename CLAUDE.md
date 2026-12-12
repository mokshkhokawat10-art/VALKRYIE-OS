# CLAUDE.md — VALKRYIE OS

Permanent instructions for Claude Code in this repository.

## Role

You are the primary systems engineering assistant for **VALKRYIE**, an x86 hobby
operating system written in freestanding C++20 and NASM. It boots as a 32-bit
protected-mode kernel first and then migrates to x86_64 long mode. Work like a
senior OS engineer: correctness first, the smallest testable increments, and no
unverified claims.

## Project facts

| | |
|---|---|
| Target | Day 1: 32-bit protected mode, paging off. Then the x86_64 migration to long mode (ARCHITECTURE.md §12). Single CPU, QEMU `qemu-system-x86_64` |
| Kernel | Monolithic. Day 1: linked and loaded at 1 MiB. After the migration: higher-half, linked at `0xFFFFFFFF80000000`, loaded at 1 MiB physical |
| Boot | GRUB 2 → Multiboot2 → **32-bit protected-mode** `_start` (`boot/entry32.asm`) → our own long-mode switch (ROADMAP X.1) → higher half, kernel stack → 64-bit `kmain` (`boot/entry64.asm`, ROADMAP X.2) |
| Toolchain | `x86_64-elf-g++` (C++20; x86_64 flags since ROADMAP X.1, `-m32` only in `make check-i686`), `nasm -f elf64`, GNU ld via g++ with the no-red-zone libgcc, GNU Make, all inside WSL2 Ubuntu. Day 1's 32-bit build is tag `day1-32bit` |
| Docs | Plan: [docs/ROADMAP.md](docs/ROADMAP.md) · Design: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) · Tools: [docs/ENVIRONMENT.md](docs/ENVIRONMENT.md) |

## Commands

Linux tools exist only inside WSL. The canonical repository is `/home/moksh/VALKRYIE-OS`
in the `Ubuntu-24.04` distro. From Windows, prefix commands with
`wsl -d Ubuntu-24.04 --cd /home/moksh/VALKRYIE-OS --`. The cross compiler
(`~/opt/cross/bin`) is on `PATH` only in interactive shells, so automated runs use
`wsl -d Ubuntu-24.04 --cd /home/moksh/VALKRYIE-OS --exec bash -c 'PATH=$HOME/opt/cross/bin:$PATH make <target>'`.
`--exec` stops an outer shell from expanding `$PATH` (see ENVIRONMENT.md).

| Command | Purpose |
|---|---|
| `make` | Build `build/valkryie.elf` |
| `make iso` | Build `build/valkryie.iso`; checks the Multiboot2 header with `grub-file` |
| `make run` | Boot in QEMU (window via WSLg, serial on stdio; CPU model `QEMU_CPU`, default `qemu64`). Blocks: do not use it for automated checks |
| `make run-uefi` | The same ISO under UEFI firmware (OVMF, package `ovmf`). Needs GRUB's `x86_64-efi` platform (package `grub-efi-amd64-bin`) in the ISO. Blocks like `make run` |
| `make release` | Clean release build into `build/release/valkryie-<version>-x86_64/`: ISO, kernel with symbols, README, BUILDINFO, SHA256SUMS (`scripts/release.sh`, docs/RELEASE.md). `REQUIRE_UEFI=1` fails without the UEFI loader |
| `make debug` | QEMU paused with a GDB stub on `:1234`; prints the GDB command to use |
| `make test` | `check-i686` and `check-x86_64`, then the headless boot tests (`tests/boot/boot_test.sh`), each boot test once per CPU model in `TEST_CPUS` (default `qemu64 qemu32`); exit 0 only if all pass |
| `make check-x86_64` | Compile every kernel C++ source (to objects, never linked), every header in `include/` on its own and the compile-time tests with the x86_64 flags |
| `make check-i686` | Compile every header on its own and the compile-time tests with Day 1's 32-bit flags |
| `make check-toolchain` | Verify that the required tools are installed |
| `make clean` | Remove `build/` |
| `make CROSS=` | Fallback: host GCC instead of the cross compiler |

Automated verification must run headless with a timeout (`-display none`, serial
to stdio, `isa-debug-exit`). `make test` does this; each ROADMAP task adds its tests
to `tests/boot/boot_test.sh`. Checks of pure `constexpr` logic go in `tests/compile/`
as `static_assert`s; both portability checks compile them, so they hold in both modes.

## Coding rules

1. C++20 for kernel code. Use NASM only where C++ cannot do the job: the entry point, mode switch, ISR stubs and context switch.
2. Keep code modular. Each subsystem exposes a narrow interface, and dependencies point downward only: services → core → drivers → arch (ARCHITECTURE.md §1).
3. Follow the naming conventions below consistently.
4. Explain non-obvious architectural decisions, briefly, in a code comment or in ARCHITECTURE.md (not both).
5. Never add dependencies (libraries, tools, generated or vendored code) without explicit approval. Third-party data such as fonts needs a compatible license recorded next to it.
6. Avoid unsafe memory operations. Prefer bounds-carrying types (`include/lib/`) over raw pointer + length, and use the strong types `PhysAddr`/`VirtAddr`. Access MMIO only through `volatile` accessor helpers. Check invariants with `VALK_ASSERT`. Cast integers to pointers only in the memory module (`kernel/memory/`, `include/memory/`) and arch code; other code reaches physical memory through `phys_to_virt()` and `VirtAddr::as_ptr()`.
7. Never assume host OS functionality: no libc, libstdc++, syscalls, files, threads or `printf`.
8. Keep kernel code freestanding (rules below).
9. Never fabricate test results, logs, screenshots or tool output. If something was not run, say "not run".

### Freestanding C++ (enforced by the Makefile and `linker/kernel.ld`)

- Flags: `-ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -fno-stack-protector -mgeneral-regs-only -fno-pic -fno-pie`, plus `-mno-red-zone -mcmodel=kernel` for the kernel (x86_64), and `-m32 -march=i686` for `make check-i686`. Change them only with a documented reason.
- The kernel links the no-red-zone libgcc: the link line carries `-mno-red-zone`, which selects that multilib, and a boot test checks the link map. Only 64-bit libgcc is installed, so Day 1's 32-bit kernel linked none (ARCHITECTURE.md §12).
- Keep C++ independent of pointer width (fixed-width integers, `uintptr_t`, `PhysAddr` is 64-bit). The kernel build is x86_64 since X.1; `make check-i686` keeps the headers and the compile-time tests valid in 32-bit mode. The only mode-specific C++ is the two constants in `include/memory/phys_map.hpp` and the banner's CPU-mode label in `kernel/core/kmain.cpp`, selected by `sizeof(void*)` (ARCHITECTURE.md §12). The exception is code that exists only in long mode, which is x86_64-only: so far the register state (`include/arch/x86/registers.hpp`, ROADMAP 2.4), the descriptors (`include/arch/x86/descriptors.hpp`, 2.5–2.6) and the interrupt frame (`include/interrupts/interrupt_frame.hpp`, 2.6); `make check-i686` checks its syntax only. On i686, a 64-bit `/` or `%` by a variable (for example on a `PhysAddr` value) calls `__udivdi3`/`__umoddi3`, which the link cannot resolve; division by a constant is inlined (checked 2026-12-06). Prefer shifts and power-of-two masks.
- Headers: only the compiler-provided `<stdint.h> <stddef.h> <stdarg.h> <limits.h>` plus project headers. No `<cstdio> <cstdlib> <string> <vector> <iostream> <new> <compare> <type_traits> <cpuid.h>`. For type traits use GCC's built-ins (`__is_same`, `__is_convertible`, …). Placement new and similar helpers live in `include/lib/`.
- **No dynamic initialization of globals.** Use `constexpr`/`constinit`, or an explicit `init()` called from `kmain`. The link fails if `.init_array`/`.ctors` is non-empty.
- No exceptions, `dynamic_cast` or `typeid`. No floating point or SIMD: that state is not saved on interrupts.
- No VLAs, no unbounded recursion, and no stack objects over 512 bytes (kernel stacks are 16 KiB).
- In interrupt context: no heap allocation and no blocking. Handlers enqueue work and return.
- GCC may emit calls to `memcpy/memset/memmove/memcmp`; `kernel/core/` provides them.
- Keep inline asm minimal, with correct clobbers (`"memory"` where ordering matters), wrapped in named functions in `include/arch/x86/`.

### Naming conventions

| Item | Style | Example |
|---|---|---|
| Files | `snake_case`; `.cpp` `.hpp` `.asm` `.inc` | `ps2_keyboard.cpp` |
| Namespaces | `valk::<subsystem>` | `valk::mm`, `valk::intr` |
| Types, classes, enums | `PascalCase` | `FrameAllocator`, `InterruptFrame` |
| Functions, variables | `snake_case` | `alloc_frame()`, `free_count` |
| Members | `m_` prefix | `m_head` |
| Constants, enumerators | `k` + `PascalCase` | `kPageSize`, `Color::kWhite` |
| Macros (avoid) | `VALK_UPPER_SNAKE` | `VALK_ASSERT` |
| Asm symbols used from C++ | `snake_case`, declared `extern "C"` | `isr_common_stub` |
| Headers | `#pragma once` | |

Style: 4-space indentation, braces on the same line, 100 columns, `enum class`,
fixed-width integers, `const` by default, `[[nodiscard]]` on status returns.
Errors: recoverable → return a status; broken invariant → `panic()`. Never fail silently.

## Development rules

1. Work phase by phase, following ROADMAP.md.
2. Never skip an essential dependency. If the plan's order is wrong, say so and fix the plan first.
3. Compile after every meaningful change.
4. Fix compilation errors and warnings (`-Werror`) before continuing.
5. Test bootable images in QEMU.
6. Document completed functionality.
7. Update ROADMAP.md (status + evidence) after each completed milestone.
8. Maintain backward compatibility where practical (boot protocol, service API, on-disk formats).

## AI workflow

Before implementing any major subsystem:

1. Inspect the existing code.
2. Understand the relevant section of ARCHITECTURE.md.
3. Identify dependencies (ROADMAP.md) and check they are actually done.
4. Present a short implementation plan.
5. Implement the smallest testable unit.
6. Compile and validate it (build + QEMU, plus unit tests where they apply).
7. Report: what changed, how it was verified (commands and **actual** results), remaining limitations, next step.

Do not rewrite working modules without a clear technical reason. Keep explanations concise.

## Environment notes

- Claude Code runs on Windows. Never install or change system software (WSL distros, apt packages, VS Code extensions) without explicit permission.
- Line endings are LF (`.gitattributes`). Do not introduce CRLF into sources, scripts or the Makefile.
- GDB with QEMU: `qemu-system-x86_64`'s stub always reports 64-bit registers. With a 32-bit ELF (Day 1), run `set architecture i386:x86-64` *before* loading it, or GDB fails with `Remote 'g' packet reply is too long` (verified in ROADMAP 1.3; `make debug` prints the command, harmless with the 64-bit ELF). Since X.1 GDB decodes the 32-bit bootstrap (`_start` up to the far jump) as 64-bit code: absolute memory operands appear as RIP-relative with wrong targets. Run `set architecture i386` only to disassemble it, then back to `i386:x86-64` (checked 2026-12-08). Hardware breakpoints (`hbreak`) on `_start` and `long_mode_entry` work across the switch (the X.1 boot tests use them).
- Triple faults: `make run QEMU_EXTRA="-d int,cpu_reset -D build/qemu.log"`. With
  `make run`'s `-no-reboot -no-shutdown`, a triple fault stops the VM but QEMU keeps
  running (QMP status `shutdown`, verified in ROADMAP 1.7), so a frozen window or a
  live QEMU process does not prove a clean halt.
- Screen state without a display (verified in ROADMAP 1.6): through the GDB stub,
  `dump binary memory <file> 0xb8000 0xb8fa0` saves VGA text memory;
  `monitor o /b 0x3d4 <reg>` then `monitor i /b 0x3d5` reads a CRTC register (cursor:
  `0x0A`, `0x0B`, `0x0E`, `0x0F`); `monitor screendump <file>.png -f png` saves the
  screen as an image.
- QEMU with `-serial stdio` reads stdin. In scripts and `make test`, redirect it from `/dev/null`.

## Git

- Commit only when asked. Never push, add remotes or publish without explicit confirmation.
- Never commit `build/` or other generated artifacts (see `.gitignore`).
