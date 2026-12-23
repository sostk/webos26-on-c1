/* libw26es.so: preloaded into webOS 26's browser engine. Implements the 23 StarfishMediaAPIs methods it uses by sending each call
 * to the C1's own player library (esplayer, started by netbridge). Feed's data is copied into the message; no addresses cross. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "esproto.h"
#define X __attribute__((visibility("default")))
typedef void (*cb_t)(int, long long, const char *, void *);
struct es { int fd, refs, dead; pthread_mutex_t call, mu; pthread_cond_t cv; int got; struct eshdr rep; char *rtext; cb_t cb; void *cbd, *ctx; char id[64]; pthread_t th; };
struct ev { struct es *e; int type; long long n; char *s; };
struct cxxstr { char *p; unsigned len; char sso[16]; };
static void *gl(const char *n) { return dlsym(RTLD_DEFAULT, n); }
static void unref(struct es *e) { pthread_mutex_lock(&e->mu); int r = --e->refs; pthread_mutex_unlock(&e->mu); if (!r) { close(e->fd); free(e->rtext); free(e); } }
static int rd(int f, void *p, size_t n) { while (n) { ssize_t l = recv(f, p, n, 0); if (l < 0 && errno == EINTR) continue; if (l <= 0) return 0; p = (char *)p + l; n -= l; } return 1; }
static int wr(int f, const void *p, size_t n) { while (n) { ssize_t l = send(f, p, n, MSG_NOSIGNAL); if (l < 0 && errno == EINTR) continue; if (l <= 0) return 0; p = (const char *)p + l; n -= l; } return 1; }
static int fire(void *d) { struct ev *v = d; if (!v->e->dead && v->e->cb) v->e->cb(v->type, v->n, v->s, v->e->cbd); return 0; }
static void evfree(void *d) { struct ev *v = d; unref(v->e); free(v->s); free(v); }
static void *reader(void *d) {
  struct es *e = d; struct eshdr h;
  while (rd(e->fd, &h, sizeof h) && h.len < ES_TEXT) {
    char *t = malloc(h.len + 1); if (!t || !rd(e->fd, t, h.len)) { free(t); break; } t[h.len] = 0;
    if (h.op == OP_REPLY) { pthread_mutex_lock(&e->mu); free(e->rtext); e->rtext = t; e->rep = h; e->got = 1; pthread_cond_signal(&e->cv); pthread_mutex_unlock(&e->mu); continue; }
    struct ev *v = malloc(sizeof *v); *v = (struct ev){ e, h.a, h.n, t };
    pthread_mutex_lock(&e->mu); e->refs++; pthread_mutex_unlock(&e->mu);
    void *(*mk)(void) = gl("g_idle_source_new"); void (*scb)(void *, int (*)(void *), void *, void (*)(void *)) = gl("g_source_set_callback");
    unsigned (*att)(void *, void *) = gl("g_source_attach"); void (*prio)(void *, int) = gl("g_source_set_priority"); void (*un)(void *) = gl("g_source_unref");
    if (e->ctx && mk && scb && att && prio && un) { void *s = mk(); prio(s, 0); scb(s, fire, v, evfree); att(s, e->ctx); un(s); }
    else { fire(v); evfree(v); }
  }
  pthread_mutex_lock(&e->mu); e->got = -1; pthread_cond_signal(&e->cv); pthread_mutex_unlock(&e->mu);
  unref(e); return NULL;
}
/* one call; returns the number, copies the reply text to out */
static long long rpc(struct es *e, int op, const char *text, const void *data, size_t dn, long long bad, char *out, size_t max, int *a) {
  if (out && max) *out = 0;
  if (!e || e->fd < 0) return bad;
  struct eshdr h = { op, text ? strlen(text) : 0, dn, 0, 0 }; long long r = bad;
  if (h.len >= ES_TEXT || dn > ES_DATA) return bad;
  pthread_mutex_lock(&e->call);
  pthread_mutex_lock(&e->mu); if (e->got >= 0) e->got = 0; int gone = e->got < 0; pthread_mutex_unlock(&e->mu);
  if (!gone && wr(e->fd, &h, sizeof h) && wr(e->fd, text ? text : "", h.len) && (!dn || wr(e->fd, data, dn))) {
    pthread_mutex_lock(&e->mu); while (!e->got) pthread_cond_wait(&e->cv, &e->mu);
    if (e->got > 0) { r = e->rep.n; if (a) *a = e->rep.a; if (out && max) snprintf(out, max, "%s", e->rtext); }
    pthread_mutex_unlock(&e->mu);
  }
  pthread_mutex_unlock(&e->call); return r;
}
#define E(self) (*(struct es **)(self))
#define B(name, op) X int name(void *self) { return !!rpc(E(self), op, NULL, NULL, 0, 0, NULL, 0, NULL); }
#define T(name, op) X int name(void *self, const char *t) { return !!rpc(E(self), op, t, NULL, 0, 0, NULL, 0, NULL); }
X void *_ZN17StarfishMediaAPIsC1EPKc(void *self, const char *uid) {
  struct es *e = calloc(1, sizeof *e); struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = ES_SOCK };
  pthread_mutex_init(&e->call, NULL); pthread_mutex_init(&e->mu, NULL); pthread_cond_init(&e->cv, NULL); E(self) = e; e->refs = 1;
  e->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (e->fd < 0 || connect(e->fd, (void *)&a, sizeof a)) { fprintf(stderr, "w26es: no player bridge: %s\n", strerror(errno)); if (e->fd >= 0) close(e->fd); e->fd = -1; return self; }
  e->refs = 2; if (pthread_create(&e->th, NULL, reader, e)) { e->refs = 1; close(e->fd); e->fd = -1; return self; }
  pthread_detach(e->th); rpc(e, OP_NEW, uid ? uid : "", NULL, 0, 0, NULL, 0, NULL); return self;
}
X void *_ZN17StarfishMediaAPIsD1Ev(void *self) { struct es *e = E(self); E(self) = NULL; if (e) { e->dead = 1; if (e->fd >= 0) shutdown(e->fd, SHUT_RDWR); unref(e); } return self; }
X int _ZN17StarfishMediaAPIs4LoadEPKcPFvixS1_PvES2_(void *self, const char *p, cb_t cb, void *d) {
  struct es *e = E(self); if (!e) return 0;
  e->cb = cb; e->cbd = d; int r = !!rpc(e, OP_LOAD, p, NULL, 0, 0, NULL, 0, NULL); fprintf(stderr, "w26es: load %s\n", r ? "ok" : "failed"); return r;
}
X const char *_ZN17StarfishMediaAPIs10getMediaIDEv(void *self) { struct es *e = E(self); if (!e) return ""; rpc(e, OP_ID, NULL, NULL, 0, 0, e->id, sizeof e->id, NULL); return e->id; }
/* std::string Feed(const char *): the result object's address comes first */
X struct cxxstr *_ZN17StarfishMediaAPIs4FeedB5cxx11EPKc(struct cxxstr *ret, void *self, const char *p) {
  const char *q = strstr(p, "\"bufferAddr\""), *z = strstr(p, "\"bufferSize\""); char out[256] = ""; unsigned long addr = 0, n = 0;
  if (q && z) { q += 12; q += strspn(q, " :\""); addr = strtoul(q, NULL, 16); z += 12; z += strspn(z, " :\""); n = strtoul(z, NULL, 10); }
  if (addr && n && n <= ES_DATA) rpc(E(self), OP_FEED, p, (void *)addr, n, 0, out, sizeof out, NULL);
  size_t l = strlen(out); char *(*nw)(unsigned) = gl("_Znwj"); ret->p = ret->sso; if (l > 15) { if (nw) ret->p = nw(l + 1); else l = 15; }
  memcpy(ret->p, out, l); ret->p[l] = 0; ret->len = l; if (ret->p != ret->sso) *(unsigned *)ret->sso = l; return ret;
}
B(_ZN17StarfishMediaAPIs4PlayEv, OP_PLAY) B(_ZN17StarfishMediaAPIs5PauseEv, OP_PAUSE) B(_ZN17StarfishMediaAPIs5flushEv, OP_FLUSH)
B(_ZN17StarfishMediaAPIs7pushEOSEv, OP_EOS) B(_ZN17StarfishMediaAPIs16notifyForegroundEv, OP_FG) B(_ZN17StarfishMediaAPIs13resetSubLevelEv, OP_RESETSUB)
T(_ZN17StarfishMediaAPIs4SeekEPKc, OP_SEEK) T(_ZN17StarfishMediaAPIs9setVolumeEPKc, OP_VOLUME) T(_ZN17StarfishMediaAPIs11SetPlayRateEPKc, OP_RATE)
T(_ZN17StarfishMediaAPIs10setHdrInfoEPKc, OP_HDR) T(_ZN17StarfishMediaAPIs15setTimeToDecodeEPKc, OP_TTD)
T(_ZN17StarfishMediaAPIs17setServersideModeEPKc, OP_SRVMODE) T(_ZN17StarfishMediaAPIs7setSinkEPKc, OP_SINK)
X long long _ZN17StarfishMediaAPIs18getCurrentPlaytimeEv(void *self) { return rpc(E(self), OP_TIME, NULL, NULL, 0, 0, NULL, 0, NULL); }
X long long _ZN17StarfishMediaAPIs18getTotalDecodeTimeEv(void *self) { return rpc(E(self), OP_TOTAL, NULL, NULL, 0, -1, NULL, 0, NULL); }
X int _ZN17StarfishMediaAPIs25getVideoRenderQueueLengthERi(void *self, int *q) { int a = 0; int r = !!rpc(E(self), OP_VQ, NULL, NULL, 0, 0, NULL, 0, &a); if (r) *q = a; return r; }
X int _ZN17StarfishMediaAPIs18getAudioBufferSizeERiS0_(void *self, int *x, int *y) { int a = 0; char t[32]; int r = !!rpc(E(self), OP_ABUF, NULL, NULL, 0, 0, t, sizeof t, &a); if (r) { *x = a; *y = atoi(t); } return r; }
X void _ZN17StarfishMediaAPIs18setExternalContextEP13_GMainContext(void *self, void *ctx) { struct es *e = E(self); if (e) { e->ctx = ctx; rpc(e, OP_CTX, NULL, NULL, 0, 0, NULL, 0, NULL); } }
