# VALKRYIE OS — Architecture

> **Status: design baseline (Phase 0), revised 2026-12-06 for the 32-bit-first
> decision (§12).** Nothing here is implemented unless [ROADMAP.md](ROADMAP.md)
> marks it *Done*. Each section separates the **7-day prototype** scope from the
> longer-term **target** design. Sections 4–11 describe the x86_64 kernel that
> exists after the migration in §12. As of 2026-12-19 they describe **VALKRYIE OS
> 0.2.0**, the code through ROADMAP 9.8 (release build: [RELEASE.md](RELEASE.md)),
> as of 2026-12-21 also Phase 10, hardware discovery and device management
> (ROADMAP 10.1–10.10: §5, §7, §9, §10), and as of 2026-12-22 Phase 11, the
> storage drivers (ROADMAP 11.1–11.10: §4, §7, §8), neither of which is in a
> release yet.

## Key decisions

| Area | Decision | Rationale |
|---|---|---|
| CPU | 32-bit protected mode for the first kernel (Day 1), then x86_64 long mode (§12); single CPU (BSP only) | The fewest moving parts for the first boot. SMP does not fit the 7-day window |
| Kernel model | Monolithic; freestanding C++20 + NASM | All subsystems share one address space: simplest to build and debug |
| Boot | GRUB 2 → Multiboot2 → **32-bit** entry `_start` → `kmain`. After the migration, our own long-mode switch runs before `kmain` | Multiboot2 (BIOS path) enters in 32-bit protected mode with paging off. GRUB does **not** provide a 64-bit entry, so the migration adds paging and long mode to `boot/` |
| Kernel placement | Day 1: linked and loaded at 1 MiB, paging off. x86_64: loaded at 1 MiB physical, linked at `0xFFFFFFFF80000000` | Day 1 needs no paging. The x86_64 address is required by `-mcmodel=kernel` and leaves the lower half free for user space |
| Firmware | BIOS (SeaBIOS in QEMU) first; UEFI (OVMF in QEMU) through GRUB x86_64-efi since ROADMAP 7.6, same kernel entry (§3) | VGA text mode is available for early output on BIOS; UEFI needs the framebuffer |
| Interrupt controller | 8259 PIC remapped to vectors 32–47, plus the 8254 PIT. Since ROADMAP 10.4 the local APIC is on in virtual-wire mode for MSI and MSI-X; the I/O APICs are described (MADT), not used | Minimal and well documented. Moving the lines to the I/O APIC would change every driver's interrupt path; MSI needs only the local APIC |
| Device discovery | Since Phase 10: ACPI tables (RSDP from Multiboot2), PCI enumeration (mechanism #1, or ECAM from the MCFG), one device registry for every bus, drivers bound by match tables | No AML interpreter: the fixed hardware and the tables' static data only (§7) |
| Storage controllers | Since Phase 11: VirtIO block (modern PCI transport, split virtqueue) and AHCI (SATA disks, no NCQ) beside the ATA PIO driver; DMA only into driver-owned bounce buffers below 4 GiB; requests queued asynchronously, completed by MSI-X, MSI or INTx, polled at boot; device memory above 4 GiB mapped uncached | A device that finishes late can never write into a caller's freed memory; one request engine serves both drivers (§7) |
| Networking | Since Phase 12: one NIC driver (Intel 8254x) behind a frame-level device interface that copies; an IPv4 stack in the core layer with one thread, a fixed packet pool and its state guarded with interrupts off; sockets owned by processes, reached by system calls 24–33 (§7, §9) | Copies keep a late device out of the stack's memory. One CPU and short critical sections need no finer locks |
| Output | Serial COM1 → VGA text → linear framebuffer | Serial is always available and can be scripted for automated tests |
| C++ runtime | No exceptions, RTTI, global constructors, thread-safe statics or libstdc++. libgcc only in its no-red-zone build (§12) | No hosted runtime exists in the kernel. The linker script rejects global constructors |
| Testing | Host unit tests for pure logic, plus headless QEMU boot tests (serial markers + `isa-debug-exit`) | Results can be reproduced without a display |

## 1. Overall architecture

```mermaid
flowchart TB
    subgraph US["User space: ring 3 (since 8.4: flat demonstration programs; target P2)"]
        APPS["Applications"]
        ULIB["Syscall wrapper library"]
    end
    subgraph KS["Kernel space: ring 0"]
        SVC["System services: shell, desktop session<br/>(prototype: run in ring 0 via the service API)"]
        SYS["System call interface: int 0x80 and SYSCALL"]
        subgraph CORE["Core kernel"]
            MM["Memory: PMM, VMM, heap"]
            INT["Interrupts: IDT, exceptions, IRQs"]
            PROC["Processes: tasks, scheduler"]
            VFS["VFS + ramfs; volumes (9.1)"]
            STO["Storage: block device registry (9.1)"]
            GFX["Graphics: compositor, window manager"]
        end
        DRV["Device drivers: serial, VGA, framebuffer,<br/>PS/2 keyboard and mouse, PIT, RTC;<br/>block devices: RAM disk (9.1)"]
        HAL["Hardware abstraction, arch x86:<br/>CPU control, port I/O, MSRs, GDT/TSS, paging primitives"]
    end
    HW["Hardware: QEMU x86_64 machine"]
    APPS --> ULIB --> SYS --> CORE
    SVC --> CORE
    CORE --> DRV --> HAL --> HW
    HW -. "IRQs and exceptions" .-> INT
```

**Layering rule:** dependencies point downward only: services → core → drivers → HAL.
Drivers never call services. Hardware events enter through the IDT and are
dispatched to handlers that core and drivers have registered. The one exception
is `panic()` and `VALK_ASSERT` (§2): every layer may use them.

| Space | Contains | Prototype | Target |
|---|---|---|---|
| Hardware abstraction | `include/arch/x86/` inline primitives, GDT/TSS, CR/MSR access | ✔ | ✔ |
| Kernel space | `boot/`, `kernel/`, `drivers/`, `filesystem/`, `gui/` | ✔ | ✔ |
| System calls | `int 0x80` gate (DPL 3) and `SYSCALL`, register ABI (§9) | service API only (direct calls); the gate since 8.4; since 8.5A a dispatcher with six calls behind both entries, demonstrated 2026-12-13 by eight ring-3 programs; since 8.5B a ring-3 C++ library over them (`valk::ulib`); since 9.6 ten calls, with files | ✔ |
| System services | shell (`userspace/shell`), desktop session | ring 0 | ring 3 |
| User space | ELF64 processes with private address spaces | since 8.4: ring-3 flat programs on private address spaces, no ELF yet; since 8.5B C++ applications on the user-space library and runtime, embedded in the kernel image; since 8.6 static ELF64 executables loaded from the VFS (the initrd's `/bin`) by the ELF loader | ✔ |
| Graphical interface | `gui/` compositor + desktop | ring 0 | compositor in kernel, apps in ring 3 |

### Source layout

| Directory | Contents |
|---|---|
| `boot/` | Multiboot2 header, 32-bit entry `_start`, `grub.cfg`; the long-mode switch from the migration (§12) |
| `kernel/core/` | `kmain`, init order, panic/assert and the register dump (2.4, §2), logging, C++ runtime support (`mem*`, `__cxa_pure_virtual`), GDT/TSS |
| `kernel/console/` | Text console and its screen backends: VGA text (2.2), framebuffer (3.3) (§7) |
| `kernel/boot/` | Boot information: the Multiboot2 parser's kernel side (2.3, §3). The parser itself and the protocol constants are in `include/boot/` |
| `kernel/terminal/` | The terminal, the kernel's line discipline: prompt, line editing and history on the console (3.5, 5.2, 5.4, §7). The line editor and the history are in `include/terminal/` |
| `kernel/memory/` | PMM (4.1), VMM/paging (4.5), kernel heap (4.6), kernel image ranges, thread stacks (5.7), address spaces (8.2), checked copies to and from user memory (8.5A) (§4, §9); device memory above 4 GiB, mapped uncached (`mmio.cpp`, 11.1, §4) |
| `kernel/time/` | The system tick on the PIT: ticks, uptime, `sleep_ms`, the scheduler's tick hook (4.2, §7) |
| `kernel/interrupts/` | IDT, ISR stubs (NASM), exception handlers, PIC, IRQ dispatch; routing of ring-3 faults and `int 0x80` (8.4); the `SYSCALL` entry stub (NASM) and its MSR setup (8.5A); the local APIC and the I/O APIC probe (`apic.cpp`), MSI vectors (`msi.cpp`), shared IRQ lines (`irq.cpp`) (10.4, §5) |
| `kernel/process/` | The process manager and its process control blocks (8.1), kernel threads, the round-robin scheduler, the context switch (NASM) (5.7, §6); ring 3: user context, fault handler, flat-program loader (8.4, §9), the table of applications embedded in the kernel image (8.5B, §9) |
| `kernel/syscall/` | The system-call layer (8.5A, §9): the frame adapter, the dispatcher table, the calls, the counters and the demonstration runners (8.5A, 8.5B). The ABI is `include/syscall/abi.hpp` |
| `kernel/exec/` | The ELF loader (8.6, §9): executables from the VFS into processes of their own, its compile-time checks and its demonstration runner. The parser is the constexpr `include/exec/elf.hpp` |
| `kernel/storage/` | The block device registry, the RAM disk factory and the block device demonstration runner (9.1, §7); the ATA disk setup (the two channels, their sleeping locks, the boot-time probe and registration) and the ATA demonstration runner (9.2, §7); the storage I/O manager, the partition registry, the MBR parser's `static_assert`s and the I/O demonstration runner (9.3, §7); the FAT32 demonstration runner (9.4, §8). Interfaces in `include/storage/` |
| `kernel/net/` | The network stack (Phase 12, §7): packet pool, interfaces, loopback and the `net` thread (`core.cpp`), `arp.cpp`, `ip.cpp` (IPv4, ICMP), `udp.cpp`, `tcp.cpp`, `dhcp.cpp`, `dns.cpp`, `socket.cpp`, compile-time checks (`net_checks.cpp`). The constexpr wire formats are `include/net/wire.hpp` and `dns.hpp`, addresses as text `include/lib/inet.hpp` |
| `kernel/services/` | The system service API's kernel side (5.1, §9): console, system, file and thread services; since 9.4 the file services also mount, unmount, remove and truncate, since 9.5 rename, report metadata, set attributes and sync; since 9.6 the open files of each process, `open_files.cpp` (§8) |
| `kernel/acpi/` | ACPI (10.5, 10.6, §7): table discovery and parsing (`acpi.cpp`), the fixed hardware: ACPI mode, S5, the reset register, the PM timer, the SCI and the power button (`power.cpp`); the parsers' compile-time checks (`acpi_checks.cpp`). The constexpr parsers are `include/acpi/tables.hpp` and `aml.hpp` |
| `kernel/pci/` | PCI (10.1–10.4, §7): configuration access, mechanism #1 or ECAM (`config.cpp`), the enumeration and the table of functions (`enumerate.cpp`), MSI-X, MSI and shared INTx (`interrupts.cpp`), compile-time checks (`pci_checks.cpp`). The format and the names are `include/pci/config.hpp` and `ids.hpp` |
| `kernel/devices/` | The device registry and the driver framework's kernel side (10.7, 10.8, §7): the records (`registry.cpp`), PCI binding, the PciDevice given to drivers (since 11: BARs above 4 GiB, waits for completions, disks), attach and detach (`pci_devices.cpp`), the ACPI-described and block devices (`discovery.cpp`), the system drivers and the driver table (`system_drivers.cpp`) |
| `drivers/` | One subdirectory or file pair per device. `drivers/block/` (9.1, §7): the block device interface's common checks, the RAM disk and the request checks' `static_assert`s; the partition device, a window of a parent device (9.3); the asynchronous request engine of the DMA drivers (`request_queue.cpp`, 11.6). `drivers/ata/` (9.2, §7): the ATA/IDE PIO driver and the `static_assert`s on its constexpr protocol helpers (`include/drivers/ata_identify.hpp`). `drivers/edu/` (10.7, §7): the QEMU edu device's driver, on the driver framework (`include/drivers/driver.hpp`). `drivers/virtio/` (11.2–11.5, §7): the VirtIO PCI transport, the split virtqueue, the block driver and the protocol's `static_assert`s (`include/drivers/virtio/`). `drivers/ahci/` (11.8–11.9, §7): the AHCI driver and its `static_assert`s (`include/drivers/ahci.hpp`) |
| `filesystem/` | VFS, ramfs, initrd unpacking (5.5, §8); volumes, the file systems' view of a block device (9.1, §8); mount points and the VFS lock in `vfs.cpp`, the mount layer `mounts.cpp` and the FAT32 driver `filesystem/fat32/` with its format checks (9.4, §8); the sector cache `sector_cache.cpp`, mount policies, rename and metadata (9.5, §8). The path logic, the USTAR reader, the FAT32 on-disk format and the access rules (`access.hpp`) are constexpr headers in `include/fs/` |
| `gui/` | Surfaces and drawing primitives, icons, font (8×16, 3.3), display (double buffering), window manager, terminal window, desktop (Day 6, §10) |
| `userspace/` | Shell (`userspace/shell/`, 5.2–5.5) and the graphical applications `userspace/monitor/` and `userspace/about/` (6.7). May only include `include/sys/` (the service API) and the header-only `include/lib/`. `userspace/ring3/`: ring-3 programs in NASM that use only the system calls, the system-call demonstration (8.5A, §9); the kernel embeds them as data. `userspace/lib/` and `userspace/apps/` (8.5B, §9): the ring-3 user-space library and the C++ applications built on it, compiled and linked apart from the kernel (never in its sources), which embeds the applications' flat binaries. `userspace/programs/` (8.6, §9): standalone ELF64 programs on the same library, linked by `linker/user_elf.ld` and stored in the initrd's `/bin`, never in the kernel image |
| `initrd/` | The initrd's files; `make iso` packs them, with the ELF programs as `bin/` (8.6), into a USTAR archive (§8) |
| `include/` | Public cross-module headers: `arch/x86/`, `lib/` (freestanding utilities), `sys/` (service API), `memory/` (address types and `phys_to_virt()`, §4), `user/` (the ring-3 user-space library, 8.5B, §9), `exec/` (the ELF format and loader, 8.6, §9), `storage/` (the block device registry and RAM disk factory, 9.1, §7), other `<module>/` interfaces; the block device interface and the RAM disk are driver interfaces in `drivers/` (9.1, §7) |
| `linker/` | `kernel.ld` (memory layout and section rules); `user.ld` (a ring-3 application's flat layout, 8.5B, §9); `user_elf.ld` (a ring-3 ELF executable's segments, 8.6, §9) |
| `tests/` | Host unit tests (`tests/unit/`), compile-time tests (`tests/compile/`) and QEMU boot tests (`tests/boot/`) |

Module-private headers live next to their `.cpp`. Only interfaces used by other modules go in `include/`.

## 2. Kernel architecture

- **Monolithic, single address space.** Subsystems are C++ namespaces (`valk::mm`,
  `valk::intr`, `valk::proc`, `valk::fs`, `valk::gfx`, `valk::drivers`) that talk
  through plain function and class interfaces. There is no IPC inside the kernel.
- **Explicit initialization.** There are no global constructors. `kmain` calls each
  subsystem's `init()` in dependency order (§3), and every step logs its result over serial.
- **Error model.** Recoverable errors return a status value (`[[nodiscard]]`).
  Broken invariants stop the kernel through `panic(message)` or
  `VALK_ASSERT(condition)` / `VALK_ASSERT(condition, message)`. Nothing fails silently.
- **Panic (ROADMAP 2.4).** `include/core/panic.hpp`, `include/core/assert.hpp`,
  `kernel/core/panic.cpp`. In order:
  1. Capture the registers (`arch::capture_registers()`,
     `include/arch/x86/registers.hpp`), then `cli`. RFLAGS is read before the
     `cli`, so it shows whether interrupts were on.
  2. Write the report to every log sink. The headline `PANIC: <message>` is in
     the error colour on the console. A failed assertion with a message adds its
     condition. Then come the source location of the call and the register dump
     (`core::dump_registers()`, `include/core/register_dump.hpp`): RIP, RSP and
     RBP; the 16 general registers; RFLAGS; CR0, CR2, CR3 and CR4; and the segment
     selectors, all in full-width hexadecimal on 8 lines of at most 71 columns.
     The report ends with `System halted.`
  3. Flush the sinks, report failure through isa-debug-exit (QEMU exit status 35)
     and halt in a `cli; hlt` loop: an NMI resumes after `hlt` and finds the next one.

  ```
  PANIC: <message>
    at <file>:<line>, in <function>
    RIP=<16 hex digits>  RSP=…  RBP=…
    …                                   (7 more register lines)
    System halted.
  ```

  The compiler fills in the location: `lib::SourceLocation`
  (`include/lib/source_location.hpp`) is a default argument built from
  `__builtin_FILE`, `__builtin_LINE` and `__builtin_FUNCTION`, which GCC
  evaluates at the call site. For a software panic, the dump describes the call:
  RIP is the return address into the caller, and RSP and RBP are the caller's,
  read through the frame pointer (the kernel is built with
  `-fno-omit-frame-pointer`). The other general registers hold their values at
  `panic()`'s entry, so the caller-saved ones mostly hold its arguments. The CPU
  exception handlers (ROADMAP 2.6) call `panic_with_registers()` with the state
  that their stub saved, so their dump shows the interrupted code. Every panic
  halts the CPU in that function.

  A panic while the report is being written (in a sink, say) prints one line,
  `PANIC: nested panic: <message>`, without registers. A third stops without
  output. The depth is a plain counter: interrupts are off and there is one CPU.

  `VALK_ASSERT` is always on. When the condition holds, the cost is the condition
  and one branch. The failure path is a cold, out-of-line call. A check that
  fails during constant evaluation is a compile error. `core/panic.hpp` and
  `core/assert.hpp` are the exception to the layering rule (§1): a broken
  invariant must stop the kernel wherever it is found. Both headers declare entry
  points only and depend on nothing above `lib/`.
- **Concurrency (prototype).** There is one CPU, and interrupts are the only source
  of concurrency. Critical sections use an RAII `InterruptGuard` that saves and
  restores RFLAGS.IF (`arch::InterruptGuard`, `include/arch/x86/cpu.hpp`, since
  ROADMAP 2.7). IRQ handlers only enqueue work into single-producer
  single-consumer ring buffers.

## 3. Boot sequence

**Day 1: 32-bit kernel (§12), tag `day1-32bit`.**

```mermaid
sequenceDiagram
    participant FW as BIOS
    participant G as GRUB 2
    participant B as boot/ _start (32-bit)
    participant K as kmain (32-bit C++)
    FW->>G: load from ISO via El Torito
    G->>G: read grub.cfg, load ELF PT_LOAD segments at physical addresses
    G->>B: jump to _start: 32-bit PM, paging off, IF=0, EAX=magic, EBX=boot info
    B->>B: set boot stack, load flat GDT, reload segment registers
    B->>K: call kmain(magic, boot info), arguments on the stack
    K->>K: serial, check magic 0x36D76289, VGA, banner and boot log, signal completion, halt
```

**After the x86_64 migration**, `_start` switches to long mode before it calls `kmain`.
ROADMAP X.1 implements the steps up to the far jump (`boot/entry32.asm`), X.2 the
rest (`boot/entry64.asm`). `long_mode_entry`, still identity-mapped, reloads the data
segments and jumps through an absolute address to `higher_half_entry` at the kernel's
link address. That code loads RSP with the top of the 16 KiB kernel stack (in
`.bss`, 16-byte aligned), clears RBP so that frame-pointer backtraces end there, and
calls `kmain`. From the first instructions of `_start`, EDI holds the Multiboot2
magic and ESI the boot-information address. They are the first two arguments in the
x86-64 System V ABI, and every bootstrap routine preserves them.

```mermaid
sequenceDiagram
    participant FW as BIOS
    participant G as GRUB 2
    participant B as boot 32-bit
    participant L as boot 64-bit
    participant K as kmain
    FW->>G: load from ISO via El Torito
    G->>G: read grub.cfg, load ELF PT_LOAD segments at physical LMAs
    G->>B: jump to _start: 32-bit PM, paging off, IF=0, EAX=magic, EBX=boot info
    B->>B: set boot stack, CPUID long-mode check (fatal if missing)
    B->>B: build PML4, PDPTs, PDs: identity 0-1 GiB, higher-half alias 0-1 GiB, direct map 0-4 GiB, 2 MiB pages
    B->>B: CR4.PAE=1, CR3=PML4, EFER.LME=1, CR0.PG=1
    B->>L: lgdt 64-bit GDT, far jump to 64-bit code segment
    L->>L: reload data segments, jump to higher half, switch to kernel stack
    L->>K: call kmain with magic and boot-info physical address
    K->>K: initialize subsystems in order, then enable interrupts
```

**Machine state at `_start`** (Multiboot2 specification, i386 entry):

| State | Value | Consequence |
|---|---|---|
| EAX / EBX | `0x36D76289` / boot information physical address (8-byte aligned) | Verify magic, then pass both to `kmain` |
| CR0 | PE=1, PG=0 | Day 1: paging stays off. x86_64: we build page tables and enable paging |
| CS, DS, ES, SS | Flat 32-bit segments | Load our own GDT before using segments |
| GDTR / IDTR | Undefined | `_start` loads a flat GDT before any segment register is reloaded; interrupts stay off until the IDT exists |
| ESP | Undefined | Set a boot stack immediately |
| EFLAGS | IF=0, VM=0 | Interrupts stay disabled until `sti` in `kmain` |

**x86_64 boot mapping (migration only).** Day 1 uses no paging (§12). Long mode
cannot run without paging, the x86_64 kernel is linked at `0xFFFFFFFF80000000`, and
the instructions right after paging is turned on still execute at their physical
addresses. So the bootstrap maps physical 0–1 GiB twice with 2 MiB pages: at the
same virtual addresses (identity) and at `0xFFFFFFFF80000000`. Both mappings share
one page directory (PML4[0] → PDPT_low[0] → PD and PML4[511] → PDPT_high[510] →
the same PD).

Since ROADMAP 3.2 the bootstrap also builds the **direct map**: physical 0–4 GiB
at `0xFFFF800000000000` (`DIRECT_MAP_BASE` in `boot/boot.inc`), through PML4[256]
→ PDPT_direct[0–3] → four page directories. They are contiguous, and the first
is the one the identity and the alias use. In all: 8 tables, 32 KiB, in `.boot.bss`.

- **Why 1 GiB for the identity and the alias:** one page directory covers exactly
  1 GiB, and everything the bootstrap and the kernel image need is below it: the
  kernel at 1 MiB, VGA memory at `0xB8000`, and the boot information inside QEMU's
  256 MiB of RAM. `kernel.ld` checks that the image ends below 1 GiB.
- **Why a direct map of 4 GiB:** the framebuffer (≈`0xFD000000` in QEMU) and other
  MMIO lie below 4 GiB but above 1 GiB, and the alias cannot grow past 2 GiB: it
  starts 2 GiB below the top of the address space. A 32-bit boot loader reports
  addresses below 4 GiB. `phys_to_virt()` translates through the direct map (§4)
  and rejects addresses at or above 4 GiB. The VMM (ROADMAP 4.5) replaces these
  tables with its own, which keep the same direct map (§4).
- **Why 2 MiB pages:** every long-mode CPU supports them. 1 GiB pages need the
  optional `pdpe1gb` CPU feature.
- **Accepted until the VMM's tables load (4.5, `kmain` step 8):** page 0 is
  mapped, so null-pointer accesses do not fault, and every page is writable and
  executable.

Long-mode support is detected with CPUID (`valk::arch::cpu_has_long_mode()`): leaf
`0x80000000` must report at least `0x80000001` as the highest extended leaf, then
leaf `0x80000001` EDX bit 29 (LM) must be set. The 32-bit kernel runs either way: it
records the result in `valk::core::cpu_long_mode` (ROADMAP 1.4b) and logs it from
ROADMAP 1.5. Since ROADMAP X.1, `_start` makes the same check in assembly before it
touches paging. A CPU without long mode gets
`PANIC: this CPU has no long mode; VALKRYIE needs an x86_64 CPU` on VGA row 0 and on
COM1, and the failure status (QEMU exit 35) through isa-debug-exit. If the device is
absent, the bootstrap halts.

**`kmain` initialization order**

| # | Step | Depends on | Priority |
|---|---|---|---|
| 1 | Serial COM1 (early log) | — | P0 |
| 2 | Parse Multiboot2 info: memory map, framebuffer, modules, cmdline | 1 | P0 |
| 3 | Console: VGA text, later framebuffer | 2 | P0 |
| 4 | Kernel GDT + TSS (§5) | — | P0 |
| 5 | IDT + exception handlers | 4 | P0 |
| 6 | PIC remap (32–47) | 5 | P0 |
| 7 | PMM | 2 | P0 |
| 8 | VMM + kernel heap | 7 | P1 |
| 9 | PIT tick (P0); drivers: keyboard (P0), mouse, RTC (P1) | 6 | P0/P1 |
| 10 | VFS + ramfs + initrd | 8, 2 | P1 |
| 11 | Scheduler | 8, 6 | P1 |
| 12 | `sti`, start shell (text) or desktop (GUI) | all P0 | P0 |

Day 1 implements step 1, the magic check and the VGA text part of step 3 (ROADMAP
1.6), in this order:

1. Serial is set up, silently.
2. The Multiboot2 magic is checked before the display is touched. A kernel started
   by anything but a Multiboot2 loader stops with a message on serial only, and
   the screen keeps the firmware's text.
3. Core maps the VGA text buffer with `phys_to_virt()` and attaches the display
   to the log (§7).
4. The banner and the status lines go to both outputs. The serial status line is
   written after the banner, so VGA and serial carry the same lines.

ROADMAP 2.3 adds step 2 between the magic check and the display: `boot::init()`
parses the boot information, silently. A malformed structure stops the kernel
like a wrong magic, with the reason on serial only (`ERROR: boot: Multiboot2
boot information at …: <reason>`, then `PANIC`). After the `boot:` status line,
`boot::log_summary()` prints the boot loader, the command line, the memory map,
the framebuffer and the modules.

ROADMAP 2.5 adds step 4 after the boot log's `cpu:` line: `gdt::init()` loads
the kernel GDT and TSS (§5), and a `gdt:` line reports it. Until then `kmain`
runs on the boot GDT, which has the same kernel selectors. ROADMAP 2.6 adds
step 5 right after it: `idt::init()` loads the IDT (§5), and an `idt:` line
reports it. Before that, a CPU exception triple-faults: there is no usable IDT.
ROADMAP 2.7 adds the PIC half of step 6 after the IDT: `irq::init()` remaps the
8259 PICs to vectors 32–47 with every line masked (§5), and an `irq:` line
reports it. Interrupts stay off; the PIT tick is ROADMAP 4.2.

Day 3 (ROADMAP 3.1–3.6) changes step 3 and adds the keyboard of step 9 and the
`sti` of step 12:

- **Step 3** chooses the screen. If the boot information has an RGB framebuffer
  that the driver accepts, core maps it with `phys_to_virt()` and the console runs
  on the framebuffer screen, and an `fb:` line reports the mode. Otherwise
  `WARN: fb: <reason>, console on VGA text` and the VGA console as before. The
  serial log is the same either way.
- **Step 9:** after `irq:`, the PS/2 keyboard is initialized, its handler
  registered on IRQ1 and the line unmasked (`kbd:` line, or a warning without
  a keyboard).
- **Step 12:** after `kmain: initialization complete`, `qemu_debug_exit()` ends
  QEMU when the test device is present. The boot tests therefore stop where they
  did before Day 3. Otherwise the terminal starts (§7), and its loop is where
  interrupts are first enabled.

Day 4 (ROADMAP 4.1–4.6) adds steps 7–9 between `irq:` and the keyboard, all with
interrupts still off: `pmm::init()` (`pmm:` line, plus `WARN: pmm:` for RAM above
4 GiB), `vmm::init()` (two `vmm:` lines; from here on the identity map is gone),
`heap::init()` (`heap:` line), then `timer::init()` (`timer:` line), which
unmasks IRQ0. Each of the first three needs the one before it; a failure panics,
because the kernel cannot run without memory. The first tick arrives after the
terminal's `sti`.

Day 5 (ROADMAP 5.1–5.7) adds steps after the keyboard, interrupts still off, and
replaces the terminal loop:

- **Filesystem:** a ramfs is mounted on `/`, then the initrd module (command line
  `initrd`, else the first module) is unpacked into it (`vfs:` line; `WARN: vfs:`
  without a module, `WARN: initrd:` for a bad archive). No memory for the root panics.
- **RTC:** the date is read once (`rtc:` line, or a warning).
- **Processes, threads and services:** `proc::init()` puts process 0, `kernel`,
  in the process table (`proc:` line, ROADMAP 8.1); `sched::init()` makes `kmain`
  thread 0, process 0's first thread, and hooks the timer tick; `services::init()`
  gives the services the console, the terminal and the keyboard (`sched:` line).
  Then `kmain: initialization complete` and `qemu_debug_exit()` as before.
- **Last step:** `kmain` starts the shell, a process with one thread (only with a
  keyboard; since 8.1 a process of its own), and calls
  `sched::run_idle()`, which never returns: it starts the reaper thread (§6,
  ROADMAP 9.7.1), thread 0 becomes the idle thread, and the first switch to
  another thread is where interrupts are first enabled.

Day 6 (ROADMAP 6.3, 6.6) puts the desktop before the shell in the last step, after
the debug exit, so the boot tests never reach it. On the framebuffer, and unless
the command line has the word `nodesktop`, `kmain` initializes the PS/2 mouse
(`mouse:` line, or a warning; IRQ12 unmasked), builds the desktop (back buffer,
window manager, terminal window; the console moves into the window, `desktop:`
line) and spawns the `desktop` thread, which from here on reads the keyboard
driver. It then installs the panic hook (§10). If any of this fails, the console
stays on the full screen, the `input` thread reads the keyboard instead (9.7.4, §7)
and the shell starts as before.

Day 7 (ROADMAP 7.1) completes the order without moving any step. Final order, as
`kmain` runs it (the step numbers are the comments in `kernel/core/kmain.cpp`):

| Step | What | On failure |
|---|---|---|
| 1 | Serial COM1, silently | no serial sink; the boot goes on |
| 2 | Multiboot2 magic; 2b boot information (`boot::init()`) | panic, reason on serial |
| 3 | Console: framebuffer, else VGA text | VGA text (`WARN: fb:`) |
| 4 | Banner and boot log (`boot:` and `cpu:` lines; `boot: UEFI firmware …` on UEFI only) | — |
| 5–7 | GDT + TSS, IDT, PIC remap (all lines masked) | — |
| 8 | PMM, VMM, heap | panic: no kernel without memory |
| 9 | PIT on IRQ0 | — |
| 9b | Hardware discovery (Phase 10, §5, §7): ACPI tables; the local APIC in virtual-wire mode and the MSI vectors; PCI configuration access (ECAM from the MCFG, else mechanism #1) and the enumeration; the ACPI fixed hardware (ACPI mode, the SCI's shared handler, the power button). Then `nomsi` on the command line restricts PCI to INTx | each part logs what is missing and the boot goes on: no ACPI (the emulators' power-off ports), no MSI (INTx), no PCI (no PCI devices) |
| 10 | PS/2 keyboard on IRQ1 (the handler wakes the line readers and the desktop) | warning; no shell |
| 11 | Block device registry (9.1, §7), the ATA probe of both legacy IDE channels, which registers the ATA disks it finds as `ata0`… (9.2, §7; `ataro` registers them read-only), the partition scan of every registered disk, which registers MBR primary partitions as `ata0p1`… (9.3, §7), then the root ramfs + initrd | registry: — ; ATA: a floating or failing channel and a drive that fails IDENTIFY are logged and skipped, each wait bounded; partitions: a disk whose sector 0 cannot be read, or holds no MBR, is logged and gets none; ramfs: warning without a module, panic without memory |
| 12 | RTC | warning |
| 12b | The device registry (10.8, §7): the ACPI-described devices, the PCI functions, the legacy devices `kmain` set up (with the outcome of their setup), the block devices; then the driver table offered every PCI function (`attach()`, interrupts still off) | a device a driver refuses is recorded with the reason; the registry full: logged |
| 13 | Process table with process 0 (8.1), scheduler, services, program registry (the shell's `run`); the `acpi` thread (power button) and the `devices` thread (the drivers' `start()`, 10.7), which run once the scheduler does | — |
| — | `kmain: initialization complete`, `qemu_debug_exit()` (the boot tests end here) | — |
| 14 | Desktop: mouse on IRQ12, window manager, terminal window, `desktop` thread, panic and thread-exit hooks, key routing. Then the shell process and `run_idle()` | desktop: the console stays on the full screen and the mouse line is masked again; shell: none without a keyboard |

Interrupts are first enabled by the first switch away from thread 0 in
`run_idle()`. Every failure after the console is logged and the system carries
on with less (no desktop, no mouse, no files), except memory, which panics.

**UEFI (ROADMAP 7.6).** The ISO carries a GRUB loader for each platform that
`grub-mkrescue` finds: `i386-pc` for BIOS (El Torito) and, with the
`grub-efi-amd64-bin` package, `x86_64-efi` for UEFI (an EFI system partition image
holding `\EFI\BOOT\BOOTX64.EFI`). Both read the same `grub.cfg` and load the same
kernel through the same Multiboot2 header:

```mermaid
flowchart LR
    BIOS["BIOS: El Torito boot image"] --> GPC["GRUB i386-pc"]
    UEFI["UEFI: ESP image, BOOTX64.EFI"] --> GEFI["GRUB x86_64-efi (exits boot services)"]
    GPC --> CFG["grub.cfg: multiboot2 /boot/valkryie.elf"]
    GEFI --> CFG
    CFG --> START["_start: 32-bit protected mode, paging off"]
    START --> LM["long-mode switch, higher half, kmain"]
```

- **No UEFI entry in the kernel.** The Multiboot2 header has no EFI tags (no
  "EFI boot services" tag, no EFI amd64 entry address), so GRUB on UEFI calls
  `ExitBootServices()` itself and enters the kernel exactly as on BIOS: i386
  machine state, EAX = magic, EBX = boot information. The bootstrap, the
  long-mode switch and everything after it are the same code. A native EFI
  application or the EFI amd64 entry tag would be a second entry path to
  maintain, for nothing the kernel needs yet.
- **Detection.** GRUB on UEFI adds an EFI system table tag (12, or 11 from a
  32-bit firmware) and an EFI memory map tag (17). The parser records the
  firmware and the system table's address (`boot::info().firmware()`,
  `efi_system_table()`); nothing calls into the firmware (its runtime services
  are neither mapped nor used). `sys::version()` reports the firmware, and so do
  the shell's `version` and the About window.
- **Display.** UEFI has no VGA text mode. GRUB's `all_video` includes the GOP
  driver, which grants the framebuffer request of the Multiboot2 header, so the
  console and the desktop run as on BIOS. If no framebuffer comes, the kernel
  falls back to VGA text as before and warns that the screen may stay blank;
  the log is on serial either way.
- **Constraints.** The framebuffer and the boot information must lie below
  4 GiB (the direct map's extent). The kernel is linked at a fixed 1 MiB physical
  address; on firmware that keeps that range for itself GRUB cannot load it
  (there is no relocation tag). Secure Boot is not supported: the GRUB image is
  not signed. `make run-uefi` boots the ISO with OVMF from the `ovmf` package.
  First seen working on 2026-12-19 (ROADMAP 9.8): OVMF (`OVMF_CODE_4M.fd`) booted
  the image into the desktop, `version` reported UEFI firmware, and the FAT32
  disk read and written under BIOS was read and written under UEFI too.

**Boot information (ROADMAP 2.3).** The Multiboot2 information structure is parsed
once and read by the rest of the kernel through `boot::info()`
(`include/boot/boot_info.hpp`).

```mermaid
flowchart LR
    EBX["EBX → ESI → kmain: physical address"] --> INIT["boot::init(): check alignment, phys_to_virt() header, then total_size"]
    INIT --> PARSE["boot::parse() (constexpr): walk tags over a Span of bytes"]
    PARSE --> BI["BootInfo (global): memory map, cmdline, loader, framebuffer, modules"]
    BI --> USERS["boot::info(): PMM (4.1), framebuffer console (3.2), initrd (5.5)"]
```

- **Addresses.** GRUB passes a 32-bit physical address; `kmain` keeps it as a
  `PhysAddr`. `init()` checks the 8-byte alignment, maps the 8-byte header with
  `phys_to_virt()` to read `total_size` (16 bytes to 1 MiB), then maps the whole
  structure. Everything is reached through `phys_to_virt()` (the direct map since
  ROADMAP 3.2, the higher-half alias before), never through the identity map.
- **Parsing.** `parse()` takes the bytes as a `lib::Span<const char>` and reads
  every field byte by byte, little-endian. That avoids unaligned or aliasing
  loads, and lets the parser run in constant evaluation. Before any read it
  checks that the bytes are inside the span. Each tag must be at least 8 bytes
  and must end within `total_size`. The next tag starts at the next multiple
  of 8. The walk stops at the end tag; running out of bytes before one is an
  error.
- **Tags read:** command line (1), boot loader name (2), modules (3, up to 8;
  more are counted), basic memory information (4), memory map (6), the
  framebuffer (8, with the RGB field layout) and, since ROADMAP 7.6, the EFI
  system tables (11, 12) and the presence of the EFI memory map (17), which mark
  a UEFI boot, and since ROADMAP 10.5 the ACPI RSDP copies (14 and 15; 15 wins
  whatever the order), handed unchecked to `acpi::init()` (§7). All other tags,
  known or not,
  are skipped by their size and counted. A known tag too short for its fields,
  a string without its NUL inside the tag, a memory map entry size below 24 or
  not a multiple of 8, or a module ending before its start is an error
  (`ParseStatus`). GRUB never produces any of these, so a kernel that sees one
  stops rather than guess.
- **Memory map.** `MemoryMap` is a view of the tag's entries, which may be
  larger than 24 bytes (later versions append fields). It is iterable and yields
  `MemoryRegion {base, length, type}`. Only type 1 is free RAM; every other type,
  including ones not listed, is reserved. `available_bytes()` and
  `available_end()` give the PMM its totals and its extent.
- **Lifetime.** Strings and the memory map point into the structure, so it must
  stay intact. `info().phys_address()` and `size()` give its range for the PMM
  to reserve (§4). `BootInfo` lives in a global, not on the stack: it is larger
  than the 512-byte limit.

UEFI boot: see "UEFI (ROADMAP 7.6)" above.

## 4. Memory management

```mermaid
flowchart LR
    MB["Multiboot2 memory map"] --> PMM["PMM: bitmap, 1 bit per 4 KiB frame"]
    PMM --> VMM["VMM: 4-level paging, map and unmap"]
    PMM --> FB["Contiguous frames: GUI back buffer"]
    VMM --> HEAP["Kernel heap: kmalloc, operator new"]
    HEAP --> USERS["Subsystems: VFS, scheduler, GUI"]
```

**Physical (ROADMAP 4.1).** `valk::pmm` (`include/memory/pmm.hpp`) is a bitmap
frame allocator built from the Multiboot2 memory map (tag 6), read through
`boot::info().memory_map()` (§3). The bitmap logic is the constexpr
`mm::FrameBitmap` (`include/memory/frame_bitmap.hpp`, one bit per 4 KiB frame,
set = used, next-fit from a hint); `pmm` only supplies its storage and the policy.

- **Extent.** Frames from 0 to the end of the highest available region, capped at
  the 4 GiB direct map so that every frame has a virtual address. Available RAM
  above 4 GiB is counted (`Stats::m_ignored_bytes`) and not used.
- **Bitmap.** Placed in the lowest page-aligned spot of available RAM above 1 MiB
  that overlaps no reserved range and no other region, and reached through
  `phys_to_virt()`.
- **Marking.** Every frame starts used. Whole frames inside available regions are
  freed, then every frame that a non-available region or a reserved range touches
  is taken back, so overlapping or unaligned map entries err on the safe side.
  Reserved: physical 0 to the end of the kernel image (the first MiB and the image,
  from `mm::kernel_phys_end()`), the boot information
  (`boot::info().phys_address()`, `size()`), each module, the framebuffer
  (pitch × height) and the bitmap.
- **API.** `alloc_frame()` and `alloc_frames(count, alignment)` return `false`
  when memory runs out; `free_frame()` and `free_frames()` panic on a misaligned
  frame, one out of range, or one not allocated (a double free). Each call runs
  under `arch::InterruptGuard`, so it is safe from normal code at any time.

**Virtual layout** (`include/memory/layout.hpp` holds the constants)

| Range | Use | When |
|---|---|---|
| Paging off: virtual = physical, kernel at 1 MiB | The whole 32-bit kernel | Day 1 only |
| `0x0000000000000000`–`0x00007FFFFFFFFFFF` | User half, private to each process's address space; mappings only in `[0x400000, 0x00007FFFFFFFF000)` (`mm::kUserBase`, `kUserEnd`), so the first 4 MiB and the last page stay unmapped | Address spaces since ROADMAP 8.2; ring-3 programs since 8.4 (§9) |
| Identity map 0–1 GiB | Bootstrap only: the instructions right after paging is enabled | Migration; gone once `vmm::init()` loads the kernel's tables (4.5) |
| `0xFFFF800000000000` + phys | Direct map: physical 0–4 GiB, 2 MiB pages, RW, NX (page tables, the PMM bitmap, boot info, VGA, the framebuffer, MMIO through `phys_to_virt()`) | Boot tables since ROADMAP 3.2; the VMM's since 4.5 |
| `0xFFFFC00000000000`–`+256 MiB` | Kernel heap, grown on demand | ROADMAP 4.6 |
| `0xFFFFD00000000000`–`+2 MiB` | Thread stacks: 64 slots of 32 KiB, each a 16 KiB unmapped guard below a 16 KiB stack mapped RW/NX on `spawn` and freed when the thread is reaped (`mm::stacks`) | ROADMAP 5.7 |
| `0xFFFFE00000000000`–`+1 GiB` | Device memory above 4 GiB, which the direct map does not reach: mapped on demand in 4 KiB pages, RW, NX, PCD+PWT (uncacheable with the reset PAT), never unmapped (`mm::map_mmio()`) | ROADMAP 11.1 |
| `0xFFFFFFFF80000000` + phys (kernel image at +1 MiB) | Kernel image in 4 KiB pages: `.text` R-X, `.rodata` R--, `.data/.bss` RW-; the kernel stack's guard page unmapped | Migration; per-section permissions since 4.5 |

**Device memory (ROADMAP 11.1).** PCI memory BARs (`PciDevice::map_bar()`) and
MSI-X tables are mapped through `mm::map_mmio(base, size, out)`
(`include/memory/mmio.hpp`, `kernel/memory/mmio.cpp`):
- Below 4 GiB the direct map already covers the range and is returned as it is.
  Its pages are write-back, but the firmware's MTRRs make the PCI hole uncacheable,
  and that takes precedence. No second mapping is made: one frame mapped twice with
  different memory types is what the Intel SDM (vol. 3, 11.12.4) says to avoid.
- Above 4 GiB (a 64-bit BAR the firmware placed high: OVMF puts the virtio BARs at
  `0xC000000000` on Q35) the range is mapped into the `kMmioBase` region in 4 KiB
  pages, RW, NX, with PCD and PWT, which the reset PAT makes uncacheable whatever
  the MTRRs say. Prefetchable BARs get the same type (no write-combining).
- The region's page tables are in the kernel half, which every address space
  shares. Ranges are never unmapped; one asked for again, or a part of it, gets
  the same address. 32 ranges and 1 GiB of virtual space; beyond that
  `map_mmio()` refuses, and so does `map_bar()` (`kNoResources`, logged).

**VMM (ROADMAP 4.5).** `valk::vmm` (`include/memory/vmm.hpp`) owns 4-level page
tables built from PMM frames and edited through the direct map; the entry bits and
index helpers are in `include/arch/x86/paging.hpp`. `vmm::init()`:

1. Sets EFER.NXE if CPUID reports NX. It must come first: with NXE clear, bit 63 of
   an entry is reserved, and every access through that entry would fault.
2. Builds a new PML4 with the direct map (2 MiB pages, RW, NX) and the kernel image
   section by section from the linker symbols (`mm::kernel_text()`, `_rodata()`,
   `_data()`, the last running from `.data` through `.bss`), in 4 KiB pages, but
   not the guard page below the kernel stack.
3. Loads CR3 and then sets CR0.WP, so ring 0 honours read-only pages too.

The switch is safe because everything in use (code, stack, GDT, IDT, TSS, page
tables, the console's buffer) has the same virtual address in both sets of tables;
only the identity map and the boot tables drop out. `map_page()`, `map_range()`
(all or nothing), `unmap_page()` (returns the frame and invalidates the TLB entry),
`protect_page()` and `translate()` work on 4 KiB pages; errors are a
`[[nodiscard]] vmm::Status`. `translate()` walks whatever CR3 holds and records
each level's entry, so the page-fault report (§5) uses it before and after
`init()`. Intermediate tables of the kernel half are never freed. Since ROADMAP
8.2 these functions serve the kernel half only (`kWrongRegion` for a user-half
address, `kBadPermissions` for `kUser`); user halves belong to address spaces
(below). The direct map stays at 4 GiB, a
deviation from the original plan of covering all RAM: the test VM's RAM (`-m`
well below 3 GiB) lies entirely below it, and extending it is a loop bound once
a machine needs it.

**Address spaces (ROADMAP 8.2).** `vmm::AddressSpace`
(`include/memory/address_space.hpp`, `kernel/memory/address_space.cpp`): one PML4
per process.

- **Layout.** PML4 entries 0–255 are the user half, private to each space;
  mappings go only into `[mm::kUserBase, mm::kUserEnd)`. Entries 256–511 are the
  kernel half, the same in every space: the direct map, heap, thread stacks and
  kernel image of the table above.
- **Kernel mapping strategy.** A new space copies the kernel PML4's entries
  256–511 once. They point at the kernel's own PDPTs, so the lower levels are
  shared, not copied: a kernel mapping made later through `vmm::map_page()` (heap
  growth, a thread stack) appears in every space at once, and an unmap's
  `invlpg` is right whichever space is loaded. This holds only while the kernel
  half never gains a PML4 entry. So `vmm::init()` gives every region of
  `mm::kKernelRegions` (`include/memory/layout.hpp`) its PML4 entries first (two
  extra frames: heap and stacks; the direct map and the image have theirs), then
  seals the kernel half. A later kernel mapping that would need a new PML4 entry
  panics ("a kernel mapping outside the regions of memory/layout.hpp"), and a
  new kernel region must be added to that table. Pre-allocating all 256 entries
  (1 MiB) or keeping a list of spaces to update were the alternatives; sealing
  costs two frames and fails loudly instead of leaving spaces out of step.
- **Ownership.** The kernel owns the kernel half's tables; no space frees them.
  A space owns its PML4, the user half's tables, and the frames it got from
  `allocate()`: those carry a software bit in their entry (bit 9,
  `arch::kPteSoftware0`) and are freed by `unmap()` and `destroy()`. A frame
  given to `map()` stays the caller's. `AddressSpace::kernel()` is the kernel's
  own space, the tables `vmm::init()` built: its user half stays empty and it is
  never destroyed. A process owns its space (§6): `proc::spawn()` creates it,
  and releasing the process's slot destroys it. Process 0 runs on the kernel's.
- **Interface.** `create()` and `destroy()` (not while loaded), `map()`,
  `allocate(virt, size)` (zeroed frames, all or nothing), `unmap()`,
  `protect()`, `translate()` (either half, loaded or not), `usage()` (user pages,
  owned pages, table pages), `root()`, `activate()`, `active()`. Everything goes
  through the VMM's own table walk, which takes the PML4 as a parameter
  (`kernel/memory/vmm_internal.hpp`), so both halves are edited by the same code.
- **CR3 switching.** `switch_to()` in the scheduler calls
  `activate()` on the next thread's process's space, just before
  `context_switch`. `activate()` writes CR3 only if another space is loaded,
  so a switch between two threads of one process does not reload it. The
  write happens on the previous thread's kernel stack, in the kernel half,
  which both spaces map alike, so execution goes on and the next thread
  resumes on its own stack. Only `activate()` writes CR3 after `vmm::init()`,
  so the VMM tracks the loaded space without reading CR3.
- **TLB.** No PCIDs and no global pages: a CR3 write flushes every TLB entry. So a
  user-half change to a space that is not loaded needs no invalidation, and one
  to the loaded space is followed by `invlpg`. The kernel half's entries are
  refilled after each switch; global kernel pages (CR4.PGE) or PCIDs would keep
  them, an optimization left for later.
- **Memory protection foundations.** User and supervisor: `vmm::kUser` is
  accepted only in an address space's user half. Intermediate entries of the
  user half allow ring 3, so the leaf decides; the kernel half's never do, and
  the kernel-half calls refuse `kUser`. Read and write: `kWritable` per page,
  and CR0.WP makes ring 0 honour read-only pages too. No-execute: every page
  without `kExecutable` is NX when the CPU has NX (EFER.NXE). Separation: user
  mappings only in `[kUserBase, kUserEnd)`, kernel mappings only in the kernel
  half (`kWrongRegion` otherwise). Not done yet: SMEP and SMAP (CR4), which
  need user-copy helpers to matter. Ring 3 itself came with ROADMAP 8.4 (§9).

**Kernel stack guard (ROADMAP 4.4).** `boot/entry64.asm` puts a 4 KiB page,
`kernel_stack_guard`, right below kmain's 16 KiB stack, in a page-aligned `.bss`
section. The VMM leaves it unmapped, so a stack overflow faults on the guard page
instead of overwriting `.bss`. The #PF cannot be pushed on that stack, so it
becomes a #DF, which runs on IST1 and names the overflow (§5).

**Addresses (ROADMAP 1.4b).** Physical and virtual addresses are distinct strong
types, `PhysAddr` and `VirtAddr` (`include/memory/address.hpp`), so they cannot be
mixed up silently: both are built only explicitly, and neither converts to the
other. `PhysAddr` is 64 bits wide in both modes, because Multiboot2 memory-map
entries and physical addresses under PAE or long mode exceed 32 bits. `VirtAddr` is
pointer-sized. Neither type appears in a hardware or boot-protocol layout: those use
fixed-width integer fields, because `alignof(uint64_t)` is 4 on i386 and 8 on x86_64.

C++ code reaches physical memory only through
`phys_to_virt(PhysAddr base, uint64_t length, VirtAddr& out)`
(`include/memory/phys_map.hpp`), and `VirtAddr::as_ptr<T>()` turns the result into a
pointer. The function returns `false`, leaving `out` unchanged, for an empty range, a
range that starts at physical address 0, or one that does not end at or below the
mapped limit. Callers decide how to report that. Since ROADMAP 3.2 the offset is
`0xFFFF800000000000` and the limit 4 GiB: the direct map of the boot tables (§3).
From X.2 to 3.2 it was the kernel alias, `0xFFFFFFFF80000000` with a 1 GiB limit,
which could not reach the framebuffer. The i686 build, compiled only by
`make check-i686`, keeps Day 1's identity below 4 GiB; `sizeof(void*)` selects
the offset.
The function is header-only and `constexpr`, so the compile-time tests (§11) check
its edge cases in both modes.

**Heap (ROADMAP 4.6).** `valk::heap` (`include/memory/heap.hpp`): `kmalloc(size,
alignment)` and `kfree()` over the heap region, which starts with 64 KiB and grows
by at least 64 KiB at a time, PMM frames mapped RW/NX through the VMM, up to
256 MiB. It is first fit over one free list sorted by address. A split leaves a
remainder only if it can hold a header and a minimal block, and `kfree()` merges a
chunk with both free neighbours. Each chunk has a 32-byte header (size, next free
chunk, then a tag: owner pointer and magic). Every block is preceded by such a
16-byte tag: for 16-byte alignment it is the header's own tag, for larger
alignments (up to 4096) a copy in the padding. So `kfree()` finds the chunk from
any block and panics on a pointer it did not return, a double free or a corrupt
header. Allocation failure returns `nullptr`; the global `operator new` and
`new[]` panic instead, since without exceptions they cannot report it. Heap pages
are never returned to the PMM. The heap is never called from interrupt context
(asserted), and each call runs under `arch::InterruptGuard`.

## 5. Interrupt management

**GDT and TSS (ROADMAP 2.5).** Long mode ignores segment bases and limits,
except the FS and GS bases, but it still needs a GDT. The CPU takes the
privilege level and the 64-bit mode from the code segment, and interrupt stacks
from the TSS. The kernel's tables are in `include/core/gdt.hpp` and
`kernel/core/gdt.cpp`. The descriptor encoders, the TSS layout and the load
instructions are in `include/arch/x86/descriptors.hpp`.

| Selector | Entry | Descriptor |
|---|---|---|
| `0x00` | 0 | Null |
| `0x08` | 1 | Kernel code: 64-bit (L = 1, D = 0), DPL 0 |
| `0x10` | 2 | Kernel data, DPL 0 |
| `0x1B` | 3 | User data, DPL 3 (RPL 3 in the selector) |
| `0x23` | 4 | User code: 64-bit, DPL 3 |
| `0x28` | 5–6 | 64-bit TSS: a 16-byte system descriptor |

- The kernel selectors are the boot GDT's (`boot/boot.inc`), so whatever relies
  on them, the boot tests included, holds before and after the switch. Only
  the entry to ring 3 loads the user segments (CS `0x23`, SS `0x1B`, through
  `iretq`, ROADMAP 8.4, §9; `SYSRET` since 8.5A). User data comes before user
  code because `SYSRET` takes SS and CS from consecutive entries in that order,
  and kernel data follows kernel code because `SYSCALL` takes CS and SS in that
  order. `STAR` is built from these selectors and `static_assert`ed against
  them (`kernel/interrupts/syscall_entry.cpp`, §9).
- The table is in `.data`, in the higher half. It must be writable because `ltr`
  sets the busy bit in the TSS descriptor. The code and data descriptors have
  their accessed bits preset, so the CPU writes nothing else. Its higher-half
  address does not depend on the identity part of the boot mapping (§4).
- `gdt::init()` writes the TSS descriptor, whose base is known only at run time.
  It then loads GDTR, reloads CS through a far return (`lretq`), loads DS, ES, FS,
  GS and SS with `0x10`, and loads the task register. It runs once: a second
  `ltr` of the busy descriptor would raise #GP, and a `VALK_ASSERT` stops a second call.
- **TSS.** In long mode the TSS holds only stack pointers. IST1
  (`gdt::kDoubleFaultIst`) points to the top of a 16 KiB stack in `.bss` for #DF,
  and since ROADMAP 8.5A IST2 (`gdt::kNmiIst`) and IST3
  (`gdt::kMachineCheckIst`) to others for NMI and #MC, which can arrive in the
  two places where the `SYSCALL` stub still runs on the program's RSP (§9).
  RSP0 is the stack the CPU switches to for an interrupt,
  exception or system call that arrives in ring 3; the `SYSCALL` stub, which
  the CPU leaves on the user stack, loads the same value itself
  (`gdt::kernel_stack_slot()`). Since ROADMAP 8.4 the scheduler sets it to the
  top of the next thread's kernel stack on every switch
  (`gdt::set_kernel_stack()`, §6), kernel threads included, so it always names
  the current thread's stack and never a freed one. A thread in ring 3 has
  nothing on its kernel stack, so each entry starts at the top. In ring 0 the
  CPU ignores RSP0. The I/O bitmap offset equals the TSS size, so there is no
  bitmap, and port I/O from ring 3 faults (IOPL is 0).

```mermaid
flowchart LR
    DEV["Device"] --> PIC["8259 PIC"] --> CPU["CPU"]
    EXC["CPU exception"] --> CPU
    CPU --> IDT["IDT gate"] --> STUB["NASM stub: push regs,<br/>normalize error code"]
    STUB --> DISP["C++ dispatch by vector"]
    DISP --> EXH["Exception report, panic"]
    DISP --> EOI["IRQs: EOI to the PIC"] --> H["Registered handler"] --> RET["restore regs, iretq"]
```

| Vectors | Source | Handling |
|---|---|---|
| 0–31 | CPU exceptions | Log vector, name and error code, then `panic_with_registers()` with the interrupted registers (2.6). Decoding the #PF and selector error codes: ROADMAP 4.3. Since 8.4 a ring-3 program's own fault ends only its process (§9); NMI, #DF, #MC and the platform's exceptions still panic |
| 32 | PIT (IRQ0) | Tick counter, uptime, scheduler preemption (P1) |
| 33 | PS/2 keyboard (IRQ1) | Read scancode, push to ring buffer |
| 34 | Cascade (IRQ2) | Never raised by the PICs: an unexpected interrupt (2.7) |
| 44 | PS/2 mouse (IRQ12) | Assemble packet, push event (P1) |
| 39 / 47 | Spurious IRQ7/15 | Check the chip's ISR. Spurious: no EOI for IRQ7, EOI to the master only for IRQ15 (2.7) |
| `0x80` | System call (`int 0x80` from ring 3, gate DPL 3, ROADMAP 8.4); since 8.5A also the vector of the frame the `SYSCALL` stub builds | The syscall module's handler (§9); from ring 0, an unexpected interrupt |
| 48–255 | Free | Unexpected interrupt, panic |

- Handler rules: be short, never allocate, never block, communicate through ring buffers.

**IDT and exceptions (ROADMAP 2.6).** The IDT (`include/interrupts/idt.hpp`,
`kernel/interrupts/idt.cpp`) has 256 entries. Every entry is a 64-bit interrupt
gate (the CPU clears IF on entry) through `gdt::kKernelCodeSelector`, with DPL 0,
to that vector's entry stub. The exception is the system-call gate,
`intr::kSystemCall` (`0x80`), with DPL 3 since ROADMAP 8.4: the only vector
ring 3 may raise with `INT`; an `INT` to any other gate is a #GP, so a program
cannot fake an exception or an IRQ. The #DF gate names IST1 and, since ROADMAP
8.5A, the NMI gate IST2 and the #MC gate IST3; every other gate stays on the
current stack (RSP0 from ring 3). `idt::init()` fills the table and loads IDTR right
after `gdt::init()`; a `VALK_ASSERT` checks that order, because the IST gates
need the TSS. Interrupts stay off until the scheduler starts at the end of
`kmain` (`sched::run_idle()`, ROADMAP 5.7).

- **Entry stubs** (`kernel/interrupts/isr_stubs.asm`, generated by `%rep`). Stub N
  pushes a 0 where the CPU pushes no error code, then N, and jumps to
  `isr_common`. `isr_common` pushes the 15 general registers, clears DF (the ABI
  needs DF = 0), and calls `interrupt_dispatch(InterruptFrame*)`. On return it
  restores the registers, drops the vector and error code, and executes `iretq`.
  That return half has a label of its own, `interrupt_return`, through which a
  new ring-3 thread enters ring 3 the first time (§9).
- **Entries from ring 3 (ROADMAP 8.4).** The CPU first switches to RSP0 and
  saves the user SS and RSP as well; the frame is otherwise the same, and all
  15 general registers of the user code are in it, restored on the way back.
  `intr::from_user(frame)` tells the two apart: the saved CS's RPL is 3. The
  dispatcher hands a ring-3 exception that `intr::is_program_fault()` blames on
  the program (all but NMI, #DF, #MC, #VE, #HV, #VC, #SX and the reserved
  vectors) to the user exception handler, with CR2 for a #PF read first; and
  `int 0x80` from ring 3 to the system-call handler
  (`include/interrupts/user_entry.hpp`; set by `user::init()` and, since
  8.5A, `syscall::init()`). The `SYSCALL` stub enters the same dispatcher with
  a frame of the same shape (§9). These
  bypass `handle_exception()`, so its count of exceptions, which makes a second
  one skip its report, counts only kernel exceptions. Hardware interrupts take
  the IRQ path unchanged, and the timer's preemption switches a ring-3 thread
  out as it does any other.
  The exceptions with an error code are #DF, #TS, #NP, #SS, #GP, #PF, #AC, #CP,
  #VC and #SX. The stub file and `exception_has_error_code()`
  (`include/interrupts/vectors.hpp`) list the same vectors. `isr_stub_table`
  gives `idt::init()` the stubs' addresses.
- **`InterruptFrame`** (`include/interrupts/interrupt_frame.hpp`): 22 quadwords,
  176 bytes, lowest address first.

  | Offset | Fields | Pushed by |
  |---|---|---|
  | `0x00`–`0x70` | R15, R14, R13, R12, R11, R10, R9, R8, RBP, RDI, RSI, RDX, RCX, RBX, RAX | `isr_common` |
  | `0x78`, `0x80` | vector, error code (the CPU's, or 0) | the vector's stub |
  | `0x88`–`0xA8` | RIP, CS, RFLAGS, RSP, SS | the CPU |

  In 64-bit mode the CPU aligns RSP to 16 bytes before its own pushes, and 176 is
  a multiple of 16, so RSP is aligned at the call into C++ (a `static_assert`
  checks the size). `intr::to_register_state()` turns a frame into the
  `RegisterState` of the panic report (§2). The control registers, CR2
  included, and DS, ES, FS and GS are read at that point, because an interrupt
  does not change them. It is the first thing an exception handler does, before
  anything else can fault and overwrite CR2.
- **Dispatch** (`kernel/interrupts/dispatch.cpp`). Vectors 0–31 go to
  `intr::handle_exception()` (`kernel/interrupts/exceptions.cpp`). It logs
  `ERROR: cpu: exception <vector> (<name>, <class>)`, with `, error code 0x<code>`
  for the exceptions that have one, then RIP, CS, RSP and RFLAGS, and decodes
  (ROADMAP 4.3):
  - **#TS, #NP, #SS, #GP:** the selector error code: EXT, IDT/GDT/LDT, the index
    and the selector. 0 means not caused by a selector (for #GP and #SS, for
    example a non-canonical address or a privileged instruction).
  - **#PF:** CR2, the access (read, write, instruction fetch), user or kernel, page
    absent or protected; the reserved-bit, protection-key, shadow-stack and SGX
    bits; a hint for a null pointer (CR2 below 4 KiB), the stack guard page, a
    no-execute or a read-only page; and the page-table walk for CR2, one entry
    per level, from `vmm::translate()` (§4).
  - An RSP inside the stack guard page is named as a kernel stack overflow.
  - The 8 code bytes at RIP, when both ends are mapped (not for a fetch fault).

  It then calls `panic_with_registers()` with the
  exception's name as the headline. The dump's RIP is the faulting instruction
  (the next one for a trap) and its RSP the interrupted stack. Reserved vectors
  (9, 15, 22–27, 31) have names such as `reserved exception 22` and the same
  path. Vectors 32–47 go to the IRQ module once `irq::init()` has run (ROADMAP
  2.7, below). Every other vector, the cascade's 34, and 32–47 before
  `irq::init()`, panics as `unexpected interrupt` with the interrupted registers.
- **#DF** takes its own path. Its gate selects IST1, the 16 KiB TSS stack from
  ROADMAP 2.5, so the handler runs even when the interrupted stack is unusable.
  Its report (ROADMAP 4.4) notes that the saved RIP is undefined for #DF (the
  error code is always 0, so it is not decoded), checks that the handler really
  runs inside the IST1 stack (`gdt::double_fault_stack_bottom()`/`_top()`) and
  prints that range, the interrupted RSP and CR2. If RSP or CR2 is in the kernel
  stack's guard page (§4), or RSP is within a page below the stack, it names a
  kernel stack overflow: the #PF on the guard page could not be pushed on the
  overflowed stack. Otherwise it points at a fault during the delivery of another
  exception. NMI and #MC stay on the current stack for now.
- **Nesting.** Every exception ends in a panic. A second exception therefore means
  that the report of the first one faulted. It skips its own log line and goes
  straight to `panic_with_registers()`, whose nested-panic limit (§2) bounds the
  recursion.

**IRQs and the 8259 PICs (ROADMAP 2.7).** The public interface is
`include/interrupts/irq.hpp` (`valk::irq`). The handler table and the dispatch
are in `kernel/interrupts/irq.cpp`, and the 8259 driver is in
`kernel/interrupts/pic.hpp` and `pic.cpp` (`valk::pic`). The PIC driver is
private to the module: nothing else programs the PICs, so the APIC (P2) can
replace them behind the same interface. The vector layout is in
`include/interrupts/vectors.hpp` (`kIrqVectorBase`, `kIrqCount`,
`vector_to_irq()`).

| IRQ | Chip, input | Vector | Named line (`irq::k…`) |
|---|---|---|---|
| 0–7 | Master, 0–7 | 32–39 | `kTimer` 0, `kKeyboard` 1, `kCascade` 2, `kCom2` 3, `kCom1` 4; 7 is the master's spurious input |
| 8–15 | Slave, 0–7 | 40–47 | `kRtc` 8, `kMouse` 12, `kPrimaryAta` 14, `kSecondaryAta` 15; 15 is the slave's spurious input |

- **Remap.** The BIOS leaves the master at vector 8, where IRQ0 would look like a
  #DF, so the PICs move to the first vectors after the exceptions. A
  `static_assert` keeps the base at 32 or above and a multiple of 8, which ICW2
  requires. `irq::init()` runs once, in `kmain` right after `idt::init()`, with
  interrupts off (it asserts all three). `pic::init()` sends to both chips
  ICW1 `0x11` (edge-triggered, cascade, ICW4 follows), ICW2 the base (32,
  40), ICW3 (the master's input 2 has a slave, `0x04`; the slave's identity is
  2) and ICW4 `0x01` (8086 mode, EOI by command, no auto-EOI), with
  `arch::io_wait()` (a write to port `0x80`) after each word. ICW1 clears both
  interrupt mask registers, so the masks are written last: every line masked.
- **Masks and the cascade.** `pic` keeps a 16-bit mask, one bit per IRQ, and
  writes both IMRs from it. The master's input 2 is never set by hand: it is open
  while any slave line is open and closed otherwise (`pic::master_imr()`,
  constexpr). A slave line is thus masked in one place, the slave's IMR.
- **Registration.** One handler per line, `void (*)(void* context)`, with the
  context pointer given at registration. ISA lines are edge-triggered and not
  shared (since 10.4 a line may instead have shared handlers, for PCI INTx and
  the ACPI SCI: below). `register_handler()` and `unregister_handler()` return a
  `[[nodiscard]] irq::Status`: an IRQ of 16 or more, the cascade line, a null
  handler, a line that already has a handler, or removing a handler that is not
  the one installed is refused. A line is registered masked. `unmask()` opens it
  only while it has a handler, and `unregister_handler()` masks it before it
  removes the handler. Programming errors are assertions: changing the table
  from an IRQ handler (`irq::in_interrupt()`), and `mask()`/`unmask()` before
  `init()`.
- **Table safety.** One CPU: every change to the table or the masks runs under an
  `arch::InterruptGuard` (§2), so the dispatcher, which runs with interrupts off,
  never sees a half-written entry. Handlers may mask and unmask lines; only the
  table is off limits to them.
- **Layering.** `irq.hpp` depends on nothing above `lib/` and the vector
  constants. Drivers and core register through it (§1); no driver touches the PICs.

```mermaid
flowchart TB
    V["interrupt_dispatch: vector 32-47, irq::ready()"] --> CAS{"vector 34?"}
    CAS -- yes --> UNX["unexpected interrupt: panic"]
    CAS -- no --> SP{"IRQ7 or IRQ15 with<br/>its ISR bit clear?"}
    SP -- yes --> SPA["count spurious; EOI to the master<br/>for IRQ15 only; return"]
    SP -- no --> HAS{"handler registered?"}
    HAS -- no --> UNH["mask the line, count unhandled,<br/>EOI; return"]
    HAS -- yes --> EOI["EOI: slave then master,<br/>or master only"] --> CALL["handler(context), count handled"]
```

- **Exceptions stay apart.** `interrupt_dispatch()` sends vectors 0–31 to the
  exception path before it looks at IRQs. An exception never sends an EOI, and
  an IRQ never panics unless its vector cannot come from a PIC.
- **EOI.** The dispatcher sends exactly one acknowledgement per IRQ, and handlers
  never send one (they cannot reach the PIC). It is a specific EOI (OCW2
  `0x60 | input`), which clears exactly that input's in-service bit. For IRQ8–15
  it goes to the slave first, then for input 2 to the master; for IRQ0–7 to the
  master only. It is sent before the handler runs. The interrupt gate keeps
  interrupts off until `iretq`, so the PIC can only latch the line's next
  request, not deliver it. A handler that does not return at once (the
  scheduler's switch away from the timer IRQ, 5.7) then leaves no line blocked
  at the PIC.
- **Spurious IRQs.** When a request goes away before the CPU acknowledges it, a
  chip delivers its lowest-priority input instead: IRQ7 or IRQ15. The dispatcher
  reads that chip's in-service register (OCW3 `0x0B`). Without the input's bit,
  the IRQ is spurious: it is counted and gets no handler. IRQ7 gets no EOI. A
  spurious IRQ15 gets an EOI to the master only, because the master did serve a
  request on its cascade input. A real IRQ7 or IRQ15 (its bit set) takes the
  normal path.
- **Unhandled IRQs.** A line without a handler cannot be unmasked, so an IRQ that
  finds none was in flight while its handler was removed, or the hardware
  misbehaves. The dispatcher masks the line so that it cannot repeat, counts it
  and sends the EOI. It writes no log line, because the log is not safe in
  interrupt context (`core/log.hpp`). `irq::stats(irq)` gives each line's
  handled, unhandled and spurious counts.
- **When interrupts come on.** After 2.7 every line is masked and `kmain`
  executes no `sti`. Since Day 3 the keyboard registers IRQ1, and since Day 4 the
  timer IRQ0; since Day 5 the first code that runs with interrupts on is the
  first thread the scheduler switches to (§3, §6). Every other line stays masked.
- **Limits.** `in_interrupt()` counts running handlers. The scheduler switches
  threads inside the timer handler (the EOI is already sent), so it saves and
  restores that count per thread (`irq::nesting()`/`set_nesting()`). A software
  `INT` to vectors 32–47 would be taken as an IRQ. Those gates have DPL 0, so only
  kernel code could execute one, and none does.

**Local APIC, MSI and shared lines (ROADMAP 10.4).** The 8259s stay the
controller of every ISA and PCI line; what Phase 10 adds sits beside them.

- **Local APIC** (`include/interrupts/apic.hpp`, `kernel/interrupts/apic.cpp`,
  `valk::apic`). `apic::init()` runs after ACPI (step 9b, §3), with interrupts
  off. It needs CPUID's APIC bit and `IA32_APIC_BASE.EN`: a local APIC the
  firmware disabled stays so, because enabling it would reset every LVT entry
  to masked, LINT0 with them, and cut the PICs off. It sets virtual-wire mode,
  as firmware leaves it: LINT0 ExtINT (the 8259s' INTR, acknowledged at the
  PIC as before), LINT1 NMI, the timer, thermal, performance, CMCI and error
  entries masked, task priority 0, the spurious vector `0xFF` with the
  software-enable bit. xAPIC registers go through an MMIO window on the direct
  map; in x2APIC mode (if the firmware chose it) through MSRs `0x800 +
  offset/16`. The MADT's address is compared with the MSR's and logged if
  different; the MSR's is used. The spurious vector is counted and never
  acknowledged (`interrupt_dispatch()`).
- **MSI vectors** (`include/interrupts/msi.hpp`, `kernel/interrupts/msi.cpp`,
  `valk::msi`). Vectors `0x40`–`0x7F` (64), above the PICs' 32–47 and below the
  system call's `0x80`, so of a higher priority class than any PIC line.
  `msi::allocate(handler, context, owner)` hands out the lowest free one (owner
  name kept, 15 characters); `release()` frees it; `message(vector)` is the
  constexpr `compose()`: address `0xFEE00000 | apic_id << 12` (physical
  destination, no redirection hint), data the vector (fixed delivery, edge).
  `interrupt_dispatch()` sends MSI vectors to `msi::dispatch()`, which sends the
  local APIC's EOI first (as the PIC path does), counts, and calls the handler
  with `irq::nesting()` raised, so `in_interrupt()` is true in it. An MSI for a
  vector nobody holds (in flight while it was released) is counted as unclaimed.
- **Shared lines** (`irq::register_shared_handler()`). A line has one exclusive
  handler (as before) or up to four shared ones; registering the other kind is
  refused (`kLineShared`, `kAlreadyRegistered`). On each IRQ of a shared line
  every shared handler runs, in registration order, after the PIC's EOI; each
  checks its own device. On a PIIX the firmware makes the PCI lines and the SCI
  level-triggered (ELCR): a handler clears its device's condition before
  `iretq`, so the line is low when interrupts come back on. The last shared
  handler to go masks the line. `irq::line_use()` reports a line's handlers and
  whether it is open.
- **PCI interrupts** (`include/pci/interrupts.hpp`, `kernel/pci/interrupts.cpp`).
  `pci::request_interrupt(index, handler, context, owner, best)` tries MSI-X
  (entry 0 of the table in the BAR the capability names, reached through the
  direct map; enabled with the function mask set, entry written, unmasked, then
  the mask cleared), then MSI (one vector, multiple-message enable 0, 32- or
  64-bit address, per-vector mask cleared), then INTx, each only from `best`
  down. MSI and MSI-X set the command register's bus-master bit (the message is
  a memory write by the function) and its INTx-disable bit. INTx uses the line
  the firmware routed and wrote into the interrupt line register: in PIC mode
  that is the PIRQ router's choice, and the kernel interprets no AML, so ACPI's
  `_PRT` is not consulted. INTx registers a shared handler that calls the
  driver's only when the function's status register shows an interrupt
  pending. `release_interrupt()` undoes each step. `nomsi` on the kernel
  command line makes every request INTx (`set_message_interrupts_allowed()`).

```mermaid
flowchart LR
    DEV["PCI function"] -- "MSI / MSI-X:<br/>write vector to 0xFEE00000" --> LAPIC["Local APIC<br/>(virtual wire)"]
    DEV -- "INTx pin" --> PIRQ["PIRQ router<br/>(firmware's routing)"] --> PIC["8259 PICs"]
    ISA["ISA devices, ACPI SCI"] --> PIC
    PIC -- "INTR via LINT0 ExtINT" --> LAPIC --> CPU["CPU: interrupt_dispatch()"]
    CPU -- "32-47" --> IRQ["irq::dispatch: exclusive or shared handlers"]
    CPU -- "0x40-0x7F" --> MSI["msi::dispatch: LAPIC EOI, handler"]
```

## 6. Process management

Two levels since ROADMAP 8.1: a **process** owns an identity and resources, and
its **threads** run. Thread states, as the scheduler keeps them:

```mermaid
stateDiagram-v2
    [*] --> Ready: create
    Ready --> Running: scheduled
    Running --> Ready: timer preemption or yield
    Running --> Blocked: wait for input or sleep
    Blocked --> Ready: event or timeout
    Running --> Terminated: exit
    Terminated --> [*]: reaped
```

- **Days 1–4.** There was one kernel control flow: `kmain` ran the terminal's
  event loop and executed `hlt` when idle.
- **Kernel threads (ROADMAP 5.7).** `valk::sched` (`include/process/scheduler.hpp`,
  `kernel/process/`). Each thread has a control block from the heap (id, name,
  state, saved RSP, stack range, CPU ticks, wake-up tick, saved IRQ nesting) and a
  16 KiB stack with an unmapped guard (§4). Thread 0 is `kmain` on the boot stack;
  after initialization `run_idle()` renames it `idle`, frees finished threads and
  runs `sti; hlt` while nothing is ready. Scheduling is preemptive round-robin with
  a 1-tick (10 ms) quantum: the timer's tick hook charges the running thread, wakes
  sleepers whose tick has come and switches when the quantum is spent. A thread
  also gives up the CPU in `yield()`, `sleep_ms()` and `wait(WaitQueue&)`, and
  `wake_all()` readies a queue's waiters (the keyboard IRQ wakes the readers of
  `sys::read_line()`). `context_switch` (NASM) pushes RBP, RBX and R12–R15, swaps
  RSP and returns into the other thread; a new thread starts in `thread_start`,
  which calls the entry with interrupts on and then `exit_thread()`. Everything
  runs with interrupts off on one CPU, which is the scheduler's only lock.
- **Timed waits and the exit hook (ROADMAP 7.2).** Sleepers and timed waiters
  share one timer list. `wait_for(queue, ms)` blocks on a wait queue like
  `wait()` but also on the timer list, and returns false when the time ran out:
  the tick removes it from the queue, or `wake_all()` removes it from the timer
  list, whichever comes first. The desktop thread sleeps this way between frames
  (§10). `set_exit_hook()` installs one function that `exit_thread()` calls with
  the ending thread's id, before the thread is gone; `kmain` installs the window
  manager's `destroy_windows_of()`, so an application that returns without
  closing its windows does not leave them on the screen. The hook runs on the
  ending thread, with interrupts off, and must not block.
- **Processes (ROADMAP 8.1–8.3).** `valk::proc`: the types in
  `include/process/process.hpp`, the process manager in
  `include/process/process_manager.hpp` and `kernel/process/process_manager.cpp`.
  The process control block (`kernel/process/process_control_block.hpp`, private
  to the module; other modules get a copy as `proc::ProcessInfo`) holds:

  | Group | Fields |
  |---|---|
  | Identity | PID, parent PID (PPID), name (up to 23 characters) |
  | Scheduling | state, priority, CPU ticks charged to it (ended threads included) |
  | Threads | how many of its threads are running, ready, waiting (sleeping or blocked) and ended but not freed; the main (first) thread's id |
  | Address space | its `vmm::AddressSpace` (§4), which its threads run on: a private PML4 that the process owns, created by `spawn()` and destroyed with its slot (ROADMAP 8.2); process 0 uses the kernel's |
  | Memory | the kernel stacks and thread control blocks of its threads not yet freed; `ProcessInfo` adds the user pages and page tables of its address space |
  | Creation and exit | creation tick, creator thread; whether it is ending (ROADMAP 8.3), exit reason (returned, exited, terminated, creation failed), exit code, exit tick |
  | Relationships | child count; whether the parent collects its exit status; the wait queue of its threads blocked in `wait()` |

- **Processes and threads.** A thread belongs to one process for its whole life
  (the thread control block's `m_process`). What runs stays per thread, in the
  thread control block: the CPU context (the `SwitchFrame` that `context_switch`
  leaves on the thread's stack, R15–R12, RBX, RBP and the return address, which
  the saved RSP points at) and the kernel stack. The PCB reaches them through its
  threads. Scheduling stays per thread too, one run queue in round robin:
  processes add no second scheduler. `sched::spawn()` adds a thread to the
  caller's process; `proc::spawn()` creates a process and its first thread
  (`sched::detail::spawn_in()`), a child of the caller's process.
- **The processes at run time.** Process 0, `kernel` (priority system, its own
  parent, never ends), holds thread 0 (`kmain`, then the idle thread), the
  reaper (9.7.1) and the desktop thread or, without the desktop, the input thread
  (9.7.4). The shell is a process of its own, normally PID 1. What the shell
  starts, desktop applications and ELF programs alike, are children of its
  process; applications from the start menu are children of process 0, where the
  desktop thread runs; what a ring-3 program starts are its children.
- **Process states.** A process's state follows from its threads' states:

  ```mermaid
  stateDiagram-v2
      [*] --> Created: proc::spawn()
      Created --> Ready: its first thread is ready
      Created --> Terminated: its first thread could not be created
      Ready --> Running: one of its threads is scheduled
      Running --> Ready: its thread is preempted, yields or waits; another is ready
      Running --> Blocked: its thread waits; all its threads wait
      Blocked --> Ready: one of its threads is woken
      Running --> Terminated: its last live thread ends, or one calls exit()
      Ready --> Terminated: another process's terminate()
      Blocked --> Terminated: another process's terminate()
      Terminated --> Zombie: the reaper has freed its last thread
      Zombie --> [*]: slot freed, at once or by the parent's wait() or collect()
  ```

  Every change of a thread's state goes through one function in the scheduler
  (`set_state()`), which reports it to the manager
  (`proc::detail::thread_state_changed()`). The manager updates the thread
  counts and derives the process's state: running while one of its threads runs,
  ready while one could, blocked while all wait, terminated when none is left
  alive. Each change is checked against `proc::is_valid_transition()` (constexpr,
  in `process.hpp`), and any other transition panics. These reports come from
  interrupt handlers too (a wake-up), so they only count, never allocate. Process
  0 always has a runnable thread, the idle thread, so it alternates between
  running and ready.
- **The process manager.** Its responsibilities:
  - *Process table:* 64 static slots (`proc::kMaxProcesses`), so creating a
    process never needs the heap for its PCB. Slot 0 is process 0 for good.
  - *PID allocation:* counting up from 1, skipping PIDs in use. A PID is not
    reused until the 32-bit counter wraps.
  - *Registration:* `spawn()` fills a free slot (state created), then creates
    the first thread. If that fails, the process goes to terminated and its slot
    is freed.
  - *Lookup:* `find(pid)` and `process_info(index)` copy a PCB into a
    `ProcessInfo`; `current_pid()` names the calling thread's process.
  - *State management:* derived from the thread reports above. `set_priority()`
    changes the recorded priority.
  - *Removal and cleanup:* the reaper thread frees ended threads
    (`release_thread()` gives their memory back to the process). When a terminated
    process has no thread left, it becomes a zombie and its children pass to
    process 0; any child that is already a zombie is freed then. The zombie's
    slot is freed at once, unless it was spawned with `m_parent_collects`: then
    it waits for the parent's `wait()` or `collect()` (ROADMAP 8.3, below).
  - *Parent and children:* each PCB records its parent's PID and its number of
    children in the table.

  Interrupts off is the lock, as for the scheduler (one CPU).
- **Address spaces (ROADMAP 8.2).** `spawn()` creates the process's address
  space before its slot, so a failure leaves nothing behind
  (`kNoMemory`). `current_address_space()` gives the calling thread's; there is
  no lookup by PID, since nothing would keep another process's space alive
  while the caller used it. The scheduler loads the next thread's space on a
  switch, only when it differs from the loaded one (§4). A released process's
  space is destroyed with its slot, by a thread that does not run on it: the
  reaper, the parent in `wait()` or `collect()`, or `spawn()` itself on
  failure.
- **Lifecycle (ROADMAP 8.3).**
  - *Creation:* `spawn()` creates the address space, takes a slot with a new
    PID and the caller's process as parent, then creates the first thread. Each
    failure undoes what came before it: `kNoMemory`, `kTableFull`, or
    `kEnding` when a `terminate()` reached the new process before its thread.
  - *Termination:* a process ends in one of three ways, recorded as its exit
    reason. Its last thread returns (exit code 0). One of its threads calls
    `proc::exit(code)`. Or another process calls `proc::terminate(pid, code)`
    (`kNotPermitted` for process 0). The first `exit()` or `terminate()` marks
    the process as ending and records the code: from then on `spawn_in()`
    refuses it a thread, so no new thread can join or be scheduled. Then
    `sched::detail::end_threads_of()` ends every other thread of it, and
    `exit()` ends its caller last with `sched::exit_thread()`.
  - *Ending a thread where it stopped:* a thread that is not running was
    switched out, in a blocking call or by a timer tick's preemption. Kernel
    state that threads share (heap, PMM, stacks, scheduler queues, window
    manager, console) changes only with interrupts off
    (checked 2026-12-12 for these modules), so such a thread holds none of it
    half-changed. File systems are the exception (*Deferred termination*,
    below). The thread leaves the run queue, its wait queue and the timer list, the exit hook closes its
    windows, and it goes to the zombie queue as `kTerminated`. Nothing switches
    to a terminated thread again. Its waiting threads end before its ready
    ones, so the process goes from blocked or ready straight to terminated.
    What the thread itself had allocated and not yet handed to an owner (a heap
    buffer, a half-made address space) leaks, since nothing records it. This is
    a cost of ending ring-0 code from outside. A ring-3 thread (8.4) is switched
    out only in the kernel's entry path or inside a system call (8.5A). The
    calls allocate nothing and keep their buffers on the kernel stack, or, for
    files, in static buffers under the VFS lock (§9), so ending it leaks
    nothing.
  - *Deferred termination (9.6):* since 9.4 a file operation sleeps and is
    preempted with a sleeping lock held, in the middle of changes to a disk.
    Ending a thread there would leave a directory half-written and the lock to
    be taken over. `sched::defer_termination()` and `allow_termination()`
    bracket such work: `end_threads_of()` passes over a thread between them,
    which runs on, and `allow_termination()` ends it if its process has begun
    to end. `fs::VfsGuard` is the one user: it defers from the moment it holds
    the lock until it has released it, not while it waits for it. So
    `terminate()` returns at once as before, and the process ends when its
    operation is complete; `wait()` and `collect()` see it end only then.
  - *The end hook (9.6):* `proc::set_end_hook()` names one function that the
    process manager calls with the PID of each process that becomes a zombie:
    its last thread is freed, and its parent cannot have collected it yet. The
    file services close its files there (§8). It runs in the reaper thread with
    interrupts off, so it may not block.
  - *The reaper (9.7.1):* an ended thread cannot free the stack it stands on, so
    it goes to the zombie queue and the reaper, a thread of process 0, frees it.
    The reaper sleeps until a thread ends and is scheduled like any other.
    Until 9.7.1 the idle thread did this. It runs only when no thread is ready,
    so one busy program kept every process from becoming a zombie and every
    `wait()` from returning. The reaper, unlike the idle thread, can run while
    another thread is merely preempted. What it touches is therefore changed only
    with interrupts off (heap, PMM, page tables, stacks, process table), and a
    scan of other processes' open files is too (`open_files::is_in_use()`).
    A thread's memory is freed before its process hears of it, so a parent that
    `wait()` wakes finds it gone. If the reaper cannot be created, the idle
    thread frees ended threads as before, and the log warns.
  - *Parents, zombies, orphans:* a child created with `m_parent_collects`
    becomes a zombie that keeps its exit status (`ExitInfo`: reason, code, CPU
    ticks, creation and exit ticks) until its parent takes it.
    `wait(pid)` blocks until child `pid` has ended (`kAnyChild`: any such
    child), then takes it. It sleeps on the parent's `m_child_waiters`, woken
    when a child becomes a zombie or a collected child's slot goes, and looks
    again each time, since another thread may have taken the child.
    `collect(pid)` is the same without blocking (`kStillRunning`). When a
    process becomes a zombie, its children pass to `kOrphanParent`, process 0,
    which never collects: those already zombies are freed at once, and so are
    those still being created (`kCreated`), whose creator, a thread of the
    ended process, is gone.
  - *The foreground (9.7.3):* which ring-3 program the keyboard belongs to. The
    process manager keeps a chain of PIDs, empty while the shell has the keyboard.
    `SpawnOptions::m_foreground` puts a new program at its end, before its thread
    exists, so it cannot ask for a key too early. Kernel code (the shell) may do so
    while the chain is empty, and after that only the program at the end, so two
    programs never own the keyboard; anyone else gets `kNotForeground`.
    `foreground_pid()` is the end of the chain. A program that ends leaves it, with
    those above it, before its parent can learn of the end: the parent has the
    keyboard again when `wait()` returns. Only ring-3 programs can be in the chain,
    so the shell and the kernel are never what Ctrl+C ends.
  - *Ending a program with its helpers (9.7.5):* `terminate_tree(pid, code)` ends
    `pid` and all processes started by it, directly or not. Ctrl+C uses it.
    `terminate()` ends one process, and its children become orphans that run on.
  - *Reserved slots (9.7.1):* ring-3 programs may fill the process table only up
    to `kReservedProcesses` (8) slots below `kMaxProcesses` (64): `kTableFull`
    then. The kernel can still start its own, and since each program has one
    kernel stack, stacks stay free as well (there are 64 slots).
  - *A parent that is ending starts nothing:* `spawn()` refuses (`kEnding`) once
    the caller's process has been told to end. A program interrupted inside its
    `spawn` call first finishes it (*Deferred termination*) and would otherwise
    leave a child behind that Ctrl+C was meant for.
  - *Cleanup:* each resource has one owner, and the owner frees it.

    | Resource | Freed by | When |
    |---|---|---|
    | Thread control block, kernel stack | the reaper (`reap()`) | after the thread has ended and been switched away from |
    | Windows of a thread | the exit hook (window manager) | as the thread ends |
    | Address space: PML4, user-half tables, owned frames | `AddressSpace::destroy()` from `release()` | with the slot: by the reaper, `wait()`/`collect()` or `spawn()` |
    | Process table entry | `release()` | once the process is a zombie and not collected, or when collected |
    | Shared kernel mappings, the kernel half's tables | never by a process | they belong to the kernel |
    | Frames given to `AddressSpace::map()` | their owner, not the space | — |

    `ProcessInfo` (the ending flag, exit reason and code, `m_parent_collects`)
    and `Stats` (zombies, exits, terminations) carry all of this for the shell
    and the System Monitor; `state_name()`, `exit_reason_name()` and
    `priority_name()` give the text.
- **Ring-3 threads (ROADMAP 8.4).** `proc::spawn_user(name, space, context)`
  creates a process on an address space the caller has filled, whose first
  thread runs in ring 3 (§9). The scheduler treats it like any thread: it has
  a kernel stack, it is preempted and switched out inside the kernel, and every
  switch points the TSS's RSP0 at the next thread's stack top. Its kernel
  stack starts with its user context as an `InterruptFrame` at the top and a
  `SwitchFrame` below it that returns into `interrupt_return`, so the first
  switch to it executes `iretq` into ring 3. It ends through the exit system
  call (`proc::exit()`), an exception of its own (`ExitReason::kFaulted`, with
  the fault recorded in the PCB and in `ProcessInfo` and `ExitInfo`), or
  `terminate()`. The PCB counts its ring-3 threads; `ThreadInfo::m_user` marks
  each.
- **Not yet.** Priorities are recorded but not scheduled on. The shell and the
  desktop's applications still run in ring 0 on the kernel half of their private
  PML4s; the programs in `/bin` run in ring 3 (§9). A kernel thread's return gives
  exit code 0. The System Monitor lists threads without PIDs (the shell's `ps`
  shows both since 9.7).
- **Target (P2).** Processes are static ELF64 binaries loaded from the VFS into
  their address space, with the system calls of §9. Since 8.6 the loader exists
  (`exec::spawn_elf()`, §9), and since 9.7 the shell and ring-3 programs start
  programs with it; the shell, the desktop and its applications are still kernel
  threads.

## 7. Device driver architecture

Drivers are compiled into the kernel. There is no dynamic loading. Until Phase 10
every driver was initialized explicitly by `kmain`, and there was no bus
enumeration; since then PCI is enumerated, every device is recorded in one
registry, and PCI drivers are bound by match tables (the subsections PCI, ACPI
and Driver framework below). The legacy drivers are still set up by `kmain` and
recorded with the outcome. Each driver exposes a narrow interface in
`include/drivers/` and uses only HAL primitives.
Drivers do not translate physical addresses themselves: core code calls
`phys_to_virt()` (§4) and gives the driver memory that is already mapped, for
example the VGA text buffer in ROADMAP 1.6. That keeps drivers below core (§1).
Drivers may still hold `PhysAddr` and `VirtAddr` values.

```mermaid
flowchart LR
    subgraph OUT["Output sinks"]
        SER["Serial 16550"]
        VGA["VGA text"]
        FBC["Framebuffer console"]
    end
    LOG["Kernel log and console"] --> SER & VGA & FBC
    KBD["PS/2 keyboard"] --> Q["Input event queue"]
    MOU["PS/2 mouse"] --> Q
    Q --> TERM["Terminal and shell"]
    Q --> WM["Window manager"]
```

| Driver | Hardware | Mechanism | Priority / day |
|---|---|---|---|
| Serial 16550 | COM1 `0x3F8` | Port I/O, polled TX | P0 · Day 1 |
| VGA text | `0xB8000`, 80×25; CRTC `0x3D4/0x3D5` for the hardware cursor | MMIO + port I/O | P0 · Day 1 (1.6) |
| PS/2 keyboard | `0x60/0x64`, IRQ1 | 8042 set up with translation to set 1; IRQ1 handler queues bytes, `poll()` decodes set 1 → `KeyEvent`, US layout | P0 · Day 3 (3.1) |
| Framebuffer | Multiboot2 tag 8, linear, 16/24/32 bpp | MMIO through the direct map; honours pitch and colour field layout; clipped drawing | P0 · Day 3 (3.2) |
| 8259 PIC pair | `0x20/0x21`, `0xA0/0xA1` | Remapped to vectors 32–47, IMR masks, specific EOI. Part of `kernel/interrupts/` (§5), not `drivers/` | P0 · Day 2 (2.7) |
| PIT 8254 | `0x40–0x43`, IRQ0 | Channel 0, mode 2, divisor 11932 (99.998 Hz). The driver (`drivers/pit/`) only programs the rate; the timer service (`kernel/time/`) owns IRQ0, counts 64-bit ticks and gives `uptime_ms()` from the exact rate and `sleep_ms()` (halts between ticks). Since 9.2 the driver also reads channel 0's counter (latch command) for `pit::Stopwatch`, which measures short waits even with interrupts off (the ATA driver's timeouts) | P0 · Day 4 (4.2) |
| PS/2 mouse | 8042 second port (`0xD4` prefix), IRQ12 | Port test and enable, defaults, IntelliMouse wheel detection, 100 samples/s; IRQ12 handler queues bytes, `poll()` decodes 3- or 4-byte packets → `MouseEvent` (`drivers/ps2/ps2_mouse.cpp`) | P1 · Day 6 (6.6) |
| CMOS RTC | `0x70/0x71` | Polled. Each register read with interrupts off and NMI masked (bit 7 of `0x70`); waits out update-in-progress (bounded); reads until two agree; BCD or binary, 12/24 h, century register `0x32` (`drivers/rtc/`) | P1 · Day 5 (5.6) |
| Power control | 8042 `0x64`; emulator ports `0x604`, `0xB004`, `0x4004` | Reset: 8042 pulse `0xFE`, then a triple fault. Power-off: the QEMU, Bochs and VirtualBox ports (`drivers/power/`). Since 10.6 these are the fallbacks: ACPI S5 and the FADT's reset register come first, and the file systems are synced before either (`sys::shutdown()`, `sys::reboot()`) | P0 · Day 5 (5.3) |
| RAM disk | Kernel memory | A block device over memory core provides; memory copies within checked bounds (`drivers/block/ram_disk.cpp`, below) | P2 · 9.1 |
| ATA/IDE PIO | Primary `0x1F0`/`0x3F6`, secondary `0x170`/`0x376`; IRQ 14/15 unused | Polled (nIEN). IDENTIFY DEVICE; LBA28 READ/WRITE SECTORS, one command per request (at most 128 sectors); FLUSH CACHE; every wait bounded on the PIT counter; a sleeping lock per channel; ATAPI and SATA signatures recognized and left alone (`drivers/ata/`, below) | P2 · 9.2 |
| QEMU debug exit | `isa-debug-exit` at `0xF4` | Test harness only | P0 · Day 1 |
| Local APIC | `IA32_APIC_BASE` (MMIO `0xFEE00000`, or x2APIC MSRs) | Virtual-wire mode for MSI and MSI-X; part of `kernel/interrupts/` (§5) | P2 · 10.4 |
| PCI configuration | Ports `0xCF8`/`0xCFC`, or ECAM (MCFG) | Every access checked; enumeration of every configured bus (below) | P2 · 10.1–10.3 |
| ACPI fixed hardware | FADT's PM1, PM timer, GPE blocks, SMI port, reset register; SCI on its PIC line | ACPI mode, S5, reset, the power button (below) | P2 · 10.6 |
| QEMU edu | PCI `1234:11E8`, BAR0 MMIO | The driver framework's demonstration: MSI (or INTx), DMA, a self-test (`drivers/edu/`, below) | P2 · 10.7 |

**Kernel log (ROADMAP 2.1).** The log (`include/core/log.hpp`, `kernel/core/log.cpp`)
is the only fan-out. Code calls `log::debug/info/warn/error(format, args...)` for a
one-line message, or `log::print`/`log::write` for raw text. The log sends every
piece of text to each registered **sink** (`log::Sink`, at most `kMaxSinks` = 4, a
fixed array). Registration order is output order, and nothing is allocated.

```mermaid
flowchart LR
    CALL["log::info(fmt, args...)"] --> FS["FormatString: checked at compile time"]
    FS --> FMT["lib::format_to (constexpr)"] --> REG["Sink registry"]
    REG --> SS["SerialSink: COM1, CR LF"]
    REG --> CS["ConsoleSink: colour by level"] --> CON["Console"]
    CON --> VSCR["VgaScreen: VGA text driver"]
    CON --> FSCR["FramebufferScreen: framebuffer driver + 8x16 font"]
```

- **Levels.** `kDebug < kInfo < kWarn < kError`. Messages below the minimum level
  (`set_min_level`, default `kInfo`) are dropped before their arguments are
  formatted. Raw output is never dropped. A message starts on a fresh line and
  ends with one. Its tag is `DEBUG: `, `WARN: ` or `ERROR: `; `kInfo` has none,
  so the boot log reads as plain lines, unchanged since Day 1.
- **Formatting.** `lib/format.hpp` provides `%d %i %u %x %X %c %s %p %%`, the
  `-` and `0` flags and a field width. Each argument keeps its type (a
  type-erased `FormatArg`), so there are no varargs or length modifiers. An
  integer is printed as its value and never reinterpreted. A `consteval`
  `FormatString` checks every format string against its argument types: a
  wrong conversion, count or type is a compile error that names the problem.
  The engine is `constexpr` and covered by compile-time tests.
- **Sinks.** A sink may style text by level but must not change it, so all
  sinks carry the same lines. `SerialSink` sends '\n' as CR LF.
  `ConsoleSink` (ROADMAP 2.2; 2.1 had a `VgaSink` on the driver) writes to the
  kernel console. `kDebug` is dark grey, `kWarn` yellow and `kError` light red;
  raw and `kInfo` text use the console's colours, which `kmain` sets for the
  banner. The sinks live in core (`include/core/log_sinks.hpp`), above the
  driver and the console they use. `kmain` owns the instances and registers
  serial first, then the console. Without a UART, the serial sink is not
  registered.
- **Limits.** The log is polled and synchronous, and works with interrupts off
  and inside `panic()`. It is not yet interrupt-safe (`core/log.hpp`).

**Console (ROADMAP 2.2).** The console (`include/console/`, `kernel/console/`,
namespace `valk::console`) is the text output that the log, and later the
terminal and the shell (3.5, Day 5), write to. It has two layers, so that the
framebuffer console can replace VGA (3.4) without changing its users:

- **`Screen`**, the backend: a grid of character cells with a cursor. It draws
  text, moves to the next row on '\n' and at the end of a row, returns to
  column 0 on '\r', scrolls, clears and places the cursor. `VgaScreen` adapts
  the VGA text driver (80×25), whose `TextGrid` already does all of this.
  `FramebufferScreen` (3.3) implements the same interface. The VGA driver's
  screen logic stays where it is (its compile-time and boot tests depend on
  it); since 3.3 `TextGrid` takes its grid size at run time, so the
  framebuffer screen reuses it rather than copying it.
- **`Console`**, the front end: whatever does not depend on the screen. '\b' moves
  the cursor one cell back without erasing, from column 0 to the end of the
  row above (so "\b \b" erases, also across a wrapped line); '\t' writes spaces
  to the next multiple of 8 columns, the end of the row being a stop. It keeps
  the colours (a 16-colour palette in VGA order) across `attach()` of another
  screen, and it formats screen-only text with `print()` (the log's formatter).
  It does nothing until a screen is attached. Its logic is `constexpr` and
  covered by compile-time tests on the VGA grid logic over an array.
- **With the log.** The log's `ConsoleSink` and other code share the
  console's cursor. When a log line starts while other output has left the
  cursor inside a row, the sink starts a new row first.

`kmain` owns one console, `kernel_console`, on the `FramebufferScreen` when GRUB
granted a usable framebuffer, otherwise on a `VgaScreen` over the mapped text
buffer (ROADMAP 3.4, 3.6; §3).

The VGA driver (`include/drivers/vga_text.hpp`) keeps its screen
logic (cursor, wrap, scrolling, colours) in `constexpr` code that the compile-time
tests run on a plain array; the driver runs the same code on the mapped buffer.
It relies on the colour text mode that the BIOS and GRUB leave behind and does not
set a video mode itself. Once GRUB has set the framebuffer mode that the
Multiboot2 header asks for, that text mode is gone.

**Framebuffer (ROADMAP 3.2).** The Multiboot2 header carries an optional
framebuffer tag asking for 1024×768×32; `grub.cfg` loads `all_video` so that GRUB
can set it. The driver (`include/drivers/framebuffer.hpp`,
`drivers/framebuffer/framebuffer.cpp`, `valk::drivers::fb`) takes the mapped
memory, its size and a `Format` (width, height, pitch, bpp, colour fields) that
core copies from the boot information, so the driver does not depend on the
boot module. `check_format()` accepts 16, 24 and 32 bpp with colour fields of
1–8 bits inside the pixel and a pitch of at least one row; `init()` also
requires pitch × height mapped bytes. `pack()` turns an `Rgb` into the mode's
pixel value, scaling each component to its field. `put_pixel()`, `fill_rect()` and
`draw_bitmap8()` (one byte per row, bit 7 leftmost) clip to the framebuffer, so a
bad coordinate never writes outside it. Stores are volatile: one 32- or 16-bit store
for an aligned pixel, otherwise bytes.

**Font and framebuffer screen (ROADMAP 3.3).** The 8×16 font (`include/gui/font.hpp`,
`gui/font8x16.cpp`, `valk::gfx`) is original work for VALKRYIE OS under the
project's MIT license. It is kept in the source as an ASCII sheet ('#' and '.')
that a `consteval` function turns into bytes; a malformed row fails the build.
It covers 0x20–0x7E; every other byte shows a hollow box. Capitals span rows
2–12, the lower-case body rows 5–12, descenders rows 13–15, and column 7 stays
blank. `FramebufferScreen` (`include/console/framebuffer_screen.hpp`) runs
`TextGrid` over a shadow array of cells in VGA format (character and attribute
byte), up to 240×75 cells: width / 8 by height / 16, so 128×48 at 1024×768.
`TextGrid` reads the shadow, never the framebuffer, which is slow to read on
real hardware. A store that leaves a cell unchanged draws nothing; a changed
cell is redrawn from its glyph in the 16 VGA palette colours, packed for the mode
once at `init()`. Scrolling therefore redraws only the cells whose contents move.
The cursor is drawn in software as an underline on the glyph's last two rows in
the cell's foreground colour; moving it redraws the old and the new cell.

**PS/2 keyboard (ROADMAP 3.1).** `include/drivers/ps2_keyboard.hpp`,
`drivers/ps2/ps2_keyboard.cpp` (`valk::drivers::ps2`), events in
`include/drivers/keyboard.hpp`.

```mermaid
flowchart LR
    KEY["Key press"] --> CTRL["8042: set 2 → set 1 translation"] --> IRQ1["IRQ1"]
    IRQ1 --> H["Keyboard::irq_handler: read 0x60, push byte"] --> RING["RingBuffer: 256 bytes, SPSC"]
    RING --> POLL["Keyboard::poll (normal code): ScancodeDecoder"] --> EV["KeyEvent"] --> TERM["Terminal"]
```

- **Initialization.** Both ports off, stale bytes drained, controller self-test
  (`0x55`) and port-1 test, port 1 on, the keyboard's scanning on (ACK expected,
  resend retried), then the configuration: translation on, IRQ1 on, port 2 (the
  mouse, ROADMAP 6.6) off. Every wait is a bounded poll, so a missing or dead
  controller returns a `Status` and the boot goes on without a keyboard.
- **Interrupt side.** The handler reads one byte and pushes it into the ring
  (`include/lib/ring_buffer.hpp`). A full ring drops the byte and counts it.
  Nothing is decoded in interrupt context. A byte from the second port is left in
  the controller for the mouse's IRQ12 handler (since 6.6).
- **Shared controller code (6.6).** `drivers/ps2/i8042.hpp` (private to
  `drivers/ps2/`) holds the 8042's ports, bits, commands and bounded waits, used
  by both drivers. The mouse driver runs after the keyboard's: it tests and
  enables port 2, talks to the mouse through the `0xD4` prefix, tries the
  IntelliMouse sequence (sample rates 200, 100, 80, then ID 3 means a wheel),
  enables reporting and only then turns on IRQ12 in the configuration byte; a
  failure turns port 2 off again. Its constexpr `MousePacketDecoder` drops bytes
  until one has bit 3 set (the first byte of a packet), sign-extends the 9-bit
  movements, zeroes them on overflow, flips Y so that down is positive, and takes
  the wheel from the 4th byte's low nibble.
- **Decoding.** `ScancodeDecoder` is `constexpr` and has no hardware access. It
  handles set 1 make and break codes with the US layout, E0 extended keys (arrows,
  navigation block, right Ctrl and Alt, keypad Enter and /), and the E1 Pause
  sequence and the E0 2A/36 fake Shifts, which it skips. The keyboard's own replies
  are filtered. Shift, Ctrl and Alt are tracked per side. Caps Lock and Num Lock
  toggle on the first press, not on typematic repeats. Caps Lock affects letters
  only, and the keypad types digits with Num Lock and navigation keys without. A
  `KeyEvent` carries the key, its printable character (if any), pressed or
  released, and the modifier state after the event. Ctrl and Alt are not applied
  to the character.

**Terminal (ROADMAP 3.5).** `include/terminal/`, `kernel/terminal/`
(`valk::terminal`). The `Terminal` turns key events into an edited command line
on the console: a coloured `valkryie> ` prompt, then a `LineEditor` (constexpr,
up to 255 printable characters, an insertion point; insert, Backspace, Delete,
Left, Right, Home, End). After an edit it rewrites the line from the first changed
position to its end, erases the cells it no longer covers, and puts the cursor
back. The line's position is its start cell (row, column). The screen wraps at
once after its last column, so line position *p* is cell `start_column + p`
counted from the start row. When writing scrolls the console, the cursor row
comes back lower than that arithmetic expects, and the start row moves up by the
difference. Ctrl+C drops the line, Ctrl+L clears the screen and redraws.

Since Day 5 (ROADMAP 5.2, 5.4) the terminal is pulled, like a line discipline:
`begin_line(prompt)` starts a line, `handle_key(event)` edits it and returns true
on Enter, and `line()` gives the result. `sys::read_line()` runs this loop in the
calling thread, on keys from the input queue (below). More keys: Ctrl+A/Ctrl+E (Home/End), Ctrl+U (clear the line).
↑/↓ walk a `History` (`include/terminal/history.hpp`, constexpr): 32 lines in a
ring, no empty lines or repeats of the newest; the line being typed is kept as a
draft and comes back after the newest entry.

**The way of a key (ROADMAP 9.7.4, `kernel/services/console_service.cpp`).** One
path serves both console modes and both kinds of reader:

1. IRQ1 puts scancodes into the driver's queue and wakes the thread that reads it.
2. That thread decodes them: the desktop thread, which passes on the keys typed
   while the terminal window has the focus, or, without the desktop, the `input`
   thread. Before 9.7 the text console's keys were decoded only while the shell was
   reading, so nothing would have seen a Ctrl+C during a program.
3. `services::deliver_key()` looks at each key first. Ctrl+C with a program in the
   foreground ends it and those it started (`proc::terminate_tree()`, exit code
   130), empties the queue, since the keys typed before were meant for the program,
   and shows `^C`. Key releases, and modifier and lock keys on their own, go no
   further. Everything else joins one queue of 128 keys.
4. One reader takes it from the queue: the process that `proc::foreground_pid()`
   names (§6), or the shell if there is none. The check, the removal and the
   decision to sleep happen with interrupts off, so a key is neither lost between
   them nor read twice. The shell sleeps on while a program has the keyboard; a
   program that does not have it, or loses it while it waits, is told so. Every
   process's end wakes the readers to look again.

Keys typed before anyone asks stay in the queue for the next reader, so typing
ahead works across programs. A full queue drops new keys.

For a ring-3 program's `read` the same editor starts with `begin_input()` instead of
`begin_line()`: at the cursor, after the program's own prompt; without history, so a
program's input and the shell's commands do not mix; and Ctrl+D on an empty line
ends the input (`end_of_input()`).

Interfaces: a **character sink** (`write(bytes)`) for serial and the consoles; an
**input event stream** (`drivers::KeyEvent`, `drivers::MouseEvent`) shared by
the terminal and the GUI; a **block device** (`drivers::block::BlockDevice`,
ROADMAP 9.1, below).

### Block devices (ROADMAP 9.1)

```mermaid
flowchart TB
    FS["FAT32 (9.4, §8)"] --> IO
    VOL["fs::Volume (9.1): sectors, and bytes through a scratch sector; used by blk-demo"] --> REG
    SVC["sys:: storage services, shell (9.2, 9.3), io-demo (iodemo)"] --> IO
    IO["storage::io (9.3): checked transfers, byte ranges, a lock per disk"] --> REG
    PART["partition registry (9.3): MBR scan, ata0p1..."] --> IO
    PART --> REG
    DEMO["blk-demo (blkdemo), ata-demo (atademo)"] --> REG
    FACT["storage::create_ram_disk(): heap memory"] --> REG
    PROBE["storage::start_ata(): boot-time probe"] --> REG
    REG["storage registry: ids, names, open/close"] --> BD
    BD["drivers::block::BlockDevice: checked init/read/write/flush"] --> RAM["RamDisk"] & ATA["AtaDevice: ATA/IDE PIO (9.2)"] & PDEV["Partition (9.3): a window of its parent"]
    PDEV -- "the parent's checked read/write" --> BD
    BD --> VIO["VirtIO block disk (11.5)"] & AHCI["SATA disk behind AHCI (11.9)"]
    VIO & AHCI --> RQ["RequestQueue (11.6): DMA slots, interrupts"]
```

The block layer spans three layers, each depending only on the one below:
file systems (`fs::Volume`, `include/fs/volume.hpp`, `filesystem/volume.cpp`,
§8) → core (`valk::storage`: the registry and the RAM disk factory,
`include/storage/`, `kernel/storage/`) → drivers (`valk::drivers::block`: the
interface and the RAM disk, `include/drivers/block_device.hpp`,
`include/drivers/ram_disk.hpp`, `drivers/block/`). Nothing in it allocates on an
I/O path.

- **Device model.** A device is an array of equal-sized sectors addressed by a
  64-bit LBA. `Geometry`: a sector size that is a power of two from 512 to 4096
  bytes (ATA and VirtIO use 512, 4Kn disks 4096), and 1 to 2^48 sectors (LBA48's
  limit, so a byte offset stays below 2^60). `Info` adds the `Kind` (`kRam`,
  `kAtaPio`, `kPartition`, `kVirtio`, `kAhci`; the last two have drivers since
  Phase 11), a static model string, and `Capabilities`, a bit
  set: read, write (without it the device is read-only), flush (a write cache),
  removable, DMA, interrupt-driven. Byte counts are shifts by the sector size's
  log2 (`sector_shift()`), never divisions.
- **One set of checks for every backend.** `BlockDevice`'s public `init()`,
  `read()`, `write()` and `flush()` are not virtual. They call the backend's
  private hooks (`do_init`, `do_read`, `do_write`, `do_flush`, `do_present`,
  `do_accepts_buffer`) only after checking, in this order: the device is
  initialized (`kNotInitialized`) and present (`kOffline`); a write is not aimed
  at a read-only device (`kReadOnly`); the count is 1 to `kMaxRequestSectors` =
  128 (`kZeroCount`, `kTooManySectors`: at most 512 KiB per call, which bounds a
  call's time and a DMA backend's bounce buffer); the sectors lie in the device
  (`kOutOfRange`, computed as `count > sector_count - lba`, so `lba + count`
  never overflows); the buffer is exactly `count << shift` bytes
  (`kBadBufferSize`: a byte count passed as a sector count is caught); and the
  buffer is not null, lies in the kernel half and does not wrap past 2^64
  (`mm::is_kernel_range()`), and the backend accepts it (`kBadBuffer`). The
  range and size rules are the constexpr `check_request()`, checked at compile
  time by `drivers/block/request_checks.cpp` (built by `make`). A backend can
  therefore never be handed a request that reaches outside its device or
  outside the caller's buffer, and the RAM disk asserts it (`VALK_ASSERT`).
  Every device counts reads, writes, sectors, refusals and backend errors
  (`Stats`).
- **What the checks cannot see.** A `lib::Span` that lies about its size is
  the caller's broken contract. A read into read-only kernel memory (.text,
  .rodata) faults on the kernel's page tables (§4) and panics; it does not
  corrupt anything. Ring-3 data never reaches a device directly: a system call
  that offers block I/O will copy through `memory/user_access.hpp` into a
  kernel buffer, which is why user-half addresses are refused outright.
- **Errors.** `drivers::block::Status` for devices (above, plus `kNotPresent`,
  `kBadGeometry`, `kIoError`, `kTimeout` for hardware); `storage::Status` for the
  registry and the factory. A bad request is a status, never a panic; panics are
  for broken invariants only (a backend handed an unchecked request, `close()`
  without `open()`). `init()` refuses a geometry the checks cannot work with
  even when a backend reports it (`kBadGeometry`).
- **Registry** (`kernel/storage/registry.cpp`). A fixed table of
  `kMaxDevices` = 32 slots (8 before 9.3, which made partitions devices; 16
  before 11.10, which added the VirtIO and SATA disks),
  guarded with interrupts off (§2). `register_device()`
  reserves a slot (refusing a device object that is registered, or being
  registered, with `kAlreadyRegistered`, or `kFull`), runs the device's `init()`
  with interrupts as the caller had them (a hardware probe may wait), then
  either frees the slot (`kInitFailed`, the device's status returned and logged
  as a warning; no id used) or assigns the next **id** (1, 2, 3, … never reused
  during a boot, so an old id finds nothing instead of another device) and a
  **name** from the kind's prefix and a per-kind counter, also never reused
  (`ram0`, `ram1`, `ata0`, later `sata0`, `vblk0`), and logs the device. Since
  9.3 a caller may give the name instead (`register_device(device, name, …)`:
  1 to 15 lowercase letters and digits, unique among registered devices,
  `kNameTaken` otherwise); the partition registry names partitions `ata0p1`… this
  way, and such a name comes back if its device is registered again. Users
  find devices with `lookup()` by id or name and `device_at()` in id order
  (copies of the entry), and get one for I/O with `open()`, paired with
  `close()`. An open device cannot be unregistered (`kBusy`), so a user's
  pointer stays valid; `unregister_device()` is for a driver whose device went
  and for the owner of a RAM disk. The device object belongs to its driver.
- **RAM disk** (`drivers/block/ram_disk.cpp`). A `RamDisk` serves sectors from
  a `lib::Span<uint8_t>` of kernel memory given at construction, read-write or
  read-only. Like any driver it does not allocate or translate addresses: core
  hands it mapped memory. `do_init()` checks the sector size, a whole number of
  sectors (at least one) and that the memory is in the kernel half; transfers
  are `memcpy` within the checked range; a buffer overlapping the disk's own
  storage is refused, so a disk is never copied onto itself. The factory
  (`kernel/storage/ram_disks.cpp`) makes zero-filled, writable disks of up to
  16 MiB in the kernel heap (page-aligned; at most 4), registers them and frees
  them in `destroy_ram_disk()` (`kBusy` while open; `kNotFound` for disks it did
  not make). A read-only `RamDisk` over an existing image needs no factory: a
  disk image loaded by GRUB as a module could become one, through
  `phys_to_virt()`, for a file system to mount.
- **Concurrency.** Requests are synchronous: a call returns when the transfer
  is over. The registry is safe from any thread, and a device's counters change
  with interrupts off (since 9.2). Whether a device takes requests from several
  threads at once is its backend's business: the ATA driver serializes each
  channel with a sleeping lock (below); the RAM disk only copies memory, so
  overlapping writes from two threads are for their callers to order; the DMA
  backends of Phase 11 keep several requests in flight, from one call or from
  several threads, and sleep until their interrupts ("Request engine", below).
- **Demonstration** (`kernel/storage/demos.cpp`, ROADMAP 9.1). With `blkdemo`
  (GRUB entry "VALKRYIE OS (block device demo)") kmain starts the `blk-demo`
  process, which exercises all of the above through the public interfaces
  (`include/storage/demos.hpp` lists the steps) and checks that every frame and
  heap block comes back. Without `blkdemo` there are no RAM disks; ATA disks come
  from the probe at boot (below).

**Drivers since Phase 11** plugged in without changing the interface's checks or
the registry: a driver implements the hooks for each disk it finds and registers
it (through `PciDevice::add_disk()`, "Storage drivers in the registries" below).

- **VirtIO block** (kind `kVirtio`, `vblk0`…) and **SATA disks behind AHCI**
  (kind `kAhci`, `sata0`…) come from PCI drivers (below). Their registers come
  from `PciDevice::map_bar()`; each VirtIO device, and each AHCI port with a
  disk, becomes one block device.
- **DMA** (`kCapabilityDma`). A caller's buffer is only virtually contiguous, and
  the caller may free it after a timeout. So the device is only ever given
  bounce buffers that its driver allocated at attach (physically contiguous,
  below 4 GiB, 16 KiB per request slot), and data is copied in before a write
  and out after a read. The I/O path allocates nothing.
- **Interrupt-driven completion** (`kCapabilityInterrupts`). The calling thread
  sleeps until the device's interrupt completes its request; the handler only
  records completions and wakes the waiters (no heap, no blocking in interrupt
  context). The interface stays synchronous. The ATA driver is still polled.
- **Several devices and partitions.** The registry holds 32 devices of any
  kinds. Since 9.3 MBR primary partitions are block devices that forward to a
  range of a parent device with an LBA offset, registered as `ata0p1`… (and
  `vblk0p1`…, `sata0p1`… since 11.10), so file systems see them like any device
  (below, "Storage I/O manager and partitions"). A partition reports its disk's
  DMA and interrupt capabilities and its request queue. GPT is recognized, not
  parsed.

### ATA/IDE PIO (ROADMAP 9.2)

The first hardware-backed block device. It is split along the layers: the
driver (`valk::drivers::ata`: `include/drivers/ata.hpp`, `drivers/ata/ata.cpp`)
owns the registers and the protocol; the constexpr protocol helpers
(`include/drivers/ata_identify.hpp`) are checked at compile time by
`drivers/ata/ata_checks.cpp`; core (`valk::storage`:
`include/storage/ata_disks.hpp`, `kernel/storage/ata_disks.cpp`) owns the
objects, the channel locks and the probe, and registers the disks. Nothing in
it allocates.

- **Channels.** A `ChannelConfig` (name, command block base, control block
  base, IRQ) describes a channel; `kLegacyChannels` holds the two legacy ones,
  primary `0x1F0`/`0x3F6` (IRQ 14) and secondary `0x170`/`0x376` (IRQ 15). A
  native-mode PCI IDE controller adds entries with the ports from its BARs
  (needs PCI, not yet). A `Channel` owns one channel's registers: the command
  block (data, error/features, sector count, LBA low/mid/high, device,
  status/command) and the control block (alternate status, device control).
  The master and the slave share them, so every command holds the channel's
  lock from drive selection to its last status read. Interrupts are disabled
  at the drive (nIEN); IRQ 14 and 15 stay masked.
- **Timeouts.** Every wait polls the alternate status (which does not
  acknowledge anything) and is bounded twice: by milliseconds measured with
  `pit::Stopwatch` on the PIT's channel 0 counter, which works with interrupts
  off (the probe runs at kmain step 11, before interrupts are on), and by a
  poll count (100 000 per millisecond) in case the counter misbehaves. Limits:
  5 s for a reset, 2 s for the drive to become ready, 5 s per data block,
  15 s for FLUSH CACHE. Preemption can only make a wait longer than its limit,
  never shorter. A command that times out fails with `kTimeout`, is counted,
  and the channel is reset (SRST) before its next command.
- **Detection** (`Channel::probe()`, once per channel at boot). Status `0xFF`
  on both the status and alternate status ports means a floating bus: no
  controller or no drives (`kFloating`, nothing written). Otherwise a software
  reset (SRST with nIEN, at least 5 µs, then 2 ms), then each drive is
  selected and classified by the signature the reset leaves in LBA mid/high:
  `00/00` ATA, `14/EB` ATAPI, `3C/C3` SATA, `69/96` SATAPI. A status of 0
  without a packet signature means no drive. Packet devices (the CD-ROM drive
  QEMU attaches as secondary master) are logged and left alone; only ATA
  devices get an `AtaDevice`. Observed in QEMU: a primary channel with no
  drives reads 0 rather than `0xFF`, and an absent slave beside a master reads
  status 0; both come out as "no device" (IDENTIFY on the absent slave
  returned in under a millisecond).
- **IDENTIFY DEVICE** (`0xEC`). `AtaDevice::do_init()`, run by
  `register_device()`, selects the drive, checks the signature again, issues
  IDENTIFY and reads its 256 words; a packet device answering with ERR is
  `kNotPresent`. `parse_identify()` takes word 0 (ATA, removable, incomplete),
  the serial number (words 10–19), firmware (23–26) and model (27–46), each
  stored high byte first and trimmed; LBA and DMA support (word 49); the
  LBA28 sector count (60–61); the ATA major version (80); the command sets
  (82–87, used only when word 83 says they are valid): write cache, LBA48,
  FLUSH CACHE; the LBA48 count (100–103); the logical and physical sector sizes
  (106, 117–118; 512 bytes unless word 106 says otherwise); and the checksum
  (word 255, when its low byte is `0xA5`). A drive without LBA, with a capacity
  of 0 or a sector size the block layer refuses is `kBadGeometry`. The model
  becomes the device's model string; the geometry is the logical sector size
  and the LBA28 capacity (`lba28_capacity()`, the LBA28 count capped at
  2^28 − 1).
- **LBA28 addressing.** The device register is `0xE0 | drive << 4 | LBA bits
  27:24` (LBA mode, the two obsolete always-one bits), LBA low/mid/high take
  bits 0–23, and a sector count register of 0 means 256 (`lba28_count_register()`).
  `lba28_request_ok()` accepts 1–256 sectors that end at or before the
  capacity, which itself must lie within 2^28 − 1 sectors; it is written
  without overflow (`count <= capacity - lba`) and checked at compile time for
  sector 0, the last sector, a request across the end, LBA 2^28 and 2^64 − 1.
  `do_read()` and `do_write()` check it again before any register is written,
  after the block layer's own checks (§7 above). The block layer's limit of
  128 sectors per request means each request is one command. LBA48 is parsed
  but not used: a disk over 2^28 sectors (128 GiB at 512 bytes) shows only its
  first 2^28 − 1.
- **PIO transfers.** Each command: wait for BSY clear, select the drive, wait
  for BSY clear and DRDY (DF fails it), program features, count and LBA,
  issue. READ SECTORS (`0x20`): for each sector, wait for DRQ (ERR or DF once
  BSY is clear fails it, with the error register saved), then `rep insw` of
  sector size / 2 words into the caller's buffer; at the end wait for BSY
  clear and read the status once (acknowledging the command). WRITE SECTORS
  (`0x30`): for each sector, wait for DRQ, then `outw` word by word
  (little-endian from bytes, so the buffer need not be aligned); at the end
  wait for BSY clear and check ERR and DF. Errors carry the command, status,
  error register, drive and LBA (`last_error()`), and each channel counts
  commands, errors, timeouts and resets. `kIoError` and `kTimeout` reach the
  caller; the block layer counts them as backend errors.
- **Write cache.** QEMU's drive reports a write cache, enabled. Writes do not
  flush by themselves: `flush()` issues FLUSH CACHE (`0xE7`) when IDENTIFY
  reports it (`kCapabilityFlush`), and a caller that needs data on the medium
  calls it (the demonstration does, after its writes).
- **Read-only disks.** With `ataro` on the kernel command line, core registers
  ATA disks without `kCapabilityWrite`, so the block layer refuses writes
  (`kReadOnly`) before the driver sees them; `do_write()` asserts it never gets
  one.
- **Synchronization.** The driver needs a lock but cannot call the scheduler
  (§1), so core injects one through the `ata::ChannelLock` interface: a
  sleeping lock per channel (`SleepLock` in `kernel/storage/ata_disks.cpp`)
  built on `arch::InterruptGuard` and a `sched::WaitQueue`. A thread that finds
  the lock held sleeps until the holder's `unlock()` wakes it (the holder may
  be preempted while it polls). At boot only one thread runs, so the probe
  never contends. The two channels have independent locks.
