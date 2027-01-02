#ifdef __linux__
#include "../linux/test.h"
#else
#include <winsock2.h>
#endif
/* Engine tests. build.bat test */
#include "../src/vault.h"
#include "../src/crypto.h"
#include "../src/qr.h"
#include "../src/core.h"
#include "../src/json.h"
#include "../src/xlsx.h"
#include "../src/zip.h"
#include "../src/blackbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#ifndef __linux__
#include <psapi.h>
#endif

static int bad, all;
#define OK(x) do { all++; if (!(x)) { bad++; printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)
static wchar_t root[600];
static const wchar_t *at(const wchar_t *n) { static wchar_t b[4][800]; static int k; k = (k + 1) & 3; swprintf(b[k], 800, L"%ls\\%ls", root, n); return b[k]; }
static void hex(const char *h, u8 *o) { for (; *h; h += 2) { unsigned v; sscanf(h, "%2x", &v); *o++ = (u8)v; } }
static void dump(const wchar_t *p, const void *b, size_t n) { HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w; WriteFile(h, b, (DWORD)n, &w, NULL); CloseHandle(h); }
static u8 *slurp(const wchar_t *p, size_t *n) { HANDLE h = CreateFileW(p, GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL); if (h == INVALID_HANDLE_VALUE) return NULL; LARGE_INTEGER s; GetFileSizeEx(h, &s); u8 *b = malloc((size_t)s.QuadPart + 1); DWORD r; ReadFile(h, b, (DWORD)s.QuadPart, &r, NULL); CloseHandle(h); *n = r; return b; }
static int there(const wchar_t *p) { return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }
static u32 seed = 7; static u32 r32(void) { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }
static int put_item(Vault *v, const wchar_t *name, const void *b, size_t n, u8 id[16]) { Wr *w = wr_new(v); if (w && !wr_add(w, b, n)) { wr_drop(w); return 0; } return w && wr_done(w, name, 0, NULL, 1, id); }
static int same(Vault *v, const u8 id[16], const void *b, size_t n) {
    File *f = vault_file(v, id); Io *io = io_open(f); u8 *t = malloc(n + 1); int ok = io && file_size(f) == n && io_read(io, 0, t, n) && !memcmp(t, b, n);
    for (int i = 0; ok && n && i < 200; i++) { size_t a = r32() % n, k = r32() % (n - a) + 1; ok = io_read(io, a, t, k) && !memcmp(t, (u8 *)b + a, k); }
    if (ok) ok = !io_read(io, n, t, 1); free(t); io_close(io); file_free(f); return ok;
}
static int by_name(Vault *v, const wchar_t *name, u8 id[16]) { Item *it; int n = vault_list(v, &it), ok = 0; for (int i = 0; i < n; i++) if (!wcscmp(it[i].name, name)) { memcpy(id, it[i].id, 16); ok = !it[i].missing; } items_free(it, n); return ok; }
static int count(Vault *v) { Item *it; int n = vault_list(v, &it); items_free(it, n); return n; }
static void wreck(const wchar_t *p, long long off) { HANDLE h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, 7, NULL, OPEN_EXISTING, 0, NULL); LARGE_INTEGER o; u8 b; DWORD k; o.QuadPart = off; SetFilePointerEx(h, o, NULL, 0); ReadFile(h, &b, 1, &k, NULL); b ^= 1; SetFilePointerEx(h, o, NULL, 0); WriteFile(h, &b, 1, &k, NULL); CloseHandle(h); }
static void files_path(const wchar_t *vd, const u8 id[16], wchar_t *o) { int n = swprintf(o, 800, L"%ls\\files\\", at(vd)); for (int i = 0; i < 16; i++) n += swprintf(o + n, 800 - n, L"%02x", id[i]); wcscpy(o + n, L".blc"); }

