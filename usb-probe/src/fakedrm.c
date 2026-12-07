/* fakedrm: user-space DRM/KMS + GBM emulation so webOS 26's Weston drm-backend can run on the
 * LG C1 (kernel 4.4, no DRM). LD_PRELOAD it into surface-manager (before libw26c1shim.so).
 *
 *  - open("/dev/dri/card0") returns an eventfd that stands in for the DRM device.
 *  - libdrm KMS calls describe 1 CRTC, 1 HDMI connector (1920x1080@60), 1 encoder and 1 primary
 *    plane (universal planes, legacy page flips; atomic is refused).
 *  - Page-flip events are delivered on a 60 Hz monotonic tick through the eventfd.
 *  - GBM: gbm_surface is a token. EGL calls that receive it are redirected to Mali fbdev:
 *    eglGetDisplay(gbm_device) -> eglGetDisplay(EGL_DEFAULT_DISPLAY),
 *    eglCreateWindowSurface(gbm_surface) -> native window 0 (= /dev/fb0).
 *    eglSwapBuffers puts the frame on screen; lock_front_buffer just hands Weston a token bo.
 *  - udev: the "drm" enumeration returns a fake card0 device.
 *
 * Env: FAKEDRM_DEBUG=1 (verbose), FAKEDRM_W/H (mode, default 1920x1080), FAKEDRM_HZ (60),
 *      FAKEDRM_NATIVE_WINDOW (EGL native window for fbdev, default 0).
 *      FAKEDRM_OFFSCREEN=1: render into an EGL pbuffer instead of the fbdev window, so nothing reaches the
 *        screen (background runs next to the C1 UI); frame capture via libeglcompat still works.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <gbm.h>
#include <drm_fourcc.h>

#define EXPORT __attribute__((visibility("default")))
#define DRM_MAJOR_NUM 226

static int dbg = -1;
static void logf_(int verbose, const char *fmt, ...) {
  if (dbg < 0) dbg = getenv("FAKEDRM_DEBUG") ? atoi(getenv("FAKEDRM_DEBUG")) : 0;
  if (verbose && !dbg) return;
  va_list ap; va_start(ap, fmt);
  fprintf(stderr, "fakedrm: "); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
  va_end(ap);
}
#define LOG(...)  logf_(0, __VA_ARGS__)
#define VLOG(...) logf_(1, __VA_ARGS__)

static void *next_sym(const char *n) {
  void *p = dlsym(RTLD_NEXT, n);
  if (!p) LOG("WARNING: real %s not found", n);
  return p;
}

/* ---------------------------------------------------------------- object ids & mode */
enum { ID_PLANE = 30, ID_CRTC = 31, ID_ENCODER = 32, ID_CONNECTOR = 33, ID_PROP_TYPE = 100 };

static int mode_w = 1920, mode_h = 1080, mode_hz = 60;
static long long period_ns = 16666667;

static void fill_mode(drmModeModeInfo *m) {
  memset(m, 0, sizeof *m);
  if (mode_w == 1920 && mode_h == 1080) {
    m->clock = 148500; m->hdisplay = 1920; m->hsync_start = 2008; m->hsync_end = 2052; m->htotal = 2200;
    m->vdisplay = 1080; m->vsync_start = 1084; m->vsync_end = 1089; m->vtotal = 1125;
  } else {
    m->hdisplay = mode_w; m->hsync_start = mode_w + 88; m->hsync_end = mode_w + 132; m->htotal = mode_w + 280;
    m->vdisplay = mode_h; m->vsync_start = mode_h + 4; m->vsync_end = mode_h + 9; m->vtotal = mode_h + 45;
    m->clock = (uint32_t)((long long)m->htotal * m->vtotal * mode_hz / 1000);
  }
  m->vrefresh = mode_hz;
  m->flags = DRM_MODE_FLAG_PHSYNC | DRM_MODE_FLAG_PVSYNC;
  m->type = DRM_MODE_TYPE_PREFERRED | DRM_MODE_TYPE_DRIVER;
  snprintf(m->name, sizeof m->name, "%dx%d", mode_w, mode_h);
}

/* ---------------------------------------------------------------- fake device fds */
#define MAXFD 8
static int fake_fds[MAXFD] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;

static int is_fake(int fd) {
  if (fd < 0) return 0;
  for (int i = 0; i < MAXFD; i++) if (fake_fds[i] == fd) return 1;
  return 0;
}

static void init_once(void) {
  static int done; if (done) return; done = 1;
  if (getenv("FAKEDRM_W")) mode_w = atoi(getenv("FAKEDRM_W"));
  if (getenv("FAKEDRM_H")) mode_h = atoi(getenv("FAKEDRM_H"));
  if (getenv("FAKEDRM_HZ")) mode_hz = atoi(getenv("FAKEDRM_HZ"));
  if (mode_hz <= 0) mode_hz = 60;
  period_ns = 1000000000LL / mode_hz;
  LOG("active: %dx%d@%d, fake device /dev/dri/card0", mode_w, mode_h, mode_hz);
}

static int is_card_path(const char *p) {
  return p && (!strcmp(p, "/dev/dri/card0") || !strncmp(p, "/dev/dri/card", 13));
}

static int open_fake(const char *path) {
  init_once();
  int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (fd < 0) return -1;
  pthread_mutex_lock(&lk);
  for (int i = 0; i < MAXFD; i++) if (fake_fds[i] < 0) { fake_fds[i] = fd; break; }
  pthread_mutex_unlock(&lk);
  LOG("open(%s) -> fake fd %d", path, fd);
  return fd;
}

