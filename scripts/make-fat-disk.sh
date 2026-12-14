#!/usr/bin/env bash
# The FAT32 development disk (ROADMAP 9.4, docs/ARCHITECTURE.md §8), made by
# `make fat-disk`: a 128 MiB raw image for QEMU's primary IDE master with an
# MBR and three partitions. The two FAT32 volumes are formatted and filled by
# mtools (mformat, mmd, mcopy), the FAT implementation the kernel's is checked
# against; mtools is already needed by grub-mkrescue (`make check-toolchain`).
#
#   sector 0          MBR: text header, disk signature "VFAT", 0x55 0xAA
#   sectors 1, 2047   text markers in the gap before partition 1
#   entry 1  0x0C     sectors   2048-165887 (80 MiB): FAT32 "VALKFAT32",
#                     1 KiB clusters, 81269 of them; test files (below)
#   entry 2  0x0C     sectors 165888-235519 (34 MiB): FAT32 "VALKFULL",
#                     512-byte clusters; FILLER.BIN leaves exactly 64 clusters
#                     free, and three files have broken chains on purpose
#   entry 3  0x83     sectors 235520-243711 (4 MiB): text markers in its first
#                     and last sector; no FAT32 operation may touch it
#   entry 4           empty
#   sector 243712     a marker outside every partition; the last sector, 262143,
#                     another
#
# Like `make disk` and `make part-disk`: created only when the image does not
# exist, written under a temporary name and moved into place with mv -n, never
# overwritten, kept by `make clean`, ignored by Git (/disks/).
#
# Usage: scripts/make-fat-disk.sh <image>

set -euo pipefail

image=${1:?usage: make-fat-disk.sh <image>}
if [ -e "$image" ]; then
    echo "fat-disk: $image exists; left as it is"
    exit 0
fi
for tool in mformat mmd mcopy mshowfat od truncate dd seq; do
    command -v "$tool" >/dev/null || { echo "fat-disk: $tool is missing (mtools, coreutils)" >&2; exit 1; }
done

readonly SECTORS=262144
readonly P1_START=2048 P1_COUNT=163840
readonly P2_START=165888 P2_COUNT=69632
readonly P3_START=235520 P3_COUNT=8192
readonly TAIL_SECTOR=$((P3_START + P3_COUNT))
readonly FREE_LEFT=64  # clusters FILLER.BIN leaves free on partition 2

mkdir -p "$(dirname "$image")"
tmp="$image.tmp.$$"
work=$(mktemp -d)
trap 'rm -rf "$work" "$tmp"' EXIT
export MTOOLS_SKIP_CHECK=1

# ---- Raw bytes ------------------------------------------------------------------------

put() { dd of="$tmp" bs=1 seek="$1" conv=notrunc status=none; }
bytes() {
    local out=""
    for value in "$@"; do out+=$(printf '\\x%02x' "$value"); done
    printf '%b' "$out"
}
le32() { bytes $(($1 & 255)) $((($1 >> 8) & 255)) $((($1 >> 16) & 255)) $((($1 >> 24) & 255)); }
# An MBR entry: offset, status, type, first sector, sector count.
mbr_entry() {
    { bytes "$2" 0xfe 0xff 0xff "$3" 0xfe 0xff 0xff; le32 "$4"; le32 "$5"; } | put "$1"
}
marker() { printf '%s\n' "$2" | put $(($1 * 512)); }

truncate -s $((SECTORS * 512)) "$tmp"
printf 'VALKRYIE-FAT-DISK v1: FAT32 development disk (ROADMAP 9.4), %s sectors of 512 bytes, made by make fat-disk. MBR: 1 0x0C %s-%s FAT32 VALKFAT32 (test files), 2 0x0C %s-%s FAT32 VALKFULL (nearly full, broken chains), 3 0x83 %s-%s (markers, never written), 4 empty. No boot code: boot from the CD.\n' \
    "$SECTORS" "$P1_START" $((P1_START + P1_COUNT - 1)) "$P2_START" $((P2_START + P2_COUNT - 1)) \
    "$P3_START" $((P3_START + P3_COUNT - 1)) | put 0
printf 'VFAT' | put 440
mbr_entry 446 0x00 0x0c "$P1_START" "$P1_COUNT"
mbr_entry 462 0x00 0x0c "$P2_START" "$P2_COUNT"
mbr_entry 478 0x00 0x83 "$P3_START" "$P3_COUNT"
bytes 0x55 0xaa | put 510
marker 1 'VALKRYIE-FAT-DISK GAP: sector 1, between the MBR and partition 1; never written'
marker 2047 'VALKRYIE-FAT-DISK GAP: sector 2047, the last before partition 1; never written'
marker "$P3_START" "VALKRYIE-FAT-DISK p3 FIRST: entry 3, type 0x83, sectors $P3_START-$((TAIL_SECTOR - 1)); never written"
marker $((TAIL_SECTOR - 1)) "VALKRYIE-FAT-DISK p3 LAST: sector $((TAIL_SECTOR - 1))"
marker "$TAIL_SECTOR" "VALKRYIE-FAT-DISK TAIL: sector $TAIL_SECTOR, outside every partition; never written"
marker $((SECTORS - 1)) "VALKRYIE-FAT-DISK-END: the last sector, $((SECTORS - 1)) of $SECTORS"

# ---- The two FAT32 volumes ---------------------------------------------------------------

