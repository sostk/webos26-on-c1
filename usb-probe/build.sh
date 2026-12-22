#!/bin/sh
# Build the on-TV helpers (armv7 soft-float ABI, matches webOS 26 / C1 userland) into bin/.
# Needs: gcc-arm-linux-gnueabi (Ubuntu), and the extracted webOS 26 rootfs for Qt link stubs:
#   W26_ROOTFS (default ../webos26-o22/rootfs)
set -e
cd "$(dirname "$0")"
W=${W26_ROOTFS:-../webos26-o22/rootfs}
CC=${CC:-arm-linux-gnueabi-gcc}
# Ubuntu's cross gcc defaults to time64/LFS/fortify; webOS 26 binaries are built without them.
F="-march=armv7-a -mfpu=neon -mfloat-abi=softfp -U_TIME_BITS -U_FILE_OFFSET_BITS -U_FORTIFY_SOURCE -O2 -Wall -Wno-unused-result"
mkdir -p bin

$CC $F -shared -fPIC -fvisibility=hidden -Wl,--version-script=src/w26c1shim.map -Wl,-soname,libw26c1shim.so \
    -o bin/libw26c1shim.so src/w26c1shim.c -ldl
$CC $F -shared -fPIC -o bin/libeglcompat.so src/eglcompat.c -ldl
$CC $F -fno-builtin -shared -fPIC -o bin/libnullsafe.so src/nullsafe.c
$CC $F -Wextra -shared -fPIC -fvisibility=hidden -Isrc/inc -Wl,--version-script=src/fakedrm.map \
    -Wl,-soname,libfakedrm.so -o bin/libfakedrm.so src/fakedrm.c -ldl -lpthread
$CC $F -o bin/gfxtest src/gfxtest.c -ldl
$CC $F -o bin/fakesvc src/fakesvc.c -L"$W/usr/lib" -l:libluna-service2.so.3 -l:libglib-2.0.so.0 \
    -Wl,-rpath-link,"$W/usr/lib" -Wl,--unresolved-symbols=ignore-in-shared-libs
$CC $F -static -o bin/netbridge src/netbridge.c
$CC $F -o bin/qmltest src/qmltest.c -L"$W/usr/lib" -l:libQt5Qml.so.5 -l:libQt5Quick.so.5 -l:libQt5Gui.so.5 \
    -l:libQt5Core.so.5 -Wl,-rpath-link,"$W/usr/lib" -Wl,--unresolved-symbols=ignore-in-shared-libs -Wl,--no-as-needed
ls -l bin/
