/* fakesvc: stand-ins for webOS 26 services that must not run on the C1 from the chroot.
 * The personality is chosen by the name it is installed/run as (the bus role is matched by exeName):
 *   /usr/sbin/tvpowerd -> com.webos.service.tvpower: reports the TV as permanently "Active".
 *        Never touches hardware: reboot / power-off / screen-off requests are logged only.
 *   /usr/sbin/memchute -> com.webos.memorymanager: approves every memory request. The real memchute
 *        writes cgroups and kills apps, which in the chroot would be the C1's own cgroups/processes.
 *   /usr/sbin/servicemanager -> com.webos.service.servicemanager: reports an app's prerequisite
 *        services as launched (the real one starts them through systemd, which the chroot can't use).
 *   /usr/sbin/utp-dvb -> com.webos.service.utp.boot only: bootd asks it to start the boot input (Live TV);
 *        it reports success without touching any tuner/broadcast hardware.
 *   /usr/sbin/devicereset -> com.webos.service.devicereset: answers status queries ("not first boot after
 *        in-stop"); every reset/initialize request is logged and ignored. Also installed over the real
 *        binary inside the overlay, so a factory reset can never be triggered from the chroot.
 *   /usr/sbin/webos-connman-adapter -> com.webos.service.{connectionmanager,wifi}: passes calls to the C1's own
 *        network service through netbridge. Replaces the real adapter in the overlay, which would fight over the radio.
 *   /usr/sbin/factorymanager -> com.webos.service.factorymanager: getFactoryOpt only, answered by the C1 (netbridge).
 * Built against webOS 26's libluna-service2 + glib without headers (prototypes below).
 */
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <libgen.h>
#include <sys/socket.h>

typedef struct LSHandle LSHandle;
typedef struct LSMessage LSMessage;
typedef struct { int error_code; char *message; const char *file; int line; const char *func; void *padding; unsigned long magic; } LSError;
typedef bool (*LSMethodFunction)(LSHandle *, LSMessage *, void *);
typedef struct { const char *name; LSMethodFunction function; unsigned flags; } LSMethod;
typedef struct GMainLoop GMainLoop;

bool LSErrorInit(LSError *);
void LSErrorFree(LSError *);
void LSErrorPrint(LSError *, FILE *);
bool LSRegister(const char *, LSHandle **, LSError *);
bool LSRegisterCategory(LSHandle *, const char *, LSMethod *, void *, void *, LSError *);
bool LSCategorySetData(LSHandle *, const char *, void *, LSError *);
bool LSGmainAttach(LSHandle *, GMainLoop *, LSError *);
bool LSMessageReply(LSHandle *, LSMessage *, const char *, LSError *);
const char *LSMessageGetPayload(LSMessage *);
const char *LSMessageGetMethod(LSMessage *);
const char *LSMessageGetCategory(LSMessage *);
const char *LSMessageGetSenderServiceName(LSMessage *);
bool LSMessageIsSubscription(LSMessage *);
bool LSSubscriptionAdd(LSHandle *, const char *, LSMessage *, LSError *);
GMainLoop *g_main_loop_new(void *, int);
void g_main_loop_run(GMainLoop *);

static void logm(LSMessage *m) {
  const char *s = LSMessageGetSenderServiceName(m);
  fprintf(stderr, "fakesvc: %s%s/%s from %s payload=%s\n", "", LSMessageGetCategory(m) ? LSMessageGetCategory(m) : "",
          LSMessageGetMethod(m), s ? s : "?", LSMessageGetPayload(m));
  fflush(stderr);
}

static bool reply(LSHandle *sh, LSMessage *m, const char *body) {
  LSError e; LSErrorInit(&e);
  char buf[2048];
  bool sub = LSMessageIsSubscription(m);
  if (sub) { char key[160]; snprintf(key, sizeof key, "%s/%s", LSMessageGetCategory(m), LSMessageGetMethod(m)); LSSubscriptionAdd(sh, key, m, &e); }
  snprintf(buf, sizeof buf, "{\"returnValue\":true,\"subscribed\":%s%s%s}", sub ? "true" : "false", *body ? "," : "", body);
  bool ok = LSMessageReply(sh, m, buf, &e);
  if (!ok) { LSErrorPrint(&e, stderr); LSErrorFree(&e); }
  return true;
}

