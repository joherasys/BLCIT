#include "xlsx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK (1u << 20)              /* unpacked bytes handed over at a time */
#define FRONT (512u << 10)            /* room before a chunk: 32 KB history, or an unfinished token */
#define SLACK 320                     /* a match may run this far past the end */
#define NBUF 4
#define INCAP (1u << 20)
#define MAX_COL 16384

static const wchar_t *DAMAGED = L"This Excel file is damaged or incomplete.";
static const wchar_t *NOMEM = L"Out of memory.";

static int fail(Prog *pr, const wchar_t *m) {
    if (InterlockedCompareExchange(&pr->failed, 1, 0) == 0) lstrcpynW(pr->err, m, 400);
    return 0;
}
static int read_at(Io *h, u64 off, void *dst, u32 n) { return io_read(h, off, dst, n); }
static u32 g16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 g32(const u8 *p) { return g16(p) | g16(p + 2) << 16; }
static u64 g64(const u8 *p) { return g32(p) | (u64)g32(p + 4) << 32; }

/* ---------- growable bytes ---------- */
typedef struct { char *b; size_t n, cap; } Str;
static int room(Str *s, size_t add) {
    if (s->cap - s->n >= add) return 1;
    size_t c = (s->n + add) * 3 / 2 + 256; char *b = realloc(s->b, c);
    if (!b) return 0;
    s->b = b; s->cap = c; return 1;
}
static int put(Str *s, const char *p, size_t n) { if (!room(s, n)) return 0; if (n) memcpy(s->b + s->n, p, n); s->n += n; return 1; }

/* ---------- CRC-32, 8 bytes at a time ---------- */
static u32 crct[8][256];
static void crc_init(void) {
    if (crct[0][1]) return;
    for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); crct[0][i] = c; }
    for (u32 i = 0; i < 256; i++) for (int k = 1; k < 8; k++) crct[k][i] = crct[k - 1][i] >> 8 ^ crct[0][crct[k - 1][i] & 255];
}
static u32 crc_run(u32 c, const u8 *p, size_t n) {
    for (; n >= 8; n -= 8, p += 8) {
        u32 a, b; memcpy(&a, p, 4); memcpy(&b, p + 4, 4); a ^= c;
        c = crct[7][a & 255] ^ crct[6][a >> 8 & 255] ^ crct[5][a >> 16 & 255] ^ crct[4][a >> 24]
          ^ crct[3][b & 255] ^ crct[2][b >> 8 & 255] ^ crct[1][b >> 16 & 255] ^ crct[0][b >> 24];
    }
    while (n--) c = c >> 8 ^ crct[0][(c ^ *p++) & 255];
    return c;
}

/* ---------- zip directory ---------- */
typedef struct { char *name; u32 method, flags, crc; u64 csize, usize, off; } Entry;
typedef struct { char *name, *target; wchar_t *title; int hidden; } Sheet;
struct Xlsx {
    Io *h; u64 size;
    Entry *e; int ne;
    Sheet *sh; int ns;
    u8 *style; int nstyle;            /* per cell style: 1 date, 2 time, 4 elapsed time */
    int d1904;
    char *sstName, *styleName;
    int sstReady; u64 nstr;           /* shared strings are kept in memory */
    char *sp; u64 *op; size_t sn;
};
static Entry *entry(Xlsx *x, const char *name) {
    if (!name) return NULL;
    while (*name == '/') name++;
    for (int i = 0; i < x->ne; i++) if (!_stricmp(x->e[i].name, name)) return &x->e[i];
    return NULL;
}
static int zip_dir(Xlsx *x, Prog *pr) {
    u32 n = x->size < 66000 ? (u32)x->size : 66000; int ok = 0;
    u8 *t = malloc(n + 1), *d = NULL;
    if (!t) return fail(pr, NOMEM);
    if (n < 22 || !read_at(x->h, x->size - n, t, n)) goto bad;
    int i = (int)n - 22;
    while (i >= 0 && g32(t + i) != 0x06054b50) i--;
    if (i < 0) goto bad;
    u64 cnt = g16(t + i + 10), len = g32(t + i + 12), off = g32(t + i + 16);
    if ((cnt == 0xFFFF || len == 0xFFFFFFFF || off == 0xFFFFFFFF) && i >= 20 && g32(t + i - 20) == 0x07064b50) {
        u8 z[56]; u64 at = g64(t + i - 20 + 8);
        if (at > x->size || x->size - at < 56 || !read_at(x->h, at, z, 56) || g32(z) != 0x06064b50) goto bad;
        cnt = g64(z + 32); len = g64(z + 40); off = g64(z + 48);
    }
    if (len > (64u << 20) || off > x->size || x->size - off < len || cnt > len / 46) goto bad;
    d = malloc((size_t)len + 1); x->e = calloc((size_t)cnt + 1, sizeof *x->e);
    if (!d || !x->e) { fail(pr, NOMEM); goto out; }
    if (!read_at(x->h, off, d, (u32)len)) goto bad;
    for (u64 p = 0; cnt--; ) {
        if (len - p < 46 || g32(d + p) != 0x02014b50) goto bad;
        const u8 *q = d + p; u32 nl = g16(q + 28), xl = g16(q + 30), cl = g16(q + 32);
        if (len - p - 46 < (u64)nl + xl + cl) goto bad;
        Entry *e = &x->e[x->ne];
        e->flags = g16(q + 8); e->method = g16(q + 10); e->crc = g32(q + 16);
        e->csize = g32(q + 20); e->usize = g32(q + 24); e->off = g32(q + 42);
        for (u32 a = 0; a + 4 <= xl;) {                                  /* zip64 sizes */
            const u8 *f = q + 46 + nl + a; u32 fl = g16(f + 2), k = 4;
            if (a + 4 + fl > xl) break;
            if (g16(f) == 1) {
                if (e->usize == 0xFFFFFFFF && k + 8 <= fl + 4) { e->usize = g64(f + k); k += 8; }
                if (e->csize == 0xFFFFFFFF && k + 8 <= fl + 4) { e->csize = g64(f + k); k += 8; }
                if (e->off == 0xFFFFFFFF && k + 8 <= fl + 4) e->off = g64(f + k);
            }
            a += 4 + fl;
        }
        if (!(e->name = malloc(nl + 1))) { fail(pr, NOMEM); goto out; }
        memcpy(e->name, q + 46, nl); e->name[nl] = 0;
        for (char *s = e->name; *s; s++) if (*s == '\\') *s = '/';
        x->ne++; p += 46 + (u64)nl + xl + cl;
    }
    ok = 1; goto out;
bad: fail(pr, DAMAGED);
out: free(t); free(d); return ok;
}

