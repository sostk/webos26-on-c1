/* faketvpower: stand-in for LG's tvpowerd inside the webOS 26 chroot on the C1.
 * Registers com.webos.service.tvpower (installed as /usr/sbin/tvpowerd so the bus role matches) and
 * reports the TV as permanently "Active". Never touches hardware: reboot / power-off / screen-off
 * requests are acknowledged and logged only. Built against webOS 26's libluna-service2 + glib
 * without headers (prototypes below).
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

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
  fprintf(stderr, "faketvpower: %s%s/%s from %s payload=%s\n", "", LSMessageGetCategory(m) ? LSMessageGetCategory(m) : "",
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
  fprintf(stderr, "faketvpower: IGNORED hardware power request %s (fake service never acts)\n", LSMessageGetMethod(m));
  return reply(sh, m, "");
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

int main(void) {
  LSError e; LSErrorInit(&e);
  LSHandle *sh = NULL;
  if (!LSRegister("com.webos.service.tvpower", &sh, &e)) { LSErrorPrint(&e, stderr); return 1; }
  const char *cats[] = { "/", "/power", "/power2", NULL };
  for (int i = 0; cats[i]; i++)
    if (!LSRegisterCategory(sh, cats[i], methods, NULL, NULL, &e)) { LSErrorPrint(&e, stderr); LSErrorFree(&e); LSErrorInit(&e); }
  GMainLoop *loop = g_main_loop_new(NULL, 0);
  if (!LSGmainAttach(sh, loop, &e)) { LSErrorPrint(&e, stderr); return 1; }
  fprintf(stderr, "faketvpower: registered com.webos.service.tvpower, reporting state Active\n"); fflush(stderr);
  g_main_loop_run(loop);
  return 0;
}
