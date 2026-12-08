# VALKRYIE OS — Development Roadmap

**Priorities**
- **P0, essential.** The demo fails without it.
- **P1, important.** Planned; cut it if the schedule slips.
- **P2, stretch.** Only if we are ahead; otherwise it waits until after the prototype.

**Status values:** Not started · In progress · Done · Cut

**Definition of done:** builds with zero warnings (`-Werror`), the behaviour is
*observed* in QEMU (serial log, boot test, or a screenshot confirmed by the user),
and the evidence is noted in the task row. An interface or a document alone does
**not** count as done.

## Status summary

| Phase | Scope | Status |
|---|---|---|
| 0 | Repository, architecture, roadmap, environment audit | Done. Toolchain installation is carried into Day 1 (1.1, 1.2) |
| Day 1 | Environment, bootloader, first bootable kernel (32-bit) | In progress: 1.1–1.7 done and the exit criteria met (2026-12-07); 1.8 (P1) not started |
| Migration | x86_64 long mode and higher-half kernel, between Day 1 and Day 2 | In progress: X.1 done 2026-12-08 on branch `x86_64-migration` (not merged into main); X.2 implemented 2026-12-08 on the same branch; the exit criteria's `make test` has not been run |
| Day 2 | Kernel init, terminal output, foundational services | Not started |
| Day 3 | Keyboard, framebuffer, interactive terminal | Not started |
| Day 4 | Physical memory, exceptions, interrupt handling | Not started |
| Day 5 | Shell and system commands | Not started |
| Day 6 | Graphical environment and desktop | Not started |
| Day 7 | Integration, testing, docs, ISO | Not started |

> **Dependency fix.** In the original plan the keyboard (Day 3) comes before
> interrupt handling (Day 4), but an IRQ-driven keyboard needs the IDT and the remapped
> PIC. So the **minimal** IDT, exception stubs and PIC remap move into Day 2, as
> part of "foundational kernel services". Day 4 completes exception handling
> (diagnostics, page faults, double fault/TSS) and adds the timer.

> **32-bit first (decided 2026-12-06).** The first kernel runs in 32-bit protected
> mode with paging off ([ARCHITECTURE.md §12](ARCHITECTURE.md)). Long mode and the
> higher-half kernel move to the **x86_64 migration** between Day 1 and Day 2. The
> GDT, IDT, interrupt stubs (2.5–2.7) and paging (4.5) differ between the two modes,
> so migrating first means they are written once, for x86_64. Days 2–7 assume the
> migration is done.

---

## Day 1 — Environment configuration, bootloader integration, first bootable kernel (32-bit)

Every task ends with a review stop. Each task's tests are added to `make test` and
run again in every later task.

