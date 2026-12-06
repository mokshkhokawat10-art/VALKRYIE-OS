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
QEMU          ?= qemu-system-x86_64
GDB           ?= gdb

# ---- Layout ------------------------------------------------------------------
BUILD_DIR  := build
KERNEL_ELF := $(BUILD_DIR)/valkryie.elf
ISO        := $(BUILD_DIR)/valkryie.iso
ISO_ROOT   := $(BUILD_DIR)/iso_root
LDSCRIPT   := linker/kernel.ld
GRUB_CFG   := boot/grub.cfg

# Everything linked into the kernel image. userspace/ is included because the
# prototype runs system services (shell) in ring 0 — see ARCHITECTURE.md §9.
# tests/ is never linked into the kernel.
SRC_DIRS := boot kernel drivers filesystem gui userspace
CXX_SRCS := $(shell find $(SRC_DIRS) -type f -name '*.cpp' 2>/dev/null | sort)
ASM_SRCS := $(shell find $(SRC_DIRS) -type f -name '*.asm' 2>/dev/null | sort)
OBJS     := $(ASM_SRCS:%=$(BUILD_DIR)/%.o) $(CXX_SRCS:%=$(BUILD_DIR)/%.o)
DEPS     := $(OBJS:.o=.d)

# ---- Flags -------------------------------------------------------------------
OPT    ?= -O2
WERROR ?= 1

# Freestanding kernel C++: no hosted runtime, no exceptions/RTTI, no global
# ctors/atexit, no FP/SIMD (state is not saved on interrupts).
# 32-bit protected mode until the x86_64 migration (docs/ARCHITECTURE.md §12):
# -m32 -march=i686 here; the migration swaps them for -mno-red-zone -mcmodel=kernel.
CXXFLAGS := -std=c++20 $(OPT) -g \
            -ffreestanding -fno-exceptions -fno-rtti \
            -fno-threadsafe-statics -fno-use-cxa-atexit \
            -fno-stack-protector -fno-pic -fno-pie -fno-strict-aliasing \
            -fno-omit-frame-pointer -fno-asynchronous-unwind-tables \
            -m32 -march=i686 -mgeneral-regs-only

WARNINGS := -Wall -Wextra -Wshadow -Wnon-virtual-dtor -Wold-style-cast \
            -Wnull-dereference -Wformat=2 -Wimplicit-fallthrough \
            -Wundef -Wvla -Wmissing-declarations
ifeq ($(WERROR),1)
WARNINGS += -Werror
endif

CPPFLAGS  := -Iinclude -MMD -MP
NASMFLAGS := -f elf32 -g -F dwarf -w+all -Iinclude/
ifeq ($(WERROR),1)
NASMFLAGS += -Werror
endif

# The x86_64-elf driver passes no linker emulation for -m32, so elf_i386 is
# named explicitly. No -lgcc: only 64-bit libgcc is installed (ARCHITECTURE.md §12).
LDFLAGS := -T $(LDSCRIPT) -nostdlib -static -no-pie -Wl,-m,elf_i386 \
           -Wl,-z,max-page-size=0x1000 -Wl,-z,noexecstack \
           -Wl,--build-id=none -Wl,-Map=$(BUILD_DIR)/valkryie.map
LDLIBS  :=

# ---- QEMU --------------------------------------------------------------------
# -no-reboot/-no-shutdown: stop on triple fault instead of rebooting in a loop.
QEMU_MEM   ?= 256M
QEMU_FLAGS ?= -m $(QEMU_MEM) -serial stdio -no-reboot -no-shutdown
QEMU_EXTRA ?=

# ---- Targets -----------------------------------------------------------------
.PHONY: all iso run debug test check-toolchain clean help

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

iso: $(ISO)

# The Multiboot2 check guarantees grub.cfg (`multiboot2`) and the kernel header agree.
$(ISO): $(KERNEL_ELF) $(GRUB_CFG)
	$(GRUB_FILE) --is-x86-multiboot2 $(KERNEL_ELF) || { echo "error: $(KERNEL_ELF) has no valid Multiboot2 header" >&2; exit 1; }
	rm -rf $(ISO_ROOT)
	mkdir -p $(ISO_ROOT)/boot/grub
	cp $(KERNEL_ELF) $(ISO_ROOT)/boot/valkryie.elf
	cp $(GRUB_CFG) $(ISO_ROOT)/boot/grub/grub.cfg
	$(GRUB_MKRESCUE) -o $@ $(ISO_ROOT)

run: $(ISO)
	$(QEMU) -cdrom $< $(QEMU_FLAGS) $(QEMU_EXTRA)

debug: $(ISO)
	@echo "QEMU paused, GDB stub on :1234. In another shell:"
	@echo "  $(GDB) -ex 'set architecture i386:x86-64' -ex 'file $(KERNEL_ELF)' -ex 'target remote :1234'"
	@echo "(the stub always reports 64-bit registers, so the architecture is set before the 32-bit ELF loads)"
	$(QEMU) -cdrom $< $(QEMU_FLAGS) $(QEMU_EXTRA) -s -S

# Headless boot tests: no window, stdin detached, every QEMU run under a timeout.
test: $(ISO)
	KERNEL_ELF='$(KERNEL_ELF)' ISO='$(ISO)' TEST_DIR='$(BUILD_DIR)/test' \
	QEMU='$(QEMU)' GDB='$(GDB)' READELF='$(READELF)' NM='$(NM)' GRUB_FILE='$(GRUB_FILE)' \
	bash tests/boot/boot_test.sh < /dev/null

check-toolchain:
	@missing=0; \
	for t in $(CXX) $(NASM) $(GRUB_MKRESCUE) $(GRUB_FILE) xorriso mformat $(QEMU) $(GDB); do \
	  if p=$$(command -v $$t 2>/dev/null); then printf '  %-24s ok       %s\n' "$$t" "$$p"; \
	  else printf '  %-24s MISSING\n' "$$t"; missing=1; fi; \
	done; \
	if command -v $(CXX) >/dev/null 2>&1; then \
	  printf '  %-24s %s\n' "libgcc (-mno-red-zone)" "$$($(CXX) -mno-red-zone -print-libgcc-file-name)"; \
	fi; \
	exit $$missing

clean:
	rm -rf $(BUILD_DIR)

help:
	@echo "make                  build $(KERNEL_ELF)"
	@echo "make iso              build bootable $(ISO) (GRUB, Multiboot2)"
	@echo "make run              boot the ISO in QEMU (serial on stdio)"
	@echo "make debug            boot paused with GDB stub on :1234"
	@echo "make test             headless boot tests (tests/boot/boot_test.sh)"
	@echo "make check-toolchain  verify required tools are installed"
	@echo "make clean            remove $(BUILD_DIR)/"
	@echo "Variables: CROSS=$(CROSS) OPT=$(OPT) WERROR=$(WERROR) QEMU_MEM=$(QEMU_MEM) QEMU_EXTRA=..."

-include $(DEPS)
