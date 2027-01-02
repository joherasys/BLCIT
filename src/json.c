#include "json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <emmintrin.h>

#define CHUNK     (1u << 20)          /* source bytes converted at a time by one thread */
#define MAX_KEYS  1000                /* columns made from names; the rest share the _other column */
#define MAX_KIDS  500                 /* a nested object with more names than this stays in one cell */
#define MAX_FLAT  32                  /* objects nested deeper than this stay in one cell */
#define MAX_WALK  200
#define MAX_DEPTH (1u << 20)
#define MAX_CELL  (64u << 20)
#define MAX_TABLES 200
static const wchar_t *NOMEM = L"Out of memory.";
static const wchar_t *READERR = L"This file could not be decrypted. It may be damaged.";

static int fail(Prog *pr, const wchar_t *m) {
    if (InterlockedCompareExchange(&pr->failed, 1, 0) == 0) lstrcpynW(pr->err, m, 400);
    return 0;
}

/* ---------- growable bytes ---------- */
typedef struct { char *b; size_t n, cap; } Str;
static int room(Str *s, size_t add) {
    if (s->cap - s->n >= add) return 1;
    size_t c = (s->n + add) * 3 / 2 + 256; char *b = realloc(s->b, c);
    if (!b) return 0;
    s->b = b; s->cap = c; return 1;
}
static int put(Str *s, const char *p, size_t n) { if (!room(s, n)) return 0; if (n) memcpy(s->b + s->n, p, n); s->n += n; return 1; }
static int puts_(Str *s, const char *p) { return put(s, p, strlen(p)); }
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

