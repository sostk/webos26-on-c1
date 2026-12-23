/* esplayer: runs on the C1 (not in the chroot), one per playing stream, started by netbridge. fd 3: webOS 26 side (esproto.h);
 * fd 4: control lines to netbridge ("L <media id> <window id>", "P <decoder port text>", "V <video info text>"). Drives the C1's own StarfishMediaAPIs.
 * Built against the C1's libc (see build.sh). Texts are rebuilt or edited: app id and window id never reach the C1's compositor. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "esproto.h"
#define APP "com.webos.app.w26media"
#define S(n) _ZN17StarfishMediaAPIs##n
struct cxxstr { char *p; unsigned len; char sso[16]; };
void S(C1EPKc)(void *, const char *); void S(D1Ev)(void *);
_Bool S(4LoadEPKcPFvixS1_PvES2_)(void *, const char *, void (*)(int, long long, const char *, void *), void *);
void S(4FeedB5cxx11EPKc)(struct cxxstr *, void *, const char *); const char *S(10getMediaIDEv)(void *);
_Bool S(4PlayEv)(void *); _Bool S(5PauseEv)(void *); _Bool S(5flushEv)(void *); _Bool S(7pushEOSEv)(void *); _Bool S(16notifyForegroundEv)(void *); _Bool S(13resetSubLevelEv)(void *);
_Bool S(4SeekEPKc)(void *, const char *); _Bool S(9setVolumeEPKc)(void *, const char *); _Bool S(11SetPlayRateEPKc)(void *, const char *);
_Bool S(10setHdrInfoEPKc)(void *, const char *); _Bool S(15setTimeToDecodeEPKc)(void *, const char *); _Bool S(17setServersideModeEPKc)(void *, const char *); _Bool S(7setSinkEPKc)(void *, const char *);
long long S(18getCurrentPlaytimeEv)(void *); long long S(18getTotalDecodeTimeEv)(void *); _Bool S(25getVideoRenderQueueLengthERi)(void *, int *); _Bool S(18getAudioBufferSizeERiS0_)(void *, int *, int *);
void S(18setExternalContextEP13_GMainContext)(void *, void *);
void *g_main_context_default(void); void *g_main_loop_new(void *, int); void g_main_loop_run(void *); void _ZdlPv(void *);
static pthread_mutex_t out = PTHREAD_MUTEX_INITIALIZER; static void *obj; static int trace;
static int rd(void *p, size_t n) { while (n) { ssize_t l = read(3, p, n); if (l < 0 && errno == EINTR) continue; if (l <= 0) return 0; p = (char *)p + l; n -= l; } return 1; }
static void put(int op, int a, long long num, const char *t) {
  struct eshdr h = { op, t ? strlen(t) : 0, 0, a, num }; if (h.len >= ES_TEXT) h.len = 0;
  pthread_mutex_lock(&out); send(3, &h, sizeof h, MSG_NOSIGNAL); const char *p = t; size_t n = h.len;
  while (n) { ssize_t l = send(3, p, n, MSG_NOSIGNAL); if (l <= 0) break; p += l; n -= l; } pthread_mutex_unlock(&out);
}
static void ctl(const char *k, const char *s) { static char b[4000]; int n = snprintf(b, sizeof b, "%s %s\n", k, s); if (n >= (int)sizeof b) return; for (int i = 2; i < n - 1; i++) if (b[i] == '\n') b[i] = ' '; write(4, b, n); }
static void cb(int type, long long num, const char *s, void *d) {
  (void)d; if (trace) fprintf(stderr, "esplayer: event %d %lld %.700s\n", type, num, s && type != 44 ? s : "");
  if (s && strstr(s, "\"VDEC\"") && strstr(s, "portNumber")) ctl("P", strstr(s, "\"VDEC\"")); /* decoder granted */
  if (s && strstr(s, "\"width\"")) ctl("V", s);
  put(OP_EVENT, type, num, type == 44 ? "" : s); /* 44: binary codec data, not text */
}
static void str(const char *j, const char *key, char *o, size_t max) { /* simple string value */
  char k[40]; snprintf(k, sizeof k, "\"%s\"", key); const char *p = strstr(j, k); *o = 0; if (!p) return;
  p += strlen(k); p += strspn(p, " :"); if (*p++ != '"') return; size_t n = strcspn(p, "\"\\"); if (p[n] != '"' || n >= max) return; memcpy(o, p, n); o[n] = 0;
}
static int load(char *t) {
  static char b[ES_TEXT + 200]; char win[64], app[128]; str(t, "windowId", win, sizeof win); str(t, "appId", app, sizeof app);
  for (char *p = t; (p = strstr(p, "\"windowId\"")); p += 10) p[8] = 'x'; /* the C1's compositor has no such window */
  char *p = *app ? strstr(t, app) : NULL;
  if (p) { *p = 0; snprintf(b, sizeof b, "%s" APP "%s", t, p + strlen(app)); } else snprintf(b, sizeof b, "%s", t);
  if (trace) fprintf(stderr, "esplayer: load %.1800s\n", b);
  const char *id = S(10getMediaIDEv)(obj); char l[160]; /* known since the constructor */
  snprintf(l, sizeof l, "%.39s %s", id && *id ? id : "-", *win ? win : "-"); ctl("L", l);
  return S(4LoadEPKcPFvixS1_PvES2_)(obj, b, cb, NULL);
}
static long num(const char *t, const char *key, int *have) { const char *p = strstr(t, key); if (have) *have = !!p; if (!p) return 0; p += strlen(key); p += strspn(p, " :\""); return strtol(p, NULL, 10); }
static void feed(const char *t, char *d, unsigned n) {
  char b[300]; struct cxxstr r; memset(&r, 0, sizeof r); const char *p = strstr(t, "\"pts\""); long long pts = 0; int ty = num(t, "\"esData\"", NULL);
  if (p) { p += 5; p += strspn(p, " :\""); pts = strtoll(p, NULL, 10); }
  static int seen; if (trace && seen++ < 4) fprintf(stderr, "esplayer: feed %.400s\n", t);
  snprintf(b, sizeof b, "{\"bufferAddr\":\"%p\",\"bufferSize\":%u,\"pts\":%lld,\"esData\":%d}", (void *)d, n, pts, ty);
  S(4FeedB5cxx11EPKc)(&r, obj, b); put(OP_REPLY, 0, 1, r.p); if (r.p && r.p != r.sso) _ZdlPv(r.p);
}
static void *serve(void *d) {
  (void)d; struct eshdr h; static char t[ES_TEXT + 1]; char *x = NULL; size_t cap = 0;
  while (rd(&h, sizeof h) && h.len < ES_TEXT && h.extra <= ES_DATA) {
    if (!rd(t, h.len)) break;
    t[h.len] = 0;
    if (h.extra > cap) { free(x); x = malloc(cap = h.extra); if (!x) break; }
    if (h.extra && !rd(x, h.extra)) break;
    if (!obj && h.op != OP_NEW) { put(OP_REPLY, 0, 0, NULL); continue; }
    int a = 0, b = 0; long long r = 1; char s[40] = ""; const char *o = s;
    if (trace && h.op != OP_FEED && h.op != OP_TIME && h.op != OP_VQ && h.op != OP_TOTAL && h.op != OP_ABUF && h.op != OP_LOAD) fprintf(stderr, "esplayer: op %u %.300s\n", h.op, t);
    switch (h.op) {
      case OP_NEW: if (!obj) { obj = calloc(1, 4096); S(C1EPKc)(obj, NULL); } break;
      case OP_LOAD: r = load(t); break;
      case OP_FEED: feed(t, x, h.extra); continue;
      case OP_PLAY: r = S(4PlayEv)(obj); break; case OP_PAUSE: r = S(5PauseEv)(obj); break; case OP_FLUSH: r = S(5flushEv)(obj); break;
      case OP_EOS: r = S(7pushEOSEv)(obj); break; case OP_FG: r = S(16notifyForegroundEv)(obj); break; case OP_RESETSUB: r = S(13resetSubLevelEv)(obj); break;
      case OP_SEEK: r = S(4SeekEPKc)(obj, t); break; case OP_VOLUME: r = S(9setVolumeEPKc)(obj, t); break; case OP_RATE: r = S(11SetPlayRateEPKc)(obj, t); break;
      case OP_HDR: r = S(10setHdrInfoEPKc)(obj, t); break; case OP_TTD: r = S(15setTimeToDecodeEPKc)(obj, t); break;
      case OP_SRVMODE: r = S(17setServersideModeEPKc)(obj, t); break; case OP_SINK: r = S(7setSinkEPKc)(obj, t); break;
      case OP_TIME: r = S(18getCurrentPlaytimeEv)(obj); break; case OP_TOTAL: r = S(18getTotalDecodeTimeEv)(obj); break;
      case OP_VQ: r = S(25getVideoRenderQueueLengthERi)(obj, &a); break;
      case OP_ABUF: r = S(18getAudioBufferSizeERiS0_)(obj, &a, &b); snprintf(s, sizeof s, "%d", b); break;
      case OP_ID: o = S(10getMediaIDEv)(obj); break;
      case OP_CTX: S(18setExternalContextEP13_GMainContext)(obj, g_main_context_default()); break;
      default: r = 0;
    }
    put(OP_REPLY, a, r, o);
  }
  ctl("Q", "ending"); usleep(300000); if (obj) S(D1Ev)(obj); /* releases the decoder */
  fprintf(stderr, "esplayer: ended\n"); _exit(0);
}
int main(void) {
  const char *t = getenv("W26_MEDIA_TRACE"); trace = t && *t == '1'; setvbuf(stderr, NULL, _IOLBF, 0); pthread_t th;
  if (pthread_create(&th, NULL, serve, NULL)) return 1;
  g_main_loop_run(g_main_loop_new(NULL, 0)); return 0;
}
