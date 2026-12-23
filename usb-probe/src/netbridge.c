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
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAXREQ 128
#define MAXMSG 500000
struct req { int used, id, fd, sub, replied, load; pid_t pid; size_t len; char *buf; } R[MAXREQ];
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
/* media: com.webos.media runs on the C1's hardware decoder. Web addresses only, and only pipelines created through this bridge. */
static const char *const MEDIA[] = { "/load", "/subscribe", "/unsubscribe", "/play", "/pause", "/seek", "/unload", "/setPlayRate",
  "/setVolume", "/setAudioMute", "/setUpdateInterval", "/setUpdateIntervalKV", "/selectTrack", "/notifyForeground",
  "/notifyBackground", "/w26window", NULL }; /* w26window: from our videooutputd stand-in, never sent on */
#define MS "com.webos.media"
#define VO "luna://com.webos.service.videooutput"
#define MAPP "com.webos.app.w26media"
static struct media { char id[40], win[400]; pid_t reg; int port; } M[8];
static struct esp { int ctl; pid_t pid; size_t len; char id[40], buf[4096]; } ES[4]; /* streaming players (src/esplayer.c) */
static char es_bin[300];
static volatile sig_atomic_t quit;
static void on_term(int s) { (void)s; quit = 1; }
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
static int jstr(const char *, const char *, char *, size_t); static struct media *mfind(const char *); static void mclose(struct media *, int); static void mwindow(struct media *, const char *);
static void start(int id, int sub, const char *svc, const char *path, const char *payload) {
  static char mb[40000]; int isload = 0, media = !strcmp(svc, MS);
  if (media) {
    const char *t = getenv("W26_MEDIA_TRACE"); if (t && *t == '1') fprintf(stderr, "trace: %s %.1500s\n", path, payload); /* tests only */
    char u[8192], mid[40]; const char *f;
    if (!in(MEDIA, path)) { fprintf(stderr, "netbridge: media: not allowed: %s\n", path); fail(id, "not available through the bridge"); return; }
    if (!strcmp(path, "/load")) {
      if (!jstr(payload, "uri", u, sizeof u) || (strncmp(u, "http:", 5) && strncmp(u, "https:", 6))) { fprintf(stderr, "netbridge: media: only web addresses\n"); fail(id, "only web addresses can be played"); return; }
      for (int i = isload = 0; i < 8; i++) if (!*M[i].id) isload = 1;
      if (!isload) { fail(id, "too many players"); return; }
      static char ck[16384], ua[1024], rf[8192]; /* the page's own request headers, for sites that check them */
      if (!jstr(payload, "cookies", ck, sizeof ck)) *ck = 0;
      if (!jstr(payload, "userAgent", ua, sizeof ua)) *ua = 0;
      if (!jstr(payload, "referer", rf, sizeof rf)) *rf = 0;
      snprintf(mb, sizeof mb, "{\"uri\":\"%s\",\"type\":\"media\",\"payload\":{\"option\":{\"appId\":\"" MAPP "\",\"transmission\":{\"httpHeader\":"
        "{\"cookies\":\"%s\",\"userAgent\":\"%s\",\"referer\":\"%s\"}}}}}", u, ck, ua, rf); payload = mb; /* nothing else of the caller's */
    } else {
      int con = !strcmp(path, "/notifyForeground") || !strcmp(path, "/notifyBackground"); /* these two name the player "connectionId" */
      if (con && jstr(payload, "connectionId", mid, sizeof mid) && mfind(mid)) { snprintf(mb, sizeof mb, "{\"connectionId\":\"%s\"}", mid); payload = mb; }
      else if (!jstr(payload, "mediaId", mid, sizeof mid) || !mfind(mid) || ((f = strstr(payload, "\"mediaId\"")) && strstr(f + 9, "\"mediaId\""))) { fprintf(stderr, "netbridge: media: %s: not our player\n", path); fail(id, "unknown player"); return; }
      if (!strcmp(path, "/unload")) mclose(mfind(mid), 0);
      if (!strcmp(path, "/w26window")) { mwindow(mfind(mid), payload); out('E', id, "{\"returnValue\":true}", 20); return; }
    }
  }
  char key[200], uri[220]; snprintf(key, sizeof key, "%s %s", svc, path);
  int rw = in(RW, key); const char *e = getenv("W26_NET_RW");
  if (!media && !rw && !in(RO, key)) { fprintf(stderr, "netbridge: not allowed: %s\n", key); fail(id, "not available through the bridge"); return; }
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
    prctl(PR_SET_PDEATHSIG, SIGTERM); signal(SIGTERM, SIG_DFL);
    int n = open("/dev/null", O_RDWR); dup2(n, 0); dup2(p[1], 1); dup2(n, 2);
    if (sub) execl("/usr/bin/luna-send", "luna-send", "-i", uri, payload, (char *)NULL);
    else execl("/usr/bin/luna-send", "luna-send", "-n", "1", uri, payload, (char *)NULL);
    _exit(127);
  }
  close(p[1]);
  if (pid < 0) { close(p[0]); fail(id, "bridge busy"); return; }
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  *r = (struct req){ .used = 1, .id = id, .fd = p[0], .sub = sub, .load = isload, .pid = pid, .buf = malloc(MAXMSG + 1) };
  fprintf(stderr, "netbridge: %s%s%s\n", key, sub ? " (subscribe)" : "", rw ? " [change]" : "");
}
/* first string value of "key" in j, still JSON-escaped; 0 if absent or too long */
static int jstr(const char *j, const char *key, char *o, size_t max) {
  char k[48]; snprintf(k, sizeof k, "\"%s\"", key); const char *p = strstr(j, k); if (!p) return 0;
  p += strlen(k); while (*p == ' ') p++; if (*p++ != ':') return 0; while (*p == ' ') p++; if (*p++ != '"') return 0;
  size_t n = 0; for (; *p && *p != '"'; p++) { if (n + 3 > max) return 0; if (*p == '\\' && p[1]) o[n++] = *p++; o[n++] = *p; }
  o[n] = 0; return *p == '"';
}
static struct media *mfind(const char *id) { for (int i = 0; i < 8; i++) if (*M[i].id && !strcmp(M[i].id, id)) return &M[i]; return NULL; }
static pid_t luna(int keep, const char *uri, const char *payload, int fd) {
  pid_t p = fork();
  if (p == 0) {
    prctl(PR_SET_PDEATHSIG, SIGTERM); signal(SIGTERM, SIG_DFL);
    int n = open("/dev/null", O_RDWR); dup2(n, 0); dup2(fd < 0 ? n : fd, 1); dup2(n, 2);
    if (keep) execl("/usr/bin/luna-send", "luna-send", "-i", uri, payload, (char *)NULL);
    else execl("/usr/bin/luna-send", "luna-send", "-n", "1", "-w", "4000", uri, payload, (char *)NULL);
    _exit(127);
  }
  return p;
}
static int say(const char *uri, const char *payload) { /* 1 if the C1 answered returnValue:true */
  char b[600]; size_t n = 0; ssize_t l; int p[2]; if (pipe2(p, O_CLOEXEC) < 0) return 0;
  pid_t c = luna(0, uri, payload, p[1]); close(p[1]);
  while (n < sizeof b - 1 && ((l = read(p[0], b + n, sizeof b - 1 - n)) > 0 || (l < 0 && errno == EINTR))) if (l > 0) n += l;
  b[n] = 0; close(p[0]); if (c > 0) while (waitpid(c, NULL, 0) < 0 && errno == EINTR) ;
  int ok = strstr(b, "\"returnValue\":true") || strstr(b, "\"returnValue\": true");
  fprintf(stderr, "netbridge: %s %s%s\n", strstr(uri, "com."), ok ? "ok" : "FAILED ", ok ? "" : b); return ok;
}
static int jrect(const char *j, const char *key, int *v) { /* {"x":..,"y":..,"width":..,"height":..} in any order */
  static const char *const n[] = { "\"x\":", "\"y\":", "\"width\":", "\"height\":" };
  char k[40], b[160]; snprintf(k, sizeof k, "\"%s\"", key); const char *p = strstr(j, k), *e; if (!p || !(p = strchr(p, '{')) || !(e = strchr(p, '}')) || e - p >= (long)sizeof b) return 0;
  memcpy(b, p, e - p); b[e - p] = 0;
  for (int i = 0; i < 4; i++) { if (!(p = strstr(b, n[i]))) return 0; v[i] = atoi(p + strlen(n[i])); if (v[i] < -8192 || v[i] > 8192) return 0; }
  return 1;
}
static void mwindow(struct media *m, const char *j) { /* where webOS 26 wants the video; remembered until the decoder is connected */
  int d[4], a[4], o[4], n; if (!jrect(j, "displayOutput", d)) return;
  n = snprintf(m->win, sizeof m->win, "{\"sink\":\"MAIN\",\"fullScreen\":false,\"context\":\"%s\",\"displayOutput\":{\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d}", m->id, d[0], d[1], d[2], d[3]);
  if (jrect(j, "sourceInput", a) && jrect(j, "originalInput", o) && a[2] > 0 && a[3] > 0 && o[2] > 0 && o[3] > 0)
    n += snprintf(m->win + n, sizeof m->win - n, ",\"sourceInput\":{\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d},\"originalInput\":{\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d}", a[0], a[1], a[2], a[3], o[0], o[1], o[2], o[3]);
  snprintf(m->win + n, sizeof m->win - n, "}");
  fprintf(stderr, "netbridge: video window %d,%d %dx%d\n", d[0], d[1], d[2], d[3]);
  if (m->port >= 0) say(VO "/display/setDisplayWindow", m->win);
}
static void mdisplay(struct media *m, const char *ev) { /* decoder known: put it on the TV's video layer, full screen */
  const char *v = strstr(ev, "\"vdec_ch\":"); char p[500]; int w = 0, h = 0; if (!v || m->port >= 0) return;
  m->port = atoi(v + 10); const char *q;
  if ((q = strstr(ev, "\"width\":"))) w = atoi(q + 8);
  if ((q = strstr(ev, "\"height\":"))) h = atoi(q + 9);
  if (m->port < 0 || w <= 0 || h <= 0) { m->port = -1; return; }
  snprintf(p, sizeof p, "{\"context\":\"%s\",\"appId\":\"" MAPP "\",\"subscribe\":true}", m->id); m->reg = luna(1, VO "/register", p, -1); usleep(400000);
  snprintf(p, sizeof p, "{\"outputMode\":\"DISPLAY\",\"sink\":\"MAIN\",\"source\":\"VDEC\",\"sourcePort\":%d,\"appId\":\"" MAPP "\",\"context\":\"%s\"}", m->port, m->id); say(VO "/connect", p);
  snprintf(p, sizeof p, "{\"sink\":\"MAIN\",\"contentType\":\"media\",\"frameRate\":30,\"width\":%d,\"height\":%d,\"scanType\":\"progressive\",\"context\":\"%s\"}", w, h, m->id); say(VO "/setVideoData", p);
  snprintf(p, sizeof p, "{\"sink\":\"MAIN\",\"fullScreen\":true,\"displayOutput\":{\"x\":0,\"y\":0,\"width\":1920,\"height\":1080},\"context\":\"%s\"}", m->id); say(VO "/display/setDisplayWindow", *m->win ? m->win : p);
}
static void mclose(struct media *m, int unload) {
  char p[160]; if (!*m->id) return;
  if (m->port >= 0) {
    snprintf(p, sizeof p, "{\"sink\":\"MAIN\",\"context\":\"%s\"}", m->id); say(VO "/disconnect", p);
    snprintf(p, sizeof p, "{\"context\":\"%s\"}", m->id); say(VO "/unregister", p);
  }
  if (m->reg > 0) { kill(m->reg, SIGTERM); waitpid(m->reg, NULL, 0); }
  if (unload) { snprintf(p, sizeof p, "{\"mediaId\":\"%s\"}", m->id); say("luna://" MS "/unload", p); }
  memset(m, 0, sizeof *m); m->port = -1;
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
      if (r->load || r->sub) {
        char c = r->buf[l], mid[40]; r->buf[l] = 0; struct media *m = NULL;
        if (jstr(r->buf, "mediaId", mid, sizeof mid)) {
          m = mfind(mid);
          if (r->load && !m) for (int i = 0; i < 8; i++) if (!*M[i].id) { m = &M[i]; memset(m, 0, sizeof *m); m->port = -1; strcpy(m->id, mid); break; }
        }
        if (r->sub && strstr(r->buf, "\"vdec_ch\":")) { if (!m) for (int i = 0; i < 8; i++) if (*M[i].id && M[i].port < 0) m = &M[i]; if (m) mdisplay(m, r->buf); }
        r->buf[l] = c;
      }
      if (r->sub || !r->replied) out(r->sub ? 'R' : 'E', r->id, r->buf, l);
      r->replied = 1; r->len -= l; memmove(r->buf, r->buf + l, r->len);
    }
    if (r->len == MAXMSG) { fail(r->id, "reply too large"); r->replied = 1; r->sub = 0; drop(r); return; }
  }
}

