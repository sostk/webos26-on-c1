#!/bin/sh
# webOS 26 compositor (Weston drm-backend) on the C1 through libfakedrm (user-space DRM/GBM -> Mali fbdev).
#   sh drm-test.sh diag        C1 UI keeps running; checks that Weston starts on the fake DRM device (may flicker)
#   sh drm-test.sh exclusive   stops the C1 UI stack (sam, webapp-mgr, compositor), runs webOS 26 on the screen
#                              with the remote, ALWAYS restarts the C1 UI stack afterwards
#   sh drm-test.sh diag        runs next to the C1 UI: off-screen (FAKEDRM_OFFSCREEN=1), no remote (W26_INPUT=0)
# Env: SECS (compositor run time, default 25), CLIENT (qmlwin|none, default qmlwin in exclusive), FAKEDRM_DEBUG
# RAM only; nothing is written to flash. Logs go to drm-<mode>-<time>/ on the USB stick.
HERE=$(cd "$(dirname "$0")" && pwd)
MODE=${1:-diag}
SECS=${SECS:-25}
# One run at a time: every run shares /tmp/w26, and one run's teardown kills everything in it (including another run).
LOCK=/tmp/w26-drm-test.lock
if ! mkdir "$LOCK" 2>/dev/null; then
  O=$(cat "$LOCK/pid" 2>/dev/null)
  if [ -n "$O" ] && tr '\0' ' ' < "/proc/$O/cmdline" 2>/dev/null | grep -q drm-test.sh; then
    echo "drm-test.sh already running (pid $O); not starting" >&2; exit 2
  fi
  echo "removing stale lock (pid ${O:-unknown})" >&2
fi
echo $$ > "$LOCK/pid"
TS=$(date +%Y%m%d-%H%M%S)
OUT="$HERE/drm-$MODE-$TS"; mkdir -p "$OUT"
MNT=/tmp/w26
SM=surface-manager-daemon.service
# C1 UI stack stopped in exclusive mode (in this order) and restarted in reverse order afterwards:
# app manager (stops it relaunching apps), web app manager, compositor (the only C1 reader of /dev/input).
C1_UI=${C1_UI:-sam.service webapp-mgr.service surface-manager-daemon.service}
C1_STOPPED=""
# diag runs next to the C1 UI: draw off-screen and hide the remote from webOS 26
if [ "$MODE" != exclusive ]; then export FAKEDRM_OFFSCREEN=${FAKEDRM_OFFSCREEN:-1} W26_INPUT=${W26_INPUT:-0} W26_SKIP_GUIDE=${W26_SKIP_GUIDE:-1}; fi
if [ "$MODE" = exclusive ]; then export W26_NET_RW=${W26_NET_RW:-1}; fi   # diag never changes the TV's network
exec >"$OUT/run.log" 2>&1
echo "### fakedrm test mode=$MODE $(date)"

