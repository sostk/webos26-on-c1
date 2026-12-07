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
 * Built against webOS 26's libluna-service2 + glib without headers (prototypes below).
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <libgen.h>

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
  char buf[1024];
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
  const char *svc = "com.webos.service.tvpower", *state = "reporting state Active";
  const char *tv_cats[] = { "/", "/power", "/power2", NULL }, *mem_cats[] = { "/", NULL };
  const char **cats = tv_cats; LSMethod *tbl = methods;
  if (strstr(me, "servicemanager")) { svc = "com.webos.service.servicemanager"; state = "reporting prerequisite services as launched"; cats = mem_cats; tbl = sm_methods; }
  if (strstr(me, "utp-dvb")) { svc = "com.webos.service.utp.boot"; state = "acknowledging boot input requests"; cats = mem_cats; tbl = utp_methods; }
  if (strstr(me, "devicereset")) { svc = "com.webos.service.devicereset"; state = "answering queries, ignoring all reset requests"; cats = mem_cats; tbl = dr_methods; }
  if (strstr(me, "memchute")) { svc = "com.webos.memorymanager"; state = "approving all memory requests"; cats = mem_cats; tbl = mem_methods; }
  LSError e; LSErrorInit(&e);
  LSHandle *sh = NULL;
  if (!LSRegister(svc, &sh, &e)) { LSErrorPrint(&e, stderr); return 1; }
  for (int i = 0; cats[i]; i++)
    if (!LSRegisterCategory(sh, cats[i], tbl, NULL, NULL, &e)) { LSErrorPrint(&e, stderr); LSErrorFree(&e); LSErrorInit(&e); }
  GMainLoop *loop = g_main_loop_new(NULL, 0);
  if (!LSGmainAttach(sh, loop, &e)) { LSErrorPrint(&e, stderr); return 1; }
  fprintf(stderr, "fakesvc: registered %s (as %s), %s\n", svc, me, state); fflush(stderr);
  g_main_loop_run(loop);
  return 0;
}