/* streaming: webOS 26's browser engine connects here (src/eswrap.c); each connection gets its own C1-side player process */
static int es_listen(const char *root) {
  struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s/tmp/w26-es.sock", root); unlink(a.sun_path);
  int f = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (f < 0 || bind(f, (void *)&a, sizeof a) || listen(f, 4)) { perror("netbridge: streaming socket"); return -1; }
  chmod(a.sun_path, 0777); return f; /* the browser does not run as root */
}
static void es_env(void) { /* same library and plugin paths as the C1's own player process */
  DIR *d = opendir("/proc"); struct dirent *x; char p[300], c[32]; static char b[16384];
  while (d && (x = readdir(d))) {
    if (*x->d_name < '0' || *x->d_name > '9') continue;
    snprintf(p, sizeof p, "/proc/%s/comm", x->d_name); int f = open(p, O_RDONLY); if (f < 0) continue;
    ssize_t n = read(f, c, sizeof c - 1); close(f); if (n <= 0 || strncmp((c[n] = 0, c), "starfish-media-", 15)) continue;
    snprintf(p, sizeof p, "/proc/%s/root", x->d_name); n = readlink(p, c, sizeof c); if (n != 1) continue; /* not one inside the chroot */
    snprintf(p, sizeof p, "/proc/%s/environ", x->d_name); if ((f = open(p, O_RDONLY)) < 0) continue;
    n = read(f, b, sizeof b - 1); close(f); if (n <= 0) continue;
    b[n] = 0; for (char *s = b; s < b + n; s += strlen(s) + 1) if (!strncmp(s, "GST_", 4) || !strncmp(s, "LD_", 3) || !strncmp(s, "HOME=", 5)) putenv(s);
    break;
  }
}
static void es_accept(int lf) {
  int c = accept4(lf, NULL, NULL, SOCK_CLOEXEC), p[2]; struct esp *e = NULL; if (c < 0) return;
  for (int i = 0; i < 4; i++) if (!ES[i].pid) { e = &ES[i]; break; }
  if (!e || pipe2(p, O_CLOEXEC) < 0) { close(c); return; }
  pid_t pid = fork();
  if (pid == 0) {
    prctl(PR_SET_PDEATHSIG, SIGTERM); signal(SIGTERM, SIG_DFL); int x = fcntl(c, F_DUPFD, 10), y = fcntl(p[1], F_DUPFD, 10); dup2(x, 3); dup2(y, 4); close(x); close(y);
    es_env();
    /* like LG's own web apps: user wam, no capabilities. Groups: audio video compositor pulse-access kadaptor (LG also gives kmem, se, crashd) */
    static const gid_t g[] = { 29, 44, 505, 506, 511 };
    if (setgroups(5, g) || setresgid(505, 505, 505) || setresuid(505, 505, 505) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || !setuid(0)) { fprintf(stderr, "netbridge: cannot drop rights, no player\n"); _exit(126); }
    prctl(PR_SET_PDEATHSIG, SIGTERM); /* cleared by the user change */
    execl(es_bin, "esplayer", (char *)NULL); perror("netbridge: esplayer"); _exit(127);
  }
  close(c); close(p[1]); if (pid < 0) { close(p[0]); return; }
  memset(e, 0, sizeof *e); e->pid = pid; e->ctl = p[0]; fcntl(p[0], F_SETFL, O_NONBLOCK); fprintf(stderr, "netbridge: streaming player started\n");
}
static void es_done(struct esp *e) {
  struct media *m = *e->id ? mfind(e->id) : NULL; if (m) mclose(m, 0);
  if (*e->id) { char b[60]; int n = snprintf(b, sizeof b, "w 0 %s", e->id); send(sock, b, n, MSG_NOSIGNAL); *e->id = 0; }
}
static void es_line(struct esp *e, char *l) {
  if (*l == 'L') {
    char id[40], w[64], b[140]; struct media *m = NULL; if (sscanf(l + 2, "%39s %63s", id, w) != 2 || *id == '-' || *e->id || mfind(id)) return;
    for (int i = 0; i < 8; i++) if (!*M[i].id) { m = &M[i]; break; }
    if (!m) return;
    memset(m, 0, sizeof *m); m->port = -1; strcpy(m->id, id); strcpy(e->id, id); fprintf(stderr, "netbridge: streaming player ready\n");
    if (*w != '-') { int n = snprintf(b, sizeof b, "W 0 %s %s", id, w); send(sock, b, n, MSG_NOSIGNAL); }
  } else if (*l == 'P' && *e->id) {
    struct media *m = mfind(e->id); const char *q = strstr(l, "\"portNumber\":"); char v[100];
    if (m && q) { snprintf(v, sizeof v, "\"vdec_ch\":%d,\"width\":1920,\"height\":1080", atoi(q + 13)); mdisplay(m, v); } /* real size follows */
  } else if (*l == 'V' && *e->id) {
    struct media *m = mfind(e->id); const char *q; int w = 0, h = 0, f = 30; char p[400];
    if ((q = strstr(l, "\"width\":"))) w = atoi(q + 8);
    if ((q = strstr(l, "\"height\":"))) h = atoi(q + 9);
    if ((q = strstr(l, "\"frameRate\":")) && atoi(q + 12) > 0) f = atoi(q + 12);
    if (m && m->port >= 0 && w > 0 && h > 0) {
      snprintf(p, sizeof p, "{\"sink\":\"MAIN\",\"contentType\":\"media\",\"frameRate\":%d,\"width\":%d,\"height\":%d,\"scanType\":\"progressive\",\"context\":\"%s\"}", f, w, h, m->id); say(VO "/setVideoData", p);
      if (*m->win) say(VO "/display/setDisplayWindow", m->win);
    }
  }
  else if (*l == 'Q') es_done(e);
}
static void es_pump(struct esp *e) {
  ssize_t n = read(e->ctl, e->buf + e->len, sizeof e->buf - 1 - e->len); if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
  if (n <= 0) { es_done(e); close(e->ctl); int st = 0; waitpid(e->pid, &st, 0); fprintf(stderr, "netbridge: streaming player ended (%d)\n", st); memset(e, 0, sizeof *e); return; }
  e->len += n; e->buf[e->len] = 0; char *q;
  while ((q = strchr(e->buf, '\n'))) { *q = 0; es_line(e, e->buf); e->len -= q + 1 - e->buf; memmove(e->buf, q + 1, e->len + 1); }
  if (e->len >= sizeof e->buf - 1) e->len = 0;
}