/* ---------- text ---------- */
static int utf8(Str *s, u32 c) {
    char b[4]; int n;
    if (!c || (c >= 0xD800 && c < 0xE000) || c > 0x10FFFF) c = 0xFFFD;
    if (c < 0x80) { b[0] = (char)c; n = 1; }
    else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 63)); b[2] = (char)(0x80 | (c & 63)); n = 3; }
    else { b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 63)); b[2] = (char)(0x80 | (c >> 6 & 63)); b[3] = (char)(0x80 | (c & 63)); n = 4; }
    return put(s, b, n);
}
static int seq8(const u8 *p, const u8 *e) {                               /* length of a valid character, or 0 */
    u8 c = *p; int n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
    if (!n || e - p < n) return 0;
    for (int i = 1; i < n; i++) if ((p[i] & 0xC0) != 0x80) return 0;
    if ((c == 0xE0 && p[1] < 0xA0) || (c == 0xED && p[1] > 0x9F) || (c == 0xF0 && p[1] < 0x90) || (c == 0xF4 && p[1] > 0x8F)) return 0;
    return n;
}
static int valid8(const char *p, size_t n) {
    const u8 *q = (const u8 *)p, *e = q + n;
    while (q < e) { int k = seq8(q, e); if (!k) return 0; q += k; }
    return 1;
}
/* Bytes that are not UTF-8 are read as Western European, the usual cause. */
static int fix8(Str *s, size_t from) {
    if (valid8(s->b + from, s->n - from)) return 1;
    Str t = {0}; int ok = 1; const u8 *q = (u8 *)s->b + from, *e = (u8 *)s->b + s->n;
    while (ok && q < e) {
        int k = seq8(q, e); wchar_t w = 0xFFFD;
        if (k) { ok = put(&t, (char *)q, k); q += k; continue; }
        MultiByteToWideChar(1252, 0, (char *)q, 1, &w, 1); ok = utf8(&t, w); q++;
    }
    s->n = from; ok = ok && put(s, t.b, t.n); free(t.b); return ok;
}
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int hexn(const char *p, const char *e, int n, u32 *v) {
    *v = 0; if (e - p < n) return 0;
    while (n--) { int h = hexv(*p++); if (h < 0) return 0; *v = *v << 4 | h; }
    return 1;
}
/* Turns \n, \u00e9 and the like into the real characters. */
static int decode(Str *s, const char *p, size_t n) {
    const char *e = p + n; size_t from = s->n;
    if (!room(s, n)) return 0;
    while (p < e) {
        const char *q = p; while (q < e && *q != '\\' && *q) q++;
        if (!put(s, p, q - p)) return 0;
        if (q == e) break;
        p = q + 1;
        if (!*q) { if (!utf8(s, 0)) return 0; continue; }
        if (p == e) break;
        u32 c = (u8)*p++, d;
        switch (c) {
        case 'n': c = '\n'; break; case 't': c = '\t'; break; case 'r': c = '\r'; break;
        case 'b': c = 8; break; case 'f': c = 12; break; case 'v': c = 11; break; case '0': c = 0; break;
        case '\n': continue;                                             /* JSON5: a line carried on */
        case '\r': if (p < e && *p == '\n') p++; continue;
        case 'x': if (hexn(p, e, 2, &d)) { c = d; p += 2; } break;
        case 'u':
            if (!hexn(p, e, 4, &d)) break;
            c = d; p += 4;
            if (c >= 0xD800 && c < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u' && hexn(p + 2, e, 4, &d) && d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); p += 6; }
            break;
        default: { char k = (char)c; if (!put(s, &k, 1)) return 0; continue; }
        }
        if (!utf8(s, c)) return 0;
    }
    return fix8(s, from);
}

/* ---------- parser: accepts JSON, plus comments, trailing commas and the rest of JSON5 ---------- */
enum { K_NONE, K_NULL, K_BOOL, K_NUM, K_STR, K_OBJ, K_ARR, K_TEXT };
typedef struct { const char *e, *at, *err; u8 *stk; Str ks; Prog *pr; u32 tick; } Rd;

static const char *bad(Rd *r, const char *at, const char *why) { if (!r->err) { r->err = why; r->at = at; } return NULL; }
static const char *EARLY = "it ends too early";

static const char *ws(const char *p, const char *e) {
    while (p < e) {
        u8 c = *p;
        if (c <= ' ') { if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || !c || c == 0x1E || c == 11 || c == 12) { p++; continue; } break; }
        if (c == '/' && p + 1 < e && p[1] == '/') { const char *q = memchr(p, '\n', e - p); p = q ? q + 1 : e; continue; }
        if (c == '/' && p + 1 < e && p[1] == '*') {
            for (p += 2;; p++) { p = p < e ? memchr(p, '*', e - p) : NULL; if (!p) return e; if (p + 1 < e && p[1] == '/') break; }
            p += 2; continue;
        }
        if (c == 0xEF && e - p >= 3 && (u8)p[1] == 0xBB && (u8)p[2] == 0xBF) { p += 3; continue; }
        break;
    }
    return p;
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
static const char *str_end(Rd *r, const char *p) {                       /* p is at the opening quote */
    const char *q = p + 1;
    for (;;) {
        q = find2(q, r->e, *p, '\\');
        if (!q || (*q == '\\' && r->e - q < 2)) return bad(r, p, "a quotation mark is never closed");
        if (*q == *p) return q + 1;
        q += 2;
    }
}
static int stop_char(u8 c) { return c <= ' ' || c == ',' || c == ']' || c == '}' || c == ':' || c == '[' || c == '{' || c == '"' || c == '\'' || c == '/'; }
static const char *bare(Rd *r, const char *p, int *kind) {
    const char *z = p, *q = p; int d = 0;
    while (z < r->e && !stop_char(*z)) z++;
    size_t n = z - p;
    if ((n == 4 && !memcmp(p, "true", 4)) || (n == 5 && !memcmp(p, "false", 5))) { *kind = K_BOOL; return z; }
    if (n == 4 && !memcmp(p, "null", 4)) { *kind = K_NULL; return z; }
    *kind = K_NUM;
    if (q < z && (*q == '-' || *q == '+')) q++;
    if ((z - q == 3 && !memcmp(q, "NaN", 3)) || (z - q == 8 && !memcmp(q, "Infinity", 8))) return z;
    if (z - q > 2 && *q == '0' && (q[1] | 32) == 'x') { for (q += 2; q < z && hexv(*q) >= 0; q++) {} if (q == z) return z; }
    else {
        while (q < z && *q >= '0' && *q <= '9') { q++; d++; }
        if (q < z && *q == '.') for (q++; q < z && *q >= '0' && *q <= '9'; q++) d++;
        if (d && q < z && (*q | 32) == 'e') { q++; if (q < z && (*q == '-' || *q == '+')) q++; for (d = 0; q < z && *q >= '0' && *q <= '9'; q++) d++; }
        if (d && q == z) return z;
    }
    return bad(r, p, p == r->e ? EARLY : n ? "a word here is not valid JSON" : "a value is missing");
}
static const char *key(Rd *r, const char *p, const char **k, u32 *kn) {
    const char *z;
    if (*p == '"' || *p == '\'') {
        if (!(z = str_end(r, p))) return NULL;
        *k = p + 1; if (z - p > 0x7FFFFFFF) return bad(r, p, "a name is too long");
        *kn = (u32)(z - p - 2);
    } else {
        for (z = p; z < r->e && !stop_char(*z); z++) {}
        if (z == p) return bad(r, p, "a name in quotation marks was expected");
        *k = p; *kn = (u32)(z - p);
    }
    p = ws(z, r->e);
    if (p == r->e) return bad(r, p, EARLY);
    if (*p != ':') return bad(r, p, "a colon is missing");
    return ws(p + 1, r->e);
}
/* Steps over a whole object or list of any depth, checking its form. */
static const char *skip(Rd *r, const char *p) {
    u32 d = 0; const char *k; u32 kn; int kind;
#define TOP() (r->stk[(d - 1) >> 3] >> ((d - 1) & 7) & 1)                 /* 1 = object */
    for (;;) {
        if (p == r->e) return bad(r, p, EARLY);
        if (*p == '{' || *p == '[') {
            int obj = *p == '{';
            if (d == MAX_DEPTH) return bad(r, p, "it is nested too deeply");
            if (obj) r->stk[d >> 3] |= 1 << (d & 7); else r->stk[d >> 3] &= ~(1 << (d & 7));
            d++; p = ws(p + 1, r->e);
            if (p < r->e && *p == (obj ? '}' : ']')) { p++; d--; }
            else { if (p == r->e) return bad(r, p, EARLY); if (obj && !(p = key(r, p, &k, &kn))) return NULL; continue; }
        } else if (!(p = *p == '"' || *p == '\'' ? str_end(r, p) : bare(r, p, &kind))) return NULL;
        for (;;) {                                                       /* after a value */
            if (!d) return p;
            if (!(++r->tick & 0xFFFF) && r->pr->cancel) return bad(r, p, "stopped");
            int obj = TOP(); char close = obj ? '}' : ']';
            p = ws(p, r->e);
            if (p == r->e) return bad(r, p, EARLY);
            if (*p == ',') {
                p = ws(p + 1, r->e);
                if (p == r->e) return bad(r, p, EARLY);
                if (*p != close) { if (obj && !(p = key(r, p, &k, &kn))) return NULL; break; }
            } else if (*p != close) return bad(r, p, *p == '}' || *p == ']' ? "the brackets do not match" : "a comma is missing");
            p++; d--;
        }
    }
}
static const char *value(Rd *r, const char *p, int *kind) {
    if (*p == '"' || *p == '\'') { *kind = K_STR; return str_end(r, p); }
    if (*p == '{') { *kind = K_OBJ; return skip(r, p); }
    if (*p == '[') { *kind = K_ARR; return skip(r, p); }
    return bare(r, p, kind);
}
/* Steps through an object or list: 1 = at a value, 0 = finished (after the bracket), -1 = error. */
static int member(Rd *r, const char **pp, int *first, int obj, const char **k, u32 *kn) {
    const char *p = ws(*pp, r->e); char close = obj ? '}' : ']';
    if (p < r->e && !*first) {
        if (*p == ',') p = ws(p + 1, r->e);
        else if (*p != close) { bad(r, p, *p == '}' || *p == ']' ? "the brackets do not match" : "a comma is missing"); return -1; }
    }
    *first = 0;
    if (p < r->e && *p == close) { *pp = p + 1; return 0; }
    if (p < r->e && obj) {
        if (!(p = key(r, p, k, kn))) return -1;
        if (memchr(*k, '\\', *kn)) { r->ks.n = 0; if (!decode(&r->ks, *k, *kn)) { bad(r, p, "out of memory"); return -1; } *k = r->ks.b; *kn = (u32)r->ks.n; }
    }
    if (p == r->e) { bad(r, p, EARLY); return -1; }
    if (!(++r->tick & 0xFFFF) && r->pr->cancel) { bad(r, p, "stopped"); return -1; }
    *pp = p; return 1;
}
static int rd_init(Rd *r, const char *e, Prog *pr) { memset(r, 0, sizeof *r); r->e = e; r->pr = pr; return (r->stk = calloc(1, MAX_DEPTH / 8 + 1)) != NULL; }
static void rd_free(Rd *r) { free(r->stk); free(r->ks.b); }

/* ---------- the file ---------- */
enum { M_LINES, M_STREAM, M_LIST, M_MAP, M_ALL };
typedef struct { int mode, good; u64 a, z, n; char *path; wchar_t name[160]; } Table;
struct Json {
    wchar_t path[MAX_PATH * 4];                                          /* only the name, for its extension */
    File *src; const char *p, *e;                                        /* src: becomes a UTF-8 copy if the file is UTF-16 */
    u64 size;
    int mode, nt, def; Table t[MAX_TABLES + 2];
    wchar_t openNote[400], note[400];
};
int json_count(const Json *j) { return j->nt; }
const wchar_t *json_name(const Json *j, int i) { return j->t[i].name; }
int json_default(const Json *j) { return j->def; }
const wchar_t *json_note(const Json *j) { return j->note; }

/* The text looks like memory but is decrypted piece by piece as it is read. It never touches the disk. */
static void map_close(Json *j) { if (j->p != j->e) view_close(j->p); j->p = j->e = NULL; }
static int map_open(Json *j, Prog *pr) {
    j->size = file_size(j->src);
    if (!j->size) { j->p = j->e = ""; return 1; }
    if (!(j->p = view_open(j->src))) { j->e = NULL; return fail(pr, READERR); }
    j->e = j->p + j->size; return 1;
}
/* Touching a damaged piece raises an exception. */
static int guarded(int (*f)(void *), void *arg, Prog *pr) {
#ifdef __linux__
    int r; return view_try(f, arg, &r) ? r : fail(pr, READERR);
#else
    __try { return f(arg); }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return fail(pr, READERR); }
#endif
}
static void explain(Json *j, wchar_t *o, Rd *r) {
    u64 line = 1; const char *q = j->p, *at = r->at < j->p ? j->p : r->at;
    while ((q = memchr(q, '\n', at - q))) { line++; q++; }
    swprintf(o, 400, L"This file has a problem at line %llu: %hs. Everything before that point is shown.", line, r->err);
}