cleanup() {
  [ -n "$CP" ] && kill $CP 2>/dev/null
  [ -n "$SMP" ] && { kill $SMP 2>/dev/null; sleep 1; kill -9 $SMP 2>/dev/null; }
  cp $MNT/tmp/var/log/weston.log "$OUT/weston.log" 2>/dev/null
  sh "$HERE/w26env.sh" down
  [ "$W26_STREAM" = 1 ] && sh "$HERE/c1role.sh" remove
  if [ -n "$C1_STOPPED" ]; then
    echo "restoring C1 UI: $C1_STOPPED"
    for u in $C1_STOPPED; do systemctl start $u; sleep 2; echo "  $u: $(systemctl is-active $u)"; done
    sleep 3
    echo "C1 surface-manager: $(systemctl is-active $SM) pid=$(pidof surface-manager)"
  fi
  rm -rf "$LOCK"
  sync; echo "### done"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP

sh "$HERE/w26env.sh" up || { echo "env up failed"; exit 1; }
# streaming video: temporary permission on the C1's bus for bin/esplayer, removed in cleanup (opt-in)
[ "$W26_STREAM" = 1 ] && sh "$HERE/c1role.sh" add

INI=$MNT/tmp/weston-drm.ini
sed -e 's/^backend=.*/backend=drm-backend.so/' -e '/^init-sleep/d' "$MNT/usr/share/weston/weston.ini" > "$INI"
echo "--- weston.ini:"; cat "$INI"

PRELOAD="/usr/lib/libfakedrm.so /usr/lib/libeglcompat.so /usr/lib/libw26c1shim.so /usr/lib/libnullsafe.so"
ARGS="--backend=drm-backend.so --socket=wayland-0 -c/tmp/weston-drm.ini --tty=${TTY:-1} --log=/tmp/var/log/weston.log --debug"
echo "--- preload: $PRELOAD"; echo "--- args: $ARGS"

if [ "$MODE" = exclusive ]; then
  echo "stopping C1 UI: $C1_UI"
  for u in $C1_UI; do
    if [ "$(systemctl is-active $u)" = active ]; then
      C1_STOPPED="$u $C1_STOPPED"   # reverse order for the restore
      systemctl stop $u; echo "  $u: $(systemctl is-active $u)"
    fi
  done
  sleep 2
  echo "C1 readers of /dev/input left: $(for p in /proc/[0-9]*; do ls -l $p/fd 2>/dev/null | grep -q /dev/input/event && cat $p/comm; done | tr '\n' ' ')"
fi

# capture from the compositor's first frame on (not only after boot): the log shows what was drawn when
sh "$HERE/w26env.sh" run /bin/sh -c 'rm -f /tmp/eglcompat-shot*; touch /tmp/eglcompat-shot.req'
sh "$HERE/w26env.sh" run XDG_RUNTIME_DIR=/tmp/xdg LD_LIBRARY_PATH=/usr/lib/weston WESTON_DISABLE_ATOMIC=1 \
   WEBOS_COMPOSITOR_GEOMETRY=1920x1080+0+0r0s1 WEBOS_COMPOSITOR_PLUGIN=starfish WEBOS_COMPOSITOR_PLATFORM=eglfs \
   WEBOS_COMPOSITOR_DISPLAYS=1 WEBOS_COMPOSITOR_PRIMARY_SCREEN= WEBOS_COMPOSITOR_EXTRA_WINDOWS= WEBOS_CURSOR_TIMEOUT=0 \
   FAKEDRM_DEBUG=${FAKEDRM_DEBUG:-1} FAKEDRM_OFFSCREEN=${FAKEDRM_OFFSCREEN:-0} LD_PRELOAD="$PRELOAD" \
   /usr/bin/surface-manager $ARGS > "$OUT/surface-manager.out" 2>&1 &
SMP=$!
# ready once its Wayland socket is there (at most 10 s), plus 2 s to see that it stays up
n=0; while [ $n -lt 10 ] && [ ! -S $MNT/tmp/xdg/wayland-0 ] && kill -0 $SMP 2>/dev/null; do sleep 1; n=$((n+1)); done; sleep 2
alive=no; kill -0 $SMP 2>/dev/null && alive=yes
echo "surface-manager alive: $alive (socket after ${n} s)"
ls -la $MNT/tmp/xdg/

if [ $alive = yes ]; then
  WD="sh $HERE/w26env.sh run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0"
  $WD timeout 5 /usr/bin/weston-info 2>&1 | grep -E 'interface:' > "$OUT/globals.txt"
  echo "globals: $(wc -l < "$OUT/globals.txt")"
  CLIENT=${CLIENT:-$( [ "$MODE" = exclusive ] && echo qmlwin || echo none )}
  CPRE="/usr/lib/libw26c1shim.so /usr/lib/libeglcompat.so /mnt/c1lib/libwayland-egl.so.0"
  if [ "$CLIENT" = sam ]; then
    $WD timeout ${PROTO_SECS:-150} /usr/bin/weston-debug proto > "$OUT/proto.txt" 2>&1 &   # protocol trace from before boot (home is launched by bootd)
    sleep 1
    echo "--- starting core services"
    sh "$HERE/w26svc.sh" "$OUT"
    for c in SAM bootManager sam bootd; do $WD /usr/bin/PmLogCtl set $c debug >> "$OUT/pmlogctl.out" 2>&1; done
    p0=$(sh -c 'echo $$'); sleep 2; p1=$(sh -c 'echo $$'); echo "host process spawn rate: $(( (p1 - p0 + 32768) % 32768 / 2 ))/s, load: $(cut -d' ' -f1-3 /proc/loadavg)"
    $WD timeout 30 /usr/bin/luna-send -n 1 -w 25000 -f luna://com.webos.applicationManager/running '{}' > "$OUT/sam-running.out" 2>&1; echo "luna-send rc=$?"
    echo "sam running(): $(head -c 300 "$OUT/sam-running.out" | tr '\n' ' ')"
    $WD timeout 8 /usr/bin/luna-send -n 1 -w 6000 -f luna://com.webos.bootManager/getBootStatus '{}' > "$OUT/bootd-status.out" 2>&1
    echo "bootd getBootStatus(): $(head -c 400 "$OUT/bootd-status.out" | tr '\n' ' ')"
    # sam's view of its prerequisites (pending requests are queued until they are met)
    $WD /bin/sh -c 'grep -E " sam .*(PREREQ|Prereq|prereq|BOOT|CONFIG|READY|ready|SCAN)" /tmp/var/log/dbg-log | tail -20' > "$OUT/sam-prereq.txt" 2>&1
    # apps to launch through sam, in order. Home is NOT launched here: bootd launches it with {"boot":true};
    # a launch with empty params makes home an "idle" launch that draws nothing.
    : > "$OUT/launch.out"
    for app in ${LAUNCH:-com.webos.app.starfish_flutter_systemui}; do
      echo "--- asking sam to launch $app"
      $WD timeout 40 /usr/bin/luna-send -n 1 -w 35000 -f luna://com.webos.applicationManager/launch \
          "{\"id\":\"$app\"}" >> "$OUT/launch.out" 2>&1
      tail -4 "$OUT/launch.out" | tr '\n' ' '; echo
      sleep ${LAUNCH_GAP:-8}
    done
    sleep 5
    echo "bootd signals at end: $($WD timeout 20 /usr/bin/luna-send -n 1 -w 15000 luna://com.webos.bootManager/getBootStatus '{}' 2>&1 | tr -d ' \n' | grep -oE '"signals":\{[^}]*\}')"
    for p in $(ls /proc | grep -E '^[0-9]+$'); do [ "$(readlink /proc/$p/root 2>/dev/null)" = "$MNT" ] && echo "$p $(tr '\0' ' ' < /proc/$p/cmdline | cut -c1-150)"; done > "$OUT/chroot-ps.txt"
    echo "flutter-client running: $(grep -c flutter-client "$OUT/chroot-ps.txt")"
    echo "chroot processes: $(wc -l < "$OUT/chroot-ps.txt")"
    # latest composed frame (libeglcompat keeps it while the request file exists)
    $WD /bin/sh -c 'rm -f /tmp/eglcompat-shot.req; cat /tmp/eglcompat-shot.txt' > "$OUT/screenshot.txt" 2>&1
    $WD /bin/sh -c 'cat /tmp/eglcompat-shot.rgba' > "$OUT/screenshot.rgba" 2>/dev/null
    echo "screenshot: $(wc -c < "$OUT/screenshot.rgba") bytes, size $(head -1 "$OUT/screenshot.txt")"
    $WD timeout 4 /usr/bin/weston-debug scene-graph > "$OUT/scene.txt" 2>&1
    $WD timeout 3 /usr/bin/weston-debug timeline > "$OUT/timeline.txt" 2>&1
    echo "repaints in 3s: $(grep -c repaint_posted "$OUT/timeline.txt")"
    # chroot /var/log -> /tmp/var/log (chroot tmpfs); read it from inside, NOT via the host path
    $WD cat /tmp/var/log/messages > "$OUT/w26-messages.log" 2>&1
    echo "webOS 26 log lines: $(wc -l < "$OUT/w26-messages.log")"
    $WD /usr/bin/luna-send -n 1 -w 3000 luna://com.webos.service.config/getConfigs '{"configNames":["tv.model.supportDvrReady","tv.model.*"]}' 2>&1 | head -c 1500 > "$OUT/configs-end.txt"
    for q in '{"category":"general","keys":["homeAutoLaunch"]}' '{"keys":["localeInfo"]}' '{"category":"option","keys":["country"]}'; do
      echo "getSystemSettings $q -> $($WD timeout 15 /usr/bin/luna-send -n 1 -w 12000 luna://com.webos.settingsservice/getSystemSettings "$q" 2>&1 | head -c 400)"
    done > "$OUT/settings-probe.txt"
    $WD timeout 15 /usr/bin/luna-send -n 1 -w 12000 luna://com.webos.service.db/find '{"query":{"from":"com.webos.settings.default:1","limit":2}}' 2>&1 | head -c 600 >> "$OUT/settings-probe.txt"
    $WD /bin/sh -c 'ls -la /var/luna/preferences/; for f in general option; do echo "== $f"; head -c 600 /var/luna/preferences/$f; echo; done' > "$OUT/prefs-end.txt" 2>&1
    $WD /bin/sh -c 'cat /tmp/eglcompat-gl.log' > "$OUT/gl.log" 2>&1
    $WD /bin/sh -c 'cat /tmp/eglcompat-shot.log' > "$OUT/shot.log" 2>&1
    $WD /bin/sh -c 'cat /tmp/eglcompat-shot-best.rgba' > "$OUT/screenshot-best.rgba" 2>/dev/null
    mkdir -p "$OUT/w26-logs"; $WD /bin/sh -c 'cd /tmp/var/log && tar cf - --exclude=messages* . 2>/dev/null' | tar xf - -C "$OUT/w26-logs" 2>/dev/null
    echo "chroot logs: $(ls "$OUT/w26-logs" | tr '\n' ' ')"
  fi
  if [ "$CLIENT" = systemui ]; then
    APP=com.webos.app.starfish_flutter_systemui
    mkdir -p $MNT/home/root/.cache $MNT/home/root/.data $MNT/home/root/.download
    $WD timeout 12 /usr/bin/weston-debug proto > "$OUT/proto-start.txt" 2>&1 &
    sleep 1
    echo "--- starting Flutter system UI ($APP)"
    $WD HOME=/home/root LD_PRELOAD="$CPRE" \
        /usr/bin/flutter-client -g ${FLUTTER_DISPLAY:-wayland} -i $APP -b /usr/palm/applications/$APP/ -f -p '{}' \
        > "$OUT/client.out" 2>&1 &
    CP=$!
    sleep 10
    echo "flutter-client alive at 10s: $(kill -0 $CP 2>/dev/null && echo yes || echo no)"
    $WD timeout 4 /usr/bin/weston-debug scene-graph > "$OUT/scene.txt" 2>&1
    $WD timeout 3 /usr/bin/weston-debug timeline > "$OUT/timeline.txt" 2>&1
    echo "repaints in 3s: $(grep -c repaint_posted "$OUT/timeline.txt")"
  fi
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
  if [ "${W26_SESSION:-0}" = 1 ]; then
    # session mode (takeover): run until the compositor dies, a STOP file appears on the stick, or SESSION_MAX
    # seconds pass (default 6 h). Cleanup then restores the C1 UI, exactly as for a timed run.
    echo "session mode: touch $HERE/STOP to end it"; rm -f "$HERE/STOP"
    t=0; while kill -0 $SMP 2>/dev/null && [ ! -e "$HERE/STOP" ] && [ $t -lt ${SESSION_MAX:-21600} ]; do sleep 5; t=$((t+5)); done
    echo "session ended after ${t}s (stop file: $([ -e "$HERE/STOP" ] && echo yes || echo no), compositor alive: $(kill -0 $SMP 2>/dev/null && echo yes || echo no))"
  else
    sleep $((SECS-10)) 2>/dev/null
  fi
  echo "surface-manager alive at end: $(kill -0 $SMP 2>/dev/null && echo yes || echo no)"
fi
kill $SMP 2>/dev/null; wait $SMP; echo "surface-manager rc=$?"; SMP=
echo "--- fakedrm summary:"; grep fakedrm "$OUT/surface-manager.out" | grep -vE 'PageFlip|HandleEvent|lock_front|AddFB|RmFB' | head -60
echo "--- flips: $(grep -c PageFlip "$OUT/surface-manager.out")"
echo "--- crash info:"; grep -E 'PC:|LR:|Segm|Abort|Assert' "$OUT/surface-manager.out" | head
