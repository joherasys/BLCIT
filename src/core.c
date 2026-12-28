#include "core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <float.h>
#include <emmintrin.h>

/* ---------- small helpers ---------- */
static int fail(Prog *pr, const wchar_t *m) {
    if (InterlockedCompareExchange(&pr->failed, 1, 0) == 0) lstrcpynW(pr->err, m, 400);
    return 0;
}
static int stopped(Prog *pr) { return pr->cancel || pr->failed; }
static inline u8 low(u8 ch) { return (ch >= 'A' && ch <= 'Z') ? ch + 32 : ch; }

static int read_at(Io *h, u64 off, char *b, u32 n) { return !n || io_read(h, off, b, n); }
static int buf_need(Buf *s, size_t n) {
    if (s->cap >= n) return 1;
    size_t cap = n + n / 2 + 256;
    char *b = realloc(s->b, cap);
    if (!b) return 0;
    s->b = b; s->cap = cap; return 1;
}
static u64 mem_budget(void) {
    MEMORYSTATUSEX m = { sizeof m };
    GlobalMemoryStatusEx(&m);
    u64 b = m.ullAvailPhys / 10 * 6;
    return b < MEM_CAP ? b : MEM_CAP;
}
static int worker_count(void) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    int n = (int)si.dwNumberOfProcessors - 2;     /* leave the PC room to breathe */
    return n < 1 ? 1 : n > 16 ? 16 : n;
}
Io *csv_handle(Csv *c) { return io_open(c->file); }

/* ---------- row scanning: a quote is special only at the start of a field ---------- */
typedef struct { char delim, eol, prev; int quotes, inq, pend; } Scan;

static void scan_init(const Csv *c, Scan *s) {
    s->delim = c->delim; s->eol = c->eol; s->quotes = c->quotes;
    s->prev = c->eol; s->inq = s->pend = 0;
}
static const char *find2(const char *p, const char *e, char a, char b) {
    __m128i va = _mm_set1_epi8(a), vb = _mm_set1_epi8(b);
    while (e - p >= 16) {
        __m128i x = _mm_loadu_si128((const __m128i *)p);
        int m = _mm_movemask_epi8(_mm_or_si128(_mm_cmpeq_epi8(x, va), _mm_cmpeq_epi8(x, vb)));
        if (m) return p + __builtin_ctz(m);
        p += 16;
    }
    for (; p < e; p++) if (*p == a || *p == b) return p;
    return NULL;
}
/* Returns the byte after the next row end, or NULL if the buffer ran out (state is kept). */
static const char *next_eol(Scan *s, const char *p, const char *e) {
    const char *start = p;
    while (p < e) {
        if (s->inq) {
            if (s->pend) {
                s->pend = 0;
                if (*p == '"') { p++; continue; }
                s->inq = 0;
            } else {
                const char *q = memchr(p, '"', e - p);
                if (!q) break;
                p = q + 1; s->pend = 1;
                continue;
            }
        }
        const char *q = find2(p, e, s->eol, s->quotes ? '"' : s->eol);
        if (!q) break;
        if (*q == s->eol) { s->prev = s->eol; return q + 1; }
        char prev = q > start ? q[-1] : s->prev;
        if (prev == s->delim || prev == s->eol) s->inq = 1;
        p = q + 1;
    }
    if (e > start) s->prev = e[-1];
    return NULL;
}

/* ---------- fields ---------- */
int next_field(const Csv *c, const char **pp, const char *end, Field *f) {
    const char *p = *pp, d = c->delim;
    if (!p) return 0;
    f->p = p; f->raw = 0;
    if (c->quotes && p < end && *p == '"') {
        const char *q = p + 1; int esc = 0;
        for (;;) {
            q = q < end ? memchr(q, '"', end - q) : NULL;
            if (!q) { q = end; esc = 1; break; }
            if (q + 1 < end && q[1] == '"') { esc = 1; q += 2; continue; }
            q++; break;
        }
        if (!esc && (q == end || *q == d)) { f->p = p + 1; f->n = (u32)(q - p - 2); }
        else { while (q < end && *q != d) q++; f->n = (u32)(q - p); f->raw = 1; }
        *pp = q < end ? q + 1 : NULL;
        return 1;
    }
    const char *q = p;
    while (q < end && *q != d) q++;
    f->n = (u32)(q - p);
    *pp = q < end ? q + 1 : NULL;
    return 1;
}
const char *field_text(const Field *f, Buf *s, u32 *n) {
    if (!f->raw) { *n = f->n; return f->p; }
    if (!buf_need(s, (size_t)f->n + 1)) { *n = 0; return ""; }
    u32 i = 1, o = 0;
    while (i < f->n) {
        if (f->p[i] == '"') {
            if (i + 1 < f->n && f->p[i + 1] == '"') { s->b[o++] = '"'; i += 2; continue; }
            i++; break;
        }
        s->b[o++] = f->p[i++];
    }
    while (i < f->n) s->b[o++] = f->p[i++];
    *n = o; return s->b;
}
static int get_col(const Csv *c, const char *p, u32 n, int col, Field *f) {
    const char *e = p + n;
    for (int i = 0; next_field(c, &p, e, f); i++) if (i == col) return 1;
    f->p = ""; f->n = 0; f->raw = 0;
    return 0;
}

