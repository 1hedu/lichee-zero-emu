#!/bin/bash
# Build a 16MB SD card image with one bootable FAT16 partition for use
# as -drive if=sd,file=... backing on the lichee-zero machine.
set -euo pipefail

IMG="${1:-/mnt/c/Users/darek/licheeEmu/docs/sd.img}"
PART="$(mktemp)"
trap 'rm -f "$PART"' EXIT

dd if=/dev/zero of="$PART" bs=1M count=15 status=none
mkfs.fat -F 16 -n LICHEE "$PART" > /dev/null

dd if=/dev/zero of="$IMG" bs=1M count=16 status=none
dd if="$PART" of="$IMG" bs=1M seek=1 conv=notrunc status=none

python3 - "$IMG" <<'PYEOF'
import struct, sys
img = open(sys.argv[1], "r+b")
# MBR partition entry @ 0x1BE: bootable=80, CHS start (placeholder), type=06 FAT16,
# CHS end (placeholder), LBA start=2048, sector count=30720 (15 MiB).
img.seek(0x1BE)
img.write(struct.pack("<B3sB3sII", 0x80, b"\x00\x02\x03", 0x06, b"\xff\xff\xff", 2048, 30720))
# Boot signature
img.seek(0x1FE)
img.write(b"\x55\xaa")
img.close()
print(f"wrote MBR + partition table to {sys.argv[1]}")
PYEOF

ls -la "$IMG"
echo "--- MBR partition entry @ 0x1B0 ---"
xxd -s 0x1B0 -l 80 "$IMG"