static void t_crypto(void) {
    u8 a[64], b[64]; char s[64];
    OK(scrypt("password", 8, "NaCl", 4, 10, 8, 16, a, 64)); hex("fdbabe1c9d3472007856e7190d01e9fe7c6ad7cbc8237830e77376634b3731622eaf30d92e22a3886ff109279d9830dac727afb94a83ee6d8360cbdfa2cc0640", b); OK(!memcmp(a, b, 64));
    OK(scrypt("pleaseletmein", 13, "SodiumChloride", 14, 14, 8, 1, a, 64)); hex("7023bdcb3afd7348461c06cd81fd38ebfda8fbba904f8e3ea9b543f6545da1f2d5432955613f0fcf62d49705242a9af9e61e85dc0d651e40dfcf017b45575887", b); OK(!memcmp(a, b, 64));
    const u8 *k = (const u8 *)"12345678901234567890";                    /* RFC 6238 */
    OK(totp_at(k, 20, 59 / 30) == 287082); OK(totp_at(k, 20, 1111111109 / 30) == 81804); OK(totp_at(k, 20, 1234567890 / 30) == 5924); OK(totp_at(k, 20, 20000000000ull / 30) == 353130);
    b32_enc((const u8 *)"foobar", 6, s); OK(!strcmp(s, "MZXW6YTBOI")); OK(b32_dec("mzxw-6ytb oi", b, 64) == 6 && !memcmp(b, "foobar", 6)); OK(b32_dec("a!", b, 64) == -1);
    Gcm g; u8 key[32] = {0}, non[12] = {0}, tag[16], t[16] = {0}; gcm_key(&g, key); OK(gcm_seal(&g, non, NULL, 0, t, 16, a, tag)); hex("cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919", b); OK(!memcmp(a, b, 16) && !memcmp(tag, b + 16, 16));
    OK(gcm_open(&g, non, NULL, 0, a, 16, b, tag)); a[3] ^= 1; OK(!gcm_open(&g, non, NULL, 0, a, 16, b, tag)); gcm_free(&g);
}
static void t_names(void) {
    static const wchar_t *c[][2] = { { L"../../etc/passwd", L"etc/passwd" }, { L"C:\\Windows\\x.txt", L"Windows/x.txt" }, { L"a/./b/../c.txt", L"a/b/c.txt" }, { L"con.txt", L"_con.txt" }, { L"COM1", L"_COM1" }, { L"console.txt", L"console.txt" }, { L"a<b>:c?.txt", L"a_b__c_.txt" }, { L"end. . ", L"end" }, { L"///", L"Untitled" }, { L"x\n.txt", L"x_.txt" }, { L"nul", L"_nul" } };
    wchar_t o[600]; for (int i = 0; i < 11; i++) { name_clean(c[i][0], o, 600); if (wcscmp(o, c[i][1])) printf("  got %ls\n", o); OK(!wcscmp(o, c[i][1])); }
    wchar_t lng[500]; for (int i = 0; i < 400; i++) lng[i] = 'a'; wcscpy(lng + 400, L".csv"); name_clean(lng, o, 600); OK(wcslen(o) <= 200 && !wcscmp(o + wcslen(o) - 4, L".csv"));
}
static void t_vault(void) {
    u8 otp[20], rec[20], id[16], id2[16], o2[20]; Vault *v, *w; static const size_t sz[] = { 0, 1, 65535, 65536, 65537, 131072, 3000001 }; u8 *b = malloc(3000001), ids[8][16]; Prog pr = {0}; int cp; wchar_t p[800], q[800];
    for (int i = 0; i < 3000001; i++) b[i] = (u8)r32();
    rnd(otp, 20); rnd(rec, 20);
    OK(vault_create(at(L"v"), "correct horse", otp, rec, &v) == V_OK); if (!v) return;
    OK(vault_open(at(L"v"), "correct horse", NULL, &w) == V_INUSE);
    for (int i = 0; i < 7; i++) { swprintf(p, 60, L"f%d.bin", i); OK(put_item(v, p, b, sz[i], ids[i])); OK(same(v, ids[i], b, sz[i])); }
    OK(put_item(v, L"F1.BIN", b, 5, id) && by_name(v, L"F1 (2).BIN", id2) && !memcmp(id, id2, 16));
    OK(vault_rename(v, id, L"docs/new.txt") && by_name(v, L"docs/new.txt", id2)); OK(vault_rename(v, id, L"f1.bin") && by_name(v, L"f1 (2).bin", id2));
    { Wr *z = wr_new(v); OK(wr_add(z, "changed", 7) && wr_done(z, L"x", 0, id, 1, id2)); OK(memcmp(id, id2, 16) && same(v, id2, "changed", 7) && by_name(v, L"f1 (2).bin", id)); files_path(L"v", id2, p); OK(there(p)); }
    { Wr *z = wr_new(v); wr_add(z, b, 100000); wr_drop(z); }
    int n = count(v); OK(n == 8); OK(vault_backup(v, at(L"bk"), &pr, &cp) && cp == 8); OK(vault_backup(v, at(L"bk"), &pr, &cp) && cp == 0);
    wchar_t code[16]; swprintf(code, 16, L"%06u", totp_at(otp, 20, totp_step())); OK(vault_code(v, code) == CODE_OK); OK(vault_code(v, code) == CODE_USED); { u8 o2[20]; wchar_t c2[16]; memset(o2, 9, 20); swprintf(c2, 16, L"%06u", totp_at(o2, 20, totp_step())); OK(code_check(o2, c2) == CODE_OK); OK(code_check(o2, c2) == CODE_USED); } OK(vault_code(v, L"12345") == CODE_WRONG);
    vault_close(v);

    OK(vault_open(at(L"v"), "wrong horse", NULL, &v) == V_BADKEY); OK(vault_open(at(L"nothing"), "x", NULL, &v) == V_NOFILE);
    OK(vault_open(at(L"v"), NULL, rec, &v) == V_OK && count(v) == n); rec[0] ^= 1; vault_close(v); OK(vault_open(at(L"v"), NULL, rec, &v) == V_BADKEY); rec[0] ^= 1;
    OK(vault_open(at(L"v"), "correct horse", NULL, &v) == V_OK && !vault_repaired(v)); for (int i = 0; i < 7; i++) OK(same(v, ids[i], b, sz[i]));
    rnd(o2, 20); OK(vault_password_ok(v, "correct horse") && !vault_password_ok(v, "x")); OK(vault_rekey(v, "battery staple", o2, NULL)); vault_close(v);
    OK(vault_open(at(L"v"), "correct horse", NULL, &v) == V_BADKEY); wreck(at(L"v\\vault.key"), 80); OK(vault_open(at(L"v"), "battery staple", NULL, &v) == V_OK); vault_close(v);     /* second key file */

    /* damage: one flipped bit is noticed; a lost list is rebuilt; lost files come back from the backup */
    files_path(L"v", ids[6], p); wreck(p, 128 + 70000); OK(vault_open(at(L"v"), "battery staple", NULL, &v) == V_OK); OK(!same(v, ids[6], b, sz[6])); OK(!vault_export(v, ids[6], at(L"no.bin"), &pr) && !there(at(L"no.bin"))); memset(&pr, 0, sizeof pr); vault_close(v); wreck(p, 128 + 70000);
    wreck(at(L"v\\index.blc"), 100); OK(vault_open(at(L"v"), "battery staple", NULL, &v) == V_OK && vault_repaired(v) && count(v) == n); vault_close(v);
    DeleteFileW(at(L"v\\index.blc")); DeleteFileW(at(L"v\\index.old")); OK(vault_open(at(L"v"), "battery staple", NULL, &v) == V_OK && vault_repaired(v) && count(v) == n); for (int i = 0; i < 7; i++) OK(same(v, ids[i], b, sz[i])); vault_close(v);
    DeleteFileW(p); OK(vault_open(at(L"v"), "battery staple", NULL, &v) == V_OK); OK(!by_name(v, L"f6.bin", id)); OK(vault_backup(v, at(L"bk"), &pr, &cp) && by_name(v, L"f6.bin", id) && same(v, ids[6], b, sz[6]));
    OK(vault_delete(v, (const u8 (*)[16])ids, 2) && count(v) == n - 2); files_path(L"v", ids[1], p); files_path(L"bk", ids[1], q); OK(!there(p) && there(q)); OK(vault_backup(v, at(L"bk"), &pr, &cp) && !there(q));
    OK(vault_create(at(L"v3"), "another one", otp, rec, &w) == V_OK); OK(!vault_backup(w, at(L"bk"), &pr, &cp)); memset(&pr, 0, sizeof pr); vault_close(w);
    OK(vault_open(at(L"bk"), "battery staple", NULL, &w) == V_OK && count(w) == n - 2 && same(w, ids[6], b, sz[6])); vault_close(w);     /* a backup is a vault */

    /* import, then ruin the original */
    Source s; dump(at(L"secret.txt"), b, 200000); CreateHardLinkW(at(L"peek"), at(L"secret.txt"), NULL);
    OK(vault_import(v, at(L"secret.txt"), L"secret.txt", &s, &pr) && same(v, s.id, b, 200000)); OK(source_scramble(&s) == ORIG_LINKED && there(at(L"secret.txt"))); DeleteFileW(at(L"peek"));
    OK(vault_import(v, at(L"secret.txt"), L"secret.txt", &s, &pr)); HANDLE spy = CreateFileW(at(L"secret.txt"), GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL); OK(spy != INVALID_HANDLE_VALUE);
    OK(source_scramble(&s) == ORIG_GONE && !there(at(L"secret.txt"))); u8 *z = malloc(200000); DWORD got = 0; ReadFile(spy, z, 200000, &got, NULL); CloseHandle(spy); int hit = 0; for (int i = 0; i < 200000; i++) hit += z[i] == b[i]; OK(got == 200000 && hit < 2000); free(z);
    dump(at(L"ro.txt"), "read only", 9); SetFileAttributesW(at(L"ro.txt"), FILE_ATTRIBUTE_READONLY); OK(vault_import(v, at(L"ro.txt"), L"ro.txt", &s, &pr)); OK(source_scramble(&s) == ORIG_LOCKED && there(at(L"ro.txt"))); SetFileAttributesW(at(L"ro.txt"), 0);
    OK(vault_export(v, ids[6], at(L"out.bin"), &pr)); size_t m; u8 *x = slurp(at(L"out.bin"), &m); OK(x && m == sz[6] && !memcmp(x, b, m)); free(x); OK(!vault_export(v, ids[6], at(L"out.bin"), &pr));
    vault_close(v); free(b);
}
static void t_scratch(void) {                                            /* read while it grows, and nothing readable on disk */
    File *f = temp_new(); Io *io = io_open(f); char t[64]; OK(f && io); int ok = 1; u64 n = 0;
    for (int i = 0; i < 40000; i++) { int l = sprintf(t, "line %d plaintext\n", i); ok &= file_add(f, t, l); n += l; if (i % 37 == 0) { char g[64]; ok &= io_read(io, n - l, g, l) && !memcmp(g, t, l); } }
    OK(ok && file_size(f) == n); OK(!io_read(io, n - 1, t, 2));
#ifndef __linux__                                                         /* there, a scratch file has no name that could be looked up */
    wchar_t d[MAX_PATH], p[MAX_PATH * 2]; GetTempPathW(MAX_PATH, d); swprintf(p, 500, L"%lsBLCIT2\\*.tmp", d); WIN32_FIND_DATAW w; HANDLE h = FindFirstFileW(p, &w); int seen = 0, leak = 0;
    if (h != INVALID_HANDLE_VALUE) do { swprintf(p, 500, L"%lsBLCIT2\\%ls", d, w.cFileName); size_t m; u8 *b = slurp(p, &m); if (b) { seen++; for (size_t i = 0; i + 9 < m; i++) if (!memcmp(b + i, "plaintext", 9)) leak = 1; free(b); } } while (FindNextFileW(h, &w)); FindClose(h);
    OK(seen && !leak);
#endif
    io_close(io); file_free(f);
}
static void t_view(Vault *v) {                                           /* 300 MB through a 256 MB window, from several places */
    Wr *w = wr_new(v); u32 *b = malloc(1 << 20); u8 id[16]; int ok = 1; for (u32 i = 0; i < 300; i++) { for (u32 k = 0; k < 262144; k++) b[k] = i * 262144 + k; ok &= wr_add(w, b, 1 << 20); }
    ok &= wr_done(w, L"big.bin", 0, NULL, 1, id); OK(ok); File *f = vault_file(v, id); const u32 *p = (const u32 *)view_open(f); OK(p != NULL);
    for (u32 pass = 0; p && pass < 2; pass++) for (u32 i = 0; i < 300u * 262144; i += 251) if (p[i] != i) { ok = 0; break; }
    for (int i = 0; p && i < 3000; i++) { u32 k = r32() % (300u * 262144); if (p[k] != k) ok = 0; }
    OK(ok); view_close((const char *)p); file_free(f); vault_delete(v, (const u8 (*)[16])id, 1); free(b);
}
typedef struct { const u8 *b; size_t n, at; } Mem;
static int mget(void *c, u8 *p, size_t cap) { Mem *m = c; size_t k = m->n - m->at; if (k > cap) k = cap; if (k > 777) k = 777; memcpy(p, m->b + m->at, k); m->at += k; return (int)k; }
typedef struct { u8 *b; size_t n, cap; } Out;
static int mput(void *c, const u8 *p, size_t n) { Out *o = c; if (o->n + n > o->cap) return 0; memcpy(o->b + o->n, p, n); o->n += n; return 1; }
static void t_deflate(void) {
    static const size_t sz[] = { 0, 1, 2, 3, 100, 65534, 65535, 65536, 131070, 200000, 1000003 }; u8 *a = malloc(1000003);
    for (int kind = 0; kind < 6; kind++) for (int k = 0; k < 11; k++) {
        size_t n = sz[k]; for (size_t i = 0; i < n; i++) a[i] = kind == 0 ? 0 : kind == 1 ? (u8)r32() : kind == 2 ? "the quick brown fox "[i % 20] : kind == 3 ? (u8)('a' + r32() % 4) : kind == 4 ? (u8)(r32() % 100 < 97 ? 'x' : r32()) : (i > 32768 && r32() % 50 ? a[i - 32768] : (u8)r32());
        Out z = { malloc(n + n / 10 + 1000), 0, n + n / 10 + 1000 }, o = { malloc(n + 1), 0, n }; Defl *d = defl_new(mput, &z); size_t i = 0; while (i < n) { size_t s = r32() % 70000 + 1; if (s > n - i) s = n - i; defl_add(d, a + i, s); i += s; }
        OK(defl_end(d)); defl_free(d); Mem m = { z.b, z.n, 0 }; In *in = calloc(1, sizeof *in); in->get = mget; in->gx = &m;
        int r = inflate(in, mput, &o); if (r != 1 || o.n != n || memcmp(o.b, a, n)) printf("  kind %d size %zu\n", kind, n); OK(r == 1 && o.n == n && !memcmp(o.b, a, n)); if (kind == 0 && n == 1000003) OK(z.n < 3000); if (kind == 1) OK(z.n < n + n / 1000 + 100);
        for (int t = 0; t < 20 && z.n; t++) { Mem q = { z.b, z.n, 0 }; size_t w = r32() % z.n; u8 old = z.b[w]; z.b[w] = (u8)r32(); o.n = 0; memset(in, 0, sizeof *in); in->get = mget; in->gx = &q; inflate(in, mput, &o); z.b[w] = old; }     /* must not crash */
        free(in); free(z.b); free(o.b);
    }
    free(a);
}
static int cell(Csv *c, u32 row, int col, const char *want) {
    Block *b = block_load(c, c->h, row / 64); const char *p, *t = ""; u32 n = 0, m; Field f; Buf s = {0}; int ok = 0; if (b && row_of_block(c, b, row % 64, &p, &n)) { const char *e = p + n; for (int i = 0; next_field(c, &p, e, &f); i++) if (i == col) { t = field_text(&f, &s, &m); ok = m == strlen(want) && !memcmp(t, want, m); if (!ok) printf("  got \"%.*s\"\n", (int)m, t); } } block_free(b); free(s.b); return ok;
}
static void t_tables(Vault *v) {
    u8 id[16], id2[16]; Prog pr = {0}; char *b = malloc(20 << 20); size_t n = sprintf(b, "id,name,score\r\n"); int rows = 200000;
    for (int i = 0; i < rows; i++) n += sprintf(b + n, "%d,\"n, \"\"%d\"\"\",%d\r\n", i, i % 1000, (i * 7919) % rows);
    OK(put_item(v, L"t.csv", b, n, id)); File *f = vault_file(v, id); Csv *c = csv_open(f, 0, 1, 1, &pr); file_free(f); OK(c && csv_index(c, &pr) && c->nrows == (u64)rows + 1 && c->ncols == 3 && cell(c, 1235, 1, "n, \"234\""));
    Cond k; u64 *bits = NULL, cnt = 0; cond_set(&k, 1, OP_CONTAINS, "\"77\"", 4); OK(csv_filter(c, &k, 1, 0, &pr, &bits, &cnt) && cnt == 200); SortInfo si; u32 *o = csv_sort(c, bits, cnt, 2, 1, &pr, &si); OK(o && si.numeric); Totals t; OK(csv_totals(c, NULL, 0, &pr, &t) && t.sum == (double)rows * (rows - 1) / 2);
    Wr *w = wr_new(v); OK(csv_export(c, bits, o, cnt, 1, w, &pr) && wr_done(w, L"rows.csv", 0, NULL, 1, id2)); csv_close(c); f = vault_file(v, id2); c = csv_open(f, 0, 1, 1, &pr); file_free(f); OK(c && csv_index(c, &pr) && c->nrows == 201 && cell(c, 0, 2, "score")); csv_close(c); free(bits); free(o);
    f = vault_file(v, id); c = csv_open(f, 1, 0, 0, &pr); file_free(f); OK(c && csv_index(c, &pr) && c->nrows == (u64)rows + 1 && c->ncols == 1 && cell(c, 1, 0, "0,\"n, \"\"0\"\"\",0")); csv_close(c);      /* plain lines */
    n = sprintf(b, "{\"info\":1,\"people\":["); for (int i = 0; i < 50000; i++) n += sprintf(b + n, "%s{\"id\":%d,\"at\":{\"city\":\"Kisumu %d\"}}", i ? "," : "", i, i); n += sprintf(b + n, "]}");
    OK(put_item(v, L"p.json", b, n, id)); f = vault_file(v, id); Json *j = json_open(f, L"p.json", &pr); file_free(f); OK(j && json_count(j) == 2); if (j) { c = json_begin(j, &pr); OK(c && json_load(j, json_default(j), c, &pr) && c->nrows == 50001 && cell(c, 0, 1, "at.city") && cell(c, 40001, 1, "Kisumu 40000")); csv_close(c); json_close(j); }
    static const wchar_t u16[] = L"\xFEFF[{\"a\":\"caf\u00e9\"},{\"a\":\"x\"}]"; OK(put_item(v, L"u.json", u16, sizeof u16 - 2, id)); f = vault_file(v, id); j = json_open(f, L"u.json", &pr); file_free(f); OK(j != NULL); if (j) { c = json_begin(j, &pr); OK(c && json_load(j, 0, c, &pr) && cell(c, 1, 0, "caf\xC3\xA9")); csv_close(c); json_close(j); }
    OK(!pr.failed); if (pr.failed) printf("  %ls\n", pr.err); free(b);
}
static void t_excel(Vault *v) {                                          /* x.xlsx is made by tests/make.py */
    Source s; Prog pr = {0}; OK(vault_import(v, at(L"x.xlsx"), L"x.xlsx", &s, &pr)); source_close(&s); File *f = vault_file(v, s.id); OK(xlsx_probe(f) == 1); Xlsx *x = xlsx_open(f, &pr); file_free(f); OK(x && xlsx_count(x) == 1); if (!x) return;
    Csv *t = xlsx_begin(x, 1, &pr); OK(t && xlsx_load(x, 0, t, &pr) && t->nrows == 3 && cell(t, 1, 0, "Achieng") && cell(t, 2, 1, "42.5")); csv_close(t); xlsx_close(x);
}
/* Files made by Python (tests/make.py) are read here, and a zip made here is checked by Python. */
static int inside(Peek *a, const wchar_t *name, const void *b, size_t n) {      /* one file inside, unpacked and compared */
    Prog pr = {0}; int i = 0; while (i < peek_count(a) && wcscmp(peek_item(a, i)->name, name)) i++; if (i == peek_count(a) || peek_item(a, i)->size != n) return 0;
    File *f = peek_read(a, i, &pr); Io *io = f ? io_open(f) : NULL; u8 *t = malloc(n + 1); int ok = io && file_size(f) == n && io_read(io, 0, t, n) && !memcmp(t, b, n); io_close(io); file_free(f); free(t); return ok;
}
static void t_peek(Vault *v, u8 (*id)[16], const wchar_t **n, const u8 *big, size_t m) {       /* looking inside changes nothing in the vault */
    Prog pr = {0}; int before = count(v); Peek *a; File *f;
#define PEEK(i) (f = vault_file(v, id[i]), a = peek_open(f, n[i], &pr), file_free(f), a)
    OK(PEEK(0) && peek_count(a) == 3 && inside(a, L"dir/big.txt", big, m) && inside(a, L"caf\u00e9.txt", "hi", 2) && inside(a, L"empty.txt", "", 0)); peek_free(a);
    OK(PEEK(1) && peek_count(a) == 1 && inside(a, L"big.txt", big, m)); peek_free(a);
    for (int i = 2; i < 4; i++) { OK(PEEK(i) && peek_count(a) == 2 && inside(a, L"dir/big.txt", big, m)); peek_free(a); }
    OK(PEEK(4) && peek_single(a) && peek_count(a) == 1 && inside(a, L"d.txt", big, m)); peek_free(a);
    { wchar_t l[400] = L""; for (int i = 0; i < 150; i++) wcscat(l, L"n"); wcscat(l, L"/caf\u00e9.txt"); OK(PEEK(5) && peek_count(a) == 2 && inside(a, l, "pax", 3) && inside(a, L"z.txt", "", 0)); peek_free(a); }
    OK(PEEK(6) && inside(a, L"up.txt", "x", 1)); peek_free(a);
    OK(PEEK(7) && !(f = peek_read(a, 0, &pr)) && wcsstr(pr.err, L"password")); peek_free(a); memset(&pr, 0, sizeof pr);
    OK(PEEK(8) && !(f = peek_read(a, 0, &pr)) && pr.failed); peek_free(a); memset(&pr, 0, sizeof pr);
    pr.cancel = 1; OK(!PEEK(3) && !pr.failed); memset(&pr, 0, sizeof pr); OK(count(v) == before);
    OK(count(v) == before);
}
static void t_torn(int k) {
    static const wchar_t *n[] = { L"a.zip", L"stored.zip", L"b.tar", L"c.tar.gz", L"d.txt.gz" }; Peek *a; File *f; seed = 1000 + k;
    /* damaged and cut-off archives: an error or a wrong size, never a crash */
    { size_t z; u8 *b = slurp(at(n[k]), &z); if (!b) { OK(0); return; } for (int t = 0; t < 60; t++) { u8 *c = malloc(z); memcpy(c, b, z); size_t l = z; if (t % 3 == 0) l = r32() % z; else for (int q = 0; q < 1 + t % 4; q++) c[t % 3 == 1 ? z - 1 - r32() % (z < 300 ? z : 300) : r32() % (z < 1500 ? z : 1500)] = (u8)r32();
        File *w = temp_new(); if (l) file_add(w, c, l); Prog p = {0}; a = peek_open(w, n[k], &p); file_free(w); for (int i = 0; a && i < peek_count(a) && i < 4; i++) { f = peek_read(a, i, &p); file_free(f); } peek_free(a); free(c); } free(b); }
}
static void t_archives(Vault *v) {
    static const wchar_t *n[] = { L"a.zip", L"stored.zip", L"b.tar", L"c.tar.gz", L"d.txt.gz", L"pax.tar", L"evil.zip", L"locked.zip", L"broken.zip", L"x.xlsx" }; u8 id[10][16], ids[8][16], z[16]; Source s; Prog pr = {0}; int k = 0, c;
    if (!there(at(L"a.zip"))) { printf("(run tests/make.py first for the archive tests)\n"); return; }
    for (int i = 0; i < 10; i++) { OK(vault_import(v, at(n[i]), n[i], &s, &pr)); memcpy(id[i], s.id, 16); source_close(&s); }
    size_t m; u8 *big = slurp(at(L"big.txt"), &m); u8 q[16];
    t_peek(v, id, n, big, m);
    OK(archive_extract(v, id[0], &pr, &c) && c == 3); OK(by_name(v, L"a/dir/big.txt", q) && same(v, q, big, m)); OK(by_name(v, L"a/caf\u00e9.txt", q) && by_name(v, L"a/empty.txt", q));
    OK(archive_extract(v, id[1], &pr, &c) && c == 1 && by_name(v, L"stored/big.txt", q) && same(v, q, big, m));
    OK(archive_extract(v, id[2], &pr, &c) && c == 2 && by_name(v, L"b/dir/big.txt", q) && same(v, q, big, m));
    OK(archive_extract(v, id[3], &pr, &c) && c == 2 && by_name(v, L"c/dir/big.txt", q) && same(v, q, big, m));
    OK(archive_extract(v, id[4], &pr, &c) && c == 1 && by_name(v, L"d.txt", q) && same(v, q, big, m));
    OK(archive_extract(v, id[5], &pr, &c) && c == 2); { wchar_t l[400] = L"pax/"; for (int i = 0; i < 150; i++) wcscat(l, L"n"); wcscat(l, L"/caf\u00e9.txt"); OK(by_name(v, l, q) && same(v, q, "pax", 3)); }
    OK(archive_extract(v, id[6], &pr, &c) && by_name(v, L"evil/up.txt", q)); OK(!pr.failed);
    int before = count(v); OK(!archive_extract(v, id[7], &pr, &c) && wcsstr(pr.err, L"password")); memset(&pr, 0, sizeof pr); OK(!archive_extract(v, id[8], &pr, &c) && count(v) == before); memset(&pr, 0, sizeof pr);
    by_name(v, L"a/dir/big.txt", ids[k++]); by_name(v, L"a/caf\u00e9.txt", ids[k++]); by_name(v, L"a/empty.txt", ids[k++]); memcpy(ids[k++], id[0], 16);
    OK(zip_make(v, (const u8 (*)[16])ids, k, L"mine.zip", &pr, z)); DeleteFileW(at(L"mine.zip")); OK(vault_export(v, z, at(L"mine.zip"), &pr)); OK(archive_extract(v, z, &pr, &c) && c == 4 && by_name(v, L"mine/a/dir/big.txt", q) && same(v, q, big, m));
    File *f = vault_file(v, id[9]); OK(xlsx_probe(f) == 1); Xlsx *x = xlsx_open(f, &pr); file_free(f); OK(x && xlsx_count(x) == 1); if (x) { Csv *t = xlsx_begin(x, 1, &pr); OK(t && xlsx_load(x, 0, t, &pr) && t->nrows == 3 && cell(t, 1, 0, "Achieng") && cell(t, 2, 1, "42.5")); csv_close(t); xlsx_close(x); }
    free(big);
}
/* ---------- single-file vaults ---------- */
static const char *PW = "correct horse";
static u8 lastRec[20];
static Vault *mk(const wchar_t *n, u8 vid[16]) { u8 a[20]; Vault *v = NULL; if (vid[0] == 0) { rnd(vid, 16); vid[0] |= 1; } rnd(a, 20); memcpy(lastRec, a, 20); OK(vault_make(at(n), L"Work", vid, PW, a, a, &v) == V_OK); return v; }
static Vault *re(const wchar_t *n) { Vault *v = NULL; int r = vault_open(at(n), PW, NULL, &v); if (r) printf("  open: %d\n", r); OK(r == V_OK); return v; }
static int edit(Vault *v, u8 id[16], const char *text) { Wr *w = wr_new(v); return w && wr_add(w, text, strlen(text)) && wr_done(w, L"x", 0, id, 1, id); }
static int has(Vault *v, const wchar_t *name, const char *text) { u8 id[16]; int ok = by_name(v, name, id) && same(v, id, text, strlen(text)); if (!ok) { printf("  no %ls = %s; it has:", name, text); Item *it; int n = vault_list(v, &it); for (int i = 0; i < n; i++) printf(" [%ls]", it[i].name); printf("\n"); items_free(it, n); } return ok; }
static u64 fsize(const wchar_t *p) { WIN32_FILE_ATTRIBUTE_DATA a; return GetFileAttributesExW(p, 0, &a) ? (u64)a.nFileSizeHigh << 32 | a.nFileSizeLow : 0; }
static void t_box(void) {
    static const size_t sz[] = { 0, 1, 65535, 65536, 65537, 131072, 3000001 }; u8 *b = malloc(3000001), ids[8][16], vid[16] = {0}, id[16], id2[16], otp[20], rec[20]; Vault *v, *w; Prog pr = {0}; int cp; wchar_t p[800], lb[64], code[11], c2[11];
    for (int i = 0; i < 3000001; i++) b[i] = (u8)r32();
    rnd(vid, 16); rnd(otp, 20); rnd(rec, 20); OK(vault_make(at(L"one.blcit"), L"Caf\u00e9 work", vid, PW, otp, rec, &v) == V_OK); if (!v) return;
    OK(vault_open(at(L"one.blcit"), PW, NULL, &w) == V_INUSE); OK(vault_exists(at(L"one.blcit"))); OK(vault_make(at(L"one.blcit"), L"x", vid, PW, otp, rec, &w) != V_OK);
    for (int i = 0; i < 7; i++) { swprintf(p, 60, L"f%d.bin", i); OK(put_item(v, p, b, sz[i], ids[i])); OK(same(v, ids[i], b, sz[i])); }
    OK(put_item(v, L"F1.BIN", b, 5, id) && by_name(v, L"F1 (2).BIN", id2) && !memcmp(id, id2, 16)); OK(vault_rename(v, id, L"docs/new.txt") && by_name(v, L"docs/new.txt", id2));
    for (int i = 0; i < 250; i++) { char t[20]; sprintf(t, "edit %d", i); if (!edit(v, id, t)) { OK(0); break; } } OK(has(v, L"docs/new.txt", "edit 249"));
    { Wr *z = wr_new(v); wr_add(z, b, 1000000); wr_drop(z); } { Wr *x = wr_new(v), *y = wr_new(v); for (int i = 0; i < 29; i++) { wr_add(x, b + i * 100000, 100000); wr_add(y, b + i * 50000, 50000); } OK(wr_done(x, L"two x", 0, NULL, 0, id) && wr_done(y, L"two y", 0, NULL, 1, id2) && same(v, id, b, 2900000) && same(v, id2, b, 1450000)); }
    int n = count(v); OK(n == 10); vault_close(v);
    OK(vault_peek(at(L"one.blcit"), lb, code) && !wcscmp(lb, L"Caf\u00e9 work") && wcslen(code) == 10); vault_code10(vid, c2); OK(!wcscmp(code, c2));
    size_t m; u8 *x = slurp(at(L"one.blcit"), &m); int leak = 0; for (size_t i = 0; i + 20 < m; i++) if (!memcmp(x + i, L"docs", 8) || !memcmp(x + i, "edit 2", 6) || !memcmp(x + i, b + 1000, 16)) leak = 1; OK(m > 7000000 && !leak); free(x);
    OK(vault_open(at(L"one.blcit"), "wrong", NULL, &v) == V_BADKEY); OK(vault_open(at(L"one.blcit"), NULL, rec, &v) == V_OK && count(v) == n && !vault_repaired(v)); for (int i = 0; i < 7; i++) OK(same(v, ids[i], b, sz[i]));
    { wchar_t c[16]; swprintf(c, 16, L"%06u", totp_at(otp, 20, totp_step())); OK(vault_code(v, c) == CODE_OK); }

    /* backup: only what changed is copied, and it is a vault of its own */
    OK(vault_backup(v, at(L"bk\\one.blcit"), &pr, &cp) && cp == n); OK(vault_backup(v, at(L"bk\\one.blcit"), &pr, &cp) && cp == 0); OK(edit(v, id, "small") && vault_backup(v, at(L"bk\\one.blcit"), &pr, &cp) && cp == 1);
    OK(vault_delete(v, (const u8 (*)[16])ids + 6, 1)); n--; u64 before = fsize(at(L"bk\\one.blcit")); OK(vault_backup(v, at(L"bk\\one.blcit"), &pr, &cp) && cp == 0); OK(before && fsize(at(L"bk\\one.blcit")) <= before); w = re(L"bk\\one.blcit"); OK(count(w) == n && same(w, id, "small", 5) && same(w, ids[5], b, sz[5]));
    OK(put_item(w, L"only in the backup.txt", "hello", 5, id2)); OK(!vault_backup(v, at(L"bk\\one.blcit"), &pr, &cp)); vault_close(w); memset(&pr, 0, sizeof pr); OK(!vault_backup(v, at(L"bk\\one.blcit"), &pr, &cp) && wcsstr(pr.err, L"Merge")); memset(&pr, 0, sizeof pr);     /* changes made there are never lost */
    { Merge g; OK(vault_merge(v, at(L"bk\\one.blcit"), 0, 0, &g, &pr) && g.added == 1 && !g.both && !g.updated); OK(vault_merge(v, at(L"bk\\one.blcit"), 1, 0, &g, &pr) && has(v, L"only in the backup.txt", "hello")); n++; OK(vault_backup(v, at(L"bk\\one.blcit"), &pr, &cp)); }
    OK(vault_rekey(v, "battery staple", NULL, NULL)); vault_close(v); OK(vault_open(at(L"one.blcit"), PW, NULL, &v) == V_BADKEY); OK(vault_open(at(L"one.blcit"), "battery staple", NULL, &v) == V_OK); OK(vault_rekey(v, PW, NULL, NULL)); vault_close(v);

    /* damage */
    wreck(at(L"one.blcit"), 300); v = re(L"one.blcit"); OK(v && count(v) == n); vault_close(v); wreck(at(L"one.blcit"), 4096 + 300); v = re(L"one.blcit"); OK(v && count(v) == n); vault_close(v);
    wreck(at(L"one.blcit"), 8192 + 30); v = re(L"one.blcit"); OK(v && count(v) == n && same(v, ids[5], b, sz[5])); vault_close(v); wreck(at(L"one.blcit"), 12288 + 30); v = re(L"one.blcit"); OK(v && count(v) == n); vault_close(v);
    wreck(at(L"one.blcit"), 8192 + 30); wreck(at(L"one.blcit"), 12288 + 30); v = re(L"one.blcit"); OK(v && vault_repaired(v) && count(v) == n); if (v) { for (int i = 0; i < 6; i++) OK(same(v, ids[i], b, sz[i])); OK(has(v, L"docs/new.txt", "edit 249")); vault_close(v); }
    v = re(L"one.blcit"); OK(v && !vault_repaired(v) && count(v) == n); OK(!vault_backup(v, at(L"big.txt"), &pr, &cp)); memset(&pr, 0, sizeof pr);

    /* space comes back */
    { u64 a = fsize(at(L"one.blcit")); u8 *g = calloc(1, 40000000); OK(put_item(v, L"giant", g, 40000000, id2) && fsize(at(L"one.blcit")) > a + 30000000); OK(vault_delete(v, (const u8 (*)[16])id2, 1) && fsize(at(L"one.blcit")) < a + 1000000); free(g); }
    u8 many[40][16]; for (int i = 0; i < 40; i++) { swprintf(p, 60, L"m%d", i); put_item(v, p, b, 1000000 + i * 1000, many[i]); } u64 full = fsize(at(L"one.blcit")); for (int i = 0; i < 40; i += 2) vault_delete(v, (const u8 (*)[16])many + i, 1); OK(vault_slack(v) > 15000000);
    OK(vault_shrink(v, &pr)); u64 thin = fsize(at(L"one.blcit")); if (thin > full - 15000000) printf("  %llu -> %llu, slack %llu\n", full, thin, vault_slack(v)); OK(thin <= full - 15000000); for (int i = 1; i < 40; i += 2) OK(same(v, many[i], b, 1000000 + i * 1000)); OK(same(v, ids[5], b, sz[5]));
    vault_close(v); v = re(L"one.blcit"); for (int i = 1; i < 40; i += 2) OK(same(v, many[i], b, 1000000 + i * 1000)); vault_close(v); free(b);
}
static void t_merge(void) {
    u8 vid[16] = {0}, a1[16], b1[16], c1[16], d1[16], e1[16], x[16]; Merge m; Prog pr = {0}; int cp; Vault *pc = mk(L"pc.blcit", vid), *ph; if (!pc) return;
    put_item(pc, L"a.txt", "a0", 2, a1); put_item(pc, L"b.txt", "b0", 2, b1); put_item(pc, L"c.txt", "c0", 2, c1); put_item(pc, L"d.txt", "d0", 2, d1); put_item(pc, L"e.txt", "e0", 2, e1);
    OK(vault_backup(pc, at(L"phone.blcit"), &pr, &cp) && cp == 5); ph = re(L"phone.blcit"); u8 pa[16], pb[16]; memcpy(pa, a1, 16); memcpy(pb, b1, 16);
    /* a: edited on the phone only. b: edited on both. c: deleted on the phone. d: deleted on the PC. e: renamed on the phone. one new file on each */
    OK(edit(ph, pa, "a phone")); OK(edit(pc, b1, "b pc")); Sleep(30); OK(edit(ph, pb, "b phone") && edit(ph, pb, "b phone 2")); OK(vault_delete(ph, (const u8 (*)[16])c1, 1)); OK(vault_delete(pc, (const u8 (*)[16])d1, 1)); OK(vault_rename(ph, e1, L"new name.txt")); put_item(ph, L"from phone.txt", "p", 1, x); put_item(pc, L"from pc.txt", "q", 1, x);
    vault_close(ph); OK(vault_merge(pc, at(L"phone.blcit"), 0, 0, &m, &pr) && m.updated == 1 && m.both == 1 && m.added == 1 && m.delThere == 1 && m.delHere == 1 && m.renamed == 1); OK(has(pc, L"a.txt", "a0"));      /* looking changes nothing */
    CopyFileW(at(L"phone.blcit"), at(L"phone old.blcit"), FALSE);
    OK(vault_merge(pc, at(L"phone.blcit"), 1, 0, &m, &pr)); wchar_t dev[40] = L"", nm[80]; DWORD dn = 32; GetComputerNameW(dev, &dn); swprintf(nm, 80, L"b (from %ls).txt", dev);
    OK(has(pc, L"a.txt", "a phone")); OK(has(pc, L"b.txt", "b phone 2")); OK(has(pc, nm, "b pc")); OK(has(pc, L"c.txt", "c0")); OK(has(pc, L"new name.txt", "e0")); OK(has(pc, L"from phone.txt", "p")); OK(has(pc, L"from pc.txt", "q")); OK(count(pc) == 7);
    OK(vault_merge(pc, at(L"phone.blcit"), 1, 1, &m, &pr) && !m.added && !m.updated && !m.both && !m.delThere); OK(count(pc) == 7);      /* doing it again changes nothing, and the answer about c.txt holds */
    vault_close(pc); ph = re(L"phone.blcit"); OK(vault_merge(ph, at(L"pc.blcit"), 1, 1, &m, &pr) && m.delThere == 1); OK(count(ph) == 7); OK(has(ph, L"b.txt", "b phone 2") && has(ph, nm, "b pc") && has(ph, L"c.txt", "c0") && has(ph, L"from pc.txt", "q")); vault_close(ph);      /* both sides agree */
    pc = re(L"pc.blcit"); OK(vault_merge(pc, at(L"phone.blcit"), 0, 0, &m, &pr) && !m.added && !m.updated && !m.both && !m.delThere && !m.delHere && !m.renamed); OK(vault_backup(pc, at(L"phone.blcit"), &pr, &cp) && cp == 0);
    /* the other way round: the PC's edit is the later one */
    u8 q[16]; ph = re(L"phone.blcit"); OK(by_name(ph, L"b.txt", q) && edit(ph, q, "early")); Sleep(30); OK(by_name(pc, L"b.txt", q) && edit(pc, q, "late")); vault_close(ph); OK(vault_merge(pc, at(L"phone.blcit"), 1, 0, &m, &pr) && m.both == 1); OK(has(pc, L"b.txt", "late") && count(pc) == 8);
    vault_close(pc); ph = re(L"phone.blcit"); OK(vault_merge(ph, at(L"pc.blcit"), 1, 0, &m, &pr) && has(ph, L"b.txt", "late") && count(ph) == 8); by_name(ph, L"from pc.txt", q); vault_delete(ph, (const u8 (*)[16])q, 1); vault_close(ph); pc = re(L"pc.blcit"); OK(vault_merge(pc, at(L"phone.blcit"), 1, 1, &m, &pr) && m.delThere == 1 && count(pc) == 7);
    u8 other[16] = {0}; Vault *z = mk(L"other.blcit", other); vault_close(z); OK(!vault_merge(pc, at(L"other.blcit"), 1, 1, &m, &pr) && count(pc) == 7); memset(&pr, 0, sizeof pr); OK(!vault_backup(pc, at(L"other.blcit"), &pr, &cp)); vault_close(pc);
}
static u64 tree_sum(const wchar_t *dir) {                                /* a fingerprint of every byte, name and date in a folder */
    wchar_t p[900]; WIN32_FIND_DATAW f; u64 h = 7; swprintf(p, 900, L"%ls\\*", dir); HANDLE d = FindFirstFileW(p, &f); if (d == INVALID_HANDLE_VALUE) return 0;
    do { if (f.cFileName[0] == '.' || !wcscmp(f.cFileName, L"in-use.lock")) continue; swprintf(p, 900, L"%ls\\%ls", dir, f.cFileName); u64 k = 3; for (wchar_t *c = f.cFileName; *c; c++) k = k * 131 + *c;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) k += tree_sum(p); else { size_t n; u8 *b = slurp(p, &n); if (!b) k += 99; else { for (size_t i = 0; i < n; i++) k = k * 1099511628211ull + b[i]; free(b); } k += f.ftLastWriteTime.dwLowDateTime; } h += k * k; } while (FindNextFileW(d, &f)); FindClose(d); return h;
}
static void t_convert(void) {
    u8 otp[20], rec[20], *b = malloc(5000000), id[16], i2[16]; Vault *v, *w; Prog pr = {0}; int n, miss, cp; wchar_t p[80]; rnd(otp, 20); rnd(rec, 20); for (int i = 0; i < 5000000; i++) b[i] = (u8)r32();
    OK(vault_create(at(L"old"), PW, otp, rec, &v) == V_OK); for (int i = 0; i < 60; i++) { swprintf(p, 80, L"dir%d/f%d.bin", i % 5, i); OK(put_item(v, p, b + i, i < 3 ? (size_t)i * 65536 : i == 3 ? 4900000 : (size_t)i * 3001, id)); }
    { Wr *z = wr_new(v); wr_add(z, "new", 3); OK(wr_done(z, L"", 0, id, 1, i2)); } u64 sum = tree_sum(at(L"old")); OK(sum);
    OK(vault_convert(v, at(L"new.blcit"), L"Mine", &pr, &n, &miss) && n == 60 && !miss); OK(tree_sum(at(L"old")) == sum);                /* the old vault has not changed by one byte */
    OK(!vault_convert(v, at(L"new.blcit"), L"Mine", &pr, &n, &miss)); OK(fsize(at(L"new.blcit")) > 1000000); memset(&pr, 0, sizeof pr); pr.cancel = 1; OK(!vault_convert(v, at(L"stop.blcit"), L"Mine", &pr, &n, &miss) && !there(at(L"stop.blcit"))); memset(&pr, 0, sizeof pr);
    OK(vault_open(at(L"new.blcit"), PW, NULL, &w) == V_OK && count(w) == 60); for (int i = 0; i < 59; i++) { swprintf(p, 80, L"dir%d/f%d.bin", i % 5, i); OK(by_name(w, p, id) && same(w, id, b + i, i < 3 ? (size_t)i * 65536 : i == 3 ? 4900000 : (size_t)i * 3001)); } OK(has(w, L"dir4/f59.bin", "new")); OK(edit(w, i2, "changed in the new one")); vault_close(w); OK(tree_sum(at(L"old")) == sum && has(v, L"dir4/f59.bin", "new"));
    OK(vault_open(at(L"new.blcit"), NULL, rec, &w) == V_OK); { wchar_t c[16]; swprintf(c, 16, L"%06u", totp_at(otp, 20, totp_step())); OK(vault_code(w, c) == CODE_OK); } vault_close(w);
    /* a damaged file in the old vault: say so, and leave nothing half-made */
    by_name(v, L"dir3/f3.bin", id); wchar_t q[800]; files_path(L"old", id, q); wreck(q, 300000); OK(!vault_convert(v, at(L"bad.blcit"), L"Mine", &pr, &n, &miss) && !there(at(L"bad.blcit"))); memset(&pr, 0, sizeof pr); wreck(q, 300000);
    OK(vault_backup(v, at(L"oldbk"), &pr, &cp) && cp == 60); vault_close(v); free(b);
}
/* Power cuts. Every write is recorded; the file is then rebuilt as a disk might have left it at some moment:
   everything before the last flush is there, and of the writes after it any may be missing, cut short or out of order. */