/* Accepts 12, -3.5, 1e6, $1,234.50 and surrounding spaces. */
int parse_num(const char *p, u32 n, double *out) {
    static const double p10[] = {1,1e1,1e2,1e3,1e4,1e5,1e6,1e7,1e8,1e9,1e10,1e11,1e12,1e13,1e14,1e15,
                                 1e16,1e17,1e18,1e19,1e20,1e21,1e22};
    const char *e = p + n;
    while (p < e && (*p == ' ' || *p == '\t')) p++;
    while (e > p && (e[-1] == ' ' || e[-1] == '\t')) e--;
    if (p == e || e - p > 60) return 0;
    char t[64]; int k = 0, neg = 0, dig = 0, sig = 0, frac = 0, ex = 0, comma = -1;
    u64 m = 0;
    if (*p == '-' || *p == '+') neg = *p++ == '-';
    if (p < e && *p == '$') p++;
    for (; p < e; p++) {
        if (*p >= '0' && *p <= '9') {
            t[k++] = *p; dig++;
            if (m || *p != '0') sig++;
            if (sig <= 18) m = m * 10 + (*p - '0');
            if (comma >= 0) comma++;
        } else if (*p == ',') {
            if (!dig || (comma < 0 && dig > 3) || (comma >= 0 && comma != 3)) return 0;
            comma = 0;
        } else break;
    }
    if (comma >= 0 && comma != 3) return 0;
    if (p < e && *p == '.') {
        t[k++] = *p++;
        for (; p < e && *p >= '0' && *p <= '9'; p++) {
            t[k++] = *p; dig++; frac++;
            if (m || *p != '0') sig++;
            if (sig <= 18) m = m * 10 + (*p - '0');
        }
    }
    if (!dig) return 0;
    if (p < e && (*p == 'e' || *p == 'E')) {
        t[k++] = *p++;
        int s = 0, ed = 0;
        if (p < e && (*p == '-' || *p == '+')) { s = *p == '-'; t[k++] = *p++; }
        for (; p < e && *p >= '0' && *p <= '9'; p++) { t[k++] = *p; ed++; if (ex < 9999) ex = ex * 10 + (*p - '0'); }
        if (!ed) return 0;
        if (s) ex = -ex;
    }
    if (p != e) return 0;
    int x = ex - frac; double v;
    if (sig <= 18 && m <= (1ull << 53) && x >= -22 && x <= 22)
        v = x < 0 ? (double)m / p10[-x] : (double)m * p10[x];
    else { t[k] = 0; v = strtod(t, NULL); }
    if (v > DBL_MAX) return 0;
    *out = neg ? 0.0 - v : v;
    return 1;
}
static int digits(const char *p, u32 n) { int d = 0; while (n--) { d += *p >= '0' && *p <= '9'; p++; } return d; }

/* ---------- open + detect ---------- */
Csv *csv_open(File *file, int delim, int quotes, int header, Prog *pr) {
    Csv *c = calloc(1, sizeof *c);
    if (!c) { fail(pr, L"Out of memory."); return NULL; }
    c->file = file_ref(file);
    c->quotes = quotes; c->header = header; c->eol = '\n';
    if (!(c->h = csv_handle(c))) { fail(pr, L"The file could not be opened."); csv_close(c); return NULL; }
    c->size = file_size(file);
    u32 n = c->size < (1u << 20) ? (u32)c->size : (1u << 20);
    char *b = malloc(n + 1);
    if (!b || !read_at(c->h, 0, b, n)) { free(b); fail(pr, L"The file could not be read."); csv_close(c); return NULL; }
    if (n >= 2 && (((u8)b[0] == 0xFF && (u8)b[1] == 0xFE) || ((u8)b[0] == 0xFE && (u8)b[1] == 0xFF))) {
        free(b); csv_close(c);
        fail(pr, L"This file is UTF-16 text, which the table view cannot read. Save it as UTF-8 first.");
        return NULL;
    }
    if (n >= 3 && !memcmp(b, "\xEF\xBB\xBF", 3)) c->bom = 3;
    if (!memchr(b, '\n', n) && memchr(b, '\r', n)) c->eol = '\r';

    const char *cand = ",;\t|"; long best = -1; char bd = ',';
    for (int i = 0; i < 4; i++) {
        if (delim && cand[i] != delim) continue;
        c->delim = cand[i];
        Scan s; scan_init(c, &s);
        const char *p = b + c->bom, *e = b + n, *q; int first = 0, same = 0, maxc = 0, rows = 0;
        while (rows < 1000 && p < e) {
            q = next_eol(&s, p, e);
            if (!q) { if (n < c->size && rows) break; q = e; }
            const char *r = p, *re = q; Field f; int k = 0;
            while (re > r && (re[-1] == '\n' || re[-1] == '\r')) re--;
            while (next_field(c, &r, re, &f)) k++;
            if (!rows) first = k;
            same += k == first; if (k > maxc) maxc = k;
            rows++; p = q;
        }
        long score = first > 1 ? 1000000L * same / (rows ? rows : 1) + first : 0;
        if (score > best) { best = score; bd = cand[i]; c->ncols = maxc; }
    }
    c->delim = delim == 1 ? 1 : bd; if (delim == 1) c->ncols = 1;
    if (c->ncols < 1) c->ncols = 1;
    u32 t = n;                                   /* is the text valid UTF-8? */
    if (n < c->size) while (t && b[t - 1] != c->eol) t--;
    if (t && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, b, t, NULL, 0)) c->ansi = 1;
    free(b);

    c->cpReserve = (c->size / BLOCK_ROWS + 2) * sizeof(u64);
    c->cp = VirtualAlloc(NULL, c->cpReserve, MEM_RESERVE, PAGE_READWRITE);
    if (!c->cp) { fail(pr, L"Out of memory."); csv_close(c); return NULL; }
    return c;
}
void csv_close(Csv *c) {
    if (!c) return;
    io_close(c->h); file_free(c->file);
    if (c->cp) VirtualFree(c->cp, 0, MEM_RELEASE);
    free(c);
}
int csv_add_block(Csv *c, u64 off) {
    u64 k = c->ncp;
    if ((k + 1) * 8 > c->cpCommit) {
        u64 add = 1u << 20; if (c->cpCommit + add > c->cpReserve) add = c->cpReserve - c->cpCommit;
        if (!add || !VirtualAlloc((char *)c->cp + c->cpCommit, add, MEM_COMMIT, PAGE_READWRITE)) return 0;
        c->cpCommit += add;
    }
    c->cp[k] = off; InterlockedExchange64(&c->ncp, k + 1);
    return 1;
}
Csv *csv_begin(File *scratch, int header, Prog *pr) {
    Csv *c = calloc(1, sizeof *c);
    if (!c) { file_free(scratch); fail(pr, L"Out of memory."); return NULL; }
    c->file = scratch; c->header = header; c->quotes = 1; c->delim = ','; c->eol = '\n'; c->bom = 3; c->ncols = 1;
    c->h = csv_handle(c); c->cpReserve = 513u << 20;   /* address space only: enough for 4.29 billion rows */
    c->cp = VirtualAlloc(NULL, c->cpReserve, MEM_RESERVE, PAGE_READWRITE);
    if (!c->h || !c->cp) { fail(pr, L"A temporary file could not be opened."); csv_close(c); return NULL; }
    return c;
}
void csv_finish(Csv *c, u64 size, u64 rows, int ncols) {
    c->size = size; if (ncols > c->ncols) c->ncols = ncols;
    InterlockedExchange64(&c->nrows, rows); InterlockedExchange(&c->indexed, 1);
}

