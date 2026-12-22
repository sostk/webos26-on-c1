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
  if (last.tv_sec && (now.tv_sec - last.tv_sec) * 1000 + (now.tv_nsec - last.tv_nsec) / 1000000 < 100) return; /* was 1 s: dropped the last frame of a burst */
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
  { /* stats: non-black pixel count per capture; keep the richest frame as shot-best */
    static long best = -1; long nz = 0; const uint32_t *q = (const uint32_t *)px;
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) if (q[i] & 0x00FFFFFF) nz++;
    FILE *lf = fopen("/tmp/eglcompat-shot.log", "a");
    if (lf) { fprintf(lf, "t=%ld.%03ld nonblack=%ld/%d\n", (long)now.tv_sec, now.tv_nsec / 1000000, nz, w * h); fclose(lf); }
    if (nz > best) { best = nz; FILE *bf = fopen("/tmp/eglcompat-shot-best.rgba", "w"); if (bf) { fwrite(px, 1, (size_t)w * h * 4, bf); fclose(bf); } }
  }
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


/* ---- GL diagnostics (client processes only, not the compositor): log GL errors after texture uploads and
   shader compile/link failures to /tmp/eglcompat-gl.log (capped). Used to find out why Flutter images don't draw. */
typedef unsigned GLenum_; typedef unsigned GLuint_; typedef int GLint_; typedef int GLsizei_;
static unsigned (*gl_err)(void);
static int gl_nlog;
static int bgra_fix = 1; /* EGLCOMPAT_NOBGRAFIX=1 disables */
static void gllog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void gllog(const char *fmt, ...) {
  if (gl_nlog++ > 400) return;
  FILE *f = fopen("/tmp/eglcompat-gl.log", "a"); if (!f) return;
  va_list ap; va_start(ap, fmt); fprintf(f, "[%d] ", (int)getpid()); vfprintf(f, fmt, ap); fputc('\n', f); va_end(ap); fclose(f);
}
static unsigned glerr(void) { if (!gl_err) gl_err = (unsigned (*)(void))dlsym(RTLD_DEFAULT, "glGetError"); return gl_err ? gl_err() : 0; }
static int unpack_rowlen;
static void (*r_pixstore)(GLenum_, GLint_);
static void w_pixstore(GLenum_ p, GLint_ v) { if (p == 0x0CF2 /* UNPACK_ROW_LENGTH */) unpack_rowlen = v; r_pixstore(p, v); }
/* copy w x h BGRA pixels (rows of rowlen pixels) into a tight RGBA buffer */
static unsigned char *swz(const void *d, GLsizei_ w, GLsizei_ h) {
  int rl = unpack_rowlen > 0 ? unpack_rowlen : w;
  unsigned char *o = malloc((size_t)w * h * 4); if (!o) return NULL;
  for (int y = 0; y < h; y++) {
    const unsigned char *s = (const unsigned char *)d + (size_t)y * rl * 4; unsigned char *q = o + (size_t)y * w * 4;
    for (int x = 0; x < w; x++, s += 4, q += 4) { q[0] = s[2]; q[1] = s[1]; q[2] = s[0]; q[3] = s[3]; }
  }
  return o;
}
static void (*r_teximage)(GLenum_, GLint_, GLint_, GLsizei_, GLsizei_, GLint_, GLenum_, GLenum_, const void *);
static void w_teximage(GLenum_ t, GLint_ l, GLint_ ifmt, GLsizei_ w, GLsizei_ h, GLint_ b, GLenum_ f, GLenum_ ty, const void *d) {
  if (bgra_fix && f == 0x80E1 && ty == 0x1401) {
    unsigned char *o = d ? swz(d, w, h) : NULL;
    int sv = unpack_rowlen; if (sv > 0) r_pixstore(0x0CF2, 0);
    r_teximage(t, l, 0x1908, w, h, b, 0x1908, ty, o ? (const void *)o : d);
    if (sv > 0) r_pixstore(0x0CF2, sv);
    free(o); gllog("glTexImage2D BGRA->RGBA %dx%d -> err=0x%x", w, h, glerr()); return;
  }
  r_teximage(t, l, ifmt, w, h, b, f, ty, d); unsigned e = glerr();
  static int n; if (e || n++ < 12) gllog("glTexImage2D tgt=0x%x lvl=%d ifmt=0x%x %dx%d fmt=0x%x type=0x%x data=%p -> err=0x%x", t, l, ifmt, w, h, f, ty, d, e);
}
static void (*r_texsub)(GLenum_, GLint_, GLint_, GLint_, GLsizei_, GLsizei_, GLenum_, GLenum_, const void *);
static void w_texsub(GLenum_ t, GLint_ l, GLint_ x, GLint_ y, GLsizei_ w, GLsizei_ h, GLenum_ f, GLenum_ ty, const void *d) {
  if (bgra_fix && f == 0x80E1 /* BGRA_EXT */ && ty == 0x1401 && d) {
    unsigned char *o = swz(d, w, h);
    if (o) {
      int sv = unpack_rowlen; if (sv > 0) r_pixstore(0x0CF2, 0);
      r_texsub(t, l, x, y, w, h, 0x1908 /* RGBA */, ty, o);
      if (sv > 0) r_pixstore(0x0CF2, sv);
      free(o); unsigned e = glerr(); static int n; if (e || n++ < 4) gllog("glTexSubImage2D BGRA->RGBA swizzled %dx%d -> err=0x%x", w, h, e);
      return;
    }
  }
  r_texsub(t, l, x, y, w, h, f, ty, d); unsigned e = glerr();
  static int n; if (e || n++ < 12) gllog("glTexSubImage2D lvl=%d %d,%d %dx%d fmt=0x%x type=0x%x -> err=0x%x", l, x, y, w, h, f, ty, e);
}
static void (*r_texstorage)(GLenum_, GLsizei_, GLenum_, GLsizei_, GLsizei_);
static void w_texstorage(GLenum_ t, GLsizei_ lv, GLenum_ ifmt, GLsizei_ w, GLsizei_ h) {
  if (bgra_fix && ifmt == 0x93A1 /* BGRA8_EXT */) ifmt = 0x8058 /* RGBA8 */;
  r_texstorage(t, lv, ifmt, w, h); unsigned e = glerr();
  static int n; if (e || n++ < 12) gllog("glTexStorage2D lvls=%d ifmt=0x%x %dx%d -> err=0x%x", lv, ifmt, w, h, e);
}
static void (*r_compile)(GLuint_);
static void w_compile(GLuint_ sh) {
  r_compile(sh);
  void (*gi)(GLuint_, GLenum_, GLint_ *) = (void (*)(GLuint_, GLenum_, GLint_ *))dlsym(RTLD_DEFAULT, "glGetShaderiv");
  void (*gl)(GLuint_, GLsizei_, GLsizei_ *, char *) = (void (*)(GLuint_, GLsizei_, GLsizei_ *, char *))dlsym(RTLD_DEFAULT, "glGetShaderInfoLog");
  GLint_ ok = 1; if (gi) gi(sh, 0x8B81 /* COMPILE_STATUS */, &ok);
  static int n; n++;
  if (!ok) { char log[400] = ""; if (gl) gl(sh, sizeof log - 1, NULL, log); gllog("SHADER COMPILE FAILED id=%u: %s", sh, log); }
  else if (n <= 3) gllog("shader compiled ok id=%u", sh);
}
static void (*r_link)(GLuint_);
static void w_link(GLuint_ pr) {
  r_link(pr);
  void (*gi)(GLuint_, GLenum_, GLint_ *) = (void (*)(GLuint_, GLenum_, GLint_ *))dlsym(RTLD_DEFAULT, "glGetProgramiv");
  void (*gl)(GLuint_, GLsizei_, GLsizei_ *, char *) = (void (*)(GLuint_, GLsizei_, GLsizei_ *, char *))dlsym(RTLD_DEFAULT, "glGetProgramInfoLog");
  GLint_ ok = 1; if (gi) gi(pr, 0x8B82 /* LINK_STATUS */, &ok);
  static int n; n++;
  if (!ok) { char log[400] = ""; if (gl) gl(pr, sizeof log - 1, NULL, log); gllog("PROGRAM LINK FAILED id=%u: %s", pr, log); }
  else if (n <= 3) gllog("program linked ok id=%u", pr);
}
static fp gl_wrap(const char *name, fp f) {
  if (is_compositor < 0) { char exe[256] = ""; ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1); if (n > 0) exe[n] = 0; is_compositor = strstr(exe, "surface-manager") != NULL; }
  if (is_compositor || !f || !name) return f;
  if (!strcmp(name, "glTexImage2D")) { r_teximage = (void *)f; return (fp)w_teximage; }
  if (!strcmp(name, "glTexSubImage2D")) { r_texsub = (void *)f; return (fp)w_texsub; }
  if (!strcmp(name, "glPixelStorei")) { r_pixstore = (void *)f; return (fp)w_pixstore; }
  if (!strcmp(name, "glTexStorage2D")) { r_texstorage = (void *)f; return (fp)w_texstorage; }
  if (!strcmp(name, "glCompileShader")) { r_compile = (void *)f; return (fp)w_compile; }
  if (!strcmp(name, "glLinkProgram")) { r_link = (void *)f; return (fp)w_link; }
  return f;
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
  return gl_wrap(name, f);
}
