/* Compressed files, read from the vault and written back into it: makes .zip, and opens many kinds through the Black Box. */
#ifndef ZIP_H
#define ZIP_H
#include "vault.h"
enum { AR_NONE, AR_ZIP, AR_GZ, AR_TAR, AR_TGZ, AR_MORE, AR_BIN };
int archive_kind(const wchar_t *name);
int zip_make(Vault *v, const u8 (*ids)[16], int n, const wchar_t *name, Prog *pr, u8 id[16]);
int archive_extract(Vault *v, const u8 id[16], Prog *pr, int *count);   /* all of it, or nothing */

/* the parts, for the tests */
typedef int (*Put)(void *ctx, const u8 *p, size_t n);
typedef int (*Get)(void *ctx, u8 *p, size_t cap);                       /* bytes read, 0 = end, -1 = error */
typedef struct Defl Defl;
Defl *defl_new(Put put, void *ctx);
int defl_add(Defl *d, const u8 *p, size_t n);
int defl_end(Defl *d);
void defl_free(Defl *d);
typedef struct { Get get; void *gx; u8 in[65536]; size_t at, n; u64 bits; int nb, eof; } In;    /* bits left over stay here for the next reader */
int inflate(In *in, Put put, void *ctx);                                /* 1 ok, 0 damaged, -1 put said stop */
u32 crc32_add(u32 c, const void *p, size_t n);                          /* starts at 0 */
/* Looking inside without extracting everything. A file that is opened goes to an encrypted scratch file, never into the vault. */
typedef struct { wchar_t *name; u64 size, mtime, at, csize; } PeekItem;   /* name uses / for folders */
typedef struct Peek Peek;
Peek *peek_open(File *f, const wchar_t *name, Prog *pr);
int  peek_count(const Peek *a);
const PeekItem *peek_item(const Peek *a, int i);
int  peek_single(const Peek *a);                             /* 1 = a plain .gz: one file and nothing else */
File *peek_read(Peek *a, int i, Prog *pr);                   /* NULL and pr->err, or just NULL when stopped */
void peek_free(Peek *a);
Peek *peek_new(File *f);                                     /* for blackbox.c: the parts lie one after another in f */
int  peek_add(Peek *a, const wchar_t *name, const PeekItem *t);
void peek_pass(Peek *a, const char *pass);                   /* the password of a .zip */
void peek_lazy(Peek *a, const wchar_t *name, const char *pass);
#endif