- **Registration.** `storage::start_ata()` (kmain step 11) probes both
  channels, attaches an `AtaDevice` (constinit, 4 positions) to each ATA drive
  and registers it, so the disks get ids and names `ata0`… in probe order
  (primary master, primary slave, secondary master, secondary slave). A drive
  whose `init()` fails is logged and its slot freed; nothing is retried. The
  position table (`ata_position()`), channel statistics, last errors and lock
  statistics are available to core (the demonstration, the storage service).
  The probe's log lines name each channel's state and devices, each disk's
  IDENTIFY data, and a summary.
- **Supported hardware.** Observed: QEMU's PIIX IDE controller (`pc` machine)
  with a raw image as primary master (`QEMU HARDDISK`, 512-byte sectors, ATA-7,
  LBA48 and write cache reported) beside the CD-ROM drive as secondary master.
  Observed in the 9.3 demonstration: a second disk as primary slave (`ata1`,
  serial `QM00002`). Written for, not observed: disks on the secondary channel, the
  floating-bus path, 4096-byte logical sectors (parsed and accepted by the
  block layer), real hardware. Not supported: LBA48 commands, CHS-only drives,
  DMA, interrupt-driven completion, native-mode or PCI-relocated controllers,
  ATAPI devices, hot plug.
- **The development disk.** `make disk` creates `disks/valkryie-dev-disk.img`
  (32 MiB raw, `DISK_IMAGE`, `DISK_MIB`), only if it does not exist: a header
  in sector 0 and a footer in the last sector, no partition table. The
  directory is outside `build/` (so `make clean` keeps it) and ignored by Git.
  `make run-disk` boots the ISO with it as primary IDE master
  (`-drive file=…,format=raw,if=ide,index=0,media=disk -boot order=d`, the
  ISO stays the boot device); QEMU writes to the image directly, so it keeps
  its contents between launches.
