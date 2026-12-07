#!/bin/sh
# Run webOS 26's Weston-based surface-manager nested inside the C1's compositor (wayland-backend).
# The C1 UI keeps running (it is the parent). Weston is killed after $SECS. RAM only.
# Usage: sh compositor-test.sh [variant]   variants: lg-pixman (default) | lg-gl | desktop-pixman
HERE=$(cd "$(dirname "$0")" && pwd)
V=${1:-lg-pixman}
SECS=${SECS:-30}
TS=$(date +%Y%m%d-%H%M%S)
OUT="$HERE/comp-$V-$TS"; mkdir -p "$OUT"
MNT=/tmp/w26
exec >"$OUT/run.log" 2>&1
echo "### compositor test variant=$V $(date)"

sh "$HERE/w26env.sh" up || { echo "env up failed"; exit 1; }
trap 'sh "$HERE/w26env.sh" down; sync; echo "### done"' EXIT

# weston.ini: LG's, with the backend swapped for the nested wayland backend
INI=$MNT/tmp/weston-nested.ini
case $V in
  desktop-*) printf '[core]\nbackend=wayland-backend.so\nshell=desktop-shell.so\nidle-time=0\nxwayland=false\n[shell]\npanel-position=none\nbackground-color=0xff0b3d91\n' > "$INI" ;;
  *)         sed -e 's/^backend=.*/backend=wayland-backend.so/' -e '/^init-sleep/d' "$MNT/usr/share/weston/weston.ini" > "$INI" ;;
esac
echo "--- weston.ini used:"; cat "$INI"

PIX=--use-pixman; case $V in *-gl) PIX= ;; esac
PRELOAD="/usr/lib/libw26c1shim.so /usr/lib/libnullsafe.so"
case $V in *-gl) PRELOAD="/usr/lib/libw26c1shim.so /usr/lib/libeglcompat.so /mnt/c1lib/libwayland-egl.so.0 /usr/lib/libnullsafe.so" ;; esac
echo "--- preload: $PRELOAD"
ARGS="--backend=wayland-backend.so --socket=wayland-0 -c/tmp/weston-nested.ini --width=1920 --height=1080 --fullscreen $PIX --log=/tmp/var/log/weston.log --debug"
echo "--- args: $ARGS"

sh "$HERE/w26env.sh" run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=/tmp/xdg-host/wayland-0 \
   WEBOS_COMPOSITOR_GEOMETRY=1920x1080+0+0r0s1 WEBOS_COMPOSITOR_PLUGIN=starfish LD_LIBRARY_PATH=/usr/lib/weston \
   WEBOS_COMPOSITOR_PLATFORM=eglfs WEBOS_COMPOSITOR_DISPLAYS=1 WEBOS_COMPOSITOR_PRIMARY_SCREEN= WEBOS_COMPOSITOR_EXTRA_WINDOWS= WEBOS_CURSOR_TIMEOUT=0 \
   WAYLAND_DEBUG=${SMWLDEBUG:-0} LD_PRELOAD="$PRELOAD" /usr/bin/surface-manager $ARGS > "$OUT/surface-manager.out" 2>&1 &
SMP=$!
sleep 12
alive=no; kill -0 $SMP 2>/dev/null && alive=yes
echo "surface-manager alive at 12s: $alive"
dd if=/dev/fb0 of="$OUT/fb0.raw" bs=7680 count=2160 2>/dev/null
echo "--- clients/sockets in chroot XDG:"; ls -la $MNT/tmp/xdg/
if [ $alive = yes ]; then
  sh "$HERE/w26env.sh" run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 timeout 8 /usr/bin/weston-info 2>&1 | grep -E 'interface:' > "$OUT/nested-globals.txt"
  echo "nested compositor globals: $(wc -l < "$OUT/nested-globals.txt")"
