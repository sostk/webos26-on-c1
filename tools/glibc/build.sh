#!/bin/bash
# Cross-build glibc 2.39 for the webOS 26 userland, but with fallbacks for the C1's 4.4 kernel.
# Note: Ubuntu 24.04 cross-gcc predefines _TIME_BITS=64/_FILE_OFFSET_BITS=64/_FORTIFY_SOURCE=3; glibc must be built without them.
# Target ABI matches LG's build: arm-linux-gnueabi (soft-float ABI), armv7-a + VFPv3/NEON, ld-linux.so.3.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/glibc-2.39
BLD=$HERE/build
OUT=$HERE/install
HOST=arm-linux-gnueabi

command -v $HOST-gcc >/dev/null || { echo "missing $HOST-gcc: sudo apt install gcc-arm-linux-gnueabi binutils-arm-linux-gnueabi bison gawk gettext texinfo"; exit 1; }

rm -rf "$BLD" "$OUT"; mkdir -p "$BLD" "$OUT"
cd "$BLD"
ARCH="-march=armv7-a -mfpu=neon -mfloat-abi=softfp"
CC="$HOST-gcc $ARCH -U_TIME_BITS -U_FILE_OFFSET_BITS -U_FORTIFY_SOURCE" CXX="$HOST-g++ $ARCH -U_TIME_BITS -U_FILE_OFFSET_BITS -U_FORTIFY_SOURCE" AR="$HOST-ar" RANLIB="$HOST-ranlib" \
CFLAGS="-O2 -g" \
"$SRC/configure" \
  --host=$HOST --build=x86_64-linux-gnu \
  --prefix=/usr --libdir=/usr/lib --libexecdir=/usr/libexec --sysconfdir=/etc --localstatedir=/var \
  --with-headers=/usr/$HOST/include \
  --enable-kernel=4.4 \
  --enable-stack-protector=strong \
  --enable-bind-now \
  --disable-profile --disable-werror --disable-nscd --disable-timezone-tools \
  --without-selinux --disable-crypt
make -j"$(nproc)"
make install DESTDIR="$OUT"
echo "BUILD-OK -> $OUT"