- **Demonstration** (`kernel/storage/ata_demo.cpp`). With `atademo` (GRUB
  entry "VALKRYIE OS (ATA disk demo)") kmain starts the `ata-demo` process
  (`include/storage/demos.hpp` lists its 10 parts). It writes only to a disk
  whose sector 0 holds the development disk's header, only in the sectors the
  header names, and restores sectors 0 and the last after testing them; a
  record in sector 1 and a pattern in sectors 2–9 let the next boot check that
  the previous boot's writes survived. Its part 8 calls the channel directly,
  past the block layer, to send a read past the end of the disk to the drive
  and see the drive's own error.

### Storage I/O manager and partitions (ROADMAP 9.3)

Two core modules sit on the 9.1 block layer, and one small driver sits beside
it. The 9.1 interface and the 9.2 ATA driver are unchanged, apart from the new
kind `kPartition` and the registry's named registration (above):

- the storage I/O manager (`valk::storage::io`: `include/storage/io.hpp`,
  `kernel/storage/io.cpp`);
- the MBR parser and partition registry (`valk::storage::mbr`,
  `include/storage/mbr.hpp`; `include/storage/partitions.hpp`,
  `kernel/storage/partitions.cpp`);
- the partition device (`valk::drivers::block::Partition`,
  `include/drivers/partition.hpp`, `drivers/block/partition.cpp`).

