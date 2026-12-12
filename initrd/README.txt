VALKRYIE OS initial RAM disk
============================

These files come from the initrd/ directory of the source tree. `make iso`
packs it into build/initrd.tar (USTAR), GRUB loads that archive as a
Multiboot2 module, and the kernel copies its contents into the ramfs root
at boot (ROADMAP 5.5). Changes made in the shell (mkdir, touch) live in
memory only and are gone after a reboot.

Try:
  ls /etc
  cat /etc/motd
  cd /docs
  cat commands.txt
