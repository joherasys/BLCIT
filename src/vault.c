#include "vault.h"
#include "crypto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define CH 65536                      /* plain bytes per sealed piece */
#define CT (CH + 16)
#define HEAD 128                      /* bytes before the first piece of a vault file */
#define READ_AHEAD 16
#define KEEP_FREE (512ull << 20)      /* never fill the disk past this */
#define NAME_CAP 600
#define PATHS 1100

static int fail(Prog *pr, const wchar_t *m) {
    if (InterlockedCompareExchange(&pr->failed, 1, 0) == 0) lstrcpynW(pr->err, m, 400);
    return 0;
}
static u64 now(void) { FILETIME f; GetSystemTimeAsFileTime(&f); return (u64)f.dwHighDateTime << 32 | f.dwLowDateTime; }
static HANDLE io_event(void) { static __thread HANDLE e; if (!e) e = CreateEventW(NULL, TRUE, FALSE, NULL); return e; }     /* one per thread; Windows frees it at exit */
static int pread_(HANDLE h, u64 off, void *dst, size_t n) {
    u8 *b = dst;
    while (n) {
        OVERLAPPED o = {0}; DWORD got = 0; o.Offset = (DWORD)off; o.OffsetHigh = (DWORD)(off >> 32); if (!(o.hEvent = io_event())) return 0;
        if (!ReadFile(h, b, n > (1u << 24) ? 1u << 24 : (DWORD)n, NULL, &o) && GetLastError() != ERROR_IO_PENDING) return 0;
        if (!GetOverlappedResult(h, &o, &got, TRUE) || !got) return 0;
        off += got; b += got; n -= got;
    }
    return 1;
}
static int pwrite_(HANDLE h, u64 off, const void *src, size_t n) {
    const u8 *b = src;
    while (n) {
        OVERLAPPED o = {0}; DWORD got = 0; o.Offset = (DWORD)off; o.OffsetHigh = (DWORD)(off >> 32); if (!(o.hEvent = io_event())) return 0;
        if (!WriteFile(h, b, n > (1u << 24) ? 1u << 24 : (DWORD)n, NULL, &o) && GetLastError() != ERROR_IO_PENDING) return 0;
        if (!GetOverlappedResult(h, &o, &got, TRUE) || !got) return 0;
        off += got; b += got; n -= got;
    }
    return 1;
}
static int disk_room(const wchar_t *dir, u64 need) {
    ULARGE_INTEGER a; return !GetDiskFreeSpaceExW(dir, &a, NULL, NULL) || a.QuadPart > KEEP_FREE + need;
}

/* ---------- one big file, and which parts of it are free (see box.h) ---------- */
typedef struct { u64 off, len, tag; int clean; } Pend;                   /* given up, but an older list may still point at it */
typedef struct { volatile LONG refs, reading; HANDLE h; CRITICAL_SECTION cs; Ext *fr; int nfr, cfr; u64 end, limit; Pend *pd; int npd, cpd; } Box;

/* ---------- encrypted files ---------- */
struct File {
    volatile LONG refs; HANDLE h; u8 key[32]; u64 base;
    Box *bx; Ext *ext; int next; u64 room; int low, reads;  /* inside a single-file vault: where its pieces are */
    SRWLOCK lk; u64 size, sealed;     /* sealed: pieces already on disk; the rest is in tail */
    u8 *tail; Gcm g; u64 check; wchar_t dir[PATHS];         /* only while writing */
};
static void box_drop(Box *b);
static int box_write(Box *b, u64 off, const void *p, size_t n);
static int box_grow(File *f, u32 bytes);
/* Where piece c is, and how many pieces follow each other from there. */
static u64 piece_at(File *f, u64 c, u64 *run) {
    if (!f->bx) { *run = ~0ull; return f->base + c * CT; }
    for (int i = 0; i < f->next; i++) { u64 n = (f->ext[i].len + CT - 1) / CT; if (c < n) { *run = n - c; return f->ext[i].off + c * CT; } c -= n; }
    *run = 0; return ~0ull;
}
struct Io { File *f; HANDLE h; Gcm g; u64 cur; u32 have; u8 *plain, *raw; SRWLOCK lk; };

static void nonce_of(u64 i, u8 n[12]) { memset(n, 0, 12); memcpy(n, &i, 8); }

File *file_ref(File *f) { InterlockedIncrement(&f->refs); return f; }
void file_free(File *f) {
    if (!f || InterlockedDecrement(&f->refs)) return;
    if (f->bx) { if (f->reads) InterlockedDecrement(&f->bx->reading); box_drop(f->bx); free(f->ext); }
    else if (f->h && f->h != INVALID_HANDLE_VALUE) CloseHandle(f->h);
    if (f->tail) { wipe(f->tail, CH); free(f->tail); }
    gcm_free(&f->g); wipe(f, sizeof *f); free(f);
}
u64 file_size(File *f) { AcquireSRWLockShared(&f->lk); u64 n = f->size; ReleaseSRWLockShared(&f->lk); return n; }