Nothing in them allocates, and none of their calls may be made in interrupt
context.

- **The I/O manager is the one way in.** It serves the system services, the
  partition registry and the file systems to come. It works on registered
  devices by id (`find()` resolves a name) with five calls:
  - `read_sectors()` and `write_sectors()` move whole sectors; the buffer is
    exactly count × sector size.
  - `read_bytes()` and `write_bytes()` take any offset and length.
  - `flush()`.

  Every argument is checked before the first request. A refused call reaches
  neither the device nor the buffer:
  - `kNotFound` for an unknown device and `kNotReady` before the registry
    exists;
  - `kZeroLength`;
  - `kTooLarge`, above `kMaxTransferBytes` = 4 MiB, which bounds how long a
    call holds its disk;
  - `kOutOfRange`, computed without overflow, so LBA 2^64 − 1 and offset
    2^64 − 1 are refused, not wrapped;
  - `kBadBufferSize`;
  - `kBadBuffer` for a null buffer, one outside kernel memory, or one that
    wraps;
  - `kReadOnly`.

  A transfer is split into block requests of at most `kMaxRequestSectors` =
  128 sectors, and the block layer's own checks still apply to each one.
  `device_count()`, `device_at()` and `device_info()` list the devices with
  their geometry, their disk and their counters.
