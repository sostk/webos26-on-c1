/* w26c1shim: compatibility shim so webOS 26 userland can use LG C1 (o20n) display bits.
 * LD_PRELOAD into processes that load the C1 Qt platform plugin (libqstarfishegl.so).
 *
 *  1. gbm_*      : webOS 26 libs (libim, Qt eglfs-kms, weston drm) link GBM, which the o22 libmali
 *                  exports. The C1 has no DRM/KMS, so these are inert stubs (device creation fails).
 *  2. LS*PalmService : legacy luna-service2 API used by the C1 plugin, removed in webOS 26.
 *                  Forwarded to LSRegister / LSGmainAttach.
 *  3. QFontEngine private API from Qt 5.12.3 that LG's Qt 5.12.12 changed/removed:
 *       bitmapForGlyph(glyph, QFixed, QTransform&)  -> new overload with QColor& (invalid QColor)
 *       lockedAlphaMapForGlyph(...)                -> returns NULL (caller must fall back)
 *       unlockAlphaMapForGlyph()                   -> no-op
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>

#define EXPORT __attribute__((visibility("default")))

/* ---------- 1. GBM stubs ---------- */
EXPORT void *gbm_create_device(int fd) { (void)fd; return NULL; }
EXPORT void  gbm_device_destroy(void *d) { (void)d; }
EXPORT int   gbm_device_get_fd(void *d) { (void)d; return -1; }
EXPORT int   gbm_device_is_format_supported(void *d, uint32_t f, uint32_t u) { (void)d; (void)f; (void)u; return 0; }
EXPORT void *gbm_bo_create(void *d, uint32_t w, uint32_t h, uint32_t f, uint32_t u) { (void)d; (void)w; (void)h; (void)f; (void)u; return NULL; }
EXPORT void *gbm_bo_create_with_modifiers(void *d, uint32_t w, uint32_t h, uint32_t f, const uint64_t *m, unsigned c) { (void)d; (void)w; (void)h; (void)f; (void)m; (void)c; return NULL; }
EXPORT void *gbm_bo_import(void *d, uint32_t t, void *b, uint32_t u) { (void)d; (void)t; (void)b; (void)u; return NULL; }
EXPORT void  gbm_bo_destroy(void *b) { (void)b; }
EXPORT void *gbm_bo_get_device(void *b) { (void)b; return NULL; }
EXPORT uint32_t gbm_bo_get_format(void *b) { (void)b; return 0; }
EXPORT uint64_t gbm_bo_get_handle(void *b) { (void)b; return 0; }
EXPORT uint64_t gbm_bo_get_handle_for_plane(void *b, int p) { (void)b; (void)p; return 0; }
EXPORT uint32_t gbm_bo_get_height(void *b) { (void)b; return 0; }
EXPORT uint32_t gbm_bo_get_width(void *b) { (void)b; return 0; }
EXPORT uint64_t gbm_bo_get_modifier(void *b) { (void)b; return 0; }
EXPORT uint32_t gbm_bo_get_offset(void *b, int p) { (void)b; (void)p; return 0; }
EXPORT int   gbm_bo_get_plane_count(void *b) { (void)b; return 0; }
EXPORT uint32_t gbm_bo_get_stride(void *b) { (void)b; return 0; }
EXPORT uint32_t gbm_bo_get_stride_for_plane(void *b, int p) { (void)b; (void)p; return 0; }
EXPORT void *gbm_bo_get_user_data(void *b) { (void)b; return NULL; }
EXPORT void  gbm_bo_set_user_data(void *b, void *d, void (*fn)(void *, void *)) { (void)b; (void)d; (void)fn; }
EXPORT void *gbm_bo_map(void *b, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t f, uint32_t *s, void **md) { (void)b; (void)x; (void)y; (void)w; (void)h; (void)f; (void)s; (void)md; return NULL; }
EXPORT void  gbm_bo_unmap(void *b, void *md) { (void)b; (void)md; }
EXPORT int   gbm_bo_write(void *b, const void *buf, size_t c) { (void)b; (void)buf; (void)c; return -1; }
EXPORT void *gbm_surface_create(void *d, uint32_t w, uint32_t h, uint32_t f, uint32_t u) { (void)d; (void)w; (void)h; (void)f; (void)u; return NULL; }
EXPORT void *gbm_surface_create_with_modifiers(void *d, uint32_t w, uint32_t h, uint32_t f, const uint64_t *m, unsigned c) { (void)d; (void)w; (void)h; (void)f; (void)m; (void)c; return NULL; }
EXPORT void  gbm_surface_destroy(void *s) { (void)s; }
EXPORT void *gbm_surface_lock_front_buffer(void *s) { (void)s; return NULL; }
EXPORT void  gbm_surface_release_buffer(void *s, void *b) { (void)s; (void)b; }

