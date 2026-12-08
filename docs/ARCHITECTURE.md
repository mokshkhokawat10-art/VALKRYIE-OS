# VALKRYIE OS — Architecture

> **Status: design baseline (Phase 0), revised 2026-12-06 for the 32-bit-first
> decision (§12).** Nothing here is implemented unless [ROADMAP.md](ROADMAP.md)
> marks it *Done*. Each section separates the **7-day prototype** scope from the
> longer-term **target** design. Sections 4–11 describe the x86_64 kernel that
> exists after the migration in §12.

## Key decisions

| Area | Decision | Rationale |
|---|---|---|
| CPU | 32-bit protected mode for the first kernel (Day 1), then x86_64 long mode (§12); single CPU (BSP only) | The fewest moving parts for the first boot. SMP does not fit the 7-day window |
| Kernel model | Monolithic; freestanding C++20 + NASM | All subsystems share one address space: simplest to build and debug |
| Boot | GRUB 2 → Multiboot2 → **32-bit** entry `_start` → `kmain`. After the migration, our own long-mode switch runs before `kmain` | Multiboot2 (BIOS path) enters in 32-bit protected mode with paging off. GRUB does **not** provide a 64-bit entry, so the migration adds paging and long mode to `boot/` |
| Kernel placement | Day 1: linked and loaded at 1 MiB, paging off. x86_64: loaded at 1 MiB physical, linked at `0xFFFFFFFF80000000` | Day 1 needs no paging. The x86_64 address is required by `-mcmodel=kernel` and leaves the lower half free for user space |
| Firmware | BIOS (SeaBIOS in QEMU) first; UEFI/OVMF is P2 | VGA text mode is available for early output |
| Interrupt controller | 8259 PIC remapped to vectors 32–47, plus the 8254 PIT | Minimal and well documented. The APIC is P2 |
| Output | Serial COM1 → VGA text → linear framebuffer | Serial is always available and can be scripted for automated tests |
| C++ runtime | No exceptions, RTTI, global constructors, thread-safe statics or libstdc++. libgcc only in its no-red-zone build (§12) | No hosted runtime exists in the kernel. The linker script rejects global constructors |
| Testing | Host unit tests for pure logic, plus headless QEMU boot tests (serial markers + `isa-debug-exit`) | Results can be reproduced without a display |

## 1. Overall architecture

