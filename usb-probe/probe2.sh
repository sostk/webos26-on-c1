#!/bin/sh
# Stage 2 probe: webOS 26 userland on LG C1 -- GPU (offscreen), C1 display plugin load, luna bus.
# Never touches the screen or the TV's flash. Everything lives in /tmp (RAM) + logs on USB.
# Usage (TV root shell):  sh ./probe2.sh [image.sqfs]
HERE=$(cd "$(dirname "$0")" && pwd)
IMG="${1:-$HERE/webos26-rootfs-k44.sqfs}"
LO=/tmp/w26lo          # squashfs (read-only lower)
OV=/tmp/w26ov          # tmpfs for overlay upper/work
MNT=/tmp/w26           # merged root we chroot into
LOG="$HERE/probe2-$(date +%Y%m%d-%H%M%S).log"
T=20
if timeout -t 1 true 2>/dev/null; then TO="timeout -t $T -s KILL"; else TO="timeout -s KILL $T"; fi
ENVV="PATH=/usr/bin:/bin:/usr/sbin:/sbin HOME=/tmp TERM=linux XDG_RUNTIME_DIR=/tmp/xdg"

exec >"$LOG" 2>&1
echo "### webOS 26 probe stage 2  $(date)"
[ "$(id -u)" = 0 ] || { echo "FATAL: must run as root"; exit 1; }
[ -f "$IMG" ] || { echo "FATAL: $IMG not found"; exit 1; }
section() { echo; echo "================ $* ================"; }

cleanup() {
  section "cleanup"
  [ -n "$HUBPID" ] && kill "$HUBPID" 2>/dev/null
  for p in $(ps -o pid,args 2>/dev/null | grep '[l]s-hubd --conf /etc/luna-service2' | awk '{print $1}'); do
    [ "$(readlink /proc/$p/root)" = "$MNT" ] && kill "$p"
  done
  sleep 1
  for d in mnt/c1lib run tmp dev sys proc; do umount "$MNT/$d" 2>/dev/null; done
  umount "$MNT" 2>/dev/null; umount "$OV" 2>/dev/null; umount "$LO" 2>/dev/null
  grep -E " ($MNT|$OV|$LO)" /proc/mounts && echo "WARN: mounts left" || echo "all unmounted"
  sync; echo "### done"
}
trap cleanup EXIT

section "setup: overlay root (squashfs + tmpfs)"
mkdir -p "$LO" "$OV" "$MNT"
mount -t squashfs -o loop,ro "$IMG" "$LO" || { echo "FATAL: squashfs mount"; exit 1; }
mount -t tmpfs -o size=256m tmpfs "$OV" && mkdir -p "$OV/up" "$OV/wk"
mount -t overlay overlay -o lowerdir="$LO",upperdir="$OV/up",workdir="$OV/wk" "$MNT" || { echo "FATAL: overlay mount"; exit 1; }
for d in proc sys dev; do mount --bind /$d "$MNT/$d"; done
mount -t tmpfs tmpfs "$MNT/tmp"; mount -t tmpfs tmpfs "$MNT/run"
mkdir -p "$MNT/tmp/var/run/ls2" "$MNT/tmp/var/run/luna-service2" "$MNT/tmp/xdg"
# C1's own libraries (rootfs + bsppart overlay) visible read-only at /mnt/c1lib
mkdir -p "$MNT/mnt/c1lib" && mount --bind /usr/lib "$MNT/mnt/c1lib" && mount -o remount,ro,bind "$MNT/mnt/c1lib" 2>/dev/null
# webOS 26 expects libmali.so.0 (and the C1 plugin wants libmali.so) -- point both at the C1 driver
ln -sf /mnt/c1lib/libmali.so.0 "$MNT/usr/lib/libmali.so.0"
ln -sf /mnt/c1lib/libmali.so.0 "$MNT/usr/lib/libmali.so"
cp "$HERE/bin/gfxtest" "$MNT/usr/bin/gfxtest" && chmod 755 "$MNT/usr/bin/gfxtest"
cp "$HERE/bin/libw26c1shim.so" "$MNT/usr/lib/libw26c1shim.so" && chmod 755 "$MNT/usr/lib/libw26c1shim.so"
SHIM="LD_PRELOAD=/usr/lib/libw26c1shim.so"
mount | grep -E "$MNT|$LO|$OV"
ls -l /dev/mali0 /dev/fb0 /dev/gfx 2>&1
DM0=$(dmesg 2>/dev/null | wc -l)