/* ---------- 2. legacy luna-service2 PalmService API ---------- */
typedef struct { void *handle; } LSPalmService;
typedef unsigned char lsbool;
static void *ls_sym(const char *n) {
  void *p = dlsym(RTLD_DEFAULT, n);
  if (!p) fprintf(stderr, "w26c1shim: %s not found\n", n);
  return p;
}
EXPORT lsbool LSRegisterPalmService(const char *name, LSPalmService **out, void *lserror) {
  lsbool (*reg)(const char *, void **, void *) = ls_sym("LSRegister");
  if (!reg || !out) return 0;
  LSPalmService *ps = calloc(1, sizeof *ps);
  if (!ps) return 0;
  if (!reg(name, &ps->handle, lserror)) { free(ps); return 0; }
  *out = ps;
  return 1;
}
EXPORT void *LSPalmServiceGetPrivateConnection(LSPalmService *ps) { return ps ? ps->handle : NULL; }
EXPORT lsbool LSGmainAttachPalmService(LSPalmService *ps, void *loop, void *lserror) {
  lsbool (*att)(void *, void *, void *) = ls_sym("LSGmainAttach");
  return (att && ps) ? att(ps->handle, loop, lserror) : 0;
}

/* ---------- 3. Qt 5.12.3 QFontEngine private API ---------- */
/* QColor layout (Qt5): int spec; union { ushort array[5]; } ct; ushort pad  -> 16 bytes. Invalid color. */
struct QColorRaw { int spec; unsigned short ct[5]; unsigned short pad; };

/* ARM EABI, non-trivial QImage returned via hidden pointer; we forward args in identical order. */
typedef void (*bitmap_new_fn)(void *ret, void *self, unsigned glyph, int subpix, const void *xf, const void *color);

EXPORT void qfe_bitmapForGlyph_old(void *ret, void *self, unsigned glyph, int subpix, const void *xf)
    __asm__("_ZN11QFontEngine14bitmapForGlyphEj6QFixedRK10QTransform");
void qfe_bitmapForGlyph_old(void *ret, void *self, unsigned glyph, int subpix, const void *xf) {
  static bitmap_new_fn fn;
  if (!fn) fn = (bitmap_new_fn)dlvsym(RTLD_DEFAULT, "_ZN11QFontEngine14bitmapForGlyphEj6QFixedRK10QTransformRK6QColor", "Qt_5_PRIVATE_API");
  struct QColorRaw invalid = { 0, { 0xffff, 0, 0, 0, 0 }, 0 };
  if (!fn) { fprintf(stderr, "w26c1shim: new bitmapForGlyph missing\n"); abort(); }
  fn(ret, self, glyph, subpix, xf, &invalid);
}

EXPORT void *qfe_lockedAlphaMap_old(void *self, unsigned glyph, int subpix, int fmt, const void *xf, void *offset)
    __asm__("_ZN11QFontEngine22lockedAlphaMapForGlyphEj6QFixedNS_11GlyphFormatERK10QTransformP6QPoint");
void *qfe_lockedAlphaMap_old(void *self, unsigned glyph, int subpix, int fmt, const void *xf, void *offset) {
  (void)self; (void)glyph; (void)subpix; (void)fmt; (void)xf; (void)offset;
  return NULL;
}

EXPORT void qfe_unlockAlphaMap_old(void *self) __asm__("_ZN11QFontEngine22unlockAlphaMapForGlyphEv");
void qfe_unlockAlphaMap_old(void *self) { (void)self; }
