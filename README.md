# webOS 26 on LG C1 (from USB, no install)

Experiments running LG's webOS 26 userland (C2 firmware 43.22.27) on a rooted LG C1 (webOS 6, kernel 4.4)
from a USB stick, without flashing anything. **Findings, status and plan: [docs/FINDINGS.md](docs/FINDINGS.md).**

## Layout

| Path | What |
|---|---|
| `docs/FINDINGS.md` | Everything learned so far, status table, plan |
| `usb-probe/` | Everything that goes on the USB stick / runs on the TV |
| `usb-probe/src/` | C sources for the on-TV helpers (see below) |
| `usb-probe/qml/` | QML test scenes |
| `usb-probe/results/` | Logs from test runs (`tv/` = copied from the stick) |
| `tools/glibc/` | glibc 2.39 rebuild for kernel 4.4 + LG malloc stubs, and the image patcher |

Not tracked (large / third-party / rebuildable): firmware zips, extracted rootfs trees, squashfs images
(`*.sqfs`, checksums are tracked), glibc source/build, `tools/epk2extract` (upstream:
github.com/openlgtv/epk2extract), built binaries in `usb-probe/bin/`.

## Helpers (usb-probe/src)

| File | Purpose |
|---|---|
| `w26c1shim.c` | gbm stubs, LG luna-service2 compat, Qt 5.12.3↔5.12.12 font-engine forwarders |
| `fakedrm.c` | user-space DRM/KMS + GBM + udev emulation → Weston drm-backend on Mali fbdev |
| `eglcompat.c` | hide `EGL_EXT_platform_base`; retry Wayland-buffer EGLImage import without `PLANE_WL` |
| `fakesvc.c` | stand-in services, role by install name: `tvpowerd` (power "Active", never acts on power requests), `memchute` (memory manager, approves requests, no cgroups/kills), `servicemanager` (prerequisite services "launched") |
| `nullsafe.c` | debug preload: `strlen(NULL)` → 0 (LG compositor logs a NULL string) |
| `qmltest.c` | header-less QML viewer (QQuickView or QQmlApplicationEngine) against webOS 26 Qt |
| `gfxtest.c` | EGL pbuffer and plugin-load probe |

## Rebuilding

```sh
# 1. glibc for kernel 4.4 (needs gcc-arm-linux-gnueabi, glibc-2.39 source in tools/glibc/)
tools/glibc/build.sh
# 2. patched rootfs image (needs the extracted webOS 26 rootfs in webos26-o22/rootfs)
tools/glibc/patch-image.sh          # -> usb-probe/webos26-rootfs-k44.sqfs
# 3. on-TV helpers
usb-probe/build.sh                  # -> usb-probe/bin/
```

## Running on the TV (root shell)

Copy `usb-probe/` to the stick (with `webos26-rootfs-k44.sqfs` and `bin/`), then on the TV, in the stick folder:

```sh
sh drm-test.sh diag                       # webOS 26 compositor on fake DRM, C1 UI keeps running
CLIENT=qmlwin sh drm-test.sh exclusive    # C1 UI stopped, webOS 26 compositor + test app on screen, C1 UI restored
W26_FIRSTUSE=1 CLIENT=sam SECS=60 sh drm-test.sh diag   # + core services (w26svc.sh); sam launches the Flutter system UI and home
```

Logs land in `drm-<mode>-<time>/` on the stick. Nothing is written to the TV's flash; a reboot clears everything.
