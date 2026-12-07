/* eglcompat: make webOS 26 Weston's gl-renderer use C1 Mali (EGL 1.4) the legacy way.
   1. Hide EGL_EXT_platform_base so Weston falls back to eglGetDisplay(native_display).
   2. Wrap eglCreateImageKHR: log failures, and retry Wayland-buffer imports without
      EGL_WAYLAND_PLANE_WL (older Mali drivers reject that attribute).
   3. Frame capture (compositor only): while /tmp/eglcompat-shot.req exists, composed frames are read back
      with glReadPixels just before they are presented (at most one per second) and written to
      /tmp/eglcompat-shot.rgba (raw RGBA, bottom-up rows, size in /tmp/eglcompat-shot.txt), so the file
      always holds the latest frame even when the screen is idle at the end of a run. Used because LG's Weston build does not
      expose the screenshooter protocol and the C1's fb0 is not readable. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
typedef void *EGLDisplay, *EGLContext, *EGLImageKHR, *EGLClientBuffer; typedef int EGLint; typedef unsigned EGLenum;
#define EGL_EXTENSIONS 0x3055
#define EGL_NONE 0x3038
#define EGL_WAYLAND_BUFFER_WL 0x31D5
#define EGL_WAYLAND_PLANE_WL 0x31D6
typedef void (*fp)(void);
static EGLImageKHR (*real_ci)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *);
static EGLint (*real_err)(void);
static int nlog;

/* ---- frame capture ---- */
typedef unsigned EGLBoolean; typedef void *EGLSurface;
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
static int is_compositor = -1;
static void maybe_capture(EGLDisplay d, EGLSurface s) {
  if (is_compositor < 0) {
    char exe[256] = ""; ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1); if (n > 0) exe[n] = 0;
    is_compositor = strstr(exe, "surface-manager") != NULL;
  }
  if (!is_compositor || access("/tmp/eglcompat-shot.req", F_OK) != 0) return;
  static struct timespec last; struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
  if (last.tv_sec && now.tv_sec - last.tv_sec < 1) return;
  last = now;
  static EGLBoolean (*qs)(EGLDisplay, EGLSurface, EGLint, EGLint *);
  static void (*rp)(int, int, int, int, unsigned, unsigned, void *);
  if (!qs) qs = (EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint, EGLint *))dlsym(RTLD_DEFAULT, "eglQuerySurface");
  if (!rp) rp = (void (*)(int, int, int, int, unsigned, unsigned, void *))dlsym(RTLD_DEFAULT, "glReadPixels");
  EGLint w = 1920, h = 1080;
  if (qs) { qs(d, s, EGL_WIDTH, &w); qs(d, s, EGL_HEIGHT, &h); }
  if (!rp || w <= 0 || h <= 0 || w > 8192 || h > 8192) { fprintf(stderr, "eglcompat: capture unavailable\n"); return; }
  unsigned char *px = malloc((size_t)w * h * 4); if (!px) return;
  rp(0, 0, w, h, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, px);
  int fd = open("/tmp/eglcompat-shot.rgba.new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd >= 0) { size_t off = 0, len = (size_t)w * h * 4; while (off < len) { ssize_t k = write(fd, px + off, len - off); if (k <= 0) break; off += k; } close(fd); rename("/tmp/eglcompat-shot.rgba.new", "/tmp/eglcompat-shot.rgba"); }
  FILE *f = fopen("/tmp/eglcompat-shot.txt", "w"); if (f) { fprintf(f, "%d %d\n", w, h); fclose(f); }
  free(px);
  static int nshot; if (nshot++ < 3) fprintf(stderr, "eglcompat: captured frame %dx%d\n", w, h);
}
EGLBoolean eglSwapBuffers(EGLDisplay d, EGLSurface s) {
  static EGLBoolean (*real)(EGLDisplay, EGLSurface);
  if (!real) real = (EGLBoolean (*)(EGLDisplay, EGLSurface))dlsym(RTLD_NEXT, "eglSwapBuffers");
  maybe_capture(d, s);
  return real(d, s);
}
static EGLBoolean (*real_swd)(EGLDisplay, EGLSurface, const EGLint *, EGLint);
static EGLBoolean my_swd(EGLDisplay d, EGLSurface s, const EGLint *r, EGLint n) { maybe_capture(d, s); return real_swd(d, s, r, n); }

