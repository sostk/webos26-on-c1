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
| Power service | faked (`faketvpower`, reports "Active") | real `tvpowerd` drives power hardware |
| Boot sequence (bootd) | reaches `core-boot-done`; was stuck in first-use mode | `ran-firstuse` flag added — untested yet |
| Flutter system UI / home screen | starts, creates its SYSTEM_UI window and GPU buffers, waits for boot | in progress |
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
- The Flutter system UI (`flutter-client -i com.webos.app.starfish_flutter_systemui`) connects, binds the
  webOS protocols, creates a `_WEBOS_WINDOW_TYPE_SYSTEM_UI` surface and allocates GPU buffers, then waits
  for the boot/app-manager state before drawing.
- `sdx` (LG server data exchange) gets bus-activated once sam runs; it talks to LG's servers like on a real TV.

## Plan

1. Finish the boot: normal boot mode → `sam` launches home + Flutter system UI.
2. Remote input (LG `starfish-input` module, evdev devices).
3. Persistent data on USB (ext4 image on the stick as the overlay upper layer).
4. "Dual boot" by USB takeover: a small Homebrew Channel startup hook that, only when the webOS 26 stick is
   present, stops the webOS 6 UI and starts webOS 26 (sandboxed, with watchdog fallback to webOS 6).
   No bootloader changes (secure boot; that is the only real brick risk).

## Safety rules followed
- Nothing written to the TV's flash; everything in RAM (`/tmp`) or on the USB stick. A reboot undoes everything.
- The C1 compositor is always restarted after screen tests (`trap` in the scripts).
- Hardware-facing daemons are replaced with fakes or not started.
