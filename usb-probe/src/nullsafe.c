/* nullsafe: debug preload. strlen(NULL) -> 0 and log the caller, instead of crashing.
   Only affects calls that go through the PLT (i.e. from executables/libraries, not libc-internal). */
#include <stddef.h>
#include <unistd.h>
static void hex(char *b, unsigned long v) { const char *h = "0123456789abcdef"; for (int i = 7; i >= 0; i--) { b[i] = h[v & 15]; v >>= 4; } }
size_t strlen(const char *s) {
  if (!s) {
    char m[] = "nullsafe: strlen(NULL) from 0x00000000\n";
    hex(m + 30, (unsigned long)__builtin_return_address(0));
    write(2, m, sizeof m - 1);
    return 0;
  }
  const char *p = s; while (*p) p++; return (size_t)(p - s);
}
