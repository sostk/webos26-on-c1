#!/bin/sh
# USB-triggered takeover: start webOS 26 on this C1 only when the webOS 26 stick is plugged in and enabled.
# Designed to be called from a Homebrew Channel startup hook (root, at boot). NOT installed by anything here.
#   Enable:   create  <stick>/webos26-takeover.enable      Disable: delete it (or pull the stick)
#   Stop now: touch   <stick>/webos26-probe/STOP           (session ends, C1 UI is restored)
# Safety: nothing is written to the TV's flash; webOS 26 runs from the stick and RAM; a reboot returns to
# webOS 6; no bootloader/kernel changes. If webOS 26 or its compositor dies, drm-test.sh's cleanup restarts the C1 UI.
LOG=/tmp/w26-takeover.log
exec >>"$LOG" 2>&1
echo "### takeover check $(date)"
STICK=""
for d in /tmp/usb/*/*; do
  [ -f "$d/webos26-takeover.enable" ] && [ -f "$d/webos26-probe/drm-test.sh" ] && { STICK=$d; break; }
done
[ -n "$STICK" ] || { echo "no enabled webOS 26 stick; leaving webOS 6 alone"; exit 0; }
P="$STICK/webos26-probe"
echo "stick: $STICK"
# let the C1 UI come all the way up first, so a failed takeover falls back to a working UI
n=0; while [ $n -lt 120 ]; do
  [ "$(systemctl is-active surface-manager-daemon.service)" = active ] && [ "$(systemctl is-active sam.service)" = active ] && break
  sleep 2; n=$((n+2))
done
sleep ${TAKEOVER_DELAY:-45}
[ -f "$STICK/webos26-takeover.enable" ] || { echo "enable file gone, aborting"; exit 0; }
[ -f "$STICK/webos26-persist.ext4" ] && export W26_PERSIST="$STICK/webos26-persist.ext4"
export W26_SKIP_GUIDE=${W26_SKIP_GUIDE:-1} W26_WAM=${W26_WAM:-1} W26_QS_SETTINGS=${W26_QS_SETTINGS:-1} W26_SESSION=1 CLIENT=sam
cd "$P" && exec sh ./drm-test.sh exclusive
