#!/bin/sh
# Bring up the chroot and the core services only (no compositor), then probe one service with debug logging.
#   sh svc-debug.sh [seconds]     -> results in svcdbg-<time>/
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE/svcdbg-$(date +%Y%m%d-%H%M%S); mkdir -p "$OUT"
WD="sh $HERE/w26env.sh run"
trap 'sh "$HERE/w26env.sh" down > "$OUT/down.txt" 2>&1' EXIT INT TERM
sh "$HERE/w26env.sh" up > "$OUT/up.txt" 2>&1 || { cat "$OUT/up.txt"; exit 1; }
sh "$HERE/w26svc.sh" "$OUT" > "$OUT/svc.txt" 2>&1
cat "$OUT/svc.txt" | grep -E 'svc|oneshot|cache|services on'
for c in SettingsService settingsCacheValidator; do $WD /usr/bin/PmLogCtl set $c debug; done > "$OUT/pmlogctl.out" 2>&1
sleep 2
for q in '{"category":"general","keys":["homeAutoLaunch"]}' '{"keys":["localeInfo"]}'; do
  echo "getSystemSettings $q -> $($WD timeout 20 /usr/bin/luna-send -n 1 -w 15000 luna://com.webos.settingsservice/getSystemSettings "$q" 2>&1 | head -c 300)"
done
sleep ${1:-5}
for q in "luna://com.webos.service.homelaunchpoints/listLaunchPoints {}" "luna://com.webos.applicationManager/listLaunchPoints {}"; do
  set -- $q
  r=$($WD timeout 30 /usr/bin/luna-send -n 1 -w 25000 "$1" "$2" 2>&1)
  echo "$1 -> $(echo "$r" | head -c 600)"; echo "   launch points: $(echo "$r" | grep -o '"id":' | wc -l), bytes: $(echo "$r" | wc -c)"
done
$WD /bin/sh -c 'ls /var/luna/preferences; grep -E "SettingsService|settingsCache" /tmp/var/log/dbg-log' > "$OUT/settings-log.txt" 2>&1
echo "settings log lines: $(wc -l < "$OUT/settings-log.txt")"
