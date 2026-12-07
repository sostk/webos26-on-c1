#!/bin/sh
# Start the core webOS 26 services inside the chroot (w26env.sh must be up), in systemd dependency order.
#   sh w26svc.sh <outdir>
# Each service's stdout/stderr goes to <outdir>/svc-<name>.out. Skipped on purpose:
#   lowlevelstorage  (opens raw flash partitions /dev/mmcblk0p*; the safe /dev doesn't have them anyway)
#   mount-readonly-volatile (mounts LG partitions from fstab)
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-/tmp}
MNT=/tmp/w26
RUN="sh $HERE/w26env.sh run XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 HOME=/home/root"
SYSTRIM=/usr/lib/libsystrim.so.3
SHIM=/usr/lib/libw26c1shim.so
GFX="$SHIM /usr/lib/libeglcompat.so /mnt/c1lib/libwayland-egl.so.0"

svc() {  # svc <name> <wait-seconds> <env/cmd...>
  name=$1; wait=$2; shift 2
  $RUN "$@" > "$OUT/svc-$name.out" 2>&1 &
  eval "PID_$(echo $name | tr -c 'a-zA-Z0-9\n' _)=$!"
  sleep "$wait"
  if kill -0 $! 2>/dev/null; then echo "svc $name: running"; else wait $!; echo "svc $name: EXITED rc=$?"; tail -5 "$OUT/svc-$name.out" | sed 's/^/    /'; fi
}
oneshot() {  # oneshot <name> <cmd...>
  name=$1; shift
  $RUN "$@" > "$OUT/svc-$name.out" 2>&1; echo "oneshot $name: rc=$?"
}

mkdir -p $MNT/home/root/.cache $MNT/home/root/.data $MNT/home/root/.download $MNT/tmp/var/run/db8/mountpoints \
         $MNT/var/run/db8/mountpoints $MNT/var/log $MNT/tmp/var/log 2>/dev/null
# sam normally starts apps inside LG's jailer sandbox; jailer_disabled makes it fork them directly.
# ran-firstuse marks first-time setup as done, so bootd does a normal boot (home) instead of the setup wizard.
$RUN /bin/sh -c 'mkdir -p /var/luna/preferences && touch /var/luna/preferences/jailer_disabled /var/luna/preferences/ran-firstuse && ls -la /var/luna/preferences/jailer_disabled' > "$OUT/svc-prefs.out" 2>&1
echo "jailer disabled: $(cat "$OUT/svc-prefs.out" | head -1)"
svc pmlogd 1 /usr/sbin/PmLogDaemon
oneshot nyx-option-gen /usr/bin/nyx-option-gen -A
oneshot hw-option-gen /usr/bin/hw-option-gen -A
svc configd 2 LD_PRELOAD="$SYSTRIM:$SHIM" WEBOS_TARGET_DISTRO_VARIANT=normal /usr/sbin/configd
svc systemprofile 2 LD_PRELOAD="$SHIM" /usr/sbin/systemprofile
svc settings 3 LD_PRELOAD="$SYSTRIM:$SHIM" /usr/sbin/SettingsService
svc db8-maindb 3 LD_PRELOAD="/usr/lib/libjemalloc_mt.so.0:/lib/libpthread.so.0:$SHIM" /usr/sbin/mojodb-luna -c /etc/palm/db8/maindb.conf
# fake power service (reports "Active", never touches hardware) under the real tvpowerd path/role
cp "$MNT/usr/bin/faketvpower" "$MNT/usr/sbin/tvpowerd" && chmod 755 "$MNT/usr/sbin/tvpowerd"
svc tvpower 1 /usr/sbin/tvpowerd
svc bootd 2 LD_PRELOAD="$SHIM" /usr/sbin/bootd
svc sam 4 LD_PRELOAD="$SYSTRIM $GFX" /usr/sbin/sam
$RUN timeout 5 /usr/sbin/ls-monitor -l > "$OUT/bus-services.txt" 2>&1
echo "services on the bus: $(grep -cE 'com\.' "$OUT/bus-services.txt")"
grep -oE 'com\.(webos|palm|lge)\.[A-Za-z0-9_.]+' "$OUT/bus-services.txt" | sort -u | tr '\n' ' '; echo
