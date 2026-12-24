#!/bin/bash
# Does a kernel keep its hands off the flash? Boots <Image> in QEMU with a memory card and compares the card before and after.
#   tools/kexec/qemu-flash.sh <Image (kdriver off, PCI + SDHCI_PCI + VIRTIO_BLK on)> <flash-test (static arm64)>
set -euo pipefail
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; mkdir -p "$W/r/dev" "$W/r/m" "$W/r/sys" "$W/r/sbin" "$W/c"; cp "$2" "$W/r/sbin/init"
O=^orphan_file,^metadata_csum_seed,^metadata_csum; mkfs.ext4 -q -O $O -d "$W/r" "$W/root.img" 16M; echo hello > "$W/c/f"; mkfs.ext4 -q -O $O -d "$W/c" "$W/card.img" 64M
printf 'okay' | dd of="$W/card.img" bs=1M seek=1 conv=notrunc status=none; cp "$W/card.img" "$W/before.img"
timeout 90 qemu-system-aarch64 -M virt,gic-version=2 -cpu cortex-a53 -smp 2 -m 512 -nographic -no-reboot -kernel "$1" -append "root=/dev/vda rootfstype=ext4 rw console=ttyAMA0 loglevel=5 panic=2" \
  -drive file="$W/root.img",format=raw,if=none,id=a -device virtio-blk-device,drive=a -device sdhci-pci -drive file="$W/card.img",format=raw,if=none,id=c -device sd-card,drive=c </dev/null 2>&1 | tr -d '\r' | sed -n '/^######## read/,/^######## end/p'
n=$( (cmp -l "$W/before.img" "$W/card.img" || true) | wc -l); [ "$n" = 0 ] && echo "RESULT: card unchanged" || echo "RESULT: card CHANGED ($n bytes)"
