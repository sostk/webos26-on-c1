# webOS 26 userland on an LG C1 — findings

Goal: see how far LG's webOS 26 (from a 2022 C2 firmware) runs on a 2021 LG C1 **without installing it**:
loaded from a USB stick into RAM, on the C1's own kernel, nothing written to the TV's flash.

![webOS 26 compositor and a webOS 26 app on the C1](images/webos26-app-on-c1.jpg)

*The C1 screen driven entirely by webOS 26's own compositor (LG Weston + starfish shell) through a
user-space DRM emulation layer, showing a webOS 26 Qt app (2026-12-07, ~60 fps, C1 UI stopped).*

## Hardware / firmware

| | LG C1 (target) | LG C2 (webOS 26 source) |
|---|---|---|
| Firmware | 03.53.45 (webOS 6) | ReNEW26 43.22.27 (webOS 26, platform 11.2.0) |
| SoC | o20n | o22 |
| Kernel | 4.4.84 arm64, 32-bit armv7 soft-float userland | (expects ≥ 5.4) |
| glibc | 2.28 | 2.39 (built with enable-kernel 5.4) |
| Qt | 5.12.3 | 5.12.12 (LG-modified) |
| Compositor | Qt "surface-manager" (QtWayland) | Weston 10.0.2 + LG starfish shell + 19 LG modules |
| System UI | Enact/Qt | Flutter 3.27.3 (`flutter-client`, elinux Wayland embedder) |
| Display | fbdev only (`/dev/fb0` 1920×1080 32bpp, `/dev/fb1`), **no DRM** | DRM/KMS |
| GPU | Mali-G51 (Bifrost r9p0), fbdev winsys, EGL 1.4, GLES 3.2 | Mali with GBM |

Source files (sha256):
- `ReNEW26@22_O22_43.22.27.zip` `54e2c573d1dc4b97ccb421f4aaf998fde746b513273e84cc15e6b22c32caf3f3` (tv.slada.sk)
- `C1_03.53.45.zip` `48f40bcf67dbd4fcf2d15963c62ffe0d627b18618015e79a054a55c394259398`

## Status at a glance

| Layer | State | How |
|---|---|---|
| Userland base (ld.so, busybox, coreutils, Python 3.12, Node 20, systemd tools) | **works** (17/17 probe tests) | glibc 2.39 rebuilt with `--enable-kernel=4.4` |
| luna-service2 bus (`ls-hubd`, `luna-send`, `ls-monitor`) | **works** | runs as-is in the chroot |
| GPU offscreen (EGL pbuffer, GLES) | **works** | C1's own `libmali.so` |
| Qt/QML app full-screen on fbdev (eglfs) | **works** (seen on screen) | webOS 26 Qt eglfs + C1 Mali |
| webOS 26 compositor nested in the C1 compositor | runs, but C1 hides the window after 1–2 s, ~2.5 fps | abandoned |
| **webOS 26 compositor on its real DRM backend** | **works, on screen, ~60 fps** | `libfakedrm.so` (user-space DRM/KMS/GBM → Mali fbdev) |
| webOS 26 app windows (Qt, `webos` shell integration, appId, GPU buffers) | **works, on screen** | `libeglcompat.so` for a Mali import quirk |
| Core services: PmLogDaemon, configd, systemprofile, SettingsService, db8, bootd, sam | **running**, 27 services on the bus | `w26svc.sh` |
| Power, memory manager, service manager | faked (`fakesvc`) | real ones drive power hardware / write cgroups and kill processes / use systemd |
| Model/factory config (`tv.model.*`) | copied from the C1's RAM copy (`/var/run/tvconfig/lls`) | normally written by `lowlevelstorage` from raw flash (not run) |
| Boot sequence (bootd) | `core-boot-done` in first-use mode (`W26_FIRSTUSE=1`); normal mode stops at Live TV (`utp.boot`, no tuner service) | see §4 |
| **sam app launches** | **works**: prerequisites met, full app scan, native Flutter apps launched | `fakesvc` + tv.model config |
| Settings service | **works** (defaults loaded, cache files written) | accountdb + tempdb, configurator kinds, `fakesvc` devicereset |
| **Flutter home screen** | **draws** its first-run guide, seen on screen (exclusive run); home in foreground after a normal boot | content behind the guide not yet seen |
| **Boot (normal mode)** | **completes**: all bootd signals true (`minimal-boot-done`, `boot-done`, `rest-boot-done`), spinner gone | `fakesvc` utp.boot stub; first app is Live TV (`inputcommon`) |
| **Remote control** | **works** in webOS 26 (guide buttons and close), via LG `starfish-input` on the allowlisted `/dev/input` | power key may still reach the C1 hardware |
| Remote / keyboard input | not started | LG `starfish-input` module + evdev |
| Live TV, HDMI inputs, video playback, audio | out of scope for now | needs LG hardware services (o22 builds vs o20n drivers) |

## Findings in detail

### 1. Kernel 4.4 vs glibc 2.39 (solved)
- Stock webOS 26 dies on the C1 at the first `stat()`: glibc was built with `--enable-kernel=5.4`, so it calls
  `statx` and the time64 syscalls unconditionally → `ENOSYS` (38) on 4.4.