/* ---------- index ---------- */
int csv_index(Csv *c, Prog *pr) {
    const u32 CH = 4u << 20;
    char *b = malloc(CH);
    Io *h = csv_handle(c);
    int ok = 0;
    u64 pos = c->bom, rows = 0, rowStart = c->bom;
    pr->total = c->size;
    if (!b || !h) { fail(pr, L"The file could not be read."); goto out; }
#define ADDCP(o) do { if (!csv_add_block(c, o)) { fail(pr, L"Out of memory."); goto out; } } while (0)
    if (c->size > c->bom) { rows = 1; ADDCP(c->bom); }
    Scan s; scan_init(c, &s);
    while (pos < c->size) {
        if (stopped(pr)) goto out;
        u32 n = c->size - pos < CH ? (u32)(c->size - pos) : CH;
        if (!read_at(h, pos, b, n)) { fail(pr, L"Reading the file failed partway through."); goto out; }
        const char *p = b, *e = b + n, *q;
        while ((q = next_eol(&s, p, e))) {
            u64 o = pos + (q - b);
            rowStart = o; p = q;
            if (o < c->size) {
                if (rows % BLOCK_ROWS == 0) ADDCP(o);
                rows++;
            }
        }
        pos += n;
        if (pos - rowStart > MAX_ROW_BYTES) {
            c->badQuote = s.inq; c->badRow = rows;
            fail(pr, L"One row is longer than 256 MB, so this does not look like a normal CSV file.");
            goto out;
        }
        if (rows >= 0xFFFFFFF0ull) { fail(pr, L"The file has more than 4.29 billion rows."); goto out; }
        InterlockedExchange64(&pr->done, pos);
    }
    if (s.inq && !s.pend) { c->badQuote = 1; c->badRow = rows; }
    InterlockedExchange64(&c->nrows, rows);
    InterlockedExchange(&c->indexed, 1);
    ok = 1;
out:
    io_close(h);
    free(b);
    return ok;
}
u64 csv_visible(Csv *c) {
    if (c->indexed) return c->nrows;
    LONG64 k = c->ncp;
    return k > 1 ? (u64)(k - 1) * BLOCK_ROWS : 0;
}

/* ---------- blocks (used by the screen) ---------- */
static u64 cp_end(Csv *c, u64 k) { return k + 1 < (u64)c->ncp ? c->cp[k + 1] : c->size; }

Block *block_load(Csv *c, Io *h, u64 k) {
    if (!h) return NULL;
    if (k * BLOCK_ROWS >= csv_visible(c)) return NULL;
    u64 a = c->cp[k], n = cp_end(c, k) - a;
    if (n > 0xFFFFFFF0ull) return NULL;
    Block *b = calloc(1, sizeof *b);
    if (!b || !(b->buf = malloc(n + 1)) || !read_at(h, a, b->buf, (u32)n)) { block_free(b); return NULL; }
    b->bytes = n;
    Scan s; scan_init(c, &s);
    const char *p = b->buf, *e = p + n;
    while (p < e && b->n < BLOCK_ROWS) {
        const char *q = next_eol(&s, p, e);
        if (!q) q = e;
        b->n++; b->off[b->n] = (u32)(q - b->buf); p = q;
    }
    return b;
}
void block_free(Block *b) { if (b) { free(b->buf); free(b); } }
static u32 trim_eol(const char *p, u32 n) {
    if (n && p[n - 1] == '\n') n--;
    if (n && p[n - 1] == '\r') n--;
    return n;
}
int row_of_block(Csv *c, Block *b, u32 i, const char **p, u32 *n) {
    (void)c;
    if (i >= b->n) return 0;
    *p = b->buf + b->off[i];
    *n = trim_eol(*p, b->off[i + 1] - b->off[i]);
    return 1;
}

/* ---------- parallel scan over all rows ---------- */
typedef struct Pool Pool;
typedef int (*RowFn)(void *ctx, int tid, u32 row, const char *p, u32 n, Buf *scratch); /* 0 = stop */
struct Pool { Csv *c; const u64 *bits; RowFn fn; void *ctx; Prog *pr; CRITICAL_SECTION cs; u64 next; volatile LONG tid; };