| ID | Task | P | Status |
|---|---|---|---|
| 1.1 | Install WSL Ubuntu and the packages in [ENVIRONMENT.md](ENVIRONMENT.md) | P0 | Done 2026-12-06: Ubuntu 24.04.5; apt installed all 15 packages, no errors; versions in ENVIRONMENT.md |
| 1.2 | Build the `x86_64-elf` toolchain (`scripts/build-toolchain.sh`); `make check-toolchain` passes | P0 | Done 2026-12-06: GCC 15.2.0 + binutils 2.45, both signatures good; `make check-toolchain` exit 0 with the no-red-zone libgcc; smoke test 16/16 (QEMU boots a GRUB ISO to serial, GDB attaches) |
| 1.3 | Multiboot2 header (NASM). 32-bit build: `-m32 -march=i686`, `nasm -f elf32`, `elf32-i386` linker script at 1 MiB. `_start` disables interrupts and halts. Boot-test harness (`tests/boot/`, `make test`). **Tests:** `grub-file` accepts the image; ELF layout (`readelf`, `nm`); GRUB enters `_start` with EAX = `0x36D76289` (GDB) | P0 | Done 2026-12-06: clean `make` with 0 warnings; `make iso` (`grub-file` accepts); `make test` 6/6 pass: ELF32 i386, entry = `_start` = `0x100020`; one LOAD `0x100000`+`0x24` R-E, virtual = physical; header at file offset `0x1000`, length 24, checksum sums to 0; zeroed checksum rejected; no undefined symbols; GDB stops at `_start` with EAX = `0x36D76289`, EBX = `0x100430`, code `fa f4`. The first run failed on two empty LOAD segments at address 0 (explicit PHDRS); `kernel.ld` now lets `ld` derive the segments |
| 1.4a | 32-bit kernel entry: 16 KiB stack (16-byte aligned), flat boot GDT and segment reload, `call kmain(magic, boot_info)`. `kmain` checks the magic. `isa-debug-exit` driver. **Tests:** headless boot exits with code 33; wrong magic (set through GDB) exits with the failure code | P0 | Done 2026-12-06: clean `make` with 0 warnings; `make test` 13/13 pass on 3 consecutive runs. Stack `0x102000`–`0x106000` (16 KiB, `.bss`); QEMU exits with 33 through isa-debug-exit; at `kmain` (`0x100070`): ESP `0x105fec` (ESP + 4 16-byte aligned), GDTR `0x101000`/`0x17`, CS `0x08`, DS/ES/FS/GS/SS `0x10`, all base 0 and limit `ffffffff`, arguments = GRUB's EAX `0x36D76289` and EBX `0x106260`, EFLAGS `0x12` (IF = DF = 0); EAX zeroed at `_start` → exit 35; without the device, `qemu_debug_exit(0x10)` returns into `kmain` and QEMU keeps running |
| 1.4b | x86_64 preparation, no long mode: `include/arch/x86/` holds only mode-independent code; `PhysAddr`/`VirtAddr` and `phys_to_virt()`; CPUID long-mode detection; `make check-x86_64` compiles all kernel C++ with the x86_64 flags (`-Werror`). **Tests:** the check passes inside `make test`; detection reads "present" under `-cpu qemu64` and "absent" under `-cpu qemu32` | P0 | Done 2026-12-06: clean `make` with 0 warnings; `make test` 17/17 pass on 3 consecutive clean runs, after `check-i686` and `check-x86_64` pass (6 headers compiled on their own; 1 compile-time test file, 69 `static_assert`s, in both modes). Both kernel `.cpp` files compile to ELF64 x86-64 objects; a pointer stored in a `uint32_t` compiles for i686 and is rejected for x86_64 ("loses precision"). `cpu_long_mode` (`0x106000`) reads 1 under `-cpu qemu64` and 0 under `-cpu qemu32`, and both boots exit with 33. `phys_to_virt()` edge cases (empty range, address 0, at or past 4 GiB, crossing the limit, base + length wrapping past 2^64, values above 32 bits) hold in both modes; each of 10 planted bugs makes them fail, the 2 truncation bugs only under i686. The flag split left the 32-bit kernel unchanged apart from the DWARF producer string (debug-stripped ELF byte-identical). `boot/` and `kernel.ld` unchanged |
| 1.5 | Kernel initialization: `kmain` init sequence; compiler runtime support (`memcpy/memset/memmove/memcmp`, `__cxa_pure_virtual` once a class has a pure virtual function, and any libgcc helper the 32-bit link asks for); minimal `panic()`; COM1 serial driver; boot log on serial. **Tests:** serial markers in order and exit code 33; wrong magic now panics with a serial message | P0 | Done 2026-12-07: `make clean` then `make` with 0 warnings; `make test` 23/23 pass on 3 consecutive runs (the 18 earlier tests unchanged, plus 5 new); `check-i686` and `check-x86_64` compile 12 headers and 4 compile-time test files; 6 kernel C++ objects. Serial log under `-cpu qemu64`: `serial: COM1 ready (16550, 115200 8N1)`, `boot: Multiboot2 magic 0x36D76289 ok, boot info at 0x0010D340`, `cpu: long mode present`, `kmain: initialization complete`, exactly these lines in this order, each ending CR LF, exit 33; under `-cpu qemu32` line 3 reads `long mode absent`. With `-serial none`, `Uart16550::init()` for port `0x3F8` returns 0 and the boot still exits 33. Wrong magic: `kmain` (`kmain+161`) calls `valk::core::panic`, the log ends `PANIC: wrong Multiboot2 magic`, exit 35. Without the debug-exit device, after 2 s the CPU is halted at `0x1008c2` (`panic+0x62`, right after `hlt`) with EFLAGS `0x2` (IF = 0), and QEMU is still running. `memcpy/memmove/memset/memcmp` are defined in the kernel (`T`); `mem.cpp`'s i686 and x86_64 objects have no relocations outside debug info. The link needs no libgcc helper ("No undefined symbols" passes), and no class has a pure virtual function, so no `__cxa_pure_virtual` yet. Before `panic()` existed, both panic tests failed (missing symbol). The 3 tests of existing code were checked against planted bugs in a scratch copy: CR dropped from line ends, the long-mode line hard-wired, and `init()` reporting a UART that is not there. Each bug failed exactly the intended tests |
| 1.6 | VGA text output: 80×25 driver (clear, colours, newline, scrolling, hardware cursor) on the text buffer that `kmain` maps with `phys_to_virt()` (drivers do not translate addresses, ARCHITECTURE.md §7); banner and initialization message on VGA and serial; the Multiboot2 magic is checked before the display is touched. **Tests:** the banner is found in VGA memory (headless dump); you confirm it in `make run` | P0 | Done 2026-12-07: you confirmed the VALKRYIE OS 0.1.0 boot screen in the `make run` QEMU window (WSLg). An earlier `make run` instance, with only a monitor added through `QEMU_EXTRA`, showed the same state from inside: VGA rows 0–9 identical to its 10 serial lines, rows 10–24 blank, attributes and cursor as below, CPU halted in `halt_forever()`, nothing on QEMU's stderr. `make clean` then `make` with 0 warnings; `make test` 31/31 pass on 3 consecutive clean runs and once more on the delivered tree (the 23 earlier tests, 2 of them with the new expected serial lines, plus 8 new); `check-i686` and `check-x86_64` compile 13 headers and 5 compile-time test files (60 new `static_assert`s on the screen logic, in both modes); 7 kernel C++ objects. Normal boot, read through GDB at `qemu_debug_exit`: `TextDisplay::init` gets buffer `0xb8000` = `phys_to_virt(0xB8000)`, the address the `vga:` line logs; the VGA rows hold exactly the 10 serial lines (4 banner lines, an empty line, `serial:`, `vga:`, `boot:`, `cpu:`, `kmain:`) and the other 15 rows are blank (the firmware text is gone); attributes: rules `0x0B`, name `0x0F`, every other cell `0x07`; CRTC cursor start `0x0e`, end `0x0f` (on, scan lines 14–15; GRUB leaves `0x20`, off), location `0x0320` = row 10, column 0. With the cursor row set to 24 through GDB, the 10 lines scroll up to rows 14–23 with their colours and the cursor stays on row 24. Without a serial port the screen shows the banner and `serial: no UART at COM1, logging to VGA only`, status 33. Wrong magic: `panic()` is reached before `TextDisplay::init`, no kernel line on screen, status 35, serial log unchanged from 1.5. A headless screenshot (`build/test/vga-screen.png`) shows the banner and log. 16 bugs planted in a scratch copy each failed the intended tests (8 in the screen logic: compile-time tests; 8 in the driver and integration: boot tests). One test failure while writing the tests was real: banner line ends written in cyan gave scrolled-in rows cyan attributes; the banner now ends every coloured part in grey |
| 1.7 | GRUB and QEMU integration: `grub.cfg`, `make iso`, `make run`, the full `make test` suite under `-cpu qemu64` and `-cpu qemu32` | P0 | Done 2026-12-07: `make clean` then `make` with 0 warnings; `make test` 51/51 pass on 3 consecutive clean runs of the delivered tree, 33–34 s each: 11 tests that inspect files, then 20 boot tests under each of `-cpu qemu64` and `-cpu qemu32`, after `check-i686` and `check-x86_64` (13 headers, 5 compile-time test files, unchanged). New Makefile variables: `QEMU_CPU` (default `qemu64`) for `make run` and `make debug`, and `TEST_CPUS` (default `qemu64 qemu32`). `make test` runs every boot test once per model, with that model's expected CPU line, and writes its logs to `build/test/<model>/`. An empty or unknown `TEST_CPUS` stops the script with status 2 before any test runs (checked with `TEST_CPUS=` and `TEST_CPUS='qemu64 core2duo'`); `TEST_CPUS=qemu32` alone runs 31 tests, all passing. New tests: the ISO's `/boot/valkryie.elf` and `/boot/grub/grub.cfg`, extracted with xorriso, are byte-identical to `build/valkryie.elf` and `boot/grub.cfg` (ISO 5 195 776 bytes); with `make run`'s QEMU configuration (the Makefile's `QEMU_FLAGS` plus `-display none`), stdio carries exactly the boot log, QEMU writes nothing to stderr, and 1 s after the last line QMP reports the VM `running`, under both models. The recipe itself was also run: `timeout 15 make run QEMU_CPU=qemu64` (and `qemu32`) `QEMU_EXTRA='-display none'` printed the QEMU command and the 10 boot lines (`long mode present`, `absent`), and QEMU was still running at 15 s (status 124). 18 bugs planted in scratch copies each failed exactly the tests that check the broken behaviour. 14 were caught by boot tests: a stripped kernel copied into the ISO, a stale `grub.cfg` in the ISO, xorriso unavailable, `QEMU_FLAGS` writing to stderr, a triple fault after the last line, the CPU line hard-wired to `present` (5 tests, qemu32 only), `cpu_long_mode` hard-wired to true (6 tests, qemu32 only), CR dropped from line ends, `Uart16550::init()` reporting a missing UART, the cursor left off, the banner name not white, VGA set up before the magic check, no screen clear at init, and the stack misaligned at the `kmain` call. 4 were caught by compile-time tests: `phys_to_virt()` accepting address 0, an off-by-one at the limit, the base truncated to 32 bits (caught by `check-i686` only), and a scroll that keeps the last row. The planted triple fault first went undetected: under `-no-reboot -no-shutdown` QEMU stops the VM (QMP status `shutdown`) but keeps running, and the first version of the `make run` test only checked that QEMU was alive. It now asks QMP for the run state, and the triple fault fails it under both models. Not run in 1.7: `make run` with a window (confirmed in 1.6) |
| 1.8 | VS Code WSL extension + IntelliSense config for the cross compiler | P1 | Not started |