int main(int argc, char **argv) {
  for (int i = 0; i < 8; i++) M[i].port = -1;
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
  signal(SIGTERM, on_term); signal(SIGINT, on_term);
  close(s[1]); sock = s[0];
  fprintf(stderr, "netbridge: %s network control\n", getenv("W26_NET_RW") && *getenv("W26_NET_RW") == '1' ? "full" : "read-only");
  static char m[MAXMSG + 1]; int lf = -1;
  if (strstr(argv[2], "umediaserver")) { ssize_t n = readlink("/proc/self/exe", es_bin, sizeof es_bin - 12); char *q; if (n > 0) { es_bin[n] = 0; if ((q = strrchr(es_bin, '/'))) { strcpy(q + 1, "esplayer"); lf = es_listen(argv[1]); } } }
  while (!quit) {
    struct pollfd p[MAXREQ + 6] = { { .fd = sock, .events = POLLIN } }; struct req *q[MAXREQ + 1]; int n = 1;
    for (int i = 0; i < MAXREQ; i++) if (R[i].used) { p[n].fd = R[i].fd; p[n].events = POLLIN; q[n++] = &R[i]; }
    int n0 = n; struct esp *es[5]; if (lf >= 0) { p[n].fd = lf; p[n++].events = POLLIN; for (int i = 0; i < 4; i++) if (ES[i].pid) { es[n - n0] = &ES[i]; p[n].fd = ES[i].ctl; p[n++].events = POLLIN; } }
    if (poll(p, n, -1) < 0) { if (errno == EINTR) continue; break; }
    for (int i = 1; i < n0; i++) if (p[i].revents) pump(q[i]);
    for (int i = n0 + 1; i < n; i++) if (p[i].revents) es_pump(es[i - n0]);
    if (n > n0 && p[n0].revents) es_accept(lf);
    if (!p[0].revents) continue;
    ssize_t l = recv(sock, m, MAXMSG, 0);
    if (l <= 0) break; /* chroot side gone */
    m[l] = 0; int id, sub; char svc[80], path[80];
    if (sscanf(m, "X %d", &id) == 1) { for (int i = 0; i < MAXREQ; i++) if (R[i].used && R[i].id == id) drop(&R[i]); }
    else if (sscanf(m, "C %d %d %79s %79s", &id, &sub, svc, path) == 4 && strchr(m, '\n')) start(id, sub, svc, path, strchr(m, '\n') + 1);
  }
  for (int i = 0; i < 4; i++) if (ES[i].pid) { es_done(&ES[i]); kill(ES[i].pid, SIGTERM); waitpid(ES[i].pid, NULL, 0); }
  for (int i = 0; i < 8; i++) mclose(&M[i], 1);
  for (int i = 0; i < MAXREQ; i++) if (R[i].used) drop(&R[i]);
  kill(child, SIGTERM); int st = 0; waitpid(child, &st, 0); fprintf(stderr, "netbridge: ended\n");
  return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}