EXPORT int open64(const char *path, int flags, ...) {
  static int (*real)(const char *, int, ...);
  mode_t mode = 0;
  if (flags & (O_CREAT | O_TMPFILE)) { va_list ap; va_start(ap, flags); mode = va_arg(ap, mode_t); va_end(ap); }
  if (is_card_path(path)) return open_fake(path);
  if (!real) real = next_sym("open64");
  return real(path, flags, mode);
}

EXPORT int open(const char *path, int flags, ...) {
  static int (*real)(const char *, int, ...);
  mode_t mode = 0;
  if (flags & (O_CREAT | O_TMPFILE)) { va_list ap; va_start(ap, flags); mode = va_arg(ap, mode_t); va_end(ap); }
  if (is_card_path(path)) return open_fake(path);
  if (!real) real = next_sym("open");
  return real(path, flags, mode);
}

EXPORT int close(int fd) {
  static int (*real)(int);
  if (!real) real = next_sym("close");
  if (is_fake(fd)) {
    pthread_mutex_lock(&lk);
    for (int i = 0; i < MAXFD; i++) if (fake_fds[i] == fd) fake_fds[i] = -1;
    pthread_mutex_unlock(&lk);
    LOG("close(fake fd %d)", fd);
  }
  return real(fd);
}

static void fake_stat(struct stat64 *st) {
  memset(st, 0, sizeof *st);
  st->st_mode = S_IFCHR | 0660;
  st->st_rdev = makedev(DRM_MAJOR_NUM, 0);
  st->st_nlink = 1;
}

EXPORT int fstat64(int fd, struct stat64 *st) {
  static int (*real)(int, struct stat64 *);
  if (is_fake(fd)) { fake_stat(st); VLOG("fstat64(fake fd %d) -> char 226:0", fd); return 0; }
  if (!real) real = next_sym("fstat64");
  return real(fd, st);
}

EXPORT int stat64(const char *path, struct stat64 *st) {
  static int (*real)(const char *, struct stat64 *);
  if (is_card_path(path)) { fake_stat(st); VLOG("stat64(%s) -> char 226:0", path); return 0; }
  if (!real) real = next_sym("stat64");
  return real(path, st);
}

EXPORT int ioctl(int fd, unsigned long req, ...) {
  static int (*real)(int, unsigned long, ...);
  va_list ap; va_start(ap, req); void *arg = va_arg(ap, void *); va_end(ap);
  if (is_fake(fd)) { LOG("raw ioctl(fake fd, 0x%lx) -> ENOTTY", req); errno = ENOTTY; return -1; }
  if (!real) real = next_sym("ioctl");
  return real(fd, req, arg);
}

/* ---------------------------------------------------------------- page-flip / vblank timing */
struct flip_ev { void *data; unsigned seq; long long ts_ns; int fd; struct flip_ev *next; };
static struct flip_ev *pending_head, *ready_head;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static pthread_t flip_thread;
static int flip_thread_started;
static unsigned vbl_seq;

static long long now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static long long next_tick(long long t) { return (t / period_ns + 1) * period_ns; }

static void *flip_main(void *unused) {
  (void)unused;
  pthread_mutex_lock(&lk);
  for (;;) {
    while (!pending_head) pthread_cond_wait(&cv, &lk);
    struct flip_ev *e = pending_head; pending_head = e->next;
    pthread_mutex_unlock(&lk);
    long long tgt = next_tick(now_ns());
    struct timespec ts = { (time_t)(tgt / 1000000000LL), (long)(tgt % 1000000000LL) };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
    pthread_mutex_lock(&lk);
    e->ts_ns = tgt; e->seq = (unsigned)(tgt / period_ns);
    e->next = NULL;
    struct flip_ev **pp = &ready_head; while (*pp) pp = &(*pp)->next; *pp = e;
    uint64_t one = 1;
    if (write(e->fd, &one, sizeof one) < 0) {}
  }
  return NULL;
}

EXPORT int drmModePageFlip(int fd, uint32_t crtc_id, uint32_t fb_id, uint32_t flags, void *user_data) {
  VLOG("PageFlip crtc %u fb %u flags 0x%x", crtc_id, fb_id, flags);
  struct flip_ev *e = calloc(1, sizeof *e);
  e->data = user_data; e->fd = fd;
  pthread_mutex_lock(&lk);
  if (!flip_thread_started) { pthread_create(&flip_thread, NULL, flip_main, NULL); flip_thread_started = 1; }
  struct flip_ev **pp = &pending_head; while (*pp) pp = &(*pp)->next; *pp = e;
  pthread_cond_signal(&cv);
  pthread_mutex_unlock(&lk);
  return 0;
}

EXPORT int drmHandleEvent(int fd, drmEventContextPtr ev) {
  uint64_t cnt; if (read(fd, &cnt, sizeof cnt) < 0) {}
  pthread_mutex_lock(&lk);
  struct flip_ev *list = NULL, **tail = &list, **pp = &ready_head;
  while (*pp) {
    if ((*pp)->fd == fd) { struct flip_ev *e = *pp; *pp = e->next; e->next = NULL; *tail = e; tail = &e->next; }
    else pp = &(*pp)->next;
  }
  pthread_mutex_unlock(&lk);
  int n = 0;
  while (list) {
    struct flip_ev *e = list; list = e->next;
    unsigned sec = (unsigned)(e->ts_ns / 1000000000LL), usec = (unsigned)((e->ts_ns % 1000000000LL) / 1000);
    if (ev->version >= 3 && ev->page_flip_handler2) ev->page_flip_handler2(fd, e->seq, sec, usec, ID_CRTC, e->data);
    else if (ev->page_flip_handler) ev->page_flip_handler(fd, e->seq, sec, usec, e->data);
    free(e); n++;
  }
  VLOG("HandleEvent delivered %d flip(s)", n);
  return 0;
}