static bool get_power_state(LSHandle *sh, LSMessage *m, void *c) {
  (void)c; logm(m);
  return reply(sh, m, "\"state\":\"Active\",\"processing\":\"\",\"onOff\":\"on\",\"powerOnReason\":\"remoteKey\",\"reason\":\"remoteKey\"");
}
static bool get_power_on_reason(LSHandle *sh, LSMessage *m, void *c) {
  (void)c; logm(m);
  return reply(sh, m, "\"reason\":\"remoteKey\",\"powerOnReason\":\"remoteKey\"");
}
static bool ack(LSHandle *sh, LSMessage *m, void *c) { (void)c; logm(m); return reply(sh, m, ""); }
static bool refuse_hw(LSHandle *sh, LSMessage *m, void *c) {
  (void)c; logm(m);
  fprintf(stderr, "fakesvc: IGNORED request %s (fake service never acts)\n", LSMessageGetMethod(m));
  return reply(sh, m, "");
}

static bool mem_ok(LSHandle *sh, LSMessage *m, void *c) {
  (void)c; logm(m);
  return reply(sh, m, "\"level\":\"normal\",\"system\":{\"level\":\"normal\"}");
}
static LSMethod mem_methods[] = {
  { "setRequiredMemory", mem_ok, 0 }, { "requireMemory", mem_ok, 0 }, { "getMemoryStatus", mem_ok, 0 },
  { "getManagerEvent", ack, 0 }, { "getCloseAppId", ack, 0 }, { "getManagerEventDetail", ack, 0 },
  { "sysInfo", ack, 0 }, { "getAppLifeStatus", ack, 0 }, { "getProcStat", ack, 0 },
  { NULL, NULL, 0 },
};

static LSMethod sm_methods[] = {
  { "launchPrerequisiteServices", ack, 0 }, { "closePrerequisiteServices", ack, 0 },
  { NULL, NULL, 0 },
};

static bool not_first_boot(LSHandle *sh, LSMessage *m, void *c) {
  (void)c; logm(m); return reply(sh, m, "\"firstBootAfterInstop\":false,\"isFirstBootAfterInstop\":false");
}
static LSMethod dr_methods[] = {
  { "getFirstBootAfterInstop", not_first_boot, 0 }, { "getStatus", ack, 0 },
  { "reset", refuse_hw, 0 }, { "factoryReset", refuse_hw, 0 }, { "resetAll", refuse_hw, 0 },
  { "initialize", refuse_hw, 0 }, { "instop", refuse_hw, 0 }, { "resetSettings", refuse_hw, 0 },
  { NULL, NULL, 0 },
};

static LSMethod utp_methods[] = {
  { "boot", ack, 0 }, { "getBootStatus", ack, 0 },
  { NULL, NULL, 0 },
};

/* network: every call is passed to netbridge (outside the chroot) over the socket W26_NET_FD; see netbridge.c */
void LSMessageRef(LSMessage *); void LSMessageUnref(LSMessage *);
const char *LSMessageGetUniqueToken(LSMessage *);
bool LSSubscriptionSetCancelFunction(LSHandle *, LSMethodFunction, void *, LSError *);
unsigned g_unix_fd_add(int, int, int (*)(int, int, void *), void *);
void g_main_loop_quit(GMainLoop *);
#define NET_MAX 500000
static int net_fd = -1, net_next = 1;
static struct netreq { int id; LSHandle *sh; LSMessage *m; } net_req[128];