static File *file_make(HANDLE h, const u8 key[32], u64 base, int writing, const wchar_t *dir) {
    File *f = calloc(1, sizeof *f);
    if (!f) { CloseHandle(h); return NULL; }
    f->refs = 1; f->h = h; memcpy(f->key, key, 32); f->base = base; InitializeSRWLock(&f->lk);
    if (dir) lstrcpynW(f->dir, dir, PATHS);
    if (writing && (!(f->tail = malloc(CH)) || !gcm_key(&f->g, key))) { file_free(f); return NULL; }
    return f;
}
static int seal_tail(File *f, u32 n) {                                   /* only the writer calls this */
    u8 non[12], *t = malloc(CT); int ok = 0;
    if (!t) return 0;
    nonce_of(f->sealed, non);
    ok = gcm_seal(&f->g, non, NULL, 0, f->tail, n, t, t + n);
    if (ok && f->bx) { u64 run, at; ok = box_grow(f, n + 16); if (ok) { at = piece_at(f, f->sealed, &run); ok = run && box_write(f->bx, at, t, n + 16); } }
    else ok = ok && pwrite_(f->h, f->base + f->sealed * CT, t, n + 16);
    free(t); return ok;
}
int file_add(File *f, const void *p, size_t n) {
    const u8 *b = p;
    if (f->size + n >= f->check) { if (f->dir[0] && !disk_room(f->dir, n)) return 0; f->check = f->size + n + (64u << 20); }
    while (n) {
        u32 at = (u32)(f->size - f->sealed * CH), k = CH - at; if (k > n) k = (u32)n;
        if (at + k == CH) {                                              /* the tail is only replaced once its piece is on disk */
            memcpy(f->tail + at, b, k);
            if (!seal_tail(f, CH)) return 0;
            AcquireSRWLockExclusive(&f->lk); f->size += k; f->sealed++; ReleaseSRWLockExclusive(&f->lk);
        } else { AcquireSRWLockExclusive(&f->lk); memcpy(f->tail + at, b, k); f->size += k; ReleaseSRWLockExclusive(&f->lk); }
        b += k; n -= k;
    }
    return 1;
}
Io *io_open(File *f) {
    Io *o = f ? calloc(1, sizeof *o) : NULL;
    if (!o) return NULL;
    o->f = file_ref(f); o->cur = ~0ull; InitializeSRWLock(&o->lk);
    if (f->bx) o->h = f->h; else o->h = ReOpenFile(f->h, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
    o->plain = malloc(CH); o->raw = malloc(CT * READ_AHEAD);
    if (o->h == INVALID_HANDLE_VALUE || !o->plain || !o->raw || !gcm_key(&o->g, f->key)) { io_close(o); return NULL; }
    return o;
}
void io_close(Io *o) {
    if (!o) return;
    if (o->h && o->h != INVALID_HANDLE_VALUE && !o->f->bx) CloseHandle(o->h);
    if (o->plain) wipe(o->plain, CH);
    free(o->plain); free(o->raw); gcm_free(&o->g); file_free(o->f); free(o);
}
static int load_piece(Io *o, u64 c) {
    File *f = o->f; u8 non[12];
    AcquireSRWLockShared(&f->lk);
    u64 size = f->size; int tail = f->tail && c >= f->sealed; u32 n = 0;
    if (c * CH < size) n = size - c * CH < CH ? (u32)(size - c * CH) : CH;
    if (tail && n) memcpy(o->plain, f->tail, n);
    ReleaseSRWLockShared(&f->lk);
    o->cur = ~0ull; if (!n) return 0;
    if (!tail) {
        u64 run, at = piece_at(f, c, &run); nonce_of(c, non);
        if (!run || !pread_(o->h, at, o->raw, n + 16) || !gcm_open(&o->g, non, NULL, 0, o->raw, n, o->plain, o->raw + n)) return 0;
        o->cur = c;
    }
    o->have = n; return 1;                                               /* a tail may still grow, so it is not kept */
}
int io_read(Io *o, u64 off, void *dst, size_t n) {
    u8 *d = dst, non[12]; int ok = 1; File *f = o->f;
    AcquireSRWLockExclusive(&o->lk);
    while (n && ok) {
        u64 c = off / CH; u32 at = (u32)(off % CH);
        if (!at && n >= CH && c != o->cur) {                             /* whole pieces go straight to the caller */
            AcquireSRWLockShared(&f->lk); u64 full = f->tail ? f->sealed : f->size / CH; ReleaseSRWLockShared(&f->lk);
            u64 k = n / CH; if (k > READ_AHEAD) k = READ_AHEAD;
            if (c < full) {
                if (k > full - c) k = full - c;
                u64 run, from = piece_at(f, c, &run); if (k > run) k = run;
                ok = run && pread_(o->h, from, o->raw, (size_t)k * CT);
                for (u64 i = 0; ok && i < k; i++) { nonce_of(c + i, non); ok = gcm_open(&o->g, non, NULL, 0, o->raw + i * CT, CH, d + i * CH, o->raw + i * CT + CH); }
                off += k * CH; d += k * CH; n -= (size_t)k * CH; continue;
            }
        }
        if (c != o->cur && !(ok = load_piece(o, c))) break;
        if (at >= o->have) { ok = 0; break; }
        u32 k = o->have - at; if (k > n) k = (u32)n;
        memcpy(d, o->plain + at, k); off += k; d += k; n -= k;
    }
    ReleaseSRWLockExclusive(&o->lk);
    return ok;
}

/* ---------- scratch files: Windows deletes them when closed, even after a crash ---------- */
static int temp_dir(wchar_t *d) {
    DWORD n = GetTempPathW(MAX_PATH, d);
    if (!n || n > MAX_PATH - 60) return 0;
    lstrcatW(d, L"BLCIT2\\"); CreateDirectoryW(d, NULL); return 1;
}
File *temp_new(void) {
    wchar_t d[MAX_PATH], p[MAX_PATH * 2]; u8 key[32], r[8]; u64 id;
    if (!temp_dir(d) || !rnd(key, 32) || !rnd(r, 8)) return NULL;
    memcpy(&id, r, 8); swprintf(p, MAX_PATH * 2, L"%ls%016llx.tmp", d, id);
    HANDLE h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    File *f = h == INVALID_HANDLE_VALUE ? NULL : file_make(h, key, 0, 1, d);
    wipe(key, 32); return f;
}
void temp_clean(void) {
    wchar_t d[MAX_PATH], p[MAX_PATH * 2]; WIN32_FIND_DATAW f;
    if (!temp_dir(d)) return;
    swprintf(p, MAX_PATH * 2, L"%ls*.tmp", d);
    HANDLE h = FindFirstFileW(p, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        swprintf(p, MAX_PATH * 2, L"%ls%ls", d, f.cFileName);
        HANDLE t = CreateFileW(p, DELETE, 0, NULL, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, NULL);
        if (t != INVALID_HANDLE_VALUE) CloseHandle(t);
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

/* ---------- names ---------- */
void name_clean(const wchar_t *in, wchar_t *out, int cap) {
    static const wchar_t *res[] = { L"CON", L"PRN", L"AUX", L"NUL", L"COM", L"LPT" }; int n = 0;
    while (*in) {
        while (*in == '/' || *in == '\\') in++;
        const wchar_t *e = in; while (*e && *e != '/' && *e != '\\') e++;
        const wchar_t *a = in, *z = e; in = e;
        while (a < z && *a == ' ') a++;
        while (z > a && (z[-1] == ' ' || z[-1] == '.')) z--;             /* also removes . and .. */
        if (a == z) continue;
        if (z - a == 2 && a[1] == ':') continue;                         /* a drive letter */
        if (z - a > 200) {                                               /* keep the extension */
            const wchar_t *dot = z; while (dot > a && *dot != '.') dot--;
            if (dot > a && z - dot < 20) { if (n + 220 >= cap) break; if (n) out[n++] = '/'; for (int i = 0; i < 180; i++) out[n++] = a[i] < 32 || wcschr(L"<>:\"|?*", a[i]) ? '_' : a[i]; for (; dot < z; dot++) out[n++] = *dot < 32 || wcschr(L"<>:\"|?*", *dot) ? '_' : *dot; continue; }
            z = a + 200;
        }
        if (n + (z - a) + 3 >= cap) break;
        if (n) out[n++] = '/';
        for (int i = 0; i < 6; i++) {
            size_t l = i < 4 ? 3 : 4;                                    /* names Windows reserves, such as NUL or COM1 */
            if ((size_t)(z - a) >= l && !_wcsnicmp(a, res[i], 3) && (i < 4 || (a[3] >= '0' && a[3] <= '9')) && (a + l == z || a[l] == '.' || a[l] == ' ')) { out[n++] = '_'; break; }
        }
        for (; a < z; a++) out[n++] = *a < 32 || wcschr(L"<>:\"|?*", *a) ? '_' : *a;
    }
    out[n] = 0;
    if (!n) lstrcpynW(out, L"Untitled", cap);
}

/* ---------- the vault ---------- */
#pragma pack(push, 1)
typedef struct {
    char magic[8]; u32 version, logN, r, p; u8 vid[16];
    u8 salt[32], pwNonce[12], pwWrap[48];
    u8 recSalt[32], recNonce[12], recWrap[48];
    u8 otpNonce[12], otpWrap[36];
} VHead;
#pragma pack(pop)
#define VMAGIC "BLCITVLT"
#define OMAGIC "BLCITOBJ"
#define IMAGIC "BLCITIDX"
#define VBOUND 40                     /* header bytes tied to every wrapped key */

typedef struct { u8 fid[16], id[16]; u64 when; u8 *hist; int nh; } Tomb;    /* a file that was deleted */
struct Vault {
    wchar_t dir[PATHS]; HANDLE lock; CRITICAL_SECTION cs; VHead head;
    u8 mk[32], otp[20], kIndex[32], kObj[32];
    Item *it; int n, cap; int repaired; u64 seq;
    Box *bx; int ro; wchar_t room[PATHS], label[64]; u64 hseq; Ext list; Tomb *tb; int nt, ct;           /* single-file vaults only */
};
static u64 lastStep; static u8 lastFor[32]; static int wrong; static u64 waitUntil;             /* outlive a lock, so a code cannot be used twice */

static void vpath(const Vault *v, const wchar_t *name, wchar_t *o) { swprintf(o, PATHS, L"%ls\\%ls", v->dir, name); }
static void opath(const wchar_t *dir, const u8 id[16], wchar_t *o) {
    int n = swprintf(o, PATHS, L"%ls\\files\\", dir);
    for (int i = 0; i < 16; i++) n += swprintf(o + n, PATHS - n, L"%02x", id[i]);
    lstrcpynW(o + n, L".blc", PATHS - n);
}
const wchar_t *vault_dir(Vault *v) { return v->dir; }
const wchar_t *vault_why(int c) {
    switch (c) {
    case V_NOFILE: return L"There is no vault in that folder.";
    case V_DAMAGED: return L"The vault's key file is damaged. Restore it from your backup folder.";
    case V_BADKEY: return L"That password is not right.";
    case V_INUSE: return L"This vault is already open in another BLCIT window.";
    case V_IOERR: return L"The vault folder could not be read or written.";
    case V_NEWER: return L"This vault was made by a newer version of BLCIT.";
    case V_LOCKED: return L"The password no longer opens this vault, because it was wrong 7 times. Your files are safe. Use your recovery key: choose \"I lost my password or phone\".";
    case V_NOMEM: return L"There is not enough free memory. Close some programs, then try again.";
    }
    return L"";
}
static u8 *read_all(const wchar_t *path, size_t *n) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL); LARGE_INTEGER s; u8 *b = NULL;
    if (h == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(h, &s) && s.QuadPart < (1ll << 30) && (b = malloc((size_t)s.QuadPart + 1))) {
        *n = (size_t)s.QuadPart; if (!pread_(h, 0, b, *n)) { free(b); b = NULL; }
    }
    CloseHandle(h); return b;
}
/* Replaces a file in one step, so a power cut leaves either the old one or the new one. */
static int write_all(const wchar_t *path, const void *p, size_t n, const wchar_t *keepOld) {
    wchar_t t[PATHS + 8]; swprintf(t, PATHS + 8, L"%ls.new", path);
    HANDLE h = CreateFileW(t, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int ok = pwrite_(h, 0, p, n) && FlushFileBuffers(h); CloseHandle(h);
    if (ok && keepOld) CopyFileW(path, keepOld, FALSE);
    ok = ok && MoveFileExW(t, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(t);
    return ok;
}
static int box_is(const wchar_t *path) {                                 /* a single-file vault, or one that is open right now */
    DWORD a = GetFileAttributesW(path), got = 0; char m[8] = {0}; if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { size_t n = wcslen(path); return GetLastError() == ERROR_SHARING_VIOLATION && n > 6 && !lstrcmpiW(path + n - 6, L".blcit"); }
    ReadFile(h, m, 8, &got, NULL); CloseHandle(h); return got == 8 && !memcmp(m, "BLCITBOX", 8);
}
int vault_exists(const wchar_t *dir) {
    if (box_is(dir)) return 1;
    wchar_t p[PATHS]; swprintf(p, PATHS, L"%ls\\vault.key", dir);
    if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) return 1;
    swprintf(p, PATHS, L"%ls\\vault2.key", dir); return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}
static int head_ok(const u8 *b, size_t n) { return b && n == sizeof(VHead) && !memcmp(b, VMAGIC, 8); }
static int head_load(const wchar_t *dir, VHead *h, int second) {
    wchar_t p[PATHS]; size_t n = 0; swprintf(p, PATHS, L"%ls\\%ls", dir, second ? L"vault2.key" : L"vault.key");
    u8 *b = read_all(p, &n); int ok = head_ok(b, n); if (ok) memcpy(h, b, sizeof *h);
    free(b); return ok;
}
static int box_head_save(Vault *v);
static int box_commit(Vault *v);
static int head_save(Vault *v) {                                         /* two copies: losing this file would lose everything */
    if (v->bx) return box_head_save(v);
    wchar_t p[PATHS]; vpath(v, L"vault.key", p); int ok = write_all(p, &v->head, sizeof v->head, NULL);
    vpath(v, L"vault2.key", p); return ok && write_all(p, &v->head, sizeof v->head, NULL);
}
static int wrap(const u8 kek[32], u8 nonce[12], const VHead *h, const u8 *in, size_t n, u8 *out) {
    Gcm g; int ok = rnd(nonce, 12) && gcm_key(&g, kek); if (!ok) return 0;
    ok = gcm_seal(&g, nonce, h, VBOUND, in, n, out, out + n); gcm_free(&g); return ok;
}
static int unwrap(const u8 kek[32], const u8 nonce[12], const VHead *h, const u8 *in, size_t n, u8 *out) {
    Gcm g; if (!gcm_key(&g, kek)) return 0;
    int ok = gcm_open(&g, nonce, h, VBOUND, in, n, out, in + n); gcm_free(&g); return ok;
}
static int sub_key(const u8 mk[32], const char *label, u8 out[32]) { return hmac256(mk, 32, label, strlen(label), out); }
static int derive(Vault *v) { return sub_key(v->mk, "BLCIT index", v->kIndex) && sub_key(v->mk, "BLCIT files", v->kObj); }

static int set_password(Vault *v, const char *pw) {
    u8 k[32]; int ok = rnd(v->head.salt, 32) && scrypt(pw, strlen(pw), v->head.salt, 32, v->head.logN, v->head.r, v->head.p, k, 32)
        && wrap(k, v->head.pwNonce, &v->head, v->mk, 32, v->head.pwWrap);
    wipe(k, 32); return ok;
}
static int set_recovery(Vault *v, const u8 rec[20]) {                    /* 160 random bits need no slow hashing */
    u8 k[32]; int ok = rnd(v->head.recSalt, 32) && hmac256(v->head.recSalt, 32, rec, 20, k) && wrap(k, v->head.recNonce, &v->head, v->mk, 32, v->head.recWrap);
    wipe(k, 32); return ok;
}
static int set_otp(Vault *v, const u8 otp[20]) {
    u8 k[32]; int ok = sub_key(v->mk, "BLCIT codes", k) && wrap(k, v->head.otpNonce, &v->head, otp, 20, v->head.otpWrap);
    wipe(k, 32); if (ok) memcpy(v->otp, otp, 20);
    return ok;
}
static int unlock_mk(const VHead *h, const char *pw, const u8 *rec, u8 mk[32]) {   /* V_... */
    u8 k[32]; int ok;
    if (h->logN < 10 || h->logN > 20 || !h->r || h->r > 32 || !h->p || h->p > 4) return V_DAMAGED;
    if (pw) { if (!scrypt(pw, strlen(pw), h->salt, 32, h->logN, h->r, h->p, k, 32)) return V_NOMEM; ok = unwrap(k, h->pwNonce, h, h->pwWrap, 32, mk); }
    else ok = hmac256(h->recSalt, 32, rec, 20, k) && unwrap(k, h->recNonce, h, h->recWrap, 32, mk);
    wipe(k, 32); return ok ? V_OK : V_BADKEY;
}
int vault_password_ok(Vault *v, const char *pw) { u8 k[32]; int r = unlock_mk(&v->head, pw, NULL, k); wipe(k, 32); return r == V_OK; }
int vault_rekey(Vault *v, const char *pw, const u8 *otp, const u8 *rec) {
    VHead old = v->head; u8 o[20]; memcpy(o, v->otp, 20);
    EnterCriticalSection(&v->cs);
    int ok = (!pw || set_password(v, pw)) && (!otp || set_otp(v, otp)) && (!rec || set_recovery(v, rec)) && head_save(v);
    if (!ok) { v->head = old; memcpy(v->otp, o, 20); head_save(v); }
    LeaveCriticalSection(&v->cs); wipe(o, 20); return ok;
}
int vault_repaired(Vault *v) { return v->repaired; }

/* ---------- codes ---------- */
int code_check(const u8 otp[20], const wchar_t *text) {
    u32 c = 0; int d = 0; u64 s = totp_step(), t = GetTickCount64();
    if (t < waitUntil) return CODE_WAIT;
    for (; *text; text++) { if (*text >= '0' && *text <= '9') { c = c * 10 + *text - '0'; d++; } else if (*text != ' ') d = 99; if (d > 6) break; }
    if (d == 6) for (int i = -1; i <= 1; i++) if (totp_at(otp, 20, s + i) == c) {
        u8 who[32]; hmac256("BLCIT used code", 15, otp, 20, who);         /* a new QR code starts with a clean slate */
        if (s + i <= lastStep && !memcmp(who, lastFor, 32)) return CODE_USED;
        memcpy(lastFor, who, 32); lastStep = s + i; wrong = 0; return CODE_OK;
    }
    if (++wrong >= 5) { wrong = 0; waitUntil = t + 30000; }
    return CODE_WRONG;
}
int vault_code(Vault *v, const wchar_t *text) { return code_check(v->otp, text); }

/* ---------- the list ---------- */
typedef struct { u8 *b; size_t n, cap; int bad; } Bytes;
static void badd(Bytes *o, const void *p, size_t n) {
    if (o->bad) return;
    if (o->n + n > o->cap) { size_t c = (o->n + n) * 2 + 256; u8 *b = malloc(c); if (!b) { o->bad = 1; return; } if (o->b) { memcpy(b, o->b, o->n); wipe(o->b, o->n); free(o->b); } o->b = b; o->cap = c; }
    memcpy(o->b + o->n, p, n); o->n += n;
}
static void bfree(Bytes *o) { if (o->b) { wipe(o->b, o->n); free(o->b); } memset(o, 0, sizeof *o); }
typedef struct { const u8 *p, *e; int bad; } Take;
static void take(Take *t, void *d, size_t n) { if (t->bad || (size_t)(t->e - t->p) < n) { t->bad = 1; memset(d, 0, n); return; } memcpy(d, t->p, n); t->p += n; }

static int find(const Vault *v, const u8 id[16]) { for (int i = 0; i < v->n; i++) if (!memcmp(v->it[i].id, id, 16)) return i; return -1; }
static int find_name(const Vault *v, const wchar_t *n) { for (int i = 0; i < v->n; i++) if (!lstrcmpiW(v->it[i].name, n)) return i; return -1; }
static int add_item(Vault *v, const Item *x) {
    if (v->n == v->cap) { int c = v->cap * 2 + 64; Item *z = realloc(v->it, c * sizeof *z); if (!z) return 0; v->it = z; v->cap = c; }
    v->it[v->n] = *x; if (!(v->it[v->n].name = _wcsdup(x->name))) return 0;
    v->n++; return 1;
}
static void drop_item(Vault *v, int i) { free(v->it[i].name); free(v->it[i].ext); free(v->it[i].hist); wipe(&v->it[i], sizeof v->it[i]); v->it[i] = v->it[--v->n]; }
/* "a.txt" becomes "a (2).txt" if the name is taken by another file */
static void unique_name(Vault *v, const wchar_t *in, const u8 *self, wchar_t *o) {
    wchar_t c[NAME_CAP]; name_clean(in, c, NAME_CAP - 16); lstrcpynW(o, c, NAME_CAP);
    for (int k = 2;; k++) {
        int i = find_name(v, o); if (i < 0 || (self && !memcmp(v->it[i].id, self, 16))) return;
        const wchar_t *s = wcsrchr(c, '/'), *d = wcsrchr(c, '.'); if (d && d <= (s ? s + 1 : c)) d = NULL;
        int l = d ? (int)(d - c) : lstrlenW(c); swprintf(o, NAME_CAP, L"%.*ls (%d)%ls", l, c, k, d ? d : L"");
    }
}
static int index_save(Vault *v) {                                        /* caller holds the lock */
    if (v->bx) return box_commit(v);
    Bytes b = {0}; u32 ver = 1, cnt = v->n; Gcm g = {0}; int ok = 0;
    v->seq++;
    badd(&b, &ver, 4); badd(&b, &cnt, 4); badd(&b, &v->seq, 8);
    for (int i = 0; i < v->n; i++) {
        Item *x = &v->it[i]; u32 l = lstrlenW(x->name);
        badd(&b, x->id, 16); badd(&b, x->key, 32); badd(&b, x->sha, 32); badd(&b, &x->size, 8); badd(&b, &x->added, 8); badd(&b, &x->modified, 8);
        badd(&b, &l, 4); badd(&b, x->name, l * 2);
    }
    u8 *o = b.bad ? NULL : malloc(b.n + 36); wchar_t p[PATHS], q[PATHS];
    if (o) {
        memcpy(o, IMAGIC, 8);
        if (rnd(o + 8, 12) && gcm_key(&g, v->kIndex) && gcm_seal(&g, o + 8, v->head.vid, 16, b.b, b.n, o + 20, o + 20 + b.n)) {
            vpath(v, L"index.blc", p); vpath(v, L"index.old", q); ok = write_all(p, o, b.n + 36, q);
        }
        gcm_free(&g); free(o);
    }
    bfree(&b); return ok;
}
static int index_load(Vault *v, const wchar_t *name) {
    wchar_t p[PATHS], nm[NAME_CAP]; size_t n = 0; Gcm g = {0}; int ok = 0; vpath(v, name, p);
    u8 *b = read_all(p, &n), *d = n >= 52 ? malloc(n) : NULL;
    if (b && d && !memcmp(b, IMAGIC, 8) && gcm_key(&g, v->kIndex) && gcm_open(&g, b + 8, v->head.vid, 16, b + 20, n - 36, d, b + n - 16)) {
        Take t = { d, d + n - 36, 0 }; u32 ver, cnt; take(&t, &ver, 4); take(&t, &cnt, 4); take(&t, &v->seq, 8); ok = ver == 1;
        for (u32 i = 0; ok && i < cnt; i++) {
            Item x = {0}; u32 l;
            take(&t, x.id, 16); take(&t, x.key, 32); take(&t, x.sha, 32); take(&t, &x.size, 8); take(&t, &x.added, 8); take(&t, &x.modified, 8); take(&t, &l, 4);
            if (l >= NAME_CAP) t.bad = 1; else { take(&t, nm, l * 2); nm[l] = 0; }
            x.name = nm; ok = !t.bad && add_item(v, &x);
        }
        if (!ok) while (v->n) drop_item(v, v->n - 1);
    }
    gcm_free(&g); if (d) wipe(d, n);
    free(d); free(b); return ok;
}

/* ---------- one stored file: header, pieces, then its own name and size so the list can be rebuilt ---------- */
static u64 body_end(u64 size) { return HEAD + size + (size + CH - 1) / CH * 16; }
static int obj_head(Vault *v, const u8 id[16], const u8 key[32], u8 b[HEAD]) {
    Gcm g; memset(b, 0, HEAD); memcpy(b, OMAGIC, 8); memcpy(b + 8, id, 16);
    if (!rnd(b + 24, 12) || !gcm_key(&g, v->kObj)) return 0;
    int ok = gcm_seal(&g, b + 24, b, 24, key, 32, b + 36, b + 68); gcm_free(&g); return ok;
}
static int obj_foot(const Item *x, const u8 rep[16], HANDLE h) {     /* rep: the version this one replaced, or zeros */
    Bytes b = {0}; u8 non[12], tag[16]; Gcm g; u32 l = lstrlenW(x->name); int ok = 0; nonce_of(~0ull, non);
    badd(&b, &x->size, 8); badd(&b, &x->added, 8); badd(&b, &x->modified, 8); badd(&b, x->sha, 32); badd(&b, rep, 16); badd(&b, &l, 4); badd(&b, x->name, l * 2);
    if (!b.bad && gcm_key(&g, x->key)) {
        u32 n = (u32)b.n; ok = gcm_seal(&g, non, x->id, 16, b.b, b.n, b.b, tag); gcm_free(&g);
        badd(&b, tag, 16); badd(&b, &n, 4); badd(&b, OMAGIC, 8);
        ok = ok && !b.bad && pwrite_(h, body_end(x->size), b.b, b.n);
    }
    bfree(&b); return ok;
}
/* Reads everything the list would know from the stored file itself. */
static int obj_adopt(Vault *v, const wchar_t *path, Item *x, u8 rep[16], wchar_t *nm) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL); LARGE_INTEGER s; u8 b[HEAD], t[12], non[12]; Gcm g; int ok = 0; u32 n, l;
    if (h == INVALID_HANDLE_VALUE) return 0;
    memset(x, 0, sizeof *x);
    if (GetFileSizeEx(h, &s) && s.QuadPart >= HEAD + 28 && pread_(h, 0, b, HEAD) && !memcmp(b, OMAGIC, 8) && gcm_key(&g, v->kObj)) {
        memcpy(x->id, b + 8, 16); ok = gcm_open(&g, b + 24, b, 24, b + 36, 32, x->key, b + 68); gcm_free(&g);
        ok = ok && pread_(h, s.QuadPart - 12, t, 12) && !memcmp(t + 4, OMAGIC, 8);
        if (ok) { memcpy(&n, t, 4); ok = n >= 76 && n < 4096 && s.QuadPart >= HEAD + 28 + (LONGLONG)n; }
        u8 m[4096 + 16];
        if (ok && (ok = pread_(h, s.QuadPart - 28 - n, m, n + 16) && gcm_key(&g, x->key))) {
            nonce_of(~0ull, non); ok = gcm_open(&g, non, x->id, 16, m, n, m, m + n); gcm_free(&g);
            Take k = { m, m + n, 0 }; take(&k, &x->size, 8); take(&k, &x->added, 8); take(&k, &x->modified, 8); take(&k, x->sha, 32); take(&k, rep, 16); take(&k, &l, 4);
            if (!ok || k.bad || l >= NAME_CAP) ok = 0; else { take(&k, nm, l * 2); nm[l] = 0; x->name = nm; ok = !k.bad && (u64)s.QuadPart == body_end(x->size) + 28 + n; }
            wipe(m, sizeof m);
        }
    }
    CloseHandle(h); return ok;
}
static int hex16(const wchar_t *s, u8 id[16]) {
    for (int i = 0; i < 32; i++) { wchar_t c = s[i]; int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; if (d < 0) return 0; id[i / 2] = (u8)(i & 1 ? id[i / 2] | d : d << 4); }
    return !lstrcmpW(s + 32, L".blc");
}
typedef struct { u8 id[16]; u64 size; int used; } Seen;
static int by_id(const void *a, const void *b) { return memcmp(a, b, 16); }
static int dir_scan(const wchar_t *dir, Seen **out, int clean) {         /* stored files in a vault or backup folder; -1 = cannot read it */
    wchar_t p[PATHS]; WIN32_FIND_DATAW f; int n = 0, cap = 0; Seen *s = NULL; *out = NULL;
    swprintf(p, PATHS, L"%ls\\files\\*", dir); HANDLE h = FindFirstFileW(p, &f);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    do {
        size_t l = wcslen(f.cFileName); u8 id[16];
        if (clean && l > 4 && !lstrcmpiW(f.cFileName + l - 4, L".new")) { swprintf(p, PATHS, L"%ls\\files\\%ls", dir, f.cFileName); DeleteFileW(p); continue; }
        if (l != 36 || !hex16(f.cFileName, id)) continue;
        if (n == cap) { cap = cap * 2 + 256; Seen *z = realloc(s, cap * sizeof *z); if (!z) { free(s); FindClose(h); return -1; } s = z; }
        memcpy(s[n].id, id, 16); s[n].size = (u64)f.nFileSizeHigh << 32 | f.nFileSizeLow; s[n++].used = 0;
    } while (FindNextFileW(h, &f));
    FindClose(h); qsort(s, n, sizeof *s, by_id); *out = s; return n;
}
static void reconcile(Vault *v) {                                        /* the list and the folder can differ after a crash */
    Seen *s; int n = dir_scan(v->dir, &s, 1), changed = 0; wchar_t p[PATHS], nm[NAME_CAP], u[NAME_CAP];
    if (n < 0) { for (int i = 0; i < v->n; i++) v->it[i].missing = 1; return; }
    for (int i = 0; i < v->n; i++) { Seen *z = n ? bsearch(v->it[i].id, s, n, sizeof *s, by_id) : NULL; if (z) z->used = 1; else v->it[i].missing = 1; }
    for (int i = 0; i < n; i++) if (!s[i].used) {
        Item x; u8 rep[16]; opath(v->dir, s[i].id, p);
        if (obj_adopt(v, p, &x, rep, nm) && !memcmp(x.id, s[i].id, 16)) {
            int old = find(v, rep);                                      /* an edit that never reached the list */
            if (old >= 0) { lstrcpynW(nm, v->it[old].name, NAME_CAP); drop_item(v, old); opath(v->dir, rep, p); DeleteFileW(p); }
            unique_name(v, nm, NULL, u); x.name = u; changed |= add_item(v, &x);
        }
        wipe(&x, sizeof x);
    }
    free(s); if (changed) index_save(v);
}
static Vault *vault_new(const wchar_t *dir, int *why) {
    Vault *v = calloc(1, sizeof *v); wchar_t p[PATHS];
    if (!v) { *why = V_NOMEM; return NULL; }
    InitializeCriticalSection(&v->cs); lstrcpynW(v->dir, dir, 700); VirtualLock(v, sizeof *v);
    vpath(v, L"in-use.lock", p);
    v->lock = CreateFileW(p, GENERIC_WRITE | DELETE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (v->lock == INVALID_HANDLE_VALUE) { *why = GetLastError() == ERROR_SHARING_VIOLATION ? V_INUSE : V_IOERR; v->lock = NULL; vault_close(v); return NULL; }
    return v;
}
void vault_close(Vault *v) {
    if (!v) return;
    while (v->n) drop_item(v, v->n - 1);
    for (int i = 0; i < v->nt; i++) free(v->tb[i].hist);
    free(v->tb); if (v->bx) box_drop(v->bx);
    free(v->it); if (v->lock) CloseHandle(v->lock);
    DeleteCriticalSection(&v->cs); wipe(v, sizeof *v); VirtualUnlock(v, sizeof *v); free(v);
}
static int make_dirs(const wchar_t *dir) {                               /* creates every missing folder in the path */
    wchar_t p[PATHS]; lstrcpynW(p, dir, PATHS);
    for (wchar_t *s = p + 3; (s = wcschr(s, '\\')); s++) { *s = 0; CreateDirectoryW(p, NULL); *s = '\\'; }
    CreateDirectoryW(p, NULL); DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
int vault_create(const wchar_t *dir, const char *pw, const u8 otp[20], const u8 rec[20], Vault **out) {
    int why = V_IOERR; wchar_t p[PATHS]; *out = NULL;
    if (lstrlenW(dir) >= 700 || lstrlenW(dir) < 3 || vault_exists(dir)) return V_IOERR;
    swprintf(p, PATHS, L"%ls\\files", dir); if (!make_dirs(p)) return V_IOERR;
    Vault *v = vault_new(dir, &why); if (!v) return why;
    memcpy(v->head.magic, VMAGIC, 8); v->head.version = 1; v->head.logN = 17; v->head.r = 8; v->head.p = 1;
    int ok = rnd(v->head.vid, 16) && rnd(v->mk, 32) && derive(v) && set_password(v, pw) && set_otp(v, otp) && set_recovery(v, rec);
    if (!ok) why = V_NOMEM;
    if (!ok || !index_save(v) || !head_save(v)) { vault_close(v); return ok ? V_IOERR : why; }
    *out = v; return V_OK;
}
static int box_open(const wchar_t *path, const char *pw, const u8 *rec, const Vault *like, int ro, Vault **out);
wchar_t vault_tries_dir[PATHS];
static int tries_sum(const Tries *t, u8 o[32]) { Sha s; return sha_begin(&s) && sha_add(&s, t, offsetof(Tries, sha)) && sha_end(&s, o); }
static int tries_ok(const Tries *t) { u8 s[32]; return !memcmp(t->magic, "BLCITTRY", 8) && t->count <= TRY_MAX && tries_sum(t, s) && !memcmp(s, t->sha, 32); }
static int tries_file(const u8 vid[16], wchar_t *o) { wchar_t c[11]; vault_code10(vid, c); swprintf(o, PATHS, L"%ls\\tries-%ls.dat", vault_tries_dir, c); return vault_tries_dir[0] != 0; }
static void tries_folder(const u8 vid[16], Tries *t) {
    wchar_t p[PATHS]; size_t n; memset(t, 0, sizeof *t); u8 *b = tries_file(vid, p) ? read_all(p, &n) : NULL;
    if (b && n == sizeof *t && tries_ok((Tries *)b)) *t = *(Tries *)b;
    free(b);
}
static int tries_seal(Tries *t) { memcpy(t->magic, "BLCITTRY", 8); t->seq++; return tries_sum(t, t->sha); }
static int tries_folder_put(const u8 vid[16], Tries *t) { wchar_t p[PATHS]; return !tries_file(vid, p) || (tries_seal(t) && write_all(p, t, sizeof *t, NULL)); }
int vault_open(const wchar_t *dir, const char *pw, const u8 *rec, Vault **out) {
    if (box_is(dir)) return box_open(dir, pw, rec, NULL, 0, out);
    int why = V_IOERR, r = V_DAMAGED; VHead h; u8 mk[32], k[32]; *out = NULL;
    if (!vault_exists(dir)) return V_NOFILE;
    int got = 0; Tries tr; memset(&tr, 0, sizeof tr);
    for (int i = 0; i < 2 && r != V_OK; i++) {
        VHead z; if (!head_load(dir, &z, i)) continue;
        if (z.version != 1) return V_NEWER;
        if (got && !memcmp(&z, &h, sizeof z)) continue;                  /* same content: no point trying again */
        h = z; got = 1; tries_folder(h.vid, &tr); if (pw && tr.count >= TRY_MAX) return V_LOCKED;
        r = unlock_mk(&h, pw, rec, mk);
    }
    if (pw && r == V_BADKEY) { tr.when[tr.count++] = now(); if (!tries_folder_put(h.vid, &tr)) return V_IOERR; }
    if (r != V_OK) return r;
    Vault *v = vault_new(dir, &why); if (!v) { wipe(mk, 32); return why; }
    v->head = h; memcpy(v->mk, mk, 32); wipe(mk, 32);
    if (!derive(v) || !sub_key(v->mk, "BLCIT codes", k) || !unwrap(k, h.otpNonce, &h, h.otpWrap, 20, v->otp)) { vault_close(v); return V_DAMAGED; }
    wipe(k, 32); head_save(v);                                           /* repairs whichever copy was bad */
    if (!index_load(v, L"index.blc")) { v->repaired = 1; index_load(v, L"index.old"); }
    reconcile(v); if (v->repaired) index_save(v);
    *out = v; return V_OK;
}
int vault_save(Vault *v) { EnterCriticalSection(&v->cs); int ok = index_save(v); LeaveCriticalSection(&v->cs); return ok; }
void items_free(Item *it, int n) { for (int i = 0; i < n; i++) free(it[i].name); if (it) wipe(it, n * sizeof *it); free(it); }
int vault_list(Vault *v, Item **out) {
    EnterCriticalSection(&v->cs); int n = v->n; Item *a = calloc(n + 1, sizeof *a);
    for (int i = 0; a && i < n; i++) { a[i] = v->it[i]; wipe(a[i].key, 32); a[i].ext = NULL; a[i].hist = NULL; if (!(a[i].name = _wcsdup(v->it[i].name))) { items_free(a, i); a = NULL; } }
    LeaveCriticalSection(&v->cs); *out = a; return a ? n : -1;
}
int vault_item(Vault *v, const u8 id[16], Item *out) {
    EnterCriticalSection(&v->cs); int i = find(v, id);
    if (i >= 0) { *out = v->it[i]; wipe(out->key, 32); out->ext = NULL; out->hist = NULL; if (!(out->name = _wcsdup(v->it[i].name))) i = -1; }
    LeaveCriticalSection(&v->cs); return i >= 0;
}
static File *box_file(Vault *v, const Item *x);
File *vault_file(Vault *v, const u8 id[16]) {
    if (v->bx) { EnterCriticalSection(&v->cs); int k = find(v, id); File *b = k < 0 ? NULL : box_file(v, &v->it[k]); LeaveCriticalSection(&v->cs); return b; }
    wchar_t p[PATHS]; File *f = NULL; u8 key[32]; u64 size = 0;
    EnterCriticalSection(&v->cs); int i = find(v, id); if (i >= 0) { memcpy(key, v->it[i].key, 32); size = v->it[i].size; } LeaveCriticalSection(&v->cs);
    if (i < 0) return NULL;
    opath(v->dir, id, p); HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE && (f = file_make(h, key, HEAD, 0, NULL))) f->size = size;
    wipe(key, 32); return f;
}
int vault_rename(Vault *v, const u8 id[16], const wchar_t *name) {
    wchar_t u[NAME_CAP]; int ok = 0;
    EnterCriticalSection(&v->cs); int i = find(v, id);
    if (i >= 0) { unique_name(v, name, id, u); wchar_t *c = _wcsdup(u), *old = v->it[i].name; if (c) { v->it[i].name = c; v->it[i].ntime = now(); if (!(ok = index_save(v))) { v->it[i].name = old; free(c); } else free(old); } }
    LeaveCriticalSection(&v->cs); return ok;
}
static int box_delete(Vault *v, const u8 (*ids)[16], int n, int force);
static void item_free(Item *x) { free(x->name); free(x->ext); free(x->hist); wipe(x, sizeof *x); }
static int delete_(Vault *v, const u8 (*ids)[16], int n, int force) {    /* force: they go from the list in memory even if it cannot be saved */
    if (v->bx) return box_delete(v, ids, n, force);
    wchar_t p[PATHS]; Item *was = calloc((size_t)n + 1, sizeof *was); int nw = 0; if (!was) return 0;
    EnterCriticalSection(&v->cs);
    for (int k = 0; k < n; k++) { int i = find(v, ids[k]); if (i >= 0) { was[nw++] = v->it[i]; v->it[i] = v->it[--v->n]; } }
    int ok = index_save(v);                                              /* the list first: a crash can only bring a file back */
    for (int k = 0; k < nw; k++) { if (ok || force) item_free(&was[k]); else v->it[v->n++] = was[k]; }     /* not saved: they are still in the vault */
    wipe(was, (size_t)nw * sizeof *was); free(was);
    for (int k = 0; ok && k < n; k++) { opath(v->dir, ids[k], p); DeleteFileW(p); }
    LeaveCriticalSection(&v->cs); return ok;
}
int vault_delete(Vault *v, const u8 (*ids)[16], int n) { return delete_(v, ids, n, 0); }
int vault_undo(Vault *v, const u8 (*ids)[16], int n) { return delete_(v, ids, n, 1); }

/* ---------- writing ---------- */
struct Wr { Vault *v; File *f; Sha s; Item x; u8 rep[16]; int bad; wchar_t tmp[PATHS + 8]; };
static Wr *box_wr(Vault *v);
static void box_undo(File *f);
Wr *wr_new(Vault *v) {
    if (v->bx) return box_wr(v);
    Wr *w = calloc(1, sizeof *w); wchar_t p[PATHS]; u8 b[HEAD];
    if (!w) return NULL;
    w->v = v; if (!rnd(w->x.id, 16) || !rnd(w->x.key, 32) || !sha_begin(&w->s)) { free(w); return NULL; }
    opath(v->dir, w->x.id, p); swprintf(w->tmp, PATHS + 8, L"%ls.new", p);
    HANDLE h = CreateFileW(w->tmp, GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_NEW, FILE_ATTRIBUTE_NOT_CONTENT_INDEXED, NULL);
    if (h == INVALID_HANDLE_VALUE) { w->tmp[0] = 0; wr_drop(w); return NULL; }
    if (!(w->f = file_make(h, w->x.key, HEAD, 1, v->dir)) || !obj_head(v, w->x.id, w->x.key, b) || !pwrite_(h, 0, b, HEAD)) { wr_drop(w); return NULL; }
    return w;
}
int wr_add(Wr *w, const void *p, size_t n) { if (!w->bad && (!sha_add(&w->s, p, n) || !file_add(w->f, p, n))) w->bad = 1; return !w->bad; }
u64 wr_size(Wr *w) { return w->f->size; }
void wr_drop(Wr *w) {
    if (!w) return;
    sha_end(&w->s, NULL); box_undo(w->f); file_free(w->f); if (w->tmp[0]) DeleteFileW(w->tmp);
    wipe(w, sizeof *w); free(w);
}
static int box_wr_done(Wr *w, const wchar_t *name, u64 modified, const u8 *replace, int save, u8 id[16]);
__thread Prog *vault_checks;
static int check_file(File *f, const u8 want[32]) {                      /* reads it all back through the decryption */
    Prog *pr = f->size >= (32u << 20) ? vault_checks : NULL; if (pr) { InterlockedExchange64(&pr->done, 0); InterlockedExchange64(&pr->total, (LONG64)f->size); }
    Io *io = io_open(f); u8 *b = malloc(1u << 20), got[32]; Sha s; int ok = 0;
    if (io && b && sha_begin(&s)) {
        u64 at = 0, n = f->size; ok = 1;
        while (ok && at < n) { size_t k = n - at < (1u << 20) ? (size_t)(n - at) : 1u << 20; ok = io_read(io, at, b, k) && sha_add(&s, b, k); at += k; if (pr) InterlockedExchange64(&pr->done, (LONG64)at); }
        ok = sha_end(&s, got) && ok && !memcmp(got, want, 32);
    }
    if (pr) InterlockedExchange64(&pr->total, 0);
    if (b) wipe(b, 1u << 20);
    free(b); io_close(io); return ok;
}
int wr_done(Wr *w, const wchar_t *name, u64 modified, const u8 *replace, int save, u8 id[16]) {
    if (w->v->bx) return box_wr_done(w, name, modified, replace, save, id);
    File *f = w->f; Vault *v = w->v; wchar_t u[NAME_CAP], p[PATHS]; int ok = !w->bad;
    u32 left = (u32)(f->size - f->sealed * CH);
    ok = ok && sha_end(&w->s, w->x.sha) && (!left || seal_tail(f, left));
    w->x.size = f->size; w->x.added = now(); w->x.modified = modified ? modified : w->x.added;
    if (ok) { f->sealed = (f->size + CH - 1) / CH; ok = 1; }            /* from here reads come from the disk, not the tail */
    EnterCriticalSection(&v->cs);
    int old = replace ? find(v, replace) : -1; u8 oldId[16];
    if (old >= 0) { memcpy(oldId, v->it[old].id, 16); memcpy(w->rep, oldId, 16); w->x.added = v->it[old].added; lstrcpynW(u, v->it[old].name, NAME_CAP); } else unique_name(v, name, NULL, u);
    w->x.name = u;
    LeaveCriticalSection(&v->cs);
    ok = ok && obj_foot(&w->x, w->rep, f->h) && FlushFileBuffers(f->h) && check_file(f, w->x.sha);
    opath(v->dir, w->x.id, p);
    if (ok) { file_free(f); w->f = NULL; ok = MoveFileExW(w->tmp, p, MOVEFILE_WRITE_THROUGH); if (ok) w->tmp[0] = 0; }
    if (ok) {
        EnterCriticalSection(&v->cs);
        old = replace ? find(v, replace) : -1;
        if (old < 0) { wchar_t c[NAME_CAP]; lstrcpynW(c, u, NAME_CAP); unique_name(v, c, NULL, u); }
        ok = add_item(v, &w->x);
        if (ok && old >= 0) drop_item(v, old);
        if (ok && save) ok = index_save(v);
        LeaveCriticalSection(&v->cs);
        if (ok && old >= 0) { wchar_t q[PATHS]; opath(v->dir, oldId, q); DeleteFileW(q); }
    }
    if (ok && id) memcpy(id, w->x.id, 16);
    w->x.name = NULL; wr_drop(w); return ok;
}

/* ---------- bringing files in ---------- */
int vault_import(Vault *v, const wchar_t *path, const wchar_t *name, Source *s, Prog *pr) {
    BY_HANDLE_FILE_INFORMATION fi; u8 *b; int ok = 0; u64 at = 0;
    memset(s, 0, sizeof *s); lstrcpynW(s->path, path, 1024);
    s->h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL); s->writable = 1;
    if (s->h == INVALID_HANDLE_VALUE) { s->writable = 0; s->h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL); }
    if (s->h == INVALID_HANDLE_VALUE) { s->h = NULL; return fail(pr, GetLastError() == ERROR_SHARING_VIOLATION ? L"Another program is using this file." : L"Windows could not open this file."); }
    if (!GetFileInformationByHandle(s->h, &fi)) { source_close(s); return fail(pr, L"Windows could not read this file."); }
    s->size = (u64)fi.nFileSizeHigh << 32 | fi.nFileSizeLow; s->linked = fi.nNumberOfLinks > 1;
    if (v->bx && v->bx->end + s->size + (s->size >> 11) + (1u << 20) > v->bx->limit) { source_close(s); return fail(pr, L"The vault file would pass 4 GB, the most this drive can hold. Move the vault to a drive that uses NTFS or exFAT."); }
    if (!disk_room(v->bx ? v->room : v->dir, s->size)) { source_close(s); return fail(pr, L"There is not enough free disk space for this file."); }
    Wr *w = wr_new(v); b = malloc(1u << 20);
    if (!w || !b) fail(pr, L"The vault folder could not be written.");
    else for (ok = 1; ok && at < s->size;) {
        DWORD got = 0;
        if (pr->cancel) ok = 0;
        else if (!ReadFile(s->h, b, 1u << 20, &got, NULL)) ok = fail(pr, L"Reading the file failed partway through.");
        else if (!got) break;
        else if (!wr_add(w, b, got)) ok = fail(pr, L"Writing to the vault failed. The disk may be full.");
        at += got; InterlockedExchangeAdd64(&pr->done, got);
    }
    if (ok && at != s->size && s->writable) ok = fail(pr, L"The file changed while it was being read.");
    if (b) wipe(b, 1u << 20);
    free(b);
    if (ok) { ok = wr_done(w, name, (u64)fi.ftLastWriteTime.dwHighDateTime << 32 | fi.ftLastWriteTime.dwLowDateTime, NULL, 0, s->id); if (!ok) fail(pr, L"The encrypted copy did not match the original, so it was thrown away."); }
    else wr_drop(w);
    if (!ok) source_close(s);
    return ok;
}
void source_close(Source *s) { if (s->h) CloseHandle(s->h); s->h = NULL; }
int source_scramble(Source *s) {
    u8 key[32], non[12], tag[16], r[8], *b = malloc(1u << 20); Gcm g = {0}; int ok; u64 at = 0, i = 0;
    if (s->linked || !s->writable) { free(b); source_close(s); return s->linked ? ORIG_LINKED : ORIG_LOCKED; }
    ok = b && rnd(key, 32) && rnd(r, 8) && gcm_key(&g, key);
    wipe(key, 32);                                                       /* the only copy left is inside g, and it goes at the end */
    while (ok && at < s->size) {
        size_t n = s->size - at < (1u << 20) ? (size_t)(s->size - at) : 1u << 20; nonce_of(i++, non);
        ok = pread_(s->h, at, b, n) && gcm_seal(&g, non, NULL, 0, b, n, b, tag) && pwrite_(s->h, at, b, n); at += n;
    }
    ok = ok && FlushFileBuffers(s->h);
    gcm_free(&g); if (b) wipe(b, 1u << 20);
    free(b);
    if (ok) {                                                            /* hide the old name, then delete */
        struct { FILE_RENAME_INFO i; wchar_t more[1024]; } z; memset(&z, 0, sizeof z); wchar_t p[1100]; u64 q; memcpy(&q, r, 8); lstrcpynW(p, s->path, 1024);
        wchar_t *c = wcsrchr(p, '\\'); if (c) { swprintf(c + 1, 40, L"%016llx.tmp", q); lstrcpynW(z.i.FileName, p, 1024); z.i.FileNameLength = lstrlenW(p) * 2; SetFileInformationByHandle(s->h, FileRenameInfo, &z, sizeof z); }
        FILE_DISPOSITION_INFO d = { TRUE }; ok = SetFileInformationByHandle(s->h, FileDispositionInfo, &d, sizeof d);
    }
    source_close(s); return ok ? ORIG_GONE : ORIG_FAILED;
}
int vault_export(Vault *v, const u8 id[16], const wchar_t *path, Prog *pr) {
    File *f = vault_file(v, id); Io *io = io_open(f); u8 *b = malloc(1u << 20); int ok = 0; Item x; wchar_t t[PATHS];
    if (!f || !io || !b || !vault_item(v, id, &x)) { file_free(f); io_close(io); free(b); return fail(pr, L"This file is missing from the vault folder."); }
    swprintf(t, PATHS, L"%ls.part", path);
    HANDLE h = CreateFileW(t, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) fail(pr, L"The file could not be created there.");
    else {
        u64 at = 0, n = f->size; ok = 1;
        while (ok && at < n) {
            size_t k = n - at < (1u << 20) ? (size_t)(n - at) : 1u << 20;
            if (pr->cancel) ok = 0;
            else if (!io_read(io, at, b, k)) ok = fail(pr, L"This file is damaged in the vault and could not be decrypted.");
            else if (!pwrite_(h, at, b, k)) ok = fail(pr, L"Writing the file failed. The disk may be full.");
            at += k; InterlockedExchangeAdd64(&pr->done, k);
        }
        FILETIME ft = { (DWORD)x.modified, (DWORD)(x.modified >> 32) }; if (ok) SetFileTime(h, NULL, NULL, &ft);
        CloseHandle(h); if (ok && !MoveFileExW(t, path, 0)) ok = fail(pr, L"A file with that name already exists there.");
        if (!ok) DeleteFileW(t);
    }
    wipe(b, 1u << 20); free(b); free(x.name); io_close(io); file_free(f); return ok;
}

