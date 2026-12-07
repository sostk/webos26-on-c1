/* qmltest: minimal full-screen QML viewer built against webOS 26's Qt 5.12.12 without Qt headers.
 * Calls Qt by mangled symbol (ARM EABI, Itanium C++ ABI). Exits by itself after <seconds> (SIGALRM).
 * Usage: qmltest <file.qml> [seconds] [engine]
 *   engine: load with QQmlApplicationEngine (root object is a Window, e.g. Eos.Window WebOSWindow)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

typedef struct { void *d; } QString;
typedef struct { void *d; } QUrl;

extern void QGuiApplication_ctor(void *self, int *argc, char **argv, int flags) __asm__("_ZN15QGuiApplicationC1ERiPPci");
extern int  QGuiApplication_exec(void) __asm__("_ZN15QGuiApplication4execEv");
extern void QQuickView_ctor(void *self, void *parent) __asm__("_ZN10QQuickViewC1EP7QWindow");
extern void QQuickView_setSource(void *self, const QUrl *u) __asm__("_ZN10QQuickView9setSourceERK4QUrl");
extern void QQuickView_setResizeMode(void *self, int mode) __asm__("_ZN10QQuickView13setResizeModeENS_10ResizeModeE");
extern int  QQuickView_status(const void *self) __asm__("_ZNK10QQuickView6statusEv");
extern void QWindow_showFullScreen(void *self) __asm__("_ZN7QWindow14showFullScreenEv");
extern void QUrl_fromLocalFile(QUrl *ret, const QString *s) __asm__("_ZN4QUrl13fromLocalFileERK7QString");
extern void QQmlAppEngine_ctor(void *self, const QString *path, void *parent) __asm__("_ZN21QQmlApplicationEngineC1ERK7QStringP7QObject");
extern void QString_ctor(QString *self, const unsigned short *u, int n) __asm__("_ZN7QStringC1EPK5QChari");

static int qargc = 1;
static char *qargv[] = { "qmltest", NULL };
static unsigned char app_mem[256] __attribute__((aligned(16)));

static void on_alarm(int s) { (void)s; static const char m[] = "qmltest: time limit reached, exiting\n"; write(2, m, sizeof m - 1); _exit(0); }

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IONBF, 0);
  if (argc < 2) { fprintf(stderr, "usage: %s file.qml [seconds]\n", argv[0]); return 1; }
  int secs = argc > 2 ? atoi(argv[2]) : 20;
  signal(SIGALRM, on_alarm);
  alarm(secs);

  printf("qmltest: creating QGuiApplication (QT_QPA_PLATFORM=%s)\n", getenv("QT_QPA_PLATFORM") ? getenv("QT_QPA_PLATFORM") : "(default)");
  QGuiApplication_ctor(app_mem, &qargc, qargv, 0x050c0c /* QT_VERSION 5.12.12 */);
  printf("qmltest: QGuiApplication OK\n");

  if (argc > 3 && !strcmp(argv[3], "engine")) {
    size_t n = strlen(argv[1]);
    unsigned short *u16 = calloc(n + 1, sizeof *u16);
    for (size_t i = 0; i < n; i++) u16[i] = (unsigned char)argv[1][i];
    QString path; QString_ctor(&path, u16, (int)n);
    void *eng = calloc(1, 1024);
    QQmlAppEngine_ctor(eng, &path, NULL);
    printf("qmltest: QQmlApplicationEngine loaded, entering event loop for %d s\n", secs);
    return QGuiApplication_exec();
  }

  void *view = calloc(1, 1024);
  QQuickView_ctor(view, NULL);
  printf("qmltest: QQuickView OK\n");
  QQuickView_setResizeMode(view, 1 /* SizeRootObjectToView */);

  size_t n = strlen(argv[1]);
  unsigned short *u16 = calloc(n + 1, sizeof *u16);
  for (size_t i = 0; i < n; i++) u16[i] = (unsigned char)argv[1][i];
  QString path; QString_ctor(&path, u16, (int)n);
  QUrl url; QUrl_fromLocalFile(&url, &path);
  QQuickView_setSource(view, &url);
  int st = QQuickView_status(view);
  printf("qmltest: setSource status=%d (1=Ready 3=Error)\n", st);
  if (st == 3) return 3;

  QWindow_showFullScreen(view);
  printf("qmltest: shown fullscreen, entering event loop for %d s\n", secs);
  return QGuiApplication_exec();
}