- Fix: rebuild glibc 2.39 with `--enable-kernel=4.4` (`tools/glibc/build.sh`) and swap it into a copy of the
  rootfs (`tools/glibc/patch-image.sh` → LZO squashfs, since the 4.4 kernel can't read zstd squashfs).
- Ubuntu's cross gcc predefines `_TIME_BITS=64`, `_FILE_OFFSET_BITS=64`, `_FORTIFY_SOURCE=3`; they must be
  undefined, and `-march` must be part of `CC` so `.S` files get it.
- LG's glibc has extra malloc introspection exports used by the `LD_PRELOAD`ed `libsystrim` in `ls-hubd`,
  `sam` and settings: `malloc_info_fragmentation`, `malloc_info_trace`, `get_arena_ptr`, `put_arena_ptr`,
  `get_heap_info`, `get_heap_info_next` (GLIBC_2.16). Stubbed in `tools/glibc/patches/0001-*`.

### 2. Graphics stack
- The C1 has no DRM/KMS at all (`CONFIG_DRM` not set, no `/dev/dri`). The display is fbdev (`/dev/fb0`
  osd0 1920×1080, virtual 1920×2160, stride 7680) plus LG's `/dev/lg/gfx0`.
- The C1 Mali library works for webOS 26 binaries; it is bind-mounted from the C1 (`/mnt/c1lib`).
- webOS 26 libraries expect `gbm_*` (from the o22 Mali) and a few LG luna-service2 / Qt private symbols;
  `libw26c1shim.so` provides stubs/forwarders.
- The C1's own Qt platform plugin (starfish) crashes under webOS 26's Qt (private ABI 5.12.3 vs 5.12.12);
  webOS 26's generic eglfs works.

### 3. Compositor
- webOS 26's `surface-manager` is Weston 10 with only `drm-backend.so` and `wayland-backend.so`.
- **Nested** (wayland-backend inside the C1 compositor): works technically (GL renderer on Mali, all LG
  modules, 35 globals) but the C1 compositor treats the anonymous `wl_shell` window as background: shown
  for 1–2 s, throttled to ~2.5 fps. Needed fixes: `WEBOS_COMPOSITOR_*` env (LG code `strstr`s NULL),
  hide `EGL_EXT_platform_base`, use the C1's `libwayland-egl`, retry `eglCreateImageKHR` without
  `EGL_WAYLAND_PLANE_WL` (Mali r9p0 rejects it with `EGL_BAD_PARAMETER`).
- **Fake DRM** (`usb-probe/src/fakedrm.c`): user-space emulation of what Weston's drm-backend calls:
  - `open("/dev/dri/card0")` → an `eventfd`; `fstat64` reports char device 226:0.
  - libdrm KMS: 1 CRTC, 1 encoder, 1 primary plane (universal planes; atomic refused → legacy flips),
    1 connector of type **TV** (Weston names it `TV-1`, which LG's weston.ini expects; as `HDMI-A-1` the
    output size stays 0 and Weston asserts `dest_w == src_w` in the legacy flip path).
  - Page-flip events on a 60 Hz monotonic tick through the eventfd.
  - GBM surface = token; EGL redirected: `eglGetDisplay(gbm)` → Mali fbdev default display,
    `eglCreateWindowSurface(gbm_surface)` → fbdev native window 0. `eglSwapBuffers` puts the frame on screen.
  - udev: the `drm` enumeration returns a fake `card0` (libudev is reached through `dlopen`, because
    drm-backend.so is loaded `RTLD_LOCAL`).
  - Linking detail: libc overrides (`open64`, `fstat64`, `ioctl`) must be **unversioned**, otherwise the
    dynamic linker won't bind Weston's `GLIBC_2.4` references to them; only `udev_*` carry `LIBUDEV_183`.
  - Result: GL renderer on Mali-G51, `TV-1` 1920×1080@60, 179–180 repaints per 3 s, webOS 26 app windows
    placed by LG's shell. Confirmed on screen with correct colours.

### 4. Services and boot
- Started in systemd order inside the chroot by `w26svc.sh`; `lowlevelstorage` is deliberately skipped
  (it opens raw flash partitions `/dev/mmcblk0p*`).
- The chroot gets an **allowlisted `/dev`** (display, GPU, input, sound, tty, basics; no block devices, no
  rpmb/mtd/mem/snapshot/firmware loaders/i2c/spi/MCU serial), so nothing inside can touch storage.
- `sam` starts apps through `/usr/bin/jailer`; `/var/luna/preferences/jailer_disabled` makes it fork directly.
- `bootd` drives the boot through signals (`initctl emit …`), and gates `sam` (`CorePrerequisites::BootStatus`).
  It needs `com.webos.service.tvpower` → `faketvpower` (registered under the real `/usr/sbin/tvpowerd` role,
  answers `Active`, ignores reboot/power-off/screen-off). With it bootd reads `state(Active)`, shows the boot
  spinner, emits `core-boot-done`/`init-boot-done`, then waits in `BOOTMODE=firstuse` for the setup wizard.
  Next run sets `/var/luna/preferences/ran-firstuse` for a normal boot (first app `com.webos.app.home`).
- Boot markers (all in the chroot's RAM overlay): `/var/luna/preferences/ran-firstuse` (skips the setup
  wizard), `/mnt/lg/cmn_data/platform_upgrade/ran_data_migration` and `ran_broadcast_data_migration`
  (bootd waits 60 s for them otherwise).
- Normal boot: bootd picks the first app from `/var/luna/preferences/general` (`physicalLastInputApp`,
  default Live TV) and asks `com.webos.service.utp.boot` to start it — no tuner service here, so it waits.
  Something at startup also deletes a pre-seeded `general`. First-use mode (`W26_FIRSTUSE=1`) avoids
  this: bootd emits `core-boot-done` early, which is what sam's `BootStatus` prerequisite needs.
- sam's prerequisites: BootStatus, core ConfigInfo, TV ConfigInfo, HWInfo. Until all are met every request
  is queued ("received message, but will handle later"). ConfigInfo needs `tv.model.supportDvrReady`, which
  comes from configd's `/var/run/tvconfig/lls` layer → copied from the C1's own RAM copy.
- sam's launch pipeline: prelaunch → service prelauncher (`servicemanager/launchPrerequisiteServices`) →
  memory check (`memorymanager/setRequiredMemory`) → native launch. Both services are `fakesvc` roles.
- Result: sam forks `flutter-client -i com.webos.app.starfish_flutter_systemui` and `-i com.webos.app.home`;
  both connect, map full-screen surfaces (`SYSTEM_UI`, `CARD`) with EGL buffers; home is the focused
  foreground app. bootd additionally asks for `com.palm.app.firstuse` (a web app; no web runtime yet).
- The chroot shares the host PID namespace: bootd's priority manager renices processes by name, including
  the C1's own `sam`/`surface-manager` (harmless, reset by reboot). A PID namespace would avoid it.
- Logs: the chroot's PmLogDaemon writes to `/tmp/var/log/dbg-log` inside the chroot (collected into
  `w26-logs/` by drm-test.sh).