typedef struct { File *h; u64 at; const wchar_t *err; } Sink;
static int sink(Sink *o, const char *p, size_t n) {
    if (!file_add(o->h, p, n)) { o->err = L"There is not enough free disk space to open this table."; return 0; }
    o->at += n; return 1;
}

/* ---------- UTF-16 and UTF-32 become a UTF-8 copy ---------- */
typedef struct { Json *j; Prog *pr; int wide, big; File *to; } Widen;
static u32 unit(const u8 *p, int w, int big) {
    if (w == 2) return big ? p[0] << 8 | p[1] : p[1] << 8 | p[0];
    return big ? (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3] : (u32)p[3] << 24 | p[2] << 16 | p[1] << 8 | p[0];
}
static int widen_run(void *arg) {
    Widen *a = arg; Json *j = a->j; Str s = {0}; Sink o = { .h = a->to }; int ok = 1, w = a->wide;
    const u8 *p = (u8 *)j->p, *e = p + j->size / w * w;
    InterlockedExchange64(&a->pr->total, j->size);
    while (ok && p < e && !a->pr->cancel) {
        u32 c = unit(p, w, a->big); p += w;
        if (w == 2 && c >= 0xD800 && c < 0xDC00 && p < e) { u32 d = unit(p, w, a->big); if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); p += 2; } }
        ok = c == 0xFEFF || utf8(&s, c);
        if (ok && s.n >= CHUNK) { ok = sink(&o, s.b, s.n); s.n = 0; InterlockedExchange64(&a->pr->done, (char *)p - j->p); }
    }
    ok = ok && sink(&o, s.b, s.n); free(s.b);
    return ok ? !a->pr->cancel : fail(a->pr, o.err ? o.err : NOMEM);
}
static int encoding(const u8 *b, u64 n, int *big) {                      /* bytes per unit */
    *big = 0;
    if (n >= 4) {
        if (!b[2] && !b[3] && ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] && !b[1]))) return 4;
        if (!b[0] && !b[1] && ((b[2] == 0xFE && b[3] == 0xFF) || (!b[2] && b[3]))) { *big = 1; return 4; }
    }
    if (n >= 2) {
        if ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] && !b[1])) return 2;
        if ((b[0] == 0xFE && b[1] == 0xFF) || (!b[0] && b[1])) { *big = 1; return 2; }
    }
    return 1;
}

/* ---------- finding the tables ---------- */
static int table_add(Json *j, int mode, const char *path, size_t pn, const char *a, const char *z, u64 n, int good) {
    Table *t; int at = j->nt;
    if (at == MAX_TABLES) {                                              /* full: keep the biggest */
        at = 0; for (int i = 1; i < j->nt; i++) if (j->t[i].n < j->t[at].n) at = i;
        if (j->t[at].n >= n) return 1;
        free(j->t[at].path);
    } else j->nt++;
    t = &j->t[at]; memset(t, 0, sizeof *t);
    t->mode = mode; t->good = good; t->a = a - j->p; t->z = z - j->p; t->n = n;
    if (!(t->path = malloc(pn + 1))) { j->nt--; return 0; }
    memcpy(t->path, path, pn); t->path[pn] = 0; return 1;
}
static int path_key(Str *s, const char *k, u32 kn) {
    int plain = kn > 0; size_t from;
    for (u32 i = 0; i < kn; i++) if ((u8)k[i] <= ' ' || k[i] == '.' || k[i] == '[' || k[i] == ']' || k[i] == '"') plain = 0;
    if (!(plain ? !s->n || put(s, ".", 1) : put(s, "[\"", 2))) return 0;
    from = s->n;
    return put(s, k, kn) && fix8(s, from) && (plain || put(s, "\"]", 2));
}
/* Looks inside one object for lists, and for objects whose members are all objects, such as {"id1":{..},"id2":{..}}. */
static const char *scan(Json *j, Rd *r, const char *p, Str *path, int depth) {
    const char *k, *a = p; u32 kn; int first = 1, m; u64 n = 0, objs = 0; size_t base = path->n;
    while ((m = member(r, &p, &first, 1, &k, &kn)) > 0) {
        n++; path->n = base;
        if (!path_key(path, k, kn)) return bad(r, p, "out of memory");
        if (*p == '{' && depth < MAX_FLAT) { objs++; if (!(p = scan(j, r, p + 1, path, depth + 1))) return NULL; }
        else if (*p == '[') {
            const char *q = p + 1; int f = 1, t, kind; u64 c = 0, rich = 0;
            while ((t = member(r, &q, &f, 0, &k, &kn)) > 0) {
                if (!(q = value(r, q, &kind))) break;
                c++; rich += kind == K_OBJ || kind == K_ARR;
                InterlockedExchange64(&r->pr->done, q - j->p);
            }
            if (c && !table_add(j, M_LIST, path->b, path->n, p + 1, q ? q : r->at, c, rich * 2 > c && c > 1)) return bad(r, p, "out of memory");
            if (t < 0 || !q) return NULL;
            p = q;
        } else { int kind; if (!(p = value(r, p, &kind))) return NULL; if (kind == K_OBJ) objs++; }
    }
    path->n = base;
    if (m < 0) return NULL;
    if (n > 1 && objs == n) {
        if (n >= 20) {                                                   /* clearly records, so lists inside them are not tables */
            int o = 0; for (int i = 0; i < j->nt; i++) if (j->t[i].a > (u64)(a - j->p)) free(j->t[i].path); else j->t[o++] = j->t[i];
            j->nt = o;
        }
        if (!table_add(j, M_MAP, path->b, path->n, a, p, n, n >= 5)) return bad(r, p, "out of memory");
    }
    return p;
}
static int by_place(const void *a, const void *b) { u64 x = ((Table *)a)->a, y = ((Table *)b)->a; return x < y ? -1 : x > y; }

