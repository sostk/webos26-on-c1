#!/bin/sh
# webOS 26 userland probe for LG C1 (o20n, kernel 4.4) -- run as root on the TV.
# Read-only: mounts the image from USB under /tmp, writes logs only to the USB stick.
# Nothing is written to the TV's flash. Reboot clears everything.
#
# Usage (TV root shell):  sh ./probe.sh [image.sqfs]
#
# The script directory must contain webos26-rootfs.sqfs.

HERE=$(cd "$(dirname "$0")" && pwd)
IMG="${1:-$HERE/webos26-rootfs.sqfs}"   # optional arg: image to test
MNT=/tmp/w26
LOG="$HERE/probe-$(date +%Y%m%d-%H%M%S).log"
T=20   # per-test timeout, seconds
# busybox <=1.29 timeout wants "-t SECS"; coreutils/newer busybox want "SECS"
if timeout -t 1 true 2>/dev/null; then TO="timeout -t $T -s KILL"; else TO="timeout -s KILL $T"; fi

exec >"$LOG" 2>&1
echo "### webOS 26 probe  $(date)"
echo "### log: $LOG"

[ "$(id -u)" = 0 ] || { echo "FATAL: must run as root"; exit 1; }
[ -f "$IMG" ] || { echo "FATAL: $IMG not found"; exit 1; }

section() { echo; echo "================ $* ================"; }

section "host info"
uname -a
cat /etc/starfish-release 2>/dev/null
grep -E 'squashfs|overlay' /proc/filesystems
cat /proc/cpuinfo | grep -m3 -E 'model name|Features|CPU part'
free 2>/dev/null
DM0=$(dmesg 2>/dev/null | wc -l)   # remember where the kernel log was, show only new lines later

section "mount image"
mkdir -p "$MNT"
if ! grep -q " $MNT " /proc/mounts; then
  mount -t squashfs -o loop,ro "$IMG" "$MNT" || { echo "FATAL: mount failed"; dmesg | tail -20; exit 1; }
fi
for d in proc sys dev; do mount --bind /$d "$MNT/$d" 2>&1 || echo "WARN: bind /$d failed"; done
mount -t tmpfs tmpfs "$MNT/tmp" 2>&1 || echo "WARN: tmpfs /tmp failed"
mount -t tmpfs tmpfs "$MNT/run" 2>&1 || echo "WARN: tmpfs /run failed"
mount | grep "$MNT"

# run <name> <cmd...> : run once inside chroot with timeout, record rc
# Environment is set by the C1's own env (outside the chroot), so a broken webOS 26 libc can't hide the result.
run() {
  name=$1; shift
  echo; echo "--- TEST: $name"; echo "    cmd: $*"
  out=/tmp/w26probe.out
  $TO env -i PATH=/usr/bin:/bin:/usr/sbin:/sbin HOME=/tmp TERM=linux \
      chroot "$MNT" "$@" >"$out" 2>&1
  rc=$?
  head -40 "$out"; rm -f "$out"
  case $rc in
    0) v=PASS ;; 124|137) v="HANG/TIMEOUT" ;; 132) v="SIGILL" ;; 134) v="ABORT" ;;
    135) v="SIGBUS" ;; 139) v="SEGV" ;; 159) v="SIGSYS" ;; 126|127) v="NOT-FOUND/EXEC-FAIL" ;; *) v="FAIL rc=$rc" ;;
  esac
  echo "    RESULT: $name => $v"
  echo "$name|$v" >> "$LOG.summary"
}

section "ladder 1: loader + libc"
run ldso-version   /usr/lib/ld-linux.so.3 --version
run busybox-echo   /bin/busybox.nosuid echo hello-from-webos26
run env-true       /usr/bin/env true
run cat-release    /bin/busybox.nosuid cat /etc/starfish-release

section "ladder 2: time / sleep (time64 syscalls expected missing on 4.4)"
run date           /bin/busybox.nosuid date
run sleep-1        /bin/busybox.nosuid sleep 1
run usleep         /bin/busybox.nosuid usleep 200000
run coreutils-date /usr/bin/date +%s.%N
run coreutils-sleep /usr/bin/sleep 1

section "ladder 3: threads / futex"
run python-version /usr/bin/python3 --version
run python-time    /usr/bin/python3 -c "import time;t=time.monotonic();time.sleep(0.2);print('dt',time.monotonic()-t)"
run python-thread  /usr/bin/python3 -c "import threading,time;e=threading.Event();threading.Thread(target=lambda:(time.sleep(0.1),e.set())).start();print('event',e.wait(5))"
run python-lock-timeout /usr/bin/python3 -c "import threading;l=threading.Lock();l.acquire();print('timed acquire',l.acquire(timeout=0.3))"

section "ladder 4: runtimes"
run node-version   /usr/bin/node --version
run node-timer     /usr/bin/node -e "setTimeout(()=>console.log('timer ok'),200)"
run node-worker    /usr/bin/node -e "const{Worker}=require('worker_threads');new Worker('process.exit(0)',{eval:true}).on('exit',c=>console.log('worker exit',c))"
run systemd-version /lib/systemd/systemd --version

section "kernel messages during tests"
dmesg 2>/dev/null | tail -n +$((DM0+1)) | tail -120

section "summary"
cat "$LOG.summary"

section "cleanup"
for d in run tmp dev sys proc; do umount "$MNT/$d" 2>/dev/null; done
umount "$MNT" && echo "unmounted"
sync
echo "### done"
