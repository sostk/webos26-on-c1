#!/bin/bash
# Swap the kernel-4.4-capable glibc into a copy of the webOS 26 rootfs and repack it for the C1.
# Original extracted rootfs is left untouched (copy is made with hardlinks, glibc files replaced).
set -euo pipefail
G=$(cd "$(dirname "$0")" && pwd)/install
ORIG=/home/sostk/Desktop/firmware/webos26-o22/rootfs
WORK=/home/sostk/Desktop/firmware/webos26-o22/rootfs-k44
OUT=/home/sostk/Desktop/firmware/usb-probe/webos26-rootfs-k44.sqfs

[ -f "$G/lib/libc.so.6" ] || { echo "run build.sh first"; exit 1; }
rm -rf "$WORK"; cp -al "$ORIG" "$WORK"

n=0
# Replace every runtime glibc object that LG's image ships, at every path it ships it (lib/ and usr/lib/ may both hold copies).
while IFS= read -r f; do
  rel=${f#$G/}; name=$(basename "$f")
  while IFS= read -r dst; do
    rm -f "$dst"; cp -a "$f" "$dst"; echo "replaced ${dst#$WORK}"; n=$((n+1))
  done < <(find "$WORK/lib" "$WORK/usr/lib" -maxdepth 1 -name "$name" ! -type l 2>/dev/null)
done < <(find "$G/usr/lib" "$G/lib" -maxdepth 1 -type f \( -name 'ld-linux*.so*' -o -name 'lib*.so.[0-9]*' \) 2>/dev/null)
# gconv modules
if [ -d "$G/usr/lib/gconv" ]; then
  for f in "$G"/usr/lib/gconv/*.so; do d="$WORK/usr/lib/gconv/$(basename "$f")"; [ -e "$d" ] && { rm -f "$d"; cp -a "$f" "$d"; n=$((n+1)); }; done
fi
echo "files replaced: $n"

rm -f "$OUT"
mksquashfs "$WORK" "$OUT" -comp lzo -b 131072 -all-root -no-xattrs -noappend -quiet -processors "$(nproc)"
(cd "$(dirname "$OUT")" && sha256sum "$(basename "$OUT")" > "$(basename "$OUT").sha256")
ls -la "$OUT"