/* ---------- second copy ---------- */
static int box_sync(Vault *v, const wchar_t *path, Prog *pr, int *copied);
static int copy_new(const wchar_t *from, const wchar_t *to, Prog *pr) {  /* appears under its final name only when complete */
    wchar_t t[PATHS + 8]; BOOL stop = FALSE; swprintf(t, PATHS + 8, L"%ls.new", to); (void)pr;
    if (!CopyFileExW(from, t, NULL, NULL, &stop, 0) || !MoveFileExW(t, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileW(t); return 0; }
    return 1;
}
int vault_backup(Vault *v, const wchar_t *dir, Prog *pr, int *copied) {
    if (v->bx) return box_sync(v, dir, pr, copied);
    static const wchar_t *META[] = { L"vault.key", L"vault2.key", L"index.old", L"index.blc" };
    wchar_t p[PATHS], q[PATHS]; VHead h; Seen *s = NULL; Item *it = NULL; int n = 0, ok = 0, ns; *copied = 0;
    const wchar_t *FULL = L"The backup copy could not be written. The drive may be full or disconnected.";
    if (!lstrcmpiW(dir, v->dir)) return fail(pr, L"The backup folder must be different from the vault folder.");
    if ((head_load(dir, &h, 0) || head_load(dir, &h, 1)) && memcmp(h.vid, v->head.vid, 16)) return fail(pr, L"The backup folder already holds a different vault. Choose another folder.");
    swprintf(p, PATHS, L"%ls\\files", dir); if (!make_dirs(p)) return fail(pr, L"The backup folder could not be created.");
    if ((ns = dir_scan(dir, &s, 1)) < 0) return fail(pr, L"The backup folder could not be read.");
    if ((n = vault_list(v, &it)) < 0) { free(s); return fail(pr, L"Out of memory."); }
    InterlockedExchange64(&pr->total, n + 1); InterlockedExchange64(&pr->done, 0); int bad = 0, back = 0;
    for (int i = 0; i < n && !pr->cancel; i++) {
        Seen *z = ns ? bsearch(it[i].id, s, ns, sizeof *s, by_id) : NULL; WIN32_FILE_ATTRIBUTE_DATA a; if (z) z->used = 1;
        opath(v->dir, it[i].id, p); opath(dir, it[i].id, q); int here = GetFileAttributesExW(p, GetFileExInfoStandard, &a) != 0;
        u64 size = here ? (u64)a.nFileSizeHigh << 32 | a.nFileSizeLow : 0, least = body_end(it[i].size) + 28; here = here && size >= least;
        if (!here && z && z->size >= least) back |= copy_new(q, p, pr);  /* the vault lost it, the backup has it */
        else if (here && (!z || z->size != size)) {
            if (!disk_room(dir, size) || !copy_new(p, q, pr)) { EnterCriticalSection(&v->cs); int gone = find(v, it[i].id) < 0; LeaveCriticalSection(&v->cs); if (!gone) bad = 1; } else ++*copied;
        }
        InterlockedExchange64(&pr->done, i + 1);
    }
    if (back) { EnterCriticalSection(&v->cs); for (int i = 0; i < v->n; i++) { opath(v->dir, v->it[i].id, p); v->it[i].missing = GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES; } LeaveCriticalSection(&v->cs); }
    if (!bad && !pr->cancel) {
        EnterCriticalSection(&v->cs); ok = 1;
        for (int i = 0; i < 4; i++) { vpath(v, META[i], p); swprintf(q, PATHS, L"%ls\\%ls", dir, META[i]); if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) ok &= copy_new(p, q, pr); }
        LeaveCriticalSection(&v->cs);
        /* Remove what was deleted from the vault, but never on the word of a list that had to be repaired. */
        if (ok && !v->repaired) for (int i = 0; i < ns; i++) if (!s[i].used) { opath(dir, s[i].id, q); DeleteFileW(q); }
        static const char R[] = "This folder is the encrypted backup of a BLCIT vault. Please keep it.\r\n\r\nTo restore it, start BLCIT, choose \"Open an existing vault\" and pick this folder.\r\nYou need the vault password and your authenticator app, or the recovery key.\r\n";
        swprintf(q, PATHS, L"%ls\\READ ME.txt", dir); if (GetFileAttributesW(q) == INVALID_FILE_ATTRIBUTES) write_all(q, R, sizeof R - 1, NULL);
    }
    items_free(it, n); free(s);
    return ok ? 1 : pr->cancel ? 0 : fail(pr, FULL);
}

#include "box.h"