static void net_end(struct netreq *r) { LSMessageUnref(r->m); memset(r, 0, sizeof *r); }
static void net_reply(LSHandle *sh, LSMessage *m, const char *body) {
  LSError e; LSErrorInit(&e);
  if (!LSMessageReply(sh, m, body, &e)) { LSErrorPrint(&e, stderr); LSErrorFree(&e); }
}
static bool net_call(LSHandle *sh, LSMessage *m, void *svc) {
  static char b[NET_MAX];
  const char *cat = LSMessageGetCategory(m), *met = LSMessageGetMethod(m), *from = LSMessageGetSenderServiceName(m);
  bool sub = LSMessageIsSubscription(m) || !strcmp(met, "subscribe"); /* media: subscribe(mediaId) streams events */
  struct netreq *r = NULL; for (int i = 0; i < 128; i++) if (!net_req[i].id) { r = &net_req[i]; break; }
  if (!cat || !strcmp(cat, "/")) cat = "";
  int n = snprintf(b, sizeof b, "C %d %d %s %s/%s\n%s", net_next, sub, (const char *)svc, cat, met, LSMessageGetPayload(m));
  fprintf(stderr, "net: %s %s/%s from %s\n", (const char *)svc, cat, met, from ? from : "?"); fflush(stderr); /* never the payload */
  if (!r || n >= (int)sizeof b || send(net_fd, b, n, MSG_NOSIGNAL) < 0) {
    net_reply(sh, m, "{\"returnValue\":false,\"errorCode\":-1,\"errorText\":\"network bridge unavailable\"}"); return true; }
  LSMessageRef(m); r->id = net_next++; r->sh = sh; r->m = m;
  if (sub) { LSError e; LSErrorInit(&e); char key[24]; snprintf(key, sizeof key, "net%d", r->id);
    if (!LSSubscriptionAdd(sh, key, m, &e)) { LSErrorPrint(&e, stderr); LSErrorFree(&e); } }
  return true;
}
static void loc_cancel(const char *);
static bool net_cancel(LSHandle *sh, LSMessage *m, void *c) {
  (void)sh; (void)c; const char *t = LSMessageGetUniqueToken(m);
  for (int i = 0; i < 128; i++) if (net_req[i].id && t && !strcmp(t, LSMessageGetUniqueToken(net_req[i].m))) {
    char b[24]; int n = snprintf(b, sizeof b, "X %d", net_req[i].id); send(net_fd, b, n, MSG_NOSIGNAL); net_end(&net_req[i]); }
  loc_cancel(t);
  return true;
}
static void med_reply(int, const char *); static void vid_attach(const char *, const char *); static void vid_detach(const char *);
static int net_in(int fd, int cond, void *loop) {
  static char b[NET_MAX + 64]; (void)cond;
  ssize_t n = recv(fd, b, sizeof b - 1, 0);
  if (n <= 0) { g_main_loop_quit(loop); return 0; }
  b[n] = 0; char k; int id, off = 0; char v1[40], v2[64];
  if (sscanf(b, "W %d %39s %63s", &id, v1, v2) == 3) { vid_attach(v1, v2); return 1; }
  if (sscanf(b, "w %d %39s", &id, v1) == 2) { vid_detach(v1); return 1; }
  if (sscanf(b, "%c %d %n", &k, &id, &off) < 2 || !off) return 1;
  for (int i = 0; i < 128; i++) if (net_req[i].id == id) { med_reply(id, b + off); net_reply(net_req[i].sh, net_req[i].m, b + off); if (k == 'E') net_end(&net_req[i]); break; }
  return 1;
}
#define N(x) { x, net_call, 0 }
static LSMethod cm_methods[] = { N("getStatus"), N("getstatus"), N("getUserStatus"), N("getinfo"), N("checkinternetstatus"),
  N("findProxyForURL"), N("monitorActivity"), N("setipv4"), N("setipv6"), N("setdns"), N("setProxy"), N("setstate"), { NULL, NULL, 0 } };
static LSMethod wifi_methods[] = { N("getstatus"), N("findnetworks"), N("getNetworks"), N("scan"), N("getprofile"), N("getprofilelist"),
  N("connect"), N("changeNetwork"), N("cancel"), N("setstate"), N("deleteprofile"), N("startwps"), N("cancelwps"), N("createwpspin"), { NULL, NULL, 0 } };
static LSMethod p2p_methods[] = { N("getstate"), N("getdevicename"), { NULL, NULL, 0 } };
static LSMethod teth_methods[] = { N("getState"), { NULL, NULL, 0 } };