EXPORT int drmWaitVBlank(int fd, drmVBlankPtr vbl) {
  (void)fd;
  if (vbl->request.type & DRM_VBLANK_EVENT) { VLOG("WaitVBlank with EVENT -> EINVAL"); errno = EINVAL; return -1; }
  long long last = (now_ns() / period_ns) * period_ns;
  vbl->reply.sequence = (unsigned)(last / period_ns);
  vbl->reply.tval_sec = (long)(last / 1000000000LL);
  vbl->reply.tval_usec = (long)((last % 1000000000LL) / 1000);
  vbl_seq = vbl->reply.sequence;
  return 0;
}

/* ---------------------------------------------------------------- caps, master, misc */
EXPORT int drmGetCap(int fd, uint64_t cap, uint64_t *value) {
  (void)fd;
  switch (cap) {
  case DRM_CAP_DUMB_BUFFER: *value = 1; break;
  case DRM_CAP_TIMESTAMP_MONOTONIC: *value = 1; break;
  case DRM_CAP_CRTC_IN_VBLANK_EVENT: *value = 1; break;
  case DRM_CAP_CURSOR_WIDTH: case DRM_CAP_CURSOR_HEIGHT: errno = EINVAL; LOG("GetCap(cursor %llu) -> EINVAL", (unsigned long long)cap); return -1;
  default: *value = 0; break;
  }
  VLOG("GetCap(%llu) -> %llu", (unsigned long long)cap, (unsigned long long)*value);
  return 0;
}

EXPORT int drmSetClientCap(int fd, uint64_t cap, uint64_t value) {
  (void)fd;
  int ok = (cap == DRM_CLIENT_CAP_UNIVERSAL_PLANES || cap == DRM_CLIENT_CAP_STEREO_3D || cap == DRM_CLIENT_CAP_ASPECT_RATIO);
  LOG("SetClientCap(%llu=%llu) -> %s", (unsigned long long)cap, (unsigned long long)value, ok ? "ok" : "refused");
  if (!ok) { errno = EOPNOTSUPP; return -1; }
  return 0;
}

EXPORT int drmSetMaster(int fd) { (void)fd; return 0; }
EXPORT int drmDropMaster(int fd) { (void)fd; return 0; }
EXPORT int drmGetMagic(int fd, drm_magic_t *m) { (void)fd; *m = 1; return 0; }
EXPORT int drmAuthMagic(int fd, drm_magic_t m) { (void)fd; (void)m; return 0; }

EXPORT int drmIoctl(int fd, unsigned long req, void *arg) {
  (void)arg;
  LOG("drmIoctl(fd %d, 0x%lx) -> ENOTTY (unsupported)", fd, req);
  errno = ENOTTY; return -1;
}

/* ---------------------------------------------------------------- KMS objects */
EXPORT drmModeResPtr drmModeGetResources(int fd) {
  (void)fd; init_once();
  drmModeResPtr r = calloc(1, sizeof *r);
  r->count_crtcs = 1; r->crtcs = malloc(sizeof(uint32_t)); r->crtcs[0] = ID_CRTC;
  r->count_connectors = 1; r->connectors = malloc(sizeof(uint32_t)); r->connectors[0] = ID_CONNECTOR;
  r->count_encoders = 1; r->encoders = malloc(sizeof(uint32_t)); r->encoders[0] = ID_ENCODER;
  r->min_width = 1; r->max_width = 4096; r->min_height = 1; r->max_height = 4096;
  VLOG("GetResources");
  return r;
}
EXPORT void drmModeFreeResources(drmModeResPtr r) { if (!r) return; free(r->crtcs); free(r->connectors); free(r->encoders); free(r->fbs); free(r); }

EXPORT drmModeConnectorPtr drmModeGetConnector(int fd, uint32_t id) {
  (void)fd;
  if (id != ID_CONNECTOR) { errno = ENOENT; return NULL; }
  drmModeConnectorPtr c = calloc(1, sizeof *c);
  c->connector_id = ID_CONNECTOR; c->encoder_id = ID_ENCODER;
  c->connector_type = getenv("FAKEDRM_HDMI") ? DRM_MODE_CONNECTOR_HDMIA : DRM_MODE_CONNECTOR_TV; c->connector_type_id = 1; /* "TV-1", the name LG weston.ini expects */
  c->connection = DRM_MODE_CONNECTED; c->mmWidth = 1428; c->mmHeight = 804;
  c->subpixel = DRM_MODE_SUBPIXEL_UNKNOWN;
  c->count_modes = 1; c->modes = malloc(sizeof(drmModeModeInfo)); fill_mode(c->modes);
  c->count_encoders = 1; c->encoders = malloc(sizeof(uint32_t)); c->encoders[0] = ID_ENCODER;
  c->count_props = 0; c->props = NULL; c->prop_values = NULL;
  VLOG("GetConnector(%u)", id);
  return c;
}
EXPORT drmModeConnectorPtr drmModeGetConnectorCurrent(int fd, uint32_t id) { return drmModeGetConnector(fd, id); }
EXPORT void drmModeFreeConnector(drmModeConnectorPtr c) { if (!c) return; free(c->modes); free(c->encoders); free(c->props); free(c->prop_values); free(c); }

