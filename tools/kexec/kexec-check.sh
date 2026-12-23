#!/bin/sh
# Read-only: can this C1 kexec, and which boot details would a new kernel need? Loads nothing, changes nothing on the TV.
#   sh kexec-check.sh      details go to kexec-check/ next to this script (on the USB stick)
# PRIVATE: cmdline, fdt and iomem can contain the serial number or MAC addresses. Do not publish that folder.
HERE=$(cd "$(dirname "$0")" && pwd); O="$HERE/kexec-check"; mkdir -p "$O" || exit 1
exec </dev/null
echo "kernel:            $(uname -r)"
echo "root:              $([ "$(id -u)" = 0 ] && echo yes || echo NO)"
d=$(cat /proc/sys/kernel/kexec_load_disabled 2>/dev/null); echo "kexec switched off: $(case "$d" in 0) echo "no (good)";; 1) echo "YES - blocked until restart";; *) echo "unknown, no kexec in this kernel?";; esac)"
echo "already loaded:    $(cat /sys/kernel/kexec_loaded 2>/dev/null)"
echo "CPU cores online:  $(cat /sys/devices/system/cpu/online)"
echo "boot details file: $([ -s /sys/firmware/fdt ] && echo "yes, $(wc -c < /sys/firmware/fdt) bytes" || echo NO)"
echo "random seed entry:  $(grep -c kaslr-seed /sys/firmware/fdt 2>/dev/null) (must be 0, or the kexec program refuses)"
echo "stick:             $(grep "$(df "$HERE" | tail -1 | awk '{print $1}') " /proc/mounts | head -1 | cut -d' ' -f1-3)"
echo "free memory:       $(grep MemAvailable /proc/meminfo | tr -s ' ')"
cp /proc/cmdline "$O/cmdline"; cp /sys/firmware/fdt "$O/fdt" 2>/dev/null; cp /proc/iomem "$O/iomem"; cp /proc/config.gz "$O/" 2>/dev/null
cp /proc/partitions /proc/modules "$O/"; dmesg > "$O/dmesg" 2>/dev/null
echo "settings a test would keep: $(sh "$HERE/kexec-try.sh" kept)"
echo "settings it would drop:     $(for w in $(cat /proc/cmdline); do echo "${w%%=*}"; done | sort -u | tr '\n' ' ') (names only, includes kept ones)"
sync; echo "saved to $O"
