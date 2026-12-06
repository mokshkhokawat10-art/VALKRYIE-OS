#!/usr/bin/env bash
# VALKRYIE OS — headless boot tests, run by `make test`.
#
# Each test_* function checks one property of the built kernel and reports
# PASS or FAIL. All tests run even when one fails; the exit status is 1 if any
# failed. The Makefile passes tools and paths through the environment.
#
# Tests by ROADMAP task:
#   1.3  ELF layout, Multiboot2 header placement and checksum, a corrupted
#        header is rejected, no undefined symbols, GRUB enters _start with the
#        Multiboot2 magic in EAX (checked through QEMU's GDB stub).

set -u -o pipefail

: "${KERNEL_ELF:?set by the Makefile}" "${ISO:?set by the Makefile}" "${TEST_DIR:?set by the Makefile}"
: "${QEMU:=qemu-system-x86_64}" "${GDB:=gdb}" "${READELF:=readelf}" "${NM:=nm}"
: "${GRUB_FILE:=grub-file}"
: "${GDB_PORT:=1235}"        # `make debug` uses 1234
: "${BOOT_TIMEOUT:=60}"      # seconds for one QEMU boot (TCG: SeaBIOS + GRUB)

readonly MB2_HEADER_MAGIC=0xE85250D6   # in the kernel image
readonly MB2_BOOT_MAGIC=0x36D76289     # in EAX at the handoff
readonly MB2_SEARCH_LIMIT=32768        # GRUB scans the first 32 KiB of the file
readonly KERNEL_LOAD_ADDR=0x100000
readonly QEMU_RAM_MIB=256

failures=0
tests_run=0

pass() { tests_run=$((tests_run + 1)); printf 'PASS  %s\n' "$1"; }
fail() {
    tests_run=$((tests_run + 1)); failures=$((failures + 1))
    printf 'FAIL  %s\n      %s\n' "$1" "$2"
}

# Symbol address from nm as 0x-prefixed hex; empty if the symbol is missing.
symbol_addr() {
    "$NM" "$KERNEL_ELF" | awk -v s="$1" '$3 == s { print "0x" $1; exit }'
}

# "<file offset> <size>" of a section, both 0x-prefixed hex; empty if missing.
section_offset_size() {
    "$READELF" -SW "$KERNEL_ELF" | awk -v s="$1" '
        /^ *\[ *[0-9]+\]/ {
            sub(/^ *\[ *[0-9]+\] */, "")
            if ($1 == s) { print "0x" $4, "0x" $5; exit }
        }'
}

# Value of a field in `readelf -h`, e.g. "Class".
elf_header_field() {
    "$READELF" -hW "$KERNEL_ELF" | awk -F: -v f="$1" '
        { key = $1; sub(/^ +/, "", key) }
        key == f { val = $2; for (i = 3; i <= NF; i++) val = val ":" $i
                   sub(/^ +/, "", val); print val; exit }'
}

# ---- ROADMAP 1.3 -------------------------------------------------------------

test_elf_header() {
    local name="ELF header: 32-bit i386 executable, entry point = _start"
    local class machine type entry start
    class="$(elf_header_field Class)"
    machine="$(elf_header_field Machine)"
    type="$(elf_header_field Type)"
    entry="$(elf_header_field 'Entry point address')"
    start="$(symbol_addr _start)"
    if [ "$class" != "ELF32" ]; then fail "$name" "Class is '$class'"
    elif [ "$machine" != "Intel 80386" ]; then fail "$name" "Machine is '$machine'"
    elif [[ "$type" != EXEC* ]]; then fail "$name" "Type is '$type'"
    elif [ -z "$start" ]; then fail "$name" "no _start symbol"
    elif (( entry != start )); then fail "$name" "entry $entry != _start $start"
    else pass "$name ($entry)"
    fi
}

