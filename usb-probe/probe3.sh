#!/bin/sh
# Stage 3: draw a webOS 26 QML scene on the LG C1 screen through the C1's own Qt display plugin.
#   phase 0: offscreen sanity check (no screen)
#   phase A: alongside the running C1 surface-manager
#   phase B: C1 surface-manager stopped, then ALWAYS restarted (trap), even on failure
# Framebuffer snapshots (/dev/fb0, 1920x2160 BGRA, stride 7680) are saved to the USB stick.
# Nothing is written to the TV's flash. A reboot restores everything regardless.
HERE=$(cd "$(dirname "$0")" && pwd)
IMG="${1:-$HERE/webos26-rootfs-k44.sqfs}"
LO=/tmp/w26lo; OV=/tmp/w26ov; MNT=/tmp/w26
TS=$(date +%Y%m%d-%H%M%S)
LOG="$HERE/probe3-$TS.log"; SNAP="$HERE/snap-$TS"
RUNSECS=20; SNAPAT=8
SM=surface-manager-daemon.service
SM_STOPPED=0

exec >"$LOG" 2>&1
echo "### webOS 26 probe stage 3 (screen)  $(date)"
[ "$(id -u)" = 0 ] || { echo "FATAL: must run as root"; exit 1; }
section() { echo; echo "================ $* ================"; }
summary() { echo "$1|$2" >> "$LOG.summary"; echo "    RESULT: $1 => $2"; }