static bool net_cat(LSHandle *sh, const char *cat, LSMethod *t, const char *svc) {
  LSError e; LSErrorInit(&e);
  if (LSRegisterCategory(sh, cat, t, NULL, NULL, &e) && LSCategorySetData(sh, cat, (void *)svc, &e)) return true;
  LSErrorPrint(&e, stderr); LSErrorFree(&e); return false;
}
/* sdx: server lookups go to the C1's signed-in sdx; the agreement download is handled inside webOS 26 by eulaservice */
bool LSCall(LSHandle *, const char *, const char *, LSMethodFunction, void *, unsigned long *, LSError *);
bool LSCallCancel(LSHandle *, unsigned long, LSError *);
static struct loc { LSMessage *m; LSHandle *sh; unsigned long tok; bool sub; } loc_req[64];
static void loc_end(struct loc *l) { LSError e; LSErrorInit(&e); LSCallCancel(l->sh, l->tok, &e); LSErrorFree(&e); LSMessageUnref(l->m); memset(l, 0, sizeof *l); }
static void loc_cancel(const char *t) { for (int i = 0; i < 64; i++) if (loc_req[i].m && t && !strcmp(t, LSMessageGetUniqueToken(loc_req[i].m))) loc_end(&loc_req[i]); }
static bool loc_reply(LSHandle *sh, LSMessage *r, void *c) {
  struct loc *l = c; if (!l->m) return true;
  net_reply(sh, l->m, LSMessageGetPayload(r)); if (!l->sub) loc_end(l);
  return true;
}
static bool eula_call(LSHandle *sh, LSMessage *m, void *c) {
  (void)c; logm(m); const char *met = LSMessageGetMethod(m), *in = LSMessageGetPayload(m), *cc = getenv("W26_COUNTRY");
  struct loc *l = NULL; for (int i = 0; i < 64; i++) if (!loc_req[i].m) { l = &loc_req[i]; break; }
  char uri[120], p[1024]; snprintf(uri, sizeof uri, "luna://com.webos.service.eulaservice/%s", met);
  const char *b = strchr(in, '{');
  if (!strcmp(met, "requestEulaDownload") && b && strchr(b, ':')) snprintf(p, sizeof p, "{\"currentCountryCode3\":\"%s\",%s", cc ? cc : "AUS", b + 1);
  else snprintf(p, sizeof p, "%s", in);
  LSError e; LSErrorInit(&e);
  if (!l) { net_reply(sh, m, "{\"returnValue\":false,\"errorText\":\"busy\"}"); return true; }
  LSMessageRef(m); *l = (struct loc){ m, sh, 0, LSMessageIsSubscription(m) };
  if (l->sub) LSSubscriptionAdd(sh, "eula", m, &e);
  if (!LSCall(sh, uri, p, loc_reply, l, &l->tok, &e)) { LSErrorPrint(&e, stderr); LSErrorFree(&e); net_reply(sh, m, "{\"returnValue\":false,\"errorText\":\"eulaservice unavailable\"}"); LSMessageUnref(m); memset(l, 0, sizeof *l); }
  return true;
}
static LSMethod sdx_methods[] = { N("send"), N("getServerUrl"), N("getServer"), N("getServerList"),
  N("getCountryCodePath"), N("getDeviceAuthenticationStatus"), { "getEulaDownloadStatus", eula_call, 0 }, { "requestEulaDownload", eula_call, 0 },
  { "cancelEulaDownload", eula_call, 0 }, { "start", ack, 0 }, { NULL, NULL, 0 } };
/* media: tie the player to the page's video window. The compositor then sends its size and position to videooutput. */
void *dlopen(const char *, int); void *dlsym(void *, const char *);
static struct { void *dpy, *foreign; int (*roundtrip)(void *), (*flush)(void *), (*dispatch)(void *);
  void *(*ctor)(void *, unsigned, const void *, ...); void (*msg)(void *, unsigned, ...); void (*destroy)(void *); const void *imp_if, *for_if, *reg_if; } wl;