const char *eglQueryString(EGLDisplay dpy, EGLint name) {
  static const char *(*real)(EGLDisplay, EGLint);
  if (!real) real = (const char *(*)(EGLDisplay, EGLint))dlsym(RTLD_NEXT, "eglQueryString");
  if (dpy == NULL && name == EGL_EXTENSIONS) {
    static int once; if (!once++) fprintf(stderr, "eglcompat: hiding EGL_EXT_platform_base from client extensions\n");
    return "EGL_EXT_client_extensions EGL_KHR_client_get_all_proc_addresses";
  }
  return real ? real(dpy, name) : NULL;
}

static EGLImageKHR my_ci(EGLDisplay d, EGLContext c, EGLenum t, EGLClientBuffer b, const EGLint *a) {
  EGLImageKHR img = real_ci(d, c, t, b, a);
  if (img) return img;
  EGLint e = real_err ? real_err() : 0;
  if (nlog < 6) {
    fprintf(stderr, "eglcompat: eglCreateImageKHR(target=0x%x) failed err=0x%x attribs:", t, e);
    for (const EGLint *p = a; p && *p != EGL_NONE; p += 2) fprintf(stderr, " 0x%x=%d", p[0], p[1]);
    fprintf(stderr, "\n");
  }
  if (t == EGL_WAYLAND_BUFFER_WL && a) {
    EGLint na[32]; int n = 0;
    for (const EGLint *p = a; *p != EGL_NONE && n < 30; p += 2)
      if (p[0] != EGL_WAYLAND_PLANE_WL) { na[n++] = p[0]; na[n++] = p[1]; }
    na[n] = EGL_NONE;
    img = real_ci(d, c, t, b, n ? na : NULL);
    if (!img) img = real_ci(d, EGL_NONE == 0 ? c : (EGLContext)0, t, b, NULL);
    if (nlog < 6) fprintf(stderr, "eglcompat:   retry without PLANE_WL -> %s (err=0x%x)\n", img ? "OK" : "fail", img ? 0 : (real_err ? real_err() : 0));
  }
  nlog++;
  return img;
}

static unsigned (*real_qwb)(EGLDisplay, void *, EGLint, EGLint *);
static int nq;
static unsigned my_qwb(EGLDisplay d, void *buf, EGLint attr, EGLint *val) {
  unsigned r = real_qwb(d, buf, attr, val);
  if (nq++ < 24) fprintf(stderr, "eglcompat: eglQueryWaylandBufferWL(attr=0x%x) -> %u val=%d err=0x%x\n", attr, r, val ? *val : -1, r ? 0 : (real_err ? real_err() : 0));
  return r;
}

fp eglGetProcAddress(const char *name) {
  static fp (*real)(const char *);
  if (!real) real = (fp (*)(const char *))dlsym(RTLD_NEXT, "eglGetProcAddress");
  if (!real_err) real_err = (EGLint (*)(void))dlsym(RTLD_NEXT, "eglGetError");
  fp f = real(name);
  if (f && name && !strcmp(name, "eglCreateImageKHR")) {
    real_ci = (EGLImageKHR (*)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *))f;
    fprintf(stderr, "eglcompat: wrapping eglCreateImageKHR\n");
    return (fp)my_ci;
  }
  if (f && name && (!strcmp(name, "eglSwapBuffersWithDamageEXT") || !strcmp(name, "eglSwapBuffersWithDamageKHR"))) {
    real_swd = (EGLBoolean (*)(EGLDisplay, EGLSurface, const EGLint *, EGLint))f;
    return (fp)my_swd;
  }
  if (f && name && !strcmp(name, "eglQueryWaylandBufferWL")) {
    real_qwb = (unsigned (*)(EGLDisplay, void *, EGLint, EGLint *))f;
    fprintf(stderr, "eglcompat: wrapping eglQueryWaylandBufferWL\n");
    return (fp)my_qwb;
  }
  return f;
}