run() {
  name=$1; shift
  echo; echo "--- TEST: $name"; echo "    cmd: $*"
  out=/tmp/w26probe2.out
  $TO env -i $ENVV chroot "$MNT" "$@" >"$out" 2>&1; rc=$?
  head -60 "$out"; rm -f "$out"
  case $rc in
    0) v=PASS ;; 124|137) v="HANG/TIMEOUT" ;; 132) v="SIGILL" ;; 134) v="ABORT" ;;
    135) v="SIGBUS" ;; 139) v="SEGV" ;; 126|127) v="NOT-FOUND/EXEC-FAIL" ;; *) v="FAIL rc=$rc" ;;
  esac
  echo "    RESULT: $name => $v"; echo "$name|$v" >> "$LOG.summary"
}

section "G: GPU offscreen with C1 libmali (no screen output)"
run gpu-egl-pbuffer   /usr/bin/gfxtest egl /usr/lib/libmali.so.0

section "Q: C1 display plugin inside webOS 26 Qt 5.12.12 (load only)"
run qpa-plugin-lazy   /usr/bin/gfxtest dlopen /mnt/c1lib/plugins/platforms/libqstarfishegl.so lazy
run qpa-plugin-now    /usr/bin/gfxtest dlopen /mnt/c1lib/plugins/platforms/libqstarfishegl.so now
run shim-plugin-lazy  /usr/bin/env $SHIM /usr/bin/gfxtest dlopen /mnt/c1lib/plugins/platforms/libqstarfishegl.so lazy
run shim-plugin-now   /usr/bin/env $SHIM /usr/bin/gfxtest dlopen /mnt/c1lib/plugins/platforms/libqstarfishegl.so now
run shim-plugin-inst  /usr/bin/env $SHIM /usr/bin/gfxtest dlopen /mnt/c1lib/plugins/platforms/libqstarfishegl.so instance
run shim-gpu-egl      /usr/bin/env $SHIM /usr/bin/gfxtest egl /usr/lib/libmali.so.0

section "L: luna bus (ls-hubd inside chroot, isolated socket dir)"
env -i $ENVV LD_PRELOAD=/usr/lib/libsystrim.so.3 chroot "$MNT" /usr/sbin/ls-hubd --conf /etc/luna-service2/ls-hubd.conf >"$HERE/ls-hubd.out" 2>&1 &
HUBPID=$!
sleep 4
if kill -0 "$HUBPID" 2>/dev/null; then echo "ls-hubd running (pid $HUBPID)"; echo "ls-hubd-start|PASS" >> "$LOG.summary"
else echo "ls-hubd exited"; echo "ls-hubd-start|FAIL" >> "$LOG.summary"; fi
echo "--- ls-hubd output:"; head -40 "$HERE/ls-hubd.out"
ls -la "$MNT/tmp/var/run/luna-service2" "$MNT/tmp/var/run/ls2" 2>&1
run luna-send-hub     /usr/bin/luna-send -n 1 -w 5000 -f luna://com.webos.service.bus/isCallAllowed '{"uri":"luna://com.webos.service.bus/isCallAllowed","requester":"com.webos.lunasend"}'
run ls-monitor-list   /usr/sbin/ls-monitor -l

section "kernel messages during tests"
dmesg 2>/dev/null | tail -n +$((DM0+1)) | tail -80

section "summary"
cat "$LOG.summary"