```mermaid
flowchart TB
    subgraph US["User space: ring 3 (target, P2)"]
        APPS["Applications"]
        ULIB["Syscall wrapper library"]
    end
    subgraph KS["Kernel space: ring 0"]
        SVC["System services: shell, desktop session<br/>(prototype: run in ring 0 via the service API)"]
        SYS["System call interface: int 0x80"]
        subgraph CORE["Core kernel"]
            MM["Memory: PMM, VMM, heap"]
            INT["Interrupts: IDT, exceptions, IRQs"]
            PROC["Processes: tasks, scheduler"]
            VFS["VFS + ramfs"]
            GFX["Graphics: compositor, window manager"]
        end
        DRV["Device drivers: serial, VGA, framebuffer,<br/>PS/2 keyboard and mouse, PIT, RTC"]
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
dispatched to handlers that core and drivers have registered.

| Space | Contains | Prototype | Target |
|---|---|---|---|
| Hardware abstraction | `include/arch/x86/` inline primitives, GDT/TSS, CR/MSR access | ✔ | ✔ |
| Kernel space | `boot/`, `kernel/`, `drivers/`, `filesystem/`, `gui/` | ✔ | ✔ |
| System calls | `int 0x80` gate (DPL 3), register ABI (§9) | service API only (direct calls) | ✔ |
| System services | shell (`userspace/shell`), desktop session | ring 0 | ring 3 |
| User space | ELF64 processes with private address spaces | ✘ (P2) | ✔ |
| Graphical interface | `gui/` compositor + desktop | ring 0 | compositor in kernel, apps in ring 3 |

### Source layout

| Directory | Contents |
|---|---|
| `boot/` | Multiboot2 header, 32-bit entry `_start`, `grub.cfg`; the long-mode switch from the migration (§12) |
| `kernel/core/` | `kmain`, init order, panic/assert, logging, C++ runtime support (`mem*`, `__cxa_pure_virtual`), GDT/TSS |
| `kernel/memory/` | PMM, VMM/paging, kernel heap |
| `kernel/interrupts/` | IDT, ISR stubs (NASM), exception handlers, PIC, IRQ dispatch |
| `kernel/process/` | Tasks, scheduler, context switch (NASM), syscall dispatch (P2) |
| `drivers/` | One subdirectory or file pair per device |
| `filesystem/` | VFS, ramfs, initrd (USTAR) reader |
| `gui/` | Surfaces, drawing primitives, font, compositor, window manager, desktop |
| `userspace/` | Shell and future applications. May only include `include/sys/` (the service API) |
| `include/` | Public cross-module headers: `arch/x86/`, `lib/` (freestanding utilities), `sys/` (service API), `memory/` (address types and `phys_to_virt()`, §4), other `<module>/` interfaces |
| `linker/` | `kernel.ld` (memory layout and section rules) |
| `tests/` | Host unit tests (`tests/unit/`), compile-time tests (`tests/compile/`) and QEMU boot tests (`tests/boot/`) |

Module-private headers live next to their `.cpp`. Only interfaces used by other modules go in `include/`.

## 2. Kernel architecture

- **Monolithic, single address space.** Subsystems are C++ namespaces (`valk::mm`,
  `valk::intr`, `valk::proc`, `valk::fs`, `valk::gfx`, `valk::drivers`) that talk
  through plain function and class interfaces. There is no IPC inside the kernel.
- **Explicit initialization.** There are no global constructors. `kmain` calls each
  subsystem's `init()` in dependency order (§3), and every step logs its result over serial.
- **Error model.** Recoverable errors return a status value (`[[nodiscard]]`).
  Broken invariants call `panic()`, which disables interrupts, prints a register
  dump and halts. Nothing fails silently.
- **Concurrency (prototype).** There is one CPU, and interrupts are the only source
  of concurrency. Critical sections use an RAII `InterruptGuard` that saves and
  restores RFLAGS.IF. IRQ handlers only enqueue work into single-producer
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
    B->>B: build PML4, PDPT, PD: identity 0-1 GiB + higher-half alias, 2 MiB pages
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
the same PD): 4 tables, 16 KiB.

- **Why 1 GiB:** one page directory covers exactly 1 GiB, and everything the kernel
  touches before the framebuffer is below it: the kernel at 1 MiB, VGA memory at
  `0xB8000`, and the boot information inside QEMU's 256 MiB of RAM. Until the
  mapping grows, `phys_to_virt()` rejects addresses at or above 1 GiB.
- **When it grows:** to 4 GiB in ROADMAP 3.2, when the framebuffer (≈`0xFD000000`)
  is first used.
- **Why 2 MiB pages:** every long-mode CPU supports them. 1 GiB pages need the
  optional `pdpe1gb` CPU feature.
- **Accepted until the VMM (4.5):** page 0 is mapped, so null-pointer accesses do
  not fault, and every page is writable and executable.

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
| 4 | Kernel GDT (+ TSS for IST and ring 3) | — | P0 (TSS P1) |
| 5 | IDT + exception handlers | 4 | P0 |
| 6 | PIC remap (32–47), PIT tick | 5 | P0 |
| 7 | PMM | 2 | P0 |
| 8 | VMM + kernel heap | 7 | P1 |
| 9 | Drivers: keyboard (P0), mouse, RTC (P1) | 6 | P0/P1 |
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

UEFI note (P2): GRUB on UEFI uses the same 32-bit entry unless we add the
Multiboot2 EFI tags, but VGA text mode does not exist there, so the
framebuffer console is mandatory.

## 4. Memory management

```mermaid
flowchart LR
    MB["Multiboot2 memory map"] --> PMM["PMM: bitmap, 1 bit per 4 KiB frame"]
    PMM --> VMM["VMM: 4-level paging, map and unmap"]
    PMM --> FB["Contiguous frames: GUI back buffer"]
    VMM --> HEAP["Kernel heap: kmalloc, operator new"]
    HEAP --> USERS["Subsystems: VFS, scheduler, GUI"]
