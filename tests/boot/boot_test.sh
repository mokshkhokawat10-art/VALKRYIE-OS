#!/usr/bin/env bash
# VALKRYIE OS — headless boot tests, run by `make test`.
#
# Each test reports PASS or FAIL. All tests run even when one fails; the exit
# status is 1 if any failed. The Makefile passes tools and paths through the
# environment. QEMU always runs headless, with stdin detached, under a timeout.
#
# Tests that only inspect files run once. Every boot test runs once per QEMU CPU
# model in TEST_CPUS (ROADMAP 1.7; the Makefile's default is "qemu64 qemu32"),
# with that model's expected results. Its results start with the model's name in
# brackets, and its logs go to $TEST_DIR/<model>/. Only models whose expected
# results are known (KNOWN_CPUS) are accepted.
#
# Tests by ROADMAP task:
#   1.3   ELF layout, Multiboot2 header placement and checksum, a corrupted
#         header is rejected, no undefined symbols, GRUB enters _start with the
#         Multiboot2 magic in EAX.
#   1.4a  Stack layout; the boot ends with QEMU exit status 33 (isa-debug-exit);
#         at kmain entry: stack, GDT and segment registers, arguments and EFLAGS;
#         a wrong magic ends with status 35; without the device,
#         qemu_debug_exit() returns into kmain and QEMU keeps running.
#   1.4b  check-x86_64 produced an ELF64 x86-64 object for every kernel C++
#         source; storing a pointer in a uint32_t compiles with the i686 flags
#         and fails with the x86_64 flags; CPUID long-mode detection records 1
#         under -cpu qemu64 and 0 under -cpu qemu32, and both boots still end
#         with status 33. The header and compile-time checks
#         (make check-i686, check-x86_64) run before this script, and make test
#         stops if they fail.
#   1.5   The kernel defines the C runtime memory functions, and mem.cpp calls
#         nothing; the serial log holds the boot log's lines, in order, with
#         CR LF (since Days 2-9 every subsystem adds its own, most with addresses
#         or sizes, so each one's line is required and others may stand between:
#         check_boot_log); without a serial port the UART init fails and the boot
#         still ends with status 33; a wrong magic goes through panic(), whose
#         report (headline, place, registers: 2.4) ends the log, status 35;
#         without the debug-exit device panic() halts the CPU with interrupts off.
#   1.6   No driver translates addresses; a wrong magic panics before the
#         display is initialized. On the VGA text console, which the kernel uses
#         only when GRUB grants no framebuffer (3.4, 3.6): the VGA driver gets the
#         buffer at phys_to_virt(0xB8000), the address the log prints; up to the
#         memory map's summary, the VGA text buffer holds exactly the serial log
#         lines, the rest of the screen is blank, the colours are the banner's
#         and the warning's, and the hardware cursor is on and follows the text;
#         with the cursor set to the last row through GDB, the text scrolls up
#         with its colours; without a serial port the screen still shows the
#         banner and the log. With a framebuffer these are reported as not
#         applicable, never as passed. VGA memory is read through GDB, the CRTC
#         cursor registers through the QEMU monitor's port I/O commands
#         (`monitor o`, `monitor i`); the first of them also saves a screenshot,
#         build/test/<model>/vga-screen.png, for review.
#   1.7   The kernel and grub.cfg inside the ISO are byte-identical to the built
#         kernel and boot/grub.cfg; the boot tests run under every model in
#         TEST_CPUS (long mode present under qemu64, absent under qemu32); with
#         `make run`'s configuration (the Makefile's QEMU_FLAGS: serial on stdio,
#         no debug-exit device) stdout carries the boot log up to the shell's
#         greeting, QEMU writes nothing to stderr, and a second after that line
#         QMP reports the VM as running (a triple fault would stop it without
#         ending QEMU).
#   X.1   The kernel is an ELF64 executable whose entry _start is below 4 GiB;
#         every segment is at its physical address (the bootstrap) or at
#         physical + 0xFFFFFFFF80000000 (the kernel), all below 1 GiB, none
#         writable and executable; the boot page tables and the boot stack lie
#         in .boot.bss; the no-red-zone libgcc is linked. Under qemu64: at
#         long_mode_entry the CPU is in long mode (CR0.PG, CR4.PAE, EFER.LME and
#         LMA, CR3 = boot_pml4, 64-bit CS), exactly the 0-1 GiB identity, the
#         0-4 GiB direct map at 0xFFFF800000000000 (3.2) and the
#         0xFFFFFFFF80000000 alias are mapped, the code at kmain's link address
#         equals the ELF, and EDI/ESI hold GRUB's EAX/EBX (X.1's halt in long
#         mode is gone since X.2). Under qemu32: the bootstrap reports that
#         the CPU has no long mode on serial and VGA, with paging never enabled,
#         and ends with status 35, or halts without the device.
#   X.2   The bootstrap jumps to the higher half and calls kmain on the kernel
#         stack with the x86-64 System V convention, so the tests of 1.4a-1.6
#         run again under qemu64. Their GDB probes read arguments from RDI/RSI
#         and 8-byte return addresses, and the expected lines show the mode:
#         the banner label and the 64-bit virtual address of the VGA buffer.
#         Under qemu32 the kernel stops in the bootstrap, before kmain, so
#         those tests are reported as not applicable there, never as passed.

set -u -o pipefail

: "${KERNEL_ELF:?set by the Makefile}" "${ISO:?set by the Makefile}" "${TEST_DIR:?set by the Makefile}"
: "${CXX:?set by the Makefile}" "${CHECK64_DIR:?set by the Makefile}" "${CXX_SRCS:?set by the Makefile}"
: "${CHECK_I686_FLAGS:?set by the Makefile}" "${CHECK_X86_64_FLAGS:?set by the Makefile}"
: "${GRUB_CFG:?set by the Makefile}" "${QEMU_FLAGS:?set by the Makefile}" "${KERNEL_MAP:?set by the Makefile}"
: "${TEST_CPUS?set by the Makefile}"   # may be set but empty: check_cpu_models rejects that
: "${QEMU:=qemu-system-x86_64}" "${GDB:=gdb}" "${READELF:=readelf}" "${NM:=nm}"
: "${GRUB_FILE:=grub-file}" "${XORRISO:=xorriso}"
: "${GDB_PORT:=1235}"        # `make debug` uses 1234
: "${BOOT_TIMEOUT:=60}"      # seconds for one QEMU boot (TCG: SeaBIOS + GRUB)

readonly MB2_HEADER_MAGIC=0xE85250D6   # in the kernel image
readonly MB2_BOOT_MAGIC=0x36D76289     # in EAX at the handoff
readonly MB2_SEARCH_LIMIT=32768        # GRUB scans the first 32 KiB of the file
readonly KERNEL_LOAD_ADDR=0x100000
# Bash arithmetic is 64-bit two's complement: the higher-half addresses are
# negative, and sums and differences wrap modulo 2^64 like the CPU's.
readonly KERNEL_VIRT_BASE=0xFFFFFFFF80000000   # linker/kernel.ld, boot/boot.inc
readonly BOOT_MAP_LIMIT=0x40000000     # the identity and kernel maps cover physical 0-1 GiB
readonly DIRECT_MAP_BASE=0xFFFF800000000000    # boot/boot.inc, include/memory/phys_map.hpp
readonly DIRECT_MAP_GIB=4              # boot/boot.inc: one boot page directory per GiB
readonly PAGE_SIZE=4096
readonly BOOT_STACK_SIZE=4096          # boot/entry32.asm
readonly QEMU_RAM_MIB=256
readonly KERNEL_STACK_SIZE=16384       # boot/entry64.asm
readonly GDT_LIMIT=0x17                # 3 descriptors
readonly DEBUG_EXIT_DEVICE=isa-debug-exit,iobase=0xf4,iosize=0x04
readonly DEBUG_EXIT_SUCCESS=0x10       # DebugExitCode::kSuccess
readonly EXIT_STATUS_SUCCESS=33        # (0x10 << 1) | 1
readonly EXIT_STATUS_FAILURE=35        # (0x11 << 1) | 1
readonly TRUNCATION_FIXTURE=tests/compile/negative/pointer_truncation.cpp
readonly COM1_PORT=0x3f8

# Serial log lines (extended regular expressions, kernel/core/kmain.cpp).
readonly LOG_SERIAL_READY='serial: COM1 ready \(16550, 115200 8N1\)'
readonly LOG_SERIAL_MISSING='serial: no UART at COM1, logging to the screen only'
# The console (3.4, 3.6): on the framebuffer GRUB granted, or on VGA text.
readonly LOG_FB_READY='fb: [0-9]+x[0-9]+, 32 bpp, pitch [0-9]+, at phys 0x[0-9A-F]{8}, virt 0xFFFF8000[0-9A-F]{8}; console [0-9]+x[0-9]+'
readonly LOG_FB_MISSING='WARN: fb: .*, console on VGA text'
readonly LOG_VGA_READY='vga: 80x25 text, buffer at phys 0x000B8000, virt 0xFFFF8000000B8000'
readonly LOG_MAGIC_OK='boot: Multiboot2 magic 0x36D76289 ok, boot info at 0x[0-9A-F]{8}'
readonly LOG_MAGIC_WRONG='boot: Multiboot2 magic 0x00000000 is wrong, expected 0x36D76289'
readonly LOG_COMPLETE='kmain: initialization complete'
readonly LOG_PANIC_MAGIC='PANIC: wrong Multiboot2 magic'
# The rest of panic()'s report (2.4): the call, eight register lines, the end.
readonly LOG_REG='[0-9A-F]{16}'
readonly -a LOG_PANIC_REPORT=(
    '  at [^ ]*kmain\.cpp:[0-9]+, in .+'
    "  RIP=$LOG_REG  RSP=$LOG_REG  RBP=$LOG_REG"
    "  RAX=$LOG_REG  RBX=$LOG_REG  RCX=$LOG_REG"
    "  RDX=$LOG_REG  RSI=$LOG_REG  RDI=$LOG_REG"
    "  R8 =$LOG_REG  R9 =$LOG_REG  R10=$LOG_REG"
    "  R11=$LOG_REG  R12=$LOG_REG  R13=$LOG_REG"
    "  R14=$LOG_REG  R15=$LOG_REG  RFLAGS=$LOG_REG"
    "  CR0=$LOG_REG  CR2=$LOG_REG  CR3=$LOG_REG"
    "  CR4=$LOG_REG  CS=[0-9A-F]{4} SS=[0-9A-F]{4} DS=[0-9A-F]{4} ES=[0-9A-F]{4} FS=[0-9A-F]{4} GS=[0-9A-F]{4}"
    '  System halted\.'
)
# X.1: the bootstrap's error without long mode.
readonly LOG_NO_LONG_MODE='PANIC: this CPU has no long mode; VALKRYIE needs an x86_64 CPU'
# The banner: 78-column rules, the title with the CPU mode right-aligned to
# column 78, the tagline, and an empty line.
readonly LOG_BANNER_RULE='={78}'
readonly -a LOG_BANNER=(
    "$LOG_BANNER_RULE"
    '  VALKRYIE OS 0\.1\.0 {35}x86_64, 64-bit long mode'
    '  Experimental hobby operating system\. Freestanding C\+\+20, booted by GRUB 2\.'
    "$LOG_BANNER_RULE"
    ''
)
# One line of each subsystem that kmain starts after the CPU line, in its order
# (kernel/core/kmain.cpp, steps 5-13). Only the parts that do not depend on the
# build, the machine's memory or the date are spelled out.
readonly -a LOG_SUBSYSTEMS=(
    'gdt: kernel GDT and TSS loaded, code 0x08, data 0x10, TSS 0x28'
    'idt: 256 interrupt gates loaded, exceptions 0-31 report and halt, #DF on IST1'
    'irq: 8259 PICs remapped to vectors 32-47, all lines masked'
    'pmm: [0-9]+ MiB available, .*'
    'vmm: kernel page tables at 0x[0-9A-F]+, .*, identity map removed'
    'vmm: kernel stack 0xFFFFFFFF8[0-9A-F]{7}-0xFFFFFFFF8[0-9A-F]{7}, guard page at 0xFFFFFFFF8[0-9A-F]{7} unmapped'
    'heap: at 0xFFFFC00000000000, .*'
    'timer: PIT channel 0 on IRQ0, .*'
    'kbd: PS/2 keyboard on IRQ1, .*'
    'storage: block device registry ready, [0-9]+ slots'
    'partitions: [0-9]+ disks scanned'
    'vfs: ramfs mounted on /; initrd "initrd" .*'
    'fs: [0-9]+ devices probed, .*'
    'rtc: .* \(CMOS clock\)'
    'proc: process table, [0-9]+ slots; .*'
    'sched: round-robin, [0-9]+ ms quantum; services ready'
    'user: ring 3 ready; [0-9]+ system calls through INT 0x80.*'
)
# The last line of a boot without the debug-exit device that the tests wait for.
readonly LOG_SHELL_READY="VALKRYIE OS 0\\.1\\.0 shell\\. Type 'help' for the list of commands\\."
# The lines up to the memory map's summary on the VGA text console, where the
# 1.6 tests look at the screen: later ones would scroll them away.
readonly -a LOG_VGA_HEAD=("$LOG_FB_MISSING" "$LOG_VGA_READY" "$LOG_MAGIC_OK")
# Set by set_cpu_model for the CPU model under test: its CPUID line, and the
# required lines of a normal boot on serial, in order.
LOG_CPU_LINE=""
LOG_NORMAL_BOOT=()

