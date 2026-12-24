#!/bin/bash
# Build kexec and the test system for the C1 (static arm64 programs) into tools/kexec/out/, plus LG's own kernel file.
#   CROSS=aarch64-linux-gnu- SYSROOT=... C1KERNEL=<kernel.pak.unlz4 from the C1 firmware> tools/kexec/build.sh
set -euo pipefail
C1KERNEL=${C1KERNEL:+$(readlink -f "$C1KERNEL")}
cd "$(dirname "$0")"; mkdir -p out src; CROSS=${CROSS:-aarch64-linux-gnu-}
CCF="${SYSROOT:+--sysroot=$SYSROOT -I$SYSROOT/usr/aarch64-linux-gnu/include -L$SYSROOT/usr/aarch64-linux-gnu/lib}"
V=2.0.28; SUM=d2f0ef872f39e2fe4b1b01feb62b0001383207239b9f8041f98a95564161d053; T=kexec-tools-$V
[ -f src/$T.tar.xz ] || curl -fsSL -o src/$T.tar.xz https://mirrors.edge.kernel.org/pub/linux/utils/kernel/kexec/$T.tar.xz
echo "$SUM  src/$T.tar.xz" | sha256sum -c --quiet
rm -rf src/$T; tar xf src/$T.tar.xz -C src
(cd src/$T && ./configure --host=aarch64-linux-gnu --without-zlib --without-lzma --without-zstd CC="${CROSS}gcc $CCF" LDFLAGS=-static TARGET_CC="${CROSS}gcc $CCF" && make -j"$(nproc)" build/sbin/kexec) > out/kexec-build.log 2>&1 || { tail -20 out/kexec-build.log; exit 1; }
${CROSS}strip -o out/kexec src/$T/build/sbin/kexec
${CROSS}gcc $CCF -O2 -Wall -Wno-unused-result -static -s -o out/init init.c
${CROSS}gcc $CCF -O2 -Wall -static -s -o out/guard guard.c
${CROSS}gcc $CCF -O2 -Wall -Wno-unused-result -static -s -o out/flash-test flash-test.c
cp kexec-check.sh kexec-try.sh webos-init units-off out/
[ -n "${C1KERNEL:-}" ] && cp "$C1KERNEL" out/Image
ls -l out
