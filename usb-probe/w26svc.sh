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
GFX="$SHIM /usr/lib/libeglcompat.so /mnt/c1lib/libwayland-egl.so.0 /usr/lib/libw26es.so"   # libw26es: streaming video, see src/eswrap.c

T0=$(cut -d. -f1 /proc/uptime)
at() { echo "[+$(( $(cut -d. -f1 /proc/uptime) - T0 )) s] $*"; }   # time since this script started, to see what is slow

# svc <name> <wait-seconds> <env/cmd...>; wait 0: start it and go on, check it later with "alive"
svc() {
  name=$1; wait=$2; shift 2
  $RUN "$@" > "$OUT/svc-$name.out" 2>&1 &
  eval "PID_$(echo $name | tr -c 'a-zA-Z0-9\n' _)=$!"
  [ "$wait" = 0 ] || alive "$wait" "$name"
}
alive() {  # alive <wait-seconds> <name...>
  sleep "$1"; shift
  for name; do
    eval "pid=\$PID_$(echo $name | tr -c 'a-zA-Z0-9\n' _)"
    if kill -0 $pid 2>/dev/null; then at "svc $name: running"; else wait $pid; at "svc $name: EXITED rc=$?"; tail -5 "$OUT/svc-$name.out" | sed 's/^/    /'; fi
  done
}
oneshot() {  # oneshot <name> <cmd...>
  name=$1; shift
  $RUN "$@" > "$OUT/svc-$name.out" 2>&1; at "oneshot $name: rc=$?"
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
# W26_DEBUG_CTX="ctxA ctxB": PmLog contexts logged at debug level from process start
if [ -n "$W26_DEBUG_CTX" ]; then
  { printf '{ "contexts" : ['; sep=; for c in $W26_DEBUG_CTX; do printf '%s{ "name" : "%s", "level" : "debug" }' "$sep" "$c"; sep=,; done; printf '] }\n'; } > "$MNT/etc/pmlog.d/zz-w26-debug.conf"
fi
svc pmlogd 1 /usr/sbin/PmLogDaemon
# Settings cache files (locale, EULA state, general, option, ...) from the C1, each with its .md5 sidecar
# (SettingsService deletes cache files whose checksum is missing or wrong). Copied into the chroot's RAM
# overlay only. Never copied: webos_rsa (private key), systemprefs.db, devmode_enabled, ran-firstuse.
if [ "${W26_C1PREFS:-1}" = 1 ]; then
  n=0; for f in localeInfo eula general option other network lock time sound picture caption channel hotelMode lgchannels twinTv environmentCondition; do
    [ -f /var/luna/preferences/$f ] || continue
    cp /var/luna/preferences/$f "$MNT/var/luna/preferences/$f" && n=$((n+1))
    [ -f /var/luna/preferences/$f.md5 ] && cp /var/luna/preferences/$f.md5 "$MNT/var/luna/preferences/$f.md5"
  done; echo "settings cache: $n files copied from the C1"
fi
# Model/factory options (tv.model.*): normally written by lowlevelstorage from raw flash, which we don't run.
# Copy the C1's already-generated copy from RAM (read-only on the host side) into the chroot's /var/run.
mkdir -p "$MNT/tmp/var/run/tvconfig/lls" && cp -a /var/run/tvconfig/lls/. "$MNT/tmp/var/run/tvconfig/lls/" && \
  echo "tvconfig/lls: $(ls "$MNT/tmp/var/run/tvconfig/lls" | wc -l) files copied from the C1"
# The C1's factory data predates tv.model.supportLAN; the network page draws nothing (black) until it has a value.
FDB="$MNT/tmp/var/run/tvconfig/lls/factorydb.json"
grep -q '"supportLAN"' "$FDB" || sed -i 's/"tv\.model":{/"tv.model":{"supportLAN":true,/' "$FDB"
# Same for TVManufacturer: sdx (user agreements, store data) retries for ever while it is missing. Value from LG's rootfs.
grep -q '"TVManufacturer"' "$FDB" || sed -i 's/"tv\.model":{/"tv.model":{"TVManufacturer":"LG Electronics",/' "$FDB"
echo "supportLAN: $(grep -oE '"supportLAN":[a-z]+' "$FDB")"
oneshot nyx-option-gen /usr/bin/nyx-option-gen -A
oneshot hw-option-gen /usr/bin/hw-option-gen -A
# systemprofile picks the device layer from (machine o22, displayType, ddrSize, panelResolution, tunerless): the
# C1 reports ddrSize 3G, which no o22 device has (2.5G), so no device layer loaded ("device":"") and home's profile
# was missing. Report the o22 values for the profile lookup.
HWJ="$MNT/tmp/var/run/tvconfig/hwoption/tv.hw.json"
if [ -f "$HWJ" ]; then
  sed -i -e 's/"ddrSize":"[^"]*"/"ddrSize":"2.5G"/' -e 's/"displayType":"[^"]*"/"displayType":"OLED"/' "$HWJ"
  grep -q '"ddrSize"' "$HWJ" || sed -i 's/{"tv.hw":{/{"tv.hw":{"ddrSize":"2.5G",/' "$HWJ"
  grep -q '"displayType"' "$HWJ" || sed -i 's/{"tv.hw":{/{"tv.hw":{"displayType":"OLED",/' "$HWJ"
  echo "tv.hw.json: $(grep -oE '"(ddrSize|displayType|panelResolution)":"[^"]*"' "$HWJ" | tr '\n' ' ')"
fi
svc configd 2 LD_PRELOAD="$SYSTRIM:$SHIM" WEBOS_TARGET_DISTRO_VARIANT=normal /usr/sbin/configd
svc systemprofile 2 LD_PRELOAD="$SHIM" /usr/sbin/systemprofile
# epgdb (TV guide) is needed too: configurator registers kinds in it and never answers while it is missing, which cost
# 2 x 50 s on every start.
svc db8-maindb 0 LD_PRELOAD="/usr/lib/libjemalloc_mt.so.0:/lib/libpthread.so.0:$SHIM" /usr/sbin/mojodb-luna -c /etc/palm/db8/maindb.conf
# accountdb (SettingsService registers a kind there and waits for it) and tempdb; both under /var/db in RAM
svc db8-accountdb 0 LD_PRELOAD="/usr/lib/libjemalloc_mt.so.0:/lib/libpthread.so.0:$SHIM" /usr/sbin/mojodb-luna -c /etc/palm/db8/accountdb.conf
svc db8-tempdb 0 LD_PRELOAD="/usr/lib/libjemalloc_mt.so.0:/lib/libpthread.so.0:$SHIM" /usr/sbin/mojodb-luna -c /etc/palm/db8/tempdb.conf
svc db8-epgdb 0 LD_PRELOAD="/usr/lib/libjemalloc_mt.so.0:/lib/libpthread.so.0:$SHIM" /usr/sbin/mojodb-luna -c /etc/palm/db8/epgdb.conf
alive 3 db8-maindb db8-accountdb db8-tempdb db8-epgdb
# register db8 kinds/permissions (configurator is bus-activated), as configurator-db8.service does
oneshot configurator-dbkinds timeout 30 /usr/bin/luna-send -n 1 -w 25000 -f palm://com.palm.configurator/run '{"types":["dbkinds","filecache"]}'
oneshot configurator-dbperms timeout 30 /usr/bin/luna-send -n 1 -w 25000 -f palm://com.palm.configurator/run '{"types":["dbpermissions"]}'
for n in dbkinds dbperms; do [ -s "$OUT/svc-configurator-$n.out" ] || echo "configurator $n: NO ANSWER (one of its databases is not running?)"; done
# fake power service (reports "Active", never touches hardware) under the real tvpowerd path/role
# fake memory manager (approves memory requests; the real memchute writes cgroups and kills processes)
# fake service manager (sam asks it to start an app's prerequisite services before launching)
# fake devicereset (factory-reset service: queries answered, resets ignored; replaces the real binary in the overlay)
# fake utp.boot (bootd's boot-input request; no tuner access)
for n in tvpowerd memchute servicemanager devicereset utp-dvb webos-connman-adapter factorymanager sdx umediaserver videooutputd; do cp "$MNT/usr/bin/fakesvc" "$MNT/usr/sbin/$n" && chmod 755 "$MNT/usr/sbin/$n"; done
svc tvpower 0 /usr/sbin/tvpowerd
svc memorymanager 0 /usr/sbin/memchute
svc servicemanager 0 /usr/sbin/servicemanager
svc devicereset 0 /usr/sbin/devicereset
svc utp-boot 0 /usr/sbin/utp-dvb
svc videooutput 0 W26_MEDIA_TRACE=${W26_MEDIA_TRACE:-0} /usr/sbin/videooutputd
alive 1 tvpower memorymanager servicemanager devicereset utp-boot videooutput
# network: webOS 26's connectionmanager/wifi calls go to the C1's own network service (src/netbridge.c).
# W26_NET_RW=1 (default only in exclusive runs) allows changes: connecting really switches the TV's Wi-Fi.
W26_NET_RW=${W26_NET_RW:-0} "$HERE/bin/netbridge" $MNT /usr/sbin/webos-connman-adapter PATH=/usr/bin:/bin:/usr/sbin:/sbin \
  LD_PRELOAD=$SHIM > "$OUT/svc-network.out" 2>&1 &
NETPID=$!
# factorymanager: model name. sdx: LG's server client (user agreements, store), answered by the C1's signed-in one.
# umediaserver: video plays on the C1's hardware decoder.
for n in factorymanager sdx umediaserver; do
  "$HERE/bin/netbridge" $MNT /usr/sbin/$n PATH=/usr/bin:/bin:/usr/sbin:/sbin LD_PRELOAD=$SHIM W26_COUNTRY=${W26_COUNTRY:-AUS} XDG_RUNTIME_DIR=/tmp/xdg WAYLAND_DISPLAY=wayland-0 > "$OUT/svc-$n.out" 2>&1 &
done
sleep 2; grep -h registered "$OUT/svc-factorymanager.out" "$OUT/svc-sdx.out" "$OUT/svc-umediaserver.out"; kill -0 $NETPID 2>/dev/null && echo "svc network: running" || { echo "svc network: EXITED"; tail -5 "$OUT/svc-network.out"; }
svc settings 3 LD_PRELOAD="$SYSTRIM:$SHIM" /usr/sbin/SettingsService
# country (W26_COUNTRY, default the C1's: Australia) - selects LG's per-country app lists and services
C3=${W26_COUNTRY:-AUS}; C2=${W26_COUNTRY2:-AU}; CG=${W26_COUNTRY_GROUP:-AJ}
oneshot set-country timeout 30 /usr/bin/luna-send -n 1 -w 25000 luna://com.webos.settingsservice/setSystemSettings \
  "{\"category\":\"option\",\"settings\":{\"country\":\"$C3\",\"countryGroup\":\"$CG\",\"smartServiceCountryCode2\":\"$C2\",\"smartServiceCountryCode3\":\"$C3\",\"localeCountryGroup\":\"langSel$CG\"}}"
# W26_SKIP_GUIDE=1: mark the home screen's first-run guide as seen (background runs cannot close it)
[ "${W26_SKIP_GUIDE:-0}" = 1 ] && oneshot skip-guide timeout 30 /usr/bin/luna-send -n 1 -w 25000 luna://com.webos.settingsservice/setSystemSettings '{"category":"other","settings":{"homeAppLaunched":"on","homeQuickGuideLaunched":"on"}}'
# W26_QS_SETTINGS=1: the home gear launches com.webos.app.quicksettings (Flutter panel), which composites but draws nothing here.
# Make that app id a clone of the web Settings app (same files linked in, id changed) so the gear opens real Settings.
# Chroot only; needs W26_WAM=1. Must come before sam, which reads every appinfo.json once at start.
if [ "${W26_QS_SETTINGS:-0}" = 1 ]; then
  # (the overlay cannot delete lower-layer files on this kernel, so bind-mount a clone dir over the app dir instead)
  QS="$MNT/usr/palm/applications/com.webos.app.quicksettings"; ST="$MNT/usr/palm/applications/com.palm.app.settings"; CL="$MNT/tmp/qs-clone"
  rm -rf "$CL"; mkdir -p "$CL"
  for f in "$ST"/*; do b=$(basename "$f"); [ "$b" = appinfo.json ] || ln -s "/usr/palm/applications/com.palm.app.settings/$b" "$CL/$b"; done
  sed 's/"id": *"com.palm.app.settings"/"id": "com.webos.app.quicksettings"/' "$ST/appinfo.json" > "$CL/appinfo.json"
  mount --bind "$CL" "$QS" && echo "quicksettings -> settings clone: $(ls "$QS" | wc -l) entries, $(grep -c '"com.webos.app.quicksettings"' "$QS/appinfo.json") id line"
fi
# LG's jailer (sandbox for native apps such as the browser): its lock/jail dirs, and the shared dirs its config insists on.
mkdir -p -m 755 $MNT/var/palm/data $MNT/var/palm/jail
for p in /dev/input /mnt/lg/cmn_data/admanager/cache /mnt/lg/cmn_data/ssobj /mnt/lg/res/lglib \
         /mnt/lg/wee/ui_l10n_B/usr/share/localization /run/udev /usr/plugins /var/log/crashd /var/run/pulse; do
  chroot $MNT /bin/sh -c "[ -e $p ] || mkdir -p $p"
done
# the C1's GL library must be visible inside the jail too
J=$MNT/etc/jail_native_builtin.conf
grep -q c1lib $J || { awk '{print} /^mkdir \/mnt$/ && !d {print "mount ro /mnt/c1lib"; d=1}' $J > $MNT/tmp/jail.conf && cat $MNT/tmp/jail.conf > $J; }
echo "jail: $(grep -c c1lib $J) c1lib line"
svc bootd 2 LD_PRELOAD="$SHIM" /usr/sbin/bootd
svc sam 4 LD_PRELOAD="$SYSTRIM $GFX" /usr/sbin/sam
# home screen data (app row, cards); static service, so the hub never starts it on demand
svc homelaunchpoints 2 LD_PRELOAD="$SYSTRIM" /usr/sbin/homelaunchpoints
# W26_WAM=1: WebAppMgr (embedded Chromium) - runs the web apps (Settings, store, most others). LG's own launch script.
# Needs the compositor (already up); uses the same GL/wayland shims as sam.
if [ "${W26_WAM:-0}" = 1 ]; then
  mkdir -p "$MNT/var/lib/wam" "$MNT/tmp/var/log"
  # WebAppMgr drops to user "wam"; let it reach the compositor socket and the shared runtime dir
  $RUN /bin/sh -c 'chmod 777 /tmp/xdg; chmod 777 /tmp/xdg/wayland-0 2>/dev/null; ls -la /tmp/xdg | head' > "$OUT/svc-wam-perms.out" 2>&1
  svc webappmgr ${W26_WAM_WAIT:-3} LD_PRELOAD="$SYSTRIM $GFX" EGL_PLATFORM=wayland LS_ENABLE_UTF8=1 /bin/sh /etc/systemd/system/scripts/webapp-mgr.sh
fi
$RUN timeout 5 /usr/sbin/ls-monitor -l > "$OUT/bus-services.txt" 2>&1
at "services on the bus: $(grep -cE 'com\.' "$OUT/bus-services.txt")"
grep -oE 'com\.(webos|palm|lge)\.[A-Za-z0-9_.]+' "$OUT/bus-services.txt" | sort -u | tr '\n' ' '; echo