# QEMU CPU models whose expected results set_cpu_model knows.
readonly KNOWN_CPUS="qemu64 qemu32"

# VGA text mode (drivers/vga/vga_text.cpp, include/drivers/vga_text.hpp).
readonly VGA_BUFFER=0xb8000          # physical; GDB dumps it through the identity map, before
                                     # vmm::init() removes that map (4.5)
readonly VGA_BUFFER_END=0xb8fa0      # 80 x 25 cells of 2 bytes
# The address kmain gives the driver: phys_to_virt(0xB8000), in the direct map.
printf -v VGA_BUFFER_VIRT '0x%x' $(( DIRECT_MAP_BASE + VGA_BUFFER ))
readonly VGA_BUFFER_VIRT
readonly VGA_COLUMNS=80
readonly VGA_ROWS=25
readonly VGA_CURSOR_FIRST_LINE=14    # CRTC 0x0A bits 0-4; bit 5 set = cursor off
readonly VGA_CURSOR_LAST_LINE=15     # CRTC 0x0B bits 0-4
# Attributes (background << 4 | foreground) of the banner, as two hex digits.
readonly ATTR_GRAY=07                # light grey on black: log text, blank cells
readonly ATTR_RULE=0b                # light cyan on black
readonly ATTR_NAME=0f                # white on black
readonly ATTR_ERROR=0c               # light red on black: the bootstrap's error (X.1)
readonly ATTR_WARN=0e                # yellow on black: a WARN line (2.1)

failures=0
tests_run=0
not_applicable_count=0   # results that cannot apply to the CPU model under test; never passed
RESULT_TAG=""   # "[<model>] " while the boot tests of one CPU model run

pass() { tests_run=$((tests_run + 1)); printf 'PASS  %s%s\n' "$RESULT_TAG" "$1"; }
fail() {
    tests_run=$((tests_run + 1)); failures=$((failures + 1))
    printf 'FAIL  %s%s\n      %s\n' "$RESULT_TAG" "$1" "$2"
}
# A test that cannot apply to the CPU model under test, with the number of
# results it reports and why. Usage: not_applicable <function> <results> <reason>
not_applicable() {
    not_applicable_count=$((not_applicable_count + $2))
    printf 'N/A   %s%s (%d): %s\n' "$RESULT_TAG" "$1" "$2" "$3"
}

# ---- Helpers: CPU models ------------------------------------------------------

# Stops the script, before any test runs, unless TEST_CPUS names at least one
# model and every model it names is in KNOWN_CPUS.
check_cpu_models() {
    local cpu
    if [ -z "${TEST_CPUS// /}" ]; then
        echo "error: TEST_CPUS is empty; known models: $KNOWN_CPUS" >&2; exit 2
    fi
    for cpu in $TEST_CPUS; do
        case " $KNOWN_CPUS " in
            *" $cpu "*) ;;
            *) echo "error: unknown CPU model '$cpu' in TEST_CPUS; known models: $KNOWN_CPUS" >&2
               exit 2 ;;
        esac
    done
}

# Selects CPU model <cpu> for the boot tests that follow: the -cpu option that
# the QEMU helpers pass, the expected CPUID result and boot log, the result tag
# and the log directory. qemu64 reports long mode (CPUID 0x80000001, EDX bit
# 29); qemu32 does not. Under qemu64 the boot log is kmain's (ROADMAP X.2);
# under qemu32 it is the bootstrap's error line (X.1), and kmain never runs, so
# there is no CPU line.
TEST_CPU=""
CPU_LONG_MODE=""
BOOT_DIR=""
set_cpu_model() {
    TEST_CPU=$1
    case $1 in
        qemu64) CPU_LONG_MODE=1; LOG_CPU_LINE='cpu: long mode present'
                LOG_NORMAL_BOOT=("${LOG_BANNER[@]}" "$LOG_SERIAL_READY"
                                 "($LOG_FB_READY|$LOG_VGA_READY)" "$LOG_MAGIC_OK"
                                 "$LOG_CPU_LINE" "${LOG_SUBSYSTEMS[@]}" "$LOG_COMPLETE") ;;
        qemu32) CPU_LONG_MODE=0; LOG_CPU_LINE=''
                LOG_NORMAL_BOOT=("$LOG_NO_LONG_MODE") ;;
    esac
    RESULT_TAG="[$1] "
    BOOT_DIR="$TEST_DIR/$1"
    mkdir -p "$BOOT_DIR"
}

# ---- Helpers: the kernel file -------------------------------------------------

# Symbol address from nm as 0x-prefixed hex; empty if the symbol is missing.
symbol_addr() {
    "$NM" "$KERNEL_ELF" | awk -v s="$1" '$3 == s { print "0x" $1; exit }'
}

# Address of a C++ function, by its demangled name without the parameter list.
function_addr() {
    "$NM" -C "$KERNEL_ELF" | awk -v s="$1(" 'index($3, s) == 1 { print "0x" $1; exit }'
}

# Address of a C++ variable, by its demangled name.
object_addr() {
    "$NM" -C "$KERNEL_ELF" | awk -v s="$1" '$3 == s { print "0x" $1; exit }'
}

# "<0xaddr> <0xoffset> <0xsize> <type>" of a section; empty if missing.
section_info() {
    "$READELF" -SW "$KERNEL_ELF" | awk -v s="$1" '
        /^ *\[ *[0-9]+\]/ {
            sub(/^ *\[ *[0-9]+\] */, "")
            if ($1 == s) { print "0x" $3, "0x" $4, "0x" $5, $2; exit }
        }'
}

# <count> bytes at virtual address <addr>, from the kernel file, as "fa bc 20 ...":
# read from the PROGBITS section that holds them. Prints nothing if none does.
# The containment test is done in bash, whose 64-bit arithmetic holds the
# higher-half addresses exactly (awk's floating point does not).
elf_bytes() {
    local addr=$1 count=$2 name type sec_addr sec_off sec_size delta
    while read -r name type sec_addr sec_off sec_size _; do
        [ "$type" = PROGBITS ] || continue
        delta=$(( addr - 0x$sec_addr ))
        if (( delta >= 0 && delta + count <= 0x$sec_size )); then
            od -An -tx1 -j "$(( 0x$sec_off + delta ))" -N "$count" "$KERNEL_ELF" | xargs
            return
        fi
    done < <("$READELF" -SW "$KERNEL_ELF" | sed -n 's/^ *\[ *[0-9]*\] *//p')
}

# A GDB printf command that prints "<tag> xx xx ..." for <count> bytes at <addr>.
gdb_print_bytes() {
    local tag=$1 addr=$2 count=$3 i fmt="" args=""
    for (( i = 0; i < count; i++ )); do
        fmt+=" %02x"
        args+=", *(unsigned char *)($addr + $i)"
    done
    printf 'printf "%s%s\\n"%s' "$tag" "$fmt" "$args"
}

# Value of a field in `readelf -h`, e.g. "Class", of the kernel or of <file>.
# Usage: elf_header_field <field> [file]
elf_header_field() {
    "$READELF" -hW "${2:-$KERNEL_ELF}" | awk -F: -v f="$1" '
        { key = $1; sub(/^ +/, "", key) }
        key == f { val = $2; for (i = 3; i <= NF; i++) val = val ":" $i
                   sub(/^ +/, "", val); print val; exit }'
}

# ---- Helpers: QEMU and GDB ----------------------------------------------------

qemu_pid=""
qemu_status=""

# Starts QEMU headless and paused (-S), CPU model $TEST_CPU, with a GDB stub on
# $GDB_PORT. The serial port writes to <log prefix>.serial; with --no-serial the
# machine has none.
# Usage: start_qemu_paused <log prefix> [--no-serial] [extra QEMU arguments...]
start_qemu_paused() {
    local log=$1 serial; shift
    serial="file:$log.serial"
    if [ "${1:-}" = --no-serial ]; then serial=none; shift; fi
    rm -f "$log.serial"
    "$QEMU" -cdrom "$ISO" -cpu "$TEST_CPU" -m "${QEMU_RAM_MIB}M" -display none -no-reboot \
        -no-shutdown -serial "$serial" -gdb "tcp:127.0.0.1:$GDB_PORT" -S "$@" \
        < /dev/null > "$log.qemu" 2>&1 &
    qemu_pid=$!
}

# Boots without GDB, CPU model $TEST_CPU, until QEMU exits by itself, or kills it
# after $BOOT_TIMEOUT. The serial port writes to <log prefix>.serial. Sets
# qemu_status to QEMU's exit status (124 on timeout).
# Usage: run_qemu <log prefix> [extra QEMU arguments...]
run_qemu() {
    local log=$1; shift
    rm -f "$log.serial"
    timeout "$BOOT_TIMEOUT" "$QEMU" -cdrom "$ISO" -cpu "$TEST_CPU" -m "${QEMU_RAM_MIB}M" \
        -display none -no-reboot -no-shutdown -serial "file:$log.serial" "$@" \
        < /dev/null > "$log.qemu" 2>&1
    qemu_status=$?
}

# Runs GDB in batch mode against the stub; each argument is one GDB command.
# The architecture is set before the 32-bit ELF is loaded because QEMU's stub
# always reports the 64-bit register set ($eax, $esp are the low halves).
# Output goes to <log prefix>.gdb, without the \r that QEMU's monitor output
# (`monitor info registers`) ends its lines with. Returns GDB's status (124 on
# timeout).
run_gdb() {
    local log=$1; shift
    local -a args=(-ex 'set architecture i386:x86-64' -ex "file $KERNEL_ELF"
                   -ex 'set tcp connect-timeout 20' -ex "target remote 127.0.0.1:$GDB_PORT")
    local cmd
    for cmd in "$@"; do args+=(-ex "$cmd"); done
    timeout "$BOOT_TIMEOUT" "$GDB" -nx -batch "${args[@]}" < /dev/null 2>&1 \
        | tr -d '\r' > "$log.gdb"
}

# Waits up to <seconds> for QEMU to exit by itself, then kills it if needed.
# Sets qemu_status to QEMU's exit status, or to "running" if it was killed.
finish_qemu() {
    local seconds=$1 i
    for (( i = 0; i < seconds * 10; i++ )); do
        kill -0 "$qemu_pid" 2>/dev/null || break
        sleep 0.1
    done
    if kill -0 "$qemu_pid" 2>/dev/null; then
        kill "$qemu_pid" 2>/dev/null
        wait "$qemu_pid" 2>/dev/null
        qemu_status=running
    else
        wait "$qemu_pid" 2>/dev/null
        qemu_status=$?
    fi
}

# The VM run state ("running", "shutdown", "paused", ...) that the QMP server of
# a QEMU started with -qmp tcp:127.0.0.1:<port> reports. Prints nothing if it
# does not answer within 5 s.
qmp_query_status() {
    local port=$1 fd line
    exec {fd}<>"/dev/tcp/127.0.0.1/$port" 2>/dev/null || return 0
    read -r -t 5 line <&"$fd"                                  # greeting
    printf '%s\n' '{"execute":"qmp_capabilities"}' >&"$fd"
    read -r -t 5 line <&"$fd"                                  # {"return": {}}
    printf '%s\n' '{"execute":"query-status"}' >&"$fd"
    while read -r -t 5 line <&"$fd"; do                         # skips any event
        case $line in
            *'"return"'*'"status"'*) sed -n 's/.*"status": *"\([a-z-]*\)".*/\1/p' <<< "$line"; break ;;
        esac
    done
    exec {fd}>&-
}

# Value of KEY=0x... in the first line of <file> that starts with <tag>.
tagged_value() {
    grep -m1 "^$2 " "$1" | sed -n "s/.* $3=\(0x[0-9a-f]*\).*/\1/p"
}