- **Byte ranges.** Whole sectors inside a range move straight between the
  device and the caller's buffer. A partly covered head or tail sector goes
  through the disk's scratch sector, which is static, one per disk lock and
  `kMaxSectorSize` bytes. It is read, patched and written back
  (read-modify-write, counted as a partial write).
- **Failures.** Transfers are not atomic across sectors: a call that fails
  part way leaves the sectors before the failure written. Its `Result` says
  what happened:
  - `m_done`: the sectors or bytes moved;
  - `m_lba`: the first sector of the failed request (device errors only);
  - `m_device`: the device's own status (`kIoError`, `kTimeout`, …).
- **One lock per disk.** A partition's calls lock its parent disk, so the
  partitions of a disk share one lock. The lock is held for a whole call: two
  calls on one disk never interleave, and a read-modify-write cannot lose
  another thread's bytes in the same sector.
  - It is a sleeping lock. A waiter sleeps on a wait queue in slices of 100
    ms and gives up after its timeout (`kLockTimeoutMs` = 10 s by default;
    `kLockTimeout`). If the holder's thread has ended, the waiter takes the
    lock over, so no wait is indefinite.
  - It is recursive. A `DeviceGuard` holds it across several calls of one
    thread, as a file system's multi-step update will, and keeps the device
    open meanwhile.
  - Lock slots are bound to a disk on first use and freed when it goes; there
    are at most `kMaxDevices`.
  - Below this lock, the ATA driver still serializes commands per channel
    (9.2).
  - At boot step 11 nothing else runs yet, so the boot-time scan never waits.
- **Counters.** Per device: successful reads, writes and flushes, bytes,
  block requests, partial writes, refusals, device errors and lock timeouts.
  Per disk lock: acquisitions, waits, timeouts and takeovers. Each device also
  keeps the last failed call (`Result`) and its time since boot.
- **MBR parser** (`storage::mbr`). It is constexpr and does no I/O. Its 44
  `static_assert`s (`kernel/storage/mbr_checks.cpp`, built by `make`) include
  the layout `make part-disk` writes.
  - Layout of sector 0: the disk signature at byte 440, four 16-byte entries
    at 446, and 0x55 0xAA at 510. Each entry gives a status byte, a type, and
    its start LBA and sector count; the CHS fields are ignored. The table
    counts in the device's own sectors, so on a 4096-byte-sector disk it
    counts 4 KiB sectors.
  - What sector 0 holds:
    - no boot signature: no table (`kNone`);
    - a status byte other than 0x00 or 0x80: a boot record, not a table
      (`kNotPartitioned`, for example a FAT volume boot record);
    - an entry of type 0xEE: a protective MBR (`kGptProtective`; GPT is not
      parsed);
    - otherwise an MBR.
  - A non-empty entry is accepted when it has at least one sector, starts
    after sector 0, ends inside the device and overlaps no earlier accepted
    entry. Otherwise it is rejected with a reason (`EntryCheck`).
  - Extended types (0x05, 0x0F, 0x85) are recorded as containers. Their EBR
    chain, with the logical partitions, is not read.
- **Partition registry.**
  - `scan(disk)` reads sector 0 through the I/O manager and parses it. It
    registers each accepted primary partition as a `Partition` device named
    after the disk and the slot (`ata0p1`…`ata0p4`, `ram0p2`) and remembers
    the scan (`find_scan()`, `partition_entry()`, `partition_of()`).
  - A registered partition keeps its disk open. The disk then cannot be
    unregistered, and a RAM disk cannot be destroyed (`kBusy`), until
    `remove_partitions(disk)` has unregistered the partitions; that call is
    itself `kBusy` while a partition is open.
  - Scanning a disk again first removes its partitions.
  - Partitions are never scanned (`kInvalidArgument`), so there is no nesting.
  - Limits: 16 remembered scans (`kMaxScannedDisks`) and 16 partition devices
    (`kMaxPartitionDevices`); 8 each before 11.10.
  - kmain calls `scan_all()` at boot step 11, after the ATA probe, and logs
    each disk's table. Since 11.10 it calls it again after the PCI drivers have
    attached (the VirtIO and SATA disks), and so does a successful `devctl
    attach`; `scan_all()` skips the disks it has scanned. A RAM disk is scanned
    only when its owner calls `scan()`. Nothing rescans a disk otherwise, and
    there is no hot plug.
- **Partition device** (`drivers::block::Partition`).
  - Its geometry is the window: `count` sectors from `start` of the parent,
    with the parent's sector size. The block layer therefore refuses a request
    that leaves the partition before `do_read()` or `do_write()` runs.
  - Those hooks check the window again, add `start`, and call the parent's
    public `read()` or `write()`, which checks the request against the parent.
    A partition-relative request cannot reach a sector outside its partition.
  - It has the parent's capabilities. Its model is the partition type's name
    (`"Linux"`, `"FAT32 (LBA)"`). `flush()` flushes the parent.
  - It has no hardware and no core services: core owns the objects.
- **The partitioned development disk.** `make part-disk` creates
  `disks/valkryie-part-disk.img` (`PART_DISK_IMAGE`) only if it does not
  exist. It is 64 MiB raw (131072 sectors of 512 bytes), written byte for byte
  with `printf` and `dd`:
  - a text header in the boot-code area;
  - the disk signature `VALK` (0x4B4C4156);
  - entry 1: bootable, type 0x0C, sectors 2048–34815, unformatted;
  - entry 2: type 0x83, sectors 34816–51199;
  - entry 3: type 0x05, sectors 51200–83967, with an empty EBR (0x55 0xAA
    only);
  - entry 4: empty;
  - text markers in the first and last sectors of entries 1 and 2 and in
    the disk's last sector.

  It follows the same rules as the 9.2 disk: ignored by Git, kept by `make
  clean`, never overwritten. The 9.2 disk is separate and is not touched.
  `make run-part-disk` boots the ISO with this disk as primary IDE master.
- **Demonstration** (`kernel/storage/io_demo.cpp`). With `iodemo` (GRUB entry
  "VALKRYIE OS (storage I/O demo)"), kmain starts the `io-demo` process. Its 12
  parts are listed in `include/storage/demos.hpp`.
  - It writes only to a disk whose sector 0 begins with the partitioned
    disk's header, and there only in the gap before partition 1 (sectors
    1000–1009) and inside partition 2. A record in partition 2's sector 1 and
    a 300-sector pattern let the next boot check the previous boot's writes.
  - A disk carrying the 9.2 header is only read.
  - The failure paths use a test device of the demonstration's own
    (`FaultDisk`, a memory-backed `BlockDevice` that fails from a chosen
    sector), registered under a name of its own, `fault0`.

### PCI (ROADMAP 10.1–10.3)

`include/pci/config.hpp` and `ids.hpp` are constexpr: the configuration space's
registers and fields, the mechanism #1 address and the ECAM offset, BAR decoding
and sizing, the capability IDs, the MSI and MSI-X layouts, and the names of
classes, vendors and devices (QEMU's i440FX and Q35 chipsets, its NICs, audio,
VGA, virtio, QEMU's own devices). `kernel/pci/pci_checks.cpp` checks them with
`static_assert`s (addresses, BAR sizes of 32- and 64-bit BARs, unimplemented
BARs, MSI fields, names, no duplicate table entries).

- **Access** (`kernel/pci/config.cpp`). `init_access(ecam)` picks ECAM when the
  MCFG gives a segment-0 window in the direct map and function 00:00.0 reads the
  same through it as through mechanism #1 (a wrong MCFG would otherwise send every
  access to memory that is not the bus); else mechanism #1 if `CONFIG_ADDRESS`
  keeps `0x80000000`; else no PCI. `read8/16/32` and `write8/16/32` refuse an
  access that is unaligned, beyond the function's space (256 bytes, 4096 through
  ECAM), on a bus outside the window, or without a mechanism: it reads all ones
  and is counted. Mechanism #1's two port accesses run with interrupts off.
- **Enumeration** (`kernel/pci/enumerate.cpp`). Breadth first from the root
  buses (bus 0, or one per function of a multi-function host bridge) through a
  bounded queue that takes each bus once; a PCI-to-PCI bridge's secondary bus
  joins it, as the firmware numbered it (no bus is renumbered; a bridge without
  numbers is logged and its buses are not scanned). Each function's header goes
  into a table of 64 (`pci::function(i)`, never changed after boot): IDs, class,
  revision, header type, command and status, BARs, interrupt pin and line, the
  bridge's buses, the bridge in front of it, and up to 12 capabilities (a walk of
  at most 48 entries, so a looping list ends), with the offsets of MSI, MSI-X,
  PCI Express and power management. BARs are sized with all ones written and the
  value restored, with the function's I/O and memory decoding off meanwhile;
  host bridges keep theirs (on some chipsets that would cut off memory). Each
  function is logged with its class, names, BARs, interrupt and capabilities.

### ACPI (ROADMAP 10.5, 10.6)

`include/acpi/tables.hpp` parses, as constexpr code over spans: the RSDP (both
checksums), the system description header, RSDT and XSDT entries, the generic
address structure, the FADT (the X_ blocks over the 32-bit ones from ACPI 2.0),
the MADT (local APICs and x2APICs, I/O APICs, interrupt source overrides, NMI
entries, the address override), the MCFG and the HPET table. Every read is checked
against the length first. `include/acpi/aml.hpp` finds `\_S0`–`\_S5` packages in
a definition block. `kernel/acpi/acpi_checks.cpp` runs both on sample tables
built at compile time with real checksums, malformed ones too.

- **Discovery** (`kernel/acpi/acpi.cpp`). The RSDP comes from Multiboot2 tag 15
  (2.0 and later) or 14 (1.0), which GRUB fills on BIOS and UEFI alike (on UEFI
  the only way to it, without the EFI system table); else from the EBDA's first
  KiB and 0xE0000–0xFFFFF. The XSDT where there is one, else the RSDT; every table
  it lists, then the DSDT the FADT names, is mapped through the direct map
  (header first, then its length, at most 4 MiB), recorded with its checksum and
  logged. A table with a bad checksum is listed and not used. The FADT, MADT, MCFG
  and HPET are parsed; each I/O APIC's version register is read for its number of
  inputs, the HPET's capabilities register for its timers and period. Tables stay
  in firmware memory, which the memory map does not mark available, so the frame
  allocator never hands it out.
