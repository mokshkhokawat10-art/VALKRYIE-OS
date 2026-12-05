# VALKRYIE OS — Architecture

> **Status: design baseline (Phase 0).** Nothing here is implemented unless
> [ROADMAP.md](ROADMAP.md) marks it *Done*. Each section separates the
> **7-day prototype** scope from the longer-term **target** design.

## Key decisions

| Area | Decision | Rationale |
|---|---|---|
| CPU | x86_64 long mode, single CPU (BSP only) | SMP does not fit the 7-day window |
| Kernel model | Monolithic; freestanding C++20 + NASM | All subsystems share one address space: simplest to build and debug |
| Boot | GRUB 2 → Multiboot2 → **32-bit** entry → our own long-mode switch | Multiboot2 (BIOS path) enters in 32-bit protected mode with paging off. GRUB does **not** provide a 64-bit entry, so `boot/` must set up paging and long mode itself |
| Kernel placement | Loaded at 1 MiB physical, linked at `0xFFFFFFFF80000000` | Required by `-mcmodel=kernel`. Leaves the lower half free for user space |
| Firmware | BIOS (SeaBIOS in QEMU) first; UEFI/OVMF is P2 | VGA text mode is available for early output |
| Interrupt controller | 8259 PIC remapped to vectors 32–47, plus the 8254 PIT | Minimal and well documented. The APIC is P2 |
| Output | Serial COM1 → VGA text → linear framebuffer | Serial is always available and can be scripted for automated tests |
| C++ runtime | No exceptions, RTTI, global constructors, thread-safe statics or libstdc++ | No hosted runtime exists in the kernel. The linker script rejects global constructors |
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
        HAL["Hardware abstraction, arch x86_64:<br/>CPU control, port I/O, MSRs, GDT/TSS, paging primitives"]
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
| Hardware abstraction | `include/arch/x86_64/` inline primitives, GDT/TSS, CR/MSR access | ✔ | ✔ |
| Kernel space | `boot/`, `kernel/`, `drivers/`, `filesystem/`, `gui/` | ✔ | ✔ |
| System calls | `int 0x80` gate (DPL 3), register ABI (§9) | service API only (direct calls) | ✔ |
| System services | shell (`userspace/shell`), desktop session | ring 0 | ring 3 |
| User space | ELF64 processes with private address spaces | ✘ (P2) | ✔ |
| Graphical interface | `gui/` compositor + desktop | ring 0 | compositor in kernel, apps in ring 3 |

### Source layout

| Directory | Contents |
|---|---|
| `boot/` | Multiboot2 header, 32-bit bootstrap, long-mode switch, `grub.cfg` |
| `kernel/core/` | `kmain`, init order, panic/assert, logging, C++ runtime support (`mem*`, `__cxa_pure_virtual`), GDT/TSS |
| `kernel/memory/` | PMM, VMM/paging, kernel heap |
| `kernel/interrupts/` | IDT, ISR stubs (NASM), exception handlers, PIC, IRQ dispatch |
| `kernel/process/` | Tasks, scheduler, context switch (NASM), syscall dispatch (P2) |
| `drivers/` | One subdirectory or file pair per device |
| `filesystem/` | VFS, ramfs, initrd (USTAR) reader |
| `gui/` | Surfaces, drawing primitives, font, compositor, window manager, desktop |
| `userspace/` | Shell and future applications. May only include `include/sys/` (the service API) |
| `include/` | Public cross-module headers: `arch/x86_64/`, `lib/` (freestanding utilities), `sys/` (service API), `<module>/` interfaces |
| `linker/` | `kernel.ld` (memory layout and section rules) |
| `tests/` | Host unit tests (`tests/unit/`) and QEMU boot tests (`tests/boot/`) |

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
    B->>B: set boot stack, check magic 0x36D76289, CPUID long-mode check
    B->>B: build PML4, PDPT, PD: identity 0-4 GiB + higher-half alias, 2 MiB pages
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
| CR0 | PE=1, PG=0 | We build page tables and enable paging |
| CS, DS, ES, SS | Flat 32-bit segments | Load our own GDT before using segments |
| GDTR / IDTR | Undefined | Set our own GDT; keep interrupts off until the IDT exists |
| ESP | Undefined | Set a boot stack immediately |
| EFLAGS | IF=0, VM=0 | Interrupts stay disabled until `sti` in `kmain` |

The bootstrap page tables identity-map the first 4 GiB. This covers the kernel,
the boot information, the QEMU framebuffer (≈`0xFD000000`) and APIC MMIO. They also
map physical 0–1 GiB at `0xFFFFFFFF80000000`. Long mode is verified with
CPUID `0x80000001` (EDX bit 29); if it is missing, the bootstrap prints an error
to VGA text memory and halts.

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
| `0x0000000000000000`–`0x00007FFFFFFFFFFF` | User space, per process; page 0 never mapped | P2 |
| Identity map 0–4 GiB | Bootstrap only: early access to boot info, framebuffer, MMIO | Day 1; removed before user space |
| `0xFFFF800000000000` + phys | Direct map of all physical RAM | P1 |
| `0xFFFFC00000000000` | Kernel heap region | P1 |
| `0xFFFFFFFF80000000` + phys (kernel image at +1 MiB) | Kernel image: `.text` R-X, `.rodata` R--, `.data/.bss` RW- | Day 1 |

Paging uses 4 levels. The bootstrap maps 2 MiB pages; the VMM later maps 4 KiB
pages with per-section permissions and NX (P1). Physical and virtual addresses
are distinct strong types (`PhysAddr`, `VirtAddr`) so they cannot be mixed up silently.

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
| VGA text | `0xB8000`, 80×25 | MMIO | P0 · Day 2 |
| PS/2 keyboard | `0x60/0x64`, IRQ1 | Scancode set 1 → keycode → US layout | P0 · Day 3 |
| Framebuffer | Multiboot2 tag 8, 32 bpp linear | MMIO; honours pitch and colour masks | P0 · Day 3 |
| PIT 8254 | `0x40–0x43`, IRQ0 | 100 Hz periodic tick | P0 · Day 4 |
| PS/2 mouse | Aux port, IRQ12 | 3-byte packets | P1 · Day 6 |
| CMOS RTC | `0x70/0x71` | Polled, BCD decode | P1 |
| ATA PIO | `0x1F0` | Polled block reads | P2 |
| QEMU debug exit | `isa-debug-exit` at `0xF4` | Test harness only | P0 · Day 1 |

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
| Boot tests | Kernel reaches milestones | QEMU `-display none -serial stdio -device isa-debug-exit,iobase=0xf4,iosize=0x04`. The kernel prints markers and exits with a status code; a script checks both |
| Manual | Display, keyboard and mouse behaviour | `make run`; results are recorded in ROADMAP.md with evidence |
