#!/bin/sh
# c1role.sh add|remove|status: lets bin/esplayer (streaming video helper) sign in to the C1's own bus. With the user's OK (2026-12-23).
# The C1's developer list (/var/luna-service2-dev) is on flash, so a RAM copy is mounted over it; "remove" or a restart undoes it.
HERE=$(cd "$(dirname "$0")" && pwd); D=/var/luna-service2-dev; R=/tmp/w26-ls2dev; N=com.w26.esplayer
exec </dev/null
mounted() { grep -q " $D " /proc/mounts; }
homebrew() { luna-send -n 1 -w 5000 luna://org.webosbrew.hbchannel.service/getConfiguration '{}' 2>/dev/null | grep -q '"returnValue":true' && echo ok || echo NO-ANSWER; }
napps() { luna-send -n 1 -w 8000 luna://com.webos.applicationManager/listApps '{}' 2>/dev/null | grep -oE '"id": *"[^"]*"' | sort -u | wc -l; }
rescan() { ls-control scan-volatile-dirs >/dev/null 2>&1; echo "rescan rc=$?"; sleep 2; }
case "$1" in
add)
  mounted && { echo "already added"; exit 0; }
  E=$(readlink -f "$HERE/bin/esplayer"); [ -x "$E" ] || { echo "no esplayer"; exit 1; }
  echo "before: apps=$(napps) homebrew=$(homebrew)"
  rm -rf $R; mkdir -p $R && cp -a $D/. $R/ || exit 1
  [ "$(ls -R $D | wc -l)" = "$(ls -R $R | wc -l)" ] || { echo "copy incomplete"; rm -rf $R; exit 1; }
  cat > $R/roles.d/$N.json <<X
{ "exeName": "$E", "type": "regular",
  "allowedNames": ["com.webos.rm.client.*", "com.webos.avconnector.*", "com.webos.media.client.*", "com.webos.pipe.avmuteclient.*", "com.webos.subtitle.settings.*", ""],
  "permissions": [
    { "service": "com.webos.rm.client.*", "inbound": ["com.webos.media"], "outbound": ["com.webos.media"] },
    { "service": "com.webos.media.client.*", "inbound": ["com.webos.media"], "outbound": ["com.webos.media"] },
    { "service": "com.webos.avconnector.*", "inbound": ["com.webos.service.videooutput", "com.webos.service.audio"], "outbound": ["com.webos.service.videooutput", "com.webos.service.audio"] },
    { "service": "com.webos.pipe.avmuteclient.*", "inbound": ["com.webos.service.avmutemanager"], "outbound": ["com.webos.service.avmutemanager"] },
    { "service": "com.webos.subtitle.settings.*", "inbound": ["com.webos.settingsservice"], "outbound": ["com.webos.settingsservice"] },
    { "service": "", "outbound": ["com.webos.settingsservice", "com.webos.service.config"] } ] }
X
  echo "{\"id\":\"$N\",\"version\":\"1.0.0\",\"roleFiles\":[\"$D/roles.d/$N.json\"]}" > $R/manifests.d/$N.json
  mount --bind $R $D || { rm -rf $R; exit 1; }
  rescan; echo "after:  apps=$(napps) homebrew=$(homebrew)";;
remove)
  mounted || { echo "not added"; exit 0; }
  umount $D || umount -l $D; mounted && { echo "STILL MOUNTED"; exit 1; }
  rm -rf $R; rescan; echo "removed: apps=$(napps) homebrew=$(homebrew) leftover=$(ls $D/*/ | grep -c $N)";;
*) mounted && echo added || echo "not added";;
esac