EXPORT drmModeEncoderPtr drmModeGetEncoder(int fd, uint32_t id) {
  (void)fd;
  if (id != ID_ENCODER) { errno = ENOENT; return NULL; }
  drmModeEncoderPtr e = calloc(1, sizeof *e);
  e->encoder_id = ID_ENCODER; e->encoder_type = DRM_MODE_ENCODER_TMDS; e->crtc_id = ID_CRTC; e->possible_crtcs = 1;
  return e;
}
EXPORT void drmModeFreeEncoder(drmModeEncoderPtr e) { free(e); }

static uint32_t cur_fb;
EXPORT drmModeCrtcPtr drmModeGetCrtc(int fd, uint32_t id) {
  (void)fd;
  if (id != ID_CRTC) { errno = ENOENT; return NULL; }
  drmModeCrtcPtr c = calloc(1, sizeof *c);
  c->crtc_id = ID_CRTC; c->buffer_id = cur_fb; c->width = mode_w; c->height = mode_h;
  c->mode_valid = 1; fill_mode(&c->mode);
  return c;
}
EXPORT void drmModeFreeCrtc(drmModeCrtcPtr c) { free(c); }

EXPORT drmModePlaneResPtr drmModeGetPlaneResources(int fd) {
  (void)fd;
  drmModePlaneResPtr p = calloc(1, sizeof *p);
  p->count_planes = 1; p->planes = malloc(sizeof(uint32_t)); p->planes[0] = ID_PLANE;
  return p;
}
EXPORT void drmModeFreePlaneResources(drmModePlaneResPtr p) { if (!p) return; free(p->planes); free(p); }

static const uint32_t plane_formats[] = {
  DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888, DRM_FORMAT_XBGR8888, DRM_FORMAT_ABGR8888,
  DRM_FORMAT_RGBX8888, DRM_FORMAT_RGBA8888, DRM_FORMAT_BGRX8888, DRM_FORMAT_BGRA8888,
};
EXPORT drmModePlanePtr drmModeGetPlane(int fd, uint32_t id) {
  (void)fd;
  if (id != ID_PLANE) { errno = ENOENT; return NULL; }
  drmModePlanePtr p = calloc(1, sizeof *p);
  p->plane_id = ID_PLANE; p->crtc_id = ID_CRTC; p->fb_id = cur_fb; p->possible_crtcs = 1;
  p->count_formats = sizeof plane_formats / sizeof plane_formats[0];
  p->formats = malloc(sizeof plane_formats); memcpy(p->formats, plane_formats, sizeof plane_formats);
  return p;
}
EXPORT void drmModeFreePlane(drmModePlanePtr p) { if (!p) return; free(p->formats); free(p); }

EXPORT drmModeObjectPropertiesPtr drmModeObjectGetProperties(int fd, uint32_t id, uint32_t type) {
  (void)fd;
  drmModeObjectPropertiesPtr o = calloc(1, sizeof *o);
  if (id == ID_PLANE && type == DRM_MODE_OBJECT_PLANE) {
    o->count_props = 1;
    o->props = malloc(sizeof(uint32_t)); o->props[0] = ID_PROP_TYPE;
    o->prop_values = malloc(sizeof(uint64_t)); o->prop_values[0] = DRM_PLANE_TYPE_PRIMARY;
  }
  VLOG("ObjectGetProperties(%u, 0x%x) -> %u props", id, type, o->count_props);
  return o;
}
EXPORT void drmModeFreeObjectProperties(drmModeObjectPropertiesPtr o) { if (!o) return; free(o->props); free(o->prop_values); free(o); }

EXPORT drmModePropertyPtr drmModeGetProperty(int fd, uint32_t id) {
  (void)fd;
  if (id != ID_PROP_TYPE) { errno = ENOENT; return NULL; }
  drmModePropertyPtr p = calloc(1, sizeof *p);
  p->prop_id = ID_PROP_TYPE; p->flags = DRM_MODE_PROP_ENUM | DRM_MODE_PROP_IMMUTABLE;
  strcpy(p->name, "type");
  static const char *names[] = { "Overlay", "Primary", "Cursor" };
  p->count_enums = 3; p->enums = calloc(3, sizeof *p->enums);
  p->count_values = 3; p->values = calloc(3, sizeof(uint64_t));
  for (int i = 0; i < 3; i++) { p->enums[i].value = i; strcpy(p->enums[i].name, names[i]); p->values[i] = i; }
  return p;
}
EXPORT void drmModeFreeProperty(drmModePropertyPtr p) { if (!p) return; free(p->values); free(p->enums); free(p->blob_ids); free(p); }

EXPORT drmModePropertyBlobPtr drmModeGetPropertyBlob(int fd, uint32_t id) { (void)fd; (void)id; errno = ENOENT; return NULL; }
EXPORT void drmModeFreePropertyBlob(drmModePropertyBlobPtr b) { if (b) { free(b->data); free(b); } }
static uint32_t next_blob = 500;
EXPORT int drmModeCreatePropertyBlob(int fd, const void *d, size_t s, uint32_t *id) { (void)fd; (void)d; (void)s; *id = next_blob++; return 0; }
EXPORT int drmModeDestroyPropertyBlob(int fd, uint32_t id) { (void)fd; (void)id; return 0; }