```

**Physical (P0).** A bitmap frame allocator is built from the Multiboot2 memory
map (tag 6). It always reserves physical memory below 1 MiB, the kernel image
(`__kernel_phys_start`–`__kernel_phys_end` from `kernel.ld`), the boot information,
modules and the framebuffer. The API is `alloc_frame()`, `free_frame()` and
`alloc_contiguous(n)`.

**Virtual layout**

| Range | Use | When |
|---|---|---|
| Paging off: virtual = physical, kernel at 1 MiB | The whole 32-bit kernel | Day 1 only |
| `0x0000000000000000`–`0x00007FFFFFFFFFFF` | User space, per process; page 0 never mapped | P2 |
| Identity map 0–1 GiB (0–4 GiB from ROADMAP 3.2) | Bootstrap only: early access to boot info, VGA, later the framebuffer and MMIO | Migration; removed before user space |
| `0xFFFF800000000000` + phys | Direct map of all physical RAM | P1 |
| `0xFFFFC00000000000` | Kernel heap region | P1 |
| `0xFFFFFFFF80000000` + phys (kernel image at +1 MiB) | Kernel image: `.text` R-X, `.rodata` R--, `.data/.bss` RW- | Migration |

After the migration, paging uses 4 levels. The bootstrap maps 2 MiB pages; the VMM
later maps 4 KiB pages with per-section permissions and NX (P1).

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
mapped limit. Callers decide how to report that. Since ROADMAP X.2 the offset is
`0xFFFFFFFF80000000` and the limit 1 GiB: the higher-half part of the boot mapping
(§3). The i686 build, compiled only by `make check-i686`, keeps Day 1's identity
below 4 GiB; `sizeof(void*)` selects the pair.
The function is header-only and `constexpr`, so the compile-time tests (§11) check
its edge cases in both modes.

**Heap (P1).** A first-fit free list with coalescing, on pages from the PMM via the direct map.
It backs `operator new/delete`. It is never called from interrupt context.

## 5. Interrupt management

```mermaid
flowchart LR
    DEV["Device"] --> PIC["8259 PIC"] --> CPU["CPU"]
    EXC["CPU exception"] --> CPU
    CPU --> IDT["IDT gate"] --> STUB["NASM stub: push regs,<br/>normalize error code"]
    STUB --> DISP["C++ dispatch by vector"] --> H["Registered handler"]
    H --> EOI["EOI to PIC, IRQs only"] --> RET["restore regs, iretq"]