- `sdx` (LG server data exchange) gets bus-activated once sam runs; it talks to LG's servers like on a real TV.

### 5. Settings service and the home screen (2026-12-08)
- First on-screen run of home: spinner, then black. A frame capture (`libeglcompat` reads back the composed
  frame on request: `/tmp/eglcompat-shot.req`; LG's Weston lacks the screenshooter protocol and fb0 is not
  readable) showed the home window present but empty.
- The home app reads its settings from `/var/luna/preferences/*` cache files written by SettingsService.
  SettingsService was stuck in init: it registers a kind in `com.webos.accountdb` (second db8 instance, not
  started) and waited forever. Needed: `configurator` run for dbkinds/dbpermissions (bus-activated),
  `mojodb-luna` for accountdb and tempdb, and a reply from `com.webos.service.devicereset` (LG's
  factory-reset service; `fakesvc` answers queries, ignores resets, and replaces the real binary in the
  overlay; the real one is a `static` service, so the hub never bus-activates it).
- **Slow start, about 100 s of it a mistake of mine**: configurator also registers kinds in `com.webos.epgdb` (TV guide). That database
  was not started, so both configurator calls gave no answer until their 50 s limit. In QEMU: 101 s without epgdb, 1 s with it (about
  5 MB of RAM). `w26svc.sh` starts it now, starts services that don't depend on each other together, and logs the time of each step
  (`[+N s]`). Not measured on the TV yet. Two of LG's permission files (storagestatistics, ruleengine) are refused as invalid.
- `settingsCacheValidator` deletes cache files whose checksum does not validate (copied C1 files are
  rejected); SettingsService then rewrites its own after loading `/etc/palm/defaultSettings.json`
  (16230 records).
- Result: the home app renders its first-run guide:

![webOS 26 home first-run guide, captured from the compositor on the C1](images/webos26-home-guide-capture.png)

- Normal boot: with a `com.webos.service.utp.boot` stub (`fakesvc` as `/usr/sbin/utp-dvb`, only that
  name, no tuner access) bootd launches `com.webos.app.inputcommon` (Live TV) as first app, emits
  `core-boot-done` … `rest-boot-done`, and hides the boot spinner. `W26_FIRSTUSE=0` is now the normal path.
- On screen (exclusive run): first-run guide with animated arrows, spinner (first-use mode at the time);
  the C1 remote drives webOS 26 directly.
- With the C1 compositor stopped, the C1 spawns ~60–100 processes/s; luna calls need generous timeouts.
- Background (diag) runs used to draw to the same fbdev plane as the C1 UI and read the same remote, so
  once home drew content both UIs mixed on screen and both reacted to keys. Now diag runs render into an
  EGL pbuffer (`FAKEDRM_OFFSCREEN=1`) and get no `/dev/input` (`W26_INPUT=0`); exclusive runs stop the C1
  UI stack (`sam`, `webapp-mgr`, `surface-manager-daemon`; the compositor is the only C1 reader of
  `/dev/input`) and restart it in reverse order.
