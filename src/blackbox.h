/* The Black Box: untrusted files are unlocked, unpacked and decoded by a locked-down helper process (kid.c).
   This side starts it, checks everything it sends, watches for zip bombs, and keeps what comes out in encrypted scratch files. */
#ifndef BLACKBOX_H
#define BLACKBOX_H
#include "zip.h"
#include "bbmsg.h"
typedef struct { u64 out, files, in; } BoxSoFar;
typedef struct {                                             /* how to open something */
    const char *pass;                                        /* UTF-8, or NULL */
    int deep;                                                /* 1 = also open archives found inside, until only real files are left */
    int (*ask)(void *ctx, const BoxSoFar *s); void *ctx;     /* a possible zip bomb: 1 = carry on. NULL = stop */
    u64 maxOut, maxFiles;                                    /* 0 = the usual limits */
    u32 code, skipped, unsure;                               /* what happened: B_... */
} BoxHow;
Peek *bb_open(File *f, const wchar_t *path, const wchar_t *name, BoxHow *how, Prog *pr);      /* f, or a file on this PC */
File *bb_table(File *f, const wchar_t *name, int json, Peek **many, Prog *pr);                 /* one table as CSV, or a list of them in many */
typedef struct { u32 w, h; u8 *px; } BoxPic;                 /* px: VirtualAlloc'ed, 32-bit rows from the top */
int bb_picture(File *f, BoxPic *o, Prog *pr);
const wchar_t *bb_why(u32 code);
void bb_quit(void);                                          /* when the app closes */
/* Asks this PC's virus scanner. 1 = clean, 0 = harmful, -1 = could not be checked */
int bb_scan(File *f, const wchar_t *name, Prog *pr);
#ifdef __linux__
int bb_scanner(void);                                        /* 1 = there is one. Windows always has one, Linux often does not */
extern char bb_clam[];                                       /* tests only: where to find it */
#endif
int bb_can_run(const wchar_t *name);                        /* 1 = a program, script or document with macros */
/* for zip.c */
Peek *peek_with(File *f, const wchar_t *name, BoxHow *how, Prog *pr);                            /* opens one layer of a compressed file in the vault */
int archive_unpack(Vault *v, const u8 id[16], BoxHow *how, Prog *pr, int *count);
Peek *zip_look(File *f, const wchar_t *name, BoxHow *how, Prog *pr);
File *zip_take(File *f, const wchar_t *name, const char *pass, const PeekItem *t, Prog *pr);
int bb_extract(File *f, const wchar_t *name, const wchar_t *into, BoxHow *how, Prog *pr, int (*entry)(void *, const wchar_t *, u64), int (*data)(void *, const u8 *, size_t), int (*end)(void *), void *to);
extern wchar_t bb_dir[], bb_exe[];                         /* where the helper is put; bb_exe: tests only */
#endif
