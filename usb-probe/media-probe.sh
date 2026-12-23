# Runs on the C1 (not in the chroot): plays a silent clip from /tmp/w26-media-test.mp4 through the C1 hardware decoder and
# captures the video layer to /tmp/w26cap-VIDEO.png. Log: /tmp/hw.log. Disconnects and unloads on exit.
exec </dev/null >/tmp/hw.log 2>&1
[ -d /tmp/w26-drm-test.lock ] && { echo busy; echo ALLDONE; exit 1; }
F=/tmp/w26-media-test.mp4; X=luna://com.webos.media; V=luna://com.webos.service.videooutput; A=com.webos.app.w26test
s() { luna-send -n 1 -w 8000 "$@" | tr -d '\n'; echo; }
st() { s $V/getStatus '{}' | grep -oE '"connected":[a-z]*|"connectedSource":"[^"]*"|"context":"[^"]*"|"fullScreen":[a-z]*|"displayOutput":\{[^}]*\}' | head -5 | tr '\n' ' '; echo; }
fin() {
  echo "disconnect: $(s $V/disconnect "{\"sink\":\"MAIN\",\"context\":\"$id\"}")"
  echo "unregister: $(s $V/unregister "{\"context\":\"$id\"}")"
  echo "unload: $(s $X/unload "{\"mediaId\":\"$id\"}")"
  kill $SP $RP 2>/dev/null; rm -f $F /tmp/hw.ev; sleep 1; echo "after: $(st)"; echo ALLDONE
}
echo "before: $(st)"
echo "methods: $(ls-monitor -i com.webos.service.videooutput 2>/dev/null | grep -oE '^ *"[^"]+":' | tr -d ' ":\n' | cut -c1-900)"
id=$(s $X/load "{\"uri\":\"file://$F\",\"type\":\"media\",\"payload\":{\"option\":{\"appId\":\"$A\"}}}" | grep -oE '"mediaId": *"[^"]*"' | cut -d'"' -f4); [ -n "$id" ] || { echo noload; rm -f $F; echo ALLDONE; exit 1; }
trap fin EXIT
luna-send -i $X/subscribe "{\"mediaId\":\"$id\"}" > /tmp/hw.ev 2>&1 & SP=$!
luna-send -i $V/register "{\"context\":\"$id\",\"appId\":\"$A\",\"subscribe\":true}" > /tmp/hw.reg 2>&1 & RP=$!
sleep 2; p=$(grep -oE '"vdec_ch":[0-9]+' /tmp/hw.ev | head -1 | cut -d: -f2); echo "port $p; register: $(head -c 300 /tmp/hw.reg | tr '\n' ' ')"
echo "connect: $(s $V/connect "{\"outputMode\":\"DISPLAY\",\"sink\":\"MAIN\",\"source\":\"VDEC\",\"sourcePort\":${p:-0},\"appId\":\"$A\",\"context\":\"$id\"}")"
echo "videodata: $(s $V/setVideoData "{\"sink\":\"MAIN\",\"contentType\":\"media\",\"frameRate\":30,\"width\":1920,\"height\":1080,\"scanType\":\"progressive\",\"context\":\"$id\"}")"
echo "window: $(s $V/display/setDisplayWindow "{\"sink\":\"MAIN\",\"fullScreen\":true,\"displayOutput\":{\"x\":0,\"y\":0,\"width\":1920,\"height\":1080},\"context\":\"$id\"}")"
echo "play: $(s $X/play "{\"mediaId\":\"$id\"}")"; sleep 3; echo "during: $(st)"
for m in VIDEO DISPLAY; do echo "capture $m: $(s luna://com.webos.service.capture/executeOneShot "{\"path\":\"/tmp/w26cap-$m.png\",\"method\":\"$m\",\"width\":960,\"height\":540,\"format\":\"PNG\"}")"; done