static struct wlvid { char id[40], win[64]; void *imp; } wlv[8];
static char wl_pending[128][64]; /* load request slot -> window id */
static void wl_glob(void *d, void *reg, unsigned name, const char *ifc, unsigned ver) {
  (void)d; (void)ver; static void *(*bind)(void *, unsigned, const void *, unsigned, ...);
  if (strcmp(ifc, "wl_webos_foreign")) return;
  if (!bind) bind = dlsym(NULL, "wl_proxy_marshal_constructor_versioned");
  if (bind) wl.foreign = bind(reg, 0, wl.for_if, 1u, name, ifc, 1u, NULL);
}
static void wl_globrm(void *d, void *r, unsigned n) { (void)d; (void)r; (void)n; }
static int wl_in(int fd, int cond, void *c) { (void)fd; (void)c; if (cond & 16 || wl.dispatch(wl.dpy) < 0) { fprintf(stderr, "media: compositor gone\n"); wl.foreign = NULL; return 0; } return 1; }
static bool wl_start(void) {
  static bool tried; if (tried) return wl.foreign; 
  void *(*conn)(const char *); int (*getfd)(void *); int (*listen)(void *, void (**)(void), void *);
  if (!dlopen("libwayland-client.so.0", 0x102) || !dlopen("libwayland-webos-client.so.1", 0x102)) { fprintf(stderr, "media: no wayland libs\n"); return false; }
  conn = dlsym(NULL, "wl_display_connect"); getfd = dlsym(NULL, "wl_display_get_fd"); listen = dlsym(NULL, "wl_proxy_add_listener");
  wl.roundtrip = dlsym(NULL, "wl_display_roundtrip"); wl.flush = dlsym(NULL, "wl_display_flush"); wl.dispatch = dlsym(NULL, "wl_display_dispatch");
  wl.ctor = dlsym(NULL, "wl_proxy_marshal_constructor"); wl.msg = dlsym(NULL, "wl_proxy_marshal"); wl.destroy = dlsym(NULL, "wl_proxy_destroy");
  wl.reg_if = dlsym(NULL, "wl_registry_interface"); wl.for_if = dlsym(NULL, "wl_webos_foreign_interface"); wl.imp_if = dlsym(NULL, "wl_webos_imported_interface");
  if (!conn || !getfd || !listen || !wl.roundtrip || !wl.flush || !wl.dispatch || !wl.ctor || !wl.msg || !wl.destroy || !wl.reg_if || !wl.for_if || !wl.imp_if) { fprintf(stderr, "media: wayland symbols missing\n"); return false; }
  if (!(wl.dpy = conn(NULL))) { fprintf(stderr, "media: cannot reach the compositor\n"); return false; }
  tried = true;
  static void (*l[])(void) = { (void (*)(void))wl_glob, (void (*)(void))wl_globrm };
  void *reg = wl.ctor(wl.dpy, 1, wl.reg_if, NULL); listen(reg, l, NULL); wl.roundtrip(wl.dpy);
  fprintf(stderr, "media: video window protocol %s\n", wl.foreign ? "ready" : "MISSING"); fflush(stderr);
  if (wl.foreign) g_unix_fd_add(getfd(wl.dpy), 1 | 16, wl_in, NULL);
  return wl.foreign;
}
static void js(const char *j, const char *key, char *o, size_t max) { /* plain string value: ids only */
  char k[40]; snprintf(k, sizeof k, "\"%s\"", key); const char *p = strstr(j, k); *o = 0; if (!p) return;
  p += strlen(k); while (*p == ' ' || *p == ':') p++; if (*p++ != '"') return;
  size_t n = strcspn(p, "\"\\"); if (p[n] != '"' || n >= max) return; memcpy(o, p, n); o[n] = 0;
}
static void vid_attach(const char *id, const char *win) {
  if (!*id || !*win || !wl_start()) return;
  for (int i = 0; i < 8; i++) if (!wlv[i].imp) {
    wlv[i].imp = wl.ctor(wl.foreign, 2, wl.imp_if, NULL, win, 0u); if (!wlv[i].imp) return;
    wl.msg(wlv[i].imp, 2, id); wl.flush(wl.dpy); snprintf(wlv[i].id, 40, "%s", id);
    fprintf(stderr, "media: attached a player to window %s\n", win); fflush(stderr); return; }
}
static void vid_detach(const char *id) {
  for (int i = 0; i < 8; i++) if (wlv[i].imp && !strcmp(wlv[i].id, id)) {
    if (wl.foreign) { wl.msg(wlv[i].imp, 4); wl.msg(wlv[i].imp, 1); wl.destroy(wlv[i].imp); wl.flush(wl.dpy); }
    memset(&wlv[i], 0, sizeof wlv[i]); }
}
static bool med_load(LSHandle *sh, LSMessage *m, void *svc) {
  char w[64]; js(LSMessageGetPayload(m), "windowId", w, sizeof w); int slot = net_next % 128;
  snprintf(wl_pending[slot], 64, "%s", w); return net_call(sh, m, svc);
}
static bool med_unload(LSHandle *sh, LSMessage *m, void *svc) { char id[40]; js(LSMessageGetPayload(m), "mediaId", id, sizeof id); vid_detach(id); return net_call(sh, m, svc); }
static void med_reply(int id, const char *body) {
  char *w = wl_pending[id % 128], mid[40]; if (!*w) return;
  js(body, "mediaId", mid, sizeof mid); vid_attach(mid, w); *w = 0;
}
/* videooutput stand-in (as /usr/sbin/videooutputd): hands the compositor's window requests to our media service */
/* private link between the two stand-ins (the hub refuses methods it does not know); root only */
#define VO_SOCK "/tmp/w26-vo.sock"
static int vo_sock(bool server) {
  struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = VO_SOCK }; int f = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0); if (f < 0) return -1;
  if (server) { unlink(VO_SOCK); mode_t u = umask(0177); int e = bind(f, (void *)&a, sizeof a); umask(u); if (e) { perror("media: window socket"); close(f); return -1; } }
  else if (connect(f, (void *)&a, sizeof a)) { close(f); return -1; }
  return f;
}
static int vo_in(int fd, int cond, void *c) {
  (void)cond; (void)c; char p[2048], b[2200]; ssize_t n = recv(fd, p, sizeof p - 1, 0); if (n <= 0) return 1; p[n] = 0;
  *wl_pending[net_next % 128] = 0; n = snprintf(b, sizeof b, "C %d 0 com.webos.media /w26window\n%s", net_next++, p);
  if (n < (int)sizeof b) send(net_fd, b, n, MSG_NOSIGNAL);
  return 1;
}
static bool vo_call(LSHandle *sh, LSMessage *m, void *c) {
  (void)c; const char *met = LSMessageGetMethod(m), *in = LSMessageGetPayload(m), *t = getenv("W26_MEDIA_TRACE");
  fprintf(stderr, "videooutput: %s%s%.600s\n", met, t && *t == '1' ? " " : "", t && *t == '1' ? in : ""); fflush(stderr);
  LSError e; LSErrorInit(&e); char ctx[40]; js(in, "context", ctx, sizeof ctx);
  if (!strcmp(met, "setDisplayWindow") && *ctx) {
    char p[2048]; const char *b = strchr(in, '{'); int n = b ? snprintf(p, sizeof p, "{\"mediaId\":\"%s\",%s", ctx, b + 1) : 0;
    if (n > 0 && n < (int)sizeof p) { int f = vo_sock(false); if (f < 0 || send(f, p, n, MSG_NOSIGNAL) < 0) perror("videooutput: window"); if (f >= 0) close(f); }
  }
  if (LSMessageIsSubscription(m) && !LSSubscriptionAdd(sh, met, m, &e)) { LSErrorPrint(&e, stderr); LSErrorFree(&e); }
  char o[200]; snprintf(o, sizeof o, "{\"returnValue\":true,\"subscribed\":%s,\"context\":\"%s\"}", LSMessageIsSubscription(m) ? "true" : "false", ctx); net_reply(sh, m, o);
  return true;
}
#define V(x) { x, vo_call, 0 }
static LSMethod vo_methods[] = { V("register"), V("unregister"), V("connect"), V("disconnect"), V("getStatus"), V("setVideoData"), V("blankVideo"),
  V("getVideoLimits"), V("getOutputCapabilities"), V("getSupportedResolutions"), V("getParam"), V("setParam"), { NULL, NULL, 0 } };