static DWORD WINAPI scan_thread(void *arg) {
    Pool *o = arg; Csv *c = o->c; Prog *pr = o->pr;
    int tid = InterlockedIncrement(&o->tid) - 1;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    Io *h = csv_handle(c);
    Buf in = {0}, scr = {0};
    if (!h) { fail(pr, L"The file could not be read."); return 0; }
    u64 ncp = c->ncp;
    while (!stopped(pr)) {
        EnterCriticalSection(&o->cs);
        u64 a = o->next, z = a;
        while (z < ncp && (z == a || cp_end(c, z) - c->cp[a] <= (4u << 20))) z++;
        o->next = z;
        LeaveCriticalSection(&o->cs);
        if (a >= ncp) break;
        u64 off = c->cp[a], n = cp_end(c, z - 1) - off;
        int any = !o->bits;
        for (u64 k = a; k < z && !any; k++) any = o->bits[k] != 0;
        if (any) {
            if (n > 0xFFFFFFF0ull || !buf_need(&in, n)) { fail(pr, L"Out of memory: some rows are too large."); break; }
            if (!read_at(h, off, in.b, (u32)n)) { fail(pr, L"Reading the file failed."); break; }
            Scan s; scan_init(c, &s);
            const char *p = in.b, *e = p + n; u64 r = a * BLOCK_ROWS;
            while (p < e) {
                const char *q = next_eol(&s, p, e);
                if (!q) q = e;
                if (r >= (u64)c->header && (!o->bits || (o->bits[r >> 6] >> (r & 63) & 1)))
                    if (!o->fn(o->ctx, tid, (u32)r, p, trim_eol(p, (u32)(q - p)), &scr)) {
                        fail(pr, L"Not enough memory for this. Filter to fewer rows first."); break;
                    }
                r++; p = q;
            }
        }
        InterlockedExchangeAdd64(&pr->done, n);
    }
    io_close(h); free(in.b); free(scr.b);
    return 0;
}
static int run_threads(LPTHREAD_START_ROUTINE f, void *arg, Prog *pr) {
    HANDLE t[16]; int n = worker_count(), k = 0;
    for (int i = 0; i < n; i++) if ((t[k] = CreateThread(NULL, 0, f, arg, 0, NULL))) k++;
    if (!k) return fail(pr, L"Windows could not start a worker thread.");
    WaitForMultipleObjects(k, t, TRUE, INFINITE);
    for (int i = 0; i < k; i++) CloseHandle(t[i]);
    return !stopped(pr);
}
static int scan_all(Csv *c, const u64 *bits, RowFn fn, void *ctx, Prog *pr) {
    Pool o = { .c = c, .bits = bits, .fn = fn, .ctx = ctx, .pr = pr };
    InterlockedExchange64(&pr->done, 0); InterlockedExchange64(&pr->total, c->size);
    InitializeCriticalSection(&o.cs);
    int ok = run_threads(scan_thread, &o, pr);
    DeleteCriticalSection(&o.cs);
    return ok;
}

/* ---------- filter ---------- */
void cond_set(Cond *k, int col, int op, const char *val, int len) {
    memset(k, 0, sizeof *k);
    k->col = col; k->op = op;
    if (len > (int)sizeof k->val) len = sizeof k->val;
    for (int i = 0; i < len; i++) k->val[i] = low(val[i]);
    k->len = len;
    k->isnum = parse_num(val, len, &k->num);
    /* IDs such as 007 or 20-digit numbers must match as text */
    if ((op == OP_EQ || op == OP_NE) && (digits(val, len) > 15 || (len > 1 && val[0] == '0' && val[1] != '.'))) k->isnum = 0;
}
static int ci_eq(const char *a, const char *lowb, u32 n) {
    for (u32 i = 0; i < n; i++) if (low(a[i]) != (u8)lowb[i]) return 0;
    return 1;
}
static int ci_find(const char *p, u32 n, const char *w, u32 m) {
    if (!m) return 1;
    if (n < m) return 0;
    char a = w[0], b = (a >= 'a' && a <= 'z') ? a - 32 : a;
    const char *e = p + n - m + 1;
    while (p < e && (p = find2(p, e, a, b))) { if (ci_eq(p, w, m)) return 1; p++; }
    return 0;
}
static int is_blank(const char *p, u32 n) { while (n--) if (*p != ' ' && *p != '\t') return 0; else p++; return 1; }
static int ci_cmp(const char *a, u32 n, const char *lb, u32 m) {
    for (u32 i = 0; i < n && i < m; i++) { int d = (int)low(a[i]) - (int)(u8)lb[i]; if (d) return d; }
    return n < m ? -1 : n > m;
}
static int cond_pos(const Cond *k, const char *p, u32 n) {   /* negative ops are inverted by the caller */
    double v; int d;
    switch (k->op) {
    case OP_CONTAINS: case OP_NOTCONTAINS: return ci_find(p, n, k->val, k->len);
    case OP_EQ: case OP_NE:
        if (n == (u32)k->len && ci_eq(p, k->val, n)) return 1;
        return k->isnum && parse_num(p, n, &v) && v == k->num;
    case OP_STARTS: return n >= (u32)k->len && ci_eq(p, k->val, k->len);
    case OP_BLANK: case OP_NOTBLANK: return is_blank(p, n);
    }
    if (is_blank(p, n)) return 0;
    if (k->isnum) { if (!parse_num(p, n, &v)) return 0; d = v < k->num ? -1 : v > k->num; }
    else d = ci_cmp(p, n, k->val, k->len);
    return k->op == OP_GT ? d > 0 : k->op == OP_GE ? d >= 0 : k->op == OP_LT ? d < 0 : d <= 0;
}
typedef struct { Csv *c; const Cond *k; int nk, any; u64 *bits; volatile LONG64 count; } FilterCtx;

