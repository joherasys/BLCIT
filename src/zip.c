#include "zip.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const wchar_t *DAMAGED = L"This compressed file is damaged or incomplete.";
static const wchar_t *NOMEM = L"Out of memory.";
static const wchar_t *FULL = L"Writing to the vault failed. The disk may be full.";
static int fail(Prog *pr, const wchar_t *m) {
    if (InterlockedCompareExchange(&pr->failed, 1, 0) == 0) lstrcpynW(pr->err, m, 400);
    return 0;
}
static u32 g16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 g32(const u8 *p) { return g16(p) | g16(p + 2) << 16; }
static u64 g64(const u8 *p) { return g32(p) | (u64)g32(p + 4) << 32; }

/* ---------- CRC-32, 8 bytes at a time ---------- */
static u32 T[8][256]; static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK crc_init(PINIT_ONCE o, PVOID a, PVOID *b) {
    (void)o; (void)a; (void)b;
    for (u32 i = 0; i < 256; i++) { u32 c = i; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1))); T[0][i] = c; }
    for (u32 i = 0; i < 256; i++) for (int k = 1; k < 8; k++) T[k][i] = T[k - 1][i] >> 8 ^ T[0][T[k - 1][i] & 255];
    return TRUE;
}
u32 crc32_add(u32 c, const void *q, size_t n) {
    const u8 *p = q; InitOnceExecuteOnce(&once, crc_init, NULL, NULL); c = ~c;
    for (; n >= 8; n -= 8, p += 8) {
        u32 a, b; memcpy(&a, p, 4); memcpy(&b, p + 4, 4); a ^= c;
        c = T[7][a & 255] ^ T[6][a >> 8 & 255] ^ T[5][a >> 16 & 255] ^ T[4][a >> 24] ^ T[3][b & 255] ^ T[2][b >> 8 & 255] ^ T[1][b >> 16 & 255] ^ T[0][b >> 24];
    }
    while (n--) c = c >> 8 ^ T[0][(c ^ *p++) & 255];
    return ~c;
}