static LSMethod vo_disp[] = { V("setDisplayWindow"), V("setCompositing"), V("setDisplayResolution"), V("setDisplayWindowProperty"), V("getApplyDoneWindowRegion"), { NULL, NULL, 0 } };
static LSMethod media_methods[] = {  { "load", med_load, 0 }, { "unload", med_unload, 0 }, N("subscribe"), N("unsubscribe"), N("play"), N("pause"), N("seek"),
  N("setPlayRate"), N("setVolume"), N("setAudioMute"), N("setUpdateInterval"), N("setUpdateIntervalKV"), N("selectTrack"),
  N("notifyForeground"), N("notifyBackground"), N("preload"), N("setUri"), N("setProperty"), N("setSink"), N("attach"), /* the last ones: refused, but seen in the log */
  N("registerPipeline"), N("unregisterPipeline"), N("acquire"), N("tryAcquire"), N("release"), N("notifyActivity"), { NULL, NULL, 0 } };
static LSMethod fm_methods[] = { N("getFactoryOpt"), { NULL, NULL, 0 } };
/* bridge one service with one method table (factorymanager: read-only model data) */
static int one_main(const char *svc, LSMethod *t) {
  const char *f = getenv("W26_NET_FD"); if (!f) { fprintf(stderr, "net: must be started by netbridge\n"); return 1; }
  net_fd = atoi(f);
  GMainLoop *loop = g_main_loop_new(NULL, 0); LSHandle *sh = NULL; LSError e; LSErrorInit(&e);
  if (!LSRegister(svc, &sh, &e)) { LSErrorPrint(&e, stderr); return 1; }
  if (!net_cat(sh, "/", t, svc)) return 1;
  if (!LSSubscriptionSetCancelFunction(sh, net_cancel, NULL, &e) || !LSGmainAttach(sh, loop, &e)) { LSErrorPrint(&e, stderr); return 1; }
  g_unix_fd_add(net_fd, 1 | 16, net_in, loop);
  if (t == media_methods) { int f = vo_sock(true); if (f >= 0) g_unix_fd_add(f, 1, vo_in, NULL); }
  fprintf(stderr, "net: registered %s\n", svc); fflush(stderr);
  g_main_loop_run(loop); return 0;
}
static int net_main(void) {
  static const char *CM = "com.webos.service.connectionmanager", *WF = "com.webos.service.wifi";
  const char *f = getenv("W26_NET_FD"); if (!f) { fprintf(stderr, "net: must be started by netbridge\n"); return 1; }
  net_fd = atoi(f);
  GMainLoop *loop = g_main_loop_new(NULL, 0); LSHandle *cm = NULL, *wf = NULL; LSError e; LSErrorInit(&e);
  if (!LSRegister(CM, &cm, &e) || !LSRegister(WF, &wf, &e)) { LSErrorPrint(&e, stderr); return 1; }
  if (!net_cat(cm, "/", cm_methods, CM) || !net_cat(wf, "/", wifi_methods, WF) || !net_cat(wf, "/p2p", p2p_methods, WF) ||
      !net_cat(wf, "/tethering", teth_methods, WF)) return 1;
  if (!LSSubscriptionSetCancelFunction(cm, net_cancel, NULL, &e) || !LSSubscriptionSetCancelFunction(wf, net_cancel, NULL, &e) ||
      !LSGmainAttach(cm, loop, &e) || !LSGmainAttach(wf, loop, &e)) { LSErrorPrint(&e, stderr); return 1; }
  g_unix_fd_add(net_fd, 1 | 16 /* G_IO_IN|G_IO_HUP */, net_in, loop);
  fprintf(stderr, "net: registered %s, %s\n", CM, WF); fflush(stderr);
  g_main_loop_run(loop); return 0;
}

