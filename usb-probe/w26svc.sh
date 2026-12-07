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
# ran_*data_migration mark the post-upgrade data migration as done (bootd otherwise waits 60 s for them).
# All of these land in the chroot's RAM overlay, not on the TV.
# W26_FIRSTUSE=1: leave first-use pending (bootd emits core-boot-done early and waits for the setup app)
[ "${W26_FIRSTUSE:-0}" = 1 ] && FIRSTUSE_DONE= || FIRSTUSE_DONE=/var/luna/preferences/ran-firstuse
$RUN /bin/sh -c "mkdir -p /var/luna/preferences /mnt/lg/cmn_data/platform_upgrade && touch /var/luna/preferences/jailer_disabled $FIRSTUSE_DONE /mnt/lg/cmn_data/platform_upgrade/ran_data_migration /mnt/lg/cmn_data/platform_upgrade/ran_broadcast_data_migration && ls -la /var/luna/preferences/jailer_disabled" > "$OUT/svc-prefs.out" 2>&1
echo "jailer disabled: $(cat "$OUT/svc-prefs.out" | head -1)"
svc pmlogd 1 /usr/sbin/PmLogDaemon
# Model/factory options (tv.model.*): normally written by lowlevelstorage from raw flash, which we don't run.
# Copy the C1's already-generated copy from RAM (read-only on the host side) into the chroot's /var/run.
mkdir -p "$MNT/tmp/var/run/tvconfig/lls" && cp -a /var/run/tvconfig/lls/. "$MNT/tmp/var/run/tvconfig/lls/" && \
  echo "tvconfig/lls: $(ls "$MNT/tmp/var/run/tvconfig/lls" | wc -l) files copied from the C1"
oneshot nyx-option-gen /usr/bin/nyx-option-gen -A
oneshot hw-option-gen /usr/bin/hw-option-gen -A
svc configd 2 LD_PRELOAD="$SYSTRIM:$SHIM" WEBOS_TARGET_DISTRO_VARIANT=normal /usr/sbin/configd
svc systemprofile 2 LD_PRELOAD="$SHIM" /usr/sbin/systemprofile
svc settings 3 LD_PRELOAD="$SYSTRIM:$SHIM" /usr/sbin/SettingsService
svc db8-maindb 3 LD_PRELOAD="/usr/lib/libjemalloc_mt.so.0:/lib/libpthread.so.0:$SHIM" /usr/sbin/mojodb-luna -c /etc/palm/db8/maindb.conf
# minimal general preferences: no TV input to restore, home screen launches at boot.
# Written after SettingsService/db8 start, because their first-boot reset removes the file.
$RUN /bin/sh -c 'test -s /var/luna/preferences/general || echo "{\"homeAutoLaunch\":\"on\",\"checkHomeAutoLaunchValue\":\"default\",\"lastInputApp\":\"com.webos.app.home\",\"physicalLastInputApp\":\"com.webos.app.home\"}" > /var/luna/preferences/general; cat /var/luna/preferences/general' >> "$OUT/svc-prefs.out" 2>&1
# fake power service (reports "Active", never touches hardware) under the real tvpowerd path/role
# fake memory manager (approves memory requests; the real memchute writes cgroups and kills processes)
# fake service manager (sam asks it to start an app's prerequisite services before launching)
for n in tvpowerd memchute servicemanager; do cp "$MNT/usr/bin/fakesvc" "$MNT/usr/sbin/$n" && chmod 755 "$MNT/usr/sbin/$n"; done
svc tvpower 1 /usr/sbin/tvpowerd
svc memorymanager 1 /usr/sbin/memchute
svc servicemanager 1 /usr/sbin/servicemanager
svc bootd 2 LD_PRELOAD="$SHIM" /usr/sbin/bootd
svc sam 4 LD_PRELOAD="$SYSTRIM $GFX" /usr/sbin/sam
$RUN timeout 5 /usr/sbin/ls-monitor -l > "$OUT/bus-services.txt" 2>&1
echo "services on the bus: $(grep -cE 'com\.' "$OUT/bus-services.txt")"
grep -oE 'com\.(webos|palm|lge)\.[A-Za-z0-9_.]+' "$OUT/bus-services.txt" | sort -u | tr '\n' ' '; echo
