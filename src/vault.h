/* The vault: a folder of separately encrypted files, plus an encrypted list of what they are. See FORMAT.md. */
#ifndef VAULT_H
#define VAULT_H
#include "base.h"

/* ---------- encrypted files, read at any position ---------- */
typedef struct File File;             /* shared and counted: free it with file_free */
typedef struct Io Io;                 /* one reader */
File *file_ref(File *f);
void  file_free(File *f);
u64   file_size(File *f);
File *temp_new(void);                 /* scratch space on disk, encrypted with a key that is never saved */
int   file_add(File *f, const void *p, size_t n);          /* append; others may read at the same time */
void  temp_clean(void);               /* removes leftovers from a power cut */
Io   *io_open(File *f);
void  io_close(Io *io);
int   io_read(Io *io, u64 off, void *dst, size_t n);       /* all or nothing */
const char *view_open(File *f);       /* the whole file as read-only memory; damaged pieces raise an access violation */
void  view_close(const char *p);
#ifdef __linux__
int   view_try(int (*f)(void *), void *arg, int *r);       /* runs f, which reads such memory. 0 = it touched a damaged piece */
#endif

/* ---------- the vault ---------- */
typedef struct { u64 off, len; } Ext;                      /* a stretch of a single-file vault */
typedef struct { u8 id[16], key[32], sha[32]; u64 size, added, modified; wchar_t *name; int missing;                 /* name uses / for folders */
    u8 fid[16]; u64 ntime, alive; wchar_t dev[32]; u8 *hist; int nh; Ext *ext, rec; int next; } Item;                /* single-file vaults: id is this version, fid the file */
typedef struct Vault Vault;
enum { V_OK, V_NOFILE, V_DAMAGED, V_BADKEY, V_INUSE, V_IOERR, V_NOMEM, V_NEWER, V_LOCKED };
enum { CODE_OK, CODE_WRONG, CODE_USED, CODE_WAIT };

int  vault_exists(const wchar_t *dir);
int  vault_create(const wchar_t *dir, const char *password, const u8 totp[20], const u8 rec[20], Vault **out);
int  vault_open(const wchar_t *dir, const char *password, const u8 *rec, Vault **out);   /* one of the two is NULL */
void vault_close(Vault *v);
const wchar_t *vault_why(int code);
const wchar_t *vault_dir(Vault *v);
int  vault_code(Vault *v, const wchar_t *text);            /* checks an authenticator code; each works once */
int  code_check(const u8 totp[20], const wchar_t *text);
int  vault_password_ok(Vault *v, const char *password);
int  vault_rekey(Vault *v, const char *password, const u8 *totp, const u8 *rec);         /* NULL = keep */
int  vault_repaired(Vault *v);        /* 1 = the list was damaged and an older copy or the files themselves were used */

int  vault_list(Vault *v, Item **out);                     /* a copy; -1 = out of memory */
void items_free(Item *it, int n);
int  vault_item(Vault *v, const u8 id[16], Item *out);     /* free out->name */
File *vault_file(Vault *v, const u8 id[16]);
int  vault_rename(Vault *v, const u8 id[16], const wchar_t *name);
int  vault_delete(Vault *v, const u8 (*ids)[16], int n);  /* all of them, or on failure none */
int  vault_undo(Vault *v, const u8 (*ids)[16], int n);    /* takes back files that were just added, even if the list cannot be saved */
u8  *vault_seal(Vault *v, const void *p, size_t n, size_t *on);        /* for keeping something in memory while the vault is locked. free it */
u8  *vault_unseal(Vault *v, const u8 *p, size_t n, size_t *on);        /* NULL = sealed by another vault. wipe and free it */
int  vault_save(Vault *v);
void name_clean(const wchar_t *in, wchar_t *out, int cap); /* makes any name safe to export */

typedef struct Wr Wr;                 /* writes one new file into the vault */
Wr  *wr_new(Vault *v);
int  wr_add(Wr *w, const void *p, size_t n);
u64  wr_size(Wr *w);
int  wr_done(Wr *w, const wchar_t *name, u64 modified, const u8 *replace, int save, u8 id[16]);  /* checks what was written; frees w */
void wr_drop(Wr *w);
extern __thread Prog *vault_checks;    /* if set: how far this thread is in reading a big new file back. total is 0 when it is not doing that */

/* ---------- in and out ---------- */
enum { ORIG_KEPT, ORIG_GONE, ORIG_LINKED, ORIG_LOCKED, ORIG_FAILED };
typedef struct { HANDLE h; int writable, linked; u64 size; u8 id[16]; wchar_t path[1024]; } Source;
int  vault_import(Vault *v, const wchar_t *path, const wchar_t *name, Source *s, Prog *pr);     /* leaves the original locked open */
int  source_scramble(Source *s);      /* ruins, renames and deletes the original; returns ORIG_... */
void source_close(Source *s);
int  vault_export(Vault *v, const u8 id[16], const wchar_t *path, Prog *pr);
int  vault_backup(Vault *v, const wchar_t *to, Prog *pr, int *copied);    /* to: a folder for a folder vault, a file for a single-file one */

/* ---------- single-file vaults ---------- */
#define LABEL_MAX 40
int  vault_is_file(Vault *v);
const wchar_t *vault_label(Vault *v);                      /* the vault's own name */
void vault_code10(const u8 vid[16], wchar_t o[11]);        /* the 10 characters every copy of a vault shares */
/* Wrong passwords since the vault was last opened. After TRY_MAX only the recovery key works. Nothing is ever erased. */
#define TRY_MAX 7
typedef struct { char magic[8]; u32 count, zero; u64 seq, when[TRY_MAX]; u8 sha[32]; } Tries;
extern wchar_t vault_tries_dir[];                          /* where the count is kept for folder vaults, which are left as they are; empty = not counted */
void vault_tries(const wchar_t *path, Tries *t);
int  vault_tries_clear(Vault *v, Tries *was);              /* after a full unlock */
void vault_code_of(Vault *v, wchar_t o[11]);
int  vault_peek(const wchar_t *path, wchar_t label[64], wchar_t code[11]);     /* what can be known without the password */
int  vault_make(const wchar_t *path, const wchar_t *label, const u8 vid[16], const char *password, const u8 totp[20], const u8 rec[20], Vault **out);
int  vault_convert(Vault *old, const wchar_t *path, const wchar_t *label, Prog *pr, int *files, int *missing);       /* only reads the old vault */
typedef struct { int added, updated, both, renamed, delThere, delHere; } Merge;     /* delThere: deleted in the other copy but still here */
int  vault_merge(Vault *v, const wchar_t *path, int apply, int alsoDelete, Merge *m, Prog *pr);
u64  vault_slack(Vault *v);                                /* bytes that shrinking could give back */
int  vault_shrink(Vault *v, Prog *pr);
extern int vault_fail;                                    /* tests only: every write to a single-file vault fails, like a full disk */
extern u64 vault_limit;                                   /* tests only: pretend the drive cannot hold bigger files */
extern void (*vault_tap)(int op, u64 off, const void *p, size_t n);        /* tests only: sees every write (0), flush (1) and cut (2) */
#endif