static LSMethod methods[] = {
  { "getPowerState", get_power_state, 0 },
  { "getPowerOnReason", get_power_on_reason, 0 },
  { "registerPrepareSuspend", ack, 0 }, { "registerPrepareActiveStandby", ack, 0 },
  { "registerPreparePowerOff", ack, 0 }, { "registerPreparePowerOn", ack, 0 },
  { "registerPrepareScreenSaver", ack, 0 }, { "registerPrepareScreenOff", ack, 0 },
  { "responsePrepareSuspend", ack, 0 }, { "responsePrepareActiveStandby", ack, 0 },
  { "responsePreparePowerOff", ack, 0 }, { "responsePreparePowerOn", ack, 0 },
  { "responsePrepareScreenSaver", ack, 0 }, { "responsePrepareScreenOff", ack, 0 },
  { "setKeepAwake", ack, 0 }, { "clearKeepAwake", ack, 0 }, { "getKeepAwake", ack, 0 },
  { "turnOnScreen", ack, 0 }, { "getScreenState", ack, 0 },
  { "reboot", refuse_hw, 0 }, { "turnOff", refuse_hw, 0 }, { "turnOffScreen", refuse_hw, 0 },
  { "shutdown", refuse_hw, 0 }, { "suspend", refuse_hw, 0 }, { "activeStandby", refuse_hw, 0 },
  { NULL, NULL, 0 },
};

