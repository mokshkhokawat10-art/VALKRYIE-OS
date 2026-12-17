# =============================================================================
# VALKRYIE OS — top-level Makefile
# Build host: Linux (WSL2 Ubuntu). See docs/ENVIRONMENT.md.
# =============================================================================

SHELL         := /bin/bash
.SHELLFLAGS   := -eu -o pipefail -c
.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
MAKEFLAGS     += --no-builtin-rules

# ---- Toolchain ---------------------------------------------------------------
# Default: x86_64-elf cross compiler from scripts/build-toolchain.sh.
# Fallback: `make CROSS=` uses the host x86_64 Linux GCC with the same flags
# (its libgcc is not built with -mno-red-zone; see docs/ENVIRONMENT.md).
CROSS         ?= x86_64-elf-
CXX           := $(CROSS)g++
AR            := $(CROSS)ar
OBJCOPY       ?= $(CROSS)objcopy
READELF       ?= $(CROSS)readelf
NM            ?= $(CROSS)nm
NASM          ?= nasm
GRUB_MKRESCUE ?= grub-mkrescue
GRUB_FILE     ?= grub-file
XORRISO       ?= xorriso
TAR           ?= tar
QEMU          ?= qemu-system-x86_64
GDB           ?= gdb

# ---- Layout ------------------------------------------------------------------
BUILD_DIR  := build
KERNEL_ELF := $(BUILD_DIR)/valkryie.elf
KERNEL_MAP := $(BUILD_DIR)/valkryie.map
ISO        := $(BUILD_DIR)/valkryie.iso
ISO_ROOT   := $(BUILD_DIR)/iso_root
LDSCRIPT   := linker/kernel.ld
GRUB_CFG   := boot/grub.cfg
INITRD_DIR := initrd
INITRD     := $(BUILD_DIR)/initrd.tar
INITRD_FILES := $(shell find $(INITRD_DIR) -type f 2>/dev/null | sort)

# Everything linked into the kernel image. userspace/ is included because the
# prototype runs system services (shell) in ring 0 — see ARCHITECTURE.md §9 —
# except USER_SRC_DIRS, the ring-3 library and applications (ROADMAP 8.5B) and
# the ELF programs (8.6), which the user-space build below compiles and links
# on their own. tests/ is never linked into the kernel.
SRC_DIRS      := boot kernel drivers filesystem gui userspace
USER_SRC_DIRS := userspace/lib userspace/apps userspace/programs
NOT_USER_SRCS := $(foreach dir,$(USER_SRC_DIRS),-not -path '$(dir)/*')
CXX_SRCS := $(shell find $(SRC_DIRS) -type f -name '*.cpp' $(NOT_USER_SRCS) 2>/dev/null | sort)
ASM_SRCS := $(shell find $(SRC_DIRS) -type f -name '*.asm' $(NOT_USER_SRCS) 2>/dev/null | sort)
OBJS     := $(ASM_SRCS:%=$(BUILD_DIR)/%.o) $(CXX_SRCS:%=$(BUILD_DIR)/%.o)