/* ---------- unpacking thread: file -> inflate -> chunks ---------- */
typedef struct {
    Io *h; Prog *pr; const Entry *en; int count;   /* count: add to the progress bar */
    u64 pos, left;
    u8 *in; const u8 *p, *e, *safe; int eof; u64 bb; int bc;
    u8 *b[NBUF]; u32 len[NBUF]; int cur; u8 *out, *end; u64 done; u32 crc;
    HANDLE sfree, sfull, th; volatile LONG stop; const wchar_t *err;
} Pipe;

/* Reads more input. Always leaves 64 zero bytes after the end, so the decoder may read ahead. */
static int more_in(Pipe *z) {
    if (z->eof) return z->p <= z->e + 8;
    const u8 *from = z->p - 8 > z->in ? z->p - 8 : z->in;                 /* stored blocks step back a little */
    size_t keep = z->e - from, back = z->p - from;
    memmove(z->in, from, keep);
    u32 n = z->left < INCAP - keep ? (u32)z->left : (u32)(INCAP - keep);
    if (n && !read_at(z->h, z->pos, z->in + keep, n)) { z->err = L"Reading the file failed."; return 0; }
    z->pos += n; z->left -= n; if (!z->left) z->eof = 1;
    if (z->count) InterlockedExchangeAdd64(&z->pr->done, n);
    z->p = z->in + back; z->e = z->in + keep + n; memset(z->in + keep + n, 0, 64);
    z->safe = z->eof ? z->e : z->e - 64;
    return 1;
}
static int next_out(Pipe *z, int last) {
    u8 *b = z->b[z->cur] + FRONT; u32 n = (u32)(z->out - b);
    z->crc = crc_run(z->crc, b, n); z->done += n; z->len[z->cur] = n;
    if (z->done > z->en->usize) return 0;
    if (last) {                                                           /* own the next buffer before marking the end in it */
        if (n) { ReleaseSemaphore(z->sfull, 1, NULL); WaitForSingleObject(z->sfree, INFINITE); z->cur = (z->cur + 1) % NBUF; }
        return 1;
    }
    WaitForSingleObject(z->sfree, INFINITE);
    if (z->stop || z->pr->cancel) return 0;
    int nx = (z->cur + 1) % NBUF;
    memcpy(z->b[nx] + FRONT - 32768, b + n - 32768, 32768);
    ReleaseSemaphore(z->sfull, 1, NULL);
    z->cur = nx; z->out = z->b[nx] + FRONT; z->end = z->out + CHUNK;
    return 1;
}
#define FILL() do { u64 w_; memcpy(&w_, z->p, 8); z->bb |= w_ << z->bc; z->p += (63 - z->bc) >> 3; z->bc |= 56; } while (0)
#define DROP(k) (z->bb >>= (k), z->bc -= (int)(k))
#define NEEDIN() (z->p < z->safe || more_in(z))

#define E_LIT 0x8000u
#define E_EOB 0x4000u
#define E_SUB 0x2000u
#define LBITS 11
#define DBITS 9
#define LSIZE (2048 + 288 * 16)
#define DSIZE (512 + 32 * 64)
static const u32 lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const u8 lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const u32 dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const u8 dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