test_load_segments() {
    local name="LOAD segments: virtual = physical, first at 1 MiB, none writable+executable"
    local count=0 low="" problems="" segs="" vaddr paddr memsz flags
    # Columns of `readelf -lW`: Type Offset VirtAddr PhysAddr FileSiz MemSiz Flg... Align
    while read -r vaddr paddr memsz flags; do
        count=$((count + 1))
        segs+=" $vaddr+$memsz($flags)"
        if (( vaddr != paddr )); then problems+=" vaddr $vaddr != paddr $paddr;"; fi
        if [[ $flags == *W* && $flags == *E* ]]; then problems+=" $vaddr is W+E;"; fi
        if [ -z "$low" ] || (( vaddr < low )); then low=$vaddr; fi
    done < <("$READELF" -lW "$KERNEL_ELF" | awk '
        $1 == "LOAD" { f = ""; for (i = 7; i < NF; i++) f = f $i; print $3, $4, $6, f }')
    if (( count == 0 )); then fail "$name" "no LOAD segment"
    elif [ -n "$problems" ]; then fail "$name" "$problems"
    elif (( low != KERNEL_LOAD_ADDR )); then fail "$name" "lowest segment at $low"
    else pass "$name ($count:$segs)"
    fi
}

test_multiboot2_header() {
    local name="Multiboot2 header: first 32 KiB, 8-byte aligned, magic, checksum, grub-file"
    local off size
    read -r off size <<< "$(section_offset_size .multiboot2)"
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
    local off size copy="$TEST_DIR/corrupt-checksum.elf"
    read -r off size <<< "$(section_offset_size .multiboot2)"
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
    local start log="$TEST_DIR/handoff"
    start="$(symbol_addr _start)"
    if [ -z "$start" ]; then fail "$name" "no _start symbol"; return; fi

    "$QEMU" -cdrom "$ISO" -m "${QEMU_RAM_MIB}M" -display none -no-reboot -no-shutdown \
        -serial "file:$log.serial" -gdb "tcp:127.0.0.1:$GDB_PORT" -S \
        < /dev/null > "$log.qemu" 2>&1 &
    local qemu_pid=$!

    # qemu-system-x86_64 reports the 64-bit register set in every CPU mode, so
    # GDB uses i386:x86-64; $eax and $ebx are the low halves of rax and rbx.
    # The breakpoint condition skips any GRUB code that happens to run at the
    # same address before the kernel is loaded there.
    timeout "$BOOT_TIMEOUT" "$GDB" -nx -batch \
        -ex 'set architecture i386:x86-64' \
        -ex 'set tcp connect-timeout 20' \
        -ex "target remote 127.0.0.1:$GDB_PORT" \
        -ex "hbreak *$start if \$eax == $MB2_BOOT_MAGIC" \
        -ex 'continue' \
        -ex 'printf "HANDOFF pc=%#lx eax=%#lx ebx=%#lx\n", $pc, $eax, $ebx' \
        -ex 'printf "CODE %02x %02x\n", *(unsigned char *)$pc, *(unsigned char *)($pc + 1)' \
        < /dev/null > "$log.gdb" 2>&1
    local gdb_status=$?
    kill "$qemu_pid" 2>/dev/null
    wait "$qemu_pid" 2>/dev/null

    local line code pc eax ebx
    line="$(grep -m1 '^HANDOFF ' "$log.gdb")"
    code="$(grep -m1 '^CODE ' "$log.gdb")"
    if [ -z "$line" ]; then
        if (( gdb_status == 124 )); then
            fail "$name" "no handoff within ${BOOT_TIMEOUT}s (see $log.gdb, $log.qemu)"
        else
            fail "$name" "GDB exited with $gdb_status (see $log.gdb, $log.qemu)"
        fi
        return
    fi
    pc="$(sed -n 's/.*pc=\(0x[0-9a-f]*\).*/\1/p' <<< "$line")"
    eax="$(sed -n 's/.*eax=\(0x[0-9a-f]*\).*/\1/p' <<< "$line")"
    ebx="$(sed -n 's/.*ebx=\(0x[0-9a-f]*\).*/\1/p' <<< "$line")"
    if (( pc != start )); then fail "$name" "stopped at $pc, _start is $start"
    elif (( eax != MB2_BOOT_MAGIC )); then fail "$name" "EAX = $eax"
    elif (( ebx == 0 || ebx % 8 != 0 || ebx >= QEMU_RAM_MIB * 1024 * 1024 )); then
        fail "$name" "EBX = $ebx is not an 8-byte-aligned address in RAM"
    elif [ "$code" != "CODE fa f4" ]; then
        fail "$name" "bytes at _start are '${code#CODE }', expected 'fa f4' (cli; hlt)"
    else
        pass "$name (pc=$pc eax=$eax ebx=$ebx, code ${code#CODE })"
    fi
}

# ---- Run ---------------------------------------------------------------------

mkdir -p "$TEST_DIR"
echo "VALKRYIE boot tests: $KERNEL_ELF, $ISO"

test_elf_header
test_load_segments
test_multiboot2_header
test_corrupt_header_rejected
test_no_undefined_symbols
test_grub_handoff

echo "$tests_run tests, $failures failed"
(( failures == 0 ))
