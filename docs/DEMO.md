# VALKRYIE OS — Demonstration script

A guided tour of about fifteen minutes (ROADMAP 7.5, extended for 0.2.0). It follows
what the code is written to do. Most of its steps have been seen working, in the
0.1.0 boot and in the 0.2.0 release demonstration (docs/RELEASE.md), but not all of
them. Rehearse it once before showing it, and note any difference in ROADMAP.md.

**What to expect at each step is in the right-hand column.** Log lines are quoted
as the kernel prints them; `…` stands for values that vary.

## Setup

In WSL, from the repository:

```bash
export PATH="$HOME/opt/cross/bin:$PATH"
make clean iso           # "iso: build/valkryie.iso boots on BIOS ..." at the end
make fat-disk            # the FAT32 disk for section 9, if it does not exist yet
```

For section 9, boot with a copy of that disk:
`make run-fat-disk FAT_DISK_IMAGE=<copy>`. Or boot the release image the same way
(README.md, *Release 0.2.0*).

Arrange two windows side by side: the terminal (it shows the serial log) and the
QEMU window. Under WSLg the QEMU window can open behind others.

## 1. Boot and kernel initialization (2 min)

| Do | Show |
|---|---|
| `make run` | QEMU opens; GRUB's menu stays hidden (`timeout=0`) and the kernel starts at once |
| Point at the terminal | The serial log, line by line, the same lines as on the screen: the banner (`VALKRYIE OS 0.2.0` and, right-aligned, `x86_64, 64-bit long mode`), then each subsystem as `kmain` brings it up |
| Walk through the log | `boot:` the loader, command line and memory map → `fb:` the 1024×768 framebuffer → `cpu: long mode present` → `gdt:`, `idt:`, `irq:` (CPU tables, PIC) → `pmm:`, `vmm:`, `heap:` (memory) → `timer:` → `kbd:` → `vfs:` (initrd unpacked) → `rtc:` → `sched:` → `kmain: initialization complete` → `mouse:` → `desktop: 1024x768, back buffer … KiB, terminal …x…` |
| Explain | GRUB enters in 32-bit protected mode; the kernel's own bootstrap builds page tables, enters long mode and jumps to the higher half before any C++ runs (ARCHITECTURE.md §3) |

## 2. Graphical desktop (1 min)

| Do | Show |
|---|---|
| Point at the QEMU window | Gradient wallpaper with the logo; desktop icons (Terminal, Files, Apps, Monitor, System, Devices, Network, Settings, About, Shut down; Devices and Network since Phases 10 and 12) on the left; the taskbar at the bottom: Start button, a button per window, CPU and RAM use, the clock |
| Wait a second | The clock and the CPU/RAM figures update once a second |
| Explain | Everything is composed in a back buffer and only changed rectangles are copied to the screen; when nothing changes, the desktop thread sleeps instead of polling |

## 3. Terminal and shell (2 min)

| Do | Show |
|---|---|
| Click into the Terminal window | Focused title bar (accent colour); the cursor blinks |
| `help` | The command list |
| `version` | Name, version, architecture, build date, compiler, and `booted through BIOS firmware` |
| `meminfo` | Physical memory and heap use |
| `ps` | Threads: `idle`, `desktop`, `shell` (this shell) … |
| `ls /` then `cat /etc/motd` | Files from the initrd, in a RAM filesystem |
| Press Up twice, Enter | Line history |
| `programs` | `monitor` and `about`, and the programs in `/bin` (after 0.1.0, Phase 9.7) |
| `guess`, then numbers and Enter (after 0.1.0) | A ring-3 program that reads the keyboard; the shell shows its exit code |
| `spin`, then Ctrl+C (after 0.1.0) | A program that never stops is ended; the shell is back with exit code 130 |

## 4. System Monitor (1 min)

| Do | Show |
|---|---|
| `run monitor` in the terminal | `monitor started as thread …`; the System Monitor window opens on top and takes the focus |
| Point at it | CPU load, memory and the thread list, refreshed live |
| `sleep 3000` in the terminal (click it first) | CPU use stays low: sleeping threads use no CPU |

## 5. Start menu and About (1 min)

| Do | Show |
|---|---|
| Click Start (or press Ctrl+Esc) | The start menu, headed "VALKRYIE OS 0.2.0": Terminal, File Manager, Applications, System Monitor, System Information, Settings, About VALKRYIE, then Restart and Shut down |
| Choose "About VALKRYIE" | The About window: name and version, architecture, compiler, build date, firmware |
| Double-click the About desktop icon | A second About window: applications are threads, so several can run |

## 6. Window management (2 min)