/* Entry: bits 0-7 code length, 8-12 extra bits, 13-15 flags, 16-31 value. 0 = invalid code. */
static int build(u32 *t, u32 size, int P, const u8 *len, int n, int kind) {
    u32 cnt[16] = {0}, nxt[16], code = 0; int max = 0, left = 1; u32 used = 1u << P;
    for (int i = 0; i < n; i++) { cnt[len[i]]++; if (len[i] > max) max = len[i]; }
    cnt[0] = 0; memset(t, 0, size * 4);
    for (int i = 1; i <= 15; i++) { left = left * 2 - (int)cnt[i]; if (left < 0) return 0; code = (code + cnt[i - 1]) << 1; nxt[i] = code; }
    if (left > 0 && (kind == 0 || max > 1)) return 0;                     /* only a lone distance code may be incomplete */
    int sb = max > P ? max - P : 0;
    for (int i = 0; i < n; i++) {
        int l = len[i]; if (!l) continue;
        u32 c = nxt[l]++, r = 0, e;
        for (int k = 0; k < l; k++) r |= (c >> k & 1) << (l - 1 - k);
        if (kind == 0) e = (u32)i << 16;
        else if (kind == 1) {
            if (i < 256) e = (u32)i << 16 | E_LIT;
            else if (i == 256) e = E_EOB;
            else if (i < 286) e = lbase[i - 257] << 16 | (u32)lext[i - 257] << 8;
            else continue;
        } else { if (i >= 30) continue; e = dbase[i] << 16 | (u32)dext[i] << 8; }
        e |= (u32)l;
        if (l <= P) for (u32 k = r; k < 1u << P; k += 1u << l) t[k] = e;
        else {
            u32 lo = r & ((1u << P) - 1);
            if (!t[lo]) { if (used + (1u << sb) > size) return 0; t[lo] = used << 16 | E_SUB | (u32)sb << 8; used += 1u << sb; }
            u32 *s = t + (t[lo] >> 16);
            for (u32 k = r >> P; k < 1u << sb; k += 1u << (l - P)) s[k] = e;
        }
    }
    return 1;
}
static int codes(Pipe *z, const u32 *lt, const u32 *dt) {
    for (;;) {
        if (!NEEDIN()) return 0;
        if (z->out >= z->end && !next_out(z, 0)) return 0;
        FILL();
        u32 e = lt[z->bb & ((1 << LBITS) - 1)];
        if (e & E_LIT) {                                                  /* text is mostly literals: try two at once */
            DROP(e & 255); *z->out++ = (u8)(e >> 16);
            e = lt[z->bb & ((1 << LBITS) - 1)];
            if (e & E_LIT) { DROP(e & 255); *z->out++ = (u8)(e >> 16); continue; }
        }
        if (e & E_SUB) e = lt[(e >> 16) + (z->bb >> LBITS & ((1u << (e >> 8 & 31)) - 1))];
        if (!e) return 0;
        DROP(e & 255);
        if (e & E_LIT) { *z->out++ = (u8)(e >> 16); continue; }
        if (e & E_EOB) return 1;
        u32 x = e >> 8 & 31, n = (e >> 16) + (u32)(z->bb & ((1u << x) - 1)); DROP(x);
        if (!NEEDIN()) return 0;
        FILL();
        e = dt[z->bb & ((1 << DBITS) - 1)];
        if (e & E_SUB) e = dt[(e >> 16) + (z->bb >> DBITS & ((1u << (e >> 8 & 31)) - 1))];
        if (!e) return 0;
        DROP(e & 255);
        x = e >> 8 & 31; u32 d = (e >> 16) + (u32)(z->bb & ((1u << x) - 1)); DROP(x);
        u8 *o = z->out; const u8 *s = o - d;
        if (d > z->done + (u64)(o - (z->b[z->cur] + FRONT))) return 0;
        z->out += n;
        if (d >= 8) { u8 *stop = o + n; do { memcpy(o, s, 8); o += 8; s += 8; } while (o < stop); }
        else if (d == 1) memset(o, *s, n);
        else while (n--) *o++ = *s++;
    }
}
static int stored(Pipe *z, u64 n) {                                       /* copies n plain bytes */
    while (n) {
        if (z->p >= z->e && (z->eof || !more_in(z) || z->p >= z->e)) return 0;
        if (z->out >= z->end && !next_out(z, 0)) return 0;
        size_t k = z->e - z->p, r = z->end - z->out;
        if (k > r) k = r;
        if (k > n) k = (size_t)n;
        memcpy(z->out, z->p, k); z->out += k; z->p += k; n -= k;
    }
    return 1;
}
static int inflate_all(Pipe *z) {
    static const u8 ord[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    u32 *lt = malloc((LSIZE + DSIZE) * 4), *dt = lt + LSIZE; u8 len[320]; int last = 0, ok = 0;
    if (!lt) { z->err = NOMEM; return 0; }
    while (!last) {
        if (!NEEDIN()) goto out;
        FILL();
        last = z->bb & 1; int type = z->bb >> 1 & 3; DROP(3);
        if (type == 0) {
            DROP(z->bc & 7); z->p -= z->bc >> 3; z->bb = 0; z->bc = 0;
            if (z->e - z->p < 4 && !more_in(z)) goto out;
            if (z->e - z->p < 4) goto out;
            u32 n = g16(z->p); if ((n ^ g16(z->p + 2)) != 0xFFFF) goto out;
            z->p += 4; if (!stored(z, n)) goto out;
            continue;
        }
        if (type == 3) goto out;
        if (type == 1) {
            for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            build(lt, LSIZE, LBITS, len, 288, 1);
            memset(len, 5, 32); build(dt, DSIZE, DBITS, len, 32, 2);
        } else {
            int nl = 257 + (z->bb & 31), nd = 1 + (z->bb >> 5 & 31), nc = 4 + (z->bb >> 10 & 15); DROP(14);
            memset(len, 0, 19);
            for (int i = 0; i < nc; i++) { if (!NEEDIN()) goto out; FILL(); len[ord[i]] = z->bb & 7; DROP(3); }
            if (nl > 286 || !build(lt, LSIZE, LBITS, len, 19, 0)) goto out;
            for (int i = 0; i < nl + nd;) {
                if (!NEEDIN()) goto out;
                FILL();
                u32 e = lt[z->bb & ((1 << LBITS) - 1)]; if (!e) goto out;
                DROP(e & 255); int s = e >> 16, r, v = 0;
                if (s < 16) { len[i++] = (u8)s; continue; }
                if (s == 16) { if (!i) goto out; v = len[i - 1]; r = 3 + (z->bb & 3); DROP(2); }
                else if (s == 17) { r = 3 + (z->bb & 7); DROP(3); }
                else { r = 11 + (z->bb & 127); DROP(7); }
                if (i + r > nl + nd) goto out;
                while (r--) len[i++] = (u8)v;
            }
            if (!len[256] || !build(dt, DSIZE, DBITS, len + nl, nd, 2) || !build(lt, LSIZE, LBITS, len, nl, 1)) goto out;
        }
        if (!codes(z, lt, dt)) goto out;
    }
    ok = z->p - (z->bc >> 3) <= z->e;
out:
    free(lt); return ok;
}
static DWORD WINAPI unpack(void *arg) {
    Pipe *z = arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    WaitForSingleObject(z->sfree, INFINITE);
    int ok = more_in(z) && (z->en->method == 8 ? inflate_all(z) : stored(z, z->en->usize)) && next_out(z, 1);
    if (ok && ((z->crc ^ 0xFFFFFFFFu) != z->en->crc || z->done != z->en->usize)) ok = 0;
    if (!ok && !z->err) z->err = DAMAGED;
    z->len[z->cur] = 0;                                  /* empty chunk = the end */
    ReleaseSemaphore(z->sfull, 1, NULL);
    return 0;
}

/* ---------- XML tokens over the chunks ---------- */
typedef struct { Pipe z; int rd; const char *p, *e; int ended; } Xml;

static void xml_close(Xml *x) {
    Pipe *z = &x->z;
    InterlockedExchange(&z->stop, 1);
    if (z->sfree) ReleaseSemaphore(z->sfree, NBUF, NULL);
    if (z->th) { WaitForSingleObject(z->th, INFINITE); CloseHandle(z->th); }
    if (z->sfree) CloseHandle(z->sfree);
    if (z->sfull) CloseHandle(z->sfull);
    for (int i = 0; i < NBUF; i++) free(z->b[i]);
    free(z->in); memset(x, 0, sizeof *x);
}
static int xml_open(Xml *x, Xlsx *w, const Entry *en, int count, Prog *pr) {
    u8 h[30]; Pipe *z = &x->z; int ok = 1;
    memset(x, 0, sizeof *x); x->rd = -1;
    if (en->flags & 1) return fail(pr, L"This Excel file is password-protected. Remove the password in Excel, then open it again.");
    if (en->method != 8 && en->method != 0) return fail(pr, L"This Excel file uses a compression type that BLCIT cannot read. Save it again in Excel.");
    if (en->off > w->size || w->size - en->off < 30 || !read_at(w->h, en->off, h, 30) || g32(h) != 0x04034b50) return fail(pr, DAMAGED);
    z->pos = en->off + 30 + g16(h + 26) + g16(h + 28);
    if (z->pos > w->size || w->size - z->pos < en->csize || (en->method == 0 && en->csize != en->usize)) return fail(pr, DAMAGED);
    z->h = w->h; z->pr = pr; z->en = en; z->count = count; z->left = en->csize; z->crc = 0xFFFFFFFFu;
    z->in = malloc(INCAP + 64); z->p = z->e = z->safe = z->in;
    for (int i = 0; i < NBUF; i++) ok &= (z->b[i] = malloc(FRONT + CHUNK + SLACK)) != NULL;
    z->sfree = CreateSemaphoreW(NULL, NBUF, NBUF * 3, NULL); z->sfull = CreateSemaphoreW(NULL, 0, NBUF * 3, NULL);
    if (!ok || !z->in || !z->sfree || !z->sfull) { xml_close(x); return fail(pr, NOMEM); }
    z->out = z->b[0] + FRONT; z->end = z->out + CHUNK;
    if (!(z->th = CreateThread(NULL, 0, unpack, z, 0, NULL))) { xml_close(x); return fail(pr, L"Windows could not start a worker thread."); }
    return 1;
}
/* Moves to the next chunk, keeping the unread bytes in front of it. 0 = no more. */
static int xml_more(Xml *x) {
    Pipe *z = &x->z; size_t n = x->e - x->p;
    if (x->ended) return 0;
    if (n > FRONT) { z->err = L"This Excel file has a cell that is too long to read."; x->ended = 1; return 0; }
    WaitForSingleObject(z->sfull, INFINITE);
    int nx = (x->rd + 1) % NBUF;
    if (!z->len[nx]) { x->ended = 1; return 0; }
    char *b = (char *)z->b[nx] + FRONT;
    if (n) memcpy(b - n, x->p, n);
    if (x->rd >= 0) ReleaseSemaphore(z->sfree, 1, NULL);
    x->rd = nx; x->p = b - n; x->e = b + z->len[nx];
    return 1;
}
typedef struct { const char *nm; u32 nl; int close, self; const char *a, *ae; const char *t; u32 tn; } Tok;
#define IS(k, s) ((k).nl == sizeof(s) - 1 && !memcmp((k).nm, s, sizeof(s) - 1))

/* 1 = tag, 2 = text (entities undecoded), 3 = text as is, 0 = end or error (z.err) */
static int xml_next(Xml *x, Tok *k) {
    for (;;) {
        if (x->p == x->e && !xml_more(x)) return 0;
        const char *p = x->p, *q;
        if (*p != '<') {
            for (q = p; q < x->e && *q != '<'; q++) {}
            if (q == x->e) { if (xml_more(x)) continue; if (x->z.err) return 0; q = x->e; }
            k->t = x->p; k->tn = (u32)(q - x->p); x->p = q; return 2;
        }
        if (x->e - p < 9 && !x->ended && xml_more(x)) continue;
        p = x->p;
        if (x->e - p >= 4 && p[1] == '!' && (p[2] == '-' || p[2] == '[')) {     /* comment or CDATA */
            char c = p[2] == '-' ? '-' : ']'; int skip = c == '-' ? 4 : 9;
            for (q = p + skip; q + 2 < x->e && !(q[0] == c && q[1] == c && q[2] == '>'); q++) {}
            if (q + 2 >= x->e) { if (xml_more(x)) continue; break; }
            x->p = q + 3;
            if (c == '-') continue;
            k->t = p + 9; k->tn = (u32)(q - p - 9); return 3;
        }
        for (q = p + 1; q < x->e && *q != '>'; q++) {}
        if (q == x->e) { if (xml_more(x)) continue; break; }
        x->p = q + 1; p++;
        k->close = p < q && *p == '/'; if (k->close) p++;
        k->self = q > p && q[-1] == '/'; if (k->self) q--;
        k->nm = p;
        while (p < q && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') { if (*p == ':') k->nm = p + 1; p++; }
        k->nl = (u32)(p - k->nm); k->a = p; k->ae = q;
        return 1;
    }
    if (!x->z.err) x->z.err = DAMAGED;
    return 0;
}
static int attr(const char **pp, const char *e, const char **n, u32 *nl, const char **v, u32 *vl) {
    const char *p = *pp;
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    *n = p; while (p < e && *p != '=') p++;
    *nl = (u32)(p - *n);
    while (p < e && *p != '"' && *p != '\'') p++;
    if (p >= e) return 0;
    char c = *p++; *v = p; while (p < e && *p != c) p++;
    if (p >= e) return 0;
    *vl = (u32)(p - *v); *pp = p + 1; return 1;
}
static int utf8(Str *s, u32 c) {
    char b[4]; int n;
    if (c < 0x80) { b[0] = (char)c; n = 1; }
    else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { if (c >= 0xD800 && c < 0xE000) c = 0xFFFD; b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 63)); b[2] = (char)(0x80 | (c & 63)); n = 3; }
    else { if (c > 0x10FFFF) return 1; b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 63)); b[2] = (char)(0x80 | (c >> 6 & 63)); b[3] = (char)(0x80 | (c & 63)); n = 4; }
    return put(s, b, n);
}
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
/* Decodes &amp; style entities, and Excel's _x000D_ style escapes. */
static int decode(Str *s, const char *p, u32 n, int raw, int excel) {
    const char *e = p + n, *q;
    while (p < e) {
        for (q = p; q < e && (*q != '&' || raw) && (*q != '_' || !excel); q++) {}
        if (!put(s, p, q - p)) return 0;
        if (q == e) break;
        p = q;
        if (*p == '_') {
            if (e - p >= 7 && p[1] == 'x' && p[6] == '_' && hexv(p[2]) >= 0 && hexv(p[3]) >= 0 && hexv(p[4]) >= 0 && hexv(p[5]) >= 0) {
                u32 c = hexv(p[2]) << 12 | hexv(p[3]) << 8 | hexv(p[4]) << 4 | hexv(p[5]);
                if (c && !utf8(s, c)) return 0;
                p += 7;
            } else { if (!put(s, "_", 1)) return 0; p++; }
            continue;
        }
        for (q = p; q < e && *q != ';' && q - p < 12; q++) {}
        u32 l = (u32)(q - p), c = 0;
        if (q < e && *q == ';') {
            if (l == 3 && !memcmp(p, "&lt", 3)) c = '<'; else if (l == 3 && !memcmp(p, "&gt", 3)) c = '>';
            else if (l == 4 && !memcmp(p, "&amp", 4)) c = '&'; else if (l == 5 && !memcmp(p, "&quot", 5)) c = '"';
            else if (l == 5 && !memcmp(p, "&apos", 5)) c = '\'';
            else if (l > 2 && p[1] == '#') {
                int hx = p[2] == 'x' || p[2] == 'X';
                for (const char *r = p + 2 + hx; r < q && c < 0x200000; r++) { int d = hexv(*r); if (d < 0 || (!hx && d > 9)) { c = 0; break; } c = c * (hx ? 16 : 10) + d; }
            }
        }
        if (c) { if (!utf8(s, c)) return 0; p = q + 1; } else { if (!put(s, "&", 1)) return 0; p++; }
    }
    return 1;
}
static char *dup_attr(const char *v, u32 n) {
    Str s = {0};
    if (!decode(&s, v, n, 0, 0) || !put(&s, "", 1)) { free(s.b); return NULL; }
    return s.b;
}