- **Power management** (`kernel/acpi/power.cpp`, `include/acpi/power.hpp`). No AML
  runs, so only the fixed hardware is used:
  - *ACPI mode*: if `SCI_EN` is clear, `ACPI_ENABLE` goes to the SMI command port
    and `SCI_EN` is awaited for 300 ms at most (on the PIT's counter).
  - *Events*: every GPE is disabled and cleared (their handlers are AML), every
    fixed event disabled and cleared, then only the power button enabled, where
    the FADT says it is fixed hardware. The SCI (the FADT's ISA IRQ) gets a
    shared handler: a power-button press is cleared and wakes the `acpi` thread,
    which runs the handler `kmain` registered (log, then `sys::shutdown()`).
    Anything else found raised and enabled is cleared and disabled, so a
    level-triggered SCI cannot storm.
  - *S5*: `SLP_TYPa`/`SLP_TYPb` of `\_S5` in the DSDT or an SSDT go to PM1a (and
    PM1b) control, the type first, then with `SLP_EN`, the register's other bits
    kept. `sys::shutdown()` syncs the file systems, logs, then tries S5, then the
    emulators' ports.
  - *Reset*: the FADT's reset register (I/O, memory or PCI configuration space),
    tried by `sys::reboot()` before the 8042 and the triple fault.
  - *PM timer*: 3.579545 MHz, 24 or 32 bits (`pm_timer()`).

### Driver framework and device registry (ROADMAP 10.7, 10.8)

```mermaid
flowchart TB
    ACPI["acpi::init: MADT, HPET, FADT"] --> REG
    PCI["pci::enumerate: functions"] --> REG
    KMAIN["kmain: PIC, PIT, RTC, COM1,<br/>PS/2, framebuffer (with outcome)"] --> REG
    STO["storage registry: disks, partitions"] --> REG
    REG["dev:: registry: one record per device,<br/>a tree (root, platform, acpi, pci)"] --> BIND["bind_drivers: each PCI function<br/>offered to the driver table"]
    BIND --> DRV["Driver::attach(PciDevice&)<br/>interrupts off"] --> LATE["devices thread: Driver::start()"]
    DRV -- "add_disk() (Phase 11)" --> STO
    MGMT["devctl, Device Manager:<br/>detach / attach"] --> REG
```

- **The contract** (`include/drivers/driver.hpp`, `valk::drivers`). A driver is a
  static object with a name, the `DeviceClass` it serves and a match table
  (vendor, device, class, subclass, programming interface, each or `kAny`). It
  gets a `PciDevice`: configuration space and the capability list (since 11.2),
  `map_bar()` (a memory BAR as an `arch::MmioWindow` through `mm::map_mmio()`:
  the direct map below 4 GiB, an uncached mapping above, §4; an I/O BAR as a port
  base; decoding turned on), `set_bus_master()`, `request_interrupt()` (MSI-X,
  MSI or INTx from `best` down, §5) and `release_interrupt()`, `allocate_dma()`
  (whole pages, physically contiguous, below 4 GiB, zeroed; at most 16 buffers,
  four before 11.8) and `free_dma()`, `sleep_ms()`, `wait_until()` and
  `wake_waiters()` (waiting for the device, 11.6), `add_disk()` and
  `remove_disks()` (11.7), `set_status()` (the line the registry shows) and
  `log_line()` (a kernel log line about the device).
  A driver depends on this header and the HAL only: the manager implements the
  interface, so dependencies still point down (§1). `attach()` runs at boot with
  interrupts off; `start()`, optional, later in the `devices` thread with
  interrupts on (work that waits for the device); `detach()`, optional, from
  management. If `attach()` fails, the manager releases what the driver took
  (interrupt, DMA buffers). `kNotSupported` lets the next matching driver try.
- **MMIO** (`include/arch/x86/mmio.hpp`): `MmioWindow` holds a mapped register
  block and its size; each access is one volatile load or store of its width,
  checked to lie inside and be aligned (a wrong offset is a driver bug and
  panics). `subwindow()` (11.2) cuts a structure out of a BAR (a VirtIO
  capability's region, an AHCI port's registers), or returns an invalid window
  if it does not lie inside.
- **The drivers.** `drivers/edu/` drives QEMU's edu device: BAR0's identification
  and liveness registers at `attach()`, an MSI (else INTx), a DMA page; `start()`
  raises an interrupt itself, runs the factorial unit with its completion
  interrupt (10! = 3628800), and moves 256 bytes to the device and back by DMA,
  each step waiting for its interrupt; `detach()` releases the interrupt, turns
  bus mastering off and frees the page. The system drivers
  (`kernel/devices/system_drivers.cpp`) take the functions the kernel already
  drives otherwise and check before they claim: `host-bridge`, `isa-bridge` (the
  ICH9 LPC bridge's ACPI base), `pci-bridge` (its buses), `acpi` (the PIIX4 PM
  function's base against the FADT's), `ata` (an IDE controller in compatibility
  mode, the ATA PIO driver's disks; native-PCI mode is refused) and
  `framebuffer` (a display controller whose BAR holds the boot framebuffer, or
  VGA text). None can detach. Since Phase 11 the storage drivers `virtio-blk`
  and `ahci` (below) join them. Order: edu, virtio-blk (by vendor and device),
  acpi, ahci (by class `01:06:01`), host-bridge, isa-bridge, pci-bridge, ata,
  framebuffer: specific drivers before class drivers.
- **Future drivers** (USB, audio) plug in the same way, as the storage and network
  drivers did: a match table by class code (`0C:03:xx`, `04:03`), MSI or
  MSI-X, BAR windows for their registers, DMA buffers for their command lists and
  rings, `start()` for what waits on the device; each then registers with its
  subsystem. Until then the registry says which is missing ("no USB host controller
  driver yet"; "no network driver yet" for cards other than the e1000).
- **The registry** (`include/devices/manager.hpp`, `kernel/devices/`, `valk::dev`).
  Up to 96 records, ids stable from boot (1 is the root), never removed: a device
  changes state (`bound`, `no driver`, `unsupported`, `failed`, `detached`, `not
  used`, `absent`). Each has its parent (root → `platform`, `acpi`, `pci` → bridges
  → functions → disks → partitions; the framebuffer under its display
  controller), bus, class, name, description, driver, status line, PCI identity,
  interrupt (mode, line or vector, a live count read from the IRQ, PCI or MSI
  counters) and up to six resources (I/O ports, memory, IRQ, vector, bus range).
  Copies are taken with interrupts off; binding, `start()`, `attach()` and
  `detach()` run under a sleeping lock.
- **Management.** `dev::detach(id)` asks the driver to let go and releases what is
  left; `dev::attach(id)` offers the device to the drivers again and runs the new
  driver's `start()`. PCI functions only, from normal threads (they may sleep).
  The shell (`devctl`) and the Device Manager (§10) use them through
  `sys::device_detach()`/`device_attach()`; ring 3 cannot.

### Request engine (ROADMAP 11.6)

```mermaid
flowchart LR
    CALL["BlockDevice::read/write<br/>(storage::io, FAT32)"] --> RQ["RequestQueue::transfer:<br/>chunks of 16 KiB"]
    RQ -- "reserve a slot, copy in (write)" --> ISSUE["QueueBackend::issue:<br/>descriptors + notify, or<br/>command header + PxCI"]
    ISSUE --> DEV["device: DMA into<br/>the slot's bounce buffer"]
    DEV -- "MSI-X / MSI / INTx" --> IRQ["interrupt handler:<br/>reap(), complete(slot), wake"]
    IRQ --> WAIT["the caller in PciDevice::wait_until()<br/>(polled at boot)"]
    WAIT -- "copy out (read), release" --> CALL
    WAIT -- "timeout" --> REC["QueueBackend::recover:<br/>reset / COMRESET; slots in<br/>flight fail with kTimeout"]
```

`drivers::block::RequestQueue` (`include/drivers/request_queue.hpp`,
`drivers/block/request_queue.cpp`) is the part the VirtIO block and AHCI drivers
share. The block layer above stays synchronous; this is how a DMA backend serves it.
- **Slots.** A device has 1 to 8 slots (`kMaxSlots`). Each owns a 16 KiB bounce
  buffer, part of one DMA pool the driver allocated at attach. A slot is free,
  reserved (its caller fills it), in flight (the device has it) or done (its
  result waits for the caller). The table changes with interrupts off (one CPU).
- **A transfer.** A call is cut into chunks of at most a slot's buffer; the call
  reserves as many slots as are free, starts them all, then waits for the oldest,
  so a long transfer keeps several requests in flight and other threads' calls
  get slots of their own. Data is copied into the bounce buffer before a write
  and out of it after a successful read. The first failure ends the call; chunks
  not yet started are not started.
- **Waiting** (`PciDevice::wait_until(done, context, timeout)`, kernel/devices).
  In a thread with interrupts on, the caller sleeps on the device's wait queue
  and the interrupt handler's `wake_waiters()` ends the sleep; it also looks
  again every 100 ms (10 ms without an interrupt), so a lost interrupt costs time,
  not the request. A `TerminationHold` keeps the thread alive until its request
  is through, even if its process is ended meanwhile. At boot (attach, the
  partition scan, the mounts), with interrupts off, it polls the condition, which
  may reap the device itself, and measures time on the PIT's counter.
- **Completions.** The backend's `reap()` reports each finished slot with
  `complete(slot, status)`; a completion for a slot not in flight, or during a
  recovery, is counted (`m_bogus`) and ignored. The counters
  (`block::QueueStats`: submitted, completed, by interrupt or by polling, failed,
  timeouts, recoveries, most in flight) reach the shell through
  `sys::queue_info()` (`diskinfo`).
- **Timeouts and errors.** A slot not back within the driver's timeout (8 s; a
  flush 30 s), or an error after which the device has stopped (an AHCI task-file
  error: `request_recovery()`), makes the waiting thread run the backend's
  `recover(reason)`: it stops the device so that it touches no slot's memory any
  more, and starts it again. One thread recovers; the others wait for it. Then
  every slot still in flight fails with the reason (`kTimeout`, `kIoError`). If
  recovery fails the queue goes offline and every later call answers `kOffline`.
- **Why bounce buffers.** After a timeout the caller's buffer may be freed while
  the device could still finish the request. A device only ever writes into
  memory its driver owns for as long as the driver exists, so a late completion
  cannot corrupt anything. The cost is one copy per transfer.
- **Under QEMU** a VirtIO reset does not return until the requests in flight have
  finished (QEMU's virtio-blk drains them): with a 30 s backend latency the
  reset took 24.8 s (ROADMAP, Phase 11). A backend that never finishes would hold
  the CPU in that register write; the driver cannot bound it.

### VirtIO block (ROADMAP 11.2–11.5)

`drivers/virtio/` and `include/drivers/virtio/`, after the VIRTIO 1.x
specification; the driver is `virtio-blk`, matching `1AF4:1001` (transitional)
and `1AF4:1042` (modern).
- **Transport** (`pci_transport.cpp`, 11.2). The modern PCI interface only: the
  vendor-specific capabilities give the common configuration, the notification
  area (with its offset multiplier), the ISR and the device configuration, each
  a `subwindow()` of its BAR (wherever the firmware put it: above 4 GiB on Q35 with
  OVMF). A device without the common configuration is legacy-only and refused
  ("legacy-only device (no VIRTIO 1.0)"). A reset writes 0 to `device_status` and
  waits for it to read 0 (1 s).
- **Features** (`virtio.hpp`, 11.3). ACKNOWLEDGE, DRIVER, the 64 offered bits;
  VERSION_1 required, SEG_MAX, SIZE_MAX, BLK_SIZE, RO and FLUSH wanted;
  FEATURES_OK written and read back; FAILED on any refusal. The negotiation and
  the block configuration's layout are constexpr code checked at compile time
  (`virtio_checks.cpp`).
- **Virtqueue** (`virtqueue.cpp`, 11.4). One split queue (queue 0), its size the
  device's maximum up to 128 entries, the rings in one DMA page. A request is a
  chain of three descriptors: the 16-byte header, the data (one slot's bounce
  buffer, device-writable for a read) and the status byte. The available ring's
  index is published with release ordering and a full fence before the
  notification; the used ring is read with acquire ordering, and every entry must
  name the head of a chain in flight (others are counted and ignored). A short
  read (fewer bytes written than asked) is an error.
- **The disk** (`virtio_blk.cpp`, 11.5). Capacity and block size from the device
  configuration (512 to 4096-byte sectors), the serial by GET_ID; read, write,
  flush (if FLUSH was accepted), read-only if RO was. Slots: up to 8, as many as
  the queue holds three descriptors each. The interrupt: MSI-X entry 0 for the
  queue (configuration changes raise none), else INTx through the ISR, else the
  waits poll. `start()` reads sector 0 once interrupts are on and says whether the
  interrupt brought it back ("IRQ I/O ok").
- **Recovery.** A reset, then the same negotiation (the accepted features must
  not change) and queue setup with the same memory. Detach is refused while the
  disk or a partition is in use; otherwise the disk is unregistered, the device
  reset, the interrupt and the memory given back. An attach registers it again
  under the same name.

### AHCI and SATA disks (ROADMAP 11.8, 11.9)

`drivers/ahci/ahci.cpp`, `include/drivers/ahci.hpp` (the register layouts and the
FIS, checked at compile time in `ahci_checks.cpp`), after Serial ATA AHCI 1.3.1;
the driver is `ahci`, matching class `01:06:01`.
- **Controller** (11.8). The ABAR (BAR5); AHCI mode (GHC.AE); the BIOS/OS handoff
  when the HBA is AHCI 1.2 or later and CAP2 offers it (QEMU's ICH9 reports 1.0);
  an HBA reset (GHC.HR, 1 s); MSI-X or MSI, else INTx, else polling.
  Each implemented port is stopped (ST, then FRE, each within 500 ms), spun up if
  the HBA staggers spin-up, and checked for a link (PxSSTS.DET = 3). A port with a
  device gets one DMA page: the command list (1 KiB), the received-FIS area and
  eight command tables of one PRD entry each. The device signature decides: an
  ATA disk is used; ATAPI, port multipliers and enclosure bridges are logged and
  left alone (Q35's boot CD is on its built-in AHCI's port 2). Up to 4 controllers
  and 8 disks each.
- **Disks** (11.9). IDENTIFY DEVICE through the request engine, parsed by the ATA
  PIO driver's parser (`drivers/ata_identify.hpp`); LBA and DMA required. Reads
  and writes are READ/WRITE DMA EXT (LBA48), or READ/WRITE DMA on LBA28-only
  disks; FLUSH CACHE (EXT). Up to 8 command slots per port (at most the HBA's),
  non-queued: the HBA runs a port's issued commands one after another, no NCQ.
  The port interrupts on completions (DHRS, PSS, DSS, SDBS), errors and link
  changes; `reap()` clears PxIS and the HBA's bit first, then completes every slot
  whose PxCI bit cleared.
- **Errors** (AHCI 6.2.2). A task-file error, a host bus or interface error stops
  the port's command list. QEMU's HBA clears the failing command's PxCI bit as
  well, so every command found finished in that pass fails with `kIoError` (an
  error may be reported for a command that worked, never success for one that
  failed). The waiting thread recovers the port: ST off, errors cleared, a
  COMRESET if the device stays busy, ST on. A timeout recovers it the same way,
  always with a COMRESET. A port whose link does not come back goes offline; a
  link lost while running does the same.
- **Detach** is refused while a disk or partition is in use; otherwise the disks
  are unregistered, every port stopped and its memory given back.

### Storage drivers in the registries (ROADMAP 11.7, 11.10)

- **Registration.** A driver registers each disk with `PciDevice::add_disk()`,
  which calls the storage registry (the disk's `init()` runs then) and remembers
  the disk: named after its kind (`vblk0`, `sata0`), or under its earlier name
  when the driver registers it again after a detach. `remove_disks()` unregisters
  them with their partitions, all or nothing: `kBusy` while any of them, or a
  partition, is open (a mounted volume, a device in use).
- **Boot order** (`kmain`, `start_device_registry()`). The drivers attach with
  interrupts off and register their disks with polled I/O; `storage::scan_all()`
  then scans the new disks' MBRs, `fs::mount_all()` mounts their FAT32 volumes, and
  `dev::sync_storage_devices()` gives every block device its record. The legacy
  ATA disks were probed, scanned and mounted earlier, as before.
- **The device registry.** A disk's record hangs under the PCI function whose
  driver registered it, a partition's under its disk. Its status line is made
  from the disk's counters when a copy is taken ("160 reads, 0 writes, 0 errors"),
  and its interrupt is its controller's (mode, vector, live count).
  `sync_storage_devices()` runs again after each attach and detach: records of
  unregistered disks become `absent`, re-registered ones get their record back by
  name. The Device Manager and `devices`/`devinfo` show them (§10).
- **After an attach** (`sys::device_attach()`) the new disks are scanned and
  mounted as at boot; a detach first needs their volumes unmounted.
- **Demonstration** (`kernel/storage/disk_demo.cpp`). With `diskdemo` on the kernel
  command line, kmain starts the `disk-demo` process, which works on every VirtIO
  and SATA disk (its four parts are listed in `include/storage/demos.hpp`). It
  writes raw sectors only to a disk whose sector 0 begins `VALKRYIE-SCRATCH v1`,
  and files to the FAT32 volumes on those drivers' disks; an error disk (sector 0
  `VALKRYIE-ERROR v1`) is only read.

### Networking (ROADMAP 12.1–12.9)

```
ring 3   ping, netcat, ...  → user/net.hpp → system calls 24-33 (§9)
ring 0   shell, Network Manager → sys/net.hpp (kernel/services/network_service.cpp)
core     sockets → TCP | UDP | ICMP → IPv4 → ARP → Ethernet      (kernel/net/)
drivers  NetDevice (include/drivers/net_device.hpp) ← drivers/net/e1000.cpp
```

- **The device interface** (`drivers::net::NetDevice`) moves whole Ethernet frames and
  copies them: a driver's DMA buffers never leave it, as with the storage drivers. A
  driver registers a device with `PciDevice::add_netif()`; the stack names it `eth0`…
  (the same name after a detach and attach) and starts DHCP or applies the command
  line's `ip=`, `gw=`, `dns=`.
- **e1000** (`drivers/net/e1000.cpp`): 8086:100E and 8086:100F; 64 receive and 32
  transmit descriptors with 2 KiB buffers; MSI, else INTx, else polling. No offloads.
- **Execution.** A NIC interrupt clears its cause and wakes the `net` thread, which
  takes the received frames through the protocols and runs all timers (ARP, TCP,
  DHCP). The state is guarded with interrupts off, in short sections that never wait. A
  caller that waits sleeps on its socket's wait queue outside them, and looks the
  socket up again by id afterwards.
- **Packets** live in a fixed pool of 192 buffers of 2 KiB. A full pool drops the packet
  and counts it; nothing is allocated on the way.
- **ARP**: 32 entries for 5 minutes, up to three requests, packets held meanwhile.
- **IPv4**: every header checked. Routes: loopback, the interface's own subnet, else the
  first configured gateway. Packets are never fragmented; received fragments are
  dropped and counted.
- **ICMP** answers echo requests, sends port unreachable, and hands errors to the socket
  concerned. **UDP** checks and sends checksums.
- **TCP**: 16 KiB buffers each way, slow start only, a retransmission timer after
  RFC 6298 with go-back-N, in-order reception. After a timeout `SND.NXT` goes back to the
  first unacknowledged byte, while `SND.MAX` keeps the end of what was ever sent: an
  acknowledgment is valid up to `SND.MAX`, so one that was only late still moves the
  connection on. The same timer probes a closed window. TIME_WAIT lasts 10 s.
- **DHCP** runs per interface: six tries, then again every 30 s; renewal at half the
  lease. **DNS** asks the first interface's server for A records, three tries, and keeps
  16 answers for their TTL, missing names for 30 s.
- **Sockets**: 32, at most 12 per process. An id carries a generation, so an old one
  never finds a new socket. Only the owner may use a socket; `net::close_sockets_of()`
  closes them when the process ends (TCP still sends what was queued).
- **Trust.** Data from the network is checked before use (lengths, checksums, ids,
  sequence ranges), but the stack is not hardened: initial sequence numbers, ports and
  DNS ids are predictable, and there is no rate limit or firewall.

## 8. Filesystem architecture

```mermaid
flowchart TB
    SH["Shell: ls, cat, cd, mkdir, write, rm, mv, stat, attrib, mount, df, sync"] --> SVC["File services (sys/fs.hpp): open files per process, current directory, mounts, metadata, rename"]
    PROG["Ring-3 programs: user/file.hpp"] -- "open, read, write, close, stat (9.6, §9)" --> SVC
    SVC --> VFS["VFS: mount table and policies, access checks (fs/access.hpp), path lookup, VFS lock"]
    VFS --> RAM["ramfs on /"]
    INITRD["initrd.tar: Multiboot2 module"] -- "unpacked at boot" --> RAM
    VFS --> FAT["FAT32 (9.4): fs::FileSystem, nodes"]
    MNT["mount layer (fs/mounts.hpp): detect, mount, unmount"] --> FAT
    MNT --> VFS
    FAT --> CACHE["sector cache (9.5): FAT and directory sectors"] --> IO["storage I/O manager (9.3)"] --> BLK["block devices: ata0p1, ... (§7)"]
    FAT -- "file data" --> IO
    VOL["fs::Volume (9.1)"] -.-> BLK
```

- **VFS (ROADMAP 5.5, 9.4–9.6).** `include/fs/vfs.hpp`, `filesystem/vfs.cpp` (`valk::fs`).
  - **Nodes.** Every file system implements the abstract `fs::Node`
    (`include/fs/node.hpp`): `type`, `name`, `size`, `id`, `read`/`write` at an
    offset, `truncate(length)`, `lookup`, `child_at`, `create` and `remove`, with
    `fs::Status` results. 9.4 added `remove`, a length for `truncate` (it only
    emptied a file before), `file_system()` (the node's mounted file system, or
    null for the root ramfs), and the statuses `kIoError`, `kNoSpace`,
    `kNotEmpty`, `kReadOnly`, `kBusy`, `kCorrupt`, `kNotSupported` and
    `kFileTooLarge`. 9.5 added `rename(name, new_parent, new_name)` on
    directories, `attributes()`, `metadata()` (type, size, id, attributes and
    the creation, modification and access times, `fs::Metadata`) and
    `set_attributes()`, with defaults for file systems that keep neither
    times nor attributes (ramfs), and the statuses `kCrossDevice`,
    `kInvalidMove` and `kPermissionDenied`. Attributes are FAT's own flags
    (read-only, hidden, system, archive, `fs::kAttribute...`): FAT has no
    owners, groups or Unix mode bits, and the VFS does not invent them.
  - **Paths.** The VFS takes normalized absolute paths only.
    `include/fs/path.hpp` (constexpr) normalizes a path against a base (`.`, `..`,
    repeated slashes) and limits names to 63 and paths to 255 characters.
  - **Mount points (9.4).** The root ramfs stays on `/`. A mounted file system
    (`fs::FileSystem`, `include/fs/filesystem.hpp`) covers an existing directory:
    a path at or below a mount point continues in that file system's root, and
    the longest mount point that is a prefix of a path wins, so mounts nest. Up
    to 8 mount points (`kMaxMounts`). `fs::mount()` refuses `/`, a mount point and
    a file system mounted elsewhere; `fs::unmount()` refuses while another mount
    lies inside. `fs::remove()` refuses `/` and mount points (`kBusy`).
    `create()` and `make_directories()` cross mount points. Since 9.5 each
    mount point carries a policy (`fs::MountPolicy`: read-only or
    read-write); the root ramfs is read-write.

    Known limitation: mount points are compared with a path as text. FAT32
    ignores case and has 8.3 aliases, so a mount point on a FAT32 directory is
    found only under the spelling it was mounted with. Another spelling reaches
    the directory underneath.
  - **Access control (9.5).** `include/fs/access.hpp`: `check_access(policy,
    access, attributes)` is the one rule every changing VFS call asks before it
    reaches a file system: `create` and `make_directories` (`kCreate`),
    `remove` (`kRemove`), `rename` (`kRename`), `set_attributes`
    (`kSetAttributes`), and `fs::access(path, node, kWrite)`, which the file
    services ask when they open a handle for writing or truncate a file. A
    read-only mount refuses every change (`kReadOnly`), whatever the device
    could do. FAT's read-only attribute refuses writes, truncation and removal
    (`kPermissionDenied`) but not renaming, and `set_attributes` can clear it,
    as on other FAT systems. The FAT32 driver keeps refusing writes on its own
    when its device or mount is read-only and when the attribute is set, so a
    handle opened before `attrib +r` cannot write either. A file system that
    has stopped writing after a device error (9.6, below) counts as a read-only
    mount, whatever its policy says.
  - **Rename and move (9.5).** `fs::rename(from, to)` refuses `/`, a mount
    point, and a path with a mount point below it (`kBusy`); a directory moved
    into itself or below itself (`kInvalidMove`, by path, and again by the
    FAT32 driver through its parent pointers); a move between two file
    systems (`kCrossDevice`: nothing is copied); an existing target
    (`kExists`: no rename replaces an entry). It then calls `rename()` on the
    source's directory node with the target's directory node. The source is
    looked up before anything but the mount points is decided (9.6), so a
    missing one is `kNotFound` also when both paths are equal.
  - **Mount boundaries (9.6).** `fs::holds_mount(path)`: whether a file system
    is mounted on a path or below it; always true for `/`. `rename()` refuses
    such a path, and `sys::stat()` reports it (`FileStat::m_holds_mount`), so
    that a recursive removal, which the shell does entry by entry, refuses the
    path before it removes anything, at its start and at every level.
  - **The VFS lock (9.4).** Every VFS call and every use of a node happens with
    the VFS lock held: `fs::VfsGuard`, a recursive sleeping lock with
    takeover from an ended holder, like the disk locks of §7. Before 9.4 the
    callers turned interrupts off instead. A disk file system waits for its
    device and may sleep on the disk lock, which needs interrupts on. Holding
    interrupts off across several milliseconds of PIO would also stop the
    timer, the keyboard and the desktop. The file services, the ELF loader and
    the ELF demonstration now take the VFS lock; the loader holds it for the
    whole read of a file, so an unmount cannot free the node in between. Boot
    code before the scheduler may call the VFS without it, since nothing else
    runs then. Since 9.6 a thread that holds it is not ended with its process
    until it releases it (§6, *Deferred termination*); the takeover stays as a
    safeguard and logs a warning.
- **Open files (9.6).** `kernel/services/open_files.{hpp,cpp}`, private to the
  services: one table of 16 entries per process, for handles 3 to 18, each with
  a node, a position and the open flags. Kernel services and ring-3 programs
  use the same tables through the same `sys::open()`, `read()`, `write()` and
  `close()`; before 9.6 there was one table for all.
  - *Ownership.* A handle is looked up in the table of the calling thread's
    process only, so a number means nothing in another process. There are as
    many tables as process slots, static, so one is always free and opening a
    file allocates nothing for its entry. A process claims one with its first
    file.
  - *Independence.* Each `open()` gives a new entry: two on one file have
    positions of their own, and see each other's data and size at once, since
    both go through the file's one node.
  - *Lifetime.* Removing a file or unmounting its file system is refused
    (`kBusy`) while any process has it open, so an entry's node pointer never
    dangles. `close_all()`, the process manager's end hook (§6), closes what a
    process left open, however it ended. Closing does no I/O, since every
    `write()` is on the disk when it returns; that is why it can happen in the
    reaper, with interrupts off.
  - *Concurrency.* All under the VFS lock: calls of several processes happen
    one after another, each complete. An append goes to the file's end as it is
    at that moment.
- **File services (5.5, 9.4).** `kernel/services/file_service.cpp` keeps the
  current directory, one for the kernel's services, and the handles (above).
  9.4 adds `remove`, `truncate(path, length)`,
  `mount(device, path, flags)` (the directory is created if missing;
  `kMountReadOnly`), `unmount(path)` and `mount_info(index)` (index 0 is the
  root ramfs). The file services refuse to remove an open file or the current
  directory (or one above it), and to unmount a file system with an open
  handle, with the current directory inside it, or with another mount inside
  it (`kBusy`). The current directory is compared as text and then node by
  node, since another spelling can name the same FAT32 directory. New service
  statuses: `kNoSpace`, `kNotEmpty`, `kReadOnly`,
  `kBusy`, `kCorrupt`, `kTooLarge`. 9.5 adds `rename(from, to)` (refused for
  the current directory and those above it, which would leave it naming
  nothing), `set_attributes(path, attributes)`, `sync(flags)` (every mounted
  file system; `kSyncInvalidate` also drops their caches), a `FileStat` with
  attributes, the three times, the file system's type and whether it is
  mounted read-only, and the statuses `kCrossDevice` and `kPermissionDenied`.
  `open()` asks the access rules before it hands out a handle for writing,
  so a read-only mount or file refuses the open itself.
- **Directories, pipes and streams per process (ROADMAP 9.8).**
  - *Current directory.* `kernel/services/directories.cpp` keeps one normalized
    path per process (an entry per process slot). A process without an entry is
    in `/`. The process manager's start hook copies the parent's entry to the
    child, and its end hook drops it, both with interrupts off. So a program
    started by the shell starts in the shell's directory, and the shell's `cd`
    changes only the shell's. Relative paths of the file services and of the
    system calls resolve against the caller's entry. The rules above about the
    current directory (no remove, move or unmount of it or of one above it) now
    cover every process's directory: `directories::copy_entry()` gives the file
    services a copy of each entry to compare.
  - *Listing.* `read_dir(descriptor, index)` reads entry `index` of a directory
    open on a descriptor. There is no position in the descriptor, so a listing
    restarts or skips without seeking.
  - *Pipes.* `kernel/services/pipes.cpp`: 16 pipes of 4 KiB in a fixed table,
    with a reference count per end. A descriptor or a standard stream holds a
    reference to one end. A write waits while the pipe is full and a reader is
    left, and fails with `kBrokenPipe` once none is. A read waits while the pipe
    is empty and a writer is left, and returns 0 bytes once none is. Neither
    holds the VFS lock or a termination hold while it waits, so Ctrl+C can end a
    program blocked on a pipe. One CPU: interrupts off is the lock.
  - *Standard streams.* Each process has a standard input and output in its
    open-file table (`open_files.cpp`): by default the keyboard and the console,
    or a file or a pipe end set by `set_stream()`. The start hook gives the child
    the parent's streams and adds references, which is how the shell gives a
    program `<`, `>`, `>>` and `|`. A redirected input is read one line per
    `read`, as the keyboard is, so programs need not tell the two apart. When a
    ring-3 program writes its standard output to a pipe without readers, the
    kernel ends it with exit code 141 (128 + 13, as SIGPIPE). A direct `write`
    on a pipe descriptor returns −22 instead.
- **ramfs (5.5).** `filesystem/ramfs.cpp`. Directories keep their children
  sorted by name. A file's data is one heap buffer that doubles as it grows (64
  bytes at least). Since 9.4 `remove()` unlinks an entry, a file or an empty
  directory, and a removed file's contents are freed. The node itself is never
  freed, so a pointer someone still holds stays valid (an empty file). Since
  9.5 `rename()` moves the node itself to its new name and
  directory. ramfs keeps no times and no attributes.
- **initrd (5.5).** `make iso` packs `initrd/` into `build/initrd.tar` with GNU tar
  (USTAR, sorted names, owner 0, mtime 0, so the bytes depend on the files only),
  and GRUB loads it with `module2 /boot/initrd.tar initrd`. `include/fs/ustar.hpp`
  is a constexpr reader (magic, header checksum, octal fields, prefix + name,
  padding); `filesystem/initrd.cpp` normalizes each entry's path and creates its
  directories and files in the ramfs, parents first. The module is read in place
  through the direct map, and its frames stay reserved (the PMM reserves modules).
  Since 8.6 the archive is made from `build/initrd_root/`: `initrd/` plus `bin/`
  with the ELF programs (`userspace/programs/`, stripped), which the ELF loader
  reads from `/bin` (§9). The source tree `initrd/` holds no build output.
- **Volumes (ROADMAP 9.1).** `fs::Volume` (`include/fs/volume.hpp`,
  `filesystem/volume.cpp`) holds one registered device open and offers whole
  sectors and byte ranges through a caller-provided scratch sector. It calls its
  block device directly, outside the storage I/O manager and its disk lock
  (9.3). For that reason the FAT32 driver does not use it: it reaches the disk
  through `storage::io`, as §7 recommends. `fs::Volume` is unchanged and is used
  by the 9.1 demonstration only.
- **FAT32 (ROADMAP 9.4).** The format is `include/fs/fat32_format.hpp`, the
  interface `include/fs/fat32.hpp`, the driver `filesystem/fat32/`
  (`volume.cpp`: mounting, I/O, the FAT, clusters, directory slots; `node.cpp`:
  files and directories as `fs::Node`; the private `fat32_internal.hpp`).
  - **Format (constexpr, no I/O).** The format header covers:
    - the boot sector and BPB, parsed field by field (little-endian bytes,
      never a cast to a structure) and checked: a jump instruction, the
      `55 AA` signature, sector size 512–4096, a power-of-two cluster of at
      most 64 KiB, reserved sectors and FATs present, a FAT32 layout (no root
      entry count, no 16-bit FAT size), version 0.0, an FSInfo sector inside
      the reserved area, a root cluster on the volume, a FAT large enough for
      every cluster, and an active FAT when mirroring is off;
    - the type by cluster count alone: fewer than 65525 clusters is FAT12/16
      and refused;
    - FSInfo, FAT entry values (28 bits; the top 4 kept on writes), short 8.3
      names (exact names, basis generation, numeric tails, NT lower-case
      flags), long name entries (13 UTF-16 units each, ordinals, checksums),
      dates and times.

    `filesystem/fat32/format_checks.cpp` holds 89 `static_assert`s on them.
    Among them is a boot sector built like the one mtools' `mformat` writes
    for `make fat-disk`'s first partition, and the cluster count 81269 that
    `minfo` reports for it.
  - **Detection.** `fat32::probe(device)` reads sector 0 through the I/O
    manager and parses it. It also requires the BPB's sector size to be the
    device's (`kSectorSizeMismatch`) and the volume to fit inside the device
    (`kLargerThanDevice`): then no request of the file system can leave its
    partition. A disk's MBR is not a boot sector (no jump, `kNoJump`).
  - **Mounting.** `fat32::mount()` holds the device open (`storage::open()`), so
    it cannot be unregistered while mounted, and reads FSInfo. It scans the
    whole FAT once to count free and bad clusters: FSInfo's free count is only
    a hint, compared with the scan, and rewritten at the next change if it was
    wrong. It then checks the root directory's chain. At most one mount per
    device and 8 volumes at once. The volume is read-only when asked, or when
    the device is.
  - **I/O.** Only through `storage::io`, in volume-relative sectors. Every
    request is checked against the BPB's total sectors before the I/O manager
    checks it against the device. FAT and directory sectors go through the
    volume's sector cache (below; 9.5, replacing 9.4's one FAT sector and one
    directory sector): FAT sectors stay dirty until `commit()` or until their
    slot is replaced, and are then stored to every FAT copy (mirrored) or to
    the active one; directory sectors are written through. File data does not
    go through the cache: a 4 KiB transfer buffer moves it, up to the end of a
    cluster per call, and every data write first invalidates the cached
    sectors it covers (a cluster that held a directory may now hold data).
    The cache and the buffer live in the volume object (about 36 KiB of heap
    per mount).
  - **Chains.** Every value read from the FAT is classified before use
    (`Link`): the next cluster, the end of the chain, free, bad, reserved
    (1 and 0x0FFFFFF0–0x0FFFFFF6), or past the volume.
    - A file's chain must have exactly as many clusters as its size needs,
      then an end mark. A loop never ends, so it is caught after that many
      steps.
    - A directory's chain must end within the 65536-entry limit (2 MiB), which
      it may fill completely.
    - A node checks its chain once, on first use. A broken chain is
      `kCorrupt`, and its data is then neither read, written nor freed, so a
      cross-linked chain cannot free another file's clusters.
    - A cursor (index, cluster) makes sequential access cost one FAT lookup
      per cluster.
  - **Allocation.** Next fit from FSInfo's next-free hint, wrapping around
    once. Clusters are all-or-nothing per call: a write first takes every
    cluster it needs, and on `kNoSpace` gives them all back, so nothing of the
    write is stored. A new directory cluster is zeroed; file clusters are not
    (their bytes beyond the size are never read). Freed clusters move the hint
    down, so low clusters are reused first.
  - **Directories.** A scan assembles long names (last part first, ordinals
    counting down, every checksum equal to the short entry's) and skips
    deleted entries, orphaned long entries, the volume label, `.` and `..`.
    - A long name is used when it is complete, ASCII and at most 63
      characters. Otherwise the short name stands in, with NT case flags
      applied, so every entry has a name the VFS accepts.
    - Names compare without regard to case, against the long and the short
      name, so `LONGFI~1.TXT` opens "Long File Name Example.txt".
    - New entries:
      - an upper-case 8.3 name gets a short entry only;
      - a name that differs from one only by case gets that name in upper
        case plus long entries, as Windows does (`inner.txt`: `INNER.TXT`);
      - any other name gets its basis with the first free numeric tail
        (`LONGFI~1.TXT`, `LONGFI~2.TXT`).

      Names are refused that hold `" * : < > ? \ |`, end in a space or a dot,
      or exceed the VFS's 63 characters.
    - A new entry's slots are the first run of free slots (deleted or never
      used, each slot judged by its own first byte). The directory grows by a
      zeroed cluster when no run is long enough.
    - Removal marks the long and short entries deleted, then frees the chain.
    - Directories list in directory order, not sorted (`child_at`); a cursor
      continues a listing where the previous call stopped.
    - Lookup (9.5) first asks the nodes already made for the directory's
      entries, by name without regard to case: a path walked again costs no
      directory scan. Every change of a directory goes through its node and
      keeps that list current; a name not in it, or a short alias, is looked
      up on the disk.
    - Rename and move (9.5): the new entry is the old short entry's 32 bytes
      under the new name (attributes, creation and write times, first cluster
      and size kept; the NT case flags cleared), with long entries as the new
      name needs them, in the target directory's first free run. A moved
      directory's `..` then names its new parent (cluster 0 for the root).
      Then the old entries are deleted. A crash between the two leaves two
      entries naming the same clusters, as with other FAT implementations; a
      device error does not (*Failed writes*, below). A name that differs only
      in case renames
      the entry itself. The node keeps its identity, moves to the new
      parent's child list and takes the new position, so open handles stay
      valid.
  - **Nodes.** One heap object per entry met (lookup, listing, create), found
    again through its parent's child list by slot. The root is made at mount.
    A removed entry's node is marked deleted and unlinked, but kept until
    unmount, which frees every node and the volume. A node's `id` is a
    per-mount counter.
  - **Ordering and durability.** Every change holds the disk's lock
    (`io::DeviceGuard`) for the whole operation and ends with `commit()`: the
    FAT written back, FSInfo's free count and next-free hint, then FLUSH
    CACHE. When a call returns, its changes are on the disk.
    - A write stores data, then the FAT, then the directory entry (size,
      first cluster, time, archive bit). If anything fails, the clusters it
      added are freed again, but only once the entry on the disk reads back as
      the old one and the old last cluster ends the chain. Otherwise they stay
      in the file's chain, and its next write uses them: a chain too long (after
      a remount the file counts as corrupt), never a cluster in two files.
    - Truncation finds the place to cut first, then stores the smaller size,
      then frees the clusters. If the size cannot be stored, the file stays as
      it was.
    - Removal deletes the entries first, then frees the clusters.
    - A directory that had to grow for a new entry has its FAT on the disk
      before the entry is written into the new cluster (9.6).

    A crash between steps can leave lost clusters, which this driver then
    reports as a broken chain. It cannot leave an entry naming free clusters.
    There is no journal and no fsck.
  - **Failed writes (9.6).** A file system can be told that a write failed and
    not know whether the sector changed. The driver's rules:
    - *One sector decides.* `delete_slots()` marks an entry's slots deleted from
      the short entry back, with one store per sector. The first store, the
      short entry's sector, removes the file; if it is reported as failed, the
      sector is read again and the disk decides. Long name entries that a later
      store could not mark mean nothing without their short entry.
    - *An entry written in place* (size, first cluster, times, attributes) that
      is reported as failed is read again too: if the disk holds it, the write
      counts as done, so nothing undoes a change that happened.
    - *A move* writes, in this order: the FAT, if the target directory grew;
      the new entry; a moved directory's `..`; the old entry's deletion, the
      commit point. An error before it is undone: the old entry is confirmed on
      the disk, the `..` gets its old bytes back, and the new entry is
      retracted (deleted, or seen not to be live). An error after it is
      reported, but the move has happened, and the node follows its entry.
    - *A creation* that fails at its last step retracts the entry before it
      frees the cluster.
    - *When undoing fails too*, two entries may name the same clusters, and
      removing one would free them under the other. `stop_writes()` then makes
      the volume read-only until it is mounted again, drops the sector cache
      and logs an error that asks for a FAT repair tool. Reading goes on.

    Errors only: there is no journal, so power lost between the new entry and
    the old one's deletion still leaves both.
  - **Timestamps** come from the CMOS clock (`drivers::rtc`), or 1980-01-01
    without one: creation time (with its tenths field, which keeps the odd
    second), write time and access date on create; write time and access
    date on every write and truncation, the creation time kept. Reading does
    not update the access date (it would cost a write per read). Rename keeps
    every time. `metadata()` decodes them (`fat32::decode_date_time()`); a
    date of 0, as on the root, which has no entry, means "not kept".
  - **Attributes (9.5).** Read-only, hidden, system and archive map to
    `fs::kAttribute...`; `set_attributes()` rewrites them in the entry (the
    directory bit is the entry's kind, never changed) and keeps the times.
    The read-only bit refuses writes, truncation and removal. Writes set the
    archive bit, as before.
  - `fat32::volume_info()` and `fat32::chain_info()` expose the BPB, FSInfo
    and the counters, and a node's chain, for diagnostics and the
    demonstration.
- **Sector cache (ROADMAP 9.5).** `include/fs/sector_cache.hpp`,
  `filesystem/sector_cache.cpp` (`fs::SectorCache`): a bounded cache a disk
  file system owns per mounted volume.
  - 32 KiB of sector data inside the owner (64 sectors of 512 bytes, 8 of
    4096): nothing is allocated, and memory stays bounded however much is
    read.
  - The least recently used slot is replaced; a dirty one is stored first.
  - Per sector the owner chooses write-through (`write_through()`: stored now,
    kept clean) or write-back (`mark_dirty()`: stored by `flush()` or when
    replaced). FAT32 writes directory sectors through and keeps FAT sectors
    dirty until `commit()`, so a call that changes many FAT entries in one
    sector stores that sector once per copy.
  - Explicit invalidation: `invalidate(first, count)` drops sectors that are
    about to be overwritten by other means (a dirty one there is a bug);
    `invalidate_all()` stores and drops everything.
    `FileSystem::invalidate_caches()` and the service `sync(kSyncInvalidate)`
    reach it, so a volume written behind the file system's back can be
    re-read.
  - The owner's `Backend` (`load_sector`, `store_sector`) reads and writes
    through the storage I/O manager: the block layer, the I/O manager and its
    disk lock are unchanged. It is not a general block cache below every
    user of a disk; raw sector reads and writes (the storage shell commands,
    the demonstrations) bypass it.
  - Counters (hits, misses, replaced, stores, invalidated, slots in use) are
    in `fat32::VolumeInfo` and in the kernel log when a volume is unmounted
    or its cache dropped.
  - A sector whose write-through the device refuses is dropped (9.6): the next
    `get()` reads what the disk holds. `discard()` drops everything, dirty
    sectors included, for an owner that has stopped writing.
- **Status of 9.5 and 9.6.** This section describes what is implemented. QEMU
  sessions on 2026-12-14 and 2026-12-15 demonstrated metadata, rename and move,
  the mount policy and the read-only attribute, recursive removal and its
  refusal at mounts, open files of several processes, and directory moves with
  errors injected at three different sectors and during the undoing. One more
  on 2026-12-16 showed a truncation and a first write whose entry the disk
  refused, and a directory that cannot be read. Slot replacement, ramfs
  renames, renames of open files and failures in other places have not been
  seen running: ROADMAP.md, tasks 9.5 and 9.6 and the stabilization pass.
- **Mount layer (ROADMAP 9.4).** `include/fs/mounts.hpp`, `filesystem/mounts.cpp`.
  It joins the storage registry, the FAT32 driver and the VFS, so the VFS never
  sees devices and the driver never sees paths.
  - `fs::detect(device)` recognizes the file system on a device (FAT32 only).
  - `fs::mount_device(name, path, flags)` checks the device and the file system
    before it creates the directory (`kMountCreatePath`), so a refused mount
    leaves nothing behind.
  - `fs::unmount_path(path)` syncs and frees the file system. If the sync
    fails, it puts the mount back, with its policy.
  - Since 9.5 a mount's policy comes from its flags (`kMountReadOnly`), and
    `fs::sync_all(invalidate)` syncs (or drops the caches of) every mount.
  - `fs::mount_all()` runs at kmain step 11, after the partition scan and the
    root ramfs. It creates `/mnt` and mounts every FAT32 volume of a
    registered device on `/mnt/<device>`, logging each one with its label,
    size and free space. Mounting writes nothing to the disk.
  - Since ROADMAP 11.10 it runs again for the disks that come later: after the
    PCI storage drivers attach at boot (VirtIO, SATA) and after a `devctl
    attach`. Devices mounted already are skipped. A device without the write
    capability (a VirtIO disk with RO, ATA disks under `ataro`) is mounted
    read-only (`kMountReadOnly`).
- **The FAT32 development disk (ROADMAP 9.4).** `make fat-disk` runs
  `scripts/make-fat-disk.sh`, which makes `disks/valkryie-fat-disk.img` only if
  it does not exist. It is ignored by Git and kept by `make clean`, like the
  other two disks. It is 128 MiB raw, with an MBR (disk signature `VFAT`):
  - **entry 1**, type 0x0C, sectors 2048–165887: FAT32 `VALKFAT32`, 1 KiB
    clusters, 81269 of them, with mtools' test files: short and long names,
    NT case flags, three nested directories, a 31-cluster text file, an
    empty file, and a 40-entry directory;
  - **entry 2**, type 0x0C, sectors 165888–235519: FAT32 `VALKFULL`, 512-byte
    clusters, 68528 of them. A filler leaves exactly 64 free, and three files
    have broken chains on purpose: a loop, a reserved value and a bad
    cluster, patched into both FATs;
  - **entry 3**, type 0x83, sectors 235520–243711, and the gap before entry 1
    and the sectors after entry 3: text markers that no FAT32 operation may
    touch.

  mtools (`mformat`, `mmd`, `mcopy`) formats and fills the image; it is
  already required by `grub-mkrescue`. It is also the independent check:
  `mdir`, `mtype`, `mshowfat` and `minfo` read back what the kernel wrote.
  `make run-fat-disk` boots the ISO with this disk as primary IDE master.
- **Demonstration** (`kernel/storage/fat32_demo.cpp`). With `fatdemo` (GRUB
  entry "VALKRYIE OS (FAT32 demo)"), kmain starts the `fat-demo` process. Its
  ten parts are listed in `include/storage/demos.hpp`. It writes only to a
  disk whose sector 0 carries the FAT disk's signature, and only through the
  file system: `/demo` on `VALKFAT32`, and a test file on `VALKFULL` that it
  deletes again. It leaves partition 1 mounted where the boot put it.

## 9. User-space architecture

- **Target (P2).** Ring-3 processes run static ELF64 binaries. Syscalls go through
  `SYSCALL` or `int 0x80`: the number in `rax`, arguments in `rdi, rsi, rdx, r10, r8, r9`, the
  result in `rax` (negative values are errors). The set grew from 8.5A's `exit`,
  `write`, `getpid`, `yield`, `uptime` and `get_process_info` by 9.6's `open`,
  `read`, `close` and `stat` and by 9.7's `spawn`, `wait`, `terminate` and
  `read_key`, and goes on towards `readdir` and `meminfo`.
- **Ring 3 (ROADMAP 8.4).** The foundation: `include/process/user_context.hpp`
  (the context), `include/process/user_mode.hpp` and
  `kernel/process/user_mode.cpp` (handlers, loader, demonstration),
  `include/interrupts/user_entry.hpp` (the dispatcher's hooks).
  - *User context.* `user::UserContext`: RIP, RSP, RFLAGS, the CS and SS
    selectors (`0x23`, `0x1B`, RPL 3) and three arguments for RDI, RSI and RDX.
    `is_valid_context()` (constexpr) requires RIP in the user half, RSP 16-byte
    aligned (the System V entry alignment) and in it, exactly the user
    selectors, and RFLAGS with IF and bit 1 and nothing beyond the status flags
    and DF, so never IOPL, TF, NT, AC or VM. `to_frame()` turns it into the
    `InterruptFrame` that `interrupt_return` pops: every other register 0, so
    no kernel value, no kernel stack address included, reaches ring 3. The
    initial RFLAGS are `0x202`: interrupts on, IOPL 0, so `in`, `out`, `cli`,
    `sti` and `hlt` fault. DS, ES, FS and GS are not part of it: `iretq` to
    ring 3 nulls those that hold the kernel selector, 64-bit mode ignores DS
    and ES, and FS and GS keep base 0, which ring 3 cannot change.
  - *Entry.* `proc::spawn_user()` checks the context and, with
    `user::entry_is_mapped()`, that RIP's page is present, user and executable
    and the page below RSP present, user and writable, at every level of the
    walk. Anything else is `kBadUserContext`, and nothing runs. The thread's
    first switch pops its initial frame (§6) and executes `iretq`, which loads
    CS, RIP, RFLAGS, RSP and SS together: ring 3 starts with interrupts on and
    its kernel stack empty. The CPU loads the frame's selectors only after its
    checks (DPL 3 descriptors, RPL 3), so a bad frame faults in ring 0, a
    kernel bug, never in ring 3.
  - *Back into the kernel.* Only through the entry stubs, on the thread's
    kernel stack at RSP0 (§5): hardware interrupts (the timer preempts ring 3
    as it preempts ring 0, and the switch happens inside the kernel), the
    program's exceptions, `int 0x80`, and since 8.5A `SYSCALL`, whose stub
    builds the same frame. The frame holds all 15 general
    registers and the user RIP, CS, RFLAGS, RSP and SS, and the return restores
    them all; a system call changes only RAX (and, through `SYSCALL`, RCX and
    R11, as the instruction does). The kernel has no x87 or SSE
    state of its own (`-mgeneral-regs-only`), and saves none for programs.
  - *Memory protection.* A program's pages come from its own address space
    (8.2): code user, read and execute, never writable (it is copied in
    through the direct map, never through the user mapping); stack user, read
    and write, NX when the CPU has NX. The pages around them are unmapped, so
    a stack overflow or a stray pointer faults. The kernel half has no entry
    with the user bit at any level, so every kernel address, the direct map
    included, faults from ring 3. Ports fault (IOPL 0, no I/O bitmap), and
    every gate but `0x80` has DPL 0.
  - *Faults.* The dispatcher passes a program's fault to the ring-3 module,
    which runs it in the faulting thread, with interrupts on (ring 3 held
    nothing of the kernel's). It logs the process, the thread, the exception,
    RIP, RSP and error code, and for a #PF the access, the address and whether
    it is kernel memory. Then `proc::detail::exit_on_fault()` records a
    `proc::FaultInfo` (thread, vector, error code, RIP, RSP, CR2) and ends the
    process as `exit()` does, with `ExitReason::kFaulted` and exit code 128 +
    vector (`proc::fault_exit_code()`). The kernel goes on. An exception in
    ring 0, or NMI, #DF or #MC anywhere, still panics with its report.
  - *System calls.* 8.4 put in the gate with one call, `exit`. Since 8.5A
    the system-call layer below owns them.
  - *Flat programs.* Not ELF: ELF executables have their own loader since
    8.6 (below). `user::spawn_flat(FlatProgram)` loads
    position-dependent 64-bit code at `user::kCodeBase` (`0x400000`, up to 64
    KiB) in a new address space, maps a 16 KiB stack below `user::kStackTop`
    (one page below `mm::kUserEnd`), and calls `proc::spawn_user()`.
  - *Demonstration.* With `ring3demo` on the kernel command line (the GRUB
    entry "VALKRYIE OS (ring 3 demo)"), `kmain` starts two programs after the
    shell, each a process of its own. `ring3-exit` makes an unknown system
    call, checks that RAX came back −1, sums 10 down to 1, passes the result
    through its stack and exits with code 55. `ring3-fault` reads the first
    byte of the direct map and is ended by the page fault. Their outcome is in
    the kernel log. Without the word nothing runs in ring 3.
  - *Exercised so far.* On 2026-12-12 the demonstration ran in QEMU from a
    development ISO (evidence: ROADMAP 8.4). It showed: entry through `iretq`;
    `int 0x80` from ring 3 both ways (the unknown call returned −1, `exit` ended
    the process with code 55); a ring-3 #PF on kernel memory, ended with code 142
    (128 + 14); each program on its own PML4; the kernel and shell went on.
    Implemented above but not exercised yet: preemption of a ring-3 thread by
    the timer, `terminate()` of a ring-3 process, and exceptions other than #PF.
- **System calls (ROADMAP 8.5A).** The kernel side of the system-call
  interface, and a demonstration of it. Implemented, built with zero
  warnings, and **demonstrated** on 2026-12-13 in QEMU (BIOS, `qemu64`) with
  the Phase 8.5A development ISO: eight ring-3 programs used every call through
  `SYSCALL`, five of them also through `int 0x80`, plus unknown numbers and
  invalid buffers, and all ended as expected (evidence: ROADMAP 8.5A). Not
  exercised: the list under *Safety notes and limitations* below and the
  ROADMAP's 8.5A backlog.
  - *Layers.* Ring 3 enters through either of two stubs, which build the same
    `InterruptFrame` (vector `0x80`) and call `interrupt_dispatch()`. Its
    system-call handler, the frame adapter in `kernel/syscall/syscall.cpp`,
    copies RAX and the six argument registers into a `syscall::Request`,
    enables interrupts, calls `syscall::dispatch()`, disables them and writes
    the result to the frame's RAX. `dispatch()` (`kernel/syscall/dispatch.cpp`)
    knows no registers, stub or frame: a number below `kCallCount` indexes a
    constant table of the calls in `kernel/syscall/calls.cpp` and
    `file_calls.cpp` (9.6), anything else is
    `kErrorNoSuchCall`. Ring 3 reaches those functions (six, ten since 9.6) and
    nothing else.
    `syscall::init()`, after `user::init()` in `kmain`, installs the handler
    (taking it over from 8.4's ring-3 module) and then turns `SYSCALL` on.
  - *Register convention* (`include/syscall/abi.hpp`, self-contained so that
    programs can share it). RAX the number in, the result out; arguments
    RDI, RSI, RDX, R10, R8, R9 (R10, because `SYSCALL` overwrites RCX). A result
    ≥ 0 is the value, < 0 an error: −1 no such call (8.4's value, kept), −2
    invalid argument, −3 bad address, −4 not permitted, −5 not found; the further
    codes are under *Files* (9.6) and *Programs* (9.7), below. Every
    other register is preserved; `SYSCALL` clobbers RCX and R11, `int 0x80`
    nothing.
  - *Calls.*

    | RAX | Call | Arguments | Result |
    |---|---|---|---|
    | 0 | `exit` | code (low 32 bits) | does not return; ends the caller's process (`proc::exit()`) and logs `user: process <pid> exits with code <code>` as 8.4 did, unless whoever started it reports the end itself (9.7: the shell, a program) |
    | 1 | `write` | descriptor, buffer, length | bytes written, at most `kMaxWriteLength` (4096) per call; to channel 1 (`kChannelConsole`, the kernel log's sinks) or, since 9.6, to an open file |
    | 2 | `getpid` | none | the caller's PID |
    | 3 | `yield` | none | 0, after `sched::yield()` |
    | 4 | `uptime` | none | milliseconds since the timer started |
    | 5 | `get_process_info` | pid (0: self), buffer, size | 64, after a `ProcessRecord` is written: PID, parent, state, thread counts, children, CPU and start time in ms, name |
    | 6 | `open` (9.6) | path, flags | a descriptor, 3 or more |
    | 7 | `read` (9.6) | descriptor, buffer, length | bytes read, at most `kMaxReadLength` (4096) per call; 0 at the end of the file. Descriptor 0 (9.7) is the keyboard: an edited line |
    | 8 | `close` (9.6) | descriptor | 0 |
    | 9 | `stat` (9.6) | path, buffer, size | 56, after a `FileRecord` is written: size, id, type, attributes, read-only mount, three times, file system |
    | 10 | `spawn` (9.7) | path, array of string addresses, count, flags | the new child's PID |
    | 11 | `wait` (9.7) | pid (0: any child), buffer, size, flags | the child's PID, after a 24-byte `ExitRecord` is written: PID, code, reason, exception vector, CPU time; 0 with `kWaitNoHang` if none has ended |
    | 12 | `terminate` (9.7) | pid, code | 0; the caller's own children only |
    | 13 | `read_key` (9.7) | buffer, size, timeout in ms | 8, after a `KeyRecord` is written: key, character, modifiers; 0 if the time ran out |
    | 14 | `change_directory` (9.8) | path | 0; the caller's current directory changes |
    | 15 | `current_directory` (9.8) | buffer, size | the length of the absolute path, after it is copied with a NUL |
    | 16 | `read_directory` (9.8) | descriptor, index, buffer, size | 80, after a `DirRecord` is written: size, type, name (63 characters at most); 0 past the last entry |
    | 17 | `make_directory` (9.8) | path | 0 |
    | 18 | `remove` (9.8) | path | 0; a file or an empty directory |
    | 19 | `rename` (9.8) | from, to | 0; within one file system, `to` must not exist |
    | 20 | `pipe` (9.8) | buffer, size | 0, after a 16-byte `PipeRecord` is written: the read and write descriptors |
    | 21 | `set_stream` (9.8) | stream (0 input, 1 output), descriptor | 0; a descriptor below 3 puts back the keyboard or the console |
    | 22 | `device_info` (10.9) | index, buffer, size | 328, after a `DeviceRecord` is written: id, parent, bus, class, state, flags, PCI identity, interrupt mode, line, vector and count, name, description, driver, status, six resources; 0 past the last device |
    | 23 | `hardware_info` (10.9) | buffer, size | 144, after a `HardwareRecord` is written: flags (ACPI, XSDT, local APIC, ACPI mode, S5, power button, reset register, HPET, PM timer, ECAM), ACPI revision and OEM, processors, I/O APICs, MSI vectors and deliveries, PCI functions, buses and bridges, the PM timer, the HPET, the registry's counts |

    Calls 22 and 23 (`kernel/syscall/hardware_calls.cpp`) copy what the hardware
    services (`sys/hardware.hpp`) answer into the ABI's fixed records; the records
    carry physical addresses of device registers (as `lspci` shows them) and no
    kernel address. They are read-only: detaching and attaching drivers is for the
    kernel's own services. The user library wraps them (`include/user/hardware.hpp`:
    `device_info(index, record)`, `hardware_info(record)`, names for the numbers),
    and `/bin/hwinfo` (`userspace/programs/hwinfo.cpp`) prints a summary and the
    device tree (an explicit stack, no recursion), `list`, `pci`, `irq`, or one
    device.

    The networking calls (12.10, `kernel/syscall/net_calls.cpp`). A handle is a socket id,
    not a file descriptor; addresses are IPv4 in host byte order; a timeout is in
    milliseconds, at most a day, or 2^64−1 for none:

    | No. | Call | Arguments | Result |
    |---|---|---|---|
    | 24 | `socket_open` | type: 1 UDP, 2 TCP, 3 ICMP echo | a handle |
    | 25 | `socket_bind` | handle, port (0: any free one) | 0 |
    | 26 | `socket_connect` | handle, address, port, timeout | 0; UDP: sets the peer |
    | 27 | `socket_listen` | handle, backlog (1–8) | 0 |
    | 28 | `socket_accept` | handle, timeout | the connection's handle |
    | 29 | `socket_send` | handle, buffer, length, address, port (0, 0: the peer) | bytes taken: TCP may take fewer, −26 if its buffer stayed full for 1 s |
    | 30 | `socket_receive` | handle, buffer, length, record or 0, timeout | bytes; 0 at the end of a TCP stream; the record is a 16-byte `SocketAddressRecord` |
    | 31 | `socket_close` | handle | 0 |
    | 32 | `resolve` | name, record, size, timeout | the number of addresses in the 24-byte `ResolveRecord` |
    | 33 | `time_us` | none | microseconds since boot |

    Their errors are new too: −26 timed out, −27 unreachable, −28 refused, −29 reset, −30 not
    connected, −31 address in use, −32 host not found, −33 message too long. The user's
    ranges are checked before a datagram leaves its queue, since it can be read only once,
    and data is copied with `vmm::copy_from_user()`/`copy_to_user()` through the stack's
    `Source` and `Sink`. `include/user/net.hpp` wraps the calls and builds `ping()` and
    `send_all()` on them. Configuration is not a system call: only `sys/net.hpp` has it,
    for the shell and the Network Manager. The 8.5A demonstration's "first number past
    the table" is now 34.

    `exit` takes no PID, so it cannot end another process; `wait` and `terminate`
    reach the caller's children only. `get_process_info` answers for the caller and
    its children only (−4 for any other existing process) and copies no kernel
    or physical address, no fault details and no memory figures. `write` to the
    console shows bytes other than printable ASCII, `\n` and `\t` as `?`, so a program cannot
    send escape or control sequences to the terminal.
  - *Privilege transitions.* `int 0x80` is 8.4's gate (§5). `SYSCALL`, where
    CPUID 0x80000001 EDX bit 11 reports it, is set up by
    `intr::enable_syscall_instruction()` (`kernel/interrupts/syscall_entry.cpp`):
    `STAR` = kernel CS `0x08` in bits 47–32 (SS `0x10` follows) and `0x10` in
    bits 63–48, so `SYSRET` loads SS `0x1B` and CS `0x23`, checked by
    `static_assert` against the GDT; `LSTAR` = `syscall_entry`; `CSTAR` = a stub
    that panics (no segment allows compatibility mode, so it cannot be
    reached); `FMASK` clears IF, TF, DF, IOPL, NT, RF and AC; then `EFER.SCE`,
    last. Without the CPUID bit `int 0x80` stays the only entry.
    `syscall_entry` (`kernel/interrupts/syscall_entry.asm`) stores the user RSP
    in a scratch quadword, loads RSP from the TSS's RSP0 (the stack an
    interrupt from ring 3 gets) and pushes SS `0x1B`, the user RSP, R11 as
    RFLAGS, CS `0x23`, RCX as RIP, error code 0, vector `0x80` and the 15
    general registers. One CPU and IF = 0 make the single scratch safe; there
    is no `SWAPGS`, since the kernel does not use GS. On the way back
    `syscall_entry_dispatch()` picks `SYSRET` only for a frame with exactly the
    user selectors, puts RIP in the frame's RCX and the RFLAGS for ring 3 in
    its R11 (the program's status flags, TF, DF, NT, AC and ID; IF and bit 1
    set; never IOPL, RF, VM, VIF or VIP), and the stub loads the user RSP with
    interrupts off right before `sysretq`. Any other frame returns through
    `interrupt_return`'s `iretq`. A RIP outside the lower canonical half,
    which a real `SYSCALL` cannot produce, would make Intel's `SYSRET` raise #GP in
    ring 0 on the program's stack; such a return ends the process as that #GP
    instead.
  - *User memory* (`include/memory/user_access.hpp`, `kernel/memory/`, since
    only the memory module may turn integers into pointers). The kernel never
    dereferences a user pointer. `vmm::copy_from_user()`, `copy_to_user()` and
    `check_user_range()` first require the whole range in
    [`kUserBase`, `kUserEnd`) without overflow (`mm::is_user_range()`), so no
    kernel address passes. Then, page by page, they walk the caller's own
    address space (`proc::current_address_space()`): every level present and
    user, and writable for a write (`vmm::allows_user_access()`, shared with
    8.4's entry check). They copy through the direct map to the frame that the
    walk found. Each page's walk, checks and copy run under one
    `InterruptGuard`, so the mapping cannot change in between. A failing page
    ends the copy with a status (−3 to the program) and no fault. `write`
    checks its whole range before writing anything and, to the console, copies
    128 bytes at a
    time into a stack buffer. `copy_string_from_user()` (9.6) reads a string
    page by page up to its NUL, so a path may end right before a page that is
    not the program's.
  - *Files (ROADMAP 9.6, `kernel/syscall/file_calls.cpp`).* The five calls are
    thin: they check and copy what comes from user memory, call the file
    services (§8) that the shell uses, and translate the result. Descriptors,
    access rules, mounts and file systems are the same for ring 0 and ring 3.
    - *Descriptors.* 0 to 2 are the standard channels: 0, the standard input, for
      `read` (9.7), and 1, the standard output, for `write` (−2 for any other use).
      They are the keyboard and the console unless the process's streams were set
      (9.8, §8). From 3 on they are the process's own open files and pipe ends
      (§8), at most 16.
    - *Paths* are copied into the kernel once, then used: NUL-terminated, at most
      255 characters. Until 9.8 they had to be absolute; since 9.8 a relative path
      starts at the caller's current directory. `.`, `..` and mount points work
      as in the shell.
    - *Flags.* `kOpenRead`, `kOpenWrite`, or both; with writing also
      `kOpenCreate`, `kOpenTruncate`, `kOpenAppend`. Anything else is −2, so
      that new bits can get a meaning later.
    - *Data* passes through one static 4 KiB buffer, under the VFS lock, which
      each call holds from the first copy to the last. A `write` copies all its
      bytes before the file changes. A `read` checks the whole buffer for
      writing before it reads, so a bad address loses no data and moves no
      position.
    - *`FileRecord`* is zeroed before it is filled, and has a fixed layout
      checked by `static_assert`s, like `ProcessRecord`.
    - *Errors.* One switch turns the services' statuses into the ABI's codes:

      | Code | Meaning | Code | Meaning |
      |---|---|---|---|
      | −2 | invalid argument | −11 | read-only mount |
      | −3 | bad address | −12 | no space left |
      | −4 | read-only file | −13 | file too large |
      | −5 | no such file or directory | −14 | busy, try again |
      | −6 | bad descriptor: not open, or not for this | −15 | I/O error |
      | −7 | too many open files | −16 | file system corrupted |
      | −8 | not a directory | −17 | out of kernel memory |
      | −9 | is a directory | −18 | not supported |
      | −10 | path or name too long | | |

      A transfer that fails after some bytes returns their number; the next call
      meets the error again. 9.7 added −19 to −21 (*Programs*, below); 9.8 adds −22
      broken pipe, −23 the name exists, −24 directory not empty, −25 across file
      systems.
    - *Directories and pipes (ROADMAP 9.8, `kernel/syscall/directory_calls.cpp`,
      `file_calls.cpp`).* Calls 14 to 21 are as thin as the others: they copy paths
      and records and call the file services. `read_directory` and `pipe` fill
      records with a fixed layout, checked by `static_assert`s. A child inherits the
      caller's current directory and both standard streams. `pipe` gives the caller
      two descriptors; a parent passes one to a child by making it a stream with
      `set_stream`, starting the child, then putting its own stream back and
      closing the descriptor (the `pipetest` program does this).
    - *Demonstration* (`kernel/syscall/file_demos.cpp`, `filedemo`, GRUB entry
      "VALKRYIE OS (user file demo)"): the `file-demo` process runs three ELF
      programs from `/bin` on the FAT32 development disk: `files`, one alone
      with every refusal; `fileshare`, three at once on a shared file;
      `filewriter`, terminated while it writes. It checks how they end and what
      they leave.
  - *Programs and the keyboard (ROADMAP 9.7, `kernel/syscall/process_calls.cpp`,
    `input_calls.cpp`).* Like the calls on files, these check and copy what comes
    from user memory and then call the services that the shell uses
    (`sys::start_executable()`, `wait_process()`, `poll_process()`;
    `services::read_program_line()`, `read_program_key()`).
    - *`spawn`* starts a new process from a file. There is no `fork`: it would need
      copies of address spaces, which the memory manager cannot make. The path (at
      most 255 characters) and up to 15 argument strings (2048 bytes together with
      the path, NULs included) are first copied into one kernel heap block, so the
      program cannot change them while they are used. The call runs with termination
      deferred (§6): a Ctrl+C in the middle takes effect once the block, the file
      buffer and the half-made address space are freed.
    - *`wait`* checks its buffer before it takes the exit status, which is told only
      once: a bad pointer (−3) does not cost it. Reasons: 1 exited, 2 terminated
      from outside, 3 ended by an exception. There are no addresses in the record.
    - *Exit codes* of programs ended from outside: 130 for Ctrl+C, 143 for the
      shell's `kill` and the library's `terminate()`, 128 + vector for an exception.
      There are no signals behind them, and a program cannot catch them.
    - *The keyboard* is the foreground program's (§6, §7); for any other caller
      `read` of descriptor 0 and `read_key` give −21. `read` returns the edited line with
      its `\n`, at most 256 bytes; a smaller buffer gets the line in pieces. 0 is the end of the
      input. `read_key` waits for ever, for up to a day, or not at all, and reports
      key presses only.
    - *Errors.* −19 not an executable this kernel can run, −20 too many processes,
      −21 not in the foreground; `wait` and `terminate`: −5 no such process or no
      child, −4 not the caller's child.
  - *Safety notes and limitations.* RSP holds the program's value for two
    instructions after `SYSCALL` and one before `SYSRET`, with IF = 0. An
    exception there would push its frame wherever the program pointed RSP:
    NMI and #MC therefore have IST stacks of their own (IST2 and IST3, §5;
    the kernel does not set CR4.MCE, but does not clear what the firmware or
    GRUB left either); FMASK clears TF; the kernel gives ring 3 no access to
    the debug registers, so no #DB can fire there. Both still panic. The kernel
    never executes `SYSCALL`; nothing in it handles a call from ring 0. On
    AMD CPUs `SYSRET` can leave SS's hidden attributes unusable, which matters
    only for 32-bit code, and there is none. A system call runs with
    interrupts on, may be preempted or block (`yield`), and keeps nothing
    shared across those points, except the calls on files, under the VFS lock
    (§6, *Deferred termination*). The user-mode library over these calls
    is 8.5B's (*User-space library*, below).
  - *Counters.* `syscall::stats()` counts every call as it arrives (interrupts
    are still off in the handler), those that came through `SYSCALL`
    (`intr::syscall_instruction_entries()`, counted in
    `syscall_entry_dispatch()`), and the results −1, −3 and any other negative
    one. Global, not per process. The demonstration runner logs them.
  - *Demonstration* (`userspace/ring3/syscall_demos.asm`,
    `kernel/syscall/demos.cpp`, `include/syscall/demos.hpp`). With
    `syscalldemo` on the kernel command line (GRUB entry "VALKRYIE OS (system
    call demo)"), `kmain` starts the `syscall-demo` process after the shell. Its
    kernel thread runs eight flat programs one after another, each a process of
    its own and its child, created with `m_parent_collects`. It polls
    `proc::collect()` every 10 ms, and after `kDemoTimeoutMs` (5 s) terminates
    the program, so one that hangs or faults ends only itself. It compares the
    exit reason and code with the expected ones and logs one line per
    program, a summary and the counters. It spawns each program and logs its
    start line under one `InterruptGuard`, because the log writes a message in
    pieces and the new program would otherwise print into the middle of it.
    The programs are one NASM blob in the kernel's `.rodata`, between
    `syscall_demos_start` and `syscall_demos_end`. They are position-independent
    (strings and tables reached RIP-relative only; the object has no
    relocations in that section), so `user::spawn_flat()` copies the whole blob
    to `kCodeBase` and starts each at its own entry. Each builds its lines in a
    buffer on its user stack, prints them with one `write()` each, and exits
    with 0, or with −n after printing which check n failed:

    | Program | Shows | Exit |
    |---|---|---|
    | `sc-getpid` | `getpid()` through both entries, equal and positive; `exit` through `int 0x80` | its PID, which the runner checks |
    | `sc-write` | a line through each entry, each result equal to its length; length 0 → 0; channel 2 → −2 | 0 |
    | `sc-uptime` | `uptime()`, advancing by at least 100 ms while it yields, never going back; both entries | 0 |
    | `sc-yield` | 100 `yield()` calls, 50 per entry; before each, 12 (`SYSCALL`) or 14 (`int 0x80`) registers hold set values, checked after it; after `SYSCALL`, RCX = the return address and R11 = the RFLAGS in force | 0 |
    | `sc-procinfo` | its own `ProcessRecord` (PID equal to `getpid()`, state running, one ring-3 thread, its name); refusals: the parent −4, 63 bytes −2, its code as buffer −3, PID 60000 −5, a PID above 32 bits −2 | 0 |
    | `sc-exit` | `exit(42)` through `SYSCALL`; the code after it prints a failure, which must never appear | 42 |
    | `sc-badcall` | numbers 10 (6 before 9.6: the first past the table), 1000, `0x100000002`, `0x8000000000000001` and −1 through `SYSCALL`, 1000 through `int 0x80`: all −1 (no truncation to 32 bits) | 0 |
    | `sc-badptr` | `write()` from the direct map, the kernel image, null, an unmapped user page, the end of its code pages into the next page, past `kUserEnd`, non-canonical, wrapping; kernel memory through `int 0x80`; `get_process_info()` into kernel memory: all −3 | 0 |
- **User-space library (ROADMAP 8.5B).** The user side of the system-call
  interface: a C++ library and a minimal runtime for ring-3 applications, and
  eight applications built on it. Implemented, built with zero warnings, and
  **demonstrated** on 2026-12-13 in QEMU (BIOS, `qemu64`) with the Phase 8.5B
  development ISO: all eight ended as expected (evidence: ROADMAP 8.5B). Not
  exercised: the ROADMAP's 8.5B backlog.
  - *Structure.* Headers in `include/user/`, namespace `valk::ulib`;
    sources in `userspace/lib/`; applications in `userspace/apps/`, one
    source file each. An application includes `user/ulib.hpp`:

    | Header | Contents |
    |---|---|
    | `user/runtime.hpp` | the entry point `int main()`, `abort()`, `require()`, `kAbortExitCode` (127) |
    | `user/console.hpp` | `write(text)`, `print(format, args...)`, `println(...)`, `ConsoleBuffer` |
    | `user/unistd.hpp` | `exit()`, `getpid()`, `yield()`, `uptime_ms()`, `write(descriptor, buffer, length)`, `write(descriptor, text)` (9.6), `ProcessId`, `FileDescriptor` |
    | `user/file.hpp` (9.6) | `open(path, flags)`, `read(descriptor, buffer, length)`, `close(descriptor)`, `stat(path)`, `FileInfo` |
    | `user/process.hpp` | `get_process_info(pid)`, `self_info()`, `get_process_record(pid, buffer)`, `ProcessInfo`, `ProcessState`, `state_name()` |
    | `user/result.hpp` | `Result<T>`, `Error`, `error_name()`, `error_code()`, `to_result()` |
    | `user/syscall.hpp` | `valk_syscall()`, `raw_syscall(number, args...)`: any call by number |

    The ABI is 8.5A's `syscall/abi.hpp`, shared unchanged: call numbers,
    errors, the console channel and `ProcessRecord` exist once, for kernel
    and library. Ring-3 code may include only `include/user/`,
    `syscall/abi.hpp`, the header-only `include/lib/` (whose `StringView`,
    `Span` and formatter it reuses) and its own `userspace/` headers;
    `scripts/check-user-headers.sh` checks every ring-3 object's dependency
    file after it is compiled and fails the build on any other project
    header.
  - *Calling convention.* One function enters the kernel:
    `valk_syscall(number, a1, ..., a6)` in `userspace/lib/syscall_entry.asm`,
    the only `SYSCALL` instruction in an application (checked with objdump
    in the built programs). It moves the System V argument registers (RDI,
    RSI, RDX, RCX, R8, R9, the 7th on the stack) to the ABI's (RAX, RDI, RSI,
    RDX, R10, R8, R9) and executes `SYSCALL`; RAX is the result. RCX and R11,
    which `SYSCALL` overwrites, and the argument registers are scratch
    registers in the C convention, and the kernel returns all others
    unchanged, so the stub saves nothing. Being a call the compiler cannot
    see, it also stands for any memory the kernel writes. The library always
    uses `SYSCALL`: every x86_64 CPU has it in 64-bit mode, and picking
    `int 0x80` at run time would need a writable global.
  - *Results and errors.* A call that the ABI says cannot fail returns its
    value (`getpid()`, `uptime_ms()`; `yield()` returns nothing, `exit()`
    does not return). One that can fail returns `Result<T>`, which holds the
    value or an `Error` (`Result<Done>` for `close()`, which has no value).
    `Error`'s values are the kernel's codes (−1 to −5, to −18 since 9.6, to −21
    since 9.7),
    so an unknown code survives, plus the library's `kBadResult` for an
    answer of the wrong form (a record of the wrong size, a write that makes
    no progress). `Result` is `[[nodiscard]]`; `value()` of a failed result
    aborts the program instead of returning a meaningless value;
    `value_or()` gives a fallback. No exceptions, no errno.
  - *Process information.* `get_process_info(pid)` passes a
    `ProcessRecord` on the caller's stack to the kernel, which checks and
    fills it (8.5A), checks the returned size, and converts the record to a
    `ProcessInfo`: the state as an enum (`kUnknown` for a value it does not
    know), the name bounded and NUL-terminated. `ProcessInfo` is the
    library's type and `ProcessRecord` the wire format; neither is the
    kernel's process control block. A `ProcessId` has 32 bits, so the ABI's
    refusal of a wider PID cannot arise from the typed call.
  - *Console.* `print()` and `println()` take a format string checked at
    compile time against their arguments, like the kernel log's
    (`lib::FormatString`), and format into a 256-byte `ConsoleBuffer` on the
    stack with `lib::format_to()`. Each buffer's worth goes out in one
    `write()`, so a line up to 256 bytes arrives in one piece. They report no
    error (their buffer is the program's own stack); `write(text)` returns
    the bytes written or the error, and splits text above
    `kMaxWriteLength`.
  - *Runtime.* `crt0.asm`'s `_start`, which `linker/user.ld` puts at the
    image's first byte, `kCodeBase`, where `spawn_flat()` starts the
    program, clears RBP, aligns RSP and calls `valk_runtime_start()`, which
    calls `main()` and `exit()` with its result. `abort(reason)` prints the
    program's name, PID and reason, then exits with 127, below the codes the
    kernel uses for faults (128 + vector). `memory.cpp` provides the `mem*`
    functions GCC may call, over `lib/bytes.hpp`, as the kernel's do.
  - *Arguments, input, programs (9.7).* `user/arguments.hpp`: `argc()` and
    `arg(index)`, `nullptr` outside the list; `main()` still takes none, so every
    earlier program is unchanged. `user/input.hpp`: `read_line()` (true with a line,
    false at the end of the input), `read_key()`, `poll_key(timeout)`, `key_name()`.
    `user/process.hpp`: `spawn()`, `wait()`, `try_wait()`, `terminate()`, `run()`
    (start in the foreground, then wait) and `ExitStatus`. An ELF program starts in
    `crt0_elf.asm`, which hands argc and argv from the stack to
    `userspace/lib/arguments.cpp`. A flat program has no argument block, and reading
    one would fault, so it keeps `crt0.asm`; one that calls `argc()` does not link,
    because that object has writable data.
  - *Build and linking* (`Makefile`, `linker/user.ld`). Ring-3 sources are
    kept out of the kernel's source list. They are compiled with the
    kernel's freestanding flags (no hosted runtime, exceptions, RTTI, global
    constructors or FP/SIMD) but the user code model: `-mcmodel=small`, and
    the red zone allowed, because nothing writes below a program's RSP
    (interrupts from ring 3 and `SYSCALL` move to the kernel stack first).
    The library's objects form an archive, `build/user/libvalk-user.a`. Each
    application is linked on its own: `crt0`, the application, the archive
    (only the members it needs), libgcc (the default, red-zone multilib),
    at `0x400000` by `linker/user.ld`. That script refuses `.data`, `.bss`
    and constructor tables, a misplaced `_start` and an image above
    `kMaxCodeSize`, because the flat loader maps the image read and execute
    only. `objcopy -O binary` makes the flat binary. `make user` builds only
    these.
  - *Embedding and starting.* `kernel/process/user_apps.asm` copies each
    `build/user/bin/<name>.bin` into the kernel's `.rodata` with `INCBIN`
    and writes a table of name and image; the Makefile gives NASM the
    binaries' directory and makes the object depend on them. The kernel and
    the applications are never linked together: to the kernel an application
    is data. `user::find_app()` looks one up by name and `user::spawn_app()`
    starts it with `spawn_flat()` (entry offset 0), as a process of that
    name.
  - *Demonstration* (`kernel/syscall/app_demos.cpp`). With `userlibdemo`
    (GRUB entry "VALKRYIE OS (user library demo)"), `kmain` starts the
    `app-demo` process, which runs the applications one after another like
    the 8.5A runner (child processes collected with `proc::collect()`, 5 s
    limit), compares each exit with the expected one and logs the system
    calls they made. The 8.5A programs remain the reference for the raw ABI
    (both entries, every register, RCX/R11), which the library hides by
    design.

    | Application | Shows | Exit |
    |---|---|---|
    | `hello` | `write()` and its result; `print()`/`println()` with integers, signs, hex, widths, flags, chars, strings; a 297-byte line in two `write()` calls | 0 |
    | `getpid` | `getpid()` equal to `get_process_info(0)` and `(own PID)`; `main()` returns it | its PID |
    | `uptime` | `uptime_ms()` advancing 100 ms while it yields, never going back | 0 |
    | `yield` | 100 `yield()` calls, a checksum kept across them intact | 0 |
    | `procinfo` | its own `ProcessInfo`, every field, checked; its parent's refused (`kNotPermitted`) | 0 |
    | `exit` | `exit(42)` from a function below `main()` | 42 |
    | `errors` | seven failures, each named with its code: invalid channel, null and kernel buffers, unknown PID, short and kernel record buffers, unknown call; `value_or()` | 0 |
    | `abort` | `value()` of a failed call aborts the program with a message | 127 |
  - *Limitations.* No writable globals, arguments, environment or heap yet;
    one source file per application; applications are embedded in the
    kernel image and started only by the runner; no input; no floating
    point; on a CPU without `SYSCALL` a program would end with #UD. ROADMAP
    8.5B lists them all. ELF programs (below) may have writable globals.
- **ELF loader (ROADMAP 8.6).** Static ELF64 executables from the file system,
  each loaded into a ring-3 process of its own. Implemented, built with zero
  warnings, and **demonstrated** on 2026-12-13 in QEMU (BIOS, `qemu64`) with
  the Phase 8.6 development ISO: 31 of 31 checks in each of three boots
  (evidence: ROADMAP 8.6). Not exercised: the ROADMAP's 8.6 backlog.
  - *Format support* (`include/exec/elf.hpp`, `valk::exec::elf`, constexpr,
    every field read little-endian through a `Span`). Accepted: `\x7FELF`,
    ELFCLASS64, ELFDATA2LSB, EV_CURRENT, OS ABI System V, ET_EXEC, EM_X86_64,
    the ELF64 header and program-header sizes, 1 to 16 program headers inside
    the file. PT_LOAD is loaded; PT_INTERP and PT_DYNAMIC (dynamic linking),
    PT_TLS, PT_SHLIB and an executable PT_GNU_STACK are refused; other types
    (PT_NOTE, PT_PHDR, PT_NULL, ...) are ignored. Section headers are never
    read. `elf::parse()` checks the whole file before anything is allocated
    and gives the plan, `elf::Image`: at most 8 segments, each with
    `p_filesz <= p_memsz` and its file bytes inside the file, `p_align` 0, 1
    or a power of two with `p_vaddr` ≡ `p_offset` modulo it, inside the
    region the loader allows (from `kUserBase` up to the stack's guard: no
    null page, no kernel half), never writable and executable at once,
    ascending, and on pages of its own, so that a page has exactly one
    segment's permissions; at most 16 MiB together; the entry point inside an
    executable segment. A PT_LOAD with `p_memsz` 0 loads nothing and is
    skipped (GNU ld emits one, at address 0, for an empty PHDRS segment).
    `kernel/exec/elf_checks.cpp` holds 32 `static_assert`s on built images,
    compiled by `make`.
  - *Loading* (`kernel/exec/loader.cpp`). `exec::spawn_elf(path)`, the
    `create_process_from_elf()` of the plan, reads the file through the VFS
    into a heap buffer (`exec::read_file()`: 4 KiB chunks, each with
    interrupts off, as the file service does; at most 4 MiB; the size must
    not change meanwhile) and calls `spawn_elf_image(name, bytes)`, which
    parses it, creates an address space, and for each segment allocates its
    pages as new zeroed frames with its permissions (`vmm::kUser`, plus
    `kWritable` for PF_W, plus `kExecutable` for PF_X; NX otherwise) and
    copies its `p_filesz` bytes through the direct map
    (`user::copy_into_space()`, shared with the flat loader and limited to
    user pages), so read-only and executable pages are filled without ever
    being writable from ring 3; the rest up to `p_memsz` stays zero, the
    .bss. Then the stack, and `proc::spawn_user(name, space, context)`, which
    checks the context and its pages again and starts the first thread in
    ring 3 at `e_entry`. The process is named after the file's last path
    component and is a child of the caller's process. On any failure after
    the space exists it is destroyed with every frame and table it holds
    (`spawn_user()` destroys it itself when it refuses), and the file buffer
    is freed by its owner (`FileImage`); the result says why
    (`exec::Status`, with the VFS, ELF or process status in `LoadInfo`).
  - *Memory layout of an ELF process* (user half):

    | Range | Contents |
    |---|---|
    | `0x400000` (`kSegmentBase` = `mm::kUserBase`) up to `kSegmentLimit` | the segments, where the file says |
    | `kSegmentLimit` (`0x7FFFFFEEE000`) to `kStackBottom` | 1 MiB never mapped: the stack's guard |
    | `kStackBottom` (`0x7FFFFFFEE000`) to `kStackTop` (`0x7FFFFFFFE000`) | the stack, 64 KiB, read and write, NX |
    | `kStackTop` to `mm::kUserEnd` (`0x7FFFFFFFF000`) | one unmapped page |

    The initial stack follows the System V psABI (§3.4.1): from RSP, which is
    16-byte aligned, argc, argv[0] (the path) and the arguments' addresses,
    NULL, an empty environment's NULL, the auxiliary vector (AT_PAGESZ,
    AT_ENTRY, AT_NULL); above them the strings, and an 8-byte zero end marker just
    below `kStackTop`. Until 9.7.2 argc was always 1. `spawn_elf()` takes the
    arguments as `StringView`s and refuses (`kBadArguments`), before it allocates
    anything, more than `kMaxArguments` (16, the path included), more than
    `kMaxArgumentBytes` (2048, a thirty-second of the stack) and a NUL inside one.
  - *Programs and their build.* `userspace/programs/<name>.cpp`, one file
    each, compiled with the user flags and header rule of 8.5B, are linked
    with `crt0_elf` (9.7.2) and the same `libvalk-user.a`, by `linker/user_elf.ld`:
    PHDRS gives three PT_LOAD segments, text (R X) from `0x400000`, rodata
    (R) and data with .bss (R W), each page-aligned, and PT_GNU_STACK (R W);
    constructors and TLS are refused at link time, and ld's warnings are
    errors. The result, `build/user/programs/<name>.elf`, keeps symbols and a
    map; `make iso` puts a stripped copy in the initrd as `/bin/<name>`. They
    use the 8.5B API unchanged (no second ABI): `hello` (welcome and PID),
    `sysinfo` (uptime, its process record, .data from the file, .bss zeroed,
    both writable), `procdemo` (run three times at once: the same global
    addresses with each copy's own values) and `perms` (a write to its
    read-only data, which faults, after `write()` from a kernel address is
    refused).
  - *Demonstration* (`kernel/exec/demos.cpp`). With `elfdemo` (GRUB entry
    "VALKRYIE OS (ELF demo)"), `kmain` starts the `elf-demo` process: it
    lists `/bin`, has the loader refuse four bad paths and nineteen copies
    of `/bin/hello` damaged one field at a time, runs the four programs
    (three `procdemo` at once), compares each exit with the expected one,
    and compares free frames and heap blocks before and after the refusals
    and after the processes.
  - *Limitations.* ET_EXEC only (no PIE, dynamic linking, shared libraries,
    TLS or relocations); segments copied, not shared or paged on demand; a
    fixed 64 KiB stack; the file read whole into the heap first. ROADMAP 8.6 lists
    them all. Since 9.7 the shell and ring-3 programs start ELF programs too.
- **Prototype.** The shell lives in `userspace/shell/`, is linked into the kernel and
  runs in ring 0. However, it may only use the **system service API**
  (`include/sys/`), which has the same signatures as the future syscall wrappers.
  This keeps the boundary in place: moving the shell to ring 3 later means
  swapping the API implementation for syscall stubs, not rewriting the shell.
- **System service API (ROADMAP 5.1).** `include/sys/`, namespace `valk::sys`:
  console (`write`, `print`, `set_color`, `clear_screen`, `read_line`), system
  (`memory_info`, `time_info`, `version`, `date_time`, `cpu_info`, `reboot`,
  `shutdown`), files (`open`, `close`, `read`, `write`, `read_dir`, `stat`,
  `make_directory`, `create_file`, `change_directory`, `current_directory`) and
  threads (`current_thread`, `yield`, `sleep_ms`, `thread_info`). Results are
  `[[nodiscard]] sys::Status` values (0 or a negative error, as the syscalls will
  return), and data is copied into the caller's plain structures, never shared by
  pointer. `kernel/services/` implements it over the kernel modules and maps their
  statuses; `services::init()` receives the console, terminal and keyboard from
  `kmain`, and `services::keyboard_irq` is IRQ1's handler. `read_line()` reads a
  queue that `services::deliver_key()` fills (§7, *The way of a key*).
- **Graphical services (ROADMAP 6.7).** `include/sys/gui.hpp`, `valk::sys::gui`:
  `create_window`, `destroy_window`, `set_title`, `client_size`, drawing in client
  coordinates (`fill_rect`, `draw_rect`, `draw_line`, `draw_text`, `draw_icon`),
  `present`, and `poll_event`/`wait_event` (keys, mouse, resize, close, focus).
  Windows are handles; the key, event and icon types mirror the kernel's, checked
  by `static_assert` in `kernel/services/gui_service.cpp`, which maps each call
  onto the window manager (§10). `kUnsupported` means there is no desktop.
- **Graphical applications (6.7).** Kernel threads that the desktop starts, each
  in a process of its own since 8.1, on
  `include/sys/` only: the System Monitor (`userspace/monitor/`, `monitor::main`)
  and About (`userspace/about/`, `about::main`). Each keeps its state on its own
  stack, so several instances can run. The thread that creates a window owns it;
  when the thread ends, the scheduler's exit hook closes the windows it left
  open (§6).
- **Storage services (ROADMAP 9.2).** `include/sys/storage.hpp`, `valk::sys`:
  `block_device_count()`, `block_device_info(index, out)` (a copy: id, name,
  kind, model, geometry, read-only, flush, counters) and `read_block(name, lba,
  out, sector_size)`, which reads one sector into a kernel buffer of its own
  and copies the first `out.size()` bytes, so a caller needs no 4 KiB buffer
  (`kernel/services/storage_service.cpp`). Since 9.3 it reads through the
  storage I/O manager (a byte range, so it takes the disk lock). There is no
  write call: a shell command cannot write a disk. `kIoError` joins
  `sys::Status` for device errors.
  Since ROADMAP 9.3 there are also these calls, all reads and all copies, so a
  shell keeps the results on its stack:
  - `disk_info_at(index, out)` and `disk_info(name, out)`: a device with its
    disk, its position on the disk and its MBR entry (or the disk's table
    kind), the I/O manager's counters, the disk lock's counters and the last
    error;
  - `partition_table_count()`, `partition_table(index, out)` and
    `partition_entry(index, slot, out)`: the scanned disks' tables, entry by
    entry, with each entry's state;
  - `read_sector(name, lba, offset, out, info)`: part of one sector through
    the I/O manager. A partition's sectors count from its start, and `info`
    names the disk sector read or the refusal.
- **Programs (ROADMAP 7.1).** `kmain` registers a constant table of programs
  (`services::register_programs()`: name, description, entry, whether it needs
  the desktop) after `services::init()`. `sys::program_info()` lists it and
  `sys::start_program(name, id)` starts one as a new process with one thread, a
  child of the caller's process (since 8.1; `kUnsupported` for a graphical
  program without the desktop, `kNoMemory` when no process or thread can be
  made); `sys::gui::available()` says whether the desktop runs. The shell's
  `programs` and `run <program>` use them, so the same applications start from
  the terminal or from the start menu.
- **Executables (ROADMAP 9.7).** `sys::start_executable(path, arguments, flags, pid)`
  starts an ELF file as a ring-3 child of the caller, with `kRunForeground` as the
  owner of the keyboard; `wait_process()` and `poll_process()` take its
  `ProcessExit` (name, reason, code, exception and its name, CPU time);
  `terminate_process()` ends any ring-3 program and refuses a process that runs
  kernel code. The system calls use the same functions, with one more limit:
  a program may end only its own children.
- **Shell (5.2–5.5).** A kernel thread, in a process of its own since 8.1
  (`shell::main`, `include/shell/shell.hpp`):
  prompt `valkryie:<current directory>> ` → `sys::read_line()` (the terminal edits
  the line, §7) → tokenizer (`userspace/shell/tokenizer.hpp`, constexpr: spaces,
  double quotes, 16 arguments) → command table → builtins. Commands: `help`,
  `clear`, `echo`, `version`, `meminfo`, `uptime`, `date`, `cpuinfo`, `ps`, `sleep`,
  `reboot`, `shutdown`/`halt`, `ls`, `cat`, `pwd`, `cd`, `mkdir`, `touch`, and
  since ROADMAP 7.1 `programs` and `run`, since 9.2 `lsblk` (the block
  devices) and `readsec <device> <sector> [bytes]` (a sector in hex and ASCII,
  read-only). Since 9.3 there are four more read-only storage commands:
  - `disks`: the disks with their partitions indented below them;
  - `partitions`: each scanned disk's table;
  - `diskinfo <device>`: geometry, mode, position on the disk, counters, lock
    and last error;
  - `readsector <device> <sector> [bytes] [offset]`: part of a sector,
    through the I/O manager.

  Since 9.4 the file commands work on any mounted file system: `ls`, `cat`,
  `cd`, `pwd`, `mkdir` and `touch` cross mount points unchanged, and six
  commands are new (§8):
  - `write [-a] <file> [text]...`: the text as one line, the file created or
    emptied first, or appended to with `-a`;
  - `rm <path>...`: files and empty directories;
  - `truncate <file> <bytes>`;
  - `mount`: the mounts; `mount [-r] <device> [directory]`: a device's FAT32
    volume, on `/mnt/<device>` by default, read-only with `-r`;
  - `umount <directory>`;
  - `df`: size, used and free space of each mount, in KiB.

  Since 9.5 (§8):
  - `mv <source> <destination>`: rename or move, into an existing directory
    under the same name as in Unix;
  - `stat <path>...`: type, size, attributes, file system, the three times;
  - `ls -l`: attributes (`d`, `r`, `h`, `s`, `a`), size and modification
    time per entry;
  - `attrib [+r|-r|+h|-h|+s|-s|+a|-a]... <path>...`: FAT's attributes;
  - `rmdir <directory>...` (refuses files and non-empty directories),
    `rm -r` (contents first, at most 16 levels; since 9.6 refused for a path
    with a file system mounted on it or below it), `mkdir -p`;
  - `sync [-i]`: write out every mounted file system, and with `-i` drop
    their caches.

  Since 9.7 (`userspace/shell/program_commands.cpp`):
  - a first word that is no command is a program: `/bin/<word>`, or the file itself
    if it contains a `/` (relative to the current directory). It runs in the
    foreground with the other words as its arguments; the shell waits and shows how
    it ended: `exited with code N`, `interrupted by Ctrl+C, exit code 130`,
    `terminated, exit code 143` or `crashed with exception 14 (#PF page fault), exit
    code 142`;
  - `run [-b] <program> [argument]...`: the same, or a desktop application; with
    `-b` in the background, without the keyboard. The shell says that a background
    program has ended before its next prompt;
  - `kill <pid>`: ends a ring-3 program;
  - `ps` shows each thread's PID and marks ring 3; `programs` also lists `/bin`.

  Since 9.8 (`userspace/shell/pipeline.cpp`; the streams are in §8):
  - the tokenizer marks `|`, `<`, `>` and `>>` outside quotes as operators, with
    or without spaces around them. A line with an operator goes to
    `run_pipeline()`;
  - `<` only on the first stage, `>` or `>>` only on the last, at most four
    stages. A built-in may be the first stage (its output goes into the pipe,
    through the shell's own output stream) or the only one (`echo hi > f`).
    Programs get their streams by inheritance;
  - the stages start from the last to the first, so every reader exists before
    its writer. The first program stage is in the foreground and owns the
    keyboard, so `upper | wc` reads what is typed. The shell registers the other
    stages as an *interrupt group* (`sys::set_interrupt_group()`, at most four
    PIDs), so Ctrl+C ends them all. It waits for the last stage, then ends any
    earlier stage still running (exit code 141, or 130 after Ctrl+C) and shows the
    exits that were not successful;
  - output while the user edits a line (a background program, the kernel log)
    no longer cuts into it: `log::set_output_hook()` lets the console service
    hide the prompt and the line before the text is written and show them again
    below it (`Terminal::hide()`, `show()`).

  Since 12.11 (`userspace/shell/network_commands.cpp`): `ifconfig`, `arp`, `netstat [-s |
  -d]` and `netdiag [host]`, over `sys/net.hpp`. The last runs a *probe*, as the Network
  Manager's tools do: a thread in the caller's process that leaves result lines to be
  polled, one at a time in the system, with a stop request.

  Built-in commands come first, so a program cannot take the place of one.

  Errors print in red as `<command>: <subject>: <status>`. An unknown device is
  reported as `no such device`.

## 10. Graphical environment architecture

```mermaid
flowchart TB
    KBD["PS/2 keyboard (IRQ1)"] --> DT
    MOU["PS/2 mouse (IRQ12)"] --> DT
    subgraph GUI["gui/ (valk::gfx)"]
        DT["Desktop thread: input routing, frame loop"]
        DESK["Desktop: wallpaper, icons, taskbar, start menu, clock"]
        WM["Window manager: windows, z-order, focus, decorations, events"]
        TS["Terminal window: console Screen"]
        DISP["Display: back buffer, dirty region, present"]
        SURF["Surface: clipped primitives, text, icons"]
    end
    DT --> DESK & WM
    TS --> WM
    APPS["Applications (userspace/) via sys::gui"] --> WM
    CON["Kernel console, shell"] --> TS
    DESK & WM --> SURF --> DISP
    DISP --> FBD["Framebuffer driver: write_rgb_row"] --> HWFB["Linear framebuffer"]
```

The desktop (ROADMAP Day 6) is part of `gui/`, a core module (§1), in namespace
`valk::gfx`. It calls nothing above it: `kmain` passes in the keyboard, mouse and
console, the functions to reboot and power off, where the terminal window's keys
go, and the applications to start. The system services implement `sys::gui` on
top of it (§9).

- **Coordinates and types (6.1).** Screen coordinates in pixels, origin top left,
  y down. `Point` and `Rect` (`include/gui/geometry.hpp`) are `int32_t`, and a
  `Rect` is half-open (`[x, x + width)`), so rectangles that touch do not
  overlap. A window's client area has its own coordinates, origin at its top left.
  Colours are `0x00RRGGBB` (`include/gui/color.hpp`). The palette and every
  measurement are in `include/gui/theme.hpp`; this replaced the mockup that the
  plan had asked for.
- **Surface (6.2).** `include/gui/surface.hpp`: a span of pixels with width,
  height, stride and a clip rectangle that every primitive respects (`ClipScope`
  narrows it for a block). Lines (Bresenham), rectangles, frames, bevels,
  gradients, circles, rounded rectangles, triangles, alpha blending, overlap-safe
  `blit`, and text in the 8×16 font (§7) at integer scales. Icons
  (`include/gui/icons.hpp`) are shapes on a 32-unit grid, scaled to any size;
  the mouse pointer is a 12×19 bitmap.
- **Double buffering (6.4).** `Display` (`include/gui/display.hpp`) owns the back
  buffer: XRGB8888 at the screen's size (3 MiB at 1024×768), contiguous PMM frames
  reached through the direct map. The framebuffer is the front buffer. Anything
  that changes marks a rectangle dirty (`invalidate()`, any thread);
  `DirtyRegion` keeps up to 16, merging overlaps and collapsing into their bounds
  when full. A frame takes the dirty list, recomposes each rectangle in the back
  buffer with its clip set to it, then copies those rectangles to the framebuffer
  (`Framebuffer::write_rgb_row()`: 32-bit stores for XRGB8888 modes, packed
  pixels for others). With nothing dirty, a frame draws nothing.
- **Layers.** Each dirty rectangle is drawn bottom to top: wallpaper (gradient,
  logo, name), desktop icons, windows from the bottom of the z-order up (shadow,
  frame, title bar, client), taskbar, start menu, the resize outline, then the
  pointer. The pointer is drawn last into the back buffer, so it needs no
  save-under; moving it dirties its old and new 12×19 rectangles.
- **Window manager (6.5).** `include/gui/window_manager.hpp`, `valk::gfx::wm`.
  A fixed table of 16 windows; a handle carries a generation, so a stale handle
  is refused. Each window has two client buffers from the heap: the canvas, which
  its owner draws into through `paint()`, and the front copy, which the compositor
  reads; `present()` copies one to the other, so a half-drawn frame never shows.
  The z-order is bottom first and the top window has the focus. Decorations are
  drawn by the window manager: shadow, outline, border, title bar gradient
  (accent when focused), icon, title, and minimize, maximize and close buttons
  with hover feedback. Dragging the title bar moves the window live;
  dragging an edge or a corner shows an outline and resizes on release (new
  buffers, the old content copied, a `kResize` event); double-clicking the title
  bar maximizes to the work area and back. Each window has an event queue (64
  events: keys, mouse in client coordinates, resize, close, focus) that its owner
  reads with `poll_event()` or `wait_event()` (which blocks on a wait queue). A
  window may instead have a key handler, called with its keys (the terminal).
  `destroy()` only marks a window; the desktop thread frees its buffers in
  `reap()` between frames, so no thread ever draws into freed memory. Since 7.2
  each window records its owner thread (`destroy_windows_of()` closes all of a
  thread's windows, §6), and `launch()` refuses a new application when the
  window table is full, with a warning in the log.
- **Locking.** One CPU (§6): the window table, the dirty list and the queues are
  changed with interrupts off (`arch::InterruptGuard`). Drawing into a canvas
  happens inside `paint()` under the same guard, and the compositor snapshots
  the window list at the start of a frame. Only the desktop thread resizes or
  frees buffers.
- **Desktop thread (6.3, 7.2).** `gfx::desktop::run()`, one pass per loop:
  `wm::reap()`; keys (Ctrl+Esc start menu, Alt+Tab next window, Alt+F4 close;
  with the menu open, its keys; otherwise the focused window); mouse reports (the
  start menu first, then the taskbar, then the window manager, then the desktop
  icons, with double-click opening an icon); once a second, the clock and the CPU
  and memory figures (the idle thread's share of the ticks; PMM statistics); the
  terminal cursor's blink; then the frame. The clock reads the RTC once a minute
  and adds the uptime in between.
- **Event-driven loop (7.2).** Day 6 polled every 10 ms. Now, after a pass that
  handled input, drew something or is dragging, the thread sleeps one frame
  (10 ms, about 100 frames a second at most); after an idle pass it waits on the
  display's wait queue with `sched::wait_for()` (§6) until the next timed change:
  the next second for the clock, or the next blink while the terminal has the
  focus. `Display::invalidate()` (an application presenting, the console writing)
  and the keyboard and mouse IRQ handlers (`kmain`'s wrappers call
  `desktop::wake()`) end the wait early. The check for work and the wait happen
  with interrupts off, so a wake-up between them is not lost. An idle desktop
  therefore runs about twice a second instead of 100 times.
- **Terminal window (6.3, 7.2).** `TerminalScreen` (`include/gui/terminal_screen.hpp`)
  is a `console::Screen` (§7) that keeps the cells in the same `TextGrid` as the
  framebuffer screen and draws changed cells into its window's canvas, then
  presents the changed rectangle. `kmain` attaches the kernel console to it, so
  the log and the shell run unchanged. It starts at up to 80×30 cells; it can be
  minimized and, since 7.2, resized (up to 240×80 cells), but not closed. Its keys
  go to `services::deliver_key()` (§9).
  - *Resize.* The window manager calls the window's resize handler on the desktop
    thread, before it frees the old buffers. `TerminalScreen::resize()` takes the
    new canvas, keeps the rows up to the cursor's (the oldest go first when there
    are fewer rows), clears the rest, clamps the cursor and redraws; lines are
    not re-wrapped. Then `services::console_resized()` tells the line editor,
    which redraws the prompt and the line being edited on a fresh line.
  - *Cursor blink.* The cursor blinks every 500 ms while the terminal has the
    focus and is steady otherwise; any output or cursor move shows it at once and
    restarts the period, so it never vanishes while typing.
  - *Serialization.* Every `TerminalScreen` method and the log's `emit()` run
    with interrupts off, and `read_line()` edits under the same guard, so the
    log, the shell and the desktop thread never interleave inside the grid.
- **Applications (7.1, 9.8).** Each is a kernel thread in a process of its own that
  uses only `sys::gui` and the other service APIs, registered in `kmain`'s tables
  of desktop icons and programs: the System Monitor and About (Day 6), and since
  9.8 the File Manager (`userspace/filemanager/`), Applications, a launcher for the
  desktop applications and the programs in `/bin` (`userspace/applications/`),
  System Information (`userspace/systeminfo/`) and Settings (`userspace/settings/`).
  They share header-only widgets (`include/apps/ui.hpp`: text, panels, buttons, a
  line input, double clicks). The File Manager starts in the current directory it
  inherits and works through the file services; the launcher starts `/bin`
  programs with `sys::start_executable()` in the background and collects their
  exit statuses. Settings changes the wallpaper, one of four presets in
  `gui/desktop.cpp` (`sys::gui::set_wallpaper()`; the desktop thread redraws the
  work area). The choice is not saved. Five icons were added for them (folder,
  file, gear, chip, app grid), drawn like the others on the 32-unit grid.
- **Device Manager (10.10).** `userspace/hardware/` (`valk::hardware`, `run devmgr`,
  the Devices icon: an expansion card, `Icon::kHardware`). On the hardware
  services alone (`sys/hardware.hpp`): the device tree on the left (a coloured
  square per state, indented by depth, scrolled), the selected device on the
  right (class and bus, state, driver, status, PCI identity, interrupt mode,
  line or vector, the interrupts received, resources, parent), a toolbar with
  Refresh, Detach and Attach (disabled when the device's driver cannot), and the
  registry's and MSI's counts. It reads the registry again once a second, so the
  counters move. Keys: Up, Down, Page Up/Down, Home, End select; F5 refreshes;
  Delete detaches, Insert attaches; Escape closes. One window at a time.
  System Information has a Hardware section since 10.10 (ACPI, processors,
  interrupt controllers and MSI, PCI, the registry, power) and is 80 pixels
  taller for it.
- **Panic.** Once the desktop owns the screen, nothing redraws the terminal window
  after a panic. `kmain` installs a panic hook (`core::set_panic_hook()`) that
  puts the console back on the whole framebuffer before the report is written.
- **Shell (10.8).** `devices [-l]` (the tree, or a list), `devinfo <id>`, `devctl
  attach|detach <id>`, `lspci [-v]`, `acpi` (tables, power), `interrupts` (each
  PIC line's handlers, counts and devices; the MSI vectors), `drivers`
  (`userspace/shell/hardware_commands.cpp`). The tree walk keeps ids and parents
  in static arrays: a full `sys::DeviceInfo` is some 340 bytes, too many for a
  kernel stack.
- **Text mode.** On VGA text, or with `nodesktop` on the kernel command line
  (`grub.cfg`'s second entry), the desktop does not start and the shell runs on
  the full-screen console, as before Day 6.
- **Prototype vs target.** Everything runs in ring 0, applications included. The
  target keeps the compositor in the kernel and moves applications to ring 3, with
  window buffers shared through mapped pages and `sys::gui` as system calls.

## 11. Testing architecture

| Level | What | How |
|---|---|---|
| Host unit tests | Pure logic: bitmap allocator, formatting, ring buffer, tokenizer, USTAR parser | `tests/unit/`, built with host `g++`; the code under test has no hardware access |
| Boot tests | Kernel reaches milestones | QEMU `-display none -serial stdio -device isa-debug-exit,iobase=0xf4,iosize=0x04`. The kernel prints markers and exits with a status code; a script checks both. QEMU's default CPU model is `qemu64`; the long-mode tests also boot under `-cpu qemu32` (ROADMAP 1.4b), and the whole suite runs under both from ROADMAP 1.7. VGA text memory is read through GDB, the CRTC cursor registers through the QEMU monitor's port I/O commands (`monitor o`, `monitor i`), and a normal boot saves a screenshot with `monitor screendump` (ROADMAP 1.6). The test of `make run`'s QEMU configuration reads the VM run state through QMP (ROADMAP 1.7). Under `-cpu qemu32` the kernel stops in the bootstrap, before `kmain` (ROADMAP X.1): the boot tests that need `kmain` print `N/A` there, counted apart from passes and failures in the summary line. So do the VGA text tests when GRUB grants a framebuffer. The log of a normal boot must hold one line of each subsystem, in order; other lines may stand between them. The expectations were brought up to date on 2026-12-16; the boot tests have not been run since X.1 |
| Compile-time tests | Pure `constexpr` logic: address types, `phys_to_virt()` edge cases, the VGA screen logic, the formatter and its format-string check, the console's control characters | `tests/compile/*.cpp`, `static_assert` only; compiled with the 32-bit flags (`make check-i686`) and the x86_64 flags (`make check-x86_64`), never linked |
| Portability checks | Headers and compile-time tests stay valid in both modes; until X.1, also the 32-bit kernel's C++ for x86_64 | `make check-x86_64` compiles every kernel C++ source to an object with the x86_64 flags, plus every header in `include/` on its own and the compile-time tests (compile only, `-Werror`); `make check-i686` compiles the headers and the compile-time tests with the 32-bit flags. Part of `make test`, where boot tests also check that the objects are ELF64 and that a pointer stored in a `uint32_t` is rejected |
| Manual | Display, keyboard and mouse behaviour | `make run`; results are recorded in ROADMAP.md with evidence |

## 12. 32-bit first and the x86_64 migration

**Decision (2026-12-06).** The first kernel (Day 1) runs in 32-bit protected mode with
paging off. It boots, initializes serial and VGA, and prints the banner with the
fewest moving parts. There are no page tables and no mode switch, so a mistake is an
ordinary bug rather than a silent triple fault. x86_64 stays the target. The cost is
a second build configuration and a later migration, kept small by the rules below.

| | Day 1 (32-bit) | After the migration (x86_64) |
|---|---|---|
| CPU mode | Protected mode, paging off | Long mode, 4-level paging |
| Compiler | `x86_64-elf-g++ -m32 -march=i686` + shared flags | `x86_64-elf-g++ -mno-red-zone -mcmodel=kernel` + shared flags |
| Assembler | `nasm -f elf32` | `nasm -f elf64` |
| Link | `elf32-i386`, linked and loaded at 1 MiB (virtual = physical) | `elf64-x86-64`, linked at `0xFFFFFFFF80000000`, loaded at 1 MiB |
| libgcc | Not linked (below) | The no-red-zone libgcc |
| Arguments to `kmain` | On the stack (i386 System V) | In `edi`, `esi` (x86-64 System V) |
| Boot mapping | None | 0–1 GiB identity + higher-half alias; 0–4 GiB direct map since ROADMAP 3.2 (§3) |

Shared flags: `-ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics
-fno-use-cxa-atexit -fno-stack-protector -fno-pic -fno-pie -mgeneral-regs-only`.

**No libgcc in the 32-bit build.** The installed toolchain has only 64-bit libgcc
builds (`-print-multi-lib` lists `.` and `no-red-zone`). A `-m32` link with `-lgcc`
fails with "skipping incompatible libgcc.a" (checked 2026-12-06), and rebuilding the
toolchain is ruled out. If GCC emits a call to a libgcc helper, such as `__udivdi3`
for a 64-bit division, the link fails on the undefined symbol. We then implement
that helper in `kernel/core/`, with a test. Day 1 needed none. ROADMAP X.1 links the
no-red-zone libgcc: the flags on the link line include `-mno-red-zone`, so the
driver selects that multilib.

**No paging on Day 1.** The 32-bit kernel addresses physical memory directly: it runs
at 1 MiB, and VGA memory is at `0xB8000`. Paging would add page tables and a
higher-half link without enabling anything Day 1 needs. The 1 GiB boot mapping (§3)
arrives with the migration, because long mode requires paging.

**Rules that keep the migration small** (set up in ROADMAP 1.4b):

1. Mode-specific code lives only in `boot/` (assembly), `linker/kernel.ld` and the
   Makefile flags (`CXXFLAGS_I686` / `CXXFLAGS_X86_64`). `include/arch/x86/` holds
   only primitives valid in both modes (port I/O, CPUID, `cli`, `hlt`). The
   exceptions in C++ are the two constants in `include/memory/phys_map.hpp` (§4)
   and the banner's CPU-mode label in `kernel/core/kmain.cpp`, which `sizeof(void*)`
   selects so that it needs no edit at the migration; no C++ file tests `__x86_64__`.
   After the migration, code that exists only in long mode is written for x86_64
   alone. The first such code is the register state of ROADMAP 2.4
   (`include/arch/x86/registers.hpp`, with R8–R15 and 64-bit register names in its
   asm). Then came the descriptors of 2.5 and 2.6 (`include/arch/x86/descriptors.hpp`:
   segments, the TSS, interrupt gates) and the interrupt frame of 2.6
   (`include/interrupts/interrupt_frame.hpp`). Every header still
   compiles on its own under `make check-i686`, which checks syntax only and never
   assembles.
2. `extern "C" void kmain(uint32_t magic, uint32_t boot_info_phys)` keeps the same
   signature in both modes, because GRUB passes a 32-bit address in EBX either way.
3. C++ code reaches physical memory only through `phys_to_virt()` (§4), and holds
   physical addresses as 64-bit `PhysAddr`.
4. C++ never assumes pointer width. It uses fixed-width integers and `uintptr_t` for
   addresses held as integers, with a `static_assert` wherever a layout matters.
5. `make check-x86_64` compiles every C++ source and every header with the x86_64
   flags, as part of `make test`, so width assumptions fail before the migration
   rather than during it. The compile-time tests run in both modes: a 32-bit
   truncation bug is caught only by the i686 build, a 64-bit one only by x86_64.
6. The kernel detects long-mode support and records it (§3); it logs it once serial
   exists (ROADMAP 1.5). After the migration the same check, in `boot/`, is fatal.

**Migration (ROADMAP X.1–X.2), after the Day 1 exit criteria and before ROADMAP 2.5.**
The GDT, IDT, interrupt stubs and paging differ between 32-bit and 64-bit mode.
Migrating before Day 2 means they are written once, for x86_64.

1. Switch the build to the x86_64 column above, and restore the higher-half linker
   layout with a `.boot.bss` section for the page tables and boot stack. The 32-bit
   `_start` still runs first, assembled as `bits 32` code inside the 64-bit object.
   (X.1, done.)
2. Add the long-mode switch to `_start` (§3). Under `-cpu qemu32` the kernel now
   stops with a "no long mode" error. (X.1, done.)
3. Add the 64-bit entry: jump to the higher half, kernel stack, `call kmain`.
   `phys_to_virt()` gains the higher-half offset. (X.2, implemented.)
4. Run the Day 1 boot tests again under `-cpu qemu64`. Their GDB probes move to the
   x86-64 ABI (arguments in registers, 8-byte return addresses), and the expected
   lines change only where the mode shows: the banner's CPU-mode label and the
   `vga:` virtual address. (X.2: probes ported; not run yet.)

What the migration changes: the `boot/` entry, `kernel.ld`, the Makefile flags
(`CXXFLAGS` switches to `CXXFLAGS_X86_64`) and the two constants behind
`phys_to_virt()`, with their Day 1 checks in `tests/compile/`. There are no libgcc
replacements to delete. Drivers and `kmain` should compile unchanged, and
`make check-x86_64` checked that throughout Day 1.