**Exit criteria:** `grub-file --is-x86-multiboot2` passes; a banner printed from 32-bit C++ appears on VGA and serial; `make test` passes under `-cpu qemu64` and `-cpu qemu32`, including `make check-x86_64`.

## x86_64 migration — between Day 1 and Day 2

Moves the working 32-bit kernel to long mode and the higher half
([ARCHITECTURE.md §12](ARCHITECTURE.md)). It starts only after the Day 1 exit criteria pass.

| ID | Task | P | Status |
|---|---|---|---|
| X.1 | Switch the build to x86_64: `-mno-red-zone -mcmodel=kernel`, `nasm -f elf64`, higher-half `kernel.ld` with a `.boot.bss` section for the boot page tables and stack, the no-red-zone libgcc linked (there are no 32-bit libgcc replacements to delete: 1.5 needed none). Add the long-mode switch to `_start`: Multiboot2 magic and boot info kept in EDI/ESI, fatal CPUID check, 1 GiB boot mapping (identity + higher-half alias, 2 MiB pages), PAE, EFER.LME, PG, 64-bit GDT, far jump. Until X.2 calls `kmain`, the 64-bit code prints a marker and halts. **Tests:** ELF64 executable with entry `_start` below 4 GiB; every segment at its physical address or at physical + `0xFFFFFFFF80000000`, all below 1 GiB, none W+E; page tables and boot stack in `.boot.bss`; the no-red-zone libgcc linked. Under `-cpu qemu64`: GRUB handoff; CPU state at `long_mode_entry` (CR0.PG, CR4.PAE, EFER.LME and LMA, CR3, 64-bit CS); exactly the identity and alias mappings, and the code at `kmain`'s link address equal to the ELF; magic and boot info in EDI/ESI; a halt in long mode; `make run`'s configuration prints exactly `boot: long mode active`. Under `-cpu qemu32`: the error on serial and VGA with paging never enabled, status 35; a halt without the debug-exit device; the error on VGA without a serial port. The 18 boot-test results that need `kmain` are reported as pending until X.2 | P0 | Done 2026-12-08 on branch `x86_64-migration`, not merged (main and tag `day1-32bit` keep the Day 1 kernel): `make clean` then `make` with 0 warnings; `make test` exit 0 on 3 consecutive clean runs and once more on the delivered tree, 16–19 s each: 25 pass, 0 fail, 18 pending, 18 not applicable. The 25: 13 tests that inspect files (the 11 earlier ones, with the ELF header and LOAD segment tests rewritten for the higher-half ELF64, plus the `.boot.bss` layout and libgcc tests) and 6 boot tests under each CPU model. ELF64 x86-64, entry `_start` = `0x100020`. 4 LOAD segments: `0x100000`+`0x23f` R-E (Multiboot2 header at file offset `0x1000`, bootstrap code, GDT); `0x101000`+`0x5000` RW (`.boot.bss`: 4 page tables and the 4 KiB boot stack, virtual = physical); `0xffffffff80106000`+`0x1290` R-E and `0xffffffff80108000`+`0x5002` RW, loaded at `0x106000` and `0x108000` (16 KiB kernel stack at `0xffffffff80109000`–`0xffffffff8010d000`). `kmain` is at `0xffffffff80106780`, and the link loads `no-red-zone/libgcc.a`. Under `-cpu qemu64`, at `long_mode_entry` (`0x100160`): CR0 `0x80000011`, CR4 `0x20`, EFER `0x500`, CR3 = `boot_pml4` = `0x101000`, CS `0x08` with flags `00af9b00` (L = 1, D = 0). `info mem` lists exactly `0`–`0x40000000` and `0xffffffff80000000`–`0xffffffffc0000000`, both `rw`. The 16 bytes at `kmain`'s link address, read through the alias, equal the ELF. EDI = `0x36d76289` and ESI = GRUB's EBX (`0x11a440`). Without the debug-exit device the CPU is halted after the `hlt` in `long_mode_halt` (`0x100185`): IF = 0, DS–SS `0x10`, RSP `0x106000`, RDI and RSI zero-extended. Under `-cpu qemu32`: serial carries exactly `PANIC: this CPU has no long mode; VALKRYIE needs an x86_64 CPU` and CR LF, and QEMU exits with status 35. VGA row 0 shows the message in `0x0C` and the rest of the screen is blank. CR0 is `0x11` and EFER 0: paging was never enabled. The message is on VGA without a serial port too; without the device the CPU is halted at `0x1000f7` with IF = 0. `make run`'s configuration prints exactly the one expected line under each model, and QMP reports `running` 1 s later. The recipe itself (`timeout 15 make run QEMU_CPU=qemu64` and `qemu32`, `QEMU_EXTRA='-display none'`) printed `boot: long mode active` and the PANIC line respectively, and QEMU was still running at 15 s (status 124). 16 bugs planted in scratch copies, rerun on the delivered tree, with the failed tests in parentheses. 15 fail `make test`: PD entries without PS (5), PML4[511] not set (1), alias in PDPT_high[511] (1), EFER.LME not set (5), EDI cleared before the far jump (2), the error path exiting with `0x10` (2) or skipping VGA (2), `.boot.bss` executable (1), `-mno-red-zone` dropped from the link line (1), a code descriptor with D = L = 1 (1), DF set before the table zeroing (5), the CPUID check inverted (10, both models), `boot.inc`'s `KERNEL_VIRT_BASE` different from `kernel.ld`'s (1), garbage in RDI's upper half (1), `.boot.bss` loaded 1 MiB above its link address (2). The 16th, `.boot.bss` marked NOLOAD, passes, correctly: ld 2.45 emits the same program headers, so the image does not change. The D = L = 1 bug first went undetected: QEMU runs 64-bit code from that reserved combination and still reports `CS64`. The long-mode test now checks the CS flags. Not run in X.1: the 18 results that need `kmain`, pending under qemu64 and not applicable under qemu32: exit status 33 (1), state at `kmain` entry (3), wrong magic exits 35 (1), debug exit without the device (1), long-mode detection (1), serial boot log (1), boot without serial (1), wrong magic panics (1), panic halts without the device (1), VGA boot screen (4), VGA scrolling (1), VGA without serial (1), magic checked before VGA (1). `make run` with a window: not run |
| X.2 | 64-bit entry into C++: jump to the higher half, kernel stack, `call kmain` (System V registers); `phys_to_virt()` adds the higher-half offset. **Tests:** the 18 pending Day 1 boot-test results pass again under `-cpu qemu64`, with their probes ported to the x86-64 ABI (arguments in registers, 8-byte return addresses) and the expected lines updated where the mode shows: the banner label `x86_64, 64-bit long mode` and the 64-bit `vga:` virtual address. Under `-cpu qemu32` only X.1's bootstrap error tests run: the kernel stops before `kmain`. No test is pending | P0 | Implemented 2026-12-08 on branch `x86_64-migration` (not merged into main); the boot test suite has not been run against it. `long_mode_entry` jumps through an absolute address to `higher_half_entry` (`0xffffffff80106000`). That code sets RSP to the top of the 16 KiB kernel stack (`0xffffffff80109000`–`0xffffffff8010d000`), clears RBP and calls `kmain` (`0xffffffff801067a0`) with the magic in EDI and the boot info in ESI. `phys_to_virt()` uses offset `0xFFFFFFFF80000000` and limit 1 GiB in x86_64 builds; the i686 build for `make check-i686` keeps Day 1's identity below 4 GiB. The X.1 marker line and its 64-bit serial routines are gone. The compile-time tests check each mode's constants, the VGA buffer's virtual address (`0xFFFFFFFF800B8000` on x86_64), the 1 GiB boundary and that the mapped range does not wrap. `make` with 0 warnings; `make check-i686` and `make check-x86_64` pass with `-Werror` (13 headers, 5 compile-time test files each). One headless `make run` under `-cpu qemu64`: serial showed the full boot log from 64-bit C++, each line ending in CR LF: the banner with `x86_64, 64-bit long mode`, `vga: 80x25 text, buffer at phys 0x000B8000, virt 0xFFFFFFFF800B8000`, magic ok, `cpu: long mode present`, `kmain: initialization complete`. QEMU was still running at 15 s. The boot tests are ported to the x86-64 ABI in `tests/boot/boot_test.sh` (`test_long_mode_halt` removed, `kmain` entry state now also checks RBP = 0). Not run: `make test` (so the ported boot tests and the **Tests** above are unconfirmed), the VGA screen contents, a boot under `-cpu qemu32` |