int main(int argc, char **argv) {
  (void)argc;
  const char *me = basename(argv[0]);
  if (strstr(me, "connman")) return net_main();
  if (!strcmp(me, "sdx")) return one_main("com.webos.service.sdx", sdx_methods);
  if (!strcmp(me, "umediaserver")) return one_main("com.webos.media", media_methods);
  if (strstr(me, "factorymanager")) return one_main("com.webos.service.factorymanager", fm_methods);
  const char *svc = "com.webos.service.tvpower", *state = "reporting state Active";
  const char *tv_cats[] = { "/", "/power", "/power2", NULL }, *mem_cats[] = { "/", NULL };
  const char **cats = tv_cats; LSMethod *tbl = methods;
  if (strstr(me, "servicemanager")) { svc = "com.webos.service.servicemanager"; state = "reporting prerequisite services as launched"; cats = mem_cats; tbl = sm_methods; }
  if (strstr(me, "utp-dvb")) { svc = "com.webos.service.utp.boot"; state = "acknowledging boot input requests"; cats = mem_cats; tbl = utp_methods; }
  if (strstr(me, "devicereset")) { svc = "com.webos.service.devicereset"; state = "answering queries, ignoring all reset requests"; cats = mem_cats; tbl = dr_methods; }
  if (strstr(me, "videooutputd")) { svc = "com.webos.service.videooutput"; state = "passing video windows on"; cats = mem_cats; tbl = vo_methods; }
  if (strstr(me, "memchute")) { svc = "com.webos.memorymanager"; state = "approving all memory requests"; cats = mem_cats; tbl = mem_methods; }
  LSError e; LSErrorInit(&e);
  LSHandle *sh = NULL;
  if (!LSRegister(svc, &sh, &e)) { LSErrorPrint(&e, stderr); return 1; }
  for (int i = 0; cats[i]; i++)
    if (!LSRegisterCategory(sh, cats[i], tbl, NULL, NULL, &e)) { LSErrorPrint(&e, stderr); LSErrorFree(&e); LSErrorInit(&e); }
  if (tbl == vo_methods && !LSRegisterCategory(sh, "/display", vo_disp, NULL, NULL, &e)) { LSErrorPrint(&e, stderr); return 1; }
  GMainLoop *loop = g_main_loop_new(NULL, 0);
  if (!LSGmainAttach(sh, loop, &e)) { LSErrorPrint(&e, stderr); return 1; }
  fprintf(stderr, "fakesvc: registered %s (as %s), %s\n", svc, me, state); fflush(stderr);
  g_main_loop_run(loop);
  return 0;
}