static int named_lines(const Json *j) {
    const wchar_t *x = wcsrchr(j->path, L'.');
    return x && (!lstrcmpiW(x, L".jsonl") || !lstrcmpiW(x, L".ndjson") || !lstrcmpiW(x, L".ldjson"));
}
/* One record per line? Most of the first lines must each be a whole value. */
static int is_lines(Json *j, Rd *r, const char *p) {
    int ok = 0, all = 0, kind; const char *lim = j->e - p > (4 << 20) ? p + (4 << 20) : j->e;
    while (p < lim && all < 200) {
        const char *z = memchr(p, '\n', lim - p);
        if (!z) { if (lim < j->e) break; z = lim; }
        const char *q = ws(p, z);
        if (q < z) { all++; r->e = z; q = value(r, q, &kind); if (q && ws(q, z) == z) ok++; r->err = NULL; }
        p = z + 1;
    }
    r->e = j->e;
    return all > 1 && ok && (named_lines(j) ? ok * 4 > all : ok * 2 > all);
}
typedef struct { Json *j; Prog *pr; Rd r; Str path; } Opener;
static int open_run(void *arg) {
    Opener *o = arg; Json *j = o->j; Rd *r = &o->r; const char *p = ws(j->p, j->e), *q; int kind;
    InterlockedExchange64(&o->pr->total, j->size); InterlockedExchange64(&o->pr->done, 0);
    r->e = j->e; j->mode = M_STREAM;
    if (p == j->e) return 1;
    if (is_lines(j, r, p)) { j->mode = M_LINES; return 1; }
    if (*p == '[' || (*p == '{' && named_lines(j))) return 1;
    if (*p != '{') {
        if (value(r, p, &kind)) return 1;
        return fail(o->pr, L"This file does not look like JSON.");
    }
    q = scan(j, r, p + 1, &o->path, 0);
    if (o->pr->cancel) return 0;
    if (q) {
        while (q < j->e && *(q = ws(q, j->e)) == ',') q++;
        if (q < j->e) { for (int i = 0; i < j->nt; i++) free(j->t[i].path); j->nt = 0; return 1; }     /* several objects in a row */
    } else explain(j, j->openNote, r);
    j->mode = M_ALL; return 1;
}
static const wchar_t *commas(u64 v) {
    static __thread wchar_t b[32]; wchar_t *p = b + 31; int i = 0;
    do { if (i && i % 3 == 0) *--p = ','; *--p = L'0' + v % 10; v /= 10; i++; } while (v);
    return p;
}
Json *json_open(File *file, const wchar_t *path, Prog *pr) {
    Json *j = calloc(1, sizeof *j); Opener o = { .j = j, .pr = pr }; int ok = 0, big, w;
    if (!j) { fail(pr, NOMEM); return NULL; }
    if (lstrlenW(path) >= MAX_PATH * 4) { fail(pr, L"The file path is too long."); free(j); return NULL; }
    lstrcpyW(j->path, path); j->src = file_ref(file);
    if (!map_open(j, pr)) { json_close(j); return NULL; }
    const u8 *b = (const u8 *)j->p;
    if (j->size > 3 && ((b[0] == 0x1F && b[1] == 0x8B) || !memcmp(b, "PK\3\4", 4) || !memcmp(b, "\x28\xB5\x2F\xFD", 4))) { fail(pr, L"This file is compressed. Use Extract first, then open the JSON file inside."); goto out; }
    if ((w = encoding(b, j->size, &big)) > 1) {
        Widen a = { j, pr, w, big, temp_new() };
        if (!a.to) { fail(pr, L"A temporary file could not be created."); goto out; }
        ok = guarded(widen_run, &a, pr); map_close(j); file_free(j->src); j->src = a.to;
        if (!ok) goto out;
        ok = 0;
        if (!map_open(j, pr)) goto out;
    }
    if (!rd_init(&o.r, j->e, pr)) { fail(pr, NOMEM); goto out; }
    ok = guarded(open_run, &o, pr);
    if (ok) {
        qsort(j->t, j->nt, sizeof *j->t, by_place);
        if (j->mode != M_ALL) { ok = table_add(j, j->mode, "", 0, j->p, j->e, 0, 1); lstrcpyW(j->t[0].name, L"Records"); }
        else {
            j->def = -1;
            for (int i = 0; i < j->nt; i++) {
                Table *t = &j->t[i]; wchar_t n[120];
                int k = MultiByteToWideChar(CP_UTF8, 0, t->path, -1, n, 120); if (!k) { MultiByteToWideChar(CP_UTF8, 0, t->path, 40, n, 119); n[40] = 0; }
                swprintf(t->name, 160, L"%ls (%ls)", n[0] ? n : L"Top level", commas(t->n));
                if (t->good && (j->def < 0 || t->n > j->t[j->def].n)) j->def = i;
            }
            if (j->def < 0) j->def = j->nt;                              /* no table worth showing first: list the values */
        }
        Table *t = &j->t[j->nt++]; memset(t, 0, sizeof *t); t->mode = M_ALL; t->z = j->size; lstrcpyW(t->name, L"Every value in the file");
        if (!ok) fail(pr, NOMEM);
    }
out:
    rd_free(&o.r); free(o.path.b); map_close(j);
    if (!ok) { json_close(j); return NULL; }
    return j;
}
void json_close(Json *j) {
    if (!j) return;
    map_close(j);
    for (int i = 0; i < j->nt; i++) free(j->t[i].path);
    file_free(j->src); free(j);
}

/* ---------- moving through records ---------- */
typedef struct { const char *p, *end, *le; u64 line; int mode, in, first; } Cur;
/* 1 = p is at a record, 0 = no more, -1 = error */
static int rec_next(Rd *r, Cur *c, const char **k, u32 *kn) {
    if (c->mode == M_MAP) { r->e = c->end; return member(r, &c->p, &c->first, 1, k, kn); }
    if (c->mode == M_LINES) for (;;) {
        if (c->le) {
            while ((c->p = ws(c->p, c->le)) < c->le && *c->p == ',') c->p++;
            if (c->p < c->le) { r->e = c->le; return 1; }
            c->p = c->le < c->end ? c->le + 1 : c->end;
        }
        if (c->p >= c->end) return 0;
        c->le = memchr(c->p, '\n', c->end - c->p); if (!c->le) c->le = c->end;
        c->line++;
    }
    r->e = c->end;
    for (;;) {
        c->p = ws(c->p, c->end);
        if (c->p == c->end) { if (!c->in) return 0; bad(r, c->p, "the list is never closed"); return -1; }
        if (*c->p == ',') c->p++;
        else if (c->in && *c->p == ']') { c->in = 0; c->p++; if (c->mode == M_LIST) return 0; }
        else if (!c->in && *c->p == '[') { c->in = 1; c->p++; }
        else return 1;
    }
}
static Cur cur_init(Json *j, const Table *t) {
    Cur c = { .p = j->p + t->a, .end = t->mode == M_LINES || t->mode == M_STREAM ? j->e : j->p + t->z, .mode = t->mode, .in = t->mode == M_LIST, .first = 1 };
    return c;
}