/* ---------- tables both directions use ---------- */
static const u16 lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const u8 lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const u16 dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const u8 dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
static const u8 ord[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
static u32 rev(u32 c, int l) { u32 r = 0; while (l--) { r = r << 1 | (c & 1); c >>= 1; } return r; }

/* ---------- deflate ---------- */
#define WIN 32768
#define BLK 65535                     /* plain bytes per block, so one block can always be stored as is */
#define HBITS 15
struct Defl {
    Put put; void *ctx; int bad;
    u8 b[WIN + BLK + 300]; u32 have, start;                              /* b[start-WIN..start) is history, b[start..have) waits */
    int head[1 << HBITS]; int prev[WIN + BLK + 300];
    u32 tok[BLK + 8]; int nt; u32 lf[288], df[30];
    u64 bits; int nb; u8 out[65536 + 64]; size_t no;
};
static void bput(Defl *d, u32 v, int n) {
    d->bits |= (u64)v << d->nb; d->nb += n;
    while (d->nb >= 8) { d->out[d->no++] = (u8)d->bits; d->bits >>= 8; d->nb -= 8; if (d->no >= 65536) { if (!d->bad && !d->put(d->ctx, d->out, d->no)) d->bad = 1; d->no = 0; } }
}
typedef struct { u32 f; int s; } Sym;
static int by_freq(const void *a, const void *b) { const Sym *x = a, *y = b; return x->f != y->f ? (x->f < y->f ? -1 : 1) : x->s - y->s; }
/* Huffman code lengths no longer than max (in-place method of Moffat and Katajainen, then a length limit). */
static void lengths(const u32 *f, int n, int max, u8 *len) {
    Sym s[288]; u32 a[288]; int k = 0, num[64] = {0}; memset(len, 0, n);
    for (int i = 0; i < n; i++) if (f[i]) { s[k].f = f[i]; s[k++].s = i; }
    if (!k) return;
    if (k == 1) { len[s[0].s] = 1; return; }
    qsort(s, k, sizeof *s, by_freq); for (int i = 0; i < k; i++) a[i] = s[i].f;
    int root = 0, leaf = 2, next; a[0] += a[1];
    for (next = 1; next < k - 1; next++) {
        if (leaf >= k || a[root] < a[leaf]) { a[next] = a[root]; a[root++] = next; } else a[next] = a[leaf++];
        if (leaf >= k || (root < next && a[root] < a[leaf])) { a[next] += a[root]; a[root++] = next; } else a[next] += a[leaf++];
    }
    a[k - 2] = 0; for (next = k - 3; next >= 0; next--) a[next] = a[a[next]] + 1;
    int avail = 1, u = 0, dep = 0; root = k - 2; next = k - 1;
    while (avail > 0) { while (root >= 0 && (int)a[root] == dep) { u++; root--; } while (avail > u) { a[next--] = dep; avail--; } avail = 2 * u; dep++; u = 0; }
    for (int i = 0; i < k; i++) num[a[i] > 63 ? 63 : a[i]]++;
    for (int i = max + 1; i < 64; i++) { num[max] += num[i]; num[i] = 0; }
    u32 tot = 0; for (int i = max; i > 0; i--) tot += (u32)num[i] << (max - i);
    while (tot > 1u << max) { num[max]--; for (int i = max - 1; i > 0; i--) if (num[i]) { num[i]--; num[i + 1] += 2; break; } tot--; }
    for (int l = 1, j = k; l <= max; l++) for (int i = num[l]; i > 0; i--) len[s[--j].s] = (u8)l;    /* the most frequent get the shortest */
}
static void codes_of(const u8 *len, int n, u16 *c) {
    int cnt[17] = {0}; u32 nx[17], v = 0; for (int i = 0; i < n; i++) cnt[len[i]]++;
    cnt[0] = 0; for (int i = 1; i <= 16; i++) { v = (v + cnt[i - 1]) << 1; nx[i] = v; }
    for (int i = 0; i < n; i++) c[i] = len[i] ? (u16)rev(nx[len[i]]++, len[i]) : 0;
}
static int lsym(int l) { int i = 28; while (lbase[i] > l) i--; return i; }
static int dsym(int v) { int i = 29; while (dbase[i] > v) i--; return i; }
static void block(Defl *d, int last) {
    u32 n = d->have - d->start; u8 ll[288], dl[30], all[320], cl[19]; u16 lc[288], dc[30], cc[19]; u32 cf[19] = {0}; int nl = 286, nd = 30, na, nr = 0, nc = 19; struct { u8 s, x, b; } r[320];
    d->lf[256] = 1; lengths(d->lf, 286, 15, ll); lengths(d->df, 30, 15, dl);
    int used = 0; for (int i = 0; i < 30; i++) used += dl[i] != 0;
    if (!used) dl[0] = 1;                                                /* at least one distance code, even if never used */
    while (nl > 257 && !ll[nl - 1]) nl--;
    while (nd > 1 && !dl[nd - 1]) nd--;
    memcpy(all, ll, nl); memcpy(all + nl, dl, nd); na = nl + nd;
    for (int i = 0, k; i < na; i += k) {
        for (k = 1; i + k < na && all[i + k] == all[i]; k++) {}
        if (!all[i] && k >= 3) { if (k > 138) k = 138; r[nr].s = k < 11 ? 17 : 18; r[nr].x = (u8)(k < 11 ? k - 3 : k - 11); r[nr].b = k < 11 ? 3 : 7; }
        else if (i && all[i] == all[i - 1] && k >= 3) { if (k > 6) k = 6; r[nr].s = 16; r[nr].x = (u8)(k - 3); r[nr].b = 2; }
        else { k = 1; r[nr].s = all[i]; r[nr].x = r[nr].b = 0; }
        cf[r[nr++].s]++;
    }
    lengths(cf, 19, 7, cl); while (nc > 4 && !cl[ord[nc - 1]]) nc--;
    u64 size = 17 + nc * 3; for (int i = 0; i < nr; i++) size += cl[r[i].s] + r[i].b;
    for (int i = 0; i < 286; i++) size += (u64)d->lf[i] * (ll[i] + (i > 256 ? lext[i - 257] : 0));
    for (int i = 0; i < 30; i++) size += (u64)d->df[i] * (dl[i] + dext[i]);
    if (size / 8 >= n + 4) {                                             /* photos, zips: storing is smaller */
        bput(d, last, 1); bput(d, 0, 2); if (d->nb) bput(d, 0, 8 - d->nb);
        bput(d, n, 16); bput(d, n ^ 0xFFFF, 16); for (u32 i = 0; i < n; i++) bput(d, d->b[d->start + i], 8);
    } else {
        codes_of(ll, 286, lc); codes_of(dl, 30, dc); codes_of(cl, 19, cc);
        bput(d, last, 1); bput(d, 2, 2); bput(d, nl - 257, 5); bput(d, nd - 1, 5); bput(d, nc - 4, 4);
        for (int i = 0; i < nc; i++) bput(d, cl[ord[i]], 3);
        for (int i = 0; i < nr; i++) { bput(d, cc[r[i].s], cl[r[i].s]); if (r[i].b) bput(d, r[i].x, r[i].b); }
        for (int i = 0; i < d->nt; i++) {
            u32 t = d->tok[i]; if (!(t >> 16)) { bput(d, lc[t], ll[t]); continue; }
            int l = t >> 16, v = (t & 0xFFFF) + 1, s = lsym(l), q = dsym(v);
            bput(d, lc[257 + s], ll[257 + s]); if (lext[s]) bput(d, l - lbase[s], lext[s]);
            bput(d, dc[q], dl[q]); if (dext[q]) bput(d, v - dbase[q], dext[q]);
        }
        bput(d, lc[256], ll[256]);
    }
    d->nt = 0; memset(d->lf, 0, sizeof d->lf); memset(d->df, 0, sizeof d->df);
}
static u32 hash3(const u8 *p) { return ((u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16) * 2654435761u >> (32 - HBITS); }
static int match(Defl *d, u32 i, int best, int *dist) {
    int c = d->head[hash3(d->b + i)], tries = 64, max = d->have - i < 258 ? (int)(d->have - i) : 258; const u8 *a = d->b + i;
    while (c >= 0 && tries-- && i - (u32)c <= WIN) {
        const u8 *z = d->b + c;
        if (best < max && z[best] == a[best] && z[0] == a[0]) { int l = 0; while (l < max && z[l] == a[l]) l++; if (l > best) { best = l; *dist = (int)(i - c); if (l == max || l >= 130) break; } }
        c = d->prev[c];
    }
    return best;
}
static void enter(Defl *d, u32 i) { if (i + 3 <= d->have) { u32 h = hash3(d->b + i); d->prev[i] = d->head[h]; d->head[h] = (int)i; } }
static void squeeze(Defl *d, int last) {                                 /* turns the waiting bytes into one block */
    u32 i = d->start, e = d->have; int pl = 0, pd = 0;                   /* pl: match found at i - 1, still undecided */
#define LIT(c) do { d->tok[d->nt++] = (c); d->lf[c]++; } while (0)
    while (i < e) {
        int l = 2, v = 0; if (e - i >= 3) l = match(d, i, pl > 2 ? pl : 2, &v);
        if (!v || (l == 3 && v > 8192)) l = 0;
        enter(d, i);
        if (pl && l <= pl) {                                             /* the earlier match was at least as good */
            d->tok[d->nt++] = (u32)pl << 16 | (u32)(pd - 1); d->lf[257 + lsym(pl)]++; d->df[dsym(pd)]++;
            u32 z = i - 1 + pl; for (i++; i < z; i++) enter(d, i);
            pl = 0; continue;
        }
        if (pl) LIT(d->b[i - 1]);
        if (l) { pl = l; pd = v; } else { pl = 0; LIT(d->b[i]); }
        i++;
    }
    if (pl) LIT(d->b[e - 1]);
    block(d, last);
    u32 cut = d->have > WIN ? d->have - WIN : 0;                         /* keep the last 32 KB as history */
    memmove(d->b, d->b + cut, d->have - cut); d->have -= cut; d->start = d->have;
    if (cut) {
        for (int k = 0; k < 1 << HBITS; k++) d->head[k] = d->head[k] >= (int)cut ? d->head[k] - (int)cut : -1;
        for (u32 k = 0; k < d->have; k++) { int p = d->prev[k + cut]; d->prev[k] = p >= (int)cut ? p - (int)cut : -1; }
    }
}
Defl *defl_new(Put put, void *ctx) { Defl *d = calloc(1, sizeof *d); if (d) { d->put = put; d->ctx = ctx; memset(d->head, 255, sizeof d->head); memset(d->prev, 255, sizeof d->prev); } return d; }
void defl_free(Defl *d) { if (d) { SecureZeroMemory(d, sizeof *d); free(d); } }
int defl_add(Defl *d, const u8 *p, size_t n) {
    while (n && !d->bad) {
        size_t k = BLK - (d->have - d->start); if (k > n) k = n;
        memcpy(d->b + d->have, p, k); d->have += (u32)k; p += k; n -= k;
        if (d->have - d->start == BLK) squeeze(d, 0);
    }
    return !d->bad;
}
int defl_end(Defl *d) {
    squeeze(d, 1); if (d->nb) bput(d, 0, 8 - d->nb);
    if (d->no && !d->bad && !d->put(d->ctx, d->out, d->no)) d->bad = 1;
    d->no = 0; return !d->bad;
}

/* ---------- inflate ---------- */
#define FAST 10
typedef struct { u16 fast[1 << FAST], cnt[16], sym[288]; } Huff;         /* fast: symbol << 4 | length */
static int fill(In *z, int need) {
    while (z->nb < need) {
        if (z->at == z->n) {
            if (z->eof) return 0;
            int k = z->get(z->gx, z->in, sizeof z->in); if (k <= 0) { z->eof = 1; return 0; }
            z->at = 0; z->n = k;
        }
        z->bits |= (u64)z->in[z->at++] << z->nb; z->nb += 8;
    }
    return 1;
}
static int take(In *z, int n, u32 *v) { if (!fill(z, n)) return 0; *v = (u32)(z->bits & ((1ull << n) - 1)); z->bits >>= n; z->nb -= n; return 1; }
static int huff(Huff *h, const u8 *len, int n, int lone) {               /* lone: a single short code is allowed */
    int left = 1, at[16]; u32 c = 0, nx[16]; memset(h, 0, sizeof *h);
    for (int i = 0; i < n; i++) h->cnt[len[i]]++;
    int total = n - h->cnt[0]; h->cnt[0] = 0;
    for (int i = 1; i < 16; i++) { left = left * 2 - h->cnt[i]; if (left < 0) return 0; }
    if (left && !(lone && total <= 1)) return 0;
    at[1] = 0; for (int i = 1; i < 15; i++) at[i + 1] = at[i] + h->cnt[i];
    for (int i = 0; i < n; i++) if (len[i]) h->sym[at[len[i]]++] = (u16)i;
    for (int i = 1; i < 16; i++) { c = (c + h->cnt[i - 1]) << 1; nx[i] = c; }
    for (int i = 0; i < n; i++) if (len[i]) { u32 r = rev(nx[len[i]]++, len[i]); if (len[i] <= FAST) for (; r < 1 << FAST; r += 1u << len[i]) h->fast[r] = (u16)(i << 4 | len[i]); }
    return 1;
}
static int sym(In *z, const Huff *h) {
    fill(z, 15); u32 f = h->fast[z->bits & ((1 << FAST) - 1)];
    if (f) { int l = f & 15; if (l > z->nb) return -1; z->bits >>= l; z->nb -= l; return f >> 4; }
    int code = 0, first = 0, idx = 0; u64 b = z->bits;
    for (int l = 1; l < 16 && l <= z->nb; l++) {
        code |= b & 1; b >>= 1; int c = h->cnt[l];
        if (code - c < first) { z->bits >>= l; z->nb -= l; return h->sym[idx + code - first]; }
        idx += c; first = (first + c) << 1; code <<= 1;
    }
    return -1;
}
int inflate(In *z, Put put, void *ctx) {
    enum { OBUF = 1 << 17 }; u8 *w = malloc(OBUF + 300), len[320]; Huff *l = malloc(2 * sizeof *l), *d = l + 1; u32 n = 0, v, last = 0; u64 total = 0; int res = 0;
    if (!w || !l) goto out;
#define ROOM() do { if (n >= OBUF) { if (!put(ctx, w + OBUF / 2, OBUF / 2)) { res = -1; goto out; } memmove(w, w + OBUF / 2, n - OBUF / 2); n -= OBUF / 2; } } while (0)
    /* the top half is handed over when full; the bottom half always holds what was handed over before it */
    n = OBUF / 2;
    while (!last) {
        u32 type; if (!take(z, 1, &last) || !take(z, 2, &type) || type == 3) goto out;
        if (!type) {
            u32 a, b; z->bits >>= z->nb & 7; z->nb &= ~7; if (!take(z, 16, &a) || !take(z, 16, &b) || (a ^ b) != 0xFFFF) goto out;
            total += a; while (a--) { if (!take(z, 8, &v)) goto out; w[n++] = (u8)v; ROOM(); }
            continue;
        }
        if (type == 1) { for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8; huff(l, len, 288, 0); memset(len, 5, 32); huff(d, len, 32, 0); }
        else {
            u32 a, b, c; if (!take(z, 5, &a) || !take(z, 5, &b) || !take(z, 4, &c)) goto out;
            int nl = a + 257, nd = b + 1; memset(len, 0, 19);
            for (u32 i = 0; i < c + 4; i++) { if (!take(z, 3, &v)) goto out; len[ord[i]] = (u8)v; }
            if (nl > 286 || nd > 30 || !huff(l, len, 19, 0)) goto out;
            for (int i = 0; i < nl + nd;) {
                int s = sym(z, l); u32 r; u8 p = 0; if (s < 0) goto out;
                if (s < 16) { len[i++] = (u8)s; continue; }
                if (s == 16) { if (!i || !take(z, 2, &r)) goto out; p = len[i - 1]; r += 3; }
                else if (s == 17) { if (!take(z, 3, &r)) goto out; r += 3; } else { if (!take(z, 7, &r)) goto out; r += 11; }
                if (i + (int)r > nl + nd) goto out;
                while (r--) len[i++] = p;
            }
            u8 dl[32]; memcpy(dl, len + nl, nd); if (!len[256] || !huff(l, len, nl, 1) || !huff(d, dl, nd, 1)) goto out;
        }
        for (;;) {
            int s = sym(z, l); if (s < 0) goto out;
            if (s < 256) { w[n++] = (u8)s; total++; ROOM(); continue; }
            if (s == 256) break;
            if ((s -= 257) > 28 || !take(z, lext[s], &v)) goto out;
            u32 k = lbase[s] + v; int q = sym(z, d); if (q < 0 || q > 29 || !take(z, dext[q], &v)) goto out;
            u32 dist = dbase[q] + v; if (dist > total) goto out;
            total += k; for (; k--; n++) w[n] = w[n - dist];
            ROOM();
        }
    }
    res = n == OBUF / 2 || put(ctx, w + OBUF / 2, n - OBUF / 2) ? 1 : -1;
out:
    if (w) SecureZeroMemory(w, OBUF);
    free(w); free(l); return res;
}

/* ---------- growable bytes ---------- */
typedef struct { u8 *b; size_t n, cap; int bad; } Bytes;
static void badd(Bytes *o, const void *p, size_t n) {
    if (o->bad) return;
    if (o->n + n > o->cap) { size_t c = (o->n + n) * 2 + 256; u8 *b = realloc(o->b, c); if (!b) { o->bad = 1; return; } o->b = b; o->cap = c; }
    memcpy(o->b + o->n, p, n); o->n += n;
}
static void b2(Bytes *o, u32 v) { u8 t[2] = { (u8)v, (u8)(v >> 8) }; badd(o, t, 2); }
static void b4(Bytes *o, u32 v) { b2(o, v & 0xFFFF); b2(o, v >> 16); }
static void b8(Bytes *o, u64 v) { b4(o, (u32)v); b4(o, (u32)(v >> 32)); }

/* ---------- making a .zip ---------- */
#define BIG 0xFFFFFFFFull
static int to_wr(void *w, const u8 *p, size_t n) { return wr_add(w, p, n); }
static u32 dos_time(u64 t) {
    FILETIME f = { (DWORD)t, (DWORD)(t >> 32) }, l; WORD d = 33, m = 0; FileTimeToLocalFileTime(&f, &l);
    if (!FileTimeToDosDateTime(&l, &d, &m)) { d = 33; m = 0; }
    return (u32)d << 16 | m;
}
int zip_make(Vault *v, const u8 (*ids)[16], int n, const wchar_t *name, Prog *pr, u8 id[16]) {
    Wr *w = wr_new(v); Bytes dir = {0}, h = {0}; u8 *b = malloc(1u << 20); int ok = w && b, cnt = 0; u64 all = 0, newest = 0;
    if (!ok) { wr_drop(w); free(b); return fail(pr, FULL); }
    for (int i = 0; i < n; i++) { Item x; if (vault_item(v, ids[i], &x)) { all += x.size; free(x.name); } }
    InterlockedExchange64(&pr->total, all + 1); InterlockedExchange64(&pr->done, 0);
    for (int i = 0; ok && i < n; i++) {
        Item x; if (!vault_item(v, ids[i], &x)) continue;
        char nm[1900]; int l = WideCharToMultiByte(CP_UTF8, 0, x.name, -1, nm, sizeof nm, NULL, NULL) - 1; free(x.name); if (l < 1) { ok = fail(pr, NOMEM); break; }
        File *f = vault_file(v, ids[i]); Io *io = io_open(f); u64 off = wr_size(w), size = f ? file_size(f) : 0, at = 0; u32 crc = 0, t = dos_time(x.modified); int big = size > 0xF0000000ull;
        if (!io) { file_free(f); ok = fail(pr, L"One of the files is missing from the vault folder."); break; }
        if (x.modified > newest) newest = x.modified;
        h.n = 0; b4(&h, 0x04034b50); b2(&h, big ? 45 : 20); b2(&h, 0x808); b2(&h, 8); b4(&h, t); b4(&h, 0);       /* sizes follow the data */
        b4(&h, big ? (u32)BIG : 0); b4(&h, big ? (u32)BIG : 0); b2(&h, l); b2(&h, big ? 20 : 0); badd(&h, nm, l);
        if (big) { b2(&h, 1); b2(&h, 16); b8(&h, 0); b8(&h, 0); }
        ok = !h.bad && wr_add(w, h.b, h.n); u64 start = wr_size(w); Defl *d = defl_new(to_wr, w); ok = ok && d; if (!ok) fail(pr, FULL);
        while (ok && at < size) {
            size_t k = size - at < (1u << 20) ? (size_t)(size - at) : 1u << 20;
            if (pr->cancel) ok = 0;
            else if (!io_read(io, at, b, k)) ok = fail(pr, L"One of the files is damaged in the vault and could not be decrypted.");
            else { crc = crc32_add(crc, b, k); if (!defl_add(d, b, k)) ok = fail(pr, FULL); }
            at += k; InterlockedExchangeAdd64(&pr->done, k);
        }
        if (ok && !defl_end(d)) ok = fail(pr, FULL);
        defl_free(d); io_close(io); file_free(f); if (!ok) break;
        u64 cs = wr_size(w) - start; h.n = 0; b4(&h, 0x08074b50); b4(&h, crc);
        if (big) { b8(&h, cs); b8(&h, size); } else { b4(&h, (u32)cs); b4(&h, (u32)size); }
        if (!wr_add(w, h.b, h.n)) { ok = fail(pr, FULL); break; }
        int wide = off >= BIG, xl = (big ? 16 : 0) + (wide ? 8 : 0);
        b4(&dir, 0x02014b50); b2(&dir, 45); b2(&dir, big || wide ? 45 : 20); b2(&dir, 0x808); b2(&dir, 8); b4(&dir, t); b4(&dir, crc);
        b4(&dir, big ? (u32)BIG : (u32)cs); b4(&dir, big ? (u32)BIG : (u32)size); b2(&dir, l); b2(&dir, xl ? xl + 4 : 0); b2(&dir, 0); b2(&dir, 0); b2(&dir, 0); b4(&dir, 0); b4(&dir, wide ? (u32)BIG : (u32)off);
        badd(&dir, nm, l); if (xl) { b2(&dir, 1); b2(&dir, xl); if (big) { b8(&dir, size); b8(&dir, cs); } if (wide) b8(&dir, off); }
        cnt++;
    }
    if (ok && !cnt) ok = fail(pr, L"There was nothing to compress.");
    if (ok) {
        u64 at = wr_size(w); int z = at >= BIG || dir.n >= BIG || cnt >= 0xFFFF; ok = !dir.bad && wr_add(w, dir.b, dir.n); h.n = 0;
        if (z) { b4(&h, 0x06064b50); b8(&h, 44); b2(&h, 45); b2(&h, 45); b4(&h, 0); b4(&h, 0); b8(&h, cnt); b8(&h, cnt); b8(&h, dir.n); b8(&h, at); b4(&h, 0x07064b50); b4(&h, 0); b8(&h, at + dir.n); b4(&h, 1); }
        b4(&h, 0x06054b50); b4(&h, 0); b2(&h, z ? 0xFFFF : cnt); b2(&h, z ? 0xFFFF : cnt); b4(&h, z ? (u32)BIG : (u32)dir.n); b4(&h, z ? (u32)BIG : (u32)at); b2(&h, 0);
        ok = ok && !h.bad && wr_add(w, h.b, h.n); if (!ok) fail(pr, FULL);
    }
    free(dir.b); free(h.b); SecureZeroMemory(b, 1u << 20); free(b);
    if (!ok) { wr_drop(w); return 0; }
    return wr_done(w, name, 0, NULL, 1, id) ? 1 : fail(pr, FULL);
}

/* ---------- opening archives ---------- */
static int ends(const wchar_t *s, const wchar_t *t) { size_t a = wcslen(s), b = wcslen(t); return a > b && !lstrcmpiW(s + a - b, t); }
int archive_kind(const wchar_t *n) {
    if (ends(n, L".zip")) return AR_ZIP;
    if (ends(n, L".tar.gz") || ends(n, L".tgz")) return AR_TGZ;
    return ends(n, L".gz") ? AR_GZ : ends(n, L".tar") ? AR_TAR : AR_NONE;
}
typedef struct { u8 (*id)[16]; int n, cap; } Ids;
typedef struct {
    Vault *v; Prog *pr; Ids got; const wchar_t *err; wchar_t base[700];  /* base: folder the files go into */
    Io *io; u64 at, end;                                                 /* source */
    Wr *w; u64 left; u32 crc; u64 out;                                   /* the file being written */
    u8 blk[512]; int nb; u64 pad; wchar_t nm[1300]; int zeros, kind, any; Bytes meta; char *longName, *paxName; u64 paxSize; int hasPax; u64 mtime;     /* tar */
} Ex;
static int get(void *c, u8 *p, size_t cap) {
    Ex *x = c; if (x->pr->cancel) return -1;
    size_t k = x->end - x->at < cap ? (size_t)(x->end - x->at) : cap; if (!k) return 0;
    if (!io_read(x->io, x->at, p, k)) { x->err = L"This file is damaged in the vault and could not be decrypted."; return -1; }
    x->at += k; InterlockedExchangeAdd64(&x->pr->done, k); return (int)k;
}
static int open_out(Ex *x) { x->crc = 0; x->out = 0; if (!(x->w = wr_new(x->v))) { x->err = FULL; return 0; } return 1; }
static int put_out(void *c, const u8 *p, size_t n) {
    Ex *x = c; if (x->pr->cancel) return 0;
    x->crc = crc32_add(x->crc, p, n); x->out += n; if (!wr_add(x->w, p, n)) { x->err = FULL; return 0; } return 1;
}
static int close_out(Ex *x, const wchar_t *name, u64 mtime) {
    wchar_t full[2048]; swprintf(full, 2048, L"%ls%ls%ls", x->base, x->base[0] ? L"/" : L"", name);
    if (x->got.n == x->got.cap) { int c = x->got.cap * 2 + 64; void *z = realloc(x->got.id, (size_t)c * 16); if (!z) { x->err = NOMEM; return 0; } x->got.id = z; x->got.cap = c; }
    Wr *w = x->w; x->w = NULL;
    if (!wr_done(w, full, mtime, NULL, 0, x->got.id[x->got.n])) { x->err = FULL; return 0; }
    x->got.n++; return 1;
}
static void wide_name(const char *p, int n, int utf, wchar_t *o, int cap) {
    int k = n ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, n, o, cap - 1) : 0;
    if (n && !k) k = MultiByteToWideChar(utf ? CP_ACP : 437, 0, p, n, o, cap - 1);
    o[k] = 0;
}
static u64 unix_time(u64 s) { return s && s < 0x3FFFFFFFFull ? s * 10000000 + 116444736000000000ull : 0; }

static int unzip(Ex *x) {
    u64 size = x->end; u32 n = size < 66000 ? (u32)size : 66000; u8 *t = malloc(n + 1), *d = NULL; In *in = malloc(sizeof *in); int ok = 0, i;
    if (!t || !in) { x->err = NOMEM; goto out; }
    if (n < 22 || !io_read(x->io, size - n, t, n)) goto out;
    for (i = (int)n - 22; i >= 0 && g32(t + i) != 0x06054b50; i--) {}
    if (i < 0) goto out;
    u64 cnt = g16(t + i + 10), len = g32(t + i + 12), off = g32(t + i + 16);
    if ((cnt == 0xFFFF || len == BIG || off == BIG) && i >= 20 && g32(t + i - 20) == 0x07064b50) {
        u8 z[56]; u64 at = g64(t + i - 12); if (at > size || size - at < 56 || !io_read(x->io, at, z, 56) || g32(z) != 0x06064b50) goto out;
        cnt = g64(z + 32); len = g64(z + 40); off = g64(z + 48);
    }
    if (len > (256u << 20) || off > size || size - off < len || cnt > len / 46 || !(d = malloc((size_t)len + 1)) || (len && !io_read(x->io, off, d, (size_t)len))) goto out;
    for (u64 p = 0; cnt--;) {
        if (len - p < 46 || g32(d + p) != 0x02014b50) goto out;
        const u8 *q = d + p; u32 nl = g16(q + 28), xl = g16(q + 30), cl = g16(q + 32), fl = g16(q + 8), me = g16(q + 10), crc = g32(q + 16); u64 cs = g32(q + 20), us = g32(q + 24), lo = g32(q + 42); u8 h[30]; wchar_t nm[1300];
        if (len - p - 46 < (u64)nl + xl + cl) goto out;
        for (u32 a = 0; a + 4 <= xl;) {
            const u8 *f = q + 46 + nl + a; u32 l = g16(f + 2), k = 4; if (a + 4 + l > xl) break;
            if (g16(f) == 1) { if (us == BIG && k + 8 <= l + 4) { us = g64(f + k); k += 8; } if (cs == BIG && k + 8 <= l + 4) { cs = g64(f + k); k += 8; } if (lo == BIG && k + 8 <= l + 4) lo = g64(f + k); }
            a += 4 + l;
        }
        p += 46 + (u64)nl + xl + cl;
        if (!nl || q[46 + nl - 1] == '/' || q[46 + nl - 1] == '\\') continue;     /* a folder */
        if (fl & 1) { x->err = L"This zip file is locked with a password, which BLCIT cannot open."; goto out; }
        if (me != 0 && me != 8) { x->err = L"This zip file uses a compression type that BLCIT cannot open."; goto out; }
        if (lo > size || size - lo < 30 || !io_read(x->io, lo, h, 30) || g32(h) != 0x04034b50) goto out;
        x->at = lo + 30 + g16(h + 26) + g16(h + 28); if (x->at > size || size - x->at < cs) goto out;
        x->end = x->at + cs; if (!open_out(x)) goto out;
        int good = 0;
        if (me == 8) { memset(in, 0, offsetof(In, in)); in->at = in->n = 0; in->bits = 0; in->nb = in->eof = 0; in->get = get; in->gx = x; good = inflate(in, put_out, x) == 1; }
        else { int k; while ((k = get(x, in->in, sizeof in->in)) > 0 && put_out(x, in->in, k)) {} good = k == 0; }
        x->end = size;
        if (!good || x->crc != crc || x->out != us) goto out;
        FILETIME a, b; u64 mt = 0; if (DosDateTimeToFileTime((WORD)g16(q + 14), (WORD)g16(q + 12), &a) && LocalFileTimeToFileTime(&a, &b)) mt = (u64)b.dwHighDateTime << 32 | b.dwLowDateTime;
        wide_name((char *)q + 46, nl, fl >> 11 & 1, nm, 1300); if (!close_out(x, nm, mt)) goto out;
    }
    ok = 1;
out:
    free(t); free(d); if (in) SecureZeroMemory(in, sizeof *in);
    free(in); return ok;
}

/* tar arrives as a stream of bytes, from the file itself or out of the .gz */
static u64 tar_num(const u8 *p, int n) {
    u64 v = 0; if (*p & 0x80) { v = *p & 0x7F; while (--n) v = v << 8 | *++p; return v; }
    while (n && *p == ' ') { p++; n--; }
    while (n-- && *p >= '0' && *p <= '7') v = v << 3 | (*p++ - '0');
    return v;
}
static void pax(Ex *x) {                                                 /* "27 path=some/name\n" records */
    char *p = (char *)x->meta.b, *e = p + x->meta.n;
    while (p < e) {
        char *z, *s = p; size_t l = strtoul(p, &z, 10); if (!l || *z != ' ' || l > (size_t)(e - s) || s[l - 1] != '\n') break;
        s[l - 1] = 0; z++;
        if (!strncmp(z, "path=", 5)) { free(x->paxName); x->paxName = _strdup(z + 5); }
        else if (!strncmp(z, "size=", 5)) { x->paxSize = strtoull(z + 5, NULL, 10); x->hasPax = 1; }
        p = s + l;
    }
}
static int tar_end(Ex *x) {                                              /* the current entry has all its bytes */
    int ok = 1;
    if (x->kind == 1) ok = close_out(x, x->nm, x->mtime);
    else if (x->kind == 2) { badd(&x->meta, "", 1); if (x->meta.bad) ok = 0; else { free(x->longName); x->longName = _strdup((char *)x->meta.b); } }
    else if (x->kind == 3) { badd(&x->meta, "", 1); if (x->meta.bad) ok = 0; else { x->meta.n--; pax(x); } }
    x->kind = 0; return ok;
}
static int tar_head(Ex *x) {
    u8 *h = x->blk; u32 sum = 0, i; for (i = 0; i < 512 && !h[i]; i++) {}
    if (i == 512) { x->zeros++; return 1; }
    if (x->zeros) return 1;                                              /* padding after the end */
    for (i = 0; i < 512; i++) sum += i >= 148 && i < 156 ? ' ' : h[i];
    if (sum != tar_num(h + 148, 8)) { x->err = DAMAGED; return 0; }
    char nm[260]; int ustar = !memcmp(h + 257, "ustar", 5) && h[262] != ' '; u64 size = tar_num(h + 124, 12); char t = (char)h[156]; x->any = 1;
    if (x->hasPax && t != 'x' && t != 'g') { size = x->paxSize; x->hasPax = 0; }
    x->left = size; x->pad = (512 - size % 512) % 512; x->mtime = unix_time(tar_num(h + 136, 12)); x->meta.n = 0;
    if (t == 'L' || t == 'x') { x->kind = t == 'L' ? 2 : 3; if (size > (1u << 20)) { x->err = DAMAGED; return 0; } }
    else if (t == '0' || !t || t == '7') {
        snprintf(nm, sizeof nm, ustar && h[345] ? "%.155s/%.100s" : "%.0s%.100s", ustar && h[345] ? (char *)h + 345 : "", (char *)h);
        const char *s = x->paxName ? x->paxName : x->longName ? x->longName : nm; int l = (int)strlen(s); if (l > 1200) l = 1200;
        wide_name(s, l, 1, x->nm, 1300); x->kind = l && s[l - 1] == '/' ? 4 : 1; if (x->kind == 1 && !open_out(x)) return 0;
    } else x->kind = 4;                                                  /* folders, links and devices are skipped */
    if (t != 'L' && t != 'x' && t != 'g') { free(x->longName); free(x->paxName); x->longName = x->paxName = NULL; }
    return x->left || tar_end(x);
}
static int put_tar(void *c, const u8 *p, size_t n) {
    Ex *x = c;
    while (n) {
        if (x->left) {
            size_t k = x->left < n ? (size_t)x->left : n;
            if (x->kind == 1) { if (!put_out(x, p, k)) return 0; } else if (x->kind == 2 || x->kind == 3) badd(&x->meta, p, k);
            else if (x->pr->cancel) return 0;
            p += k; n -= k; x->left -= k; if (!x->left && !tar_end(x)) return 0;
        } else if (x->pad) { size_t k = x->pad < n ? (size_t)x->pad : n; p += k; n -= k; x->pad -= k; }
        else { size_t k = 512 - x->nb; if (k > n) k = n; memcpy(x->blk + x->nb, p, k); x->nb += (int)k; p += k; n -= k; if (x->nb == 512) { x->nb = 0; if (!tar_head(x)) return 0; } }
    }
    return 1;
}
typedef struct { Ex *x; Put put; u32 crc, n; } Gz;
static int put_gz(void *c, const u8 *p, size_t n) { Gz *g = c; g->crc = crc32_add(g->crc, p, n); g->n += (u32)n; return g->put(g->x, p, n); }
static int gunzip(Ex *x, Put put) {                                      /* a .gz may hold several parts in a row */
    In *z = calloc(1, sizeof *z); u32 v, w, fl; int ok = 0, parts = 0; if (!z) { x->err = NOMEM; return 0; }
    z->get = get; z->gx = x;
    for (;;) {
        if (!take(z, 8, &v)) { ok = parts > 0 && !x->pr->cancel && !x->err; break; }
        if (parts && v == 0) continue;                                   /* zero padding at the end */
        if (v != 0x1F || !take(z, 8, &v) || v != 0x8B) { ok = parts > 0; break; }
        if (!take(z, 8, &v) || v != 8 || !take(z, 8, &fl) || !take(z, 24, &v) || !take(z, 24, &v)) break;
        if (fl & 4) { if (!take(z, 16, &v)) break; while (v--) if (!take(z, 8, &w)) goto out; }
        for (int k = 0; k < 2; k++) if (fl & (k ? 16 : 8)) do { if (!take(z, 8, &w)) goto out; } while (w);
        if (fl & 2 && !take(z, 16, &v)) break;
        Gz g = { x, put, 0, 0 }; if (inflate(z, put_gz, &g) != 1) break;
        z->bits >>= z->nb & 7; z->nb &= ~7;
        u32 a, b, c, d; if (!take(z, 16, &a) || !take(z, 16, &b) || !take(z, 16, &c) || !take(z, 16, &d) || (a | b << 16) != g.crc || (c | d << 16) != g.n) break;
        parts++;
    }
out:
    SecureZeroMemory(z, sizeof *z); free(z); return ok;
}
int archive_extract(Vault *v, const u8 id[16], Prog *pr, int *count) {
    Item it; Ex *x = calloc(1, sizeof *x); int ok = 0, kind; File *f; *count = 0;
    if (!x) return fail(pr, NOMEM);
    if (!vault_item(v, id, &it)) { free(x); return fail(pr, L"This file is no longer in the vault."); }
    f = vault_file(v, id); x->io = io_open(f); x->v = v; x->pr = pr; kind = archive_kind(it.name);
    if (x->io) {
        x->end = file_size(f); InterlockedExchange64(&pr->total, x->end + 1); InterlockedExchange64(&pr->done, 0);
        lstrcpynW(x->base, it.name, 600); wchar_t *dot = wcsrchr(x->base, '.'); if (dot) *dot = 0;                /* "notes.zip" goes into "notes" */
        if (kind == AR_TGZ && ends(x->base, L".tar")) x->base[wcslen(x->base) - 4] = 0;
        if (kind == AR_ZIP) ok = unzip(x);
        else if (kind == AR_GZ) {
            wchar_t nm[600]; lstrcpynW(nm, x->base, 600); x->base[0] = 0;
            ok = open_out(x) && gunzip(x, put_out) && close_out(x, nm, it.modified);
        } else if (kind == AR_TGZ) ok = gunzip(x, put_tar) && !x->kind && !x->nb && x->any;
        else { u8 *b = malloc(65536); int k = -1; if (b) { while ((k = get(x, b, 65536)) > 0 && put_tar(x, b, k)) {} SecureZeroMemory(b, 65536); } free(b); ok = k == 0 && !x->kind && !x->nb && x->any; }
        if (ok && x->got.n && !vault_save(v)) { ok = 0; x->err = FULL; }
        if (ok && !x->got.n) { ok = 0; x->err = L"This compressed file is empty."; }
    } else x->err = L"This file is missing from the vault folder.";
    if (x->w) wr_drop(x->w);
    if (!ok) { if (x->got.n) vault_delete(v, (const u8 (*)[16])x->got.id, x->got.n); if (!pr->cancel) fail(pr, x->err ? x->err : DAMAGED); } else *count = x->got.n;
    io_close(x->io); file_free(f); free(it.name); free(x->got.id); free(x->meta.b); free(x->longName); free(x->paxName); SecureZeroMemory(x, sizeof *x); free(x);
    return ok;
}