/* ---------- workbook parts ---------- */
typedef struct { char *id, *target, *type; } Rel;
static int ends(const char *s, const char *t) { size_t a = s ? strlen(s) : 0, b = strlen(t); return a >= b && !strcmp(s + a - b, t); }

static char *join(const char *base, const char *target) {                 /* "xl/workbook.xml" + "worksheets/a.xml" */
    size_t bl = 0; const char *c;
    if (*target != '/') { if ((c = strrchr(base, '/'))) bl = c - base + 1; } else target++;
    while (bl && !strncmp(target, "../", 3)) { target += 3; bl--; while (bl && base[bl - 1] != '/') bl--; }
    char *r = malloc(bl + strlen(target) + 1);
    if (r) { memcpy(r, base, bl); strcpy(r + bl, target); }
    return r;
}
static void rels_free(Rel *r, int n) { for (int i = 0; i < n; i++) { free(r[i].id); free(r[i].target); free(r[i].type); } free(r); }
static int rels_load(Xlsx *w, const char *part, Rel **out, int *n, Prog *pr) {
    char name[1200]; const char *c = strrchr(part, '/'); int dl = c ? (int)(c - part + 1) : 0, t; Xml x; Tok k; *out = NULL; *n = 0;
    snprintf(name, sizeof name, "%.*s_rels/%s.rels", dl, part, part + dl);
    Entry *e = entry(w, name);
    if (!e) return 1;
    if (!xml_open(&x, w, e, 0, pr)) return 0;
    while ((t = xml_next(&x, &k))) {
        const char *a, *v; u32 al, vl; Rel r = {0};
        if (t != 1 || k.close || !IS(k, "Relationship") || *n >= 100000) continue;
        while (attr(&k.a, k.ae, &a, &al, &v, &vl)) {
            char **d = al == 2 && !memcmp(a, "Id", 2) ? &r.id : al == 6 && !memcmp(a, "Target", 6) ? &r.target : al == 4 && !memcmp(a, "Type", 4) ? &r.type : NULL;
            if (d && !*d) *d = dup_attr(v, vl);
        }
        Rel *z = realloc(*out, (*n + 1) * sizeof *z);
        if (!z) { free(r.id); free(r.target); free(r.type); break; }
        *out = z; z[(*n)++] = r;
    }
    const wchar_t *er = x.z.err; xml_close(&x);
    return er ? fail(pr, er) : 1;
}
/* What does this number format show? 1 date, 2 time, 4 elapsed time */
static int fmt_kind(const char *f) {
    int k = 0, m = 0;
    for (; *f && *f != ';'; f++) {
        char c = *f | 32;
        if (*f == '"') { while (f[1] && f[1] != '"') f++; if (f[1]) f++; }
        else if (*f == '\\' || *f == '_' || *f == '*') { if (f[1]) f++; }
        else if (*f == '[') {
            char d = f[1] | 32; const char *g = f + 1; while ((*g | 32) == d) g++;
            if (*g == ']' && (d == 'h' || d == 'm' || d == 's')) k |= 6;
            while (f[1] && *f != ']') f++;
        }
        else if (!_strnicmp(f, "general", 7)) f += 6;
        else if (!_strnicmp(f, "am/pm", 5)) { k |= 2; f += 4; }
        else if (c == 'd' || c == 'y') k |= 1;
        else if (c == 'h' || c == 's') k |= 2;
        else if (c == 'm') m = 1;
    }
    return !k && m ? 1 : k;
}
static int builtin_kind(int id) {
    if (id == 22) return 3;
    if ((id >= 14 && id <= 17) || (id >= 27 && id <= 31) || id == 36 || (id >= 50 && id <= 58)) return 1;
    if ((id >= 18 && id <= 21) || (id >= 32 && id <= 35) || id == 45 || id == 47) return 2;
    return id == 46 ? 6 : 0;
}
static int to_int(const char *p, u32 n) { int v = 0; while (n-- && *p >= '0' && *p <= '9' && v < 100000000) v = v * 10 + *p++ - '0'; return v; }

