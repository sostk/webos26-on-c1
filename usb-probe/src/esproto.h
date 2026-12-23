/* streaming (MSE) bridge: eswrap.c (in webOS 26, replaces StarfishMediaAPIs) <-> esplayer.c (C1 side, real StarfishMediaAPIs) */
#include <stdint.h>
struct eshdr { uint32_t op, len, extra; int32_t a; int64_t n; }; /* followed by len text bytes, then extra data bytes */
enum { OP_NEW = 1, OP_LOAD, OP_PLAY, OP_PAUSE, OP_SEEK, OP_FEED, OP_FLUSH, OP_EOS, OP_VOLUME, OP_RATE, OP_HDR, OP_TTD, OP_SRVMODE,
  OP_SINK, OP_FG, OP_RESETSUB, OP_TIME, OP_TOTAL, OP_VQ, OP_ABUF, OP_ID, OP_CTX, OP_REPLY = 100, OP_EVENT };
#define ES_TEXT 262144
#define ES_DATA (16 << 20)
#define ES_SOCK "/tmp/w26-es.sock"