static int filter_row(void *x, int tid, u32 row, const char *p, u32 n, Buf *scr) {
    FilterCtx *o = x; int res = !o->any; (void)tid;
    for (int i = 0; i < o->nk; i++) {
        const Cond *k = &o->k[i]; Field f; u32 m; int hit = 0;
        if (k->col >= 0) {
            get_col(o->c, p, n, k->col, &f);
            const char *t = field_text(&f, scr, &m);
            hit = cond_pos(k, t, m);
        } else {
            const char *q = p, *e = p + n;
            while (!hit && next_field(o->c, &q, e, &f)) { const char *t = field_text(&f, scr, &m); hit = cond_pos(k, t, m); }
        }
        if (k->op == OP_NOTCONTAINS || k->op == OP_NE || k->op == OP_NOTBLANK) hit = !hit;
        if (hit == o->any) { res = o->any; break; }
    }
    if (res) o->bits[row >> 6] |= 1ull << (row & 63);   /* each word belongs to one thread */
    return 1;
}
int csv_filter(Csv *c, const Cond *k, int nk, int any, Prog *pr, u64 **bits, u64 *count) {
    FilterCtx o = { .c = c, .k = k, .nk = nk, .any = any };
    o.bits = calloc(c->ncp + 1, 8);
    if (!o.bits) return fail(pr, L"Out of memory.");
    if (!scan_all(c, NULL, filter_row, &o, pr)) { free(o.bits); return 0; }
    u64 t = 0;
    for (LONG64 i = 0; i < c->ncp; i++) t += __builtin_popcountll(o.bits[i]);
    *bits = o.bits; *count = t;
    return 1;
}
u32 *csv_order(Csv *c, const u64 *bits, u64 count) {
    u32 *v = malloc((count + 1) * sizeof *v); u64 n = 0;
    if (!v) return NULL;
    for (LONG64 i = 0; i < c->ncp; i++)
        for (u64 w = bits[i]; w; w &= w - 1) v[n++] = (u32)(i * 64 + __builtin_ctzll(w));
    return v;
}

/* ---------- parallel in-place sort ---------- */
#define DEFINE_SORT(NAME, T, LESS) \
static void NAME##_heap(T *a, size_t n) { \
    for (size_t s = n / 2, e = n; e > 1;) { \
        if (s) s--; else { e--; T t = a[0]; a[0] = a[e]; a[e] = t; } \
        for (size_t r = s, k; (k = 2 * r + 1) < e; r = k) { \
            if (k + 1 < e && LESS(a[k], a[k + 1])) k++; \
            if (!LESS(a[r], a[k])) break; \
            T t = a[r]; a[r] = a[k]; a[k] = t; } } } \
static size_t NAME##_part(T *a, size_t n) { \
    T *x = a, *y = a + n / 2, *z = a + n - 1, t; \
    if (LESS(*y, *x)) { t = *x; *x = *y; *y = t; } \
    if (LESS(*z, *y)) { t = *z; *z = *y; *y = t; if (LESS(*y, *x)) { t = *x; *x = *y; *y = t; } } \
    T p = *y; size_t i = 0, j = n - 1; \
    for (;;) { \
        while (LESS(a[i], p)) i++; \
        while (LESS(p, a[j])) j--; \
        if (i >= j) return j + 1; \
        t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; } } \