static int styles_load(Xlsx *w, Prog *pr) {
    Entry *e = entry(w, w->styleName); Xml x; Tok k; int in = 0, nf = 0, oom = 0, t;
    struct { int id, kind; } *f = NULL;
    if (!e) return 1;
    if (!xml_open(&x, w, e, 0, pr)) return 0;
    while (!oom && (t = xml_next(&x, &k))) {
        const char *a, *v; u32 al, vl;
        if (t != 1) continue;
        if (IS(k, "cellXfs")) { in = !k.close && !k.self; continue; }
        if (k.close) continue;
        if (IS(k, "numFmt") && nf < 100000) {
            int id = -1; char *c = NULL;
            while (attr(&k.a, k.ae, &a, &al, &v, &vl)) {
                if (al == 8 && !memcmp(a, "numFmtId", 8)) id = to_int(v, vl);
                else if (al == 10 && !memcmp(a, "formatCode", 10) && !c) c = dup_attr(v, vl);
            }
            void *g = realloc(f, (nf + 1) * sizeof *f);
            if (g) { f = g; f[nf].id = id; f[nf++].kind = c ? fmt_kind(c) : 0; } else oom = 1;
            free(c);
        } else if (in && IS(k, "xf") && w->nstyle < 1000000) {
            int id = 0, kind;
            while (attr(&k.a, k.ae, &a, &al, &v, &vl)) if (al == 8 && !memcmp(a, "numFmtId", 8)) id = to_int(v, vl);
            kind = builtin_kind(id);
            for (int i = 0; i < nf; i++) if (f[i].id == id) kind = f[i].kind;
            if (w->nstyle % 256 == 0) { u8 *s = realloc(w->style, w->nstyle + 256); if (!s) { oom = 1; break; } w->style = s; }
            w->style[w->nstyle++] = (u8)kind;
        }
    }
    const wchar_t *er = oom ? NOMEM : x.z.err; free(f); xml_close(&x);
    return er ? fail(pr, er) : 1;
}
static int book_load(Xlsx *w, Prog *pr) {
    Rel *r = NULL; int nr = 0, ok = 0, t; char *book = NULL; Xml x; Tok k;
    if (!rels_load(w, "", &r, &nr, pr)) goto out;
    for (int i = 0; i < nr; i++) if (ends(r[i].type, "/officeDocument") && r[i].target && !book) book = join("", r[i].target);
    rels_free(r, nr); r = NULL; nr = 0;
    if (!book && !(book = _strdup("xl/workbook.xml"))) { fail(pr, NOMEM); goto out; }
    if (ends(book, ".bin")) { fail(pr, L"This is a binary Excel file (.xlsb). Open it in Excel and save it as .xlsx first."); goto out; }
    Entry *e = entry(w, book);
    if (!e) { fail(pr, L"This is a zip file, not an Excel workbook."); goto out; }
    if (!rels_load(w, book, &r, &nr, pr)) goto out;
    for (int i = 0; i < nr; i++) if (r[i].target && r[i].type) {
        if (ends(r[i].type, "/sharedStrings") && !w->sstName) w->sstName = join(book, r[i].target);
        if (ends(r[i].type, "/styles") && !w->styleName) w->styleName = join(book, r[i].target);
    }
    if (!xml_open(&x, w, e, 0, pr)) goto out;
    while ((t = xml_next(&x, &k))) {
        const char *a, *v; u32 al, vl;
        if (t != 1 || k.close) continue;
        if (IS(k, "workbookPr")) {
            while (attr(&k.a, k.ae, &a, &al, &v, &vl)) if (al == 8 && !memcmp(a, "date1904", 8)) w->d1904 = vl && (*v == '1' || *v == 't');
        } else if (IS(k, "sheet") && w->ns < 10000) {
            Sheet s = {0}; char *id = NULL;
            while (attr(&k.a, k.ae, &a, &al, &v, &vl)) {
                if (al == 4 && !memcmp(a, "name", 4) && !s.name) s.name = dup_attr(v, vl);
                else if (al == 5 && !memcmp(a, "state", 5)) s.hidden = vl > 0 && (*v == 'h' || *v == 'v') && !(vl == 7 && !memcmp(v, "visible", 7));
                else if (al > 3 && !memcmp(a + al - 3, ":id", 3) && !id) id = dup_attr(v, vl);
            }
            for (int i = 0; id && i < nr; i++) if (r[i].id && !strcmp(r[i].id, id) && r[i].target && ends(r[i].type, "/worksheet") && !s.target) s.target = join(book, r[i].target);
            free(id);
            Sheet *z = s.target && s.name ? realloc(w->sh, (w->ns + 1) * sizeof *z) : NULL;
            if (z) {
                w->sh = z; int n = MultiByteToWideChar(CP_UTF8, 0, s.name, -1, NULL, 0);
                if ((s.title = calloc(n + 1, sizeof(wchar_t)))) MultiByteToWideChar(CP_UTF8, 0, s.name, -1, s.title, n);
                w->sh[w->ns++] = s;
            } else { free(s.name); free(s.target); }
        }
    }
    const wchar_t *er = x.z.err; xml_close(&x);
    if (er) { fail(pr, er); goto out; }
    if (!w->ns) { fail(pr, L"This workbook has no sheets with cells."); goto out; }
    ok = styles_load(w, pr);
out:
    rels_free(r, nr); free(book); return ok;
}