```

| Vectors | Source | Handling |
|---|---|---|
| 0–31 | CPU exceptions | Print name, error code, RIP, RSP and CR2 for #PF, then panic. P2: a user-mode fault kills only the process |
| 32 | PIT (IRQ0) | Tick counter, uptime, scheduler preemption (P1) |
| 33 | PS/2 keyboard (IRQ1) | Read scancode, push to ring buffer |
| 44 | PS/2 mouse (IRQ12) | Assemble packet, push event (P1) |
| 39 / 47 | Spurious IRQ7/15 | Check PIC ISR, no EOI if spurious |
| 0x80 | System call (DPL 3) | P2 |

- All 256 IDT entries are 64-bit interrupt gates. Each NASM stub builds the same
  `InterruptFrame` (it pushes a dummy error code where the CPU pushes none).
- #DF (and later NMI) runs on its own IST stack through the TSS (P1), so a kernel
  stack overflow still produces a report instead of a triple fault.
- Handler rules: be short, never allocate, never block, communicate through ring buffers.

## 6. Process management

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

- **Days 1–5 (P0).** There is one kernel control flow: `kmain` runs an event loop
  that drains input ring buffers and executes `hlt` when idle.
- **Prototype (P1).** Kernel threads. Each has a task control block (id, name, state,
  saved RSP, 16 KiB kernel stack). The scheduler is preemptive round-robin, driven
  by the PIT (10 ms quantum). The context switch is written in NASM and saves
  callee-saved registers and swaps RSP. An idle task executes `hlt`.
- **Target (P2).** A process is an address space (its own PML4 with the shared kernel
  upper half) plus threads. Ring 3 is entered with `iretq`. `TSS.rsp0` points to the
  current thread's kernel stack. Processes are static ELF64 binaries loaded from the VFS.

## 7. Device driver architecture

Drivers are compiled into the kernel and initialized explicitly by `kmain`.
There is no dynamic loading and no bus enumeration in the prototype. Each driver
exposes a narrow interface in `include/drivers/` and uses only HAL primitives.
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
| PS/2 keyboard | `0x60/0x64`, IRQ1 | Scancode set 1 → keycode → US layout | P0 · Day 3 |
| Framebuffer | Multiboot2 tag 8, 32 bpp linear | MMIO; honours pitch and colour masks | P0 · Day 3 |
| PIT 8254 | `0x40–0x43`, IRQ0 | 100 Hz periodic tick | P0 · Day 4 |
| PS/2 mouse | Aux port, IRQ12 | 3-byte packets | P1 · Day 6 |
| CMOS RTC | `0x70/0x71` | Polled, BCD decode | P1 |
| ATA PIO | `0x1F0` | Polled block reads | P2 |
| QEMU debug exit | `isa-debug-exit` at `0xF4` | Test harness only | P0 · Day 1 |

**Day 1 (ROADMAP 1.6).** The early log (`kernel/core/log.cpp`) is the only fan-out:
it writes the same text to COM1 and, once `kmain` attaches it, to the VGA text
display. Colours apply on VGA only. ROADMAP 2.1 turns the two fixed outputs into
registered sinks. The VGA driver (`include/drivers/vga_text.hpp`) keeps its screen
logic (cursor, wrap, scrolling, colours) in `constexpr` code that the compile-time
tests run on a plain array; the driver runs the same code on the mapped buffer.
It relies on the colour text mode that the BIOS and GRUB leave behind and does not
set a video mode itself.

Interfaces: a **character sink** (`write(bytes)`) for serial and the consoles; an
**input event stream** (key and mouse events) shared by the terminal and the GUI; a
**block device** (`read_blocks`, P2).

## 8. Filesystem architecture

```mermaid
flowchart TB
    SH["Shell: ls, cat"] --> VFS["VFS: path lookup, node ops"]
    VFS --> RAM["ramfs: in-memory tree"]
    INITRD["initrd.tar: Multiboot2 module"] -- "unpacked at boot" --> RAM
    VFS -. "P2" .-> FAT["FAT16"] -.-> ATA["ATA PIO driver"]
