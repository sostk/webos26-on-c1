/* netbridge: gives webOS 26 (chroot) working network control through the C1's own connection service.
 *
 *   webOS 26 app -> chroot bus -> fakesvc (as /usr/sbin/webos-connman-adapter) -> socketpair -> this program (outside
 *   the chroot) -> C1 luna-send -> the C1's webos-connman-adapter -> connman / wpa_supplicant -> Wi-Fi chip
 *
 * Only the C1's service ever drives the radio; webOS 26's own adapter never runs. Both speak the same API.
 *   netbridge <chroot dir> <program in chroot> [NAME=VALUE...]
 * Env: W26_NET_RW=1 forwards requests that change the network (connect, setstate, ...); otherwise they are refused.
 * Static binary (the C1's glibc is older than the build host's). Payloads are never logged: they can hold passwords.
 *
 * Packets (SOCK_SEQPACKET): to bridge "C <id> <sub 0|1> <service> <path/method>\n<payload>" or "X <id>";
 * from bridge "R <id> <reply json>" (last=0) or "E <id> <reply json>" (request finished).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAXREQ 128
#define MAXMSG 500000
struct req { int used, id, fd, sub, replied; pid_t pid; size_t len; char *buf; } R[MAXREQ];
static int sock;

static const char *const RO[] = {
  "com.webos.service.connectionmanager /getStatus", "com.webos.service.connectionmanager /getstatus",
  "com.webos.service.connectionmanager /getUserStatus", "com.webos.service.connectionmanager /getinfo",
  "com.webos.service.connectionmanager /checkinternetstatus", "com.webos.service.connectionmanager /findProxyForURL",
  "com.webos.service.connectionmanager /monitorActivity",
  "com.webos.service.wifi /getstatus", "com.webos.service.wifi /findnetworks", "com.webos.service.wifi /getNetworks",
  "com.webos.service.wifi /scan", "com.webos.service.wifi /getprofile", "com.webos.service.wifi /getprofilelist",
  "com.webos.service.wifi /p2p/getstate", "com.webos.service.wifi /p2p/getdevicename",
  "com.webos.service.wifi /tethering/getState",
  "com.webos.service.factorymanager /getFactoryOpt", /* model name etc.; queries only */
  /* sdx: LG's server client, signed in as this TV. /send could make any signed request, so start() lets through only one fixed
   * read-only query (the agreements list). Sign-in headers, device ids and everything that sets state stay unavailable. */
  "com.webos.service.sdx /send", "com.webos.service.sdx /getServerUrl", "com.webos.service.sdx /getServer",
  "com.webos.service.sdx /getServerList", "com.webos.service.sdx /getCountryCodePath",
  "com.webos.service.sdx /getDeviceAuthenticationStatus", NULL };
static const char *const RW[] = {
  "com.webos.service.connectionmanager /setipv4", "com.webos.service.connectionmanager /setipv6",
  "com.webos.service.connectionmanager /setdns", "com.webos.service.connectionmanager /setProxy",
  "com.webos.service.connectionmanager /setstate",
  "com.webos.service.wifi /connect", "com.webos.service.wifi /changeNetwork", "com.webos.service.wifi /cancel",
  "com.webos.service.wifi /setstate", "com.webos.service.wifi /deleteprofile", "com.webos.service.wifi /startwps",
  "com.webos.service.wifi /cancelwps", "com.webos.service.wifi /createwpspin", NULL };
static int in(const char *const *l, const char *k) { for (; *l; l++) if (!strcmp(*l, k)) return 1; return 0; }