/* ---------- open / close ---------- */
int xlsx_probe(File *f) {
    Io *h = file_size(f) >= 8 ? io_open(f) : NULL; u8 b[8] = {0};
    int ok = h && read_at(h, 0, b, 8); io_close(h);
    if (!ok) return 0;
    return !memcmp(b, "PK\3\4", 4) ? 1 : !memcmp(b, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8) ? 2 : 0;
}
static void strings_free(Xlsx *w) {
    if (w->sp) SecureZeroMemory(w->sp, w->sn);
    free(w->sp); free(w->op); w->sp = NULL; w->op = NULL; w->nstr = 0; w->sstReady = 0;
}
void xlsx_close(Xlsx *w) {
    if (!w) return;
    strings_free(w);
    io_close(w->h);
    for (int i = 0; i < w->ne; i++) free(w->e[i].name);
    for (int i = 0; i < w->ns; i++) { free(w->sh[i].name); free(w->sh[i].target); free(w->sh[i].title); }
    free(w->e); free(w->sh); free(w->style); free(w->sstName); free(w->styleName); free(w);
}
Xlsx *xlsx_open(File *file, Prog *pr) {
    Xlsx *w = calloc(1, sizeof *w);
    if (!w) { fail(pr, NOMEM); return NULL; }
    crc_init(); w->size = file_size(file);
    if (!(w->h = io_open(file))) { fail(pr, L"The file could not be opened."); xlsx_close(w); return NULL; }
    if (!zip_dir(w, pr) || !book_load(w, pr)) { xlsx_close(w); return NULL; }
    return w;
}
int xlsx_count(const Xlsx *w) { return w->ns; }
const wchar_t *xlsx_name(const Xlsx *w, int i) { return w->sh[i].title ? w->sh[i].title : L"?"; }
int xlsx_hidden(const Xlsx *w, int i) { return w->sh[i].hidden; }

typedef struct { File *h; Str s; u64 flushed; size_t limit; const wchar_t *err; } Sink;
static int sink_flush(Sink *o) {
    if (!file_add(o->h, o->s.b, o->s.n)) { o->err = L"There is not enough free disk space to unpack this sheet."; return 0; }
    o->flushed += o->s.n; o->s.n = 0; return 1;
}
/* Adds one CSV field, quoted only when needed. */
static int put_csv(Str *o, const char *p, size_t n) {
    size_t i = 0;
    while (i < n && p[i] != ',' && p[i] != '"' && p[i] != '\n' && p[i] != '\r') i++;
    if (i == n) return put(o, p, n);
    if (!room(o, n * 2 + 2)) return 0;
    char *d = o->b + o->n; *d++ = '"';
    for (i = 0; i < n; i++) { if (p[i] == '"') *d++ = '"'; *d++ = p[i]; }
    *d++ = '"'; o->n = d - o->b; return 1;
}

