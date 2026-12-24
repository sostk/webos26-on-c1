// guard <program> [args]: start a program that can never create device files or use raw I/O, nor can anything it starts.
// webOS 26's own services would otherwise make themselves nodes for the TV's flash, I2C chips and microcontroller.
#include <errno.h>
#include <linux/capability.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>
int main(int c, char **v) {
  int no[] = { CAP_MKNOD, CAP_SYS_RAWIO };
  for (int i = 0; i < 2; i++) if (prctl(PR_CAPBSET_DROP, no[i], 0, 0, 0)) { perror("guard: capability"); return 1; }
  if (c < 2) return 1;
  execv(v[1], v + 1); fprintf(stderr, "guard: %s: %s\n", v[1], strerror(errno)); return 1;
}