restore_sm() {
  if [ "$SM_STOPPED" = 1 ]; then
    echo "restoring C1 surface-manager..."
    systemctl start $SM; sleep 5
    echo "surface-manager-daemon: $(systemctl is-active $SM)  pid=$(pidof surface-manager)"
    SM_STOPPED=0
  fi
}
cleanup() {
  section "cleanup"
  pkill -f '/usr/bin/qmltest' 2>/dev/null
  restore_sm
  for p in $(pidof ls-hubd); do [ "$(readlink /proc/$p/root)" = "$MNT" ] && kill "$p"; done
  sleep 1
  for d in usr/share/fonts mnt/c1lib run tmp dev sys proc; do umount "$MNT/$d" 2>/dev/null; done
  umount "$MNT" 2>/dev/null; umount "$OV" 2>/dev/null; umount "$LO" 2>/dev/null
  grep -E " ($MNT|$OV|$LO)" /proc/mounts && echo "WARN: mounts left" || echo "all unmounted"
  echo "C1 surface-manager final state: $(systemctl is-active $SM) pid=$(pidof surface-manager)"
  sync; echo "### done"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP

section "setup"
mkdir -p "$LO" "$OV" "$MNT" "$SNAP"
mount -t squashfs -o loop,ro "$IMG" "$LO" || { echo "FATAL: squashfs"; exit 1; }
mount -t tmpfs -o size=256m tmpfs "$OV" && mkdir -p "$OV/up" "$OV/wk"
mount -t overlay overlay -o lowerdir="$LO",upperdir="$OV/up",workdir="$OV/wk" "$MNT" || { echo "FATAL: overlay"; exit 1; }
for d in proc sys dev; do mount --bind /$d "$MNT/$d"; done
mount -t tmpfs tmpfs "$MNT/tmp"; mount -t tmpfs tmpfs "$MNT/run"
mkdir -p "$MNT/tmp/var/run/ls2" "$MNT/tmp/var/run/luna-service2" "$MNT/tmp/xdg" "$MNT/opt/probe"
chmod 0700 "$MNT/tmp/xdg"
mkdir -p "$MNT/mnt/c1lib" && mount --bind /usr/lib "$MNT/mnt/c1lib"
# LG fonts live on a separate partition not shipped in the webOS 26 update; use the C1's
mount --bind /usr/share/fonts "$MNT/usr/share/fonts" && echo "C1 fonts bound: $(ls "$MNT/usr/share/fonts" | wc -l) entries"
ln -sf /mnt/c1lib/libmali.so.0 "$MNT/usr/lib/libmali.so.0"
ln -sf /mnt/c1lib/libmali.so.0 "$MNT/usr/lib/libmali.so"
cp "$HERE/bin/qmltest" "$HERE/bin/gfxtest" "$MNT/usr/bin/" && chmod 755 "$MNT/usr/bin/qmltest" "$MNT/usr/bin/gfxtest"
cp "$HERE/bin/libw26c1shim.so" "$MNT/usr/lib/" && chmod 755 "$MNT/usr/lib/libw26c1shim.so"
cp "$HERE/qml/hello-webos26.qml" "$MNT/opt/probe/"
echo "C1 surface-manager: $(systemctl is-active $SM) pid=$(pidof surface-manager)"
dd if=/dev/fb0 of="$SNAP/fb0-before.raw" bs=7680 count=2160 2>/dev/null && echo "snapshot: fb0-before.raw"

BASEENV="PATH=/usr/bin:/bin:/usr/sbin:/sbin HOME=/tmp TERM=linux XDG_RUNTIME_DIR=/tmp/xdg QT_QPA_FONTDIR=/usr/share/fonts QT_IM_MODULE=none QSG_RENDER_LOOP=basic"
EGLFSENV="LD_PRELOAD=/usr/lib/libw26c1shim.so QT_QPA_PLATFORM=eglfs QT_QPA_EGLFS_INTEGRATION=none QT_QPA_EGLFS_FB=/dev/fb0 QT_QPA_EGLFS_WIDTH=1920 QT_QPA_EGLFS_HEIGHT=1080 QT_QPA_EGLFS_PHYSICAL_WIDTH=1428 QT_QPA_EGLFS_PHYSICAL_HEIGHT=804 QT_QPA_EGLFS_DISABLE_INPUT=1 QT_QPA_EGLFS_HIDECURSOR=1 QT_QPA_EGLFS_DEBUG=1 QT_QPA_EGLFS_DEPTH=32"
MODE=${MODE:-eglfs}   # eglfs (webOS 26 generic eglfs on C1 Mali fbdev) | starfish (C1 LG plugin)
SFENV="LD_PRELOAD=/usr/lib/libw26c1shim.so QT_QPA_PLATFORM=starfish QT_QPA_PLATFORM_PLUGIN_PATH=/mnt/c1lib/plugins/platforms QT_QPA_EGLFS_FB=/dev/fb0:/dev/fb1 WEBOS_COMPOSITOR_GEOMETRY=1920x1080+0+0r0s1 WEBOS_DEVICE_PIXEL_RATIO=1 WEBOS_GL_DISABLE_THREADED_RENDERING=1 QT_HARFBUZZ=new QT_LOGGING_RULES=qt.qpa.*=true"

section "luna bus for the plugin"
env -i $BASEENV LD_PRELOAD=/usr/lib/libsystrim.so.3 chroot "$MNT" /usr/sbin/ls-hubd --conf /etc/luna-service2/ls-hubd.conf >"$SNAP/ls-hubd.out" 2>&1 &
sleep 3; pidof ls-hubd >/dev/null && echo "chroot ls-hubd up"

# run_scene <name> <env...> : run qmltest for RUNSECS, snapshot fb0 at SNAPAT
run_scene() {
  name=$1; shift
  echo; echo "--- SCENE: $name"
  env -i $BASEENV chroot "$MNT" /usr/bin/env "$@" /usr/bin/qmltest /opt/probe/hello-webos26.qml $RUNSECS >"$SNAP/$name.out" 2>&1 &
  qp=$!
  ( sleep $((RUNSECS+15)); kill -9 $qp 2>/dev/null ) &   # watchdog in case SIGALRM can't fire
  wd=$!
  sleep $SNAPAT
  alive=no; kill -0 $qp 2>/dev/null && alive=yes
  dd if=/dev/fb0 of="$SNAP/fb0-$name.raw" bs=7680 count=2160 2>/dev/null && echo "snapshot: fb0-$name.raw (qmltest alive at ${SNAPAT}s: $alive)"
  wait $qp; rc=$?
  kill $wd 2>/dev/null
  echo "qmltest rc=$rc"; echo "--- output:"; head -80 "$SNAP/$name.out"
  if grep -q "shown fullscreen" "$SNAP/$name.out" && { [ $rc = 0 ] || [ $rc = 142 ]; }; then summary "$name" PASS
  elif grep -q "shown fullscreen" "$SNAP/$name.out"; then summary "$name" "SHOWN-then-rc=$rc"
  else summary "$name" "FAIL rc=$rc"; fi
}

section "phase 0: offscreen (no screen)"
RUNSECS=6; SNAPAT=3
run_scene p0-offscreen QT_QPA_PLATFORM=offscreen
RUNSECS=20; SNAPAT=8

if [ "$MODE" = starfish ]; then SCENEENV=$SFENV; else SCENEENV=$EGLFSENV; fi
echo "MODE=$MODE"

section "phase A: $MODE, C1 surface-manager still running"
run_scene pA-$MODE-alongside $SCENEENV

section "phase B: C1 surface-manager stopped"
SM_STOPPED=1
systemctl stop $SM; sleep 2
echo "C1 surface-manager after stop: $(systemctl is-active $SM) pid=$(pidof surface-manager)"
run_scene pB-$MODE-exclusive $SCENEENV
restore_sm

section "kernel messages (tail)"
dmesg 2>/dev/null | tail -40

section "summary"
cat "$LOG.summary"
