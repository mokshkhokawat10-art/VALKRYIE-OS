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
# prototype runs system services (shell) in ring 0 — see ARCHITECTURE.md §9.
# tests/ is never linked into the kernel.
SRC_DIRS := boot kernel drivers filesystem gui userspace
CXX_SRCS := $(shell find $(SRC_DIRS) -type f -name '*.cpp' 2>/dev/null | sort)
ASM_SRCS := $(shell find $(SRC_DIRS) -type f -name '*.asm' 2>/dev/null | sort)
OBJS     := $(ASM_SRCS:%=$(BUILD_DIR)/%.o) $(CXX_SRCS:%=$(BUILD_DIR)/%.o)

# Inputs of the portability checks (check-i686, check-x86_64): every public
# header, compiled on its own, and the compile-time tests (static_assert only,
# never linked). Kernel sources are also compiled with the x86_64 flags.
HEADERS       := $(shell find include -type f -name '*.hpp' 2>/dev/null | sort)
COMPILE_TESTS := $(sort $(wildcard tests/compile/*.cpp))
CHECK64_DIR   := $(BUILD_DIR)/check-x86_64
CHECK64_OBJS  := $(CXX_SRCS:%=$(CHECK64_DIR)/%.o)

DEPS     := $(OBJS:.o=.d) $(CHECK64_OBJS:.o=.d)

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
.PHONY: all iso run run-uefi debug test release check-i686 check-x86_64 check-toolchain clean help

all: $(KERNEL_ELF)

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
# so the same tree always gives the same bytes.
$(INITRD): $(INITRD_FILES)
	@mkdir -p $(@D)
	$(TAR) --format=ustar --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 \
	  -cf $@ -C $(INITRD_DIR) .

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
	for t in $(CXX) $(NASM) $(GRUB_MKRESCUE) $(GRUB_FILE) $(XORRISO) mformat $(TAR) $(QEMU) $(GDB); do \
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
	@echo "make                  build $(KERNEL_ELF)"
	@echo "make iso              build bootable $(ISO) (GRUB, Multiboot2; BIOS, and UEFI if GRUB x86_64-efi is installed)"
	@echo "make run              boot the ISO in QEMU (serial on stdio; CPU model QEMU_CPU)"
	@echo "make run-uefi         boot the ISO in QEMU with OVMF (UEFI firmware)"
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