# Inputs of the portability checks (check-i686, check-x86_64): every public
# header, compiled on its own, and the compile-time tests (static_assert only,
# never linked). Kernel sources are also compiled with the x86_64 flags.
HEADERS       := $(shell find include -type f -name '*.hpp' 2>/dev/null | sort)
COMPILE_TESTS := $(sort $(wildcard tests/compile/*.cpp))
CHECK64_DIR   := $(BUILD_DIR)/check-x86_64
CHECK64_OBJS  := $(CXX_SRCS:%=$(CHECK64_DIR)/%.o)

# Ring-3 user space (ROADMAP 8.5B, ARCHITECTURE.md §9): the user-space library
# (userspace/lib/) and the applications (userspace/apps/, one source file each).
# Each application becomes one flat binary (linker/user.ld): crt0 first, then
# the application, then the library as an archive, so only the members it uses
# are linked, then libgcc. The kernel embeds the binaries as data
# (kernel/process/user_apps.asm); neither link sees the other's objects.
USER_BUILD     := $(BUILD_DIR)/user
USER_LDSCRIPT  := linker/user.ld
USER_CRT0_SRC  := userspace/lib/crt0.asm
USER_LIB_CXX   := $(sort $(wildcard userspace/lib/*.cpp))
# ELF programs start with their arguments on the stack (ROADMAP 9.7.2), flat ones do not.
PROG_CRT0_SRC  := userspace/lib/crt0_elf.asm
USER_LIB_ASM   := $(filter-out $(USER_CRT0_SRC) $(PROG_CRT0_SRC),$(sort $(wildcard userspace/lib/*.asm)))
USER_LIB_OBJS  := $(USER_LIB_ASM:%=$(USER_BUILD)/%.o) $(USER_LIB_CXX:%=$(USER_BUILD)/%.o)
USER_CRT0      := $(USER_BUILD)/$(USER_CRT0_SRC).o
PROG_CRT0      := $(USER_BUILD)/$(PROG_CRT0_SRC).o
USER_LIB       := $(USER_BUILD)/libvalk-user.a
USER_APP_SRCS  := $(sort $(wildcard userspace/apps/*.cpp))
USER_APPS      := $(basename $(notdir $(USER_APP_SRCS)))
USER_APP_OBJS  := $(USER_APP_SRCS:%=$(USER_BUILD)/%.o)
USER_BIN_DIR   := $(USER_BUILD)/bin
USER_ELFS      := $(USER_APPS:%=$(USER_BIN_DIR)/%.elf)
USER_BINS      := $(USER_APPS:%=$(USER_BIN_DIR)/%.bin)
# The kernel object that INCBINs the binaries.
USER_EMBED_OBJ := $(BUILD_DIR)/kernel/process/user_apps.asm.o

# ELF programs (ROADMAP 8.6): userspace/programs/, one source file each, built
# against the same library, but with crt0_elf and linked by linker/user_elf.ld into a
# static ELF64 executable (build/user/programs/<name>.elf, with symbols and a
# map). A stripped copy of each goes into the initrd as /bin/<name>, where the
# kernel's ELF loader finds it; the kernel image does not contain them.
PROG_LDSCRIPT  := linker/user_elf.ld
PROG_SRCS      := $(sort $(wildcard userspace/programs/*.cpp))
PROGS          := $(basename $(notdir $(PROG_SRCS)))
PROG_OBJS      := $(PROG_SRCS:%=$(USER_BUILD)/%.o)
PROG_DIR       := $(USER_BUILD)/programs
PROG_ELFS      := $(PROGS:%=$(PROG_DIR)/%.elf)
# The initrd's tree: initrd/ plus bin/ with the programs.
INITRD_ROOT    := $(BUILD_DIR)/initrd_root

DEPS     := $(OBJS:.o=.d) $(CHECK64_OBJS:.o=.d) \
            $(USER_LIB_OBJS:.o=.d) $(USER_CRT0:.o=.d) $(PROG_CRT0:.o=.d) $(USER_APP_OBJS:.o=.d) \
            $(PROG_OBJS:.o=.d)

# ---- Flags -------------------------------------------------------------------
OPT    ?= -O2
WERROR ?= 1

# Freestanding kernel C++, shared by both modes: no hosted runtime, no
# exceptions/RTTI, no global ctors/atexit, no FP/SIMD (state is not saved on
# interrupts).
CXXFLAGS_COMMON := -std=c++20 $(OPT) -g \
                   -ffreestanding -fno-exceptions -fno-rtti \
                   -fno-threadsafe-statics -fno-use-cxa-atexit \
                   -fno-stack-protector -fno-pic -fno-pie -fno-strict-aliasing \
                   -fno-omit-frame-pointer -fno-asynchronous-unwind-tables \
                   -mgeneral-regs-only

# Reproducible release builds (ROADMAP 7.3, scripts/release.sh): with
# SOURCE_DATE_EPOCH set, GCC takes __DATE__/__TIME__ from it, and the checkout's
# absolute path is mapped out of the debug information.
ifdef SOURCE_DATE_EPOCH
CXXFLAGS_COMMON += -ffile-prefix-map=$(CURDIR)=.
endif

# Mode flags (docs/ARCHITECTURE.md §12). Since the x86_64 migration (ROADMAP
# X.1) the kernel is built with CXXFLAGS_X86_64: no red zone (an interrupt would
# overwrite it), and -mcmodel=kernel for code linked in the top 2 GiB.
# CXXFLAGS_I686 remains for `make check-i686`, which keeps the headers and the
# compile-time tests valid in 32-bit mode.
CXXFLAGS_I686   := -m32 -march=i686
CXXFLAGS_X86_64 := -m64 -mno-red-zone -mcmodel=kernel

CXXFLAGS := $(CXXFLAGS_COMMON) $(CXXFLAGS_X86_64)

WARNINGS := -Wall -Wextra -Wshadow -Wnon-virtual-dtor -Wold-style-cast \
            -Wnull-dereference -Wformat=2 -Wimplicit-fallthrough \
            -Wundef -Wvla -Wmissing-declarations
ifeq ($(WERROR),1)
WARNINGS += -Werror
endif

INCLUDES  := -Iinclude
CPPFLAGS  := $(INCLUDES) -MMD -MP
# elf64 objects; the bootstrap's 32-bit code is assembled with `bits 32` in them.
NASMFLAGS := -f elf64 -g -F dwarf -w+all -Iinclude/
ifeq ($(WERROR),1)
NASMFLAGS += -Werror
endif

# Flags of the compile-only checks of headers and compile-time tests.
CHECK_I686_FLAGS   := $(INCLUDES) $(CXXFLAGS_COMMON) $(CXXFLAGS_I686) $(WARNINGS)
CHECK_X86_64_FLAGS := $(INCLUDES) $(CXXFLAGS_COMMON) $(CXXFLAGS_X86_64) $(WARNINGS)

# max-page-size=0x1000: x86_64 ld aligns segments in the file to its larger
# default page size, which would push the Multiboot2 header past the first
# 32 KiB of the file, where GRUB searches for it. -lgcc: CXXFLAGS on the link
# line include -mno-red-zone, so the driver picks the no-red-zone libgcc
# multilib (ARCHITECTURE.md §12; checked by the boot tests).
LDFLAGS := -T $(LDSCRIPT) -nostdlib -static -no-pie \
           -Wl,-z,max-page-size=0x1000 -Wl,-z,noexecstack \
           -Wl,--build-id=none -Wl,-Map=$(KERNEL_MAP)
LDLIBS  := -lgcc

# Ring-3 code (ROADMAP 8.5B) keeps the kernel's freestanding rules
# (CXXFLAGS_COMMON: no hosted runtime, exceptions, RTTI or global constructors,
# and no FP/SIMD, because the kernel saves no FPU state for programs either),
# with user code's model instead of the kernel's: the small code model (linked
# at 0x400000), and the red zone allowed, since nothing writes below a
# program's RSP (an interrupt from ring 3 and SYSCALL both move to the kernel
# stack first). Without -mno-red-zone the driver links the default libgcc
# multilib, which matches. The include path is the kernel's; what ring-3 code
# may include is checked by scripts/check-user-headers.sh after each compile.
USER_CXXFLAGS  := $(CXXFLAGS_COMMON) -m64 -mcmodel=small
USER_CPPFLAGS  := $(INCLUDES) -MMD -MP
USER_NASMFLAGS := -f elf64 -g -F dwarf -w+all
ifeq ($(WERROR),1)
USER_NASMFLAGS += -Werror
endif
USER_LDCOMMON  := -nostdlib -static -no-pie \
                  -Wl,-z,max-page-size=0x1000 -Wl,-z,noexecstack -Wl,--build-id=none
USER_LDFLAGS   := -T $(USER_LDSCRIPT) $(USER_LDCOMMON)
USER_LDLIBS    := -lgcc
# ELF programs (ROADMAP 8.6): the same link with linker/user_elf.ld, which
# makes the segments; ld's warnings are errors, as the compiler's are.
PROG_LDFLAGS   := -T $(PROG_LDSCRIPT) $(USER_LDCOMMON) -Wl,--fatal-warnings

# ---- QEMU --------------------------------------------------------------------
# -no-reboot/-no-shutdown: stop on triple fault instead of rebooting in a loop.
# QEMU_CPU is the CPU model of `make run` and `make debug`: qemu64 is QEMU's
# default, qemu32 has no long mode. `make test` runs every boot test once per
# model in TEST_CPUS (ROADMAP 1.7); a subset is quicker but is not the Day 1 gate.
QEMU_MEM   ?= 256M
QEMU_CPU   ?= qemu64
QEMU_FLAGS ?= -m $(QEMU_MEM) -serial stdio -no-reboot -no-shutdown
QEMU_EXTRA ?=
TEST_CPUS  ?= qemu64 qemu32

# ---- Development disk (ROADMAP 9.2) ---------------------------------------------
# A raw image for QEMU's primary IDE master, the ATA PIO driver's disk. It lives
# outside BUILD_DIR, so `make clean` keeps it, and Git ignores it (/disks/).
# `make disk` creates it only when it does not exist and never overwrites one:
# zeros, with a header in sector 0 and a footer in the last sector, which the
# ATA demonstration checks (it writes only to a disk with that header). QEMU
# writes to the image in place, so its contents last from one run to the next.
# `-boot order=d`: the image has no boot sector; boot from the CD.
DISK_IMAGE ?= disks/valkryie-dev-disk.img
DISK_MIB   ?= 32
DISK_FLAGS ?= -drive file=$(DISK_IMAGE),format=raw,if=ide,index=0,media=disk -boot order=d

# The partitioned development disk (ROADMAP 9.3): a second image, for the
# partition registry, beside the first, which it never touches. 64 MiB
# (131072 sectors of 512 bytes) with an MBR (`make part-disk` writes the table
# byte by byte; storage/mbr_checks.cpp checks the same layout):
#   entry 1  bootable, type 0x0C (FAT32 LBA, unformatted), sectors 2048-34815
#   entry 2  type 0x83 (Linux), sectors 34816-51199: the I/O demonstration's writes
#   entry 3  type 0x05 (extended), sectors 51200-83967: an EBR with no entries
#   entry 4  empty
# Sector 0's boot-code area holds a text header, which the I/O demonstration
# checks before it writes, and bytes 440-443 the disk signature "VALK"; the
# first and last sector of entries 1 and 2, and the disk's last sector, hold
# text markers. Same rules as the first image: created only when missing, never
# overwritten, kept by `make clean`, ignored by Git.
PART_DISK_IMAGE ?= disks/valkryie-part-disk.img
PART_DISK_FLAGS ?= -drive file=$(PART_DISK_IMAGE),format=raw,if=ide,index=0,media=disk -boot order=d

# The FAT32 development disk (ROADMAP 9.4): a third image, 128 MiB, made by
# scripts/make-fat-disk.sh with mtools: an MBR with two FAT32 partitions
# (VALKFAT32 with test files; VALKFULL, nearly full and with three broken
# cluster chains on purpose) and a Linux partition with markers that no FAT32
# operation may touch. Same rules as the other two: created only when
# missing, never overwritten, kept by `make clean`, ignored by Git.
FAT_DISK_IMAGE ?= disks/valkryie-fat-disk.img
FAT_DISK_FLAGS ?= -drive file=$(FAT_DISK_IMAGE),format=raw,if=ide,index=0,media=disk -boot order=d

# ---- Firmware (ROADMAP 7.6) ----------------------------------------------------
# grub-mkrescue puts a boot loader on the ISO for every GRUB platform installed:
# i386-pc (package grub-pc-bin) for BIOS, x86_64-efi (grub-efi-amd64-bin) for
# UEFI, so the same `make iso` gives a BIOS or a BIOS + UEFI image. `make
# run-uefi` boots it with the OVMF firmware (package ovmf); its variable store
# is copied into BUILD_DIR, so the system's copy stays untouched.
GRUB_LIB_DIR ?= /usr/lib/grub
GRUB_EFI_DIR := $(GRUB_LIB_DIR)/x86_64-efi
HAVE_UEFI    := $(if $(wildcard $(GRUB_EFI_DIR)/modinfo.sh),1,0)
OVMF_CODE    ?= /usr/share/OVMF/OVMF_CODE_4M.fd
OVMF_VARS    ?= /usr/share/OVMF/OVMF_VARS_4M.fd
REQUIRE_UEFI ?= 0
RELEASE_DIR  ?= $(BUILD_DIR)/release

# ---- Targets -----------------------------------------------------------------
.PHONY: all user iso disk part-disk fat-disk run run-disk run-part-disk run-fat-disk run-uefi debug test release check-i686 check-x86_64 check-toolchain clean help

all: $(KERNEL_ELF) $(PROG_ELFS)

$(KERNEL_ELF): $(OBJS) $(LDSCRIPT)
	$(if $(strip $(OBJS)),,$(error No kernel sources under: $(SRC_DIRS) — kernel implementation starts in Phase 1 (docs/ROADMAP.md)))
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

$(BUILD_DIR)/%.cpp.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(WARNINGS) -c $< -o $@

$(BUILD_DIR)/%.asm.o: %.asm
	@mkdir -p $(@D)
	$(NASM) $(NASMFLAGS) -MD $(@:.o=.d) -MP $< -o $@

# ---- Ring-3 user space (ROADMAP 8.5B, ARCHITECTURE.md §9) ------------------------
# The applications' flat binaries and the ELF programs, without the kernel.
user: $(USER_BINS) $(PROG_ELFS)

# Kept, although only steps towards the binaries: the ELF has the symbols and
# the debug information, and the map shows what the library contributed.
.SECONDARY: $(USER_CRT0) $(PROG_CRT0) $(USER_APP_OBJS) $(USER_ELFS) $(PROG_OBJS)

$(USER_BUILD)/%.cpp.o: %.cpp scripts/check-user-headers.sh
	@mkdir -p $(@D)
	$(CXX) $(USER_CPPFLAGS) $(USER_CXXFLAGS) $(WARNINGS) -c $< -o $@
	@bash scripts/check-user-headers.sh $(@:.o=.d)

$(USER_BUILD)/%.asm.o: %.asm
	@mkdir -p $(@D)
	$(NASM) $(USER_NASMFLAGS) -MD $(@:.o=.d) -MP $< -o $@

# The library as an archive (deterministic: no timestamps or owners).
$(USER_LIB): $(USER_LIB_OBJS)
	@mkdir -p $(@D)
	rm -f $@
	$(AR) rcsD $@ $^

$(USER_BIN_DIR)/%.elf: $(USER_BUILD)/userspace/apps/%.cpp.o $(USER_CRT0) $(USER_LIB) $(USER_LDSCRIPT)
	@mkdir -p $(@D)
	$(CXX) $(USER_CXXFLAGS) $(USER_LDFLAGS) -Wl,-Map=$(@:.elf=.map) -o $@ \
	  $(USER_CRT0) $< $(USER_LIB) $(USER_LDLIBS)

# The allocated sections only, from user::kCodeBase on: what spawn_flat() loads.
$(USER_BIN_DIR)/%.bin: $(USER_BIN_DIR)/%.elf
	$(OBJCOPY) -O binary $< $@

# The kernel embeds the binaries; INCBIN finds them on NASM's include path.
$(USER_EMBED_OBJ): $(USER_BINS)
$(USER_EMBED_OBJ): NASMFLAGS += -I$(USER_BIN_DIR)/

# ELF programs (ROADMAP 8.6): static ELF64 executables for the ELF loader.
$(PROG_DIR)/%.elf: $(USER_BUILD)/userspace/programs/%.cpp.o $(PROG_CRT0) $(USER_LIB) $(PROG_LDSCRIPT)
	@mkdir -p $(@D)
	$(CXX) $(USER_CXXFLAGS) $(PROG_LDFLAGS) -Wl,-Map=$(@:.elf=.map) -o $@ \
	  $(PROG_CRT0) $< $(USER_LIB) $(USER_LDLIBS)

# ---- Portability checks (docs/ARCHITECTURE.md §11, §12) ------------------------
# Compile only, never linked. check-x86_64 compiles every kernel C++ source to an
# object with the x86_64 flags, the kernel's flags since ROADMAP X.1, into its
# own directory. That is a full compile, because only the assembler checks
# inline-asm operand sizes. Both checks compile every header in include/ on its
# own (it must include what it uses, and is checked before any .cpp includes it)
# and the compile-time tests, which therefore still hold in 32-bit mode.
check-i686:   CHECK_MODE  := i686
check-i686:   CHECK_FLAGS := $(CHECK_I686_FLAGS)
check-x86_64: CHECK_MODE  := x86_64
check-x86_64: CHECK_FLAGS := $(CHECK_X86_64_FLAGS)
check-x86_64: $(CHECK64_OBJS)

check-i686 check-x86_64:
	@for h in $(HEADERS); do \
	  printf '#include "%s"\n' "$${h#include/}" | $(CXX) $(CHECK_FLAGS) -fsyntax-only -x c++ - \
	    || { echo "error: $$h does not compile on its own with the $(CHECK_MODE) flags" >&2; exit 1; }; \
	done
	@for t in $(COMPILE_TESTS); do \
	  $(CXX) $(CHECK_FLAGS) -fsyntax-only $$t \
	    || { echo "error: compile-time test $$t fails with the $(CHECK_MODE) flags" >&2; exit 1; }; \
	done
	@echo "$@ passed: $(words $(HEADERS)) headers compiled on their own, $(words $(COMPILE_TESTS)) compile-time test files"

$(CHECK64_DIR)/%.cpp.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS_COMMON) $(CXXFLAGS_X86_64) $(WARNINGS) -c $< -o $@

iso: $(ISO)

# The initrd (ROADMAP 5.5, ARCHITECTURE.md §8): initrd/ as a USTAR archive,
# which GRUB loads as a Multiboot2 module. Sorted names, owner 0 and mtime 0,
# so the same tree always gives the same bytes. Since ROADMAP 8.6 the archive
# also holds bin/ with the ELF programs, stripped of symbols and debug
# information (the build/user/programs/ copies keep them); the tree is put
# together in INITRD_ROOT, the source tree initrd/ stays as it is.
$(INITRD): $(INITRD_FILES) $(PROG_ELFS)
	@mkdir -p $(@D)
	rm -rf $(INITRD_ROOT)
	mkdir -p $(INITRD_ROOT)/bin
	cp -R $(INITRD_DIR)/. $(INITRD_ROOT)/
	for elf in $(PROG_ELFS); do \
	  $(OBJCOPY) --strip-all "$$elf" "$(INITRD_ROOT)/bin/$$(basename "$$elf" .elf)"; \
	done
	$(TAR) --format=ustar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 \
	  -cf $@ -C $(INITRD_ROOT) .

# The Multiboot2 check guarantees grub.cfg (`multiboot2`) and the kernel header agree.
$(ISO): $(KERNEL_ELF) $(GRUB_CFG) $(INITRD)
	$(GRUB_FILE) --is-x86-multiboot2 $(KERNEL_ELF) || { echo "error: $(KERNEL_ELF) has no valid Multiboot2 header" >&2; exit 1; }
	rm -rf $(ISO_ROOT)
	mkdir -p $(ISO_ROOT)/boot/grub
	cp $(KERNEL_ELF) $(ISO_ROOT)/boot/valkryie.elf
	cp $(INITRD) $(ISO_ROOT)/boot/initrd.tar
	cp $(GRUB_CFG) $(ISO_ROOT)/boot/grub/grub.cfg
	$(GRUB_MKRESCUE) -o $@ $(ISO_ROOT)
	@if [ "$(HAVE_UEFI)" = 1 ]; then echo "iso: $@ boots on BIOS and UEFI"; \
	 else echo "iso: $@ boots on BIOS only (install grub-efi-amd64-bin for UEFI)"; fi

run: $(ISO)
	$(QEMU) -cdrom $< -cpu $(QEMU_CPU) $(QEMU_FLAGS) $(QEMU_EXTRA)

# The same image under UEFI firmware (OVMF). Needs a UEFI-capable ISO.
run-uefi: $(ISO)
	@[ "$(HAVE_UEFI)" = 1 ] || { echo "error: $(ISO) has no UEFI loader: install grub-efi-amd64-bin, then make clean iso" >&2; exit 1; }
	@[ -f "$(OVMF_CODE)" ] && [ -f "$(OVMF_VARS)" ] || { echo "error: no OVMF firmware at $(OVMF_CODE) (package ovmf)" >&2; exit 1; }
	cp $(OVMF_VARS) $(BUILD_DIR)/ovmf_vars.fd
	$(QEMU) -drive if=pflash,format=raw,unit=0,readonly=on,file=$(OVMF_CODE) \
	  -drive if=pflash,format=raw,unit=1,file=$(BUILD_DIR)/ovmf_vars.fd \
	  -cdrom $< -cpu $(QEMU_CPU) $(QEMU_FLAGS) $(QEMU_EXTRA)

# The development disk (above). The image is written under a temporary name
# and moved into place with mv -n, which never replaces an existing file.
disk:
	@if [ -e "$(DISK_IMAGE)" ]; then \
	  echo "disk: $(DISK_IMAGE) exists; left as it is"; \
	else \
	  set -e; mkdir -p "$(dir $(DISK_IMAGE))"; \
	  tmp="$(DISK_IMAGE).tmp.$$$$"; sectors=$$(( $(DISK_MIB) * 2048 )); \
	  truncate -s $(DISK_MIB)M "$$tmp"; \
	  printf 'VALKRYIE-DEV-DISK v1: raw development disk for the ATA PIO driver (ROADMAP 9.2), %s sectors of 512 bytes, made by make disk. No partition table. The ATA demonstration uses sectors 1-9, 1024-1151, 4096-4159 and 8192-8255, and restores sector 0 and the last sector after testing them.\n' "$$sectors" | \
	    dd of="$$tmp" bs=512 seek=0 conv=notrunc status=none; \
	  printf 'VALKRYIE-DEV-DISK-END: the last sector, %s of %s\n' "$$(( sectors - 1 ))" "$$sectors" | \
	    dd of="$$tmp" bs=512 seek=$$(( sectors - 1 )) conv=notrunc status=none; \
	  mv -n "$$tmp" "$(DISK_IMAGE)"; rm -f "$$tmp"; \
	  echo "disk: $(DISK_IMAGE) created, $(DISK_MIB) MiB ($$sectors sectors of 512 bytes)"; \
	fi

# The ISO with the development disk as the primary IDE master (ROADMAP 9.2).
# The CD-ROM is the secondary master. Blocks like `make run`.
run-disk: $(ISO) disk
	$(QEMU) -cdrom $< $(DISK_FLAGS) -cpu $(QEMU_CPU) $(QEMU_FLAGS) $(QEMU_EXTRA)

# The partitioned development disk (above), made like the first: printf and dd
# into a temporary file, moved into place with mv -n.
part-disk:
	@if [ -e "$(PART_DISK_IMAGE)" ]; then \
	  echo "part-disk: $(PART_DISK_IMAGE) exists; left as it is"; \
	else \
	  set -e; mkdir -p "$(dir $(PART_DISK_IMAGE))"; \
	  tmp="$(PART_DISK_IMAGE).tmp.$$$$"; \
	  put() { dd of="$$tmp" bs=1 seek="$$1" conv=notrunc status=none; }; \
	  truncate -s 64M "$$tmp"; \
	  printf 'VALKRYIE-PART-DISK v1: partitioned development disk (ROADMAP 9.3), 131072 sectors of 512 bytes, made by make part-disk. MBR: 1 bootable 0x0C 2048-34815 (unformatted), 2 0x83 34816-51199 (written by the I/O demonstration), 3 0x05 extended 51200-83967 (empty EBR), 4 empty. No boot code: boot from the CD.\n' | put 0; \
	  printf 'VALK\x00\x00' | put 440; \
	  printf '\x80\xfe\xff\xff\x0c\xfe\xff\xff\x00\x08\x00\x00\x00\x80\x00\x00' | put 446; \
	  printf '\x00\xfe\xff\xff\x83\xfe\xff\xff\x00\x88\x00\x00\x00\x40\x00\x00' | put 462; \
	  printf '\x00\xfe\xff\xff\x05\xfe\xff\xff\x00\xc8\x00\x00\x00\x80\x00\x00' | put 478; \
	  printf '\x55\xaa' | put 510; \
	  printf 'VALKRYIE-PART p1 FIRST: entry 1, type 0x0C, sectors 2048-34815, unformatted\n' | put $$(( 2048 * 512 )); \
	  printf 'VALKRYIE-PART p1 LAST: sector 34815\n' | put $$(( 34815 * 512 )); \
	  printf 'VALKRYIE-PART p2 FIRST: entry 2, type 0x83, sectors 34816-51199\n' | put $$(( 34816 * 512 )); \
	  printf 'VALKRYIE-PART p2 LAST: sector 51199\n' | put $$(( 51199 * 512 )); \
	  printf '\x55\xaa' | put $$(( 51200 * 512 + 510 )); \
	  printf 'VALKRYIE-PART-DISK-END: the last sector, 131071 of 131072\n' | put $$(( 131071 * 512 )); \
	  mv -n "$$tmp" "$(PART_DISK_IMAGE)"; rm -f "$$tmp"; \
	  echo "part-disk: $(PART_DISK_IMAGE) created, 64 MiB (131072 sectors of 512 bytes, MBR with 3 entries)"; \
	fi

run-part-disk: $(ISO) part-disk
	$(QEMU) -cdrom $< $(PART_DISK_FLAGS) -cpu $(QEMU_CPU) $(QEMU_FLAGS) $(QEMU_EXTRA)

# The FAT32 development disk (above).
fat-disk:
	bash scripts/make-fat-disk.sh $(FAT_DISK_IMAGE)

run-fat-disk: $(ISO) fat-disk
	$(QEMU) -cdrom $< $(FAT_DISK_FLAGS) -cpu $(QEMU_CPU) $(QEMU_FLAGS) $(QEMU_EXTRA)

# A release from scratch: build/release/valkryie-<version>-x86_64/ with the
# ISO, the kernel's symbols, README, BUILDINFO and SHA256SUMS (docs/RELEASE.md).
release:
	RELEASE_DIR='$(RELEASE_DIR)' GRUB_EFI_DIR='$(GRUB_EFI_DIR)' REQUIRE_UEFI='$(REQUIRE_UEFI)' \
	MAKE='$(MAKE)' CROSS='$(CROSS)' bash scripts/release.sh

debug: $(ISO)
	@echo "QEMU paused, GDB stub on :1234. In another shell:"
	@echo "  $(GDB) -ex 'set architecture i386:x86-64' -ex 'file $(KERNEL_ELF)' -ex 'target remote :1234'"
	@echo "(across the 32-to-64-bit switch use hbreak on symbols; 'set architecture i386' only to disassemble 32-bit code)"
	$(QEMU) -cdrom $< -cpu $(QEMU_CPU) $(QEMU_FLAGS) $(QEMU_EXTRA) -s -S

# Portability checks first, then the headless boot tests: no window, stdin
# detached, every QEMU run under a timeout. Each boot test runs once per model in
# TEST_CPUS; QEMU_FLAGS goes along for the test of `make run`'s configuration.
test: $(ISO) check-i686 check-x86_64
	KERNEL_ELF='$(KERNEL_ELF)' KERNEL_MAP='$(KERNEL_MAP)' ISO='$(ISO)' GRUB_CFG='$(GRUB_CFG)' TEST_DIR='$(BUILD_DIR)/test' \
	TEST_CPUS='$(TEST_CPUS)' QEMU_FLAGS='$(QEMU_FLAGS)' XORRISO='$(XORRISO)' \
	QEMU='$(QEMU)' GDB='$(GDB)' READELF='$(READELF)' NM='$(NM)' GRUB_FILE='$(GRUB_FILE)' \
	CXX='$(CXX)' CHECK_I686_FLAGS='$(CHECK_I686_FLAGS)' CHECK_X86_64_FLAGS='$(CHECK_X86_64_FLAGS)' \
	CHECK64_DIR='$(CHECK64_DIR)' CXX_SRCS='$(CXX_SRCS)' \
	bash tests/boot/boot_test.sh < /dev/null

check-toolchain:
	@missing=0; \
	for t in $(CXX) $(AR) $(OBJCOPY) $(NASM) $(GRUB_MKRESCUE) $(GRUB_FILE) $(XORRISO) mformat $(TAR) $(QEMU) $(GDB); do \
	  if p=$$(command -v $$t 2>/dev/null); then printf '  %-24s ok       %s\n' "$$t" "$$p"; \
	  else printf '  %-24s MISSING\n' "$$t"; missing=1; fi; \
	done; \
	if command -v $(CXX) >/dev/null 2>&1; then \
	  printf '  %-24s %s\n' "libgcc (-mno-red-zone)" "$$($(CXX) -mno-red-zone -print-libgcc-file-name)"; \
	fi; \
	if [ "$(HAVE_UEFI)" = 1 ]; then printf '  %-24s ok       %s\n' "GRUB x86_64-efi" "$(GRUB_EFI_DIR)"; \
	else printf '  %-24s optional, missing: the ISO boots on BIOS only (grub-efi-amd64-bin)\n' "GRUB x86_64-efi"; fi; \
	if [ -f "$(OVMF_CODE)" ]; then printf '  %-24s ok       %s\n' "OVMF (make run-uefi)" "$(OVMF_CODE)"; \
	else printf '  %-24s optional, missing (ovmf)\n' "OVMF (make run-uefi)"; fi; \
	exit $$missing

clean:
	rm -rf $(BUILD_DIR)

help:
	@echo "make                  build $(KERNEL_ELF), with the ring-3 applications embedded, and the ELF programs"
	@echo "make user             build only the ring-3 applications ($(USER_BIN_DIR)/*.bin) and ELF programs ($(PROG_DIR)/*.elf)"
	@echo "make iso              build bootable $(ISO) (GRUB, Multiboot2; BIOS, and UEFI if GRUB x86_64-efi is installed); the initrd gets /bin/<program>"
	@echo "make run              boot the ISO in QEMU (serial on stdio; CPU model QEMU_CPU)"
	@echo "make run-uefi         boot the ISO in QEMU with OVMF (UEFI firmware)"
	@echo "make disk             create the development disk $(DISK_IMAGE) if it does not exist (never overwrites)"
	@echo "make run-disk         like make run, with the development disk as the primary IDE master"
	@echo "make part-disk        create the partitioned development disk $(PART_DISK_IMAGE) if it does not exist (never overwrites)"
	@echo "make run-part-disk    like make run, with the partitioned disk as the primary IDE master"
	@echo "make fat-disk         create the FAT32 development disk $(FAT_DISK_IMAGE) if it does not exist (never overwrites)"
	@echo "make run-fat-disk     like make run, with the FAT32 disk as the primary IDE master"
	@echo "make release          release build into $(RELEASE_DIR)/ (REQUIRE_UEFI=1: fail without UEFI)"
	@echo "make debug            boot paused with GDB stub on :1234"
	@echo "make test             portability checks + headless boot tests under each model in TEST_CPUS"
	@echo "make check-x86_64     compile all kernel C++ with the x86_64 flags (never linked)"
	@echo "make check-i686       compile headers and compile-time tests with the kernel's flags"
	@echo "make check-toolchain  verify required tools are installed"
	@echo "make clean            remove $(BUILD_DIR)/"
	@echo "Variables: CROSS=$(CROSS) OPT=$(OPT) WERROR=$(WERROR) QEMU_MEM=$(QEMU_MEM) QEMU_CPU=$(QEMU_CPU)"
	@echo "           TEST_CPUS='$(TEST_CPUS)' QEMU_EXTRA=..."

-include $(DEPS)