/* ---------- names become columns ---------- */
typedef struct { int par, first, last, next, kids, col; u8 leaf, shut; u32 kn; char *k; } Node;
typedef struct { Node *n; int cnt, cap, live, *tab; int val, other, err, ncol, cKey, cVal, cOther, cErr; } Tree;
#define TAB (1u << 18)
#define MAX_NODES 100000

static u32 hash(int par, const char *k, u32 n) { u32 h = 2166136261u ^ (u32)par * 2654435761u; while (n--) h = (h ^ (u8)*k++) * 16777619u; return h ^ h >> 15; }
static int same(const Tree *t, int i, int par, const char *k, u32 kn) { const Node *n = &t->n[i]; return n->par == par && n->kn == kn && !memcmp(n->k, k, kn); }
static int find(const Tree *t, int par, const char *k, u32 kn, int hint) {
    if (hint > 0 && same(t, hint, par, k, kn)) return hint;              /* records usually repeat the same order */
    for (u32 h = hash(par, k, kn);; h++) { int i = t->tab[h & (TAB - 1)]; if (!i) return -1; if (same(t, i, par, k, kn)) return i; }
}
static int below(const Tree *t, int i) { int s = 0; if (!t->n[i].shut) for (int c = t->n[i].first; c; c = t->n[c].next) s += 1 + below(t, c); return s; }
static int node(Tree *t, int par) {
    if (t->cnt == t->cap) { int c = t->cap * 2 + 64; Node *n = realloc(t->n, c * sizeof *n); if (!n) return -1; t->n = n; t->cap = c; }
    memset(&t->n[t->cnt], 0, sizeof *t->n); t->n[t->cnt].par = par; t->n[t->cnt].col = -1; return t->cnt++;
}
static int add(Tree *t, int par, const char *k, u32 kn) {
    if (par && t->n[par].kids >= MAX_KIDS) { t->live -= below(t, par); t->n[par].shut = t->n[par].leaf = 1; return -1; }
    if (t->live >= MAX_KEYS || t->cnt >= MAX_NODES) { t->other = 1; return -1; }
    int i = node(t, par); u32 h = hash(par, k, kn);
    if (i < 0 || !(t->n[i].k = malloc(kn + 1))) { t->other = 1; return -1; }
    memcpy(t->n[i].k, k, kn); t->n[i].kn = kn; t->live++;
    Node *p = &t->n[par]; if (p->last) t->n[p->last].next = i; else p->first = i;
    p->last = i; p->kids++;
    while (t->tab[h & (TAB - 1)]) h++;
    t->tab[h & (TAB - 1)] = i; return i;
}
static int tree_init(Tree *t) {                                          /* node 0 = objects, node 1 = lists */
    memset(t, 0, sizeof *t); t->cKey = t->cVal = t->cOther = t->cErr = -1;
    return (t->tab = calloc(TAB, sizeof *t->tab)) && node(t, -1) == 0 && node(t, -1) == 1;
}
static void tree_free(Tree *t) { for (int i = 0; i < t->cnt; i++) free(t->n[i].k); free(t->n); free(t->tab); }

static const char *keys(Rd *r, Tree *t, const char *p, int nd, int obj, int depth) {
    const char *k; u32 kn; int first = 1, m, hint = t->n[nd].first, kind, at = 0; char num[16];
    while ((m = member(r, &p, &first, obj, &k, &kn)) > 0) {
        int c = -1;
        if (!t->n[nd].shut) {
            if (!obj) { kn = sprintf(num, "%d", ++at); k = num; }
            if ((c = find(t, nd, k, kn, hint)) < 0) c = add(t, nd, k, kn);
            if (c >= 0) hint = t->n[c].next;
        }
        if (*p == '{' && c >= 0 && depth < MAX_FLAT && !t->n[c].shut) p = keys(r, t, p + 1, c, 1, depth + 1);
        else { p = value(r, p, &kind); if (p && c >= 0 && kind != K_NULL) t->n[c].leaf = 1; }
        if (!p) return NULL;
    }
    return m < 0 ? NULL : p;
}
static const char *rec_keys(Rd *r, Tree *t, const char *p) {
    int kind;
    if (*p == '{') return keys(r, t, p + 1, 0, 1, 0);
    if (*p == '[' && !t->n[1].shut) { p = keys(r, t, p + 1, 1, 0, 0); if (t->n[1].shut) t->val = 1; return p; }
    p = value(r, p, &kind); if (p && kind != K_NULL) t->val = 1;
    return p;
}
static int name_of(const Tree *t, int i, Str *s) {
    const Node *n = &t->n[i]; size_t from;
    if (n->par == 1) { if (!puts_(s, "Column ")) return 0; }
    else if (n->par > 0 && !(name_of(t, n->par, s) && put(s, ".", 1))) return 0;
    from = s->n; return put(s, n->k, n->kn) && fix8(s, from);
}
static int head(Str *o, int *ncol, const char *p, size_t n) { return ((*ncol)++ ? put(o, ",", 1) : 1) && put_csv(o, p, n); }
static int assign(Tree *t, int i, Str *o, Str *tmp) {
    for (int c = t->n[i].first; c; c = t->n[c].next) {
        Node *n = &t->n[c];
        if (n->leaf || !n->first) { n->col = t->ncol; tmp->n = 0; if (!name_of(t, c, tmp) || !head(o, &t->ncol, tmp->b, tmp->n)) return 0; }
        if (!n->shut && !assign(t, c, o, tmp)) return 0;
    }
    return 1;
}
static int columns(Tree *t, int map, Str *o) {
    Str s = {0}; int ok = 1;
    if (map) { t->cKey = t->ncol; ok = head(o, &t->ncol, "_key", 4); }
    int empty = !t->n[0].first && (!t->n[1].first || t->n[1].shut) && !t->other && !t->err;
    if (t->val || empty) { t->cVal = t->ncol; ok = ok && head(o, &t->ncol, "_value", 6); }
    ok = ok && assign(t, 0, o, &s) && (t->n[1].shut || assign(t, 1, o, &s));
    if (t->other) { t->cOther = t->ncol; ok = ok && head(o, &t->ncol, "_other", 6); }
    if (t->err) { t->cErr = t->ncol; ok = ok && head(o, &t->ncol, "_error", 6); }
    free(s.b); return ok && put(o, "\n", 1);
}