**Exit criteria:** an ELF64 kernel with `kmain` at `0xFFFFFFFF801…`; the banner appears on VGA and serial from 64-bit C++; `make test` passes with no pending test.

## Day 2 — Kernel initialization, terminal output, foundational kernel services

| ID | Task | P | Status |
|---|---|---|---|
| 2.1 | Kernel logger with formatting (`%s %c %d %u %x %p`) fanned out to sinks | P0 | Not started |
| 2.2 | VGA console: console abstraction over the 1.6 driver (the hardware cursor moved into 1.6) | P0 | Not started |
| 2.3 | Multiboot2 parser: memory map, cmdline, bootloader name, framebuffer, modules; print the memory map | P0 | Not started |
| 2.4 | `panic()` / `VALK_ASSERT` with register dump | P0 | Not started |
| 2.5 | Kernel GDT replacing the boot GDT | P0 | Not started |
| 2.6 | IDT + exception stubs 0–31 (report and halt) | P0 | Not started |
| 2.7 | PIC remap to 32–47, all lines masked; IRQ registration and dispatch | P0 | Not started |
| 2.8 | Host unit-test harness (`tests/unit/`) covering formatting and string utilities | P1 | Not started |

**Exit criteria:** the banner and memory map appear on VGA and serial; a deliberate `ud2` reports #UD and halts with no triple fault.

