// Test system for a kexec attempt on the C1: first program (init) of the new kernel, run straight from the USB stick.
// Writes what it finds to result.txt next to itself, shows colour bars on /dev/fb0, then restarts the TV.
// It only opens the stick's own files, /proc, /sys, /dev/kmsg and /dev/fb0; it never touches the TV's storage.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/klog.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
static int out = -1, kmsg = -1; static char buf[1 << 20];
static void say(const char *f, ...) {
  char l[512]; va_list a; va_start(a, f); int n = vsnprintf(l, sizeof l - 1, f, a); va_end(a);
  if (n > (int)sizeof l - 2) n = sizeof l - 2;
  l[n++] = '\n'; if (out >= 0) { write(out, l, n); syncfs(out); } if (kmsg >= 0) write(kmsg, l, n);
}
static void dump(const char *p) {
  int f = open(p, O_RDONLY); ssize_t n; say("--- %s%s", p, f < 0 ? ": not there" : ""); if (f < 0) return;
  while ((n = read(f, buf, sizeof buf)) > 0) if (out >= 0) write(out, buf, n);
  close(f); if (out >= 0) syncfs(out);
}
static void bars(void) {
  struct fb_var_screeninfo v; struct fb_fix_screeninfo x; int f = open("/dev/fb0", O_RDWR);
  if (f < 0) { say("screen: no /dev/fb0 (errno %d)", errno); return; }
  if (ioctl(f, FBIOGET_VSCREENINFO, &v) || ioctl(f, FBIOGET_FSCREENINFO, &x) || v.bits_per_pixel != 32 || x.line_length > sizeof buf) { say("screen: unexpected mode"); close(f); return; }
  static const unsigned c[] = { 0xffffffff, 0xffffff00, 0xff00ffff, 0xff00ff00, 0xffff00ff, 0xffff0000, 0xff0000ff, 0xff000000 };
  for (unsigned i = 0; i < x.line_length / 4; i++) ((unsigned *)buf)[i] = c[(i * 8 / (v.xres ? v.xres : 1)) & 7];
  long w = 0; for (unsigned y = 0; y < v.yres_virtual; y++) { ssize_t n = write(f, buf, x.line_length); if (n <= 0) break; w += n; }
  int p = ioctl(f, FBIOPAN_DISPLAY, &v), b = ioctl(f, FBIOBLANK, 0);
  say("screen: %ux%u, wrote %ld bytes, pan %d, unblank %d (colour bars for 10 s if the panel is alive)", v.xres, v.yres, w, p, b); close(f);
}
// Copies kernel messages to kernel.log on the stick as they appear (from the first one on), so a later crash still leaves a log.
static void follow(const char *path) {
  static char l[8192]; int in = open("dev/kmsg", O_RDONLY | O_NONBLOCK), f = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (in < 0 || f < 0) _exit(1);
  for (int dirty = 0;;) { // write whatever is there, then syncfs: on FAT, fsync alone does not save the new file's directory entry
    ssize_t n = read(in, l, sizeof l);
    if (n > 0) { write(f, l, n); dirty = 1; continue; }
    if (n < 0 && errno != EAGAIN && errno != EPIPE && errno != EINTR) _exit(1);
    if (errno == EPIPE) continue;
    if (dirty) { syncfs(f); dirty = 0; }
    struct pollfd p = { in, POLLIN, 0 }; poll(&p, 1, -1);
  }
}
int main(int c, char **v) {
  if (getpid() != 1) { fprintf(stderr, "only for use as init of the test kernel\n"); return 1; }
  if (!fork()) { sleep(90); sync(); reboot(RB_AUTOBOOT); _exit(0); } // whatever happens below, restart after 90 s
  char dir[256] = "/", p[300]; // the kernel starts us as init=<path>: argv[0] is that path
  if (c && strrchr(v[0], '/')) { snprintf(dir, sizeof dir, "%s", v[0]); *(strrchr(dir, '/') + 1) = 0; }
  snprintf(p, sizeof p, "%smnt", dir); mkdir(p, 0755); chdir(p); // /proc etc. need not exist on the stick: mount them below mnt/
  int r = 0; const char *fs[] = { "proc", "sysfs", "devtmpfs" }, *at[] = { "proc", "sys", "dev" };
  snprintf(p, sizeof p, "%sresult.txt", dir); out = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  say("KEXEC WORKED: the new kernel started and is running %s", v[0]);
  for (int i = 0; i < 3; i++) { mkdir(at[i], 0755); if (mount(fs[i], at[i], fs[i], 0, NULL)) say("mount %s: errno %d", fs[i], errno); else r++; }
  snprintf(p, sizeof p, "%skernel.log", dir); pid_t fp = fork(); if (!fp) follow(p);
  kmsg = open("dev/kmsg", O_WRONLY);
  snprintf(p, sizeof p, "%smnt/dev", dir); mkdir("/dev", 0755); mount(p, "/dev", NULL, MS_BIND, NULL);
  dump("proc/version"); dump("proc/uptime"); dump("proc/cmdline"); dump("sys/devices/system/cpu/online"); dump("proc/meminfo"); dump("proc/partitions"); dump("proc/interrupts"); dump("proc/fb");
  bars();
  for (int i = 1; i < c; i++) if (!strcmp(v[i], "crashtest")) { // emulator only: does the log on the stick survive a kernel crash?
    say("crash test: crashing the kernel on purpose"); sleep(1); int t = open("proc/sysrq-trigger", O_WRONLY); write(t, "c", 1); }
  sleep(10);
  int n = klogctl(3, buf, sizeof buf); say("--- kernel log (%d bytes)", n); if (n > 0 && out >= 0) write(out, buf, n);
  say("\nfinished, restarting"); usleep(300000); if (fp > 0) { kill(fp, SIGTERM); waitpid(fp, NULL, 0); } syncfs(out); close(out); out = -1; sync();
  mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL); sync();
  reboot(RB_AUTOBOOT); for (;;) pause();
}