# Checks the serial log <file> line by line. Each <pattern> is an extended
# regular expression for one whole line, without its line ending. The log must
# hold exactly these lines, in this order, each ending in CR LF. Prints the
# first problem and returns 1, or prints nothing and returns 0.
# Usage: check_serial_log <file> <pattern>...
check_serial_log() {
    local file=$1; shift
    if [ ! -s "$file" ]; then echo "no serial output ($file)"; return 1; fi
    if [ "$(tail -c 2 "$file" | od -An -tx1 | xargs)" != "0d 0a" ]; then
        echo "the log does not end in CR LF ($file)"; return 1
    fi
    local -a lines
    mapfile -t lines < "$file"
    if (( ${#lines[@]} != $# )); then
        echo "${#lines[@]} lines, expected $#: $(tr -d '\r' < "$file" | paste -sd '|')"; return 1
    fi
    local i=0 pattern line
    for pattern in "$@"; do
        line=${lines[i]}
        i=$((i + 1))
        if [[ $line != *$'\r' ]]; then echo "line $i does not end in CR LF"; return 1; fi
        line=${line%$'\r'}
        if ! [[ $line =~ ^${pattern}$ ]]; then echo "line $i is '$line', expected /$pattern/"; return 1; fi
    done
}

# Checks the serial log <file> of a boot that other lines may join, such as the
# memory map's regions or the disks found: the first <pattern> (as in
# check_serial_log) is the first line, every other one matches a line after the
# previous one's, no line is a panic, and every line but an unfinished last one
# ends in CR LF. Prints the first problem and returns 1.
# Usage: check_boot_log <file> <pattern>...
check_boot_log() {
    local file=$1; shift
    if [ ! -s "$file" ]; then echo "no serial output ($file)"; return 1; fi
    local -a lines
    mapfile -t lines < "$file"
    local i line
    for i in "${!lines[@]}"; do
        line=${lines[i]}
        if [[ $line != *$'\r' ]] && (( i + 1 < ${#lines[@]} )); then
            echo "line $((i + 1)) does not end in CR LF"; return 1
        fi
        line=${line%$'\r'}
        if [[ $line == PANIC:* ]]; then echo "line $((i + 1)) is '$line'"; return 1; fi
        if (( $# > 0 )) && [[ $line =~ ^${1}$ ]]; then
            shift
        elif (( i == 0 )); then
            echo "line 1 is '$line', expected /$1/"; return 1
        fi
    done
    if (( $# > 0 )); then echo "no line matches /$1/ after the lines before it"; return 1; fi
}

# ---- Helpers: VGA ------------------------------------------------------------

# Whether kmain put the console on VGA text in the boot that test_serial_boot_log
# made, because GRUB granted no framebuffer (ROADMAP 3.6).
console_on_vga_text() {
    tr -d '\r' < "$BOOT_DIR/serial-log.serial" 2>/dev/null | grep -qE "^$LOG_VGA_READY\$"
}

# The attributes that a WARN line on row <row> of VGA dump <file> must have, as a
# spec for check_vga_attrs: its text in yellow.
warn_row_spec() {
    local length
    length="$(vga_text_rows "$1" | awk -v r="$2" 'NR == r + 1 { print length($0) }')"
    echo "$2:0:$(( ${length:-1} - 1 )):$ATTR_WARN"
}

# Sets vga_cmds to GDB commands that save the VGA text buffer to <file> and print
# the CRTC cursor registers through the QEMU monitor's port I/O commands, one
# "portb[0x03d5] = 0x.." line each: cursor start, cursor end, location high, low.
vga_cmds=()
set_vga_gdb_commands() {
    vga_cmds=("dump binary memory $1 $VGA_BUFFER $VGA_BUFFER_END")
    local reg
    for reg in 0x0a 0x0b 0x0e 0x0f; do
        vga_cmds+=("monitor o /b 0x3d4 $reg" 'monitor i /b 0x3d5')
    done
}

# The four CRTC values from <gdb log>, as "start end high low" (0x-prefixed).
crtc_values() {
    grep -o 'portb\[0x03d5\] = 0x[0-9a-f]*' "$1" | sed 's/.* = //' | xargs
}

# The 25 rows of a VGA dump as text, one line each, trailing spaces removed. A
# byte outside printable ASCII shows as '?'.
vga_text_rows() {
    od -An -v -tu1 -w160 "$1" | awk '{
        s = ""
        for (i = 1; i <= NF; i += 2) { c = $i + 0; s = s ((c >= 32 && c < 127) ? sprintf("%c", c) : "?") }
        sub(/ +$/, "", s)
        print s
    }'
}

# The attribute bytes of a VGA dump: 25 lines of 80 two-digit hex values.
vga_attr_rows() {
    od -An -v -tx1 -w160 "$1" | awk '{ s = $2; for (i = 4; i <= NF; i += 2) s = s " " $i; print s }'
}

# An attribute map in the format of vga_attr_rows: every cell <default>, except
# the cells that the specs "row:first_column:last_column:attribute" set.
expected_attr_rows() {
    local default=$1; shift
    awk -v d="$default" -v specs="$*" 'BEGIN {
        for (r = 0; r < 25; r++) for (c = 0; c < 80; c++) a[r, c] = d
        n = split(specs, s, " ")
        for (i = 1; i <= n; i++) {
            split(s[i], f, ":")
            for (c = f[2] + 0; c <= f[3] + 0; c++) a[f[1] + 0, c] = f[4]
        }
        for (r = 0; r < 25; r++) { line = a[r, 0]; for (c = 1; c < 80; c++) line = line " " a[r, c]; print line }
    }'
}

# Compares the attributes of VGA dump <file> with the map the specs describe
# (see expected_attr_rows). Prints the first differing cell and returns 1.
# Usage: check_vga_attrs <file> <default> <spec>...
check_vga_attrs() {
    local file=$1; shift
    if [ ! -s "$file" ]; then echo "no VGA dump ($file)"; return 1; fi
    local diff
    diff="$(awk 'NR == FNR { want[FNR] = $0; next }
        {
            split($0, g, " "); split(want[FNR], w, " ")
            for (c = 1; c <= 80; c++) if (g[c] != w[c]) {
                printf "row %d column %d: 0x%s, expected 0x%s\n", FNR - 1, c - 1, g[c], w[c]; exit
            }
        }' <(expected_attr_rows "$@") <(vga_attr_rows "$file"))"
    if [ -n "$diff" ]; then echo "$diff"; return 1; fi
}

# Checks the text of VGA dump <file>: rows before <first row> are blank, the
# next rows match the patterns (extended regular expressions for whole rows,
# trailing spaces ignored), and every later row is blank. Prints the first
# problem and returns 1.
# Usage: check_vga_rows <file> <first row> <pattern>...
check_vga_rows() {
    local file=$1 first=$2; shift 2
    if [ ! -s "$file" ]; then echo "no VGA dump ($file)"; return 1; fi
    local -a rows
    mapfile -t rows < <(vga_text_rows "$file")
    if (( ${#rows[@]} != VGA_ROWS )); then echo "the dump has ${#rows[@]} rows ($file)"; return 1; fi
    local i pattern
    for (( i = 0; i < first; i++ )); do
        if [ -n "${rows[i]}" ]; then echo "row $i is '${rows[i]}', expected blank"; return 1; fi
    done
    for pattern in "$@"; do
        if ! [[ ${rows[i]} =~ ^${pattern}$ ]]; then echo "row $i is '${rows[i]}', expected /$pattern/"; return 1; fi
        i=$((i + 1))
    done
    for (( ; i < VGA_ROWS; i++ )); do
        if [ -n "${rows[i]}" ]; then echo "row $i is '${rows[i]}', expected blank"; return 1; fi
    done
}

# The VGA rows from 0 equal the first <count> lines of the serial log <serial>
# (CR LF removed), in order. Prints the first difference and returns 1.
check_vga_matches_serial() {
    local vga=$1 serial=$2 count=$3
    if [ ! -s "$serial" ]; then echo "no serial output ($serial)"; return 1; fi
    local -a rows lines
    mapfile -t rows < <(vga_text_rows "$vga")
    mapfile -t -n "$count" lines < <(tr -d '\r' < "$serial")
    if (( ${#lines[@]} != count )); then echo "${#lines[@]} serial lines, expected at least $count"; return 1; fi
    local i
    for i in "${!lines[@]}"; do
        if [ "${rows[i]}" != "${lines[i]}" ]; then
            echo "VGA row $i is '${rows[i]}', serial line $((i + 1)) is '${lines[i]}'"; return 1
        fi
    done
}

# Checks the CRTC values in <gdb log>: the cursor is on, with scan lines 14-15,
# at (row, column). Prints the first problem and returns 1.
# Usage: check_vga_cursor <gdb log> <row> <column>
check_vga_cursor() {
    local start end high low location expected
    read -r start end high low <<< "$(crtc_values "$1")"
    if [ -z "${low:-}" ]; then echo "no CRTC values in $1"; return 1; fi
    if (( start & 0x20 )); then echo "cursor start register $start: bit 5 set, the cursor is off"; return 1; fi
    if (( (start & 0x1f) != VGA_CURSOR_FIRST_LINE || (end & 0x1f) != VGA_CURSOR_LAST_LINE )); then
        echo "cursor scan lines $((start & 0x1f))-$((end & 0x1f)), expected $VGA_CURSOR_FIRST_LINE-$VGA_CURSOR_LAST_LINE"
        return 1
    fi
    location=$(( (high << 8) | low ))
    expected=$(( $2 * VGA_COLUMNS + $3 ))
    if (( location != expected )); then
        echo "cursor at $location (row $((location / VGA_COLUMNS)) column $((location % VGA_COLUMNS))), expected row $2 column $3"
        return 1
    fi
}

# GDB command that prints the 6 bytes at $pc as "CODE xx xx xx xx xx xx".
readonly GDB_PRINT_CODE='printf "CODE %02x %02x %02x %02x %02x %02x\n", *(unsigned char *)$pc, *(unsigned char *)($pc + 1), *(unsigned char *)($pc + 2), *(unsigned char *)($pc + 3), *(unsigned char *)($pc + 4), *(unsigned char *)($pc + 5)'

# ---- ROADMAP 1.3 -------------------------------------------------------------

# X.1: an ELF64 x86-64 executable. GRUB enters _start in 32-bit mode, so the
# entry point is a physical address below 4 GiB.
test_elf_header() {
    local name="ELF header: 64-bit x86-64 executable, entry point = _start, below 4 GiB"
    local class machine type entry start
    class="$(elf_header_field Class)"
    machine="$(elf_header_field Machine)"
    type="$(elf_header_field Type)"
    entry="$(elf_header_field 'Entry point address')"
    start="$(symbol_addr _start)"
    if [ "$class" != "ELF64" ]; then fail "$name" "Class is '$class'"
    elif [ "$machine" != "Advanced Micro Devices X86-64" ]; then fail "$name" "Machine is '$machine'"
    elif [[ "$type" != EXEC* ]]; then fail "$name" "Type is '$type'"
    elif [ -z "$start" ]; then fail "$name" "no _start symbol"
    elif (( entry != start )); then fail "$name" "entry $entry != _start $start"
    elif (( entry < 0 || entry >= 0x100000000 )); then fail "$name" "entry $entry is not below 4 GiB"
    else pass "$name ($entry)"
    fi
}

# X.1: the bootstrap segments run before paging, at virtual = physical; the
# kernel segments are linked at physical + KERNEL_VIRT_BASE. Everything is
# loaded from 1 MiB and below 1 GiB, the end of the boot mapping.
test_load_segments() {
    local name="LOAD segments: bootstrap at virtual = physical, kernel at physical + 0xFFFFFFFF80000000, lowest at 1 MiB, all below 1 GiB, none writable+executable"
    local count=0 boot=0 kernel=0 low="" problems="" segs="" vaddr paddr memsz flags
    # Columns of `readelf -lW`: Type Offset VirtAddr PhysAddr FileSiz MemSiz Flg... Align
    while read -r vaddr paddr memsz flags; do
        count=$((count + 1))
        segs+=" $vaddr+$memsz($flags)"
        if (( vaddr == paddr )); then boot=$((boot + 1))
        elif (( vaddr == paddr + KERNEL_VIRT_BASE )); then kernel=$((kernel + 1))
        else problems+=" vaddr $vaddr is neither paddr $paddr nor paddr + $KERNEL_VIRT_BASE;"
        fi
        if (( paddr < 0 || paddr + memsz > BOOT_MAP_LIMIT )); then
            problems+=" $paddr+$memsz does not end below 1 GiB;"
        fi
        if [[ $flags == *W* && $flags == *E* ]]; then problems+=" $vaddr is W+E;"; fi
        if [ -z "$low" ] || (( paddr < low )); then low=$paddr; fi
    done < <("$READELF" -lW "$KERNEL_ELF" | awk '
        $1 == "LOAD" { f = ""; for (i = 7; i < NF; i++) f = f $i; print $3, $4, $6, f }')
    if (( count == 0 )); then fail "$name" "no LOAD segment"
    elif [ -n "$problems" ]; then fail "$name" "$problems"
    elif (( boot == 0 || kernel == 0 )); then
        fail "$name" "$boot bootstrap and $kernel kernel segments, expected at least one of each:$segs"
    elif (( low != KERNEL_LOAD_ADDR )); then fail "$name" "lowest physical address $low"
    else pass "$name ($count:$segs)"
    fi
}

# X.1: the boot page tables (the PML4, three PDPTs and a page directory for each
# GiB of the direct map, 3.2) and the boot stack are used before paging, so they
# lie in .boot.bss (NOBITS, virtual = physical, below 1 GiB). The section
# must lie inside a LOAD segment at virtual = physical: GRUB keeps the boot
# information and modules out of loaded segments only, so a section outside
# them could be overwritten by GRUB's data, or overwrite it. Each table is one
# 4 KiB page; the stack is 4 KiB with its top 16-byte aligned, and overlaps no
# table.
test_boot_bss_layout() {
    local name="Boot page tables and stack: in .boot.bss (NOBITS, below 1 GiB, inside a LOAD segment at virtual = physical); $((4 + DIRECT_MAP_GIB)) distinct 4 KiB-aligned tables; a 4 KiB stack, top 16-byte aligned, apart from the tables"
    local addr off size type sym a i bottom top problems="" distinct covered=no vaddr paddr memsz
    local -a tables=()
    read -r addr off size type <<< "$(section_info .boot.bss)"
    if [ -z "${addr:-}" ]; then fail "$name" "no .boot.bss section"; return; fi
    if [ "$type" != NOBITS ]; then fail "$name" ".boot.bss type is '$type'"; return; fi
    if (( addr < 0 || addr + size > BOOT_MAP_LIMIT )); then
        fail "$name" ".boot.bss at $addr+$size does not end below 1 GiB"; return
    fi
    while read -r vaddr paddr memsz; do
        if (( vaddr == paddr && addr >= vaddr && addr + size <= vaddr + memsz )); then covered=yes; fi
    done < <("$READELF" -lW "$KERNEL_ELF" | awk '$1 == "LOAD" { print $3, $4, $6 }')
    if [ "$covered" != yes ]; then
        fail "$name" ".boot.bss $addr+$size is not inside a LOAD segment at virtual = physical"; return
    fi
    for sym in boot_pml4 boot_pdpt_low boot_pdpt_high boot_pdpt_direct boot_pd; do
        a="$(symbol_addr "$sym")"
        if [ -z "$a" ]; then problems+=" no $sym;"; continue; fi
        tables+=("$a")
        if [ "$sym" = boot_pd ]; then    # the page directories are contiguous
            for (( i = 1; i < DIRECT_MAP_GIB; i++ )); do
                tables+=("$(printf '0x%x' $(( a + i * PAGE_SIZE )))")
            done
        fi
    done
    for a in "${tables[@]}"; do
        (( a % PAGE_SIZE == 0 )) || problems+=" table $a is not 4 KiB-aligned;"
        (( a >= addr && a + PAGE_SIZE <= addr + size )) || problems+=" table $a is outside .boot.bss;"
    done
    distinct=$(printf '%s\n' "${tables[@]}" | sort -u | wc -l)
    (( distinct == ${#tables[@]} )) || problems+=" two tables share an address;"
    bottom="$(symbol_addr boot_stack_bottom)"; top="$(symbol_addr boot_stack_top)"
    if [ -z "$bottom" ] || [ -z "$top" ]; then problems+=" no boot_stack_bottom/top;"
    else
        (( top - bottom == BOOT_STACK_SIZE )) || problems+=" boot stack size $((top - bottom));"
        (( top % 16 == 0 )) || problems+=" boot stack top $top is not 16-byte aligned;"
        (( bottom >= addr && top <= addr + size )) || problems+=" boot stack outside .boot.bss;"
        for a in "${tables[@]}"; do
            (( a + PAGE_SIZE <= bottom || a >= top )) || problems+=" table $a overlaps the boot stack;"
        done
    fi
    if [ -n "$problems" ]; then fail "$name" "$problems"
    else pass "$name (.boot.bss $addr+$size)"
    fi
}

# X.1: the kernel links libgcc again (ARCHITECTURE.md §12), and it must be the
# multilib built with -mno-red-zone: an interrupt would overwrite the red zone
# of a libgcc routine. The link map names every archive the link loaded.
test_libgcc_no_red_zone() {
    local name="Link: libgcc is the no-red-zone multilib"
    local want loaded
    want="$(realpath -m "$("$CXX" -m64 -mno-red-zone -print-libgcc-file-name)")"
    if [ ! -s "$KERNEL_MAP" ]; then fail "$name" "no link map $KERNEL_MAP"; return; fi
    loaded="$(sed -n 's/^LOAD \(.*libgcc\.a\)$/\1/p' "$KERNEL_MAP" | xargs -r -n1 realpath -m | xargs)"
    if [ -z "$loaded" ]; then fail "$name" "the link loaded no libgcc.a ($KERNEL_MAP)"
    elif [ "$loaded" != "$want" ]; then fail "$name" "the link loaded '$loaded', expected '$want'"
    else pass "$name ($loaded)"
    fi
}

test_multiboot2_header() {
    local name="Multiboot2 header: first 32 KiB, 8-byte aligned, magic, checksum, grub-file"
    local addr off size type
    read -r addr off size type <<< "$(section_info .multiboot2)"
    if [ -z "${off:-}" ]; then fail "$name" "no .multiboot2 section"; return; fi
    if (( off >= MB2_SEARCH_LIMIT || off % 8 != 0 )); then
        fail "$name" "file offset $off (needs < $MB2_SEARCH_LIMIT and 8-byte aligned)"; return
    fi
    local magic arch len cksum
    read -r magic arch len cksum <<< "$(od -An -tx4 -j "$((off))" -N 16 "$KERNEL_ELF")"
    if (( 0x$magic != MB2_HEADER_MAGIC )); then fail "$name" "magic 0x$magic"; return; fi
    if (( (0x$magic + 0x$arch + 0x$len + 0x$cksum) & 0xFFFFFFFF )); then
        fail "$name" "fields do not sum to 0 mod 2^32"; return
    fi
    if (( 0x$len != size )); then fail "$name" "header_length 0x$len != section size $size"; return; fi
    if ! "$GRUB_FILE" --is-x86-multiboot2 "$KERNEL_ELF"; then
        fail "$name" "grub-file rejects the kernel"; return
    fi
    pass "$name (offset $off, length $((0x$len)), arch $((0x$arch)))"
}

test_corrupt_header_rejected() {
    local name="Negative: grub-file rejects a copy with a zeroed checksum"
    local addr off size type copy="$TEST_DIR/corrupt-checksum.elf"
    read -r addr off size type <<< "$(section_info .multiboot2)"
    if [ -z "${off:-}" ]; then fail "$name" "no .multiboot2 section"; return; fi
    cp "$KERNEL_ELF" "$copy"
    printf '\x00\x00\x00\x00' | dd of="$copy" bs=1 seek="$((off + 12))" conv=notrunc status=none
    if "$GRUB_FILE" --is-x86-multiboot2 "$copy"; then
        fail "$name" "grub-file accepted the corrupted header"
    else
        pass "$name"
    fi
}

test_no_undefined_symbols() {
    local name="No undefined symbols"
    local undef
    undef="$("$NM" -u "$KERNEL_ELF")"
    if [ -n "$undef" ]; then fail "$name" "$(echo "$undef" | tr '\n' ' ')"; else pass "$name"; fi
}

test_grub_handoff() {
    local name="GRUB enters _start with EAX = Multiboot2 magic (QEMU + GDB)"
    local start expected log="$BOOT_DIR/handoff"
    start="$(symbol_addr _start)"
    if [ -z "$start" ]; then fail "$name" "no _start symbol"; return; fi
    expected="$(elf_bytes "$start" 6)"

    # The breakpoint condition skips any GRUB code that happens to run at the
    # same address before the kernel is loaded there.
    start_qemu_paused "$log"
    run_gdb "$log" \
        "hbreak *$start if \$eax == $MB2_BOOT_MAGIC" \
        'continue' \
        'printf "HANDOFF pc=0x%lx eax=0x%lx ebx=0x%lx\n", $pc, $eax, $ebx' \
        "$GDB_PRINT_CODE"
    local gdb_status=$?
    finish_qemu 0

    local pc eax ebx code
    pc="$(tagged_value "$log.gdb" HANDOFF pc)"
    eax="$(tagged_value "$log.gdb" HANDOFF eax)"
    ebx="$(tagged_value "$log.gdb" HANDOFF ebx)"
    code="$(grep -m1 '^CODE ' "$log.gdb")"
    code="${code#CODE }"
    if [ -z "$pc" ]; then
        fail "$name" "no handoff seen (GDB status $gdb_status; see $log.gdb, $log.qemu)"
    elif (( pc != start )); then fail "$name" "stopped at $pc, _start is $start"
    elif (( eax != MB2_BOOT_MAGIC )); then fail "$name" "EAX = $eax"
    elif (( ebx == 0 || ebx % 8 != 0 || ebx >= QEMU_RAM_MIB * 1024 * 1024 )); then
        fail "$name" "EBX = $ebx is not an 8-byte-aligned address in RAM"
    elif [ "$code" != "$expected" ]; then
        fail "$name" "bytes at _start are '$code', the kernel file has '$expected'"
    else
        pass "$name (pc=$pc eax=$eax ebx=$ebx, code matches the ELF: $code)"
    fi
}

# ---- ROADMAP 1.4a ------------------------------------------------------------

test_stack_layout() {
    local name="Kernel stack: 16 KiB inside .bss (NOBITS), top 16-byte aligned"
    local bottom top addr off size type
    bottom="$(symbol_addr kernel_stack_bottom)"
    top="$(symbol_addr kernel_stack_top)"
    read -r addr off size type <<< "$(section_info .bss)"
    if [ -z "$bottom" ] || [ -z "$top" ]; then fail "$name" "stack symbols missing"
    elif [ "${type:-}" != NOBITS ]; then fail "$name" ".bss type is '${type:-missing}'"
    elif (( top - bottom != KERNEL_STACK_SIZE )); then fail "$name" "size $((top - bottom))"
    elif (( top % 16 != 0 )); then fail "$name" "top $top is not 16-byte aligned"
    elif (( bottom < addr || top > addr + size )); then
        fail "$name" "stack $bottom-$top outside .bss $addr+$size"
    else
        pass "$name ($bottom-$top)"
    fi
}

test_boot_exit_status() {
    local name="Boot ends with QEMU exit status 33 through isa-debug-exit (magic accepted)"
    local log="$BOOT_DIR/exit-status" status
    timeout "$BOOT_TIMEOUT" "$QEMU" -cdrom "$ISO" -cpu "$TEST_CPU" -m "${QEMU_RAM_MIB}M" \
        -display none -no-reboot -no-shutdown -serial "file:$log.serial" \
        -device "$DEBUG_EXIT_DEVICE" < /dev/null > "$log.qemu" 2>&1
    status=$?
    if (( status == EXIT_STATUS_SUCCESS )); then pass "$name"
    elif (( status == 124 )); then fail "$name" "no exit within ${BOOT_TIMEOUT}s"
    else fail "$name" "QEMU exit status $status (see $log.qemu)"
    fi
}

# One boot, stopped at _start and then at kmain's first instruction, in the
# higher half. Reports three results: stack, GDT and segments, arguments and
# EFLAGS. x86-64 System V: the arguments are in RDI and RSI, and at a
# function's first instruction RSP + 8 is 16-byte aligned (the call pushed an
# 8-byte return address). RBP = 0 ends the frame-pointer chain (ROADMAP X.2).
test_kmain_entry_state() {
    local n_stack="kmain entry: RSP inside the kernel stack, 16-byte aligned at the call (RSP + 8); RBP = 0"
    local n_gdt="kmain entry: GDTR = boot_gdt; CS = 0x08, 64-bit (L = 1, D = 0); data segments = 0x10; base 0, limit 4 GiB"
    local n_args="kmain entry: RDI = GRUB's EAX and RSI = GRUB's EBX, zero-extended; EFLAGS IF = 0 and DF = 0"
    local start kmain bottom top gdt log="$BOOT_DIR/kmain-entry"
    start="$(symbol_addr _start)"; kmain="$(symbol_addr kmain)"
    bottom="$(symbol_addr kernel_stack_bottom)"; top="$(symbol_addr kernel_stack_top)"
    gdt="$(symbol_addr boot_gdt)"
    if [ -z "$start" ] || [ -z "$kmain" ] || [ -z "$bottom" ] || [ -z "$top" ] || [ -z "$gdt" ]; then
        local why="missing symbol (_start, kmain, kernel_stack_*, boot_gdt)"
        fail "$n_stack" "$why"; fail "$n_gdt" "$why"; fail "$n_args" "$why"; return
    fi

    start_qemu_paused "$log" -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$start if \$eax == $MB2_BOOT_MAGIC" \
        'continue' \
        'printf "START eax=0x%lx ebx=0x%lx\n", $eax, $ebx' \
        'delete' \
        "hbreak *$kmain" \
        'continue' \
        'printf "KMAIN pc=0x%lx rsp=0x%lx rbp=0x%lx rdi=0x%lx rsi=0x%lx eflags=0x%lx\n", $pc, $rsp, $rbp, $rdi, $rsi, $eflags' \
        'monitor info registers'
    local gdb_status=$?
    finish_qemu 0

    local s_eax s_ebx pc rsp rbp rdi rsi efl
    s_eax="$(tagged_value "$log.gdb" START eax)"; s_ebx="$(tagged_value "$log.gdb" START ebx)"
    pc="$(tagged_value "$log.gdb" KMAIN pc)"; rsp="$(tagged_value "$log.gdb" KMAIN rsp)"
    rbp="$(tagged_value "$log.gdb" KMAIN rbp)"; efl="$(tagged_value "$log.gdb" KMAIN eflags)"
    rdi="$(tagged_value "$log.gdb" KMAIN rdi)"; rsi="$(tagged_value "$log.gdb" KMAIN rsi)"
    if [ -z "$pc" ] || [ -z "$s_eax" ] || (( pc != kmain )); then
        local why="did not stop at kmain $kmain (GDB status $gdb_status; see $log.gdb, $log.qemu)"
        fail "$n_stack" "$why"; fail "$n_gdt" "$why"; fail "$n_args" "$why"; return
    fi

    # Stack. Both ends are higher-half addresses, negative in bash's 64-bit
    # arithmetic, so the signed comparisons keep their order.
    if (( rsp < bottom || rsp >= top )); then fail "$n_stack" "RSP $rsp outside $bottom-$top"
    elif (( (rsp + 8) & 15 )); then fail "$n_stack" "RSP + 8 = $(printf '0x%x' $((rsp + 8))) not 16-byte aligned"
    elif (( rbp != 0 )); then fail "$n_stack" "RBP = $rbp, expected 0"
    else pass "$n_stack (RSP=$rsp, $((top - rsp)) bytes used, RBP=$rbp)"
    fi

    # GDT and segments, from QEMU's register dump in 64-bit mode: "GDT= <base>
    # <limit>" and "CS =<selector> <base> <limit> <flags> ...", bases in 16
    # digits. CS flags: L (bit 21) = 1 and D (bit 22) = 0, as in test_long_mode_switch.
    local gdt_base gdt_limit problems="" seg line sel base limit flags want
    read -r gdt_base gdt_limit <<< "$(grep -m1 '^GDT=' "$log.gdb" | sed 's/^GDT=//')"
    if [ -z "${gdt_base:-}" ]; then problems+=" no GDT line in the register dump;"
    else
        (( 0x$gdt_base == gdt )) || problems+=" GDT base 0x$gdt_base != boot_gdt $gdt;"
        (( 0x$gdt_limit == GDT_LIMIT )) || problems+=" GDT limit 0x$gdt_limit;"
    fi
    for seg in CS DS ES FS GS SS; do
        line="$(grep -m1 -E "^$seg *=" "$log.gdb" | sed -E 's/^[A-Z]+ *=//')"
        sel="" base="" limit="" flags=""
        read -r sel base limit flags _ <<< "$line"
        if [ "$seg" = CS ]; then want=0008; else want=0010; fi
        if [ "$sel" != "$want" ] || [[ ! $base =~ ^0+$ ]] || [ "$limit" != ffffffff ]; then
            problems+=" $seg = '${sel:-?} ${base:-?} ${limit:-?}';"
        elif [ "$seg" = CS ] && { [[ ! $flags =~ ^[0-9a-f]{8}$ ]] || (( ((0x$flags >> 21) & 3) != 1 )); }; then
            problems+=" CS flags '$flags' (expected L = 1, D = 0);"
        fi
    done
    if [ -n "$problems" ]; then fail "$n_gdt" "$problems"
    else pass "$n_gdt (GDT=0x$gdt_base limit 0x$gdt_limit)"
    fi

    # Arguments, all 64 bits, and EFLAGS (IF = bit 9, DF = bit 10).
    if (( s_eax != MB2_BOOT_MAGIC || rdi != s_eax )); then
        fail "$n_args" "RDI $rdi, EAX at _start $s_eax"
    elif (( rsi != s_ebx )); then fail "$n_args" "RSI $rsi, EBX at _start $s_ebx"
    elif [ -z "$efl" ]; then fail "$n_args" "no EFLAGS"
    elif (( efl & 0x600 )); then fail "$n_args" "EFLAGS $efl has IF or DF set"
    else pass "$n_args (RDI=$rdi RSI=$rsi EFLAGS=$efl)"
    fi
}

test_bad_magic_fails() {
    local name="Wrong magic (EAX zeroed at _start through GDB): QEMU exit status 35"
    local start log="$BOOT_DIR/bad-magic"
    start="$(symbol_addr _start)"
    if [ -z "$start" ]; then fail "$name" "no _start symbol"; return; fi

    start_qemu_paused "$log" -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$start if \$eax == $MB2_BOOT_MAGIC" \
        'continue' \
        'set $rax = 0' \
        'printf "PATCHED eax=0x%lx\n", $eax' \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    local patched
    patched="$(tagged_value "$log.gdb" PATCHED eax)"
    if [ -z "$patched" ] || (( patched != 0 )); then
        fail "$name" "EAX was not zeroed (GDB status $gdb_status; see $log.gdb)"
    elif [ "$qemu_status" != "$EXIT_STATUS_FAILURE" ]; then
        fail "$name" "QEMU status '$qemu_status' (see $log.gdb, $log.qemu)"
    else
        pass "$name"
    fi
}

test_debug_exit_without_device() {
    local name="Without the device: qemu_debug_exit(0x10) returns into kmain, QEMU keeps running"
    local func log="$BOOT_DIR/no-device"
    func="$(function_addr valk::drivers::qemu_debug_exit)"
    if [ -z "$func" ]; then fail "$name" "no valk::drivers::qemu_debug_exit symbol"; return; fi

    # No -device isa-debug-exit, as in `make run`. At the function's first
    # instruction [RSP] is the 8-byte return address and DIL the code argument.
    start_qemu_paused "$log"
    run_gdb "$log" \
        "hbreak *$func" \
        'continue' \
        'printf "EXITCALL code=0x%x ret=0x%lx\n", $rdi & 0xff, *(unsigned long *)$rsp' \
        'set $ret = *(unsigned long *)$rsp' \
        'delete' \
        'hbreak *$ret' \
        'continue' \
        'printf "RETURNED pc=0x%lx\n", $pc' \
        'info symbol $pc'
    local gdb_status=$?
    finish_qemu 1

    local code ret pc where
    code="$(tagged_value "$log.gdb" EXITCALL code)"
    ret="$(tagged_value "$log.gdb" EXITCALL ret)"
    pc="$(tagged_value "$log.gdb" RETURNED pc)"
    where="$(grep -m1 ' in section ' "$log.gdb")"
    if [ -z "$code" ]; then
        fail "$name" "qemu_debug_exit was not called (GDB status $gdb_status; see $log.gdb)"
    elif (( code != DEBUG_EXIT_SUCCESS )); then fail "$name" "called with code $code"
    elif [ -z "$pc" ] || (( pc != ret )); then fail "$name" "did not return to $ret (see $log.gdb)"
    elif [[ "$where" != kmain* ]]; then fail "$name" "returned into '$where', not kmain"
    elif [ "$qemu_status" != running ]; then fail "$name" "QEMU exited with status $qemu_status"
    else pass "$name (returned to $ret: $where)"
    fi
}

# ---- ROADMAP 1.4b ------------------------------------------------------------

test_check_x86_64_objects() {
    local name="check-x86_64: an ELF64 x86-64 object for every kernel C++ source"
    local src obj count=0 problems="" class machine type
    for src in $CXX_SRCS; do
        obj="$CHECK64_DIR/$src.o"
        if [ ! -f "$obj" ]; then problems+=" $src: no object;"; continue; fi
        class="$(elf_header_field Class "$obj")"
        machine="$(elf_header_field Machine "$obj")"
        type="$(elf_header_field Type "$obj")"
        if [ "$class" != ELF64 ] || [ "$machine" != "Advanced Micro Devices X86-64" ] \
            || [[ "$type" != REL* ]]; then
            problems+=" $obj is '$class, $machine, $type';"
        fi
        count=$((count + 1))
    done
    if (( count == 0 )) && [ -z "$problems" ]; then fail "$name" "no kernel C++ sources"
    elif [ -n "$problems" ]; then fail "$name" "$problems"
    else pass "$name ($count objects in $CHECK64_DIR)"
    fi
}

test_check_x86_64_rejects_truncation() {
    local name="Negative: a pointer stored in a uint32_t compiles for i686, the x86_64 flags reject it"
    local log="$TEST_DIR/truncation"
    # The flag variables are unquoted on purpose: each holds a list of options.
    if ! "$CXX" $CHECK_I686_FLAGS -fsyntax-only "$TRUNCATION_FIXTURE" > "$log.i686" 2>&1; then
        fail "$name" "it does not compile with the i686 flags (see $log.i686)"
    elif "$CXX" $CHECK_X86_64_FLAGS -fsyntax-only "$TRUNCATION_FIXTURE" > "$log.x86_64" 2>&1; then
        fail "$name" "the x86_64 flags accept it"
    elif ! grep -q 'loses precision' "$log.x86_64"; then
        fail "$name" "rejected for another reason (see $log.x86_64)"
    else
        pass "$name (x86_64: $(grep -m1 -o 'cast from .* loses precision' "$log.x86_64"))"
    fi
}

# Stops when kmain calls qemu_debug_exit (after the CPUID check) and reads
# valk::core::cpu_long_mode, which must be the CPU model's expected value. Since
# X.2 kmain runs only under qemu64 (a CPU without long mode stops in the
# bootstrap): the value is 1, and the boot then ends with status 33.
test_long_mode_detection() {
    local expected=$CPU_LONG_MODE word=absent
    if (( expected )); then word=present; fi
    local name="Long mode $word (cpu_long_mode = $expected); boot ends with status 33"
    local func flag log="$BOOT_DIR/long-mode"
    func="$(function_addr valk::drivers::qemu_debug_exit)"
    flag="$(object_addr valk::core::cpu_long_mode)"
    if [ -z "$func" ] || [ -z "$flag" ]; then
        fail "$name" "missing symbol (qemu_debug_exit, cpu_long_mode)"; return
    fi

    start_qemu_paused "$log" -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$func" \
        'continue' \
        "printf \"LONGMODE value=0x%x\\n\", *(unsigned char *)$flag" \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    local value
    value="$(tagged_value "$log.gdb" LONGMODE value)"
    if [ -z "$value" ]; then
        fail "$name" "did not stop at qemu_debug_exit (GDB status $gdb_status; see $log.gdb, $log.qemu)"
    elif (( value != expected )); then fail "$name" "cpu_long_mode = $value"
    elif [ "$qemu_status" != "$EXIT_STATUS_SUCCESS" ]; then
        fail "$name" "QEMU status '$qemu_status' (see $log.gdb, $log.qemu)"
    else
        pass "$name (cpu_long_mode at $flag = $value)"
    fi
}

# ---- ROADMAP 1.5 -------------------------------------------------------------

# The C runtime memory functions are defined in the kernel, and their objects
# (the kernel's and check-x86_64's, both x86_64 since ROADMAP X.1) carry no
# relocation outside debug information. A call or jump
# to any global symbol needs one (GAS keeps relocations against global ELF
# symbols), so this also rules out GCC turning a loop back into a call to memset
# or memcpy.
test_runtime_memory_functions() {
    local name="Runtime: the kernel defines memcpy/memmove/memset/memcmp; mem.cpp refers to no symbol"
    local sym type obj relocs problems=""
    for sym in memcpy memmove memset memcmp; do
        type="$("$NM" "$KERNEL_ELF" | awk -v s="$sym" '$3 == s { print $2; exit }')"
        [ "$type" = T ] || problems+=" $sym is '${type:-missing}' in the kernel;"
    done
    # Kernel objects are next to the kernel: build/<source>.o.
    for obj in "${KERNEL_ELF%/*}/kernel/core/mem.cpp.o" "$CHECK64_DIR/kernel/core/mem.cpp.o"; do
        if [ ! -f "$obj" ]; then problems+=" $obj: missing;"; continue; fi
        relocs="$("$READELF" -rW "$obj" | grep -E '^Relocation section' \
                  | grep -vE "'\.rela?\.debug_" | cut -d"'" -f2 | xargs)"
        [ -z "$relocs" ] || problems+=" $obj has relocations in: $relocs;"
    done
    if [ -n "$problems" ]; then fail "$name" "$problems"; else pass "$name"; fi
}

# A normal boot: the serial log holds the banner and a line of every subsystem,
# in order, each ending in CR LF, without a panic; it ends with "initialization
# complete", and QEMU exits with status 33. The CPU line depends on the CPU
# model, the console's line on whether GRUB granted a framebuffer.
test_serial_boot_log() {
    local name="Serial log: banner, COM1 ready, console, magic ok, '$LOG_CPU_LINE', ${#LOG_SUBSYSTEMS[@]} subsystem lines in order, init complete as the last line (CR LF), status 33"
    local log="$BOOT_DIR/serial-log" problem last
    run_qemu "$log" -device "$DEBUG_EXIT_DEVICE"
    last="$(tail -n 1 "$log.serial" 2>/dev/null | tr -d '\r')"
    if (( qemu_status != EXIT_STATUS_SUCCESS )); then
        fail "$name" "QEMU exit status $qemu_status (see $log.qemu, $log.serial)"
    elif ! problem="$(check_boot_log "$log.serial" "${LOG_NORMAL_BOOT[@]}")"; then
        fail "$name" "$problem"
    elif ! [[ $last =~ ^${LOG_COMPLETE}$ ]]; then
        fail "$name" "the last line is '$last'"
    else
        pass "$name"
    fi
}

# No serial port on the machine (-serial none): nothing answers at COM1, so
# Uart16550::init() must return false, and the boot must still end with status
# 33: the log never stops the boot. GDB reads the UART's port base at the call
# and the bool returned in AL at the return address.
test_boot_without_serial() {
    local name="No serial port: Uart16550::init() at COM1 returns false, boot still ends with status 33"
    local func log="$BOOT_DIR/no-serial"
    func="$(function_addr valk::drivers::Uart16550::init)"
    if [ -z "$func" ]; then fail "$name" "no valk::drivers::Uart16550::init symbol"; return; fi

    # At the first instruction [RSP] is the 8-byte return address and RDI
    # `this`, whose first member is the port base (uint16_t).
    start_qemu_paused "$log" --no-serial -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$func" \
        'continue' \
        'printf "UARTINIT base=0x%x ret=0x%lx\n", *(unsigned short *)$rdi, *(unsigned long *)$rsp' \
        'set $ret = *(unsigned long *)$rsp' \
        'delete' \
        'hbreak *$ret' \
        'continue' \
        'printf "UARTRESULT al=0x%x\n", $eax & 0xff' \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    local base result
    base="$(tagged_value "$log.gdb" UARTINIT base)"
    result="$(tagged_value "$log.gdb" UARTRESULT al)"
    if [ -z "$base" ] || [ -z "$result" ]; then
        fail "$name" "did not see the init call and its return (GDB status $gdb_status; see $log.gdb)"
    elif (( base != COM1_PORT )); then fail "$name" "init() called for port $base"
    elif (( result != 0 )); then fail "$name" "init() returned $result without a UART"
    elif [ "$qemu_status" != "$EXIT_STATUS_SUCCESS" ]; then
        fail "$name" "QEMU status '$qemu_status' (see $log.gdb, $log.qemu)"
    else
        pass "$name (base $base, returned $result)"
    fi
}

# Wrong magic (EAX zeroed at _start through GDB): kmain calls panic(). The serial
# log ends with the panic report (2.4), and QEMU exits with status 35.
test_bad_magic_panics() {
    local name="Wrong magic: kmain calls panic(), the serial log ends with the panic report, status 35"
    local start panic log="$BOOT_DIR/bad-magic-panic" problem
    start="$(symbol_addr _start)"
    panic="$(function_addr valk::core::panic)"
    if [ -z "$start" ] || [ -z "$panic" ]; then
        fail "$name" "missing symbol (_start, valk::core::panic)"; return
    fi

    start_qemu_paused "$log" -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$start if \$eax == $MB2_BOOT_MAGIC" \
        'continue' \
        'set $rax = 0' \
        'delete' \
        "hbreak *$panic" \
        'continue' \
        'printf "PANICCALL ret=0x%lx\n", *(unsigned long *)$rsp' \
        'info symbol *(unsigned long *)$rsp' \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    local ret caller
    ret="$(tagged_value "$log.gdb" PANICCALL ret)"
    caller="$(grep -m1 ' in section ' "$log.gdb")"
    if [ -z "$ret" ]; then
        fail "$name" "panic() was not called (GDB status $gdb_status; see $log.gdb, $log.serial)"
    elif [[ "$caller" != kmain* ]]; then fail "$name" "panic() called from '$caller', not kmain"
    elif [ "$qemu_status" != "$EXIT_STATUS_FAILURE" ]; then
        fail "$name" "QEMU status '$qemu_status' (see $log.gdb, $log.qemu)"
    elif ! problem="$(check_serial_log "$log.serial" "$LOG_SERIAL_READY" "$LOG_MAGIC_WRONG" \
                      "$LOG_PANIC_MAGIC" "${LOG_PANIC_REPORT[@]}")"; then
        fail "$name" "$problem"
    else
        pass "$name (called from $caller)"
    fi
}

# Without the isa-debug-exit device, as in `make run`, panic() must halt: wrong
# magic, then GDB detaches and the machine runs on its own for 2 seconds. QEMU
# must still be running, and a second GDB session must find the CPU stopped
# right after a hlt instruction inside panic_with_registers(), where panic()
# ends (2.4), with interrupts disabled.
test_panic_halts_without_device() {
    local name="panic() without the device: the CPU halts inside panic() with IF = 0, QEMU keeps running"
    local start panic log="$BOOT_DIR/panic-halt"
    start="$(symbol_addr _start)"
    panic="$(function_addr valk::core::panic)"
    if [ -z "$start" ] || [ -z "$panic" ]; then
        fail "$name" "missing symbol (_start, valk::core::panic)"; return
    fi

    start_qemu_paused "$log"
    run_gdb "$log" \
        "hbreak *$start if \$eax == $MB2_BOOT_MAGIC" \
        'continue' \
        'set $rax = 0' \
        'delete' \
        "hbreak *$panic" \
        'continue' \
        'printf "PANICCALL ret=0x%lx\n", *(unsigned long *)$rsp' \
        'delete' \
        'detach'
    local gdb_status=$?
    sleep 2
    local alive=no
    if kill -0 "$qemu_pid" 2>/dev/null; then alive=yes; fi
    run_gdb "$log.after" \
        'printf "HALTED pc=0x%lx eflags=0x%lx prev=0x%x\n", $pc, $eflags, *(unsigned char *)($pc - 1)' \
        'info symbol $pc'
    finish_qemu 0

    local called pc efl prev where
    called="$(tagged_value "$log.gdb" PANICCALL ret)"
    pc="$(tagged_value "$log.after.gdb" HALTED pc)"
    efl="$(tagged_value "$log.after.gdb" HALTED eflags)"
    prev="$(tagged_value "$log.after.gdb" HALTED prev)"
    where="$(grep -m1 ' in section ' "$log.after.gdb")"
    if [ -z "$called" ]; then
        fail "$name" "panic() was not called (GDB status $gdb_status; see $log.gdb)"
    elif [ "$alive" != yes ]; then fail "$name" "QEMU exited (see $log.qemu)"
    elif [ -z "$pc" ]; then fail "$name" "second GDB session saw no state (see $log.after.gdb)"
    elif [[ "$where" != valk::core::panic* ]]; then fail "$name" "CPU at $pc: '$where'"
    elif (( prev != 0xf4 )); then fail "$name" "the byte before $pc is $prev, not hlt (0xf4)"
    elif (( efl & 0x200 )); then fail "$name" "EFLAGS $efl has IF set"
    else pass "$name (pc=$pc after hlt, EFLAGS=$efl)"
    fi
}

# ---- ROADMAP 1.6 -------------------------------------------------------------

# Drivers get mapped memory from core and never translate addresses
# (ARCHITECTURE.md §7): no driver source or header calls phys_to_virt() or
# includes memory/phys_map.hpp.
test_drivers_do_not_translate() {
    local name="Layering: no driver source or header calls phys_to_virt() or includes memory/phys_map.hpp"
    local files hits
    files="$(find drivers include/drivers -type f \( -name '*.cpp' -o -name '*.hpp' \) | sort)"
    if [ -z "$files" ]; then fail "$name" "no driver files found"; return; fi
    # $files is unquoted on purpose: one path per word.
    hits="$(grep -lE 'phys_to_virt *\(|memory/phys_map\.hpp' $files)"
    if [ -n "$hits" ]; then fail "$name" "$(echo "$hits" | xargs)"
    else pass "$name ($(echo "$files" | wc -l) files)"
    fi
}

# The next three need the console on VGA text (console_on_vga_text). They look at
# the screen where kmain calls boot::log_summary(), after the magic line: the
# banner is still on it, and the identity map, through which GDB reads the
# buffer, still exists.

# One normal boot, stopped there. Reports four results: the buffer address the
# driver got, the screen text, the colours and the hardware cursor. Also saves a
# screenshot, <log>.png, for review.
test_vga_boot_screen() {
    local n_addr="VGA address: TextDisplay::init gets phys_to_virt(0xB8000) = $VGA_BUFFER_VIRT, the virt address the vga: line logs"
    local n_text="VGA text: firmware text cleared; the rows hold exactly the serial log lines (banner, log up to the magic), the rest is blank"
    local n_attr="VGA colours: banner rules light cyan (0x0B), the name white (0x0F), the framebuffer warning yellow (0x0E), every other cell light grey on black (0x07)"
    local n_cursor="VGA hardware cursor: on, scan lines 14-15, at column 0 of the row after the last line"
    local -a head=("${LOG_BANNER[@]}" "$LOG_SERIAL_READY" "${LOG_VGA_HEAD[@]}")
    local init stop log="$BOOT_DIR/vga-screen"
    init="$(function_addr valk::drivers::vga::TextDisplay::init)"
    stop="$(function_addr valk::boot::log_summary)"
    if [ -z "$init" ] || [ -z "$stop" ]; then
        local why="missing symbol (TextDisplay::init, boot::log_summary)"
        fail "$n_addr" "$why"; fail "$n_text" "$why"; fail "$n_attr" "$why"; fail "$n_cursor" "$why"; return
    fi

    rm -f "$log.vga" "$log.png"
    set_vga_gdb_commands "$log.vga"
    # At TextDisplay::init's first instruction RDI is `this` and RSI the buffer
    # reference, passed as an address.
    start_qemu_paused "$log" -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$init" \
        'continue' \
        'printf "VGAINIT buffer=0x%lx\n", $rsi' \
        'delete' \
        "hbreak *$stop" \
        'continue' \
        "${vga_cmds[@]}" \
        "monitor screendump $PWD/$log.png -f png" \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    local buffer virt problem lines=${#head[@]} shot="no screenshot"
    [ -s "$log.png" ] && shot="screenshot $log.png"
    buffer="$(tagged_value "$log.gdb" VGAINIT buffer)"
    virt="$(tr -d '\r' < "$log.serial" 2>/dev/null | sed -n 's/^vga: .* virt \(0x[0-9A-F]*\)$/\1/p')"
    if [ -z "$buffer" ]; then
        fail "$n_addr" "TextDisplay::init was not called (GDB status $gdb_status; see $log.gdb)"
    elif (( buffer != VGA_BUFFER_VIRT )); then fail "$n_addr" "init got buffer $buffer"
    elif [ -z "$virt" ] || (( virt != buffer )); then
        fail "$n_addr" "the log says virt '$virt', init got $buffer"
    elif [ "$qemu_status" != "$EXIT_STATUS_SUCCESS" ]; then
        fail "$n_addr" "QEMU status '$qemu_status' (see $log.gdb, $log.qemu)"
    else
        pass "$n_addr (buffer $buffer)"
    fi

    if ! problem="$(check_boot_log "$log.serial" "${LOG_NORMAL_BOOT[@]}")"; then
        fail "$n_text" "serial: $problem"
    elif ! problem="$(check_vga_rows "$log.vga" 0 "${head[@]}")"; then
        fail "$n_text" "$problem"
    elif ! problem="$(check_vga_matches_serial "$log.vga" "$log.serial" "$lines")"; then
        fail "$n_text" "$problem"
    else
        pass "$n_text ($lines rows; $shot)"
    fi

    if ! problem="$(check_vga_attrs "$log.vga" "$ATTR_GRAY" \
                    "0:0:77:$ATTR_RULE" "1:2:12:$ATTR_NAME" "3:0:77:$ATTR_RULE" \
                    "$(warn_row_spec "$log.vga" 6)")"; then
        fail "$n_attr" "$problem"
    else
        pass "$n_attr"
    fi

    if ! problem="$(check_vga_cursor "$log.gdb" "$lines" 0)"; then
        fail "$n_cursor" "$problem"
    else
        pass "$n_cursor (row $lines; CRTC start, end, location high, low: $(crtc_values "$log.gdb"))"
    fi
}

# Scrolling on the real text buffer: right after the display is initialized,
# GDB moves the cursor to the last row (through `this` at the first
# TextDisplay::write). Every log line is then written on row 24 and scrolls up:
# at the stop the lines are on the rows just above row 24 with their colours,
# the rows above them and row 24 are blank, and the cursor stays on row 24.
test_vga_scrolling() {
    local -a head=("${LOG_BANNER[@]}" "$LOG_SERIAL_READY" "${LOG_VGA_HEAD[@]}")
    local lines=${#head[@]}
    local top=$((VGA_ROWS - 1 - lines))
    local name="VGA scrolling: cursor set to row 24 after init; the $lines lines scroll up to rows $top-$((VGA_ROWS - 2)) with their colours, the other rows blank, cursor on row 24"
    local init write stop log="$BOOT_DIR/vga-scroll"
    init="$(function_addr valk::drivers::vga::TextDisplay::init)"
    write="$(function_addr valk::drivers::vga::TextDisplay::write)"
    stop="$(function_addr valk::boot::log_summary)"
    if [ -z "$init" ] || [ -z "$write" ] || [ -z "$stop" ]; then
        fail "$name" "missing symbol (TextDisplay::init, TextDisplay::write, boot::log_summary)"; return
    fi

    rm -f "$log.vga"
    set_vga_gdb_commands "$log.vga"
    start_qemu_paused "$log" -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$init" \
        'continue' \
        'delete' \
        "hbreak *$write" \
        'continue' \
        'set $vga = (valk::drivers::vga::TextDisplay *) $rdi' \
        "set var \$vga->m_grid.m_row = $((VGA_ROWS - 1))" \
        'printf "ROWSET row=0x%x\n", $vga->m_grid.m_row' \
        'delete' \
        "hbreak *$stop" \
        'continue' \
        "${vga_cmds[@]}" \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    local row problem
    row="$(tagged_value "$log.gdb" ROWSET row)"
    if [ -z "$row" ] || (( row != VGA_ROWS - 1 )); then
        fail "$name" "the cursor row was not set (GDB status $gdb_status; see $log.gdb)"
    elif [ "$qemu_status" != "$EXIT_STATUS_SUCCESS" ]; then
        fail "$name" "QEMU status '$qemu_status' (see $log.gdb, $log.qemu)"
    elif ! problem="$(check_vga_rows "$log.vga" "$top" "${head[@]}")"; then
        fail "$name" "$problem"
    elif ! problem="$(check_vga_attrs "$log.vga" "$ATTR_GRAY" "$top:0:77:$ATTR_RULE" \
                      "$((top + 1)):2:12:$ATTR_NAME" "$((top + 3)):0:77:$ATTR_RULE" \
                      "$(warn_row_spec "$log.vga" $((top + 6)))")"; then
        fail "$name" "$problem"
    elif ! problem="$(check_vga_cursor "$log.gdb" $((VGA_ROWS - 1)) 0)"; then
        fail "$name" "$problem"
    else
        pass "$name"
    fi
}

# No serial port on the machine (-serial none): the screen still shows the
# banner and the log, with the line that says serial is missing.
test_vga_without_serial() {
    local name="No serial port: the VGA screen shows the banner, 'serial: no UART at COM1' and the log; status 33"
    local stop log="$BOOT_DIR/vga-no-serial" problem
    stop="$(function_addr valk::boot::log_summary)"
    if [ -z "$stop" ]; then fail "$name" "no valk::boot::log_summary symbol"; return; fi

    rm -f "$log.vga"
    set_vga_gdb_commands "$log.vga"
    start_qemu_paused "$log" --no-serial -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$stop" \
        'continue' \
        "${vga_cmds[@]}" \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    if [ ! -s "$log.vga" ]; then
        fail "$name" "no VGA dump (GDB status $gdb_status; see $log.gdb, $log.qemu)"
    elif [ "$qemu_status" != "$EXIT_STATUS_SUCCESS" ]; then
        fail "$name" "QEMU status '$qemu_status' (see $log.gdb, $log.qemu)"
    elif ! problem="$(check_vga_rows "$log.vga" 0 "${LOG_BANNER[@]}" "$LOG_SERIAL_MISSING" \
                      "${LOG_VGA_HEAD[@]}")"; then
        fail "$name" "$problem"
    else
        pass "$name"
    fi
}

# Wrong magic (EAX zeroed at _start through GDB): kmain checks the magic before
# it touches the display. Of two breakpoints, on TextDisplay::init and on
# panic(), panic() must be hit first, and the screen must show none of the
# kernel's lines (the firmware's text stays).
test_bad_magic_before_vga() {
    local name="Wrong magic: panic() runs before the VGA display is initialized; no kernel line on screen; status 35"
    local start init panic exit_fn log="$BOOT_DIR/vga-bad-magic"
    start="$(symbol_addr _start)"
    init="$(function_addr valk::drivers::vga::TextDisplay::init)"
    panic="$(function_addr valk::core::panic)"
    exit_fn="$(function_addr valk::drivers::qemu_debug_exit)"
    if [ -z "$start" ] || [ -z "$init" ] || [ -z "$panic" ] || [ -z "$exit_fn" ]; then
        fail "$name" "missing symbol (_start, TextDisplay::init, panic, qemu_debug_exit)"; return
    fi

    rm -f "$log.vga"
    set_vga_gdb_commands "$log.vga"
    start_qemu_paused "$log" -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$start if \$eax == $MB2_BOOT_MAGIC" \
        'continue' \
        'set $rax = 0' \
        'delete' \
        "hbreak *$init" \
        "hbreak *$panic" \
        'continue' \
        'printf "FIRSTSTOP pc=0x%lx\n", $pc' \
        'delete' \
        "hbreak *$exit_fn" \
        'continue' \
        "${vga_cmds[@]}" \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    local first kernel_rows=""
    first="$(tagged_value "$log.gdb" FIRSTSTOP pc)"
    if [ -s "$log.vga" ]; then
        kernel_rows="$(vga_text_rows "$log.vga" | grep -nE \
            "^($LOG_BANNER_RULE|$LOG_SERIAL_READY|$LOG_MAGIC_WRONG|$LOG_PANIC_MAGIC)\$" | xargs)"
    fi
    if [ -z "$first" ]; then
        fail "$name" "no breakpoint was hit (GDB status $gdb_status; see $log.gdb)"
    elif (( first == init )); then fail "$name" "TextDisplay::init ran before panic()"
    elif (( first != panic )); then fail "$name" "first stop at $first, panic() is $panic"
    elif [ "$qemu_status" != "$EXIT_STATUS_FAILURE" ]; then
        fail "$name" "QEMU status '$qemu_status' (see $log.gdb, $log.qemu)"
    elif [ ! -s "$log.vga" ]; then fail "$name" "no VGA dump (see $log.gdb)"
    elif [ -n "$kernel_rows" ]; then fail "$name" "kernel lines on screen: $kernel_rows"
    else
        pass "$name"
    fi
}

# ---- ROADMAP 1.7 -------------------------------------------------------------

# The ISO holds what the build produced: xorriso extracts /boot/valkryie.elf and
# /boot/grub/grub.cfg, which must be byte-identical to the kernel and to
# boot/grub.cfg (`make iso` copies them into the image).
test_iso_contents() {
    local name="ISO: /boot/valkryie.elf and /boot/grub/grub.cfg byte-identical to $KERNEL_ELF and $GRUB_CFG"
    local dir="$TEST_DIR/iso-extract"
    rm -rf "$dir"
    mkdir -p "$dir"
    if ! "$XORRISO" -osirrox on -indev "$ISO" \
            -extract /boot/valkryie.elf "$dir/valkryie.elf" \
            -extract /boot/grub/grub.cfg "$dir/grub.cfg" > "$dir/xorriso.log" 2>&1; then
        fail "$name" "xorriso could not extract them (see $dir/xorriso.log)"
    elif ! cmp -s "$dir/valkryie.elf" "$KERNEL_ELF"; then
        fail "$name" "the ISO's kernel differs from $KERNEL_ELF"
    elif ! cmp -s "$dir/grub.cfg" "$GRUB_CFG"; then
        fail "$name" "the ISO's grub.cfg differs from $GRUB_CFG"
    else
        pass "$name (ISO $(stat -c %s "$ISO") bytes)"
    fi
}

# `make run`'s configuration: the ISO booted with the Makefile's QEMU_FLAGS
# (serial on stdio, -no-reboot -no-shutdown, no debug-exit device), plus the CPU
# model, -display none and a QMP socket that only observes. stdout must carry
# the boot log, which goes on to the shell's greeting (under a CPU without long
# mode: exactly the bootstrap's error), QEMU must write nothing to stderr, and a
# second after that line the VM must still be running. Checking that the QEMU process is
# alive is not enough: under -no-reboot -no-shutdown a triple fault stops the VM
# (QMP status "shutdown") and QEMU keeps running (found by a planted triple
# fault in ROADMAP 1.7), so the test asks QMP for the run state.
test_make_run_config() {
    local -a expected=("${LOG_NORMAL_BOOT[@]}")
    local check=check_serial_log
    if (( CPU_LONG_MODE )); then expected+=("$LOG_SHELL_READY"); check=check_boot_log; fi
    local name="make run configuration (QEMU_FLAGS, -display none): the boot log on stdio, nothing on stderr, VM still running (QMP) 1 s after '${expected[-1]}'"
    local log="$BOOT_DIR/make-run" i alive=no vm_status="" err_bytes problem
    rm -f "$log.serial" "$log.qemu"
    # $QEMU_FLAGS is unquoted on purpose: it holds a list of options. This test
    # uses no GDB, so the QMP server takes the GDB port.
    "$QEMU" -cdrom "$ISO" -cpu "$TEST_CPU" $QEMU_FLAGS -display none \
        -qmp "tcp:127.0.0.1:$GDB_PORT,server=on,wait=off" \
        < /dev/null > "$log.serial" 2> "$log.qemu" &
    qemu_pid=$!
    # Waits for the last line of the expected boot log of the CPU model.
    for (( i = 0; i < BOOT_TIMEOUT * 10; i++ )); do
        grep -qE "^${expected[-1]}" "$log.serial" 2>/dev/null && break
        kill -0 "$qemu_pid" 2>/dev/null || break
        sleep 0.1
    done
    sleep 1
    if kill -0 "$qemu_pid" 2>/dev/null; then
        alive=yes
        vm_status="$(qmp_query_status "$GDB_PORT")"
    fi
    # Measured before the test stops QEMU, which then reports the signal on stderr.
    err_bytes=$(stat -c %s "$log.qemu")
    finish_qemu 0

    if [ "$alive" != yes ]; then
        fail "$name" "QEMU ended with status $qemu_status (see $log.serial, $log.qemu)"
    elif [ "$vm_status" != running ]; then
        fail "$name" "QMP reports VM status '${vm_status:-no answer}', expected 'running' (a triple fault reads 'shutdown')"
    elif ! problem="$("$check" "$log.serial" "${expected[@]}")"; then
        fail "$name" "$problem"
    elif (( err_bytes > 0 )); then
        fail "$name" "QEMU wrote to stderr: $(head -c "$err_bytes" "$log.qemu" | head -c 200 | tr '\n' ' ')"
    else
        pass "$name"
    fi
}

# ---- ROADMAP X.1 -------------------------------------------------------------

# Value of register <reg> in a QEMU `info registers` dump in <gdb log>, as
# 0x-prefixed hex ("CR0=80000011" gives 0x80000011); empty if missing.
dump_reg() {
    grep -m1 -o "$2=[0-9a-f]*" "$1" | sed 's/.*=/0x/'
}

# qemu64: one boot, stopped at _start (GRUB's EAX and EBX) and then at
# long_mode_entry, the first 64-bit instruction. Reports three results: the CPU
# state, the boot mapping, and the registers that carry the Multiboot2 values.
test_long_mode_switch() {
    local n_cpu="Long-mode switch: at long_mode_entry CR0.PE and PG, CR4.PAE, EFER.LME and LMA set, CR3 = boot_pml4, CS = 0x08 in 64-bit mode (L = 1, D = 0)"
    local n_map="Boot mapping: exactly the 0-1 GiB identity, the 0-4 GiB direct map at 0xFFFF800000000000 and the 0xFFFFFFFF80000000-0xFFFFFFFFC0000000 alias, writable (info mem); the bytes at kmain's link address equal the ELF"
    local n_regs="Handoff: at long_mode_entry EDI = GRUB's EAX (Multiboot2 magic) and ESI = GRUB's EBX (boot info)"
    local start entry pml4 kmain expected log="$BOOT_DIR/long-mode-switch"
    start="$(symbol_addr _start)"; entry="$(symbol_addr long_mode_entry)"
    pml4="$(symbol_addr boot_pml4)"; kmain="$(symbol_addr kmain)"
    if [ -z "$start" ] || [ -z "$entry" ] || [ -z "$pml4" ] || [ -z "$kmain" ]; then
        local why="missing symbol (_start, long_mode_entry, boot_pml4, kmain)"
        fail "$n_cpu" "$why"; fail "$n_map" "$why"; fail "$n_regs" "$why"; return
    fi
    expected="$(elf_bytes "$kmain" 16)"

    start_qemu_paused "$log"
    run_gdb "$log" \
        "hbreak *$start if \$eax == $MB2_BOOT_MAGIC" \
        'continue' \
        'printf "START eax=0x%lx ebx=0x%lx\n", $eax, $ebx' \
        'delete' \
        "hbreak *$entry" \
        'continue' \
        'printf "ENTRY pc=0x%lx rdi=0x%lx rsi=0x%lx\n", $pc, $rdi, $rsi' \
        "$(gdb_print_bytes ALIAS "$kmain" 16)" \
        'monitor info registers' \
        'monitor info mem'
    local gdb_status=$?
    finish_qemu 0

    local s_eax s_ebx pc rdi rsi
    s_eax="$(tagged_value "$log.gdb" START eax)"; s_ebx="$(tagged_value "$log.gdb" START ebx)"
    pc="$(tagged_value "$log.gdb" ENTRY pc)"
    rdi="$(tagged_value "$log.gdb" ENTRY rdi)"; rsi="$(tagged_value "$log.gdb" ENTRY rsi)"
    if [ -z "$s_eax" ] || [ -z "$pc" ] || (( pc != entry )); then
        local why="did not stop at _start and then at long_mode_entry $entry (GDB status $gdb_status; see $log.gdb, $log.qemu)"
        fail "$n_cpu" "$why"; fail "$n_map" "$why"; fail "$n_regs" "$why"; return
    fi

    # CPU state: CR0.PE (bit 0) and PG (31), CR4.PAE (5), EFER.LME (8) and LMA (10).
    local cr0 cr3 cr4 efer cs problems=""
    cr0="$(dump_reg "$log.gdb" CR0)"; cr3="$(dump_reg "$log.gdb" CR3)"
    cr4="$(dump_reg "$log.gdb" CR4)"; efer="$(dump_reg "$log.gdb" EFER)"
    cs="$(grep -m1 -E '^CS *=' "$log.gdb")"
    if [ -z "$cr0" ] || [ -z "$cr3" ] || [ -z "$cr4" ] || [ -z "$efer" ]; then
        problems+=" no CR0, CR3, CR4 or EFER in the register dump;"
    else
        (( (cr0 & 0x80000001) == 0x80000001 )) || problems+=" CR0 $cr0 lacks PE or PG;"
        (( cr4 & 0x20 )) || problems+=" CR4 $cr4 lacks PAE;"
        (( (efer & 0x500) == 0x500 )) || problems+=" EFER $efer lacks LME or LMA;"
        (( cr3 == pml4 )) || problems+=" CR3 $cr3 != boot_pml4 $pml4;"
    fi
    # CS: "CS =<selector> <base> <limit> <flags> ...", where <flags> holds the
    # descriptor's attribute bits at their positions in its high dword. L (bit
    # 21) must be 1 and D (bit 22) 0: Intel SDM Vol. 3A, 3.4.5, "if L-bit is
    # set, then D-bit must be cleared". QEMU runs code from a descriptor with
    # both set and still reports CS64 (found by a planted bug in ROADMAP X.1).
    local cs_sel cs_flags
    read -r cs_sel _ _ cs_flags _ <<< "${cs#CS =}"
    if [ "$cs_sel" != 0008 ] || [[ $cs != *" CS64 "* ]] || [[ ! $cs_flags =~ ^[0-9a-f]{8}$ ]] \
        || (( ((0x$cs_flags >> 21) & 3) != 1 )); then
        problems+=" CS is '$cs' (expected selector 0008, CS64, L = 1, D = 0);"
    fi
    if [ -n "$problems" ]; then fail "$n_cpu" "$problems"
    else pass "$n_cpu (CR0=$cr0 CR4=$cr4 EFER=$efer CR3=$cr3 CS flags=$cs_flags)"
    fi

    # Mapping: `info mem` lines are "<start>-<end> <size> <flags>".
    local ranges alias
    local want_ranges="0000000000000000-0000000040000000:-rw ffff800000000000-ffff800100000000:-rw ffffffff80000000-ffffffffc0000000:-rw"
    ranges="$(grep -E '^[0-9a-f]{16}-[0-9a-f]{16} ' "$log.gdb" | awk '{ print $1 ":" $3 }' | xargs)"
    alias="$(grep -m1 '^ALIAS ' "$log.gdb")"; alias="${alias#ALIAS }"
    if [ "$ranges" != "$want_ranges" ]; then fail "$n_map" "info mem: '$ranges', expected '$want_ranges'"
    elif [ -z "$expected" ] || [ "$alias" != "$expected" ]; then
        fail "$n_map" "at kmain $kmain the CPU reads '$alias', the ELF has '$expected'"
    else
        pass "$n_map (kmain $kmain: $alias)"
    fi

    # Multiboot2 values, in the registers that become kmain's arguments in X.2.
    if (( s_eax != MB2_BOOT_MAGIC )); then fail "$n_regs" "EAX at _start = $s_eax"
    elif (( (rdi & 0xffffffff) != s_eax )); then fail "$n_regs" "RDI = $rdi, EAX at _start = $s_eax"
    elif (( (rsi & 0xffffffff) != s_ebx )); then fail "$n_regs" "RSI = $rsi, EBX at _start = $s_ebx"
    else pass "$n_regs (EDI=$s_eax ESI=$s_ebx)"
    fi
}

# qemu32 with the device: GDB stops at no_long_mode_exit, the instruction that
# writes the failure code, after the error is on serial and VGA. Reports two
# results: the serial log and exit status, and the screen and paging state.
test_no_long_mode() {
    local n_serial="No long mode: the serial log is exactly '$LOG_NO_LONG_MODE' (CR LF); QEMU exit status 35"
    local n_vga="No long mode: VGA row 0 shows the error in light red (0x0C), the rest of the screen is blank; paging never enabled (CR0.PG = 0, EFER.LME = 0)"
    local exit_at log="$BOOT_DIR/no-long-mode" problem
    exit_at="$(symbol_addr no_long_mode_exit)"
    if [ -z "$exit_at" ]; then
        fail "$n_serial" "no no_long_mode_exit symbol"; fail "$n_vga" "no no_long_mode_exit symbol"; return
    fi

    rm -f "$log.vga"
    set_vga_gdb_commands "$log.vga"
    start_qemu_paused "$log" -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$exit_at" \
        'continue' \
        "${vga_cmds[@]}" \
        'monitor info registers' \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    if [ "$qemu_status" != "$EXIT_STATUS_FAILURE" ]; then
        fail "$n_serial" "QEMU status '$qemu_status' (GDB status $gdb_status; see $log.gdb, $log.qemu)"
    elif ! problem="$(check_serial_log "$log.serial" "$LOG_NO_LONG_MODE")"; then
        fail "$n_serial" "$problem"
    else
        pass "$n_serial"
    fi

    local cr0 efer len=${#LOG_NO_LONG_MODE}
    cr0="$(dump_reg "$log.gdb" CR0)"; efer="$(dump_reg "$log.gdb" EFER)"
    if [ ! -s "$log.vga" ]; then fail "$n_vga" "no VGA dump (GDB status $gdb_status; see $log.gdb)"
    elif ! problem="$(check_vga_rows "$log.vga" 0 "$LOG_NO_LONG_MODE")"; then fail "$n_vga" "$problem"
    elif ! problem="$(check_vga_attrs "$log.vga" "$ATTR_GRAY" "0:0:$((len - 1)):$ATTR_ERROR")"; then
        fail "$n_vga" "$problem"
    elif [ -z "$cr0" ] || [ -z "$efer" ]; then fail "$n_vga" "no CR0 or EFER in the register dump"
    elif (( cr0 & 0x80000000 )); then fail "$n_vga" "CR0 $cr0 has PG set"
    elif (( efer & 0x100 )); then fail "$n_vga" "EFER $efer has LME set"
    else pass "$n_vga (CR0=$cr0 EFER=$efer)"
    fi
}

# qemu32 with the device but no serial port: the bootstrap's bounded wait for
# the transmitter must not hang, and the error must still reach the screen.
test_no_long_mode_without_serial() {
    local name="No long mode, no serial port: VGA row 0 shows the error; QEMU exit status 35"
    local exit_at log="$BOOT_DIR/no-long-mode-no-serial" problem
    exit_at="$(symbol_addr no_long_mode_exit)"
    if [ -z "$exit_at" ]; then fail "$name" "no no_long_mode_exit symbol"; return; fi

    rm -f "$log.vga"
    set_vga_gdb_commands "$log.vga"
    start_qemu_paused "$log" --no-serial -device "$DEBUG_EXIT_DEVICE"
    run_gdb "$log" \
        "hbreak *$exit_at" \
        'continue' \
        "${vga_cmds[@]}" \
        'delete' \
        'continue'
    local gdb_status=$?
    finish_qemu 10

    if [ ! -s "$log.vga" ]; then fail "$name" "no VGA dump (GDB status $gdb_status; see $log.gdb, $log.qemu)"
    elif [ "$qemu_status" != "$EXIT_STATUS_FAILURE" ]; then
        fail "$name" "QEMU status '$qemu_status' (see $log.gdb, $log.qemu)"
    elif ! problem="$(check_vga_rows "$log.vga" 0 "$LOG_NO_LONG_MODE")"; then fail "$name" "$problem"
    else pass "$name"
    fi
}

# qemu32 without the device, as in `make run`: once the CPU reaches
# no_long_mode_halt, GDB detaches and the machine runs on its own for 2 seconds.
# QEMU must still be running, and a second GDB session must find the CPU right
# after a hlt in no_long_mode_halt with interrupts disabled and paging off.
test_no_long_mode_halts_without_device() {
    local name="No long mode without the device: CPU halted after hlt in no_long_mode_halt, IF = 0, CR0.PG = 0; QEMU keeps running"
    local halt log="$BOOT_DIR/no-long-mode-halt"
    halt="$(symbol_addr no_long_mode_halt)"
    if [ -z "$halt" ]; then fail "$name" "no no_long_mode_halt symbol"; return; fi

    start_qemu_paused "$log"
    run_gdb "$log" \
        "hbreak *$halt" \
        'continue' \
        'printf "REACHED pc=0x%lx\n", $pc' \
        'delete' \
        'detach'
    local gdb_status=$?
    sleep 2
    local alive=no
    if kill -0 "$qemu_pid" 2>/dev/null; then alive=yes; fi
    run_gdb "$log.after" \
        'printf "HALTED pc=0x%lx eflags=0x%lx prev=0x%x\n", $pc, $eflags, *(unsigned char *)($pc - 1)' \
        'info symbol $pc' \
        'monitor info registers'
    finish_qemu 0

    local reached pc efl prev where cr0
    reached="$(tagged_value "$log.gdb" REACHED pc)"
    pc="$(tagged_value "$log.after.gdb" HALTED pc)"; efl="$(tagged_value "$log.after.gdb" HALTED eflags)"
    prev="$(tagged_value "$log.after.gdb" HALTED prev)"; cr0="$(dump_reg "$log.after.gdb" CR0)"
    where="$(grep -m1 ' in section ' "$log.after.gdb")"
    if [ -z "$reached" ]; then fail "$name" "no_long_mode_halt not reached (GDB status $gdb_status; see $log.gdb)"
    elif [ "$alive" != yes ]; then fail "$name" "QEMU exited (see $log.qemu)"
    elif [ -z "$pc" ]; then fail "$name" "second GDB session saw no state (see $log.after.gdb)"
    elif [[ "$where" != no_long_mode_halt* ]]; then fail "$name" "CPU at $pc: '$where'"
    elif (( prev != 0xf4 )); then fail "$name" "the byte before $pc is $prev, not hlt (0xf4)"
    elif (( efl & 0x200 )); then fail "$name" "EFLAGS $efl has IF set"
    elif [ -z "$cr0" ] || (( cr0 & 0x80000000 )); then fail "$name" "CR0 '$cr0': PG set or missing"
    else pass "$name (pc=$pc after hlt, EFLAGS=$efl, CR0=$cr0)"
    fi
}

# The tests that need kmain (ROADMAP 1.4a-1.6), with the number of results each
# reports and what it checks. Under qemu32 the kernel stops in the bootstrap,
# before kmain (X.1), so they cannot apply there; they are not counted as passed.
report_kmain_tests_not_applicable() {
    local fn n what
    while IFS='|' read -r fn n what; do
        not_applicable "$fn" "$n" "$what; without long mode the kernel stops before kmain"
    done <<'EOF'
test_boot_exit_status|1|status 33 is written by kmain through qemu_debug_exit()
test_kmain_entry_state|3|stack, GDT and segments, arguments and EFLAGS at kmain's first instruction
test_bad_magic_fails|1|a wrong magic is rejected by kmain (status 35)
test_debug_exit_without_device|1|qemu_debug_exit(), called by kmain, returns without the device
test_long_mode_detection|1|cpu_long_mode is recorded by kmain
test_serial_boot_log|1|the boot log on serial is written by kmain
test_boot_without_serial|1|Uart16550::init() without a UART is called by kmain
test_bad_magic_panics|1|kmain calls panic() on a wrong magic
test_panic_halts_without_device|1|panic(), reached from kmain, halts without the device
test_vga_boot_screen|4|VGA address, text, colours and cursor are set up by kmain
test_vga_scrolling|1|scrolling of kmain's log on the VGA display
test_vga_without_serial|1|kmain's log on VGA without a serial port
test_bad_magic_before_vga|1|kmain checks the magic before it touches the display
EOF
}

# The 1.6 tests of the VGA text screen, when the console is on the framebuffer
# (ROADMAP 3.4): the kernel never initializes the VGA text display then.
report_vga_tests_not_applicable() {
    local why="GRUB granted a framebuffer, so the console is not on VGA text"
    not_applicable test_vga_boot_screen 4 "$why"
    not_applicable test_vga_scrolling 1 "$why"
    not_applicable test_vga_without_serial 1 "$why"
}

# ---- Run ---------------------------------------------------------------------

check_cpu_models
mkdir -p "$TEST_DIR"
echo "VALKRYIE boot tests: $KERNEL_ELF, $ISO; CPU models: $TEST_CPUS"

# Tests that only inspect files: once.
# 1.3
test_elf_header
test_load_segments
test_multiboot2_header
test_corrupt_header_rejected
test_no_undefined_symbols
# 1.4a
test_stack_layout
# 1.4b
test_check_x86_64_objects
test_check_x86_64_rejects_truncation
# 1.5
test_runtime_memory_functions
# 1.6
test_drivers_do_not_translate
# 1.7
test_iso_contents
# X.1
test_boot_bss_layout
test_libgcc_no_red_zone

# Boot tests: once per CPU model.
for cpu in $TEST_CPUS; do
    set_cpu_model "$cpu"
    echo "---- CPU model $TEST_CPU: expects the boot log to end with '${LOG_NORMAL_BOOT[-1]}'"
    # 1.3
    test_grub_handoff
    if (( CPU_LONG_MODE )); then
        # X.1
        test_long_mode_switch
        # 1.4a, ported to x86-64 in X.2
        test_boot_exit_status
        test_kmain_entry_state
        test_bad_magic_fails
        test_debug_exit_without_device
        # 1.4b
        test_long_mode_detection
        # 1.5
        test_serial_boot_log
        test_boot_without_serial
        test_bad_magic_panics
        test_panic_halts_without_device
        # 1.6; which console the kernel chose is in test_serial_boot_log's log
        if console_on_vga_text; then
            test_vga_boot_screen
            test_vga_scrolling
            test_vga_without_serial
        else
            report_vga_tests_not_applicable
        fi
        test_bad_magic_before_vga
    else
        # X.1
        test_no_long_mode
        test_no_long_mode_without_serial
        test_no_long_mode_halts_without_device
    fi
    # 1.7
    test_make_run_config
    if (( ! CPU_LONG_MODE )); then
        report_kmain_tests_not_applicable
    fi
done
RESULT_TAG=""

echo "$tests_run tests, $failures failed; not run: $not_applicable_count not applicable (CPU models: $TEST_CPUS)"
(( failures == 0 ))
