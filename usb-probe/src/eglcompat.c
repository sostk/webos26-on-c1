/* eglcompat: make webOS 26 Weston's gl-renderer use C1 Mali (EGL 1.4) the legacy way.
   1. Hide EGL_EXT_platform_base so Weston falls back to eglGetDisplay(native_display).
   2. Wrap eglCreateImageKHR: log failures, and retry Wayland-buffer imports without
      EGL_WAYLAND_PLANE_WL (older Mali drivers reject that attribute). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
typedef void *EGLDisplay, *EGLContext, *EGLImageKHR, *EGLClientBuffer; typedef int EGLint; typedef unsigned EGLenum;
#define EGL_EXTENSIONS 0x3055
#define EGL_NONE 0x3038
#define EGL_WAYLAND_BUFFER_WL 0x31D5
#define EGL_WAYLAND_PLANE_WL 0x31D6
typedef void (*fp)(void);
static EGLImageKHR (*real_ci)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *);
static EGLint (*real_err)(void);
static int nlog;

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
  if (f && name && !strcmp(name, "eglQueryWaylandBufferWL")) {
    real_qwb = (unsigned (*)(EGLDisplay, void *, EGLint, EGLint *))f;
    fprintf(stderr, "eglcompat: wrapping eglQueryWaylandBufferWL\n");
    return (fp)my_qwb;
  }
  return f;
}