/* ---------- records become rows ---------- */
typedef struct { const char *p; size_t n; int kind; } Cell;
typedef struct { Rd r; Cell *c; Str other, key, err, tmp, *out; int oom; } Work;

static int json_text(Str *o, const char *p, size_t n) {                  /* quoted and escaped */
    int ok = put(o, "\"", 1); char t[8];
    for (size_t i = 0; ok && i < n; i++) {
        u8 c = p[i];
        if (c == '"' || c == '\\') { t[0] = '\\'; t[1] = c; ok = put(o, t, 2); }
        else if (c < 32) ok = put(o, t, sprintf(t, "\\u%04x", c));
        else ok = put(o, p + i, 1);
    }
    return ok && put(o, "\"", 1);
}
/* Removes spacing and comments between the parts of a nested value. */
static int compact(Str *o, const char *p, size_t n) {
    const char *e = p + n; Rd r = { .e = e }; size_t from = o->n; int cut = 0;
    while ((p = ws(p, e)) < e) {
        const char *q = *p == '"' || *p == '\'' ? str_end(&r, p) : p + 1;
        if (!q) q = e;
        if (*p != '"' && *p != '\'') while (q < e && (u8)*q > ' ' && *q != '"' && *q != '\'' && *q != '/' && (u8)*q != 0xEF) q++;
        if (o->n - from + (q - p) > MAX_CELL) { cut = 1; break; }
        if (!put(o, p, q - p)) return 0;
        p = q;
    }
    return fix8(o, from) && (!cut || puts_(o, " ... (cut: longer than 64 MB)"));
}
static int cell_out(Work *w, const Cell *c) {
    static const u8 cls[256] = { [0] = 2, ['\\'] = 2, [','] = 1, ['"'] = 1, ['\n'] = 1, ['\r'] = 1, [128 ... 255] = 4 };
    const char *p = c->p; size_t n = c->n; u8 f = 0; int cut = 0;
    if (c->kind == K_NUM || c->kind == K_BOOL) return put(w->out, p, n);
    if (c->kind == K_TEXT) return put_csv(w->out, p, n);
    w->tmp.n = 0;
    if (c->kind != K_STR) return compact(&w->tmp, p, n) && put_csv(w->out, w->tmp.b, w->tmp.n);
    if (n > MAX_CELL) { n = MAX_CELL; cut = 1; }
    for (size_t i = 0; i < n; i++) f |= cls[(u8)p[i]];
    if (!cut && !(f & 2) && (!(f & 4) || valid8(p, n))) return f & 1 ? put_csv(w->out, p, n) : put(w->out, p, n);
    return decode(&w->tmp, p, n) && (!cut || puts_(&w->tmp, " ... (cut: longer than 64 MB)")) && put_csv(w->out, w->tmp.b, w->tmp.n);
}
static void cell_set(Work *w, int col, const char *p, const char *z, int kind) {
    if (col < 0 || kind == K_NULL) return;
    Cell c = { p, z - p, kind }; if (kind == K_STR) { c.p++; c.n -= 2; }
    w->c[col] = c;
}
static const char *cells(Work *w, const Tree *t, const char *p, int nd, int obj, int depth) {
    const char *k, *a = p; u32 kn; int first = 1, m, hint = t->n[nd].first, kind, at = 0, seen = 0; char num[16];
    while ((m = member(&w->r, &p, &first, obj, &k, &kn)) > 0) {
        seen = 1;
        if (!obj) { kn = sprintf(num, "%d", ++at); k = num; }
        int c = find(t, nd, k, kn, hint);
        if (c >= 0) {
            hint = t->n[c].next;
            if (*p == '{' && depth < MAX_FLAT && !t->n[c].shut) { if (!(p = cells(w, t, p + 1, c, 1, depth + 1))) return NULL; continue; }
        } else {                                                         /* too many different names: keep it in _other */
            w->tmp.n = 0;
            if (nd == 1) puts_(&w->tmp, "Column "); else if (nd && !(name_of(t, nd, &w->tmp) && put(&w->tmp, ".", 1))) w->oom = 1;
            size_t f = w->tmp.n;
            if (!put(&w->tmp, k, kn) || !fix8(&w->tmp, f) || !put(&w->other, w->other.n ? "," : "{", 1) || !json_text(&w->other, w->tmp.b, w->tmp.n) || !put(&w->other, ":", 1)) w->oom = 1;
        }
        const char *v = p;
        if (!(p = value(&w->r, p, &kind))) return NULL;
        if (c >= 0) cell_set(w, t->n[c].col, v, p, kind);
        else if (!compact(&w->other, v, p - v)) w->oom = 1;
    }
    if (m < 0) return NULL;
    if (!seen && nd > 1) cell_set(w, t->n[nd].col, a - 1, p, K_OBJ);     /* {} */
    return p;
}
static int row(Work *w, const Tree *t, Cur *c, const char *k, u32 kn) {
    const char *p = c->p, *q; int kind;
    memset(w->c, 0, t->ncol * sizeof *w->c); w->other.n = 0; w->oom = 0;
    if (t->cKey >= 0) { w->key.n = 0; if (!put(&w->key, k, kn) || !fix8(&w->key, 0)) return 0; }
    if (*p == '{') q = cells(w, t, p + 1, 0, 1, 0);
    else if (*p == '[' && !t->n[1].shut) q = cells(w, t, p + 1, 1, 0, 0);
    else { q = value(&w->r, p, &kind); if (q) cell_set(w, t->cVal, p, q, kind); }
    if (!q) {
        if (c->mode != M_LINES) { w->r.err = NULL; memset(w->c, 0, t->ncol * sizeof *w->c); c->p = c->end; return put(w->out, "\n", 1); }
        char why[160]; memset(w->c, 0, t->ncol * sizeof *w->c); w->err.n = 0; w->other.n = 0;
        sprintf(why, "Line %llu: %s: ", c->line, w->r.err); w->r.err = NULL;
        size_t n = c->le - p; if (n > MAX_CELL) n = MAX_CELL;
        while (n && (u8)p[n - 1] <= ' ') n--;
        if (!puts_(&w->err, why) || !put(&w->err, p, n)) return 0;
        for (size_t i = 0; i < w->err.n; i++) if (!w->err.b[i]) w->err.b[i] = ' ';
        if (!fix8(&w->err, 0)) return 0;
        if (t->cErr >= 0) { Cell e = { w->err.b, w->err.n, K_TEXT }; w->c[t->cErr] = e; }
        q = c->le;
    }
    if (w->oom) return 0;
    c->p = q;
    if (t->cKey >= 0) { Cell e = { w->key.b, w->key.n, K_TEXT }; w->c[t->cKey] = e; }
    if (w->other.n && t->cOther >= 0) { if (!put(&w->other, "}", 1)) return 0; Cell e = { w->other.b, w->other.n, K_TEXT }; w->c[t->cOther] = e; }
    for (int i = 0; i < t->ncol; i++) {
        if (i && !put(w->out, ",", 1)) return 0;
        if (w->c[i].kind && !cell_out(w, &w->c[i])) return 0;
    }
    return put(w->out, "\n", 1);
}