/* ---------- shared strings: kept in memory, already in CSV form ---------- */
static int strings_load(Xlsx *w, Prog *pr) {
    Entry *e = entry(w, w->sstName); Xml x; Tok k; int t, cap = 0, ph = 0, in = 0, ok = 0; Str s = {0}, a = {0}, b = {0}; u64 at = 0; const wchar_t *er = NULL;
    if (w->sstReady || !e) { w->sstReady = 1; return 1; }
    if (!xml_open(&x, w, e, 1, pr)) { strings_free(w); return 0; }
    if (!put(&b, (char *)&at, 8)) er = NOMEM;
    while (!er && (t = xml_next(&x, &k))) {
        if (t != 1) { if (cap && !ph && !decode(&s, k.t, k.tn, t == 3, 1)) er = NOMEM; continue; }
        if (IS(k, "t")) cap = in && !k.close && !k.self;
        else if (IS(k, "rPh")) ph = !k.close && !k.self;
        else if (IS(k, "si")) {
            in = !k.close && !k.self;
            if (in) { s.n = 0; ph = cap = 0; continue; }
            if (k.self) s.n = 0;
            size_t n0 = a.n;
            if (!put_csv(&a, s.b, s.n)) { er = NOMEM; break; }
            at += a.n - n0; w->nstr++;
            if (!put(&b, (char *)&at, 8)) { er = NOMEM; break; }
            if (pr->cancel) break;
        }
    }
    if (!er) er = x.z.err;
    xml_close(&x);
    if (s.b) SecureZeroMemory(s.b, s.cap);
    free(s.b); w->sp = a.b; w->sn = a.cap; w->op = (u64 *)b.b; ok = !er && !pr->cancel;
    if (!ok) { strings_free(w); return er ? fail(pr, er) : 0; }
    w->sstReady = 1; return 1;
}