## Day 3 — Keyboard driver, framebuffer output, interactive terminal

| ID | Task | P | Status |
|---|---|---|---|
| 3.1 | PS/2 keyboard on IRQ1: scancode set 1, Shift/Ctrl/Caps, US layout, event ring buffer | P0 | Not started |
| 3.2 | Multiboot2 framebuffer request (1024×768×32) + framebuffer driver (pitch/format aware) | P0 | Not started |
| 3.3 | 8×16 bitmap font (license recorded) + framebuffer text console | P0 | Not started |
| 3.4 | Console backend switch VGA → framebuffer; serial mirror kept | P0 | Not started |
| 3.5 | Interactive terminal: echo, backspace, enter, scrolling | P0 | Not started |
| 3.6 | Fall back to VGA text if GRUB provides no framebuffer | P1 | Not started |

**Exit criteria:** text typed in the QEMU window appears on the framebuffer console, and serial mirrors the output.

## Day 4 — Basic physical memory management, CPU exceptions, interrupt handling

| ID | Task | P | Status |
|---|---|---|---|
| 4.1 | PMM bitmap allocator; reserve low 1 MiB, kernel, boot info, modules, framebuffer | P0 | Not started |
| 4.2 | PIT at 100 Hz: tick counter, uptime, `sleep_ms` | P0 | Not started |
| 4.3 | Full exception reports: names, error codes, #PF CR2 decode, RIP/RSP | P0 | Not started |
| 4.4 | TSS + IST1 stack for #DF | P1 | Not started |
| 4.5 | VMM: map/unmap 4 KiB pages, direct map at `0xFFFF800000000000` | P1 | Not started |
| 4.6 | Kernel heap (first-fit) + `operator new/delete` | P1 | Not started |
| 4.7 | Host unit tests for the PMM bitmap and the heap | P1 | Not started |

