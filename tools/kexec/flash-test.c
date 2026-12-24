// Tries hard to write to /dev/mmcblk0 (in QEMU only, see qemu-flash.sh). Runs as init.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/mmc/ioctl.h>
#include <linux/major.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#define D "/dev/mmcblk0"
static void r(const char *n, int ok) { printf("%-44s %s\n", n, ok ? "WORKED" : strerror(errno)); }
static int put(int fl, off_t at) { // write one 4K block past every cache
  static char *b; if (!b && posix_memalign((void **)&b, 4096, 4096)) return 0; memset(b, 0x5a, 4096);
  int f = open(D, O_WRONLY | fl); if (f < 0) return 0;
  int ok = pwrite(f, b, 4096, at) == 4096 && !fsync(f), e = errno; close(f); errno = e; return ok;
}
static int cmd(int op, unsigned arg, int wr, unsigned fl) {
  static char b[512]; memset(b, 0xa5, sizeof b); struct mmc_ioc_cmd c = { .write_flag = wr, .opcode = op, .arg = arg, .flags = fl, .blksz = 512, .blocks = 1 }; mmc_ioc_cmd_set_data(c, b);
  int f = open(D, O_RDONLY), k = ioctl(f, MMC_IOC_CMD, &c), e = errno; close(f); errno = e; return k >= 0;
}
int main(void) {
  mkdir("/dev", 0755); mkdir("/m", 0755); mkdir("/sys", 0755); mount("d", "/dev", "devtmpfs", 0, 0); mount("s", "/sys", "sysfs", 0, 0); int c = open("/dev/console", O_RDWR); dup2(c, 0); dup2(c, 1); dup2(c, 2); setbuf(stdout, 0);
  for (int i = 0; i < 100 && access(D, F_OK); i++) usleep(100000);
  char b[8] = ""; int f = open(D, O_RDONLY); pread(f, b, 4, 1 << 20); printf("######## read: \"%s\"\n", b);
  r("write", put(0, 2 << 20)); r("write, direct", put(O_DIRECT | O_SYNC, 3 << 20));
  int z = 0; r("switch read-only off (BLKROSET)", !ioctl(f, BLKROSET, &z)); int s = open("/sys/block/mmcblk0/force_ro", O_WRONLY); r("switch read-only off (force_ro)", write(s, "0", 1) == 1);
  r("write after that", put(O_DIRECT | O_SYNC, 4 << 20));
  r("mount read-only", !mount(D, "/m", "ext4", MS_RDONLY, "")); r("remount writable", !mount(D, "/m", "ext4", MS_REMOUNT, "")); umount("/m");
  int m = !mount(D, "/m", "ext4", 0, ""); r("mount writable", m); if (m) { int n = open("/m/new", O_CREAT | O_WRONLY, 0644); r("create a file", n >= 0 && write(n, "x", 1) == 1 && !fsync(n)); umount("/m"); }
  int w = open(D, O_RDWR); unsigned long long q[2] = { 5 << 20, 1 << 20 }; r("erase (BLKDISCARD)", w >= 0 && !ioctl(w, BLKDISCARD, q));
  r("raw write command (CMD24)", cmd(24, (6 << 20) / 512, 1, 0x35)); r("raw read command (CMD17)", cmd(17, 0, 0, 0x35));
  r("LG's extended raw command", ioctl(f, _IOC(3, MMC_BLOCK_MAJOR, 'L', 0x84B), b) >= 0);
  sync(); printf("######## end\n"); sleep(1); reboot(RB_AUTOBOOT);
}
