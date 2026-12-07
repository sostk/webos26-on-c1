/* gfxtest: offscreen GPU + plugin-load probe for webOS 26 userland on LG C1.
 * Runs inside the webOS 26 chroot. Never touches the screen:
 *   - EGL pbuffer only (no window surface, no framebuffer writes)
 *   - plugin test only dlopen()s, never creates a platform
 * Usage: gfxtest egl <libmali path>
 *        gfxtest dlopen <lib path> [lazy|now]
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext;
typedef int32_t EGLint;
typedef unsigned int EGLBoolean, EGLenum;

#define EGL_DEFAULT_DISPLAY ((void *)0)
#define EGL_NO_CONTEXT ((void *)0)
#define EGL_NONE 0x3038
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_SURFACE_TYPE 0x3033
#define EGL_PBUFFER_BIT 0x0001
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_VENDOR 0x3053
#define EGL_VERSION 0x3054
#define EGL_EXTENSIONS 0x3055
#define EGL_CLIENT_APIS 0x308D
#define EGL_OPENGL_ES_API 0x30A0

#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02

static void *lib;
static void *sym(const char *n) {
  void *p = dlsym(lib, n);
  if (!p) { fprintf(stderr, "FAIL: missing symbol %s\n", n); exit(3); }
  return p;
}

static int test_egl(const char *path) {
  lib = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
  if (!lib) { printf("FAIL dlopen %s: %s\n", path, dlerror()); return 2; }
  printf("OK   dlopen %s\n", path);

  EGLDisplay (*GetDisplay)(void *) = sym("eglGetDisplay");
  EGLBoolean (*Initialize)(EGLDisplay, EGLint *, EGLint *) = sym("eglInitialize");
  const char *(*QueryString)(EGLDisplay, EGLint) = sym("eglQueryString");
  EGLBoolean (*BindAPI)(EGLenum) = sym("eglBindAPI");
  EGLBoolean (*ChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *) = sym("eglChooseConfig");
  EGLSurface (*CreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *) = sym("eglCreatePbufferSurface");
  EGLContext (*CreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *) = sym("eglCreateContext");
  EGLBoolean (*MakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = sym("eglMakeCurrent");
  EGLint (*GetError)(void) = sym("eglGetError");
  EGLBoolean (*Terminate)(EGLDisplay) = sym("eglTerminate");
  void (*glClearColor)(float, float, float, float) = sym("glClearColor");
  void (*glClear)(unsigned) = sym("glClear");
  void (*glFinish)(void) = sym("glFinish");
  void (*glReadPixels)(int, int, int, int, unsigned, unsigned, void *) = sym("glReadPixels");
  const unsigned char *(*glGetString)(unsigned) = sym("glGetString");

  EGLDisplay d = GetDisplay(EGL_DEFAULT_DISPLAY);
  if (!d) { printf("FAIL eglGetDisplay err=0x%x\n", GetError()); return 4; }
  EGLint maj = 0, min = 0;
  if (!Initialize(d, &maj, &min)) { printf("FAIL eglInitialize err=0x%x\n", GetError()); return 4; }
  printf("OK   eglInitialize EGL %d.%d\n", maj, min);
  printf("     vendor=%s version=%s apis=%s\n", QueryString(d, EGL_VENDOR), QueryString(d, EGL_VERSION), QueryString(d, EGL_CLIENT_APIS));
  printf("     extensions=%s\n", QueryString(d, EGL_EXTENSIONS));

  BindAPI(EGL_OPENGL_ES_API);
  const EGLint cfg_attr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                              EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
  EGLConfig cfg; EGLint n = 0;
  if (!ChooseConfig(d, cfg_attr, &cfg, 1, &n) || n < 1) { printf("FAIL eglChooseConfig n=%d err=0x%x\n", n, GetError()); return 5; }
  const EGLint pb_attr[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
  EGLSurface s = CreatePbufferSurface(d, cfg, pb_attr);
  if (!s) { printf("FAIL eglCreatePbufferSurface err=0x%x\n", GetError()); return 5; }
  const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
  EGLContext c = CreateContext(d, cfg, EGL_NO_CONTEXT, ctx_attr);
  if (!c) { printf("FAIL eglCreateContext err=0x%x\n", GetError()); return 5; }
  if (!MakeCurrent(d, s, s, c)) { printf("FAIL eglMakeCurrent err=0x%x\n", GetError()); return 5; }
  printf("OK   GLES context: vendor=%s renderer=%s version=%s\n",
         glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION));

  glClearColor(0.0f, 1.0f, 0.0f, 1.0f);   /* pure green */
  glClear(GL_COLOR_BUFFER_BIT);
  glFinish();
  unsigned char px[4] = {0};
  glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
  printf("     readback rgba=%u,%u,%u,%u\n", px[0], px[1], px[2], px[3]);
  int ok = px[0] < 8 && px[1] > 247 && px[2] < 8;
  printf("%s GPU render offscreen\n", ok ? "OK  " : "FAIL");
  MakeCurrent(d, 0, 0, EGL_NO_CONTEXT);
  Terminate(d);
  return ok ? 0 : 6;
}

static int test_dlopen(const char *path, const char *mode) {
  int inst = mode && !strcmp(mode, "instance");
  int flags = (mode && (!strcmp(mode, "now") || inst)) ? RTLD_NOW : RTLD_LAZY;
  void *h = dlopen(path, flags | RTLD_GLOBAL);
  if (!h) { printf("FAIL dlopen(%s, %s): %s\n", path, mode ? mode : "lazy", dlerror()); return 2; }
  printf("OK   dlopen(%s, %s)\n", path, mode ? mode : "lazy");
  /* Qt plugins export qt_plugin_instance / qt_plugin_query_metadata */
  void *q = dlsym(h, "qt_plugin_query_metadata");
  if (q) printf("     qt_plugin_query_metadata present\n");
  if (inst) {
    void *(*qi)(void) = (void *(*)(void))dlsym(h, "qt_plugin_instance");
    if (!qi) { printf("FAIL no qt_plugin_instance\n"); return 3; }
    void *obj = qi();
    printf("%s qt_plugin_instance() = %p\n", obj ? "OK  " : "FAIL", obj);
    return obj ? 0 : 3;
  }
  return 0;
}

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IONBF, 0);
  if (argc >= 3 && !strcmp(argv[1], "egl")) return test_egl(argv[2]);
  if (argc >= 3 && !strcmp(argv[1], "dlopen")) return test_dlopen(argv[2], argc > 3 ? argv[3] : NULL);
  fprintf(stderr, "usage: %s egl <libmali> | dlopen <lib> [lazy|now|instance]\n", argv[0]);
  return 1;
}