typedef struct { int op; u64 off; size_t n; u8 *b; int mark; } Op;
static Op *ops; static int nops, cops, mark;
static void tap(int op, u64 off, const void *p, size_t n) { if (nops == cops) ops = realloc(ops, (cops = cops * 2 + 1024) * sizeof *ops); u8 *b = NULL; if (n) { b = malloc(n); memcpy(b, p, n); } ops[nops++] = (Op){ op, off, n, b, mark }; }
static void t_crash(int part) {
    enum { STEPS = 90, FILES = 6 }; static char text[STEPS + 1][FILES][24]; static u8 ids[FILES][16]; u8 vid[16] = {0}, id[16]; u8 *b = malloc(400000); for (int i = 0; i < 400000; i++) b[i] = (u8)r32(); static int blob[STEPS + 1]; int nb = 0; static u8 bids[STEPS][16]; Prog pr = {0};
    wchar_t fn[4][20]; for (int i = 0; i < 4; i++) swprintf(fn[i], 20, L"%ls%d%ls", i == 0 ? L"crash" : i == 1 ? L"cut" : L"out", part, i == 2 ? L".out" : L".blcit");
    seed = 7 + part * 1000; Vault *v = mk(fn[0], vid); if (!v) return; vault_close(v); size_t n0; u8 *base = slurp(at(fn[0]), &n0); v = re(fn[0]); vault_tap = tap; mark = 0;
    for (int s = 0; s < STEPS; s++) {                                    /* state s+1 differs from state s by exactly one finished action */
        memcpy(text[s + 1], text[s], sizeof text[0]); blob[s + 1] = blob[s]; int f = r32() % FILES, k = r32() % 10; mark = s + 1; wchar_t nm[20]; swprintf(nm, 20, L"t%d", f);
        if (k < 6) { char t[24]; sprintf(t, "file %d step %d", f, s); if (text[s][f][0]) { OK(edit(v, ids[f], t)); } else OK(put_item(v, nm, t, strlen(t), ids[f])); strcpy(text[s + 1][f], t); }
        else if (k == 6 && text[s][f][0]) { OK(vault_delete(v, (const u8 (*)[16])ids + f, 1)); text[s + 1][f][0] = 0; }
        else if (k == 7 && nb) { OK(vault_delete(v, (const u8 (*)[16])bids + --nb, 1)); blob[s + 1]--; }
        else if (k == 8) OK(vault_shrink(v, &pr));
        else { OK(put_item(v, L"blob", b, 150000 + r32() % 250000, bids[nb++])); blob[s + 1]++; }
    }
    vault_tap = NULL; vault_close(v); int worst = 0, tries = 0; size_t cap = n0; for (int i = 0; i < nops; i++) if (ops[i].off + ops[i].n > cap) cap = ops[i].off + ops[i].n; u8 *img = calloc(1, cap);
    for (int t = 0; t < 400; t++) {
        int cut = t < 40 ? nops - t : (int)(r32() % (nops + 1)), safe = 0; if (cut < 0) cut = 0; for (int i = 0; i < cut; i++) if (ops[i].op == 1) safe = i;
        size_t len = n0; memset(img, 0, cap); memcpy(img, base, n0); int how = t % 4;
        int ord[4096], m = 0; for (int i = 0; i < cut; i++) if (i < safe) { if (ops[i].op == 2) { memset(img + ops[i].off, 0, len > ops[i].off ? len - ops[i].off : 0); len = ops[i].off; } else if (ops[i].op == 0) { memcpy(img + ops[i].off, ops[i].b, ops[i].n); if (ops[i].off + ops[i].n > len) len = ops[i].off + ops[i].n; } } else if (m < 4096) ord[m++] = i;
        if (how >= 2) for (int i = m - 1; i > 0; i--) { int j = r32() % (i + 1), z = ord[i]; ord[i] = ord[j]; ord[j] = z; }
        for (int i = 0; i < m; i++) { Op *o = &ops[ord[i]]; if (how && r32() % 2) continue; size_t n = o->n; if (how == 3 && r32() % 2 && n > 512) n = (r32() % (n / 512)) * 512; if (o->op == 2) { if (len > o->off) { memset(img + o->off, 0, len - o->off); len = o->off; } } else if (o->op == 0 && n) { memcpy(img + o->off, o->b, n); if (o->off + n > len) len = o->off + n; } }
        dump(at(fn[1]), img, len); int st = cut ? ops[cut - 1].mark : 0; Vault *c = NULL; int r = vault_open(at(fn[1]), NULL, lastRec, &c); tries++;
        if (r != V_OK) { printf("  cut at %d of %d (step %d, way %d): open says %d\n", cut, nops, st, how, r); OK(0); if (++worst > 5) break; continue; }
        int hit = 0; for (int s = st; !hit && s >= 0 && s >= st - 1; s--) {        /* must be exactly the state before or after the action */
            Item *it; int n = vault_list(c, &it), good = 1, bl = 0, tx = 0; for (int i = 0; i < n; i++) bl += !wcsncmp(it[i].name, L"blob", 4); items_free(it, n); for (int f = 0; f < FILES; f++) if (text[s][f][0]) { wchar_t nm[20]; swprintf(nm, 20, L"t%d", f); tx++; if (!by_name(c, nm, id) || !same(c, id, text[s][f], strlen(text[s][f]))) good = 0; }
            hit = good && bl == blob[s] && n == bl + tx;
        }
        Item *it; int n = vault_list(c, &it), whole = 1; for (int i = 0; i < n; i++) { Prog q = {0}; DeleteFileW(at(fn[2])); whole &= vault_export(c, it[i].id, at(fn[2]), &q); } items_free(it, n); if (!hit || !whole || vault_repaired(c)) { printf("  cut at %d of %d (step %d, way %d): %s%s%s\n", cut, nops, st, how, hit ? "" : "wrong state ", whole ? "" : "damaged file ", vault_repaired(c) ? "repair" : ""); OK(0); worst++; }
        OK(put_item(c, L"after", "still works", 11, id)); vault_close(c); if (worst > 5) break;
    }
    printf("  %d power cuts over %d writes\n", tries, nops); for (int i = 0; i < nops; i++) free(ops[i].b); nops = 0; free(img); free(base); free(b);
}
static void t_tries(void) {                                              /* seven wrong passwords, for both kinds of vault */
    u8 vid[16] = {0}, id[16], otp[20], rec[20]; Vault *v; Tries t; rnd(vid, 16); rnd(otp, 20); rnd(rec, 20); lstrcpyW(vault_tries_dir, at(L"")); wchar_t *z = vault_tries_dir + lstrlenW(vault_tries_dir) - 1; if (*z == '\\' || *z == '/') *z = 0;
    for (int k = 0; k < 2; k++) {
        const wchar_t *n = k ? L"tfolder" : L"t.blcit"; if (k) { OK(vault_create(at(n), PW, otp, rec, &v) == V_OK); } else OK(vault_make(at(n), L"T", vid, PW, otp, rec, &v) == V_OK);
        OK(put_item(v, L"keep.txt", "safe", 4, id)); vault_close(v);
        OK(vault_open(at(n), "no1", NULL, &v) == V_BADKEY && vault_open(at(n), "no2", NULL, &v) == V_BADKEY); vault_tries(at(n), &t); OK(t.count == 2 && t.when[1] >= t.when[0] && t.when[0]);
        OK(vault_open(at(n), PW, NULL, &v) == V_OK); vault_tries_clear(v, &t); OK(t.count == 2); vault_close(v); vault_tries(at(n), &t); OK(t.count == 0);
        for (int i = 0; i < 7; i++) OK(vault_open(at(n), "wrong", NULL, &v) == V_BADKEY); OK(vault_open(at(n), "wrong", NULL, &v) == V_LOCKED); OK(vault_open(at(n), PW, NULL, &v) == V_LOCKED); vault_tries(at(n), &t); OK(t.count == 7);
        if (!k) { wreck(at(n), 2048 + 20); OK(vault_open(at(n), PW, NULL, &v) == V_LOCKED); wreck(at(n), 300); OK(vault_open(at(n), PW, NULL, &v) == V_LOCKED); }        /* one damaged copy changes nothing */
        u8 not[20] = {0}; OK(vault_open(at(n), NULL, not, &v) == V_BADKEY); vault_tries(at(n), &t); OK(t.count == 7); OK(vault_open(at(n), NULL, rec, &v) == V_OK); OK(has(v, L"keep.txt", "safe")); vault_close(v); OK(vault_open(at(n), PW, NULL, &v) == V_LOCKED);         /* not cleared until the user has set a new password */
        OK(vault_open(at(n), NULL, rec, &v) == V_OK && vault_rekey(v, "a new password", NULL, NULL)); vault_tries_clear(v, &t); OK(t.count == 7); vault_close(v); OK(vault_open(at(n), "a new password", NULL, &v) == V_OK && has(v, L"keep.txt", "safe")); vault_close(v);
    }
    vault_tries_dir[0] = 0;
}
static void t_limit(void) {                                              /* a drive that cannot hold the whole vault */
    u8 vid[16] = {0}, id[16], *b = malloc(3000000); int cp; Prog pr = {0}; Merge m; for (int i = 0; i < 3000000; i++) b[i] = (u8)r32();
    Vault *v = mk(L"lim.blcit", vid), *w; if (!v) return; for (int i = 0; i < 4; i++) { wchar_t n[9]; swprintf(n, 9, L"g%d", i); OK(put_item(v, n, b, 3000000, id)); }
    vault_limit = 8000000; OK(!vault_backup(v, at(L"lim2.blcit"), &pr, &cp) && wcsstr(pr.err, L"4 GB")); printf("  %d copied, then: %ls\n", cp, pr.err); vault_limit = 0; memset(&pr, 0, sizeof pr); if (there(at(L"lim2.blcit"))) { w = re(L"lim2.blcit"); OK(count(w) == cp); vault_close(w); } OK(vault_backup(v, at(L"lim2.blcit"), &pr, &cp)); vault_close(v);
    vault_limit = 14000000; v = re(L"lim.blcit"); OK(v && !put_item(v, L"too much", b, 3000000, id) && count(v) == 4); OK(put_item(v, L"small", b, 1000, id) && count(v) == 5); OK(vault_backup(v, at(L"lim2.blcit"), &pr, &cp)); vault_close(v);
    vault_limit = 0; w = re(L"lim2.blcit"); OK(put_item(w, L"extra", b, 3000000, id)); vault_close(w); vault_limit = 14000000; v = re(L"lim.blcit"); OK(!vault_merge(v, at(L"lim2.blcit"), 1, 0, &m, &pr) && count(v) == 5); vault_close(v); vault_limit = 0; v = re(L"lim.blcit"); OK(count(v) == 5); vault_close(v); free(b);
}
#ifndef __linux__
/* test.exe <folder> bigconv <GB>: a folder vault with one huge file, made into a single file, copied, and merged */
static void bigconv(double gb) {
    u8 a[20] = { 5 }, id[16]; Vault *v, *w; Prog pr = {0}; int n, miss, cp; Merge m; u64 want = (u64)(gb * 1e9), h = 1; u8 *b = malloc(1 << 20); ULONGLONG t = GetTickCount64();
    OK(vault_create(at(L"huge"), PW, a, a, &v) == V_OK); Wr *z = wr_new(v); for (u64 d = 0; d < want; d += 1 << 20) { for (int i = 0; i < (1 << 20) / 8; i++) { h = h * 6364136223846793005ull + 1; ((u64 *)b)[i] = h; } if (!wr_add(z, b, 1 << 20)) { OK(0); break; } } OK(wr_done(z, L"huge.bin", 0, NULL, 1, id));
#define LAP(s) printf("  %s %.1f s\n", s, (GetTickCount64() - t) / 1000.0), fflush(stdout), t = GetTickCount64()
    LAP("made the old vault"); OK(vault_convert(v, at(L"huge.blcit"), L"Huge", &pr, &n, &miss) && n == 1); LAP("made into one file, checked twice"); vault_close(v); OK(vault_open(at(L"huge.blcit"), PW, NULL, &v) == V_OK); LAP("opened"); OK(vault_backup(v, at(L"huge2.blcit"), &pr, &cp) && cp == 1); LAP("backed up");
    OK(put_item(v, L"note", b, 100, id)); OK(vault_backup(v, at(L"huge2.blcit"), &pr, &cp) && cp == 1); LAP("backed up again after a small change"); w = re(L"huge2.blcit"); OK(edit(w, id, "phone")); vault_close(w); OK(vault_merge(v, at(L"huge2.blcit"), 1, 0, &m, &pr) && m.updated == 1 && has(v, L"note", "phone")); LAP("merged a small change");
    OK(by_name(v, L"huge.bin", id) && vault_delete(v, (const u8 (*)[16])id, 1)); OK(vault_shrink(v, &pr)); OK(fsize(at(L"huge.blcit")) < 10000000); LAP("deleted the huge file, space given back"); vault_close(v); PROCESS_MEMORY_COUNTERS c; GetProcessMemoryInfo(GetCurrentProcess(), &c, sizeof c); printf("  peak memory %llu MB\n", (u64)c.PeakWorkingSetSize / 1000000); free(b);
}
/* test.exe <folder> bench <GB>: a generated CSV of that size, stored in a vault and used from there */
static double secs(void) { LARGE_INTEGER a, f; QueryPerformanceCounter(&a); QueryPerformanceFrequency(&f); return (double)a.QuadPart / f.QuadPart; }
static void peak(const char *what, double t0) { PROCESS_MEMORY_COUNTERS m = { sizeof m }; GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m); printf("%-28s %6.1f s   peak memory %zu MB\n", what, secs() - t0, m.PeakWorkingSetSize >> 20); }
static void bench(double gb) {
    static const char *city[] = { "Kisumu", "Nairobi", "Mombasa", "Nakuru", "Eldoret" }; u8 a[20], id[16]; Vault *v; Prog pr = {0}; char *b = malloc(5 << 20); u64 row = 0, want = (u64)(gb * (1u << 30)); double t = secs();
    rnd(a, 20); OK(vault_make(at(L"bench.blcit"), L"Bench", a, "correct horse", a, a, &v) == V_OK); if (!v) return;
    Wr *w = wr_new(v); size_t n = sprintf(b, "id,city,name,amount,date,note\n"); int ok = 1;
    while (ok && wr_size(w) < want) { while (n < (4u << 20)) { u32 r = r32(); n += sprintf(b + n, "%llu,%s,Customer %u,%u.%02u,2026-%02u-%02u,order number %08x for the shop\n", ++row, city[r % 5], r % 100000, r % 90000, r % 100, r % 12 + 1, r % 28 + 1, r); } ok = wr_add(w, b, n); n = 0; }
    OK(ok && wr_done(w, L"big.csv", 0, NULL, 1, id)); peak("encrypt, store and check", t);
    t = secs(); File *f = vault_file(v, id); Csv *c = csv_open(f, 0, 1, 1, &pr); file_free(f); OK(c && csv_index(c, &pr) && c->nrows == row + 1); printf("%llu rows, %.2f GB\n", row, (double)c->size / (1u << 30)); peak("open and index", t);
    Cond k; u64 *bits = NULL, cnt = 0; cond_set(&k, -1, OP_CONTAINS, "customer 77777", 14); t = secs(); OK(csv_filter(c, &k, 1, 0, &pr, &bits, &cnt) && cnt); peak("search all columns", t); free(bits);
    SortInfo si; t = secs(); u32 *o = csv_sort(c, NULL, row, 3, 0, &pr, &si); OK(o && si.numeric); peak("sort by a number", t); if (pr.failed) printf("  %ls\n", pr.err); free(o); csv_close(c); vault_close(v); free(b);
}
#endif
/* ---------- the Black Box ---------- */
static Peek *bx(const wchar_t *n, const char *pass, BoxHow *h, Prog *p) { memset(p, 0, sizeof *p); h->pass = pass; h->deep = 1; return bb_open(NULL, at(n), n, h, p); }
static int where(Peek *a, const wchar_t *n) { for (int i = 0; a && i < peek_count(a); i++) if (!wcscmp(peek_item(a, i)->name, n)) return i; return -1; }
static int holds(Peek *a, const wchar_t *n, const void *b, size_t z) {
    int i = where(a, n), ok = 0; Prog p = {0}; if (i < 0 || peek_item(a, i)->size != z) return 0;
    File *f = peek_read(a, i, &p); Io *io = f ? io_open(f) : NULL; u8 *t = malloc(z + 1); ok = io && file_size(f) == z && (!z || (io_read(io, 0, t, z) && !memcmp(t, b, z))); io_close(io); file_free(f); free(t); return ok;
}
static int asked, answer; static int on_ask(void *c, const BoxSoFar *s) { (void)c; (void)s; asked++; return answer; }
static void t_blackbox(void) {
    Prog p; BoxHow h = {0}; Peek *a; size_t bn; u8 *big = slurp(at(L"src\\in\\big.txt"), &bn); File *f, *g; Peek *many; OK(big != NULL);
    /* locked and unlocked .bin files */
    OK(!bx(L"ssl.bin", NULL, &h, &p) && h.code == B_LOCKED); OK(!bx(L"ssl.bin", "wrong", &h, &p) || h.unsure);
    OK((a = bx(L"ssl.bin", "open-sesame-1", &h, &p)) && !h.unsure && h.skipped == 2 && peek_count(a) == 6 && holds(a, L"site/index.php", "<?php echo 1;\n", 14) && holds(a, L"site/a_b.txt", "colon", 5)); peek_free(a);
    OK(!bx(L"bnlock.bin", NULL, &h, &p) && h.code == B_LOCKED); OK(!bx(L"bnlock.bin", "not it at all", &h, &p) && h.code == B_BADPASS);
    OK((a = bx(L"bnlock.bin", "open-sesame-1", &h, &p)) && peek_count(a) == 2 && holds(a, L"in/note.txt", "secret note", 11) && holds(a, L"in/sub/d.txt", "deep", 4)); peek_free(a);
    OK((a = bx(L"bnopen.bin", NULL, &h, &p)) && holds(a, L"in/note.txt", "secret note", 11)); peek_free(a);
    /* every kind of archive */
    static const wchar_t *k[] = { L"t.7z", L"t.tar.xz", L"t.tar.bz2", L"t.tar.zst", L"t.rar" };
    for (int i = 0; i < 5; i++) { a = bx(k[i], NULL, &h, &p); if (!a) printf("  %ls: %ls\n", k[i], p.err); OK(a && peek_count(a) == 2 && holds(a, L"in/big.txt", big, bn) && holds(a, L"in/s.txt", "small", 5)); peek_free(a); }
    /* one wrong bit in the contents is always noticed */
    static const wchar_t *w[] = { L"t.7z", L"t.tar.xz", L"t.tar.bz2", L"t.tar.zst", L"t.rar", L"a.zip", L"c.tar.gz" };
    for (int i = 0; i < 7; i++) { size_t z; u8 *b = slurp(at(w[i]), &z); b[z / 2] ^= 4; File *q = temp_new(); file_add(q, b, z); memset(&p, 0, sizeof p); h.pass = NULL; a = bb_open(q, NULL, w[i], &h, &p); if (a) printf("  %ls: damage was missed\n", w[i]); OK(!a && h.code == B_DAMAGED); peek_free(a); file_free(q); free(b); }
    /* all the way down, and no further */
    a = bx(L"deep.bin", NULL, &h, &p); OK(a && peek_count(a) == 1 && wcsstr(peek_item(a, 0)->name, L"in.txt") && holds(a, peek_item(a, 0)->name, "bottom", 6)); peek_free(a);
    a = bx(L"mixed.bin", NULL, &h, &p); OK(a && peek_count(a) == 7); OK(holds(a, L"site/old/x/1.txt", "one", 3) && holds(a, L"site/old/2.txt", "two", 3)); OK(holds(a, L"site/dump.sql", "SELECT 1;", 9)); OK(where(a, L"site/doc.docx") >= 0 && where(a, L"site/bad.zip") >= 0 && where(a, L"site/old.zip") < 0); OK(holds(a, L"out.txt", "o", 1)); peek_free(a);
    a = bx(L"doc.bin", NULL, &h, &p); OK(a && peek_count(a) == 1 && where(a, L"doc.docx") == 0); peek_free(a); a = bx(L"text.bin", NULL, &h, &p); OK(a && holds(a, L"text.txt", "just words\n", 11)); peek_free(a);
    a = bx(L"odd.bin", NULL, &h, &p); OK(a && where(a, L"odd.dat") == 0); peek_free(a); OK(!bx(L"none.bin", NULL, &h, &p) && h.code == B_EMPTY);
    a = bx(L"links.bin", NULL, &h, &p); OK(a && peek_count(a) == 1 && h.skipped == 3); peek_free(a);
    /* zip bombs: asked, and stopped or carried on */
    h.ask = on_ask; answer = 0; asked = 0; h.maxOut = 50u << 20; OK(!bx(L"bomb.bin", NULL, &h, &p) && h.code == B_LIMIT && asked == 1); answer = 1; asked = 0; a = bx(L"bomb.bin", NULL, &h, &p); OK(a && asked == 2 && peek_item(a, 0)->size == 300u << 20); peek_free(a);
    h.maxOut = 0; h.maxFiles = 1000; answer = 0; asked = 0; OK(!bx(L"many.bin", NULL, &h, &p) && h.code == B_LIMIT && asked == 1); h.maxFiles = 0; asked = 0; a = bx(L"many.bin", NULL, &h, &p); OK(a && !asked && peek_count(a) == 3000); peek_free(a); h.ask = NULL;
    /* pictures and tables are read in the box too */
    BoxPic pic; size_t n; u8 *b = slurp(at(L"p.bmp"), &n); memset(&p, 0, sizeof p); f = temp_new(); file_add(f, b, n); OK(bb_picture(f, &pic, &p) && pic.w == 640 && pic.h == 400 && pic.px[(399 * 640 + 5) * 4] == 5 && pic.px[(399 * 640 + 5) * 4 + 1] == (399 & 255)); if (pic.px) VirtualFree(pic.px, 0, MEM_RELEASE); file_free(f); free(b);
    b = slurp(at(L"bad.bmp"), &n); f = temp_new(); file_add(f, b, n > 60 ? 60 : n); memset(&p, 0, sizeof p); bb_picture(f, &pic, &p); if (pic.px) VirtualFree(pic.px, 0, MEM_RELEASE); file_free(f); free(b);
    b = slurp(at(L"j.json"), &n); f = temp_new(); file_add(f, b, n); memset(&p, 0, sizeof p); g = bb_table(f, L"j.json", 1, &many, &p); OK(!g && many && peek_count(many) == 2); peek_free(many); file_free(g); file_free(f); free(b);
    b = slurp(at(L"x.xlsx"), &n); f = temp_new(); file_add(f, b, n); memset(&p, 0, sizeof p); g = bb_table(f, L"x.xlsx", 0, &many, &p); if (p.failed) printf("  %ls\n", p.err); OK(g || (many && peek_count(many) > 0)); if (g) OK(file_size(g) > 10); peek_free(many); file_free(g); file_free(f); free(b);
    f = temp_new(); file_add(f, "junk", 4); memset(&p, 0, sizeof p); g = bb_table(f, L"x.xlsx", 0, &many, &p); OK(!g && !many && p.failed); file_free(f);
    /* the virus scanner: the harmless file that every scanner reports on purpose */
    char e[80] = "X5O!P%@AP[4\\PZX54(P^)7CC)7}$"; strcat(e, "EICAR-STANDARD-"); strcat(e, "ANTIVIRUS-TEST-FILE!$H+H*"); memset(&p, 0, sizeof p);
    f = temp_new(); file_add(f, e, strlen(e)); int r = bb_scan(f, L"t.com", &p); if (r < 0) puts("  no virus scanner answers on this PC"); OK(r <= 0); file_free(f); f = temp_new(); file_add(f, "hello", 5); OK(bb_scan(f, L"h.txt", &p) != 0); file_free(f);
    OK(bb_can_run(L"a/b.EXE") && bb_can_run(L"x.php") && !bb_can_run(L"x.txt") && !bb_can_run(L"exe"));
    /* stopping, a helper that is missing, and one that lies */
    memset(&p, 0, sizeof p); p.cancel = 1; h.pass = NULL; OK(!bb_open(NULL, at(L"mixed.bin"), L"mixed.bin", &h, &p) && h.code == B_STOP);
    wchar_t was[1100]; wcscpy(was, bb_exe); wcscpy(bb_exe, at(L"nothing.exe")); OK(!bx(L"mixed.bin", NULL, &h, &p) && h.code == B_START); wcscpy(bb_exe, was); wcscpy(wcsrchr(bb_exe, '\\') + 1, L"liar.exe");
    if (there(bb_exe)) for (int i = 0; i < 13; i++) { char t[8]; h.maxOut = i == 10 ? 50u << 20 : 0; sprintf(t, "%d", i); a = bx(L"mixed.bin", t, &h, &p); if (a || (h.code != B_CRASH && h.code != B_LIMIT)) printf("  lie %d gave code %u\n", i, h.code); OK(!a); peek_free(a); }
    else puts("  liar.exe is missing"), bad++;
    for (int i = 0; i < 7; i++) {                                        /* 6: honest, but Excel files have no such message */
        wchar_t t[20]; swprintf(t, 20, L"%d.json", i == 6 ? 0 : i); f = temp_new(); file_add(f, "[1]", 3); memset(&p, 0, sizeof p); g = bb_table(f, t, i != 6, &many, &p);
        OK(!many && (i ? !g && p.failed : g && file_size(g) == 4 && p.done == 1000 && p.total == 1001)); peek_free(many); file_free(g); file_free(f);
    }
    h.maxOut = 0; wcscpy(bb_exe, was); a = bx(L"text.bin", NULL, &h, &p); OK(a != NULL); peek_free(a); free(big);
}
/* a helper that has been taken over tries to reach files, programs, the network, the registry and BLCIT itself */
static void t_escape(void) {
#ifdef __linux__
    int s = socket(AF_INET, SOCK_STREAM, 0), tries = 19; struct sockaddr_in me = { .sin_family = AF_INET }; socklen_t l = sizeof me; me.sin_addr.s_addr = htonl(INADDR_LOOPBACK); bind(s, (struct sockaddr *)&me, l); listen(s, 5); getsockname(s, (struct sockaddr *)&me, &l);
    char pass[1100], rep[4001] = "", *dir = realpath(w_unpath(root), NULL); Prog p = {0}; snprintf(pass, sizeof pass, "%d|%s/big.txt|%s|%d", getpid(), dir, dir, ntohs(me.sin_port)); free(dir);
#else
    int tries = 13;
    WSADATA ws; WSAStartup(0x202, &ws); SOCKET s = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in me = { AF_INET }; int l = sizeof me; me.sin_addr.s_addr = htonl(INADDR_LOOPBACK); bind(s, (struct sockaddr *)&me, l); listen(s, 5); getsockname(s, (struct sockaddr *)&me, &l);
    wchar_t dir[1000], *q; char pass[1100], rep[4001] = ""; Prog p = {0}; GetFullPathNameW(at(L"x"), 1000, dir, &q); q[-1] = 0; sprintf(pass, "%lu|%ls\\big.txt|%ls|%d", GetCurrentProcessId(), dir, dir, ntohs(me.sin_port));
#endif
    BoxHow h = { .pass = pass }; wcscpy(wcsrchr(bb_exe, '\\') + 1, L"escape.exe"); Peek *a = bb_open(NULL, at(L"text.bin"), L"text.bin", &h, &p); OK(a != NULL); File *f = a ? peek_read(a, 0, &p) : NULL; Io *io = f ? io_open(f) : NULL;
    if (io && file_size(f) < 4000) io_read(io, 0, rep, (size_t)file_size(f)); io_close(io); file_free(f); peek_free(a); printf("  %s\n", rep); int no = 0; for (char *z = rep; (z = strstr(z, "=no;")); z++) no++; OK(no == tries && !strstr(rep, "WORKED")); OK(!there(at(L"escaped.txt"))); 
#ifdef __linux__
    OK(there(at(L"big.txt"))); close(s);
#else
    closesocket(s);
#endif
}
#ifdef __linux__
/* a stand-in for ClamAV's service. It knows one signature, refuses more than 25 MB at once as the real one does, and says "ERROR" to data that starts with an E */
static int get_all(int s, void *b, size_t n) { u8 *p = b; while (n) { ssize_t k = recv(s, p, n, 0); if (k <= 0) return 0; p += k; n -= (size_t)k; } return 1; }
static void *clam(void *a) {
    int l = *(int *)a, s; static u8 b[26 << 20]; while ((s = accept(l, NULL, NULL)) >= 0) {
        char c[11] = ""; size_t i = 0; while (i < 10 && recv(s, c + i, 1, 0) == 1 && c[i]) i++; const char *r = "PONG"; if (!strcmp(c, "zINSTREAM")) { size_t n = 0; u8 h[4]; u32 k; r = "stream: OK"; while (get_all(s, h, 4) && (k = (u32)h[0] << 24 | (u32)h[1] << 16 | (u32)h[2] << 8 | h[3])) { if (n + k > 25u << 20) { r = "INSTREAM size limit exceeded. ERROR"; break; } if (!get_all(s, b + n, k)) break; n += k; } if (memmem(b, n, "BAD-SIGNATURE", 13)) r = "stream: Test.Virus FOUND"; else if (n && b[0] == 'E') r = "stream: Can't read ERROR"; }
        send(s, r, strlen(r) + 1, MSG_NOSIGNAL); close(s);
    }
    return NULL;
}
static void t_scanner(void) {
    enum { M = 1 << 20 }; struct sockaddr_un a = { .sun_family = AF_UNIX }; strcpy(a.sun_path, "/tmp/blcit-test-XXXXXX"); OK(mkdtemp(a.sun_path) != NULL); char dir[40]; strcpy(dir, a.sun_path); strcat(a.sun_path, "/c"); strcpy(bb_clam, a.sun_path); Prog p = {0}; File *f = temp_new(); file_add(f, "hello", 5); OK(!bb_scanner() && bb_scan(f, L"a.txt", &p) == -1);      /* nobody there */
    int s = socket(AF_UNIX, SOCK_STREAM, 0); pthread_t t; OK(!bind(s, (struct sockaddr *)&a, sizeof a) && !listen(s, 5)); pthread_create(&t, NULL, clam, &s); OK(bb_scanner() && bb_scan(f, L"a.txt", &p) == 1); file_free(f); f = temp_new(); file_add(f, "ERR", 3); OK(bb_scan(f, L"a.txt", &p) == -1); file_free(f); f = temp_new(); file_add(f, "xBAD-SIGNATUREx", 15); OK(bb_scan(f, L"a.txt", &p) == 0); file_free(f);
    u8 *b = calloc(1, 45 * M); static const int at[] = { 20 * M - 6, 39 * M - 6, 45 * M - 13 }; f = temp_new(); file_add(f, b, 45 * M); OK(bb_scan(f, L"a", &p) == 1); file_free(f); for (int i = 0; i < 3; i++) { memcpy(b + at[i], "BAD-SIGNATURE", 13); f = temp_new(); file_add(f, b, 45 * M); OK(bb_scan(f, L"a", &p) == 0); file_free(f); memset(b + at[i], 0, 13); }      /* also across the places where a big file is cut */
    free(b); shutdown(s, SHUT_RDWR); close(s); pthread_join(t, NULL); unlink(a.sun_path); rmdir(dir); bb_clam[0] = 0;
}
#endif
/* damaged files: an error or a wrong file, never a crash of this side, and nothing damaged passed off as good for .gz */
static void t_damage(int part) {
    static const wchar_t *n[] = { L"ssl.bin", L"bnlock.bin", L"mixed.bin", L"t.7z", L"t.tar.xz", L"t.rar", L"a.zip", L"deep.bin" }; int opened = 0, tried = 0; seed = 77 + part;
    ULONGLONG end = GetTickCount64() + 35000; for (int i = 0; GetTickCount64() < end; i++) {
        size_t z; u8 *b = slurp(at(n[i % 8]), &z); size_t l = i % 5 == 4 ? r32() % z : z; for (int q = 0; q < 1 + i % 3; q++) b[r32() % z] ^= (u8)(1 << r32() % 8);
        File *f = temp_new(); if (l) file_add(f, b, l); Prog p = {0}; BoxHow h = { .deep = 1, .pass = "open-sesame-1" }; Peek *a = bb_open(f, NULL, n[i % 8], &h, &p); tried++; opened += a != NULL; OK(a || (h.code && p.failed)); if (h.code == B_CRASH) printf("  the helper failed on %ls (safely)\n", n[i % 8]);
        if (a && i % 8 == 2) OK(l != z || holds(a, L"site/a.php", "<?php", 5) || peek_count(a) == 1);
        peek_free(a); file_free(f); free(b);
    }
    printf("  %d damaged files tried, %d still gave something\n", tried, opened);
}
/* ---------- bugs fixed in 2.2.1 ---------- */
static u8 fxId[16]; static Vault *fxV; static int fxArmed, fxOk;
static void fx_tap(int op, u64 off, const void *p, size_t n) { (void)off; (void)p; if (fxArmed && !op && n > 65000) { fxArmed = 0; fxOk = edit(fxV, fxId, "third"); } }      /* saves a file while a backup is busy with another one */
static void t_fixes(void) {
    wchar_t in[400], o[600]; for (int i = 0; i < 250; i++) in[i] = 'a'; wcscpy(in + 250, L".tx:t?"); name_clean(in, o, 600); OK(!wcspbrk(o, L"<>:\"|?*") && !wcscmp(o + wcslen(o) - 6, L".tx_t_"));
    u8 vid[16] = {0}, big[16], id[2][16], a[20]; Prog pr = {0}; int cp; u8 *b = calloc(1, 3000000); fxV = mk(L"fx.blcit", vid); if (!fxV) return;
    OK(put_item(fxV, L"big", "s", 1, big) && put_item(fxV, L"twice.txt", "first", 5, fxId) && vault_backup(fxV, at(L"bk\\fx.blcit"), &pr, &cp));
    Wr *w = wr_new(fxV); OK(w && wr_add(w, b, 3000000) && wr_done(w, L"big", 0, big, 1, big)); OK(edit(fxV, fxId, "second"));
    fxArmed = 1; vault_tap = fx_tap; OK(vault_backup(fxV, at(L"bk\\fx.blcit"), &pr, &cp)); vault_tap = NULL; OK(!fxArmed && fxOk);
    Vault *k = re(L"bk\\fx.blcit"); OK(count(k) == 2 && has(k, L"twice.txt", "first")); vault_close(k);          /* an older version, but never no version */
    OK(vault_backup(fxV, at(L"bk\\fx.blcit"), &pr, &cp)); k = re(L"bk\\fx.blcit"); OK(count(k) == 2 && has(k, L"twice.txt", "third")); vault_close(k);
    /* a delete that cannot be saved changes nothing, now or later */
    memcpy(id[0], big, 16); memcpy(id[1], fxId, 16); vault_fail = 1; OK(!vault_delete(fxV, (const u8 (*)[16])id, 2)); vault_fail = 0; OK(count(fxV) == 2 && has(fxV, L"twice.txt", "third") && same(fxV, big, b, 3000000));
    OK(put_item(fxV, L"after", b, 2000000, a)); vault_close(fxV); fxV = re(L"fx.blcit"); OK(count(fxV) == 3 && has(fxV, L"twice.txt", "third") && same(fxV, big, b, 3000000));
    OK(vault_delete(fxV, (const u8 (*)[16])id, 2) && count(fxV) == 1); vault_close(fxV); fxV = re(L"fx.blcit"); OK(count(fxV) == 1 && same(fxV, a, b, 2000000));
    /* text kept while locked opens only with the same vault */
    size_t n, m; u8 *s = vault_seal(fxV, "secret text", 11, &n), *t; OK(s && n > 11); vault_close(fxV); fxV = re(L"fx.blcit"); t = vault_unseal(fxV, s, n, &m); OK(t && m == 11 && !memcmp(t, "secret text", 11)); free(t);
    u8 vid2[16] = {0}; k = mk(L"fx2.blcit", vid2); OK(!vault_unseal(k, s, n, &m)); vault_close(k); s[n - 1] ^= 1; OK(!vault_unseal(fxV, s, n, &m)); free(s); vault_close(fxV);
    /* the same delete in a folder vault */
    rnd(a, 20); OK(vault_create(at(L"fxdir"), PW, a, a, &fxV) == V_OK); OK(put_item(fxV, L"one", "1", 1, id[0]) && put_item(fxV, L"two", "2", 1, id[1]));
#ifdef __linux__
    chmod(w_unpath(at(L"fxdir")), 0500); OK(!vault_delete(fxV, (const u8 (*)[16])id, 2) && count(fxV) == 2); chmod(w_unpath(at(L"fxdir")), 0700);
#else
    HANDLE h[4]; int nh = 0; WIN32_FIND_DATAW d; HANDLE q = FindFirstFileW(at(L"fxdir\\index*"), &d); if (q != INVALID_HANDLE_VALUE) { do { swprintf(o, 600, L"fxdir\\%ls", d.cFileName); h[nh] = CreateFileW(at(o), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL); if (h[nh] != INVALID_HANDLE_VALUE) nh++; } while (nh < 4 && FindNextFileW(q, &d)); FindClose(q); }
    OK(nh > 0); OK(!vault_delete(fxV, (const u8 (*)[16])id, 2) && count(fxV) == 2); while (nh) CloseHandle(h[--nh]);
#endif
    OK(has(fxV, L"one", "1") && has(fxV, L"two", "2")); vault_close(fxV); fxV = re(L"fxdir"); OK(count(fxV) == 2 && has(fxV, L"one", "1")); OK(vault_delete(fxV, (const u8 (*)[16])id, 1) && count(fxV) == 1); vault_close(fxV); free(b);
}
int wmain(int ac, wchar_t **av) {
#ifdef __linux__
    { char me[1000] = ""; if (readlink("/proc/self/exe", me, 999) > 0) w_path(me, bb_exe, 1100); wcscpy(wcsrchr(bb_exe, '\\') + 1, L"blcit-box"); }
#else
    GetModuleFileNameW(NULL, bb_exe, 1000); wcscpy(wcsrchr(bb_exe, '\\') + 1, L"kid.exe");
#endif
    setvbuf(stdout, NULL, _IONBF, 0); crypto_init(); lstrcpynW(root, ac > 1 ? av[1] : L".", 600);
    if (ac > 3 && !wcscmp(av[2], L"qr")) { char t[300]; Qr q; WideCharToMultiByte(CP_UTF8, 0, av[3], -1, t, 300, NULL, NULL); if (!qr_make(&q, t)) return 1; for (int y = 0; y < q.n; y++) { for (int x = 0; x < q.n; x++) putchar(q.m[y][x] ? '1' : '0'); putchar('\n'); } return 0; }
#ifndef __linux__
    if (ac > 3 && !wcscmp(av[2], L"bigconv")) { bigconv(_wtof(av[3])); printf("%d failed\n", bad); return bad != 0; }
    if (ac > 3 && !wcscmp(av[2], L"bench")) { bench(_wtof(av[3])); printf("%d failed\n", bad); return bad != 0; }
#endif
    /* each part stands alone, so build.bat runs them side by side */
    const wchar_t *part = ac > 2 ? av[2] : L"";
#define PART(n) (!part[0] || !wcscmp(part, n))
    if (PART(L"blackbox")) t_blackbox();
    if (PART(L"escape")) t_escape();
#ifdef __linux__
    if (PART(L"scanner")) t_scanner();
#endif
    for (int i = 0; i < 5; i++) { wchar_t n[10]; swprintf(n, 10, L"torn%d", i); if (PART(n)) t_torn(i); }
    if (part[0] && !wcsncmp(part, L"hurt", 4)) t_damage(part[4]);
    if (PART(L"basics")) { t_crypto(); t_names(); t_scratch(); }
    if (PART(L"vault")) t_vault();
    if (PART(L"deflate")) t_deflate();
    if (PART(L"box")) t_box();
    if (PART(L"fixes")) t_fixes();
    if (PART(L"merge")) t_merge();
    if (PART(L"convert")) t_convert();
    if (PART(L"limit")) t_limit();
    if (PART(L"tries")) t_tries();
    for (int i = 1; i < 5; i++) { wchar_t n[10]; swprintf(n, 10, L"crash%d", i); if (PART(n)) t_crash(i); }
    static const struct { const wchar_t *n; void (*f)(Vault *); } P[] = { { L"tables", t_tables }, { L"excel", t_excel }, { L"view", t_view }, { L"archives", t_archives } };
    for (int i = 0; i < (int)(sizeof P / sizeof *P); i++) if (PART(P[i].n)) { u8 a[20]; Vault *v; wchar_t d[40]; rnd(a, 20); swprintf(d, 40, L"v-%ls", P[i].n); OK(vault_create(at(d), "correct horse", a, a, &v) == V_OK); if (v) { P[i].f(v); vault_close(v); }
        lstrcatW(d, L".blcit"); OK(vault_make(at(d), L"Test", a, "correct horse", a, a, &v) == V_OK); if (v) { P[i].f(v); vault_close(v); } }
    printf("%ls: %d checks, %d failed\n", part[0] ? part : L"all", all, bad); return bad != 0;
}