```

- **VFS (P1).** Node interface: `lookup`, `read`, `write`, `readdir`, `stat`.
  There is a single root mount and paths are absolute. Per-task file descriptors are P2.
- **ramfs (P1).** A heap-backed in-memory tree; it needs the heap from Day 4.
- **initrd (P1).** A USTAR archive that GRUB loads with `module2`; the kernel unpacks
  it into ramfs at boot. The format is simple, the parser is small, and it can be unit-tested on the host.
- **Persistent storage (P2).** FAT16 over ATA PIO.

## 9. User-space architecture

- **Target (P2).** Ring-3 processes run static ELF64 binaries. Syscalls go through
  `int 0x80`: the number in `rax`, arguments in `rdi, rsi, rdx, r10, r8, r9`, the
  result in `rax` (negative values are errors). The initial set is `exit`, `read`,
  `write`, `open`, `close`, `readdir`, `getpid`, `yield`, `sleep_ms`, `uptime`, `meminfo`.
- **Prototype.** The shell lives in `userspace/shell/`, is linked into the kernel and
  runs in ring 0. However, it may only use the **system service API**
  (`include/sys/`), which has the same signatures as the future syscall wrappers.
  This keeps the boundary in place: moving the shell to ring 3 later means
  swapping the API implementation for syscall stubs, not rewriting the shell.
- **Shell.** Line editor → tokenizer → command table → builtins. The P0 commands
  are `help`, `clear`, `echo`, `version`, `meminfo`, `uptime`, `cpuinfo`, `reboot`
  and `halt`. File commands (`ls`, `cat`) depend on the P1 VFS.

## 10. Graphical environment architecture

```mermaid
flowchart TB
    INPUT["Input event queue"] --> WM
    subgraph GUI["gui/"]
        DESK["Desktop session: wallpaper, taskbar, clock"]
        TW["Terminal window: hosts the shell"]
        WM["Window manager: z-order, focus, decorations"]
        COMP["Compositor: back buffer, flush"]
        PRIM["Drawing primitives on Surface: fill, line, blit, text"]
        FONT["8x16 bitmap font"]
    end
    DESK --> WM
    TW --> WM
    WM --> COMP --> PRIM
    FONT --> PRIM
    PRIM --> FBD["Framebuffer driver"] --> HWFB["Linear framebuffer"]
```

- **Mode.** The kernel's Multiboot2 framebuffer tag requests 1024×768×32. The code
  must honour the pitch, bpp and colour masks that GRUB actually reports.
- **Surface.** A pixel buffer plus a clip rectangle. All drawing goes through
  surfaces, so the same code draws to the back buffer or straight to the screen.
- **Compositor.** A back buffer (1024×768×4 = 3 MiB, contiguous frames from the PMM)
  is copied to the framebuffer each frame (P1). Before that, drawing goes directly
  to the framebuffer. Dirty rectangles are P2.
- **Window manager (P1).** Z-ordered windows with title bars, keyboard focus
  switching, and mouse dragging once the mouse driver exists.
- **Desktop (P0).** Wallpaper, a taskbar with uptime/clock, and a terminal window.
  The terminal widget renders the same text buffer the console uses, so the shell
  runs unchanged in text mode and in the GUI.
- **Prototype vs target.** For now everything runs in ring 0. The target keeps the
  compositor in the kernel and moves applications to ring 3, with window buffers
  shared through mapped pages. Visual design is mocked up in Claude Design before Day 6.

## 11. Testing architecture

| Level | What | How |
|---|---|---|
| Host unit tests | Pure logic: bitmap allocator, formatting, ring buffer, tokenizer, USTAR parser | `tests/unit/`, built with host `g++`; the code under test has no hardware access |
| Boot tests | Kernel reaches milestones | QEMU `-display none -serial stdio -device isa-debug-exit,iobase=0xf4,iosize=0x04`. The kernel prints markers and exits with a status code; a script checks both. QEMU's default CPU model is `qemu64`; the long-mode tests also boot under `-cpu qemu32` (ROADMAP 1.4b), and the whole suite runs under both from ROADMAP 1.7. VGA text memory is read through GDB, the CRTC cursor registers through the QEMU monitor's port I/O commands (`monitor o`, `monitor i`), and a normal boot saves a screenshot with `monitor screendump` (ROADMAP 1.6). The test of `make run`'s QEMU configuration reads the VM run state through QMP (ROADMAP 1.7). Under `-cpu qemu32` the kernel stops in the bootstrap, before `kmain` (ROADMAP X.1): the boot tests that need `kmain` print `N/A` there, counted apart from passes and failures in the summary line |
| Compile-time tests | Pure `constexpr` logic: address types, `phys_to_virt()` edge cases, the VGA screen logic | `tests/compile/*.cpp`, `static_assert` only; compiled with the 32-bit flags (`make check-i686`) and the x86_64 flags (`make check-x86_64`), never linked |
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
| Boot mapping | None | 0–1 GiB identity + higher-half alias (§3) |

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
