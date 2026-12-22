# valkyrie, the boot utility (docs: tools/valkyrie/README.md). A host program:
# the host's compiler, not the kernel's cross compiler.
#   make -C tools/valkyrie            build/tools/valkyrie
#   make -C tools/valkyrie install    a link to it in ~/.local/bin
HOST_CXX ?= g++
ROOT     := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
OUT      := $(ROOT)/build/tools/valkyrie
BIN_DIR  ?= $(HOME)/.local/bin

.PHONY: all install
all: $(OUT)

$(OUT): valkyrie.cpp Makefile
	@mkdir -p $(@D)
	$(HOST_CXX) -std=c++20 -O2 -Wall -Wextra -Wshadow -Werror -o $@ $<

# Refuses to replace anything but a link.
install: $(OUT)
	@mkdir -p "$(BIN_DIR)"
	@if [ -e "$(BIN_DIR)/valkyrie" ] && [ ! -L "$(BIN_DIR)/valkyrie" ]; then \
	  echo "error: $(BIN_DIR)/valkyrie exists and is not a link; left as it is" >&2; exit 1; fi
	ln -sfn "$(OUT)" "$(BIN_DIR)/valkyrie"
