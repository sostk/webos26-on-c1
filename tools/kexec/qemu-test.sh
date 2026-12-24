#!/bin/bash
# Practise the kexec switch in QEMU: a pretend TV mounts a FAT "USB stick" and runs the same scripts as the real one.
#   KERNEL=<Image without kdriver, with virtio> BUSYBOX=<static arm64> [APPEND=try_extra=crashtest] [ROOTFS=<webos26-rootfs.sqfs: start webOS 26>] [TARGET=<Image to start>] tools/kexec/qemu-test.sh
# Tests the kexec program, scripts and test system. It cannot test LG's hardware or drivers.
set -euo pipefail
cd "$(dirname "$0")"; W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; rm -f out/result.txt out/kernel.log
R=$W/tv; mkdir -p "$R"/{bin,sbin,proc,sys,dev,tmp,etc}; cp "$BUSYBOX" "$R/bin/busybox"
for a in sh mount umount df cat grep awk tail head sed cp rm mkdir sync sleep ls wc tr sort cut id uname dmesg dirname basename reboot readlink echo; do ln -s busybox "$R/bin/$a"; done
cat > "$R/sbin/init" <<'I'
#!/bin/sh
export PATH=/bin:/sbin
mount -t proc proc /proc; mount -t sysfs sysfs /sys; mount -t devtmpfs dev /dev; mount -t tmpfs tmp /tmp
P=/tmp/usb/sda/sda1; mkdir -p $P
for d in /dev/vda /dev/vdb; do mount -t vfat -o iocharset=utf8 $d $P 2>/dev/null && break; done
cd $P/webos26-probe/kexec-test
echo "######## first kernel: check"; sh kexec-check.sh
echo "######## refuses without the safety word"; sh kexec-try.sh go
echo "######## boot line"; sh kexec-try.sh cmdline
echo "######## load, unload, load"; export EXTRA="$(sed -n 's/.*try_extra=\([^ ]*\).*/\1/p' /proc/cmdline)"; grep -q try_webos /proc/cmdline && export INIT=webos-init EXTRA="webos-limit=${EXTRA:-150}"; sh kexec-try.sh load && sh kexec-try.sh unload && sh kexec-try.sh load
echo "######## go"; sh kexec-try.sh go AT-THE-TV
echo "######## STILL HERE: kexec failed"; reboot -f
I
chmod +x "$R/sbin/init"
mkfs.ext4 -q -O ^orphan_file,^metadata_csum_seed,^metadata_csum -d "$R" "$W/tv.img" 32M; truncate -s "$([ -n "${ROOTFS:-}" ] && echo 2600M || echo 200M)" "$W/stick.img"; mkfs.vfat -F 32 "$W/stick.img" >/dev/null
export MTOOLS_SKIP_CHECK=1; mmd -i "$W/stick.img" ::webos26-probe ::webos26-probe/kexec-test
mcopy -i "$W/stick.img" out/kexec out/init out/kexec-check.sh out/kexec-try.sh ::webos26-probe/kexec-test/
mcopy -i "$W/stick.img" "${TARGET:-$KERNEL}" ::webos26-probe/kexec-test/Image
CARD=(); if [ -n "${ROOTFS:-}" ]; then # start webOS 26 itself, with a memory card standing in for the TV's flash (KERNEL needs PCI + SDHCI_PCI)
  mcopy -i "$W/stick.img" out/webos-init out/guard out/units-off out/busybox ::webos26-probe/kexec-test/; mcopy -i "$W/stick.img" "$ROOTFS" ::webos26-probe/webos26-rootfs.sqfs
  head -c 64M /dev/urandom > "$W/card.img"; cp "$W/card.img" "$W/before.img"; APPEND="try_webos ${APPEND:-}"
  CARD=(-device sdhci-pci -drive "file=$W/card.img,format=raw,if=none,id=c" -device sd-card,drive=c)
fi
# boot settings the real TV may have, to prove the dangerous ones are dropped
# disks are numbered backwards here: stick = vda, TV = vdb
timeout "${LIMIT:-240}" qemu-system-aarch64 -M virt,gic-version=2,dtb-randomness=off -cpu cortex-a53 -smp 4 -m "$([ -n "${ROOTFS:-}" ] && echo 3072 || echo 1024)" "${CARD[@]}" -nographic -no-reboot -kernel "$KERNEL" \
  -append "root=/dev/vdb rootfstype=ext4 rw panic=5 console=ttyAMA0 loglevel=4 mmcoops=dump wdtlog=dump snapshot ${APPEND:-}" \
  -drive file="$W/tv.img",format=raw,if=none,id=a -device virtio-blk-device,drive=a \
  -drive file="$W/stick.img",format=raw,if=none,id=b -device virtio-blk-device,drive=b </dev/null > out/qemu.log 2>&1 || echo "emulator rc=$?"
mcopy -n -i "$W/stick.img" ::webos26-probe/kexec-test/result.txt out/result.txt 2>/dev/null && echo "RESULT FILE:" && head -12 out/result.txt || echo "no result.txt"
mcopy -n -i "$W/stick.img" ::webos26-probe/kexec-test/kernel.log out/kernel.log 2>/dev/null && echo "kernel.log: $(wc -l < out/kernel.log) lines" || echo "no kernel.log"
[ -z "${ROOTFS:-}" ] || { cmp "$W/before.img" "$W/card.img" && echo "flash stand-in: unchanged"; }
