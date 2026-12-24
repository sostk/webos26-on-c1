#!/bin/sh
# Start another kernel on the C1 without flashing. NOT part of normal use: only with someone next to the TV.
#   sh kexec-try.sh load             put the kernel in memory (does not start it)
#   sh kexec-try.sh unload           take it out again
#   sh kexec-try.sh go AT-THE-TV     start it. The running system ends here, like a restart
#   sh kexec-try.sh kept | cmdline   show which boot settings would be used
# The test system (init) writes result.txt to the stick and restarts the TV. If the TV hangs: unplug it.
HERE=$(cd "$(dirname "$0")" && pwd); cd "$HERE" || exit 1
IMG=${IMG:-$HERE/Image}
INIT=${INIT:-init}   # INIT=webos-init IMG=$PWD/Image-webos26: start webOS 26 itself instead of the test system
DEV=$(df "$HERE" | tail -1 | awk '{print $1}'); MP=$(df "$HERE" | tail -1 | awk '{print $NF}'); REL=${HERE#"$MP"}; [ "$MP" = / ] && REL=$HERE
# Allowlist of the running kernel's boot settings (memory layout, clock, console). Everything else is dropped, above all:
# mmcoops= / wdtlog= (write crash logs to the TV's flash), snapshot / resume= (LG's fast start), root= / init=.
kept() { for w in $(cat "${CMDLINE:-/proc/cmdline}"); do case "$w" in hma=*|cma_on|cma_on=*|cma_dev=*|mem=*|memmap=*|coherent_pool=*|lpj=*|console=*|earlycon=*) printf '%s ' "$w";; esac; done; }
line() { echo "$(kept)noresume root=$DEV rootfstype=vfat rootflags=codepage=437,iocharset=utf8 rw rootdelay=10 panic=15 loglevel=7 init=$REL/$INIT ${EXTRA:-}"; }
case "$1" in
kept) kept; echo;;
cmdline) line;;
load)
  [ "$(cat /proc/sys/kernel/kexec_load_disabled 2>/dev/null)" = 0 ] || { echo "kexec is switched off on this TV"; exit 1; }
  for f in "$IMG" "$INIT" kexec; do [ -s "$f" ] || { echo "missing: $f"; exit 1; }; done
  case "$DEV" in /dev/*) ;; *) echo "run this from the USB stick"; exit 1;; esac
  case "$(line)" in *mmcoops=*|*snapshot*|*wdtlog*|*" resume="*) echo "unsafe boot line, stopping"; exit 1;; esac
  if [ "$INIT" != init ]; then   # LG's own services will run: only on a kernel that cannot write to the flash
    grep -q "flash protection: refused" "$IMG" || { echo "this kernel has no flash protection, stopping"; exit 1; }
    [ "$REL" = /webos26-probe/kexec-test ] || { echo "webos-init has to be in /webos26-probe/kexec-test on the stick"; exit 1; }
    for f in busybox guard units-off; do [ -s $f ] || { echo "missing: $f"; exit 1; }; done
  fi
  rm -f result.txt kernel.log; ./kexec -c -l "$IMG" --command-line="$(line)" || { echo "load failed"; exit 1; }
  echo "loaded: $(cat /sys/kernel/kexec_loaded)";;
unload) ./kexec -c -u; echo "loaded: $(cat /sys/kernel/kexec_loaded)";;
go)
  [ "$2" = AT-THE-TV ] || { echo "only with someone next to the TV: sh kexec-try.sh go AT-THE-TV"; exit 1; }
  [ "$(cat /sys/kernel/kexec_loaded)" = 1 ] || { echo "nothing loaded"; exit 1; }
  [ -d /tmp/w26-drm-test.lock ] && { echo "webOS 26 is running, stop it first"; exit 1; }
  cp kexec /tmp/kexec || exit 1; cd /tmp
  sync; echo s > /proc/sysrq-trigger; sleep 2; echo u > /proc/sysrq-trigger; sleep 3   # all file systems to read-only
  exec /tmp/kexec -e;;
*) sed -n 2,8p "$0"; exit 1;;
esac