/* ---------- conversion: several threads convert, one writes in order ---------- */
typedef struct { Cur c; u64 first; u32 n; } Chunk;
typedef struct { Str out; u64 *mark; u32 nm, cap; int ready; } Slot;
typedef struct {
    Json *j; Prog *pr; Tree *t; Chunk *ch; u32 nch, cap; int nw, ns;
    CRITICAL_SECTION cs; CONDITION_VARIABLE roomy, ready; u32 next, written; volatile int stop; Slot s[32];
} Conv;
static int convert(Conv *v, Work *w, const Chunk *h, Slot *s) {
    Cur c = h->c; const char *k = NULL; u32 kn = 0;
    s->out.n = 0; s->nm = 0; w->out = &s->out;
    for (u32 i = 0; i < h->n; i++) {
        if ((h->first + i) % BLOCK_ROWS == 0) {
            if (s->nm == s->cap) { u32 n = s->cap * 2 + 64; u64 *m = realloc(s->mark, n * sizeof *m); if (!m) return 0; s->mark = m; s->cap = n; }
            s->mark[s->nm++] = s->out.n;
        }
        if (rec_next(&w->r, &c, &k, &kn) <= 0) { w->r.err = NULL; if (!put(&s->out, "\n", 1)) return 0; }       /* the file changed meanwhile */
        else if (!row(w, v->t, &c, k, kn)) return 0;
        if (v->stop) return 1;
    }
    return 1;
}
static int work_run(void *arg) {
    Conv *v = arg; Work w = {0}; int ok = rd_init(&w.r, v->j->e, v->pr) && (w.c = malloc(v->t->ncol * sizeof *w.c));
    while (ok) {
        EnterCriticalSection(&v->cs);
        u32 i = v->next++;
        while (i < v->nch && i >= v->written + v->ns && !v->stop) SleepConditionVariableCS(&v->roomy, &v->cs, INFINITE);
        LeaveCriticalSection(&v->cs);
        if (i >= v->nch || v->stop) break;
        Slot *s = &v->s[i % v->ns];
        if (!(ok = convert(v, &w, &v->ch[i], s))) break;
        EnterCriticalSection(&v->cs); s->ready = 1; LeaveCriticalSection(&v->cs);
        WakeConditionVariable(&v->ready);
    }
    if (!ok) fail(v->pr, NOMEM);
    rd_free(&w.r); free(w.c); free(w.other.b); free(w.key.b); free(w.err.b); free(w.tmp.b);
    return ok;
}
static DWORD WINAPI work_thread(void *arg) {
    Conv *v = arg; SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    if (!guarded(work_run, v, v->pr)) { v->stop = 1; WakeAllConditionVariable(&v->roomy); WakeConditionVariable(&v->ready); }
    return 0;
}
static int write_all(Conv *v, Csv *c, Sink *o) {
    HANDLE th[16]; int n = 0, ok = 1; SYSTEM_INFO si; GetSystemInfo(&si);
    v->nw = (int)si.dwNumberOfProcessors - 2; if (v->nw < 1) v->nw = 1; if (v->nw > 16) v->nw = 16;
    if ((u32)v->nw > v->nch) v->nw = v->nch;
    v->ns = v->nw * 2; if (!v->nch) return 1;
    InitializeCriticalSection(&v->cs); InitializeConditionVariable(&v->roomy); InitializeConditionVariable(&v->ready);
    for (int i = 0; i < v->nw; i++) if ((th[n] = CreateThread(NULL, 0, work_thread, v, 0, NULL))) n++;
    if (!n) ok = fail(v->pr, L"Windows could not start a worker thread.");
    for (u32 i = 0; ok && i < v->nch; i++) {
        Slot *s = &v->s[i % v->ns];
        EnterCriticalSection(&v->cs);
        while (!s->ready && !v->stop && !v->pr->cancel) SleepConditionVariableCS(&v->ready, &v->cs, 100);
        LeaveCriticalSection(&v->cs);
        if (!s->ready || v->pr->cancel) { ok = 0; break; }
        u64 base = o->at;
        if (!sink(o, s->out.b, s->out.n)) { ok = fail(v->pr, o->err); break; }
        for (u32 m = 0; ok && m < s->nm; m++) if (!csv_add_block(c, base + s->mark[m])) ok = fail(v->pr, NOMEM);
        if (s->out.cap > (32u << 20)) { free(s->out.b); memset(&s->out, 0, sizeof s->out); }
        EnterCriticalSection(&v->cs); s->ready = 0; v->written++; LeaveCriticalSection(&v->cs);
        WakeAllConditionVariable(&v->roomy);
        const char *at = i + 1 < v->nch ? v->ch[i + 1].c.p : v->ch[0].c.end;
        InterlockedExchange64(&v->pr->done, v->pr->total / 2 + (at - v->ch[0].c.p) / 2);
    }
    EnterCriticalSection(&v->cs); v->stop = 1; LeaveCriticalSection(&v->cs);
    WakeAllConditionVariable(&v->roomy);
    if (n) WaitForMultipleObjects(n, th, TRUE, INFINITE);
    for (int i = 0; i < n; i++) CloseHandle(th[i]);
    for (int i = 0; i < v->ns; i++) { free(v->s[i].out.b); free(v->s[i].mark); }
    DeleteCriticalSection(&v->cs);
    return ok && !v->pr->failed;
}