- Home data: `com.webos.service.homelaunchpoints` (static service, now started after sam). With the default
  country "other" it has no app list; the country is now set from the C1's (AUS/AJ) via setSystemSettings,
  and it loads the Australian customization.
- Black home after the guide: the test script launched home a second time with empty params, which home
  treats as an "idle" launch (`isIdleLaunch: true`) and draws nothing. bootd already launches it correctly
  (`{"boot":true}`); the script no longer launches home. homelaunchpoints and sam both list 7 launch points
  (apps on the C2's separate app partitions are not in the rootfs image).
- Exclusive run with the full C1 UI stack stopped: no C1 process left reading `/dev/input`; all three units
  restarted cleanly afterwards.
- Frame capture keeps the latest composed frame (≤1/s) while requested, so idle screens are captured too:

![webOS 26 after a normal boot, captured off-screen on the C1](images/webos26-home-normalboot-offscreen.png)
- Guide skip (2026-12-22): `W26_SKIP_GUIDE` now also sets `homeQuickGuideLaunched` (same `other` category as
  `homeAppLaunched`). Off-screen A/B on the C1: without it the capture shows the quick guide (My Page / Service
  card / Content suggestions); with it no guide, home logs `homeAppLaunched: on`, card mapped and focused. The
  captured frame with the guide skipped is entirely black though (0 repaints in the 3 s window), so whether home
  draws its shelf/app list is still unconfirmed; needs an on-screen (exclusive) run.
- Blank home on screen (2026-12-22, exclusive run with the guide skipped): user saw only a blank screen. Ruled
  out: power state (fakesvc reports Active, home `isPowerOn: true`), system UI covering home (both surfaces
  "not opaque"), Dart exceptions (none logged). Off-screen A/B with `com.webos.app.kidshome` launched through
  sam: text, buttons and icon glyphs render ("webOS Kids", "Usage Care", close X) but its picture content does
  not, and the quick guide's background pictures were also missing. So text/solid shapes work; images and
  likely gradients or shaders do not. Suspects: Flutter image decode/texture upload on the Mali through
  libeglcompat/fakedrm, or the apps' content depending on services we fake. Next: GL error logging in
  libeglcompat, and a Flutter app with a known local PNG.
- GL diagnostics (2026-12-22): `libeglcompat` now wraps glTexImage2D/glTexSubImage2D/glTexStorage2D/glCompileShader/
  glLinkProgram in client processes and logs to `/tmp/eglcompat-gl.log` (collected as `gl.log`). Flutter (kidshome)
  results: shaders compile and link fine, all texture uploads return no GL error, so decode and upload work. The
  one big image is a 1920x1080 mip chain stored as `GL_BGRA8_EXT` (0x93a1) via glTexStorage2D with BGRA_EXT data.
  Experiment: map BGRA8 storage to RGBA8 and swizzle uploads to RGBA (on by default in the wrapper): uploads
  clean, but the off-screen frame was still black (and lost the earlier text, so that capture may have caught
  a different moment). Not a fix; cause of the missing images is still open. Ideas: check that the capture
  really holds the latest frame; log glDrawElements/glBindTexture usage; try Flutter software rendering.
- Capture reliability (2026-12-22): the compositor capture only runs on a compositor swap, and Flutter apps
  with static content cause very few swaps. `drm-test.sh` now requests capture from the compositor's start
  (shot.req before launch), logs each capture's non-black pixel count to `shot.log` and keeps the richest frame
  as `screenshot-best.rgba`. kidshome run with this: only 3 compositor swaps in 150 s, all 100% black. So the
  earlier "text visible" frame was a lucky swap, and the real question is why the compositor composes (almost)
  nothing from Flutter clients: either clients rarely commit new frames, or their buffers composite as black.
  Next: log wl_surface commits/buffer types per client in Weston (`weston-debug timeline`/proto), compare with the
  Qt client that works, and check the Flutter EGL window path (wl_mali / eglCreateImageKHR retries).
- Capture fixed, rendering stack cleared (2026-12-22): the capture throttle (1 frame/s) dropped the last frame of a
  burst, which is why earlier captures were black or inconsistent; it is now 100 ms. With it, kidshome settles on
  a stable frame (title, "Usage Care" button, close icon: 19k non-black pixels), which is probably its real
  content with no kids profile, so it was never evidence of a broken renderer. Weston protocol trace from before
  boot (`proto.txt`): home commits 6 frames and the system UI 5, all through wl_mali EGL buffers, and the
  composited frames are 100% black. GL uploads/shaders are clean. So the stack draws Flutter apps; **home itself
  draws nothing visible** (black or transparent) with the guide skipped. Next: find what home waits for (its
  first-frame logic, `getListRecents`/launch-point data, network state `isNetwork: false`, `isBootHome`), or
  dump Flutter's own raster output.
- **Home renders (2026-12-22):** the blank home was a profile problem, not a graphics one. `systemprofile` selects the
  device layer from (machine, displayType, ddrSize, panelResolution, tunerless); the C1 reports ddrSize "3G" and
  no o22 device in `devices.json` has that (2.5G), so `selectors.device` was "" and home's profile (plus
  seniorMode, customization, cachePolicy, ...) was `missingProfiles`. `w26svc.sh` now rewrites `ddrSize` to
  2.5G / `displayType` OLED in the chroot's `tv.hw.json` after hw-option-gen. Off-screen run: full home draws
  (sidebar, hero banner, shortcut cards, app tiles, Recent Input, Device Functions):

