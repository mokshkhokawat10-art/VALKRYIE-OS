#!/bin/bash
# VALKRYIE OS — the header rule of ring-3 code (ROADMAP 8.5B, ARCHITECTURE.md §9)
#
# Usage: scripts/check-user-headers.sh DEPFILE...   (from the repository root)
#
# The user-space library, the applications and the ELF programs (ROADMAP 8.6)
# run in ring 3, in programs of their own. They may include only the library's
# headers (include/user/), the system-call ABI the kernel shares with them
# (include/syscall/abi.hpp), the header-only freestanding utilities
# (include/lib/) and their own private headers (userspace/lib/,
# userspace/apps/, userspace/programs/). A kernel header would compile, but it
# ties the program to kernel internals, and its functions are not in the
# program. The Makefile runs this on the dependency file GCC writes for every
# ring-3 object (-MMD), which names each project header the object includes,
# directly or not.

set -eu

status=0
for depfile in "$@"; do
    # Make syntax: "object: source header ... \" and, with -MP, "header:" lines.
    for path in $(sed -e 's/\\$//' -e 's/:$//' -e 's/: / /' "$depfile" | tr ' ' '\n' | sort -u); do
        case "$path" in
            *.h | *.hpp | *.inc) ;;
            *) continue ;;
        esac
        relative=$(realpath -m --relative-to=. -- "$path")
        case "$relative" in
            include/user/* | include/lib/* | include/syscall/abi.hpp | userspace/lib/* | userspace/apps/* | userspace/programs/*) ;;
            *)
                echo "error: ${depfile%.d}: ring-3 code includes $relative; it may include only" \
                    "include/user/, include/lib/, include/syscall/abi.hpp and userspace/lib/," \
                    "userspace/apps/ or userspace/programs/ headers" >&2
                status=1
                ;;
        esac
    done
done
exit "$status"