| Do | Show |
|---|---|
| Drag a title bar | The window moves live, over the others |
| Click a window behind | It comes to the front and takes the focus |
| Drag the terminal's lower-right corner | An outline follows the mouse; on release the terminal re-lays its text for the new size and redraws the prompt |
| Type in the resized terminal | Long lines wrap at the new width |
| Double-click a title bar | Maximize; again to restore |
| Minimize button, then its taskbar button | The window hides and comes back |
| Alt+Tab, several times | Focus cycles through the windows |
| Alt+F4 on an About window, or its close button | It closes; its thread ends (`ps` no longer lists it) |

## 7. Keyboard and mouse (1 min)

| Do | Show |
|---|---|
| Move the mouse over a title-bar button | Hover feedback |
| Type fast in the terminal, Backspace, Left/Right, Home/End | The line editor keeps up; the cursor stays visible while typing and blinks when idle |
| Click another window | The terminal's cursor stops blinking (no focus) and stays shown |

## 8. Text console and shutdown (1 min)

| Do | Show |
|---|---|
| Start menu → Restart | QEMU reboots into GRUB |
| Hold Shift while GRUB starts, choose "VALKRYIE OS (text console)" | The same kernel with `nodesktop`: the log says `desktop: not started ("nodesktop" on the command line)` and the shell runs on the whole screen |
| `run monitor` | `run: this program needs the graphical desktop` |
| `shutdown` | `Powering off...`; QEMU exits |

## 9. Files, pipes and the 0.2.0 applications (4 min)

Needs the FAT32 disk copy (Setup).

| Do | Show |
|---|---|
| `cd /mnt/ata0p1`, `mkdir notes`, `cd notes`, `pwd` | A FAT32 volume on the disk, mounted at boot; the prompt shows the current directory |
| `seq 5 > numbers.txt`, `echo six >> numbers.txt`, `cat numbers.txt` | Redirection to a file; `seq` is a ring-3 program from `/bin` |
| `wc < numbers.txt` | `6 6 14`: standard input from a file |
| `seq 20 \| grep 1 \| wc` | `11 11 32`: a pipeline of three ring-3 programs |
| `ticker 100 300 \| upper`, then Ctrl+C | Both stages end, exit code 130 |
| `run filemanager` | The File Manager opens in the shell's directory. Type a letter to jump to a file (the preview shows it); F7 makes a folder, F4 a file, F2 renames, Delete deletes (asks first) |
| `run apps`, pick `seq`, type `3` as the argument, Enter | The output appears in the terminal; the launcher shows `seq exited with code 0` |
| `run systeminfo` | Version 0.2.0, firmware, CPU, memory, display, the disk and its partitions, the mounts |
| `run settings`, Right | Another wallpaper, at once (not saved) |
| `shutdown`, then boot again and `cat /mnt/ata0p1/notes/numbers.txt` | The file is still there: FAT32 on disk persists, the ramfs does not |

## 10. Optional: UEFI (1 min)

Needs `grub-efi-amd64-bin` (then `make clean iso`) and `ovmf`. `make clean` deletes
all of `build/`, release builds and development evidence included: list it first.

| Do | Show |
|---|---|
| `make run-uefi` | OVMF's boot screen, then the same boot; the log adds `boot: UEFI firmware, EFI system table at 0x…` |
| `version` | `booted through UEFI firmware`; About shows "Firmware UEFI" |
| Explain | One kernel, one entry: GRUB's EFI loader leaves boot services and enters the same 32-bit Multiboot2 entry as on BIOS (ARCHITECTURE.md §3) |

## 11. Optional: hardware discovery, Phase 10 (3 min)

A development build after 0.2.0 (not the release image). Start it with QEMU's edu
test device: `make run QEMU_EXTRA="-device edu"`.

| Do | Show |
|---|---|
| The boot log | `acpi:` lines (RSDP, tables, MADT, HPET), `apic:` (the local APIC for MSI), `pci:` (every function), `dev:` (which driver took each, which have none); a moment later `dev: 00:04.0 started (edu): MSI 0x40; self-test passed` |
| `devices`, `lspci -v` | The device tree; the PCI functions with their drivers, interrupts and BARs |
| `interrupts`, `acpi` | The IRQ lines and the MSI vectors with counts; the ACPI tables and the power features |
| `devctl detach <edu id>`, `interrupts`, `devctl attach <edu id>` | The driver lets go (MSI 0 of 64), takes the device again and runs its self-test |
| `hwinfo`, `hwinfo pci` | The same from a ring-3 program |
| Double-click the Devices icon; End; Delete; Insert | The Device Manager: the edu device's interrupt count, detached and attached from the keyboard |
| In QEMU's monitor (Ctrl+Alt+2): `system_powerdown` | The power button: the disks are synced, then ACPI S5 powers off |
| Optional: `make run QEMU_EXTRA="-M q35 -device edu"`, then `reboot` | ECAM for PCI at boot; the reset through the FADT's reset register |

