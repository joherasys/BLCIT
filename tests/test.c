/* Engine tests. build.bat test */
#include "../src/vault.h"
#include "../src/crypto.h"
#include "../src/qr.h"
#include "../src/core.h"
#include "../src/json.h"
#include "../src/xlsx.h"
#include "../src/zip.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <psapi.h>

static int bad, all;
#define OK(x) do { all++; if (!(x)) { bad++; printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)
static wchar_t root[600];
static const wchar_t *at(const wchar_t *n) { static wchar_t b[4][800]; static int k; k = (k + 1) & 3; swprintf(b[k], 800, L"%ls\\%ls", root, n); return b[k]; }
static void hex(const char *h, u8 *o) { for (; *h; h += 2) { unsigned v; sscanf(h, "%2x", &v); *o++ = (u8)v; } }
static void dump(const wchar_t *p, const void *b, size_t n) { HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD w; WriteFile(h, b, (DWORD)n, &w, NULL); CloseHandle(h); }
static u8 *slurp(const wchar_t *p, size_t *n) { HANDLE h = CreateFileW(p, GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL); if (h == INVALID_HANDLE_VALUE) return NULL; LARGE_INTEGER s; GetFileSizeEx(h, &s); u8 *b = malloc((size_t)s.QuadPart + 1); DWORD r; ReadFile(h, b, (DWORD)s.QuadPart, &r, NULL); CloseHandle(h); *n = r; return b; }
static int there(const wchar_t *p) { return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }
static u32 seed = 7; static u32 r32(void) { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }
static int put_item(Vault *v, const wchar_t *name, const void *b, size_t n, u8 id[16]) { Wr *w = wr_new(v); return w && wr_add(w, b, n) && wr_done(w, name, 0, NULL, 1, id); }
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
    wchar_t d[MAX_PATH], p[MAX_PATH * 2]; GetTempPathW(MAX_PATH, d); swprintf(p, 500, L"%lsBLCIT\\*.tmp", d); WIN32_FIND_DATAW w; HANDLE h = FindFirstFileW(p, &w); int seen = 0, leak = 0;
    if (h != INVALID_HANDLE_VALUE) do { swprintf(p, 500, L"%lsBLCIT\\%ls", d, w.cFileName); size_t m; u8 *b = slurp(p, &m); if (b) { seen++; for (size_t i = 0; i + 9 < m; i++) if (!memcmp(b + i, "plaintext", 9)) leak = 1; free(b); } } while (FindNextFileW(h, &w)); FindClose(h);
    OK(seen && !leak); io_close(io); file_free(f);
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
/* Files made by Python (tests/make.py) are read here, and a zip made here is checked by Python. */
static void t_archives(Vault *v) {
    static const wchar_t *n[] = { L"a.zip", L"stored.zip", L"b.tar", L"c.tar.gz", L"d.txt.gz", L"pax.tar", L"evil.zip", L"locked.zip", L"broken.zip", L"x.xlsx" }; u8 id[10][16], ids[8][16], z[16]; Source s; Prog pr = {0}; int k = 0, c;
    if (!there(at(L"a.zip"))) { printf("(run tests/make.py first for the archive tests)\n"); return; }
    for (int i = 0; i < 10; i++) { OK(vault_import(v, at(n[i]), n[i], &s, &pr)); memcpy(id[i], s.id, 16); source_close(&s); }
    size_t m; u8 *big = slurp(at(L"big.txt"), &m); u8 q[16];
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
/* test.exe <folder> bench <GB>: a generated CSV of that size, stored in a vault and used from there */
static double secs(void) { LARGE_INTEGER a, f; QueryPerformanceCounter(&a); QueryPerformanceFrequency(&f); return (double)a.QuadPart / f.QuadPart; }
static void peak(const char *what, double t0) { PROCESS_MEMORY_COUNTERS m = { sizeof m }; GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m); printf("%-28s %6.1f s   peak memory %zu MB\n", what, secs() - t0, m.PeakWorkingSetSize >> 20); }
static void bench(double gb) {
    static const char *city[] = { "Kisumu", "Nairobi", "Mombasa", "Nakuru", "Eldoret" }; u8 a[20], id[16]; Vault *v; Prog pr = {0}; char *b = malloc(5 << 20); u64 row = 0, want = (u64)(gb * (1u << 30)); double t = secs();
    rnd(a, 20); OK(vault_create(at(L"v-bench"), "correct horse", a, a, &v) == V_OK); if (!v) return;
    Wr *w = wr_new(v); size_t n = sprintf(b, "id,city,name,amount,date,note\n"); int ok = 1;
    while (ok && wr_size(w) < want) { while (n < (4u << 20)) { u32 r = r32(); n += sprintf(b + n, "%llu,%s,Customer %u,%u.%02u,2026-%02u-%02u,order number %08x for the shop\n", ++row, city[r % 5], r % 100000, r % 90000, r % 100, r % 12 + 1, r % 28 + 1, r); } ok = wr_add(w, b, n); n = 0; }
    OK(ok && wr_done(w, L"big.csv", 0, NULL, 1, id)); peak("encrypt, store and check", t);
    t = secs(); File *f = vault_file(v, id); Csv *c = csv_open(f, 0, 1, 1, &pr); file_free(f); OK(c && csv_index(c, &pr) && c->nrows == row + 1); printf("%llu rows, %.2f GB\n", row, (double)c->size / (1u << 30)); peak("open and index", t);
    Cond k; u64 *bits = NULL, cnt = 0; cond_set(&k, -1, OP_CONTAINS, "customer 77777", 14); t = secs(); OK(csv_filter(c, &k, 1, 0, &pr, &bits, &cnt) && cnt); peak("search all columns", t); free(bits);
    SortInfo si; t = secs(); u32 *o = csv_sort(c, NULL, row, 3, 0, &pr, &si); OK(o && si.numeric); peak("sort by a number", t); if (pr.failed) printf("  %ls\n", pr.err); free(o); csv_close(c); vault_close(v); free(b);
}
int wmain(int ac, wchar_t **av) {
    setvbuf(stdout, NULL, _IONBF, 0); crypto_init(); lstrcpynW(root, ac > 1 ? av[1] : L".", 600);
    if (ac > 3 && !wcscmp(av[2], L"qr")) { char t[300]; Qr q; WideCharToMultiByte(CP_UTF8, 0, av[3], -1, t, 300, NULL, NULL); if (!qr_make(&q, t)) return 1; for (int y = 0; y < q.n; y++) { for (int x = 0; x < q.n; x++) putchar(q.m[y][x] ? '1' : '0'); putchar('\n'); } return 0; }
    if (ac > 3 && !wcscmp(av[2], L"bench")) { bench(_wtof(av[3])); printf("%d failed\n", bad); return bad != 0; }
    /* each part stands alone, so build.bat runs them side by side */
    const wchar_t *part = ac > 2 ? av[2] : L"";
#define PART(n) (!part[0] || !wcscmp(part, n))
    if (PART(L"basics")) { t_crypto(); t_names(); t_scratch(); }
    if (PART(L"vault")) t_vault();
    if (PART(L"deflate")) t_deflate();
    static const struct { const wchar_t *n; void (*f)(Vault *); } P[] = { { L"view", t_view }, { L"tables", t_tables }, { L"archives", t_archives } };
    for (int i = 0; i < 3; i++) if (PART(P[i].n)) { u8 a[20]; Vault *v; wchar_t d[40]; rnd(a, 20); swprintf(d, 40, L"v-%ls", P[i].n); OK(vault_create(at(d), "correct horse", a, a, &v) == V_OK); if (v) { P[i].f(v); vault_close(v); } }
    printf("%ls: %d checks, %d failed\n", part[0] ? part : L"all", all, bad); return bad != 0;
}