/* ---------- every value in the file, one per row ---------- */
typedef struct { Json *j; Rd r; Csv *c; Sink o; Str out, path, tmp; u64 rows; const wchar_t *err; u64 *pend; int np; } Walk;
static int walk_flush(Walk *w) {
    if (!sink(&w->o, w->out.b, w->out.n)) { w->err = w->o.err; return 0; }
    for (int i = 0; i < w->np; i++) if (!csv_add_block(w->c, w->pend[i])) { w->err = NOMEM; return 0; }
    w->np = 0; w->out.n = 0; return 1;
}
static int walk_row(Walk *w, const char *p, size_t n, int kind) {
    static const char *type[] = { "error", "null", "true/false", "number", "text", "object", "list", "error" };
    if (w->rows % BLOCK_ROWS == 0) { if (w->np == 4096 && !walk_flush(w)) return 0; w->pend[w->np++] = w->o.at + w->out.n; }
    if (++w->rows >= 0xFFFFFFF0ull) { w->err = L"The file has more than 4.29 billion values."; return 0; }
    Work k = { .out = &w->out, .tmp = w->tmp }; Cell c = { p, n, kind };
    if (kind == K_STR) { c.p++; c.n -= 2; }
    int ok = put_csv(&w->out, w->path.b, w->path.n) && put(&w->out, ",", 1) && puts_(&w->out, type[kind]) && put(&w->out, ",", 1)
        && (kind == K_NULL || cell_out(&k, &c)) && put(&w->out, "\n", 1);
    w->tmp = k.tmp; if (!ok) { w->err = NOMEM; return 0; }
    return w->out.n < CHUNK || walk_flush(w);
}
static const char *walk(Walk *w, const char *p, int depth) {
    const char *k, *a = p; u32 kn; int obj = *p == '{', first = 1, m, kind; u64 at = 0; size_t base = w->path.n; char num[32];
    if ((!obj && *p != '[') || depth >= MAX_WALK) { p = value(&w->r, p, &kind); return p && walk_row(w, a, p - a, kind) ? p : NULL; }
    p++;
    while ((m = member(&w->r, &p, &first, obj, &k, &kn)) > 0) {
        w->path.n = base;
        if (!(obj ? path_key(&w->path, k, kn) : put(&w->path, num, sprintf(num, "[%llu]", at)))) { w->err = NOMEM; return NULL; }
        at++; if (!(p = walk(w, p, depth + 1))) { w->path.n = base; return NULL; }
    }
    w->path.n = base;
    if (m < 0) return NULL;
    return at || walk_row(w, obj ? "{}" : "[]", 2, obj ? K_OBJ : K_ARR) ? p : NULL;
}
static int walk_run(void *arg) {
    Walk *w = arg; Json *j = w->j; Prog *pr = w->r.pr; const char *k, *q; u32 kn; int t = 0; u64 i = 0; char num[32];
    Table all = { .mode = j->mode == M_ALL ? M_STREAM : j->mode, .z = j->size }; Cur c = cur_init(j, &all);
    InterlockedExchange64(&pr->total, j->size + 1);
    if (!puts_(&w->out, "\xEF\xBB\xBFpath,type,value\n")) w->err = NOMEM;
    w->pend[w->np++] = 3; w->rows = 1;
    while (!w->err && !pr->cancel && (t = rec_next(&w->r, &c, &k, &kn)) > 0) {
        w->path.n = 0;
        if (j->mode != M_ALL && !put(&w->path, num, sprintf(num, "[%llu]", i))) { w->err = NOMEM; break; }
        i++; q = walk(w, c.p, 0);
        if (!q) {
            if (w->err || pr->cancel) break;
            if (j->mode != M_LINES) { t = -1; break; }
            w->tmp.n = 0; Str e = {0};
            if (!puts_(&e, w->r.err) || !puts_(&e, ": ") || !put(&e, c.p, c.le - c.p > 10000 ? 10000 : c.le - c.p) || !fix8(&e, 0) || !walk_row(w, e.b, e.n, K_TEXT)) { if (!w->err) w->err = NOMEM; }
            free(e.b); w->r.err = NULL; q = c.le;
        }
        c.p = q; InterlockedExchange64(&pr->done, q - j->p);
    }
    if (!w->err && !pr->cancel && t < 0) explain(j, j->note, &w->r);
    if (!w->err && !pr->cancel) walk_flush(w);
    if (w->err) return fail(pr, w->err);
    return !pr->cancel;
}

/* ---------- loading a table ---------- */
Csv *json_begin(Json *j, Prog *pr) {
    File *h = temp_new(); (void)j;
    if (!h) { fail(pr, L"A temporary file could not be created."); return NULL; }
    return csv_begin(h, 1, pr);                                          /* takes over h */
}
typedef struct { Conv v; Tree t; Rd r; const Table *tab; u64 recs; } Load;
static int keys_run(void *arg) {                                         /* first pass: names, and where to split the work */
    Load *l = arg; Conv *v = &l->v; Json *j = v->j; Prog *pr = v->pr; Cur c = cur_init(j, l->tab); const char *k, *q, *base = c.p; u32 kn; int t;
    InterlockedExchange64(&pr->total, (c.end - c.p) * 2 + 1);
    for (;;) {
        if (!v->nch || c.p - v->ch[v->nch - 1].c.p >= CHUNK) {
            if (pr->cancel) return 0;
            if (v->nch == v->cap) { u32 n = v->cap * 2 + 64; Chunk *h = realloc(v->ch, n * sizeof *h); if (!h) return fail(pr, NOMEM); v->ch = h; v->cap = n; }
            Chunk h = { c, l->recs + 1, 0 }; v->ch[v->nch++] = h;
            InterlockedExchange64(&pr->done, c.p - base);
        }
        if ((t = rec_next(&l->r, &c, &k, &kn)) <= 0) break;
        q = rec_keys(&l->r, &l->t, c.p);
        if (!q) {
            if (pr->cancel) return 0;
            if (c.mode != M_LINES) { t = -1; break; }
            l->t.err = 1; l->r.err = NULL; q = c.le;
        }
        c.p = q; v->ch[v->nch - 1].n++;
        if (++l->recs >= 0xFFFFFFF0ull) return fail(pr, L"The file has more than 4.29 billion records.");
    }
    if (pr->cancel) return 0;
    if (t < 0) explain(j, j->note, &l->r);
    return 1;
}
int json_load(Json *j, int table, Csv *c, Prog *pr) {
    int ok = 0; Table *t = &j->t[table];
    lstrcpyW(j->note, j->openNote);
    if (!map_open(j, pr)) return 0;
    if (t->mode == M_ALL) {
        Walk w = { .j = j, .c = c, .o.h = c->file }; c->ncols = 3;
        if (rd_init(&w.r, j->e, pr) && (w.pend = malloc(4096 * sizeof *w.pend))) ok = guarded(walk_run, &w, pr); else fail(pr, NOMEM);
        if (ok) csv_finish(c, w.o.at, w.rows, 3);
        rd_free(&w.r); free(w.pend); free(w.out.b); free(w.path.b); free(w.tmp.b);
    } else {
        Load *l = calloc(1, sizeof *l); Str h = {0}; Sink o = { .h = c->file };
        if (l) {
            l->v.j = j; l->v.pr = pr; l->v.t = &l->t; l->tab = t;
            if (!tree_init(&l->t) || !rd_init(&l->r, j->e, pr)) fail(pr, NOMEM);
            else if (guarded(keys_run, l, pr)) {
                if (!put(&h, "\xEF\xBB\xBF", 3) || !columns(&l->t, t->mode == M_MAP, &h) || !csv_add_block(c, 3)) fail(pr, NOMEM);
                else {
                    c->ncols = l->t.ncol;
                    if (!sink(&o, h.b, h.n)) fail(pr, o.err); else ok = write_all(&l->v, c, &o);
                    if (ok) csv_finish(c, o.at, l->recs + 1, l->t.ncol);
                }
            }
            tree_free(&l->t); rd_free(&l->r); free(l->v.ch); free(h.b); free(l);
        } else fail(pr, NOMEM);
    }
    map_close(j);
    return ok;
}