/* ---------- cell values ---------- */
/* Excel writes 4.3 as 4.2999999999999998. Shortest text that is still exactly the same number. */
static int number_text(const char *p, size_t n, char *o) {
    size_t dig = 0; int e = 0;
    for (size_t i = 0; i < n; i++) { dig += (u8)(p[i] - '0') < 10; e |= (p[i] | 32) == 'e'; }
    if ((dig <= 15 && !e) || n > 60 || !n) return 0;
    char t[64], *z; memcpy(t, p, n); t[n] = 0;
    double v = strtod(t, &z); if (*z) return 0;
    if (v > -1e18 && v < 1e18 && v == (double)(long long)v) return sprintf(o, "%lld", (long long)v);   /* long IDs keep their digits */
    for (int d = 15; d <= 17; d++) { int k = sprintf(o, "%.*g", d, v); if (strtod(o, NULL) == v) return k; }
    return 0;
}
static int date_text(const char *p, size_t n, int kind, int d1904, char *o) {
    char t[64], *z; if (!n || n > 60) return 0;
    memcpy(t, p, n); t[n] = 0;
    double v = strtod(t, &z); if (*z || !(v >= 0 && v < 2958466)) return 0;
    u64 ms = (u64)(v * 86400000.0 + 0.5), day = ms / 86400000; u32 f = (u32)(ms % 86400000), s = f / 1000; int k = 0;
    if (!(kind & 1) && (day == 0 || (kind & 4))) {
        k = sprintf(o, "%02llu:%02u:%02u", (day * 24) + s / 3600, s / 60 % 60, s % 60);
    } else {
        if (d1904) day += 1462;
        if (day == 60) k = sprintf(o, "1900-02-29");                      /* Excel's imaginary leap day */
        else {
            long long g = (long long)day - 25569 + (day < 60) + 719468, era = g / 146097; u32 doe = (u32)(g - era * 146097);
            u32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
            u32 d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9; long long y = yoe + era * 400 + (m <= 2);
            k = sprintf(o, "%04lld-%02u-%02u", y, m, d);
        }
        if (!(kind & 2) && !f) return k;
        k += sprintf(o + k, " %02u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
    }
    if (f % 1000) k += sprintf(o + k, ".%03u", f % 1000);
    return k;
}

/* ---------- one sheet -> temporary CSV ---------- */
Csv *xlsx_begin(Xlsx *w, int header, Prog *pr) {
    File *h = temp_new(); (void)w;
    if (!h) { fail(pr, L"A temporary file could not be created."); return NULL; }
    return csv_begin(h, header, pr);                                      /* takes over h */
}
typedef struct { Csv *c; Sink o; u64 *pend; int np; u64 rows; int width, col, open; u32 rowno, last; } Rows;

static int rows_flush(Rows *r) {                                          /* write first, then show the rows */
    if (!sink_flush(&r->o)) return 0;
    for (int i = 0; i < r->np; i++) if (!csv_add_block(r->c, r->pend[i])) { r->o.err = NOMEM; return 0; }
    r->np = 0; if (r->width > r->c->ncols) r->c->ncols = r->width;
    if (r->o.limit < (4u << 20)) r->o.limit *= 2;
    return 1;
}
static int line_begin(Rows *r) {
    if (r->rows % BLOCK_ROWS == 0) {
        if (r->np == 4096 && !rows_flush(r)) return 0;
        r->pend[r->np++] = r->o.flushed + r->o.s.n;
    }
    r->rows++; return 1;
}
static int cell_out(Rows *r, int col, const char *p, size_t n, int escaped) {
    Str *s = &r->o.s;
    if (!n) return 1;
    if (!r->open) {
        if (r->last) for (u32 i = r->last + 1; i < r->rowno; i++) {        /* keep blank rows between data */
            if (!line_begin(r) || !put(s, "\n", 1)) return 0;
            if (s->n >= r->o.limit && !rows_flush(r)) return 0;
        }
        if (!line_begin(r)) return 0;
        r->open = 1; r->col = 0;
    }
    if (!room(s, (size_t)(col - r->col) + 1)) return 0;
    while (r->col < col) { s->b[s->n++] = ','; r->col++; }
    return escaped ? put(s, p, n) : put_csv(s, p, n);
}
static int row_out(Rows *r) {
    if (!r->open) return 1;
    if (r->col + 1 > r->width) r->width = r->col + 1;
    Str *s = &r->o.s; if (!room(s, (size_t)(r->width - r->col) + 1)) return 0;
    while (r->col + 1 < r->width) { s->b[s->n++] = ','; r->col++; }
    s->b[s->n++] = '\n'; r->open = 0; r->last = r->rowno;
    return s->n < r->o.limit || rows_flush(r);
}
static int value_out(Xlsx *w, Rows *r, int type, int style, int col, const char *p, size_t n) {
    char tmp[80]; int k = 0, ok;
    if (type == 0) {
        int kind = style < w->nstyle ? w->style[style] : 0;
        if (kind) k = date_text(p, n, kind, w->d1904, tmp);
        if (!k) k = number_text(p, n, tmp);
        ok = k ? cell_out(r, col, tmp, k, 1) : cell_out(r, col, p, n, 0);
    } else if (type == 's') {
        u64 i = 0; size_t j = 0; while (j < n && p[j] >= '0' && p[j] <= '9' && i < (1ull << 40)) i = i * 10 + p[j++] - '0';
        if (!j || i >= w->nstr) { r->o.err = DAMAGED; return 0; }
        ok = cell_out(r, col, w->sp ? w->sp + w->op[i] : "", (size_t)(w->op[i + 1] - w->op[i]), 1);
    } else if (type == 'b') ok = cell_out(r, col, *p == '1' ? "TRUE" : "FALSE", *p == '1' ? 4 : 5, 1);
    else ok = cell_out(r, col, p, n, 0);
    if (!ok && !r->o.err) r->o.err = NOMEM;
    return ok;
}
int xlsx_load(Xlsx *w, int sheet, Csv *c, Prog *pr) {
    Entry *e = sheet >= 0 && sheet < w->ns ? entry(w, w->sh[sheet].target) : NULL, *se = entry(w, w->sstName);
    Xml x; Tok k; int t, cap = 0, ph = 0, incell = 0, col = -1, next = 0, type = 0, style = 0, data = 0, ok = 0; u32 rowno = 0;
    Str v = {0}; Rows r = { .c = c }; const wchar_t *er = NULL;
    if (!e) return fail(pr, DAMAGED);
    InterlockedExchange64(&pr->total, e->csize + (w->sstReady || !se ? 0 : se->csize) + 1);
    if (!strings_load(w, pr)) return 0;
    if (!xml_open(&x, w, e, 1, pr)) return 0;
    r.o.h = c->file; r.o.limit = 64 << 10; r.pend = malloc(4096 * sizeof *r.pend);
    if (!r.pend || !put(&r.o.s, "\xEF\xBB\xBF", 3)) er = NOMEM;            /* UTF-8 mark, so exports open correctly in Excel */
#define TRY(z) do { if (!(z)) { er = r.o.err ? r.o.err : NOMEM; goto done; } } while (0)
    while (!er && (t = xml_next(&x, &k))) {
        if (t != 1) { if (cap && !ph) TRY(decode(&v, k.t, k.tn, t == 3, type != 0)); continue; }
        if (!data) { if (IS(k, "sheetData") && !k.close) data = !k.self; continue; }
        const char *a, *q; u32 al, ql;
        if (IS(k, "v") || IS(k, "t")) cap = incell && !k.close && !k.self;
        else if (IS(k, "c")) {
            if (!k.close) {
                col = next; type = 0; style = 0; v.n = 0; cap = ph = 0; incell = !k.self;
                while (attr(&k.a, k.ae, &a, &al, &q, &ql)) {
                    if (al != 1) continue;
                    if (*a == 'r') { int n = 0; for (u32 i = 0; i < ql && ((q[i] | 32) >= 'a' && (q[i] | 32) <= 'z') && n <= MAX_COL; i++) n = n * 26 + (q[i] | 32) - 'a' + 1; if (n) col = n - 1; }
                    else if (*a == 's') style = to_int(q, ql);
                    else if (*a == 't') type = ql == 1 ? *q : ql == 3 ? 'S' : 'I';   /* n s b e d, str, inlineStr */
                }
                if (type == 'n') type = 0;
                if (col >= MAX_COL || col < next) { er = DAMAGED; break; }
                next = col + 1;
                if (incell && (type == 0 || type == 's') && x.e - x.p > 11 && !memcmp(x.p, "<v>", 3)) {
                    /* nearly every cell is just <v>123</v></c>: take it straight from the buffer */
                    const char *p = x.p + 3, *z = p, *lim = x.e - 8;
                    while (z < lim && *z != '<' && *z != '&') z++;
                    if (z < lim && !memcmp(z, "</v></c>", 8)) {
                        r.rowno = rowno; incell = 0; x.p = z + 8;
                        if (z > p && !value_out(w, &r, type, style, col, p, z - p)) { er = r.o.err; goto done; }
                    }
                }
                continue;
            }
            if (!incell) continue;
            incell = 0;
            if (!v.n) continue;
            r.rowno = rowno;
            if (type == 'd') for (size_t i = 0; i < v.n; i++) if (v.b[i] == 'T') v.b[i] = ' ';
            if (!value_out(w, &r, type, style, col, v.b, v.n)) { er = r.o.err; goto done; }
        } else if (IS(k, "row")) {
            TRY(row_out(&r));
            if (pr->cancel) break;
            if (!k.close) {
                u32 n = rowno + 1; next = 0; incell = 0;
                while (attr(&k.a, k.ae, &a, &al, &q, &ql)) if (al == 1 && *a == 'r') n = to_int(q, ql);
                if (n <= rowno || n > (1u << 24)) { er = DAMAGED; break; }
                rowno = n;
            }
        } else if (IS(k, "rPh")) ph = !k.close && !k.self;
        else if (IS(k, "sheetData")) { TRY(row_out(&r)); data = 2; break; }
    }
    if (!er && data == 2) while (!pr->cancel) { x.p = x.e; if (!xml_more(&x)) break; }   /* finish, so the checksum is verified */
    if (!er) er = x.z.err;
    if (!er && !pr->cancel && data == 1) er = DAMAGED;
    if (!er && !pr->cancel) { TRY(rows_flush(&r)); csv_finish(c, r.o.flushed, r.rows, r.width); ok = 1; }
done:
    xml_close(&x); free(v.b); free(r.o.s.b); free(r.pend);
    return ok ? 1 : er ? fail(pr, er) : 0;
}