## 12. Optional: VirtIO and SATA disks, Phase 11 (3 min)

A development build after 0.2.0 (not the release image). Make two copies of the FAT32
disk (`make fat-disk`, then `cp disks/valkryie-fat-disk.img /tmp/v.img` and
`/tmp/s.img`) and boot with one as a VirtIO disk and one as a SATA disk:
`make run QEMU_EXTRA="-drive if=none,id=v0,file=/tmp/v.img,format=raw -device virtio-blk-pci,drive=v0 -device ich9-ahci,id=ahci -drive if=none,id=s0,file=/tmp/s.img,format=raw -device ide-hd,drive=s0,bus=ahci.0"`.

| Do | Show |
|---|---|
| The boot log | `dev: …: virtio 1.x PCI transport …`, `virtio features accepted: …`, `storage: vblk0 registered …`; `AHCI 1.0 at …`, `port 0: sata0 "QEMU HARDDISK" …`; `fs: vblk0p1: fat32 volume "VALKFAT32" mounted on /mnt/vblk0p1`, the same for `sata0p1`; later `started (virtio-blk): … IRQ I/O ok` and `started (ahci): … IRQ ok` |
| `disks`, then `diskinfo vblk0` | Both disks and their partitions; `transfers   DMA, completion by interrupt`, `queue       8 slots of 16 KiB`, the requests done by interrupt |
| `write /mnt/sata0p1/hello.txt hello`, `cat /mnt/sata0p1/hello.txt` | A file on the SATA disk, through FAT32 and AHCI |
| `devices`, `interrupts` | `vblk0` under the virtio function, `sata0` under the AHCI controller; their MSI-X and MSI vectors with counts |
| `devctl detach <virtio id>` | Refused: `in use, unmount` |
| `umount /mnt/vblk0p1`, `umount /mnt/vblk0p2`, `devctl detach <virtio id>`, `devctl attach <virtio id>` | The disk unregistered and its MSI-X vector released, then registered again as `vblk0` with its volume mounted again |
| Double-click the Devices icon; End | The Device Manager: the disks and partitions under their controllers, with live counters |
| Double-click the System icon | System Information's storage rows: `VirtIO block, DMA + IRQ`, `AHCI/SATA, DMA + IRQ` |
| Optional: `make run-uefi QEMU_EXTRA="-M q35 -drive if=none,id=v0,file=/tmp/v.img,format=raw -device virtio-blk-pci,drive=v0"` | OVMF puts the virtio BAR above 4 GiB: `BAR4 at 0xC000000000, above the 4 GiB direct map: … mapped uncached` |

## 13. Optional: networking, Phase 12 (4 min)

A development build after 0.2.0 (not the release image). QEMU's default network card is
the one the driver knows; to let the host connect to the guest as well, start with
`make run QEMU_EXTRA="-nic user,model=e1000,hostfwd=tcp:127.0.0.1:5007-:7"`.

| Do | Show |
|---|---|
| The boot log | `dev: 00:03.0 bound to e1000: eth0 52:54:00:12:34:56, link up 1000 Mb/s, …`, then `net: eth0: DHCP lease 10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3, …` |
| `ifconfig` | `lo` and `eth0`: MAC, address, lease, traffic |
| `ping 10.0.2.2`, then `arp` | Four replies with their times (`q` stops earlier); the gateway's Ethernet address |
| `nslookup example.com nosuch.invalid` | Its addresses (the host needs a network); `host not found` |
| `httpget example.com` | A page over TCP, the status line and the size |
| `netcat 10.0.2.2 9 x` (no server there) | `connection refused` |
| `run -b echod 7`, `netstat`; on the host `nc 127.0.0.1 5007` and type | The listener in state `LISTEN`; each line comes back; `connection 1 accepted` in the guest |
| `nettest` | The socket calls checked over loopback, refusals included: `all checks passed` |
| Double-click the Network icon | The Network Manager on `eth0` |
| Type `10.0.2.2`, Enter; Tab | The ping's lines as they come; the ARP and DNS caches, the sockets, the counters |
| F4 | The diagnosis: interface, link, address, gateway, DNS, host. The host usually "answers no ping": QEMU's user network does not pass pings on |
| F6, F6, F5 | The interface switched off and on; a new DHCP lease |

## If something goes wrong

- Frozen window: the serial log shows how far the boot got; `PANIC` lines include
  the reason and registers. A triple fault: `make run QEMU_EXTRA="-d int,cpu_reset -D build/qemu.log"`.
- No desktop: check for `WARN: fb:` (no framebuffer) or `WARN: desktop:` in the log;
  the shell then runs on the text console.
- No mouse pointer: `WARN: mouse:` in the log; the keyboard shortcuts still work.