static void NAME##_seq(T *a, size_t n, int depth) { \
    while (n > 24) { \
        if (!depth--) { NAME##_heap(a, n); return; } \
        size_t m = NAME##_part(a, n); \
        if (m < n - m) { NAME##_seq(a, m, depth); a += m; n -= m; } \
        else { NAME##_seq(a + m, n - m, depth); n = m; } } \
    for (size_t i = 1; i < n; i++) { T t = a[i]; size_t j = i; \
        while (j && LESS(t, a[j - 1])) { a[j] = a[j - 1]; j--; } a[j] = t; } } \
static DWORD WINAPI NAME##_thread(void *arg) { \
    SortPool *o = arg; Task k; \
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); \
    while (task_pop(o, &k)) { \
        T *a = (T *)o->base + k.a; size_t n = k.n; \
        while (n > 50000 && k.depth > 0 && !stopped(o->pr)) { \
            size_t m = NAME##_part(a, n); k.depth--; \
            if (!task_push(o, (size_t)(a - (T *)o->base) + m, n - m, k.depth)) NAME##_seq(a + m, n - m, k.depth); \
            n = m; } \
        if (!stopped(o->pr)) NAME##_seq(a, n, 64); \
        InterlockedExchangeAdd64(&o->pr->done, n); \
        task_done(o); } \
    return 0; } \
static int NAME(T *a, size_t n, Prog *pr) { return sort_run(NAME##_thread, a, n, pr); }

typedef struct { size_t a, n; int depth; } Task;
typedef struct { void *base; Prog *pr; CRITICAL_SECTION cs; CONDITION_VARIABLE cv; Task st[4096]; int top, busy; } SortPool;

static int task_pop(SortPool *o, Task *k) {
    EnterCriticalSection(&o->cs);
    while (!o->top && o->busy) SleepConditionVariableCS(&o->cv, &o->cs, INFINITE);
    int ok = o->top > 0;
    if (ok) { *k = o->st[--o->top]; o->busy++; }
    LeaveCriticalSection(&o->cs);
    return ok;
}
static int task_push(SortPool *o, size_t a, size_t n, int depth) {
    EnterCriticalSection(&o->cs);
    int ok = o->top < 4096;
    if (ok) o->st[o->top++] = (Task){ a, n, depth };
    LeaveCriticalSection(&o->cs);
    if (ok) WakeConditionVariable(&o->cv);
    return ok;
}
static void task_done(SortPool *o) {
    EnterCriticalSection(&o->cs);
    if (!--o->busy && !o->top) WakeAllConditionVariable(&o->cv);
    LeaveCriticalSection(&o->cs);
}
static int sort_run(LPTHREAD_START_ROUTINE f, void *a, size_t n, Prog *pr) {
    if (n < 2) return !stopped(pr);
    SortPool *o = calloc(1, sizeof *o);
    if (!o) return fail(pr, L"Out of memory.");
    o->base = a; o->pr = pr; o->st[o->top++] = (Task){ 0, n, 64 };
    InterlockedExchange64(&pr->done, 0); InterlockedExchange64(&pr->total, n);
    InitializeCriticalSection(&o->cs); InitializeConditionVariable(&o->cv);
    int ok = run_threads(f, o, pr);
    DeleteCriticalSection(&o->cs); free(o);
    return ok;
}

#pragma pack(push, 4)
typedef struct { u64 key; u32 row; } Ent;            /* 12 bytes per row */
#pragma pack(pop)
typedef struct { char *s; u32 row, grp; } Ref;       /* s -> u32 length, then bytes */

#define ENT_LESS(a, b) ((a).key < (b).key || ((a).key == (b).key && (a).row < (b).row))
#define REF_ROW(a, b) ((a).row < (b).row)
#define REF_GRP(a, b) ((a).grp < (b).grp)
static inline int ref_cmp(const Ref *a, const Ref *b) {
    u32 n, m; memcpy(&n, a->s, 4); memcpy(&m, b->s, 4);
    int d = memcmp(a->s + 4, b->s + 4, n < m ? n : m);
    return d ? d : n < m ? -1 : n > m;
}
static inline int ref_asc(const Ref *a, const Ref *b) {
    if (a->grp != b->grp) return a->grp < b->grp;
    int d = ref_cmp(a, b); return d ? d < 0 : a->row < b->row;
}
static inline int ref_desc(const Ref *a, const Ref *b) {
    if (a->grp != b->grp) return a->grp < b->grp;
    int d = ref_cmp(a, b); return d ? d > 0 : a->row < b->row;
}
#define REF_ASC(a, b) ref_asc(&(a), &(b))
#define REF_DESC(a, b) ref_desc(&(a), &(b))
DEFINE_SORT(sort_ent, Ent, ENT_LESS)
DEFINE_SORT(sort_row, Ref, REF_ROW)
DEFINE_SORT(sort_grp, Ref, REF_GRP)
DEFINE_SORT(sort_asc, Ref, REF_ASC)
DEFINE_SORT(sort_desc, Ref, REF_DESC)

/* ---------- gather: fetch text for a chosen set of rows in one pass ---------- */
typedef struct Chunk { struct Chunk *next; size_t used, cap; char b[]; } Chunk;
typedef struct {
    Csv *c; Ref *r; size_t n; int col; u32 skip, max;  /* col -1 = whole row */
    Chunk *ar[16]; volatile LONG64 bytes; u64 limit;
} Gather;

static char *arena(Gather *g, int tid, size_t n) {
    n = (n + 3) & ~(size_t)3;
    Chunk *k = g->ar[tid];
    if (!k || k->cap - k->used < n) {
        size_t cap = n > (1u << 20) ? n : (1u << 20);
        if ((u64)InterlockedExchangeAdd64(&g->bytes, cap) + cap > g->limit) return NULL;
        Chunk *z = malloc(sizeof *z + cap);
        if (!z) return NULL;
        z->next = k; z->used = 0; z->cap = cap; g->ar[tid] = k = z;
    }
    char *p = k->b + k->used; k->used += n; return p;
}
static void arena_free(Gather *g) {
    for (int i = 0; i < 16; i++) for (Chunk *k = g->ar[i], *z; k; k = z) { z = k->next; free(k); }
}
static int gather_row(void *x, int tid, u32 row, const char *p, u32 n, Buf *scr) {
    Gather *g = x; size_t a = 0, z = g->n;
    while (a < z) { size_t m = (a + z) / 2; if (g->r[m].row < row) a = m + 1; else z = m; }
    if (a == g->n || g->r[a].row != row) return 1;
    if (g->col >= 0) {
        Field f; get_col(g->c, p, n, g->col, &f);
        p = field_text(&f, scr, &n);
        if (n > g->skip) { p += g->skip; n -= g->skip; } else n = 0;
        if (n > g->max) n = g->max;
    }
    char *s = arena(g, tid, (size_t)n + 4);
    if (!s) return 0;
    memcpy(s, &n, 4);
    if (g->col >= 0) for (u32 i = 0; i < n; i++) s[4 + i] = low(p[i]);
    else memcpy(s + 4, p, n);
    g->r[a].s = s;
    return 1;
}
/* rows of r (sorted by row) as a bitmap, so the scan can skip everything else */
static int gather(Gather *g, Prog *pr) {
    u64 *bits = calloc(g->c->ncp + 1, 8);
    if (!bits) return fail(pr, L"Out of memory.");
    for (size_t i = 0; i < g->n; i++) bits[g->r[i].row >> 6] |= 1ull << (g->r[i].row & 63);
    int ok = scan_all(g->c, bits, gather_row, g, pr);
    free(bits);
    return ok;
}

/* ---------- sort by column ---------- */
typedef struct {
    Csv *c; const u64 *bits; const u32 *rank; Ent *e; int col, desc, numeric;
    struct { u64 tail, bad; char pad[48]; } t[16];
} SortCtx;

static int key_row(void *x, int tid, u32 row, const char *p, u32 n, Buf *scr) {
    SortCtx *o = x; Field f; u32 m; u64 key = ~0ull;
    get_col(o->c, p, n, o->col, &f);
    const char *s = field_text(&f, scr, &m);
    if (o->numeric) {
        double v;
        if (parse_num(s, m, &v)) {
            v += 0.0; memcpy(&key, &v, 8);
            key = key >> 63 ? ~key : key | 1ull << 63;
            if (o->desc) key = ~key;
        } else if (!is_blank(s, m)) o->t[tid].bad++;
    } else if (m) {
        key = 0;
        for (u32 i = 0; i < 8; i++) key = key << 8 | (i < m ? low(s[i]) : 0);
        if (o->desc) key = ~key;
        if (m > 8) o->t[tid].tail += (m - 8 < 4096 ? m - 8 : 4096) + 8;
    }
    u64 i = o->bits ? o->rank[row >> 6] + __builtin_popcountll(o->bits[row >> 6] & ((1ull << (row & 63)) - 1))
                    : row - (u64)o->c->header;
    o->e[i].key = key; o->e[i].row = row;
    return 1;
}
/* A column counts as numeric if at least 90% of a spread-out sample are numbers. */
static int guess_numeric(Csv *c, const u64 *bits, int col) {
    u32 num = 0, tot = 0, lng = 0; Buf scr = {0};
    for (int i = 0; i < 24; i++) {
        u64 k = (u64)c->ncp * i / 24;
        Block *b = block_load(c, c->h, k);
        if (!b) continue;
        for (u32 j = 0; j < b->n; j++) {
            const char *p, *s; u32 n, m; Field f; double v;
            if (k * 64 + j < (u64)c->header || (bits && !(bits[k] >> j & 1))) continue;
            row_of_block(c, b, j, &p, &n);
            get_col(c, p, n, col, &f); s = field_text(&f, &scr, &m);
            if (is_blank(s, m)) continue;
            tot++;
            if (parse_num(s, m, &v)) { num++; if (digits(s, m) > 17) lng++; }
        }
        block_free(b);
    }
    free(scr.b);
    return tot && num * 10 >= tot * 9 && !lng;
}
u32 *csv_sort(Csv *c, const u64 *bits, u64 count, int col, int desc, Prog *pr, SortInfo *si) {
    SortCtx *o = calloc(1, sizeof *o); u32 *rank = NULL, *out = NULL; Ref *r = NULL;
    Gather g = { .c = c, .col = col, .skip = 8 };
    u64 budget = mem_budget(), used = count * (sizeof(Ent) + sizeof(u32));
    memset(si, 0, sizeof *si);
    if (!o) { fail(pr, L"Out of memory."); return NULL; }
    if (used > budget) { fail(pr, L"Not enough free memory to sort this many rows. Close some programs, or filter to fewer rows first."); goto out; }
    o->c = c; o->bits = bits; o->col = col; o->desc = desc;
    o->numeric = si->numeric = guess_numeric(c, bits, col);
    o->e = malloc((count + 1) * sizeof(Ent));
    if (bits) {
        rank = malloc((c->ncp + 1) * sizeof *rank); u32 t = 0;
        if (rank) for (LONG64 i = 0; i < c->ncp; i++) { rank[i] = t; t += __builtin_popcountll(bits[i]); }
    }
    o->rank = rank;
    if (!o->e || (bits && !rank)) { fail(pr, L"Out of memory."); goto out; }
    if (!scan_all(c, bits, key_row, o, pr) || !sort_ent(o->e, count, pr)) goto out;
    u64 tail = 0;
    for (int i = 0; i < 16; i++) { si->nonNumeric += o->t[i].bad; tail += o->t[i].tail; }

    if (!o->numeric && tail) {           /* settle rows that share their first 8 bytes */
        Ent *e = o->e; u64 n = 0;
#define OPEN_GROUP(i) (e[i].key != ~0ull && ((desc ? ~e[i].key : e[i].key) & 0xFF))
        for (int pass = 0; pass < 2; pass++) {
            n = 0;
            for (u64 i = 0, j; i < count; i = j) {
                for (j = i + 1; j < count && e[j].key == e[i].key; j++);
                if (j - i < 2 || !OPEN_GROUP(i)) continue;
                if (pass) for (u64 k = i; k < j; k++) { r[n + k - i].s = NULL; r[n + k - i].row = e[k].row; r[n + k - i].grp = (u32)i; }
                n += j - i;
            }
            if (!n) break;
            if (!pass) {
                used += n * sizeof(Ref);
                if (used + n * 12 + (32u << 20) > budget) { fail(pr, L"Not enough free memory to sort this column. Close some programs, or filter to fewer rows first."); goto out; }
                r = malloc(n * sizeof *r);
                if (!r) { fail(pr, L"Out of memory."); goto out; }
            }
        }
        if (n) {
            u64 room = budget - used - (32u << 20);
            g.r = r; g.n = n; g.limit = budget - used; g.max = 4096;
            if (tail + n * 8 > room) { u64 m = room / n - 8; g.max = m < 4096 ? (u32)m : 4096; si->compared = g.max + 8; }
            if (!sort_row(r, n, pr) || !gather(&g, pr)) goto out;
            if (!(desc ? sort_desc(r, n, pr) : sort_asc(r, n, pr))) goto out;
            for (u64 i = 0, k = 0; i < n; i++) { k = i && r[i].grp == r[i - 1].grp ? k + 1 : 0; e[r[i].grp + k].row = r[i].row; }
        }
    }
    out = malloc((count + 1) * sizeof *out);
    if (!out) { fail(pr, L"Out of memory."); goto out; }
    for (u64 i = 0; i < count; i++) out[i] = o->e[i].row;
out:
    arena_free(&g); free(r); free(rank); if (o) free(o->e); free(o);
    return out;
}

/* ---------- totals ---------- */
typedef struct { u64 rows, blank, num; long double sum; double min, max; char pad[64]; } TotPart;
typedef struct { Csv *c; int col; TotPart t[16]; } TotCtx;

static int total_row(void *x, int tid, u32 row, const char *p, u32 n, Buf *scr) {
    TotCtx *o = x; TotPart *t = &o->t[tid]; Field f; u32 m; double v; (void)row;
    get_col(o->c, p, n, o->col, &f);
    const char *s = field_text(&f, scr, &m);
    t->rows++;
    if (is_blank(s, m)) t->blank++;
    else if (parse_num(s, m, &v)) {
        if (!t->num || v < t->min) t->min = v;
        if (!t->num || v > t->max) t->max = v;
        t->num++; t->sum += v;
    }
    return 1;
}
int csv_totals(Csv *c, const u64 *bits, int col, Prog *pr, Totals *t) {
    TotCtx *o = calloc(1, sizeof *o); long double sum = 0;
    memset(t, 0, sizeof *t);
    if (!o) return fail(pr, L"Out of memory.");
    o->c = c; o->col = col;
    int ok = scan_all(c, bits, total_row, o, pr);
    for (int i = 0; i < 16; i++) {
        TotPart *a = &o->t[i];
        t->rows += a->rows; t->blank += a->blank; sum += a->sum;
        if (a->num) {
            if (!t->numeric || a->min < t->min) t->min = a->min;
            if (!t->numeric || a->max > t->max) t->max = a->max;
            t->numeric += a->num;
        }
    }
    t->sum = (double)sum; free(o);
    return ok;
}

/* ---------- export ---------- */
typedef struct { Wr *w; char *b; size_t n; } Out;
#define OUT_CAP (4u << 20)
static int out_flush(Out *o) {
    if (!wr_add(o->w, o->b, o->n)) return 0;
    o->n = 0; return 1;
}
static int out_put(Out *o, const char *p, size_t n) {
    while (n) {
        size_t k = OUT_CAP - o->n; if (k > n) k = n;
        memcpy(o->b + o->n, p, k); o->n += k; p += k; n -= k;
        if (o->n == OUT_CAP && !out_flush(o)) return 0;
    }
    return 1;
}
/* Writes the rows into a new vault file. The caller finishes or drops it. */
int csv_export(Csv *c, const u64 *bits, const u32 *order, u64 n, int sorted, Wr *w, Prog *pr) {
    int ok = 0; Ref *r = NULL; Buf in = {0};
    const wchar_t *WR = L"Writing to the vault failed. The disk may be full.";
    Out o = { w, malloc(OUT_CAP), 0 };
    if (!o.b) { fail(pr, L"Out of memory."); goto out; }
    const char *nl = c->eol == '\r' ? "\r" : "\r\n"; size_t nll = strlen(nl);
    if (c->bom && !out_put(&o, "\xEF\xBB\xBF", 3)) { fail(pr, WR); goto out; }
    if (c->header && c->ncp) {
        Block *b = block_load(c, c->h, 0); const char *p; u32 m; int good = 0;
        if (b && row_of_block(c, b, 0, &p, &m)) good = out_put(&o, p, m) && out_put(&o, nl, nll);
        block_free(b);
        if (!good) { fail(pr, WR); goto out; }
    }
    if (!sorted) {
        InterlockedExchange64(&pr->done, 0); InterlockedExchange64(&pr->total, c->size);
        for (u64 a = 0, z; a < (u64)c->ncp; a = z) {
            if (stopped(pr)) goto out;
            for (z = a; z < (u64)c->ncp && (z == a || cp_end(c, z) - c->cp[a] <= (4u << 20)); z++);
            u64 len = cp_end(c, z - 1) - c->cp[a]; int any = !bits;
            for (u64 k = a; k < z && !any; k++) any = bits[k] != 0;
            if (any) {
                if (len > 0xFFFFFFF0ull || !buf_need(&in, len)) { fail(pr, L"Out of memory."); goto out; }
                if (!read_at(c->h, c->cp[a], in.b, (u32)len)) { fail(pr, L"Reading the file failed."); goto out; }
                Scan s; scan_init(c, &s);
                const char *p = in.b, *e = p + len, *q; u64 row = a * 64;
                for (; p < e; p = q, row++) {
                    if (!(q = next_eol(&s, p, e))) q = e;
                    if (row < (u64)c->header || (bits && !(bits[row >> 6] >> (row & 63) & 1))) continue;
                    if (!out_put(&o, p, trim_eol(p, (u32)(q - p))) || !out_put(&o, nl, nll)) { fail(pr, WR); goto out; }
                }
            }
            InterlockedExchangeAdd64(&pr->done, len);
        }
    } else {                             /* sorted: fetch big batches, one file pass per batch */
        u64 budget = mem_budget(), avg = c->size / (c->nrows ? c->nrows : 1) + 8;
        u64 batch = budget / 2 / (avg + sizeof(Ref));
        if (batch < 1000) batch = 1000;
        for (u64 a = 0; a < n;) {
            u64 m = n - a < batch ? n - a : batch;
            Gather g = { .c = c, .col = -1, .limit = budget };
            free(r); r = malloc(m * sizeof *r);
            if (!r) { fail(pr, L"Out of memory."); goto out; }
            for (u64 i = 0; i < m; i++) { r[i].s = NULL; r[i].row = order[a + i]; r[i].grp = (u32)i; }
            g.r = r; g.n = m;
            int good = sort_row(r, m, pr) && gather(&g, pr) && sort_grp(r, m, pr);
            if (!good && g.bytes > (LONG64)g.limit && !pr->cancel && batch > 1000) {   /* unusually long rows: smaller batch */
                arena_free(&g); batch /= 4; pr->failed = 0; pr->err[0] = 0; continue;
            }
            for (u64 i = 0; good && i < m; i++) {
                u32 len; memcpy(&len, r[i].s, 4);
                if (!out_put(&o, r[i].s + 4, len) || !out_put(&o, nl, nll)) { fail(pr, WR); good = 0; }
            }
            arena_free(&g);
            if (!good) goto out;
            a += m;
        }
    }
    if (!out_flush(&o)) { fail(pr, WR); goto out; }
    ok = 1;
out:
    free(o.b); free(in.b); free(r);
    return ok;
}