**Exit criteria:** reported total and free memory match QEMU `-m`; an allocate/free stress test passes; a deliberate #PF reports the faulting address.

## Day 5 — Custom command-line shell and system commands

| ID | Task | P | Status |
|---|---|---|---|
| 5.1 | System service API (`include/sys/`) used by `userspace/` | P0 | Not started |
| 5.2 | Line editor, tokenizer, command table | P0 | Not started |
| 5.3 | Commands: `help clear echo version meminfo uptime cpuinfo reboot halt` | P0 | Not started |
| 5.4 | History (↑/↓) and cursor movement (←/→) | P1 | Not started |
| 5.5 | VFS + ramfs + initrd (USTAR module) → `ls`, `cat` | P1 | Not started |
| 5.6 | `date` via CMOS RTC | P1 | Not started |
| 5.7 | Kernel threads + round-robin scheduler; `ps` | P1 | Not started |

`reboot` uses the keyboard-controller reset (`0x64 ← 0xFE`). `halt` uses QEMU's ACPI
port (`0x604 ← 0x2000`); that only works in QEMU, and real ACPI is P2.

**Exit criteria:** every P0 command demonstrated in QEMU; unknown commands report an error; 100+ consecutive commands run without corruption.

## Day 6 — Basic graphical environment and desktop interface

| ID | Task | P | Status |
|---|---|---|---|
| 6.1 | UI mockup (Claude Design): palette, layout, metrics | P0 | Not started |
| 6.2 | Surface + primitives: fill, rect, line, blit, text, clipping | P0 | Not started |
| 6.3 | Desktop: wallpaper, taskbar with uptime/clock, terminal window hosting the shell | P0 | Not started |
| 6.4 | Double-buffered compositor (back buffer from contiguous PMM frames) | P1 | Not started |
| 6.5 | Window manager: z-order, focus, decorations, keyboard window switching | P1 | Not started |
| 6.6 | PS/2 mouse, cursor, window dragging | P1 | Not started |
| 6.7 | Second application window (system monitor) | P2 | Not started |

**Exit criteria:** the desktop renders at the reported resolution and the shell is usable in the terminal window.

## Day 7 — Integration, testing, debugging, documentation, bootable ISO

| ID | Task | P | Status |
|---|---|---|---|
| 7.1 | Boot test suite covers each subsystem milestone (`make test`) | P0 | Not started |
| 7.2 | Bug bash: every command, sustained typing, long uptime | P0 | Not started |
| 7.3 | Release ISO from a clean checkout (`make clean iso`) | P0 | Not started |
| 7.4 | Docs: README status, architecture deviations, known limitations | P0 | Not started |
| 7.5 | Demo script | P1 | Not started |
| 7.6 | UEFI boot via OVMF | P2 | Not started |

**Exit criteria:** a fresh clone plus the documented commands produce an ISO that boots in QEMU to the shell and desktop.

---

## Feature classification

| Priority | Features |
|---|---|
| **P0** | Multiboot2 boot into a 32-bit kernel · x86_64 migration (long-mode switch, higher-half kernel) · serial log · VGA text and framebuffer consoles · GDT/IDT/exceptions · PIC + PIT · PS/2 keyboard · PMM · in-kernel shell with system commands · basic desktop with terminal window · bootable ISO · headless boot test |
| **P1** | TSS/IST · VMM + direct map · kernel heap · kernel threads + preemptive scheduler · VFS + ramfs + initrd · shell history/editing, `ls`/`cat`/`date`/`ps` · double buffering · window manager · PS/2 mouse · host unit tests |
| **P2** | Ring 3 processes, `int 0x80` syscalls, ELF loader · per-process address spaces · ATA PIO + FAT16 · APIC · UEFI boot · second GUI app |
| **Out of scope** | SMP, networking, USB, sound, full ACPI, swap, dynamic linking, real-hardware validation, security hardening |

Realistic outcome for 7 days: all P0 items and some P1 items. P2 items are
listed so the architecture leaves room for them, not as commitments.

## Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Cross-compiler build fails or is slow | Blocks Day 1 | `make CROSS=` fallback to host GCC with identical flags |
| Triple fault during the long-mode switch (migration) | No output | `make run QEMU_EXTRA="-d int,cpu_reset"`, `-no-reboot`, early serial, GDB |
| GDB confused by the 32→64-bit mode change | Slower debugging | Verified in X.1: `hbreak` on `_start` and then on `long_mode_entry` works in one session. GDB takes x86-64 from the ELF and decodes the 32-bit bootstrap as 64-bit code (absolute operands shown as RIP-relative): `set architecture i386` to disassemble it |
| GDB and a 32-bit kernel under `qemu-system-x86_64` disagree on register size. Confirmed in 1.3: "Remote 'g' packet reply is too long (expected 312 bytes, got 608 bytes)" | Slower debugging | `set architecture i386:x86-64` before loading the ELF; `make debug` prints the full command. Verified in 1.3: breakpoints, symbols, source lines and `$eax` work |
| The 32-bit link needs a libgcc helper (no 32-bit libgcc is installed) | Link error | Closed in X.1: Day 1 needed no helper, and the x86_64 kernel links the no-red-zone libgcc |
| The migration slips into Day 2 | GDT/IDT/interrupt code written twice | Migrate before 2.5; `make check-x86_64` keeps the C++ portable until then |
| GRUB does not set a framebuffer mode | Day 3 blocked | Check the Multiboot2 tag; VGA text fallback (3.6) |
| The VGA driver relies on the colour text mode that the BIOS and GRUB leave behind (1.6); a framebuffer request (3.2) ends it | VGA output lost; serial still works | 2.3 reads the Multiboot2 framebuffer tag; 3.4 switches the console to the framebuffer when one is granted |
| GUI scope overruns | Weak demo | P0 desktop is static and keyboard-driven; mouse and WM are P1 |
| Builds slow on `/mnt/c` | Slow iteration | Resolved 2026-12-06: the canonical repo is on ext4 (`/home/moksh/VALKRYIE-OS`) |

## Changelog

