#!/bin/sh
# Visual check (needs someone watching the TV). The C1 UI keeps running throughout.
#  ~0-35 s : plain Weston (desktop shell), solid BLUE background, nested in the C1 compositor
#  ~35-75 s: webOS 26 LG compositor + test app (blue->green gradient, "webOS 26 userland on LG C1",
#            frame counter, spinning orange square)
HERE=$(cd "$(dirname "$0")" && pwd)
SECS=30 sh "$HERE/compositor-test.sh" desktop-gl
sleep 3
CLIENT=qmlwin SECS=30 sh "$HERE/compositor-test.sh" lg-gl