fi
if [ $alive = yes ] && [ -n "$CLIENT" ]; then
  echo "--- client phase: $CLIENT"
  CPRE="/usr/lib/libw26c1shim.so /usr/lib/libeglcompat.so /mnt/c1lib/libwayland-egl.so.0"
  case $CLIENT in
    qml) sh "$HERE/w26env.sh" run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 LD_PRELOAD="$CPRE" \
           QT_QPA_PLATFORM=wayland-egl QT_WAYLAND_SHELL_INTEGRATION=webos QT_WAYLAND_DISABLE_WINDOWDECORATION=1 \
           QSG_RENDER_LOOP=basic WAYLAND_DEBUG=${WLDEBUG:-0} QT_LOGGING_RULES="qt.qpa.*=true" \
           /usr/bin/qmltest /opt/probe/hello-webos26.qml 20 > "$OUT/client-qml.out" 2>&1 & ;;
    types) true ;;
    qmlwin) sh "$HERE/w26env.sh" run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 LD_PRELOAD="$CPRE" \
           QT_QPA_PLATFORM=wayland-egl QT_WAYLAND_SHELL_INTEGRATION=webos QT_WAYLAND_DISABLE_WINDOWDECORATION=1 \
           QSG_RENDER_LOOP=basic QML2_IMPORT_PATH=/usr/lib/qml \
           /usr/bin/qmltest /opt/probe/hello-webos26-window.qml 20 engine > "$OUT/client-qml.out" 2>&1 & ;;
    qmlsw) sh "$HERE/w26env.sh" run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 \
           QT_QPA_PLATFORM=wayland QT_WAYLAND_SHELL_INTEGRATION=webos QT_WAYLAND_DISABLE_WINDOWDECORATION=1 \
           QT_QUICK_BACKEND=software QT_WAYLAND_CLIENT_BUFFER_INTEGRATION=none QSG_RENDER_LOOP=basic \
           /usr/bin/qmltest /opt/probe/hello-webos26.qml 20 > "$OUT/client-qml.out" 2>&1 & ;;
  esac
  CP=$!
  if [ "$CLIENT" = types ]; then
    for t in ${TYPES:-OVERLAY HOME TOPUI SCREENSAVER SYSTEM_UI POPUP}; do
      sh "$HERE/w26env.sh" run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 LD_PRELOAD="$CPRE" \
           QT_QPA_PLATFORM=wayland-egl QT_WAYLAND_SHELL_INTEGRATION=webos QT_WAYLAND_DISABLE_WINDOWDECORATION=1 \
           QSG_RENDER_LOOP=basic /usr/bin/qmltest /opt/probe/win-$t.qml 7 engine > "$OUT/client-$t.out" 2>&1 &
      sleep 5
      sh "$HERE/w26env.sh" run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 timeout 4 /usr/bin/weston-debug scene-graph > "$OUT/scene-$t.txt" 2>&1
      wait
      echo "type $t: $(grep -A4 w26probe "$OUT/scene-$t.txt" | grep -E 'position|buffer|Layer' | tr -s '\t\n' '  ')"
    done
  fi
  sleep 7
  WD="sh $HERE/w26env.sh run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0"
  $WD timeout 5 /usr/bin/weston-debug -l > "$OUT/wdebug-scopes.txt" 2>&1
  $WD timeout 5 /usr/bin/weston-debug scene-graph > "$OUT/wdebug-scene.txt" 2>&1
  $WD timeout 4 /usr/bin/weston-debug timeline > "$OUT/wdebug-timeline.txt" 2>&1
  $WD timeout 4 /usr/bin/weston-debug proto > "$OUT/wdebug-proto.txt" 2>&1
  sleep 6
  kill $CP 2>/dev/null; wait $CP; echo "client rc=$?"
  echo "--- client output (tail):"; grep -v -e backingstore "$OUT/client-qml.out" | tail -40; echo "backingstore lines: $(grep -c backingstore "$OUT/client-qml.out")"
  echo "--- compositor alive after client: $(kill -0 $SMP 2>/dev/null && echo yes || echo no)"
fi
sleep $((SECS-12)) 2>/dev/null
kill $SMP 2>/dev/null; sleep 1; kill -9 $SMP 2>/dev/null
wait $SMP; echo "surface-manager rc=$?"
cp $MNT/tmp/var/log/weston.log "$OUT/weston.log" 2>/dev/null
echo "--- surface-manager stdout/stderr (tail):"; tail -60 "$OUT/surface-manager.out"
echo "--- weston.log (tail):"; tail -120 "$OUT/weston.log" 2>/dev/null