p1="$tmp@@$((P1_START * 512))"
p2="$tmp@@$((P2_START * 512))"
mformat -i "$p1" -F -c 2 -T "$P1_COUNT" -H "$P1_START" -h 16 -s 63 -v VALKFAT32 -N 56414c31 ::
mformat -i "$p2" -F -c 1 -T "$P2_COUNT" -H "$P2_START" -h 16 -s 63 -v VALKFULL -N 56414c32 ::

# Partition 1: names short and long, nested directories, a file of 31 clusters,
# an empty file, a directory of 40 entries that spans several clusters.
printf 'VALKRYIE OS FAT32 development disk (ROADMAP 9.4).\nThis file was written by mtools when the image was made.\n' > "$work/README.TXT"
printf 'hello from mtools\n' > "$work/hello.txt"
printf 'A file with a long name: 26 characters, spaces included.\n' > "$work/long.txt"
printf 'three directories down\n' > "$work/path.txt"
seq -f 'VALKRYIE FAT32 line %05g' 1 1200 > "$work/LINES.TXT"
: > "$work/EMPTY.DAT"
mcopy -i "$p1" "$work/README.TXT" ::/README.TXT
mcopy -i "$p1" "$work/hello.txt" ::/hello.txt
mcopy -i "$p1" "$work/long.txt" "::/Long File Name Example.txt"
mcopy -i "$p1" "$work/LINES.TXT" ::/LINES.TXT
mcopy -i "$p1" "$work/EMPTY.DAT" ::/EMPTY.DAT
mmd -i "$p1" ::/docs ::/docs/nested ::/docs/nested/deep ::/many
mcopy -i "$p1" "$work/path.txt" ::/docs/nested/deep/path.txt
for n in $(seq -w 1 40); do
    printf 'file %s\n' "$n" > "$work/f$n"
    mcopy -i "$p1" "$work/f$n" "::/many/file$n.txt"
done

# Partition 2: the BPB fields needed to patch its FAT by hand.
p2_offset=$((P2_START * 512))
u16() { od -An -tu2 -j $(($1)) -N2 "$tmp" | tr -d ' '; }
u32() { od -An -tu4 -j $(($1)) -N4 "$tmp" | tr -d ' '; }
reserved=$(u16 $((p2_offset + 14)))
fats=$(od -An -tu1 -j $((p2_offset + 16)) -N1 "$tmp" | tr -d ' ')
fat_sectors=$(u32 $((p2_offset + 36)))
total=$(u32 $((p2_offset + 32)))
clusters=$((total - reserved - fats * fat_sectors))  # 1 sector per cluster

# Free clusters: FAT entries 2 to clusters + 1 that are 0.
free_clusters() {
    od -An -tu4 -v -j $((p2_offset + reserved * 512)) -N $(((clusters + 2) * 4)) "$tmp" |
        tr -s ' ' '\n' | awk 'NF { if (n >= 2 && $1 == 0) free++; n++ } END { print free + 0 }'
}
# Sets cluster $1's entry to $2 in every FAT copy.
set_fat() {
    for ((copy = 0; copy < fats; copy++)); do
        le32 "$2" | put $((p2_offset + (reserved + copy * fat_sectors) * 512 + $1 * 4))
    done
}
first_cluster() { mshowfat -i "$p2" "::/$1" | sed -n 's/.*<\([0-9]*\).*/\1/p'; }

printf 'VALKFULL: nearly full on purpose (ROADMAP 9.4 demonstration). FILLER.BIN leaves %s clusters free; LOOP.BIN, BADLINK.BIN and BADCLUS.BIN have broken cluster chains.\n' "$FREE_LEFT" > "$work/README2.TXT"
head -c 2048 /dev/zero | tr '\0' 'L' > "$work/LOOP.BIN"
head -c 1024 /dev/zero | tr '\0' 'B' > "$work/BADLINK.BIN"
head -c 1536 /dev/zero | tr '\0' 'C' > "$work/BADCLUS.BIN"
mcopy -i "$p2" "$work/README2.TXT" ::/README.TXT
mcopy -i "$p2" "$work/LOOP.BIN" ::/LOOP.BIN
mcopy -i "$p2" "$work/BADLINK.BIN" ::/BADLINK.BIN
mcopy -i "$p2" "$work/BADCLUS.BIN" ::/BADCLUS.BIN
free=$(free_clusters)
filler=$((free - FREE_LEFT))
head -c $((filler * 512)) /dev/zero | tr '\0' 'F' > "$work/FILLER.BIN"
mcopy -i "$p2" "$work/FILLER.BIN" ::/FILLER.BIN
left=$(free_clusters)
[ "$left" -eq "$FREE_LEFT" ] || { echo "fat-disk: $left clusters free on partition 2, expected $FREE_LEFT" >&2; exit 1; }

# The broken chains: LOOP.BIN's second cluster points back to its first (a
# loop), BADLINK.BIN's first to a reserved value, BADCLUS.BIN's second is
# marked bad.
loop=$(first_cluster LOOP.BIN)
badlink=$(first_cluster BADLINK.BIN)
badclus=$(first_cluster BADCLUS.BIN)
set_fat $((loop + 1)) "$loop"
set_fat "$badlink" $((0x0FFFFFF0))
set_fat $((badclus + 1)) $((0x0FFFFFF7))

mv -n "$tmp" "$image"
echo "fat-disk: $image created, 128 MiB ($SECTORS sectors of 512 bytes), MBR with 3 entries"
echo "fat-disk: p1 VALKFAT32: test files; p2 VALKFULL: $clusters clusters, $FREE_LEFT free;" \
     "LOOP.BIN from cluster $loop, BADLINK.BIN from $badlink, BADCLUS.BIN from $badclus"
