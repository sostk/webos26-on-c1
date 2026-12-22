#!/bin/sh
# Create the persistent-layer image for the webOS 26 chroot (run on the PC, then copy to the USB stick):
#   sh mkpersist.sh [size-MB] [out]        default 512 MB -> webos26-persist.ext4
# Use on the TV with: W26_PERSIST=/tmp/usb/sda/sda1/webos26-probe/webos26-persist.ext4 sh drm-test.sh ...
SIZE=${1:-512}; OUT=${2:-webos26-persist.ext4}
truncate -s ${SIZE}M "$OUT" && mkfs.ext4 -q -F -L w26persist -O ^has_journal,^metadata_csum,^64bit -m 0 "$OUT" && echo "created $OUT ($SIZE MB, ext4, no journal)"
