#!/bin/sh
# Reusable webOS 26 chroot environment on the LG C1 (RAM only, nothing written to flash).
#   sh w26env.sh up            mount overlay root, C1 libs/fonts, shim, start chroot ls-hubd
#   sh w26env.sh run <cmd...>  run a command inside the chroot with the standard environment
#   sh w26env.sh down          stop chroot processes, unmount everything
# Inside the chroot: /mnt/c1lib = C1 /usr/lib (ro), /tmp/xdg-host = C1 compositor runtime dir (wayland-0)
HERE=$(cd "$(dirname "$0")" && pwd)
IMG="${W26_IMG:-$HERE/webos26-rootfs-k44.sqfs}"
LO=/tmp/w26lo; OV=/tmp/w26ov; MNT=/tmp/w26
BASEENV="PATH=/usr/bin:/bin:/usr/sbin:/sbin HOME=/tmp TERM=linux XDG_RUNTIME_DIR=/tmp/xdg QT_QPA_FONTDIR=/usr/share/fonts QT_IM_MODULE=none"

is_up() { grep -q " $MNT overlay" /proc/mounts; }

up() {
  is_up && { echo "already up"; return 0; }
  mkdir -p "$LO" "$OV" "$MNT"
  mount -t squashfs -o loop,ro "$IMG" "$LO" || return 1
  if [ -n "${W26_PERSIST:-}" ]; then
    # Persistent writable layer: an ext4 image (on the USB stick) holds the overlay's upper/work dirs, so
    # settings, databases and logs survive between runs. Delete the image file to reset. Make one with
    # mkpersist.sh. Falls back to RAM (tmpfs) if the image is missing or will not mount.
    if [ -f "$W26_PERSIST" ] && mount -t ext4 -o loop,noatime "$W26_PERSIST" "$OV" 2>/tmp/w26-persist.err; then
      mkdir -p "$OV/up" "$OV/wk"; rm -rf "$OV/wk/work" 2>/dev/null
      echo "persistent layer: $W26_PERSIST ($(df -h "$OV" | tail -1 | awk '{print $3" used, "$4" free"}'))"
    else
      echo "persistent layer UNAVAILABLE ($W26_PERSIST): $(cat /tmp/w26-persist.err 2>/dev/null) -> using RAM"
      mount -t tmpfs -o size=512m tmpfs "$OV" && mkdir -p "$OV/up" "$OV/wk"
    fi
  else
    mount -t tmpfs -o size=512m tmpfs "$OV" && mkdir -p "$OV/up" "$OV/wk"
  fi
  mount -t overlay overlay -o lowerdir="$LO",upperdir="$OV/up",workdir="$OV/wk" "$MNT" || return 1
  # LG's app partitions (browser, store, user guide...), mounted where webOS 26 expects them; before the bus starts,
  # because ls-hubd reads their manifests. Built by unpacking the EPK with `epk2extract -n` and repacking as lzo.
  for p in otncabi:/mnt/otncabi appackage:/ap/mount; do
    I="$HERE/webos26-${p%%:*}-lzo.sqfs"; [ -f "$I" ] || { echo "app image missing: ${I##*/}"; continue; }
    mkdir -p "$MNT${p##*:}"; mount -t squashfs -o loop,ro "$I" "$MNT${p##*:}" && echo "apps ${p##*:}: $(ls "$MNT${p##*:}/usr/palm/applications" | wc -l)"
  done
  for d in proc sys; do mount --bind /$d "$MNT/$d"; done
  if [ "${W26_DEV:-safe}" = full ]; then
    mount --bind /dev "$MNT/dev"
  else
    # Allowlist /dev: display, GPU, input, sound, tty and basics only. No block devices (flash, USB),
    # no rpmb/mtd/mem/snapshot/firmware loaders/i2c/spi/serial-to-MCU, so nothing in the chroot can touch storage.
    mount -t tmpfs -o mode=755,size=1m tmpfs "$MNT/dev"
    for n in null zero full random urandom tty tty0 tty1 tty2 console ptmx kmsg \
             fb0 fb1 fb2 fb3 mali0 ion dma_buf_unified hma lgmem dc_fbdev galcore pvrsrvkm \
             cpu_dma_latency network_latency network_throughput memory_bandwidth uhid; do
      [ -e /dev/$n ] && cp -a /dev/$n "$MNT/dev/$n"
    done
    # W26_INPUT=0: no /dev/input, so webOS 26 cannot see the remote (background runs next to the C1 UI)
    DIRS="snd dri"; [ "${W26_INPUT:-1}" = 1 ] && DIRS="input $DIRS"
    for dir in $DIRS; do
      [ -d /dev/$dir ] && { mkdir -p "$MNT/dev/$dir"; cp -a /dev/$dir/. "$MNT/dev/$dir/"; }
    done
    mkdir -p "$MNT/dev/lg" && for n in /dev/lg/gfx*; do [ -e "$n" ] && cp -a "$n" "$MNT/dev/lg/"; done
    ln -sf /proc/self/fd "$MNT/dev/fd"; ln -sf /proc/self/fd/0 "$MNT/dev/stdin"
    ln -sf /proc/self/fd/1 "$MNT/dev/stdout"; ln -sf /proc/self/fd/2 "$MNT/dev/stderr"
    mkdir -p "$MNT/dev/pts" "$MNT/dev/shm" && mount --bind /dev/pts "$MNT/dev/pts" && mount -t tmpfs tmpfs "$MNT/dev/shm"
    echo "safe /dev: $(ls "$MNT/dev" | wc -l) entries, block devices: $(find "$MNT/dev" -type b | wc -l), input: $([ -d "$MNT/dev/input" ] && echo yes || echo hidden)"
  fi
  mount -t tmpfs tmpfs "$MNT/tmp"; mount -t tmpfs tmpfs "$MNT/run"
  mkdir -p "$MNT/tmp/var/run/ls2" "$MNT/tmp/var/run/luna-service2" "$MNT/tmp/xdg" "$MNT/tmp/xdg-host" "$MNT/opt/probe" "$MNT/tmp/var/log"
  chmod 0700 "$MNT/tmp/xdg"
  mkdir -p "$MNT/mnt/c1lib" && mount --bind /usr/lib "$MNT/mnt/c1lib"
  mount --bind /usr/share/fonts "$MNT/usr/share/fonts"
  mount --bind /tmp/xdg "$MNT/tmp/xdg-host"
  ln -sf /mnt/c1lib/libmali.so.0 "$MNT/usr/lib/libmali.so.0"
  ln -sf /mnt/c1lib/libmali.so.0 "$MNT/usr/lib/libmali.so"
  # Chromium (WebAppMgr) dlopens these by name; Mali exports EGL/GLESv2 from the one library
  for n in libEGL.so.1 libEGL.so libGLESv2.so.2 libGLESv2.so libGLESv1_CM.so.1; do ln -sf /mnt/c1lib/libmali.so.0 "$MNT/usr/lib/$n"; done
  for f in "$HERE"/bin/*; do case "$f" in *.so) cp "$f" "$MNT/usr/lib/";; *) cp "$f" "$MNT/usr/bin/";; esac; done
  chmod 755 "$MNT"/usr/bin/gfxtest "$MNT"/usr/bin/qmltest "$MNT"/usr/lib/libw26c1shim.so 2>/dev/null
  cp -r "$HERE"/qml/* "$MNT/opt/probe/" 2>/dev/null
  env -i PATH=/usr/bin:/bin:/usr/sbin:/sbin HOME=/tmp LD_PRELOAD=/usr/lib/libsystrim.so.3 \
    chroot "$MNT" /usr/sbin/ls-hubd --conf /etc/luna-service2/ls-hubd.conf >/tmp/w26-ls-hubd.out 2>&1 &
  sleep 3
  echo "up: chroot ls-hubd pid $(for p in $(pidof ls-hubd); do [ "$(readlink /proc/$p/root)" = "$MNT" ] && echo $p; done)"
}

run() {
  is_up || { echo "not up"; return 1; }
  env -i $BASEENV chroot "$MNT" /usr/bin/env LD_PRELOAD=/usr/lib/libw26c1shim.so "$@"
}

down() {
  for p in $(ls /proc | grep -E '^[0-9]+$'); do
    case "$(readlink /proc/$p/root 2>/dev/null)" in "$MNT"|"$MNT"/*) kill "$p" 2>/dev/null;; esac # /*: apps in LG's jail
  done
  sleep 1
  for p in $(ls /proc | grep -E '^[0-9]+$'); do
    case "$(readlink /proc/$p/root 2>/dev/null)" in "$MNT"|"$MNT"/*) kill -9 "$p" 2>/dev/null;; esac
  done
  # unmount everything below the chroot, deepest first (services may add their own mounts)
  for m in $(awk -v r="$MNT/" '$2 ~ "^"r {print length($2), $2}' /proc/mounts | sort -rn | cut -d' ' -f2); do
    umount "$m" 2>/dev/null || umount -l "$m" 2>/dev/null
  done
  umount "$MNT" 2>/dev/null || umount -l "$MNT" 2>/dev/null
  sync; umount "$OV" 2>/dev/null; umount "$LO" 2>/dev/null
  grep -E " ($MNT|$OV|$LO)" /proc/mounts && echo "WARN: mounts left" || echo "down: all unmounted"
}

cmd=$1; shift
case "$cmd" in
  up) up ;; down) down ;; run) run "$@" ;;
  *) echo "usage: $0 up|run <cmd...>|down"; exit 1 ;;
esac