/* ---------------------------------------------------------------- framebuffers & modeset */
static uint32_t next_fb = 1000;
EXPORT int drmModeAddFB(int fd, uint32_t w, uint32_t h, uint8_t depth, uint8_t bpp, uint32_t pitch, uint32_t bo, uint32_t *id) {
  (void)fd; (void)depth; (void)bpp; (void)pitch; (void)bo;
  *id = next_fb++; VLOG("AddFB %ux%u -> %u", w, h, *id); return 0;
}
EXPORT int drmModeAddFB2(int fd, uint32_t w, uint32_t h, uint32_t fmt, const uint32_t bo[4], const uint32_t pitch[4],
                         const uint32_t off[4], uint32_t *id, uint32_t flags) {
  (void)fd; (void)bo; (void)pitch; (void)off; (void)flags;
  *id = next_fb++; VLOG("AddFB2 %ux%u fmt %.4s -> %u", w, h, (char *)&fmt, *id); return 0;
}
EXPORT int drmModeAddFB2WithModifiers(int fd, uint32_t w, uint32_t h, uint32_t fmt, const uint32_t bo[4], const uint32_t pitch[4],
                                      const uint32_t off[4], const uint64_t mod[4], uint32_t *id, uint32_t flags) {
  (void)mod;
  return drmModeAddFB2(fd, w, h, fmt, bo, pitch, off, id, flags);
}
EXPORT int drmModeRmFB(int fd, uint32_t id) { (void)fd; VLOG("RmFB %u", id); return 0; }

EXPORT int drmModeSetCrtc(int fd, uint32_t crtc, uint32_t fb, uint32_t x, uint32_t y, uint32_t *conns, int n, drmModeModeInfoPtr mode) {
  (void)fd; (void)x; (void)y; (void)conns;
  cur_fb = fb;
  LOG("SetCrtc crtc %u fb %u connectors %d mode %s", crtc, fb, n, mode ? mode->name : "(off)");
  return 0;
}
EXPORT int drmModeSetPlane(int fd, uint32_t plane, uint32_t crtc, uint32_t fb, uint32_t flags, int32_t cx, int32_t cy,
                           uint32_t cw, uint32_t ch, uint32_t sx, uint32_t sy, uint32_t sw, uint32_t sh) {
  (void)fd; (void)flags; (void)cx; (void)cy; (void)cw; (void)ch; (void)sx; (void)sy; (void)sw; (void)sh;
  VLOG("SetPlane plane %u crtc %u fb %u", plane, crtc, fb); return 0;
}
EXPORT int drmModeCrtcSetGamma(int fd, uint32_t c, uint32_t s, const uint16_t *r, const uint16_t *g, const uint16_t *b) {
  (void)fd; (void)c; (void)s; (void)r; (void)g; (void)b; return 0;
}
EXPORT int drmModeConnectorSetProperty(int fd, uint32_t c, uint32_t p, uint64_t v) { (void)fd; (void)c; (void)p; (void)v; return 0; }
EXPORT int drmModeSetCursor(int fd, uint32_t c, uint32_t bo, uint32_t w, uint32_t h) { (void)fd; (void)c; (void)bo; (void)w; (void)h; errno = ENXIO; return -1; }
EXPORT int drmModeMoveCursor(int fd, uint32_t c, int x, int y) { (void)fd; (void)c; (void)x; (void)y; errno = ENXIO; return -1; }

/* atomic is refused through drmSetClientCap; these exist only so nothing jumps into real libdrm */
EXPORT drmModeAtomicReqPtr drmModeAtomicAlloc(void) { LOG("AtomicAlloc called (unexpected)"); return NULL; }
EXPORT void drmModeAtomicFree(drmModeAtomicReqPtr r) { (void)r; }
EXPORT int drmModeAtomicAddProperty(drmModeAtomicReqPtr r, uint32_t o, uint32_t p, uint64_t v) { (void)r; (void)o; (void)p; (void)v; errno = EINVAL; return -1; }
EXPORT int drmModeAtomicCommit(int fd, drmModeAtomicReqPtr r, uint32_t f, void *u) { (void)fd; (void)r; (void)f; (void)u; LOG("AtomicCommit called (unexpected)"); errno = EINVAL; return -1; }

/* ---------------------------------------------------------------- GBM */
#define NBO 4
struct fgbm_dev { uint32_t magic; int fd; };
struct fgbm_bo { uint32_t magic; struct fgbm_surf *surf; uint32_t w, h, format, stride, handle; int locked;
                 void *user; void (*destroy)(struct gbm_bo *, void *); };
struct fgbm_surf { uint32_t magic; uint32_t w, h, format; struct fgbm_bo bos[NBO]; };
#define MAGIC_DEV 0x46444556u
#define MAGIC_BO  0x46424f5fu
#define MAGIC_SURF 0x46535246u

static struct fgbm_dev *the_dev;
static struct fgbm_surf *the_surf;
static uint32_t surf_format = DRM_FORMAT_XRGB8888;

