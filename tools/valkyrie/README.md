# valkyrie: boot VALKRYIE OS with one command

Runs inside WSL/Linux. Needs `g++`, `qemu-system-x86_64` and, for UEFI, the `ovmf` package.

```bash
make -C tools/valkyrie install   # once: builds it, links it into ~/.local/bin
```

Open a new terminal, so that `~/.local/bin` is on the `PATH`, then:

```bash
valkyrie boot bios
valkyrie boot uefi
valkyrie boot bios --fullscreen
valkyrie boot uefi --fullscreen
valkyrie boot bios --iso path/to/valkyrie.iso
```

From PowerShell: `wsl -d Ubuntu-24.04 -- bash -lc "valkyrie boot bios"`.

- **ISO:** the newest release in `build/release/`, else `build/valkryie.iso`. It never
  builds one (`make iso`, `make release`), and prints which one it boots.
- **Stopping:** close the QEMU window, press Ctrl+C in the terminal, or run `shutdown`
  in VALKRYIE. Ctrl+Alt+F leaves full screen; Ctrl+Alt+G releases the mouse.
- **Storage:** nothing is written. No disk image is attached, so files made in
  VALKRYIE do not persist; use `make run-fat-disk` for that. UEFI settings are
  discarded when QEMU exits.
- `make clean` removes the program with the rest of `build/`; run the first command again.
