/* What BLCIT and its locked-down helper say to each other, over two pipes.
   BLCIT sends a Cmd. The helper answers with messages, and may ask for pieces of the file. BLCIT trusts nothing it is sent. */
#ifndef BOXMSG_H
#define BOXMSG_H
#include "base.h"
#include <string.h>
enum { DO_UNPACK = 1, DO_LIST, DO_GET, DO_PICTURE, DO_TABLES };
typedef struct { u32 op, nested; u64 size; u32 index, json; wchar_t name[600]; char pass[1100]; } Cmd;      /* nested: found inside something else; json: 0 = Excel */
typedef struct { u32 type, len; } Msg;                       /* then len bytes */
#define MSG_MAX  (256u << 10)
#define READ_MAX (512u << 10)
enum { M_READ = 'R', M_ENTRY = 'E', M_DATA = 'D', M_END = 'F', M_PICTURE = 'P', M_PROGRESS = 'G', M_DONE = 'Z' };      /* M_PROGRESS: a u32 from 1 to 1000 that only ever grows, while a JSON file becomes tables */
typedef struct { u64 off; u32 n, zero; } AskRead;            /* the answer: a u32 (1 = ok), then n bytes */
typedef struct { u64 size, mtime; u32 index, zero; } Entry;  /* then the name. size: a hint only */
typedef struct { u32 w, h; } Pic;                            /* then rows of 32-bit pixels as M_DATA */
typedef struct { u32 code, skipped, unsure, zero; } Done;
enum { B_OK, B_LOCKED, B_BADPASS, B_DAMAGED, B_UNSUP, B_KEEP, B_NOMEM, B_READ, B_EMPTY, B_CRASH, B_STOP, B_START, B_FULL, B_LIMIT, B_CODES };
static inline int is_archive(const u8 *p, size_t n) {       /* by what it starts with, never by its name */
#define SIG(at, s) (n >= (at) + sizeof s - 1 && !memcmp(p + (at), s, sizeof s - 1))
    return SIG(0, "PK\3\4") || SIG(0, "PK\5\6") || SIG(0, "7z\xBC\xAF\x27\x1C") || SIG(0, "Rar!\x1A\x07") || SIG(0, "\x1F\x8B\x08") || SIG(0, "BZh") || SIG(0, "\xFD" "7zXZ\0")
        || SIG(0, "\x28\xB5\x2F\xFD") || SIG(0, "MSCF\0\0\0\0") || SIG(257, "ustar") || (SIG(0, "BNITBIN\x1A") && n > 12 && p[12] == 0);
}
#endif
