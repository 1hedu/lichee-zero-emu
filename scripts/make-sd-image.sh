#!/bin/bash
# Build a 16MB SD card image with one bootable FAT16 partition for use
# as -drive if=sd,file=... backing on the lichee-zero machine.
set -euo pipefail

IMG="${1:-/mnt/c/Users/darek/licheeEmu/docs/sd.img}"
TOTAL_MIB="${TOTAL_MIB:-1024}"      # default 1 GiB so post-FAT region exists
FAT_MIB="${FAT_MIB:-128}"           # FAT16 partition size
PART="$(mktemp)"
trap 'rm -f "$PART"' EXIT

# Build the FAT partition image first.
dd if=/dev/zero of="$PART" bs=1M count="$FAT_MIB" status=none
mkfs.fat -F 16 -n LICHEE "$PART" > /dev/null

# Sparse full SD image, then drop the partition into it at sector 2048.
dd if=/dev/zero of="$IMG" bs=1M count=0 seek="$TOTAL_MIB" status=none
dd if="$PART" of="$IMG" bs=1M seek=1 conv=notrunc status=none

python3 - "$IMG" "$FAT_MIB" <<'PYEOF'
import struct, sys
img_path  = sys.argv[1]
fat_mib   = int(sys.argv[2])
fat_secs  = fat_mib * 1024 * 1024 // 512
img = open(img_path, "r+b")
img.seek(0x1BE)
img.write(struct.pack("<B3sB3sII", 0x80, b"\x00\x02\x03", 0x06,
                      b"\xff\xff\xff", 2048, fat_secs))
img.seek(0x1FE)
img.write(b"\x55\xaa")
img.close()
print(f"wrote MBR (FAT16, start LBA 2048, {fat_secs} sectors) to {img_path}")
PYEOF

ls -la "$IMG"
echo "--- MBR partition entry @ 0x1B0 ---"
xxd -s 0x1B0 -l 80 "$IMG"
