#!/bin/sh
# webOS 26 compositor (Weston drm-backend) on the C1 through libfakedrm (user-space DRM/GBM -> Mali fbdev).
#   sh drm-test.sh diag        C1 UI keeps running; checks that Weston starts on the fake DRM device (may flicker)
#   sh drm-test.sh exclusive   stops the C1 UI, runs webOS 26 compositor + test app on the screen, ALWAYS restarts C1 UI
# Env: SECS (compositor run time, default 25), CLIENT (qmlwin|none, default qmlwin in exclusive), FAKEDRM_DEBUG
# RAM only; nothing is written to flash. Logs go to drm-<mode>-<time>/ on the USB stick.
HERE=$(cd "$(dirname "$0")" && pwd)
MODE=${1:-diag}
SECS=${SECS:-25}
TS=$(date +%Y%m%d-%H%M%S)
OUT="$HERE/drm-$MODE-$TS"; mkdir -p "$OUT"
MNT=/tmp/w26
SM=surface-manager-daemon.service
SM_STOPPED=0
exec >"$OUT/run.log" 2>&1
echo "### fakedrm test mode=$MODE $(date)"

cleanup() {
  [ -n "$CP" ] && kill $CP 2>/dev/null
  [ -n "$SMP" ] && { kill $SMP 2>/dev/null; sleep 1; kill -9 $SMP 2>/dev/null; }
  cp $MNT/tmp/var/log/weston.log "$OUT/weston.log" 2>/dev/null
  sh "$HERE/w26env.sh" down
  if [ "$SM_STOPPED" = 1 ]; then
    echo "restoring C1 surface-manager..."
    systemctl start $SM; sleep 5
    echo "C1 surface-manager: $(systemctl is-active $SM) pid=$(pidof surface-manager)"
  fi
  sync; echo "### done"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP

sh "$HERE/w26env.sh" up || { echo "env up failed"; exit 1; }

INI=$MNT/tmp/weston-drm.ini
sed -e 's/^backend=.*/backend=drm-backend.so/' -e '/^init-sleep/d' "$MNT/usr/share/weston/weston.ini" > "$INI"
echo "--- weston.ini:"; cat "$INI"

PRELOAD="/usr/lib/libfakedrm.so /usr/lib/libeglcompat.so /usr/lib/libw26c1shim.so /usr/lib/libnullsafe.so"
ARGS="--backend=drm-backend.so --socket=wayland-0 -c/tmp/weston-drm.ini --tty=${TTY:-1} --log=/tmp/var/log/weston.log --debug"
echo "--- preload: $PRELOAD"; echo "--- args: $ARGS"

if [ "$MODE" = exclusive ]; then
  echo "stopping C1 surface-manager"
  SM_STOPPED=1
  systemctl stop $SM; sleep 2
  echo "C1 surface-manager after stop: $(systemctl is-active $SM)"
fi

sh "$HERE/w26env.sh" run XDG_RUNTIME_DIR=/tmp/xdg LD_LIBRARY_PATH=/usr/lib/weston WESTON_DISABLE_ATOMIC=1 \
   WEBOS_COMPOSITOR_GEOMETRY=1920x1080+0+0r0s1 WEBOS_COMPOSITOR_PLUGIN=starfish WEBOS_COMPOSITOR_PLATFORM=eglfs \
   WEBOS_COMPOSITOR_DISPLAYS=1 WEBOS_COMPOSITOR_PRIMARY_SCREEN= WEBOS_COMPOSITOR_EXTRA_WINDOWS= WEBOS_CURSOR_TIMEOUT=0 \
   FAKEDRM_DEBUG=${FAKEDRM_DEBUG:-1} LD_PRELOAD="$PRELOAD" \
   /usr/bin/surface-manager $ARGS > "$OUT/surface-manager.out" 2>&1 &
SMP=$!
sleep 10
alive=no; kill -0 $SMP 2>/dev/null && alive=yes
echo "surface-manager alive at 10s: $alive"
ls -la $MNT/tmp/xdg/

if [ $alive = yes ]; then
  WD="sh $HERE/w26env.sh run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0"
  $WD timeout 5 /usr/bin/weston-info 2>&1 | grep -E 'interface:' > "$OUT/globals.txt"
  echo "globals: $(wc -l < "$OUT/globals.txt")"
  CLIENT=${CLIENT:-$( [ "$MODE" = exclusive ] && echo qmlwin || echo none )}
  if [ "$CLIENT" = qmlwin ]; then
    echo "--- starting test app"
    $WD LD_PRELOAD="/usr/lib/libw26c1shim.so /usr/lib/libeglcompat.so /mnt/c1lib/libwayland-egl.so.0" \
        QT_QPA_PLATFORM=wayland-egl QT_WAYLAND_SHELL_INTEGRATION=webos QT_WAYLAND_DISABLE_WINDOWDECORATION=1 \
        QSG_RENDER_LOOP=basic /usr/bin/qmltest /opt/probe/hello-webos26-window.qml $((SECS-8)) engine > "$OUT/client.out" 2>&1 &
    CP=$!
    sleep 6
    $WD timeout 4 /usr/bin/weston-debug scene-graph > "$OUT/scene.txt" 2>&1
    $WD timeout 3 /usr/bin/weston-debug timeline > "$OUT/timeline.txt" 2>&1
    echo "repaints in 3s: $(grep -c repaint_posted "$OUT/timeline.txt")"
  fi
  sleep $((SECS-10)) 2>/dev/null
  echo "surface-manager alive at end: $(kill -0 $SMP 2>/dev/null && echo yes || echo no)"
fi
kill $SMP 2>/dev/null; wait $SMP; echo "surface-manager rc=$?"; SMP=
echo "--- fakedrm summary:"; grep fakedrm "$OUT/surface-manager.out" | grep -vE 'PageFlip|HandleEvent|lock_front|AddFB|RmFB' | head -60
echo "--- flips: $(grep -c PageFlip "$OUT/surface-manager.out")"
echo "--- crash info:"; grep -E 'PC:|LR:|Segm|Abort|Assert' "$OUT/surface-manager.out" | head
