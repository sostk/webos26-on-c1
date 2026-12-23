# webOS 26 on an LG C1, from USB

Runs LG's webOS 26 (taken from LG C2 firmware 43.22.27) on a rooted LG C1 (webOS 6, kernel 4.4) from a USB stick.
Nothing is flashed: webOS 26 runs from the stick and RAM next to the TV's own system, and a restart brings back the normal TV.

![webOS 26 home screen on the C1](docs/images/webos26-home-c1-offscreen.png)

> **Do not install the webOS 26 firmware file on a C1.** It is made for different hardware and could leave the TV unable to start.
> This project only unpacks it. Experimental, for a rooted TV you own, at your own risk. Not affiliated with LG.

**Contents:** [What works](#what-works) · [What you need](#what-you-need) · [1. Download](#1-download-the-firmware) ·
[2. Build](#2-build) · [3. USB stick](#3-create-the-usb-stick) · [4. Run](#4-run-it-on-the-tv) · [Stop](#stopping) ·
[Options](#options) · [Problems](#if-something-goes-wrong)

## What works

| | |
|---|---|
| Home screen, remote control | works |
| Settings, Web Browser | work, after accepting LG's user agreements for the browser |
| Network | uses the C1's own connection |
| Web video, streamed video (H.264, VP9, AV1 at 1080p) | works in test pages; real sites and sound not tested |
| Content Store | opens, but shows "Service is temporarily unavailable" |
| Quick Settings panel | not working, the gear opens the full Settings instead |
| Live TV, HDMI inputs, protected video (Netflix etc.) | not working or not tried |

Details and test results: [docs/FINDINGS.md](docs/FINDINGS.md).

## What you need

- An **LG C1**, rooted, with [Homebrew Channel](https://www.webosbrew.org/) and **SSH** turned on. Only tested on firmware 03.53.45.
- A **USB stick**, 4 GB or bigger. Tested with FAT32.
- A **Linux PC** with about 15 GB free. On Ubuntu 24.04:

```sh
sudo apt install git curl unzip patch squashfs-tools cmake g++ liblzo2-dev libssl-dev zlib1g-dev \
  gcc-arm-linux-gnueabi g++-arm-linux-gnueabi bison gawk gettext texinfo
```

## 1. Download the firmware

LG's firmware is not in this repo. Both files are on <https://tv.slada.sk/>, an unofficial archive of LG firmware.
If a direct link stops working, search the site for the version.

| | webOS 26 | C1 firmware |
|---|---|---|
| Version | **43.22.27** | **03.53.45** |
| Made for | LG C2 (O22), `HE_DTV_W22O_AFABATPU` | LG C1 (O20N), `HE_DTV_W21O_AFABATAA` |
| File | [`ReNEW26@22_O22_43.22.27.zip`](https://tv.slada.sk/mirror2/KR/new/alm401IilEMeV5fSRiZeWg---ReNEW26@22_O22_43.22.27.zip) | [`Software_File(Version_03.53.45).zip`](<https://tv.slada.sk/mirror2/US/new/0FzjBFu1qX7l9PU4lJJw---Software_File(Version_03.53.45).zip>) |
| Size | 1.7 GB | 1.5 GB |
| Needed for | everything | streamed video only |

The build script checks that both are exactly these versions. The file names don't matter.

## 2. Build

```sh
git clone https://github.com/sostk/webos26-on-c1.git
cd webos26-on-c1
./make-firmware.sh ~/Downloads/webos26.zip ~/Downloads/c1.zip    # use your own file names; the second is optional
```

This unpacks the firmware, builds a C library that works on the C1's older kernel, and puts everything for the stick in
`usb-probe/`. If it stops, fix the problem and run it again: finished steps are skipped.

## 3. Create the USB stick

Format the stick as FAT32 if it isn't already (this erases it). Then, with the stick mounted on the PC:

```sh
STICK=/media/$USER/MYSTICK        # change to where your stick is mounted
mkdir -p "$STICK/webos26-probe"
cp -r usb-probe/*.sh usb-probe/bin usb-probe/qml usb-probe/webos26-rootfs-k44.sqfs* \
  usb-probe/webos26-otncabi-lzo.sqfs usb-probe/webos26-appackage-lzo.sqfs "$STICK/webos26-probe/"
(cd "$STICK/webos26-probe" && sha256sum -c webos26-rootfs-k44.sqfs.sha256)    # should say OK
sync
```

Eject the stick safely. It should look like this:

```
webos26-probe/
├── drm-test.sh, w26env.sh, w26svc.sh, c1role.sh, ...
├── bin/   qml/
├── webos26-rootfs-k44.sqfs       (about 1.7 GB)
├── webos26-otncabi-lzo.sqfs      (browser, store)
└── webos26-appackage-lzo.sqfs    (other LG apps)
```

## 4. Run it on the TV

Plug the stick into the TV, turn the TV on, and connect from the PC:

```sh
ssh root@TV-IP-ADDRESS
ls -d /tmp/usb/*/*/webos26-probe     # find the stick, usually /tmp/usb/sda/sda1/webos26-probe
cd /tmp/usb/sda/sda1/webos26-probe
```

**Try it in the background first.** The normal TV picture stays on:

```sh
W26_WAM=1 CLIENT=sam SECS=60 sh drm-test.sh diag
```

It prints nothing and takes about 4 minutes. Then look at the log: `tail -30 "$(ls -d drm-diag-* | tail -1)/run.log"`.
The end should say `surface-manager alive at end: yes` and `down: all unmounted`.

**Then run it on the screen**, here for up to 30 minutes:

```sh
W26_WAM=1 W26_QS_SETTINGS=1 W26_SKIP_GUIDE=1 W26_NET_RW=0 W26_SESSION=1 SESSION_MAX=1800 CLIENT=sam \
  nohup sh drm-test.sh exclusive >/dev/null 2>&1 </dev/null &
```

The normal TV interface stops and webOS 26 starts. **Allow 3 to 4 minutes** for everything to load; the screen can be black
for part of that. Then use the remote as usual. You can close the SSH window.

For streamed video, add `W26_STREAM=1` at the front. This gives the video helper a temporary permission on the TV's own
system, kept in RAM and removed when the session ends.

## Stopping

```sh
touch /tmp/usb/sda/sda1/webos26-probe/STOP
```

The session also ends by itself after `SESSION_MAX` seconds (6 hours if not set). The normal TV interface then comes back.
**Don't pull the stick out while webOS 26 is running.**

## Options

Put these in front of `sh drm-test.sh`:

| Option | What it does |
|---|---|
| `CLIENT=sam` | start the full webOS 26 system (otherwise only a test picture or nothing) |
| `W26_SESSION=1` | keep running until stopped |
| `SESSION_MAX=1800` | longest session, in seconds |
| `SECS=60` | without `W26_SESSION`: how long to keep running after start-up |
| `W26_WAM=1` | web apps, such as Settings and the browser |
| `W26_QS_SETTINGS=1` | the gear on the home screen opens Settings |
| `W26_SKIP_GUIDE=1` | skip the first-run guide |
| `W26_STREAM=1` | streamed video |
| `W26_NET_RW=0` | webOS 26 can see the network but not change it. On-screen runs allow changes unless you set this, and **they change the TV's real Wi-Fi** |
| `W26_COUNTRY=AUS W26_COUNTRY2=AU W26_COUNTRY_GROUP=AJ` | country; Australia is the default |
| `W26_PERSIST=$PWD/webos26-persist.ext4` | keep settings between sessions (experimental). Make the file on the PC with `sh usb-probe/mkpersist.sh` and copy it to the stick. Without it everything is forgotten |

## If something goes wrong

- **Black screen for more than 5 minutes, or frozen:** create the `STOP` file as above. If SSH doesn't answer, unplug the TV
  from the wall for a few seconds; it starts normally again.
- **"already running":** only one run at a time. Stop the other one, or wait for it to finish.
- **Apps missing or "app image missing" in the log:** a `.sqfs` file wasn't copied to the stick.
- **After a crash or a killed run**, clean up with `sh w26env.sh down; sh c1role.sh remove`, or restart the TV.
- **Logs** are in `drm-exclusive-<time>/` and `drm-diag-<time>/` on the stick; start with `run.log`. Check them before sharing:
  `configd.log` contains the TV's serial number.

## For developers

| Path | What |
|---|---|
| `make-firmware.sh` | builds everything for the stick |
| `usb-probe/` | scripts that run on the TV |
| `usb-probe/src/`, `usb-probe/qml/` | sources of the on-TV programs, and test scenes |
| `usb-probe/results/` | logs from early test runs |
| `tools/glibc/` | glibc 2.39 for kernel 4.4, and the script that puts it in the image |
| `docs/FINDINGS.md` | how it all works, what was tried, what is next |

### On-TV programs (usb-probe/src)

| File | Purpose |
|---|---|
| `w26c1shim.c` | gbm stubs, LG luna-service2 compat, Qt 5.12.3↔5.12.12 font-engine forwarders |
| `fakedrm.c` | user-space DRM/KMS + GBM + udev emulation → Weston drm-backend on Mali fbdev |
| `eglcompat.c` | hide `EGL_EXT_platform_base`; retry Wayland-buffer EGLImage import without `PLANE_WL` |
| `fakesvc.c` | stand-in services, role by install name: `tvpowerd` (power "Active", never acts on power requests), `memchute` (memory manager, approves requests, no cgroups/kills), `servicemanager` (prerequisite services "launched") |
| `nullsafe.c` | debug preload: `strlen(NULL)` → 0 (LG compositor logs a NULL string) |
| `qmltest.c` | header-less QML viewer (QQuickView or QQmlApplicationEngine) against webOS 26 Qt |
| `netbridge.c` | runs outside the chroot; passes an allowlist of network, agreements and media calls to the C1's own services |
| `eswrap.c`, `esplayer.c` | streaming (MSE) video: browser-side stand-in for LG's player library, and the C1-side player it talks to |
| `gfxtest.c` | EGL pbuffer and plugin-load probe |