- 2026-12-08 — Task X.2 implemented on branch `x86_64-migration` (not merged; boot test suite not run). The bootstrap jumps to the higher half, sets up the 16 KiB kernel stack and calls the C++ `kmain` with the x86-64 System V convention. `phys_to_virt()` translates to the higher-half alias of the 1 GiB boot mapping, and the compile-time tests check each mode's mapping (`make check-i686` and `make check-x86_64` pass). A headless `make run` under `-cpu qemu64` printed the full boot log from 64-bit C++, including the 64-bit banner and the VGA buffer at `0xFFFFFFFF800B8000`. The boot tests are ported to the x86-64 ABI but not yet run.
- 2026-12-08 — Task X.1 done on branch `x86_64-migration` (not merged). The kernel is built for x86_64 (`-mno-red-zone -mcmodel=kernel`, `nasm -f elf64`, the no-red-zone libgcc) and linked in the higher half. In `kernel.ld`, `.multiboot2`, `.boot` and `.boot.bss` are at virtual = physical, and the rest at `0xFFFFFFFF80000000` + physical. `_start` (`boot/entry32.asm`) keeps the Multiboot2 values in EDI/ESI and checks for long mode with CPUID. It then builds the 1 GiB identity and higher-half boot mapping with 2 MiB pages, enables PAE, EFER.LME and paging, loads a 64-bit GDT and far-jumps to `long_mode_entry` (`boot/entry64.asm`). Until X.2, `long_mode_entry` prints `boot: long mode active` and halts. Without long mode, the bootstrap shows an error on VGA and serial and exits with status 35. The constants the two files share are in `boot/boot.inc`. `make test`: 25 pass, 0 fail, 18 pending (they need `kmain`, X.2), 18 not applicable (`qemu32`). A planted bug showed that QEMU accepts a 64-bit code descriptor with D = 1, so the long-mode test now checks the CS flags.
- 2026-12-08 — Plan revised for the migration. X.1 cannot keep the Day 1 boot tests running: `kmain` is called only from X.2, and under `-cpu qemu32` the migrated kernel stops before `kmain` by design. X.1 reports the 18 boot-test results that need `kmain` as pending; X.2 ports them to the x86-64 ABI and brings them back under `qemu64`. The X.1 and X.2 rows now list their tests. The work happens on the branch `x86_64-migration`; `main` keeps the Day 1 kernel (tag `day1-32bit`) until X.2 passes with nothing pending.
- 2026-12-07 — Task 1.7 done: GRUB and QEMU integration. `make run` and `make debug` take the CPU model from `QEMU_CPU`. `make test` runs every boot test under each model in `TEST_CPUS` (`qemu64 qemu32`) and rejects unknown models. Two new tests: the ISO holds the built kernel and `grub.cfg` byte for byte, and `make run`'s QEMU configuration prints exactly the boot log, writes nothing to stderr and leaves the VM running. A planted triple fault showed that a live QEMU process proves nothing under `-no-reboot -no-shutdown`: QEMU stops the VM but keeps running. The test now reads the run state through QMP. `make test`: 51 tests, all passing. The Day 1 exit criteria are met; 1.8 (P1) is open.
- 2026-12-07 — Task 1.6 done: VGA text output, with the boot screen confirmed by you in the `make run` QEMU window. New driver (`include/drivers/vga_text.hpp`, `drivers/vga/vga_text.cpp`): `TextGrid` holds the screen logic (cursor, wrap, scrolling, colours) in `constexpr` code that 60 compile-time tests run in both modes; `TextDisplay` runs it on the mapped buffer with 16-bit volatile accesses and drives the hardware cursor (CRTC `0x3D4/0x3D5`, moved here from 2.2). The early log now writes to serial and VGA (`log::attach_vga`, `log::set_vga_color`). `kmain` order: serial, Multiboot2 magic check, VGA through `phys_to_virt()`, banner, boot log. A wrong magic panics before the display is touched, with the 1.5 serial log unchanged. `make test`: 31 tests, all passing.
- 2026-12-07 — Task 1.5 done: the kernel logs to COM1. New 16550 UART driver (`drivers/serial/uart16550.cpp`: 115200 8N1, polled, loopback self-test, bounded waits), early log (`kernel/core/log.cpp`: CR LF line ends, hex and decimal output; off if no UART answers, without stopping the boot), C runtime `memcpy/memmove/memset/memcmp` (`kernel/core/mem.cpp` over the constexpr routines in `include/lib/bytes.hpp`), `include/lib/` `StringView` and integer formatting with compile-time tests, and a minimal `valk::core::panic()` (`kernel/core/panic.cpp`: interrupts off, `PANIC: <message>` on the log, failure status through isa-debug-exit, halt; the register dump comes in 2.4). `kmain` logs each step, and a wrong Multiboot2 magic now goes through `panic()`. `make test`: 23 tests, all passing.
- 2026-12-06 — Task 1.4b done: x86_64 preparation, still without long mode. The Makefile splits the C++ flags into shared flags, `CXXFLAGS_I686` and `CXXFLAGS_X86_64`. New `make check-x86_64` (kernel sources to objects, every header on its own and the compile-time tests, with the x86_64 flags, never linked) and `make check-i686` (headers and compile-time tests with the kernel's flags) run first in `make test`. New `include/memory/address.hpp` (`PhysAddr` 64-bit, `VirtAddr` pointer-sized, explicit only) and `include/memory/phys_map.hpp` (`constexpr phys_to_virt()` that returns a status; Day 1 identity below 4 GiB). New `include/arch/x86/cpuid.hpp`; `kmain` records long-mode support in `valk::core::cpu_long_mode`. New `tests/compile/` with 69 `static_assert`s. `make test`: 17 tests, all passing. Decided: drivers get mapped memory from core and do not call `phys_to_virt()` (ARCHITECTURE.md §7; 1.6 row updated); `include/memory/` may cast integers to pointers (CLAUDE.md rule 6).
- 2026-12-06 — Task 1.4a done: `_start` sets up a 16 KiB stack, a flat boot GDT and the segment registers, clears EFLAGS and calls the C++ `kmain(magic, boot_info)`. `kmain` checks the Multiboot2 magic and reports through the new `isa-debug-exit` driver (status 33 for success, 35 for failure). `make test`: 13 tests, all passing; the handoff test now compares the code at `_start` with the kernel file. `.gitignore` fix: the core-dump pattern `core` also matched the `kernel/core/` directory, which hid the new `kmain` sources from Git; it now ignores only dump files (`core`, `core.<pid>`).
- 2026-12-06 — Task 1.3 done: Multiboot2 header, 32-bit `_start` that halts, 32-bit build (`-m32 -march=i686`, `nasm -f elf32` with `-Werror`, `elf_i386`, no libgcc), and `make test` with 6 headless boot tests, all passing. `kernel.ld` no longer declares PHDRS, because empty segments were emitted at address 0. GDB needs `set architecture i386:x86-64` with the 32-bit kernel; `make debug` prints the command.
- 2026-12-06 — Plan revised: the first kernel runs in 32-bit protected mode with paging off (ARCHITECTURE.md §12). Day 1 re-scoped: 1.4 split into 1.4a (32-bit entry) and 1.4b (x86_64 preparation, no long mode); the C++ runtime folded into 1.5; VGA text output moved into 1.6 (2.2 keeps the cursor and console abstraction). x86_64 migration tasks X.1–X.2 added between Day 1 and Day 2. The Phase 0 environment docs were committed separately beforehand.
- 2026-12-06 — Day 1 tasks 1.1 and 1.2 done: Ubuntu packages installed; `x86_64-elf` toolchain (GCC 15.2.0, binutils 2.45) built with signatures checked; `make check-toolchain` and a QEMU/GRUB/GDB smoke test pass. Canonical repo moved to `/home/moksh/VALKRYIE-OS`; CLAUDE.md and ENVIRONMENT.md updated. No kernel code yet.
- 2026-12-05 — Phase 0: repository structure, build configuration (Makefile, linker script, GRUB config, toolchain script), architecture, roadmap, environment audit. No kernel code yet.