static void out(char kind, int id, const char *s, size_t n) {
  static char b[MAXMSG + 32];
  if (n > MAXMSG) { s = "{\"returnValue\":false,\"errorCode\":-1,\"errorText\":\"reply too large\"}"; n = strlen(s); }
  int h = sprintf(b, "%c %d ", kind, id); memcpy(b + h, s, n);
  if (send(sock, b, h + n, MSG_NOSIGNAL) < 0) fprintf(stderr, "netbridge: send: %s\n", strerror(errno));
}
static void fail(int id, const char *why) {
  char b[200]; int n = snprintf(b, sizeof b, "{\"returnValue\":false,\"errorCode\":-1,\"errorText\":\"%s\"}", why); out('E', id, b, n);
}
static void drop(struct req *r) {
  if (r->pid > 0) { kill(r->pid, SIGTERM); waitpid(r->pid, NULL, 0); }
  close(r->fd); free(r->buf); memset(r, 0, sizeof *r);
}
static void start(int id, int sub, const char *svc, const char *path, const char *payload) {
  char key[200], uri[220]; snprintf(key, sizeof key, "%s %s", svc, path);
  int rw = in(RW, key); const char *e = getenv("W26_NET_RW");
  if (!rw && !in(RO, key)) { fprintf(stderr, "netbridge: not allowed: %s\n", key); fail(id, "not available through the bridge"); return; }
  if (rw && !(e && *e == '1')) { fprintf(stderr, "netbridge: read-only, refused: %s\n", key); fail(id, "network is read-only in this session"); return; }
  if (!strcmp(key, "com.webos.service.sdx /send")) {
    if (sub || !strstr(payload, "\"sdp_init\"") || !strstr(payload, "\"REQ_SSL_GET_METHOD\"")) { fprintf(stderr, "netbridge: refused an sdx request\n"); fail(id, "not available through the bridge"); return; }
    payload = "{\"serviceName\":\"sdp_init\",\"url\":\"services\",\"methodType\":\"REQ_SSL_GET_METHOD\"}"; /* never the caller's text */
  }
  struct req *r = NULL; for (int i = 0; i < MAXREQ; i++) if (!R[i].used) { r = &R[i]; break; }
  int p[2];
  if (!r || pipe2(p, O_CLOEXEC) < 0) { fail(id, "bridge busy"); return; }
  snprintf(uri, sizeof uri, "luna://%s%s", svc, path);
  pid_t pid = fork();
  if (pid == 0) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    int n = open("/dev/null", O_RDWR); dup2(n, 0); dup2(p[1], 1); dup2(n, 2);
    if (sub) execl("/usr/bin/luna-send", "luna-send", "-i", uri, payload, (char *)NULL);
    else execl("/usr/bin/luna-send", "luna-send", "-n", "1", uri, payload, (char *)NULL);
    _exit(127);
  }
  close(p[1]);
  if (pid < 0) { close(p[0]); fail(id, "bridge busy"); return; }
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  *r = (struct req){ .used = 1, .id = id, .fd = p[0], .sub = sub, .pid = pid, .buf = malloc(MAXMSG) };
  fprintf(stderr, "netbridge: %s%s%s\n", key, sub ? " (subscribe)" : "", rw ? " [change]" : "");
}
/* length of the first complete JSON object in b (0: incomplete); replies may span lines */
static size_t json_end(const char *b, size_t n) {
  int depth = 0, str = 0;
  for (size_t i = 0; i < n; i++) {
    char c = b[i];
    if (str) { if (c == '\\') i++; else if (c == '"') str = 0; }
    else if (c == '"') str = 1;
    else if (c == '{') depth++;
    else if (c == '}' && --depth == 0) return i + 1;
  }
  return 0;
}
static void pump(struct req *r) {
  for (;;) {
    ssize_t n = read(r->fd, r->buf + r->len, MAXMSG - r->len);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n <= 0) { /* luna-send ended */
      if (!r->replied || r->sub) fail(r->id, "no reply from the TV's own service");
      drop(r); return;
    }
    r->len += n;
    for (;;) {
      size_t skip = 0; while (skip < r->len && r->buf[skip] != '{') skip++;
      r->len -= skip; memmove(r->buf, r->buf + skip, r->len);
      size_t l = json_end(r->buf, r->len); if (!l) break;
      if (r->sub || !r->replied) out(r->sub ? 'R' : 'E', r->id, r->buf, l);
      r->replied = 1; r->len -= l; memmove(r->buf, r->buf + l, r->len);
    }
    if (r->len == MAXMSG) { fail(r->id, "reply too large"); r->replied = 1; r->sub = 0; drop(r); return; }
  }
}

int main(int argc, char **argv) {
  int s[2], buf = 4 * MAXMSG; setvbuf(stderr, NULL, _IOLBF, 0); signal(SIGPIPE, SIG_IGN);
  if (argc < 3 || socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, s) < 0) { fprintf(stderr, "usage: netbridge <chroot> <program> [NAME=VALUE...]\n"); return 1; }
  for (int i = 0; i < 2; i++) setsockopt(s[i], SOL_SOCKET, SO_SNDBUFFORCE, &buf, sizeof buf);
  pid_t child = fork();
  if (child == 0) {
    char *env[32], fdv[32]; int n = 0, fd = fcntl(s[1], F_DUPFD, 3); /* the copy is not close-on-exec */
    snprintf(fdv, sizeof fdv, "W26_NET_FD=%d", fd); env[n++] = fdv;
    for (int i = 3; i < argc && n < 31; i++) env[n++] = argv[i];
    env[n] = NULL;
    if (chroot(argv[1]) || chdir("/")) { perror("netbridge: chroot"); _exit(1); }
    execle(argv[2], argv[2], (char *)NULL, env); perror("netbridge: exec"); _exit(127);
  }
  close(s[1]); sock = s[0];
  fprintf(stderr, "netbridge: %s network control\n", getenv("W26_NET_RW") && *getenv("W26_NET_RW") == '1' ? "full" : "read-only");
  static char m[MAXMSG + 1];
  for (;;) {
    struct pollfd p[MAXREQ + 1] = { { .fd = sock, .events = POLLIN } }; struct req *q[MAXREQ + 1]; int n = 1;
    for (int i = 0; i < MAXREQ; i++) if (R[i].used) { p[n].fd = R[i].fd; p[n].events = POLLIN; q[n++] = &R[i]; }
    if (poll(p, n, -1) < 0) { if (errno == EINTR) continue; break; }
    for (int i = 1; i < n; i++) if (p[i].revents) pump(q[i]);
    if (!p[0].revents) continue;
    ssize_t l = recv(sock, m, MAXMSG, 0);
    if (l <= 0) break; /* chroot side gone */
    m[l] = 0; int id, sub; char svc[80], path[80];
    if (sscanf(m, "X %d", &id) == 1) { for (int i = 0; i < MAXREQ; i++) if (R[i].used && R[i].id == id) drop(&R[i]); }
    else if (sscanf(m, "C %d %d %79s %79s", &id, &sub, svc, path) == 4 && strchr(m, '\n')) start(id, sub, svc, path, strchr(m, '\n') + 1);
  }
  for (int i = 0; i < MAXREQ; i++) if (R[i].used) drop(&R[i]);
  kill(child, SIGTERM); int st = 0; waitpid(child, &st, 0); fprintf(stderr, "netbridge: ended\n");
  return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}