![webOS 26 home screen on the C1, captured off-screen](images/webos26-home-c1-offscreen.png)

  Not yet watched on the real screen. Note the C1 tiles with LG branding/photos are drawn, i.e. images work.
- Takeover groundwork (2026-12-22, written while the TV was off, NOT yet tested): `drm-test.sh` has a session mode
  (`W26_SESSION=1`: runs until a `STOP` file appears on the stick, the compositor dies, or `SESSION_MAX`,
  then the usual cleanup restores the C1 UI). `usb-probe/takeover.sh` is the hook body for a Homebrew startup
  script: only if `<stick>/webos26-takeover.enable` exists, wait for the C1 UI to be fully up, then run
  `drm-test.sh exclusive` in session mode (CLIENT=sam, guide skipped, persistent layer if the stick has
  `webos26-persist.ext4`). Opt-in persistent overlay: `W26_PERSIST=<ext4 image>` in `w26env.sh`, image from
  `mkpersist.sh`. Nothing is installed on the TV by these.

### Web apps work: WebAppMgr (Chromium 132) runs, Settings renders (off-screen)

On the real panel (exclusive session) home and the remote worked, but Settings and most other apps did nothing:
they are `type: web` apps and need `WebAppMgr` (embedded Chromium via `libcbe.so`), which was not in the service set.
Two small fixes were enough (opt-in `W26_WAM=1` in `w26svc.sh`, runs LG's own `webapp-mgr.sh`):
- WAM drops to user `wam`: it could not open the root-owned compositor socket ("Permission denied"), so `/tmp/xdg` and
  `wayland-0` are now chmod 777 in the chroot.
- Chromium `dlopen`s `libGLESv2.so.2` / `libEGL.so.1` by name: `w26env.sh` now aliases them to the C1's `libmali.so.0`.
Result: Chrome 132 starts with GL on EGL (in-process GPU), `luna-send launch {"id":"com.palm.app.settings"}` maps the
Settings window in ~9 s (`docs/images/webos26-c1-settings-webapp.png`). Note the Settings app id is `com.palm.app.settings`
(not `com.webos.app.settings`; sam answers "not_exist" for that). Still open: the home screen's gear launches the Flutter
`quicksettings` overlay, which commits frames but never appears in the compositor output; there is no LG Content Store app
in this image (only `store-demo`); `libhalgal`/`libhal_sstr` (DRM/CDM) and dbus system bus are missing (non-fatal).

### Exclusive session with WebAppMgr on the real panel (user-observed)

Home, the remote and web apps work on the panel: `lifeonscreen` (web) mapped and showed. Problems seen:
- The home gear launches the Flutter `quicksettings` overlay (window type OVERLAY). It is marked visible but nothing is drawn
  (compositor capture shows only home), and afterwards the webOS 26 `surface-manager` sits in a busy loop (~83% CPU, main
  thread running) and `luna-send` gets no replies: the TV looks frozen until Home/Back or STOP.
- Opening "Network Settings" (web app `firstuse-overlay`, also an OVERLAY) showed a black screen to the user.
  Pressing Home returns to home. The off-screen diag run drew the web Settings app (also an overlay) correctly, so the
  difference is exclusive/real-panel presentation or the overlay path with real input focus.
- An exclusive run failed at start (hub unreachable, services rc=1, weston crash in `weston_output_release`). Cause: a
  diag run (07:06:15-07:12:38) was still active when it started (07:11:41), and its teardown kills everything in
  `/tmp/w26`. Not a persistence or compositor bug. The C1 UI was restored automatically. `drm-test.sh` now has a lock.
- Test hygiene: STOP must not be removed before the session loop sees it.

### Gear opens Settings; Network Settings black screen reproduced (off-screen)

Corrections to the section above: `luna-send` over ssh returns nothing with rc=0 when its stdin is a closed pipe (`ssh -n`; use
`</dev/null`), so it was no evidence of a hang. The compositor's ~83% CPU was measured once, on the panel only; whether it was a
busy loop or plain repainting is not established (off-screen with the same overlay: ~9%).
- `quicksettings`: scene graph shows its full-screen surface on top of home with a buffer, so it is composited but
  transparent. Why the Flutter app draws nothing is unknown. Workaround `W26_QS_SETTINGS=1`: bind-mount a clone of the web
  Settings app over its app dir, before sam starts (sam reads appinfo once). Launching the gear's app id then shows the
  Settings menu. The Quick Settings panel itself is replaced, not fixed. Not yet tried on the panel.
  (The chroot overlay cannot delete lower-layer files: "Operation not supported".)
- `firstuse-overlay` (Network Settings): loads, reaches `NETWORK_FIRST`, then an all-black frame, same as on the panel. So
  it is not panel- or focus-specific. Cause: `tv.model.supportLAN` missing, see the next section. It also logs React error #418.

### Networking: webOS 26 uses the C1's own network service through a bridge

- `src/netbridge.c` + the `webos-connman-adapter` personality of `fakesvc`: calls to `com.webos.service.connectionmanager` and
  `wifi` go chroot bus -> socketpair -> C1 `luna-send` -> the C1's `webos-connman-adapter`. The APIs match. One service drives
  the radio; webOS 26's own adapter never runs. The C1 adapter only needs the bus, so it should survive an exclusive run.
- Method allowlist. Changes (connect, setstate, setipv4, ...) need `W26_NET_RW=1`: default in exclusive runs, refused in diag.
  A connect really switches the TV and is saved by the C1 in its own flash settings, like connecting from the stock UI.
  Payloads are not logged, but a Wi-Fi password is briefly visible in the C1's process list (luna-send argument).
- The black "Network Settings" page was a missing config, `tv.model.supportLAN` (newer than the C1's factory data): the page
  renders nothing without it. `w26svc.sh` adds `true` to the chroot's `factorydb.json`.
- Verified off-screen: the Internet Connection page shows the real network and IP; home drops its "connect to a network"
  banner; HTTPS from the chroot works; connect is refused in read-only mode. Not yet tested: an actual network change.
- Captures only update when the compositor redraws: create the `.req` file before launching the app.

### Browser, Content Store and user agreements

- The first EPK unpack was incomplete: `epk2extract` exits when unsquashing rootfs, before the later PAKs. `epk2extract -n -c`
  gives all of them, including `otncabi-global` (Web Browser 11.0.0, Content Store `com.webos.app.discovery` 11.1.26,
  membership, adapp) and `appackage` (user guide, game home, ...). Kernel 4.4 cannot read zstd squashfs, so both are repacked
  as lzo (`usb-probe/webos26-{otncabi,appackage}-lzo.sqfs`) and mounted by `w26env.sh` at `/mnt/otncabi` and `/ap/mount`.
  sam lists the browser and store. The hub reads manifests from `/ap/mount`, but sam does not scan it: those apps are not listed.
- Browser and store declare `requiredEULA: generalTerms`; sam redirects both to the User Agreements page until accepted.
- That page needs `sdx` (LG's server client). It hung on a missing `tv.model.TVManufacturer` (now "LG Electronics", from
  LG's `TVModelInfo.json`) and on `factorymanager/getFactoryOpt` (now answered read-only by the C1 through netbridge). sdx then
  initialises and the page draws, but the text never arrives: "sdx not ready". Device sign-in needs `com.webos.service.sm`
  (keys in secure hardware), which the chroot does not have.
- Solved by a stand-in `sdx` in the chroot, backed by the C1's signed-in one through netbridge. The bridge sends one fixed
  read-only query (`sdp_init/services`, the agreements list) whatever the caller asked for; other `/send` requests, sign-in
  headers and device ids are refused. eulaservice then downloads and installs the 11 agreements and the page is filled in.
  Off-screen only so far; nothing was accepted. The store will probably need more server requests than this allows (31 other
  requests were refused in one short run); each widening lets webOS 26 apps talk to LG as this TV, so it needs the user's OK.
- With the user's consent, Terms of Use and Privacy Policy (only those two) were accepted off-screen by writing what the page's
  own Agree button writes: `accepted:true` on S_SVC/S_PRG in `eulaInfoNetwork` and `eulaStatus.generalTermsAllowed`. No persist
  layer, so it was gone after the run. The redirect to the agreements page then stops.
- **Web Browser 11.0.0 works off-screen** (UI, and an HTTPS page via launch params `{"target":"https://..."}`), without an LG
  account. It runs in LG's `jailer`, which needed `/var/palm/data`, `/var/palm/jail`, nine shared dirs, and `/mnt/c1lib`
  (GL) added to `jail_native_builtin.conf`; see `w26svc.sh`. Its config asks for a flash partition node (`mmcblk0p24`); the
  chroot has none, so it is not created. `w26env.sh down` now also kills jailed programs (root below `/tmp/w26`); checked:
  0 programs and 0 mounts left after a run with the browser open.
- Content Store opens its own error page ("Service is temporarily unavailable"). The only sdx method in its code is
  `getHttpHeaderForServiceRequest` (the TV's sign-in headers), which the bridge withholds. Probable cause, not proven.
- `com.webos.app.tinybrowser` (built in, no agreement needed) opens a real HTTPS page full screen:
  launch params `{"contentTarget":"https://..."}`. It has no address bar.
- Seen, not investigated: the browser's tile icon on home is garbled.

### Media playback (a web page video plays on the panel)

- Software decoding (webOS 26 GStreamer 1.24 in the chroot, `avdec_h264`, C1 on its screen saver): a 5 s 30 fps clip took
  3.2 s at 720p and 7.9 s at 1080p, start-up included. No HEVC or AV1 software decoder showed up. So 1080p needs the hardware.
- webOS 26 has the same `com.webos.media` commands as the C1's own service (103 names compared; two not found as plain strings in the
  binaries but both are in the webOS 26 API list). Same names does not prove same parameters.
- The C1 hardware path works from the command line (`usb-probe/media-probe.sh`), confirmed by a capture of the video layer:
  media `load` -> `subscribe` (gives `vdec_ch`) -> videooutput `register` (keep it subscribed) -> `connect` (VDEC, port = vdec_ch,
  context = mediaId) -> `setVideoData` -> `/display/setDisplayWindow` (needs `displayOutput`; `sourceInput` only together with
  `originalInput`) -> `play`. Always `disconnect`, `unregister`, `unload`: a failed connect leaves MAIN marked connected.
- The video layer is below the graphics layer, so webOS 26 must leave a transparent hole where the video goes (it does, see below).
- **Media bridge**: `fakesvc` as `/usr/sbin/umediaserver` (com.webos.media) -> netbridge -> the C1's umediaserver. netbridge rebuilds
  `load` from the URL and request headers (http/https only), accepts commands only for players it created, and does the videooutput steps itself when the decoder
  port is known. It disconnects and unloads when the session ends. `W26_MEDIA_TRACE=1` logs payloads: tests only.
- Result: a 1080p H.264 page video in `com.webos.app.tinybrowser` played off-screen and in exclusive mode. The DISPLAY capture
  shows video with page text over it, so the transparent hole works as is. C1 UI restored, outputs disconnected.
- **Size and position**: webOS 26's compositor sends them itself (`com.webos.service.videooutput/display/setDisplayWindow`), but only
  after the player imports the page's window (`wl_webos_foreign.import_element(windowId, 0)`, then
  `wl_webos_imported.attach_punchthrough(mediaId)`). The media stand-in now does that; a second stand-in, `videooutputd`, receives
  the window and hands it over a root-only socket (`/tmp/w26-vo.sock`; the hub drops unknown methods) to netbridge, which
  rebuilds it for the C1. The C1 also requires `fullScreen`.
- The page's cookies, user agent and referer are now passed with the address (cookies are briefly visible in the C1's process list).
- Checked on the panel by DISPLAY captures, in tinybrowser and in the full Web Browser: boxed video, move/resize, pause, seek, video partly
  outside the page.
- Known gaps: one video at a time (sink MAIN); `registerPipeline` is refused (no visible effect); the frame rate told to videooutput is
  always 30.
- **Streaming (MSE) works on the panel** (opt-in `W26_STREAM=1`): 1080p H.264 fed in 256 KB pieces, boxed, pause and seek, checked by DISPLAY
  captures in tinybrowser. `src/eswrap.c` (preloaded into the browser engine) sends the 23 StarfishMediaAPIs calls it uses over
  `/tmp/w26-es.sock` to `src/esplayer.c`, one C1-side process per stream, started by netbridge, which calls the C1's own libplayerAPIs.
  - It needs the C1 player's environment (LD_LIBRARY_PATH, GST_*), copied from the running starfish-media-pipeline.
  - It needs a role on the C1's bus, else the library calls exit(0) (`ResourceManagerClient create failed`). `c1role.sh` adds one with
    the user's OK: a RAM copy mounted over `/var/luna-service2-dev`, `ls-control scan-volatile-dirs`, undone in cleanup or by a
    restart. If a run is killed hard, run `c1role.sh remove`. Checked: 122 apps and Homebrew Channel registered before and after.
  - The window id is removed and the app id replaced; Feed's address is replaced by the helper's own buffer.
  - esplayer runs like LG's own web apps: user wam (505), no capabilities, no_new_privs, groups audio video compositor pulse-access
    kadaptor (LG's WebAppMgr also has kmem, se, crashd; not needed). netbridge refuses to start it if rights cannot be dropped.
  - Full Web Browser (LG's jail): VP9 and AV1 1080p30, and H.264 720p -> 1080p in one stream (changeType, timestampOffset), all play
    boxed on the panel, checked by DISPLAY captures. The page reported 2-3 dropped frames per clip, but its frame total runs ahead
    of the clock, so it does not prove smoothness.
  - Open: `/tmp/w26-es.sock` accepts any program in the chroot; netbridge itself still runs as root.
- Not tested: sound, real sites, 4K/HDR/60 fps streams, quality changes in VP9/AV1, the remote, protected video (DRM), smoothness.

### C1 kernel source and kexec (not tried on the TV)

- LG publishes the C1's kernel: opensource.lge.com, any C1 model, "webOS 6.0 ON 1.0", part 2 (a zip despite the tar.gz name),
  `soc/linux-and-kdriver_koli-o20n-47-*.tar.gz`. It is 4.4.84-229.kcl4tv.6, the same release as firmware 03.53.45, with LG's
  built-in drivers (kdriver) and a build.sh. The resulting config matches the one embedded in the stock kernel, except a compiler path.
- It builds on Ubuntu 24.04 with gcc-9-aarch64-linux-gnu and `tools/kernel/0001-build-with-newer-host-tools.patch` (apply with
  `patch -p1` in the unpacked folder, then `./build.sh`). About 6 GB of disk.
- Every kernel symbol used by the firmware's 69 prebuilt modules (Wi-Fi, Bluetooth, tfat, tntfs, galcore, tuners) is exported by
  this build or another of those modules. That only checks names: loading them is untested.
- The stock kernel has CONFIG_KEXEC=y. Unknown: whether it is disabled at boot (`/proc/sys/kernel/kexec_load_disabled`), and whether
  the display, decoder and secure firmware survive a kexec. The firmware has no kexec tool.
- **Prepared in `tools/kexec/`, tested only in QEMU**: `kexec-check.sh` (read-only check on the TV), `kexec-try.sh` (load/unload/go),
  `init.c` (test system: logs to the stick, colour bars, restarts the TV), `build.sh`, `qemu-test.sh`.
  - The stock kernel has no initrd support, so the test system runs straight from the FAT stick (`root=` + `init=`). That allows
    a first try with LG's own unmodified kernel image.
  - The new kernel's command line is an allowlist (memory layout, clock, console). Never pass on `mmcoops=` or `wdtlog=` (crash logs
    written to the TV's flash) or `snapshot`/`resume=` (LG's fast start).
  - QEMU, LG's 4.4.84 without kdriver: kexec into itself works with 4 cores, `result.txt` and `kernel.log` land on the stick, then it
    restarts. After a forced crash the logs are complete too; that needed `syncfs` (`fsync` alone loses new files on FAT).
  - QEMU, stock image as the target: starts through kexec, 4 cores up, then stops in kdriver at "unknown chip", as there is no
    LG1212 there. So nothing is known yet about display, USB or secure firmware after a kexec on the TV.
  - `kexec-check/` holds the TV's boot details and may contain its serial number: never commit it.
- statx, clone3 and the time64 syscalls are not in LG's 4.4.84. `tools/kernel/0002-newer-system-calls-for-32-bit-programs.patch` adds
  statx and the time64 calls for 32-bit programs (not clone3).
  - QEMU, patched 4.4.84 without kdriver, **untouched webOS 26 root image**: ls, sleep, Python, Node and `systemctl --version` run with
    LG's own C library, no rebuilt glibc (`tools/kexec/qemu-webos.sh`). On the unpatched kernel every one of them stops with "Error 38".
  - The full C1 kernel (kdriver, stock config) also builds with it. In QEMU it starts through kexec and stops at "unknown chip" like the
    stock image. Not run on the TV; systemd as PID 1, the webOS services and the screen are not tested with it.
- **Flash protection** (`tools/kernel/0003-never-write-to-the-flash.patch`): the kernel itself refuses to write, erase, lock or
  reconfigure the eMMC, in the one function every request goes through; raw command ioctls (LG has a hidden extended one) and LG's
  separate crash log writer are off too. Needed because webOS 26's own services include updates and a script with
  `mkfs.ext4 /dev/mmcblk0p*`. Tested in QEMU with an SD card as stand-in (`qemu-flash.sh`, `flash-test.c`): the normal kernel changes
  the card, this one leaves it identical. Not covered: chips behind I2C or the microcontroller (panel data, standby firmware).
- **webOS 26 as the main system** (`tools/kexec/webos-init`), QEMU only: after kexec, LG's untouched root image starts from the stick with
  its own systemd and C library on 4.4.84 and reaches "Multi-User System" (hub, configd, bootd, sam and others start).
  - Changes are kept in RAM. `/dev` has only harmless, display, GPU, sound and input nodes, and `guard` takes away the right to make more.
    `units-off` replaces services for flash, firmware, microcontroller and tuner with empty ones.
  - It stops at the compositor, which needs the TV's GPU library. Still to do: C1 libraries and shims, the TV's options (tvconfig), and the
    display itself. `kexec-try.sh` only loads it with a kernel that has the flash protection.
  - Needs `out/busybox` (static arm64). The C1 kernel with all three patches builds (`out/Image-webos26`), not run on the TV.
- **Android**: not tried. LG's source has binder, ashmem, sync and ION; binder, ashmem, SELinux, seccomp and the bpf syscall are off in
  the stock config, and a kernel without kdriver compiles with them on. The GPU is a Mali-G51 with a 32-bit webOS build of ARM's r9p0
  driver, so graphics, display (HWC), video and sound would all need Android versions.
## Plan

1. ~~Finish the boot: `sam` launches home + Flutter system UI~~ (done in diag mode); watch it on screen.
2. Remote input (LG `starfish-input` module, evdev devices).
3. Persistent data on USB (ext4 image on the stick as the overlay upper layer).
4. "Dual boot" by USB takeover: a small Homebrew Channel startup hook that, only when the webOS 26 stick is
   present, stops the webOS 6 UI and starts webOS 26 (sandboxed, with watchdog fallback to webOS 6).
   No bootloader changes (secure boot; that is the only real brick risk).

## Safety rules followed
- Nothing written to the TV's flash; everything in RAM (`/tmp`) or on the USB stick. A reboot undoes everything.
- The C1 compositor is always restarted after screen tests (`trap` in the scripts).
- Hardware-facing daemons are replaced with fakes or not started.
