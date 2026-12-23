#!/bin/bash
# Builds everything that goes on the USB stick from LG's own firmware downloads. No LG files are in this repo: supply them yourself.
#   ./make-firmware.sh <webOS 26 zip> [C1 zip]
#     webOS 26: ReNEW26@22_O22_43.22.27.zip (LG C2, "webOS Re:New")
#     C1:       C1_03.53.45.zip (stock webOS 6); only needed for bin/esplayer (streaming video)
# Output in usb-probe/: webos26-rootfs-k44.sqfs, webos26-{otncabi,appackage}-lzo.sqfs, bin/. About 15 GB free space needed.
# Needs (Ubuntu): git curl unzip patch squashfs-tools cmake g++ liblzo2-dev libssl-dev zlib1g-dev
#                 gcc-arm-linux-gnueabi g++-arm-linux-gnueabi bison gawk gettext texinfo
# Finished steps are kept and skipped next time; delete webos26-o22/, c1-o20n/, tools/glibc/install or the .sqfs files to redo them.
set -euo pipefail
W26ZIP=$(readlink -f "${1:?usage: $0 <webOS 26 zip> [C1 zip]}"); C1ZIP=${2:+$(readlink -f "$2")}
cd "$(dirname "$(readlink -f "$0")")"; TOP=$PWD
W26SUM=54e2c573d1dc4b97ccb421f4aaf998fde746b513273e84cc15e6b22c32caf3f3
C1SUM=48f40bcf67dbd4fcf2d15963c62ffe0d627b18618015e79a054a55c394259398
GLIBCSUM=f77bd47cf8170c57365ae7bf86696c118adb3b120d3259c64c502d3dc1e2d926
EPKREV=ea8ef80472030cebe7bcbe116a120b3eb3979cdb
step() { echo; echo "== $*"; }
die() { echo "ERROR: $*" >&2; exit 1; }
for t in git curl unzip patch unsquashfs mksquashfs cmake arm-linux-gnueabi-gcc bison gawk msgfmt makeinfo; do command -v $t >/dev/null || die "missing tool: $t (see the package list at the top of this script)"; done
check() { # other versions are untested: the shims match these two builds
  [ -f "$1" ] || die "no such file: $1"
  [ "$(sha256sum < "$1" | cut -d' ' -f1)" = "$2" ] || { [ "${ANY_VERSION:-0}" = 1 ] && echo "warning: untested firmware file $1"; } || die "$1 is not the tested firmware (ANY_VERSION=1 to try anyway)"
}
# device nodes cannot be created without root and are not needed, so unsquashfs may return an error; callers check the result
unsq() { local d=$1; shift; rm -rf "$d"; unsquashfs -no-xattrs -ignore-errors -q -n -d "$d" "$@" >/dev/null 2>&1 || true; }
unpack() { # zip dir: unzip and decrypt the EPK into dir/pak
  rm -rf "$2/zip" "$2/pak"; mkdir -p "$2/zip" "$2/pak"; unzip -q "$1" -d "$2/zip"
  local epk; epk=$(find "$2/zip" -name '*.epk' | head -1); [ -n "$epk" ] || die "no .epk in $1"
  # -n: its own unsquashfs cannot read zstd and would stop before the later partitions
  (cd "$2/pak" && "$EPK" -n -c "$(readlink -f "$TOP/$epk")" > ../extract.log 2>&1) || die "epk2extract failed, see $2/extract.log"
}
pak() { find "$1/pak" -name "$2.pak" | head -1; }

step "epk2extract"
EPK=$TOP/tools/epk2extract/build_linux/epk2extract
if [ ! -x "$EPK" ]; then
  [ -d tools/epk2extract ] || git clone -q https://github.com/openlgtv/epk2extract.git tools/epk2extract
  (cd tools/epk2extract && git checkout -q $EPKREV && ./build.sh > build.log 2>&1) || die "see tools/epk2extract/build.log"
fi

step "webOS 26 firmware"
if [ ! -e webos26-o22/rootfs/usr/lib/libQt5Core.so.5 ] || [ ! -d webos26-o22/otncabi ] || [ ! -d webos26-o22/appackage ]; then
  check "$W26ZIP" $W26SUM; unpack "$W26ZIP" webos26-o22
  unsq webos26-o22/rootfs "$(pak webos26-o22 rootfs)"
  unsq webos26-o22/otncabi "$(pak webos26-o22 otncabi-global)"
  unsq webos26-o22/appackage "$(pak webos26-o22 appackage)"
  [ -e webos26-o22/rootfs/usr/lib/libQt5Core.so.5 ] || die "rootfs did not unpack"
  for d in otncabi appackage; do [ -d webos26-o22/$d/usr/palm/applications ] || die "$d did not unpack"; done
  rm -rf webos26-o22/zip webos26-o22/pak
fi

step "glibc 2.39 for kernel 4.4"
if [ ! -f tools/glibc/install/lib/libc.so.6 ]; then
  (cd tools/glibc; T=glibc-2.39.tar.xz
   [ -f $T ] || curl -fL --retry 3 -o $T https://ftp.gnu.org/gnu/glibc/$T
   echo "$GLIBCSUM  $T" | sha256sum -c --quiet
   rm -rf glibc-2.39; tar xf $T; for p in patches/*.patch; do patch -s -p1 -d glibc-2.39 < "$p"; done
   ./build.sh > build.log 2>&1) || die "see tools/glibc/build.log"
fi

step "images"
[ -f usb-probe/webos26-rootfs-k44.sqfs ] || tools/glibc/patch-image.sh
for d in otncabi appackage; do
  O=usb-probe/webos26-$d-lzo.sqfs
  [ -f $O ] || mksquashfs webos26-o22/$d $O -comp lzo -b 131072 -all-root -no-xattrs -noappend -quiet >/dev/null
done

step "C1 libraries"
if [ -n "$C1ZIP" ] && [ ! -f usb-probe/c1lib/libplayerAPIs.so.1.0.0 ]; then
  check "$C1ZIP" $C1SUM; unpack "$C1ZIP" c1-o20n
  unsq c1-o20n/libs "$(pak c1-o20n rootfs)" lib usr/lib
  mkdir -p usb-probe/c1lib
  for l in libc.so.6 libpthread.so.0 libglib-2.0.so.0 libstdc++.so.6 libplayerAPIs.so.1.0.0; do
    f=c1-o20n/libs/lib/$l; [ -e "$f" ] || f=c1-o20n/libs/usr/lib/$l; [ -e "$f" ] || die "C1 library not found: $l"
    cp -L "$f" usb-probe/c1lib/$l
  done
  rm -rf c1-o20n/zip c1-o20n/pak c1-o20n/libs
fi

step "on-TV programs"
sh usb-probe/build.sh

step "done: copy usb-probe/ (without src/ and results/) to the USB stick"
ls -la usb-probe/*.sqfs