EXPORT struct gbm_device *gbm_create_device(int fd) {
  struct fgbm_dev *d = calloc(1, sizeof *d); d->magic = MAGIC_DEV; d->fd = fd; the_dev = d;
  LOG("gbm_create_device(fd %d) -> fake %p", fd, (void *)d);
  return (struct gbm_device *)d;
}
EXPORT void gbm_device_destroy(struct gbm_device *g) { if ((void *)g == the_dev) the_dev = NULL; free(g); }
EXPORT int gbm_device_get_fd(struct gbm_device *g) { return ((struct fgbm_dev *)g)->fd; }
EXPORT int gbm_device_is_format_supported(struct gbm_device *g, uint32_t f, uint32_t u) { (void)g; (void)f; (void)u; return 1; }

EXPORT struct gbm_surface *gbm_surface_create(struct gbm_device *g, uint32_t w, uint32_t h, uint32_t fmt, uint32_t flags) {
  (void)g; (void)flags;
  struct fgbm_surf *s = calloc(1, sizeof *s);
  s->magic = MAGIC_SURF; s->w = w; s->h = h; s->format = fmt;
  for (int i = 0; i < NBO; i++) {
    struct fgbm_bo *b = &s->bos[i];
    b->magic = MAGIC_BO; b->surf = s; b->w = w; b->h = h; b->format = fmt; b->stride = w * 4; b->handle = 1 + i;
  }
  the_surf = s; surf_format = fmt;
  LOG("gbm_surface_create %ux%u fmt %.4s flags 0x%x -> %p", w, h, (char *)&fmt, flags, (void *)s);
  return (struct gbm_surface *)s;
}
EXPORT struct gbm_surface *gbm_surface_create_with_modifiers(struct gbm_device *g, uint32_t w, uint32_t h, uint32_t fmt,
                                                             const uint64_t *mods, const unsigned int n) {
  (void)mods; (void)n;
  return gbm_surface_create(g, w, h, fmt, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
}
EXPORT void gbm_surface_destroy(struct gbm_surface *gs) {
  struct fgbm_surf *s = (struct fgbm_surf *)gs;
  if (!s) return;
  for (int i = 0; i < NBO; i++) if (s->bos[i].destroy) s->bos[i].destroy((struct gbm_bo *)&s->bos[i], s->bos[i].user);
  if (s == the_surf) the_surf = NULL;
  free(s);
}
EXPORT struct gbm_bo *gbm_surface_lock_front_buffer(struct gbm_surface *gs) {
  struct fgbm_surf *s = (struct fgbm_surf *)gs;
  static int rr;
  for (int k = 0; k < NBO; k++) {
    int i = (rr + k) % NBO;
    if (!s->bos[i].locked) { s->bos[i].locked = 1; rr = i + 1; VLOG("lock_front_buffer -> bo %d", i); return (struct gbm_bo *)&s->bos[i]; }
  }
  LOG("lock_front_buffer: all %d bos locked", NBO);
  return NULL;
}
EXPORT void gbm_surface_release_buffer(struct gbm_surface *gs, struct gbm_bo *bo) { (void)gs; if (bo) ((struct fgbm_bo *)bo)->locked = 0; }
EXPORT int gbm_surface_has_free_buffers(struct gbm_surface *gs) {
  struct fgbm_surf *s = (struct fgbm_surf *)gs;
  for (int i = 0; i < NBO; i++) if (!s->bos[i].locked) return 1;
  return 0;
}

EXPORT struct gbm_bo *gbm_bo_create(struct gbm_device *g, uint32_t w, uint32_t h, uint32_t fmt, uint32_t flags) {
  (void)g; static int n; if (n++ >= 3) { errno = ENOSYS; return NULL; }
  LOG("gbm_bo_create %ux%u fmt %.4s flags 0x%x -> NULL (no standalone bos)", w, h, (char *)&fmt, flags);
  errno = ENOSYS; return NULL;
}
EXPORT struct gbm_bo *gbm_bo_create_with_modifiers(struct gbm_device *g, uint32_t w, uint32_t h, uint32_t f, const uint64_t *m, unsigned n) {
  (void)m; (void)n; return gbm_bo_create(g, w, h, f, 0);
}
EXPORT struct gbm_bo *gbm_bo_import(struct gbm_device *g, uint32_t type, void *buf, uint32_t usage) {
  (void)g; (void)buf; (void)usage; VLOG("gbm_bo_import(type 0x%x) -> NULL", type); errno = ENOSYS; return NULL;
}
EXPORT void gbm_bo_destroy(struct gbm_bo *bo) {
  struct fgbm_bo *b = (struct fgbm_bo *)bo;
  if (b && b->destroy) { b->destroy(bo, b->user); b->destroy = NULL; b->user = NULL; }
}
EXPORT int gbm_bo_write(struct gbm_bo *bo, const void *buf, size_t n) { (void)bo; (void)buf; (void)n; errno = ENOSYS; return -1; }
EXPORT uint32_t gbm_bo_get_width(struct gbm_bo *bo) { return ((struct fgbm_bo *)bo)->w; }
EXPORT uint32_t gbm_bo_get_height(struct gbm_bo *bo) { return ((struct fgbm_bo *)bo)->h; }
EXPORT uint32_t gbm_bo_get_stride(struct gbm_bo *bo) { return ((struct fgbm_bo *)bo)->stride; }
EXPORT uint32_t gbm_bo_get_stride_for_plane(struct gbm_bo *bo, int p) { (void)p; return ((struct fgbm_bo *)bo)->stride; }
EXPORT uint32_t gbm_bo_get_format(struct gbm_bo *bo) { return ((struct fgbm_bo *)bo)->format; }
EXPORT uint32_t gbm_bo_get_bpp(struct gbm_bo *bo) { (void)bo; return 32; }
EXPORT uint32_t gbm_bo_get_offset(struct gbm_bo *bo, int p) { (void)bo; (void)p; return 0; }
EXPORT int gbm_bo_get_plane_count(struct gbm_bo *bo) { (void)bo; return 1; }
EXPORT uint64_t gbm_bo_get_modifier(struct gbm_bo *bo) { (void)bo; return DRM_FORMAT_MOD_INVALID; }
EXPORT struct gbm_device *gbm_bo_get_device(struct gbm_bo *bo) { (void)bo; return (struct gbm_device *)the_dev; }
EXPORT union gbm_bo_handle gbm_bo_get_handle(struct gbm_bo *bo) { union gbm_bo_handle h; h.u64 = 0; h.u32 = ((struct fgbm_bo *)bo)->handle; return h; }
EXPORT union gbm_bo_handle gbm_bo_get_handle_for_plane(struct gbm_bo *bo, int p) { (void)p; return gbm_bo_get_handle(bo); }
EXPORT int gbm_bo_get_fd(struct gbm_bo *bo) { (void)bo; errno = ENOSYS; return -1; }
EXPORT void gbm_bo_set_user_data(struct gbm_bo *bo, void *data, void (*destroy)(struct gbm_bo *, void *)) {
  struct fgbm_bo *b = (struct fgbm_bo *)bo; b->user = data; b->destroy = destroy;
}
EXPORT void *gbm_bo_get_user_data(struct gbm_bo *bo) { return ((struct fgbm_bo *)bo)->user; }

/* ---------------------------------------------------------------- EGL redirection to Mali fbdev */
typedef void *EGLDisplay, *EGLConfig, *EGLSurface; typedef int EGLint; typedef unsigned EGLBoolean;
#define EGL_BUFFER_SIZE 0x3020
#define EGL_NATIVE_VISUAL_ID 0x302E

EXPORT EGLDisplay eglGetDisplay(void *native) {
  static EGLDisplay (*real)(void *);
  if (!real) real = next_sym("eglGetDisplay");
  if (native && native == (void *)the_dev) {
    LOG("eglGetDisplay(gbm device) -> Mali fbdev EGL_DEFAULT_DISPLAY");
    return real(NULL);
  }
  return real(native);
}

EXPORT EGLSurface eglCreateWindowSurface(EGLDisplay d, EGLConfig c, void *win, const EGLint *attr) {
  static EGLSurface (*real)(EGLDisplay, EGLConfig, void *, const EGLint *);
  if (!real) real = next_sym("eglCreateWindowSurface");
  if (win && ((struct fgbm_surf *)win == the_surf)) {
    if (getenv("FAKEDRM_OFFSCREEN") && atoi(getenv("FAKEDRM_OFFSCREEN"))) {
      static EGLSurface (*pb)(EGLDisplay, EGLConfig, const EGLint *);
      if (!pb) pb = next_sym("eglCreatePbufferSurface");
      EGLint pa[] = { 0x3057 /* EGL_WIDTH */, (EGLint)the_surf->w, 0x3056 /* EGL_HEIGHT */, (EGLint)the_surf->h, 0x3038 };
      EGLSurface s = pb ? pb(d, c, pa) : NULL;
      LOG("eglCreateWindowSurface(gbm surface) -> OFF-SCREEN pbuffer %ux%u -> %p", the_surf->w, the_surf->h, s);
      return s;  /* never falls back to the screen */
    }
    long nw = getenv("FAKEDRM_NATIVE_WINDOW") ? atol(getenv("FAKEDRM_NATIVE_WINDOW")) : 0;
    EGLSurface s = real(d, c, (void *)nw, attr);
    LOG("eglCreateWindowSurface(gbm surface) -> fbdev native window %ld -> %p", nw, s);
    return s;
  }
  return real(d, c, win, attr);
}

EXPORT EGLBoolean eglGetConfigAttrib(EGLDisplay d, EGLConfig c, EGLint attr, EGLint *val) {
  static EGLBoolean (*real)(EGLDisplay, EGLConfig, EGLint, EGLint *);
  if (!real) real = next_sym("eglGetConfigAttrib");
  EGLBoolean r = real(d, c, attr, val);
  if (r && attr == EGL_NATIVE_VISUAL_ID && the_dev) {
    EGLint bs = 0;
    real(d, c, EGL_BUFFER_SIZE, &bs);
    if (bs == 32) *val = (EGLint)surf_format;
  }
  return r;
}

/* ---------------------------------------------------------------- udev: fake drm card0 */
struct udev; struct udev_device; struct udev_enumerate; struct udev_list_entry;
#define FAKE_SYSPATH "/sys/devices/platform/fakedrm/drm/card0"
static char fake_entry_tag, fake_dev_tag;
#define FAKE_ENTRY ((struct udev_list_entry *)&fake_entry_tag)
#define FAKE_DEV   ((struct udev_device *)&fake_dev_tag)
static struct udev_enumerate *drm_enums[8];

static void *udev_sym(const char *n) {
  /* drm-backend.so (and its libudev) is dlopen()ed privately, so RTLD_NEXT can't see libudev */
  static void *h;
  if (!h) h = dlopen("libudev.so.1", RTLD_NOW | RTLD_GLOBAL);
  void *p = h ? dlvsym(h, n, "LIBUDEV_183") : NULL;
  if (!p && h) p = dlsym(h, n);
  if (!p) LOG("WARNING: real %s not found (%s)", n, h ? "symbol" : dlerror());
  return p;
}
#define REAL(type, name, args) static type (*real) args; if (!real) real = (type (*) args)udev_sym(#name)

EXPORT int udev_enumerate_add_match_subsystem(struct udev_enumerate *e, const char *sub) {
  REAL(int, udev_enumerate_add_match_subsystem, (struct udev_enumerate *, const char *));
  if (sub && !strcmp(sub, "drm")) for (int i = 0; i < 8; i++) if (!drm_enums[i] || drm_enums[i] == e) { drm_enums[i] = e; break; }
  return real(e, sub);
}
EXPORT struct udev_list_entry *udev_enumerate_get_list_entry(struct udev_enumerate *e) {
  REAL(struct udev_list_entry *, udev_enumerate_get_list_entry, (struct udev_enumerate *));
  for (int i = 0; i < 8; i++) if (drm_enums[i] == e) { VLOG("udev drm enumeration -> fake card0"); return FAKE_ENTRY; }
  return real(e);
}
EXPORT struct udev_enumerate *udev_enumerate_unref(struct udev_enumerate *e) {
  REAL(struct udev_enumerate *, udev_enumerate_unref, (struct udev_enumerate *));
  for (int i = 0; i < 8; i++) if (drm_enums[i] == e) drm_enums[i] = NULL;
  return real(e);
}
EXPORT const char *udev_list_entry_get_name(struct udev_list_entry *le) {
  REAL(const char *, udev_list_entry_get_name, (struct udev_list_entry *));
  return le == FAKE_ENTRY ? FAKE_SYSPATH : real(le);
}
EXPORT struct udev_list_entry *udev_list_entry_get_next(struct udev_list_entry *le) {
  REAL(struct udev_list_entry *, udev_list_entry_get_next, (struct udev_list_entry *));
  return le == FAKE_ENTRY ? NULL : real(le);
}
EXPORT struct udev_device *udev_device_new_from_syspath(struct udev *u, const char *p) {
  REAL(struct udev_device *, udev_device_new_from_syspath, (struct udev *, const char *));
  return (p && !strcmp(p, FAKE_SYSPATH)) ? FAKE_DEV : real(u, p);
}
EXPORT struct udev_device *udev_device_new_from_subsystem_sysname(struct udev *u, const char *sub, const char *name) {
  REAL(struct udev_device *, udev_device_new_from_subsystem_sysname, (struct udev *, const char *, const char *));
  if (sub && name && !strcmp(sub, "drm") && !strncmp(name, "card", 4)) return FAKE_DEV;
  return real(u, sub, name);
}
EXPORT struct udev_device *udev_device_unref(struct udev_device *d) {
  REAL(struct udev_device *, udev_device_unref, (struct udev_device *));
  return d == FAKE_DEV ? NULL : real(d);
}
EXPORT struct udev_device *udev_device_ref(struct udev_device *d) {
  REAL(struct udev_device *, udev_device_ref, (struct udev_device *));
  return d == FAKE_DEV ? d : real(d);
}
EXPORT const char *udev_device_get_devnode(struct udev_device *d) {
  REAL(const char *, udev_device_get_devnode, (struct udev_device *));
  return d == FAKE_DEV ? "/dev/dri/card0" : real(d);
}
EXPORT dev_t udev_device_get_devnum(struct udev_device *d) {
  REAL(dev_t, udev_device_get_devnum, (struct udev_device *));
  return d == FAKE_DEV ? makedev(DRM_MAJOR_NUM, 0) : real(d);
}
EXPORT const char *udev_device_get_syspath(struct udev_device *d) {
  REAL(const char *, udev_device_get_syspath, (struct udev_device *));
  return d == FAKE_DEV ? FAKE_SYSPATH : real(d);
}
EXPORT const char *udev_device_get_sysnum(struct udev_device *d) {
  REAL(const char *, udev_device_get_sysnum, (struct udev_device *));
  return d == FAKE_DEV ? "0" : real(d);
}
EXPORT const char *udev_device_get_sysname(struct udev_device *d) {
  REAL(const char *, udev_device_get_sysname, (struct udev_device *));
  return d == FAKE_DEV ? "card0" : real(d);
}
EXPORT const char *udev_device_get_subsystem(struct udev_device *d) {
  REAL(const char *, udev_device_get_subsystem, (struct udev_device *));
  return d == FAKE_DEV ? "drm" : real(d);
}
EXPORT const char *udev_device_get_property_value(struct udev_device *d, const char *k) {
  REAL(const char *, udev_device_get_property_value, (struct udev_device *, const char *));
  if (d == FAKE_DEV) { VLOG("udev fake card0 property %s -> NULL", k); return NULL; }
  return real(d, k);
}
EXPORT const char *udev_device_get_sysattr_value(struct udev_device *d, const char *k) {
  REAL(const char *, udev_device_get_sysattr_value, (struct udev_device *, const char *));
  if (d == FAKE_DEV) return (k && !strcmp(k, "boot_vga")) ? "1" : NULL;
  return real(d, k);
}
EXPORT struct udev_device *udev_device_get_parent_with_subsystem_devtype(struct udev_device *d, const char *s, const char *t) {
  REAL(struct udev_device *, udev_device_get_parent_with_subsystem_devtype, (struct udev_device *, const char *, const char *));
  return d == FAKE_DEV ? NULL : real(d, s, t);
}
