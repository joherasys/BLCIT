/* Compressed files, read from the vault and written back into it: makes .zip; opens .zip, .gz, .tar and .tar.gz. */
#ifndef ZIP_H
#define ZIP_H
#include "vault.h"
enum { AR_NONE, AR_ZIP, AR_GZ, AR_TAR, AR_TGZ };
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
#endif
