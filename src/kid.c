/* The helper that opens untrusted files. It runs in a Windows AppContainer, or on Linux behind a system call filter (../linux/jail.h): no files, no network, no windows, no other programs, limited memory.
   All it has are two pipes to BLCIT. It unlocks, unpacks, decodes pictures and turns Excel and JSON files into plain tables. */
#define COBJMACROS
#include "bbmsg.h"
#include "gz.h"
#include "json.h"
#include "xlsx.h"
#include <bcrypt.h>
#ifdef __linux__
#include "../linux/jail.h"
#include <dlfcn.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <locale.h>
#include <openssl/crypto.h>
#include <time.h>
#else
#include <initguid.h>
#include <wincodec.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static HANDLE in, out; static Cmd cmd; static Done fin;
static u32 g16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 g32(const u8 *p) { return g16(p) | g16(p + 2) << 16; }
static u64 g64(const u8 *p) { return g32(p) | (u64)g32(p + 4) << 32; }

/* ---------- the pipes ---------- */
static void quit(void) { ExitProcess(1); }                   /* BLCIT has gone, or something is badly wrong */
static void pull(void *p, size_t n) { u8 *b = p; while (n) { DWORD k; if (!ReadFile(in, b, (DWORD)n, &k, NULL) || !k) quit(); b += k; n -= k; } }
static void push(const void *p, size_t n) { const u8 *b = p; while (n) { DWORD k; if (!WriteFile(out, b, (DWORD)n, &k, NULL)) quit(); b += k; n -= k; } }
static CRITICAL_SECTION talk;                                /* the Excel reader uses two threads */
static void say(u32 type, const void *a, u32 an, const void *b, u32 bn) {
    static u8 m[sizeof(Msg) + MSG_MAX + 8192]; Msg h = { type, an + bn };
    EnterCriticalSection(&talk); memcpy(m, &h, sizeof h); if (an) memcpy(m + sizeof h, a, an); if (bn) memcpy(m + sizeof h + an, b, bn); push(m, sizeof h + an + bn); LeaveCriticalSection(&talk);
}
static void send_data(const void *p, size_t n) { const u8 *b = p; while (n) { u32 k = n > MSG_MAX ? MSG_MAX : (u32)n; say(M_DATA, b, k, NULL, 0); b += k; n -= k; } }
static void send_entry(const wchar_t *name, u64 size, u64 mtime, u32 index) { Entry e = { size, mtime, index, 0 }; size_t l = wcslen(name); if (l > 1200) l = 1200; say(M_ENTRY, &e, sizeof e, name, (u32)l * 2); }
static void send_end(void) { say(M_END, NULL, 0, NULL, 0); }
static int raw_read(u64 off, void *p, u32 n) {
    AskRead a = { off, n, 0 }; u32 ok; if (off > cmd.size || cmd.size - off < n) return 0;
    EnterCriticalSection(&talk); say(M_READ, &a, sizeof a, NULL, 0); pull(&ok, 4); if (ok == 1) pull(p, n); LeaveCriticalSection(&talk); return ok == 1;
}

/* ---------- the file being opened, unlocked on the way if needed ---------- */
static struct { BCRYPT_KEY_HANDLE key; u8 iv[16]; u64 size; int on; } ssl;
static u8 win[READ_MAX]; static u64 wat; static u32 wn;
static u64 src_size(void) { return ssl.on ? ssl.size : cmd.size; }
static int cbc(BCRYPT_KEY_HANDLE k, u8 iv[16], u8 *b, u32 n) { ULONG g; return !BCryptDecrypt(k, b, n, NULL, iv, 16, b, n, &g, 0) && g == n; }
static int src_load(u64 at) {
    u64 all = ssl.on ? cmd.size - 16 : cmd.size; u32 n = all - at < READ_MAX ? (u32)(all - at) : READ_MAX; u8 iv[16];
    wn = 0; if (!ssl.on) { if (!raw_read(at, win, n)) return 0; }
    else { if (at) { if (!raw_read(at, iv, 16)) return 0; } else memcpy(iv, ssl.iv, 16); if (!raw_read(at + 16, win, n) || !cbc(ssl.key, iv, win, n)) return 0; }
    wat = at; wn = n; return 1;
}
static int src_read(u64 off, void *p, size_t n) {
    u8 *d = p; if (off > src_size() || src_size() - off < n) return 0;
    while (n) {
        if (off < wat || off >= wat + wn) if (!src_load(off & ~0xFFFFull)) return 0;
        size_t k = (size_t)(wat + wn - off); if (k > n) k = n;
        memcpy(d, win + (off - wat), k); d += k; off += k; n -= k;
    }
    return 1;
}

/* ---------- names and types ---------- */
static const wchar_t *guess(const u8 *p, size_t n) {
    static const struct { u32 at, n; const char *s; const wchar_t *e; } t[] = {
        { 0, 5, "%PDF-", L".pdf" }, { 0, 4, "\x89PNG", L".png" }, { 0, 3, "\xFF\xD8\xFF", L".jpg" }, { 0, 4, "GIF8", L".gif" }, { 0, 4, "II*\0", L".tif" }, { 0, 4, "MM\0*", L".tif" }, { 0, 4, "PK\3\4", L".zip" }, { 0, 4, "PK\5\6", L".zip" },
        { 0, 6, "7z\xBC\xAF\x27\x1C", L".7z" }, { 0, 6, "Rar!\x1A\x07", L".rar" }, { 0, 3, "\x1F\x8B\x08", L".gz" }, { 0, 3, "BZh", L".bz2" }, { 0, 6, "\xFD" "7zXZ\0", L".xz" }, { 0, 4, "\x28\xB5\x2F\xFD", L".zst" }, { 0, 8, "MSCF\0\0\0\0", L".cab" },
        { 257, 5, "ustar", L".tar" }, { 32769, 5, "CD001", L".iso" }, { 0, 16, "SQLite format 3\0", L".sqlite" }, { 0, 8, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", L".doc" }, { 0, 5, "{\\rtf", L".rtf" }, { 0, 4, "fLaC", L".flac" }, { 0, 4, "OggS", L".ogg" },
        { 0, 3, "ID3", L".mp3" }, { 4, 4, "ftyp", L".mp4" }, { 0, 4, "\x1A\x45\xDF\xA3", L".mkv" }, { 0, 7, "BNITBIN", L".bin" }, { 0, 8, "Salted__", L".bin" } };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) if (n >= t[i].at + t[i].n && !memcmp(p + t[i].at, t[i].s, t[i].n)) return t[i].e;
    if (n >= 64 && p[0] == 'M' && p[1] == 'Z') return L".exe";
    size_t k = n > 4096 ? 4096 : n; if (!k) return L".txt";
    for (size_t i = 0; i < k; i++) if ((p[i] < 32 && !strchr("\t\n\r\f", p[i])) || !p[i] || p[i] == 127) return L".dat";
    for (int c = 0; c < 4 && (size_t)c < k; c++) if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)p, (int)k - c, NULL, 0)) return L".txt";
    return L".dat";
}
/* "backup.sql.gz" holds "backup.sql"; "strange.bin" holds "strange" and whatever type it turns out to be */
static void inner_name(const u8 *head, size_t n, const wchar_t *type, wchar_t *o) {
    static const wchar_t *wrap[] = { L".bin", L".gz", L".xz", L".bz2", L".zst", L".lzma", L".enc" }; const wchar_t *s = wcsrchr(cmd.name, '/'); wcscpy(o, s ? s + 1 : cmd.name); wchar_t *d = wcsrchr(o, '.');
    for (int i = 0; d && i < 7; i++) if (!_wcsicmp(d, wrap[i])) { *d = 0; d = wcsrchr(o, '.'); break; }
    if (!o[0]) wcscpy(o, L"file");
    if (type) wcscat(o, type); else if (!d || d == o || wcslen(d) > 8 || !d[1]) wcscat(o, guess(head, n));
}

/* ---------- files locked with "openssl enc" ---------- */
static int pbkdf(const wchar_t *hash, const u8 *pw, ULONG n, const u8 *salt, u32 it, u8 *o, ULONG on) {
    BCRYPT_ALG_HANDLE a; if (BCryptOpenAlgorithmProvider(&a, hash, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG)) return 0;
    int ok = !BCryptDeriveKeyPBKDF2(a, (u8 *)pw, n, (u8 *)salt, on == 64 ? 32 : 8, it, o, on, 0); BCryptCloseAlgorithmProvider(a, 0); return ok;
}
static int hashes(const wchar_t *alg, const void *const *p, const ULONG *n, int k, u8 *o, ULONG on) {
    BCRYPT_ALG_HANDLE a; BCRYPT_HASH_HANDLE h; if (BCryptOpenAlgorithmProvider(&a, alg, NULL, 0)) return 0;
    int ok = !BCryptCreateHash(a, &h, NULL, 0, NULL, 0, 0); if (ok) { for (int i = 0; i < k; i++) if (n[i]) ok = ok && !BCryptHashData(h, (u8 *)p[i], n[i], 0); ok = ok && !BCryptFinishHash(h, o, on, 0); BCryptDestroyHash(h); }
    BCryptCloseAlgorithmProvider(a, 0); return ok;
}
static int ssl_kdf(int how, const u8 *pw, ULONG n, const u8 *salt, u8 o[48]) {
    static const u32 it[] = { 10000, 100000, 600000 }; if (how < 3) return pbkdf(BCRYPT_SHA256_ALGORITHM, pw, n, salt, it[how], o, 48);
    ULONG hl = how == 3 ? 32 : 16; u8 d[32];
    for (ULONG have = 0; have < 48;) { const void *p[3] = { d, pw, salt }; ULONG l[3] = { have ? hl : 0, n, 8 }; if (!hashes(how == 3 ? BCRYPT_SHA256_ALGORITHM : BCRYPT_MD5_ALGORITHM, p, l, 3, d, hl)) return 0; ULONG c = 48 - have < hl ? 48 - have : hl; memcpy(o + have, d, c); have += c; }
    return 1;
}
#ifdef __linux__
BCRYPT_ALG_HANDLE aes_cbc(void);                             /* linux/crypt.c */
#endif
static BCRYPT_KEY_HANDLE aes(const wchar_t *mode, ULONG ml, const u8 *key, ULONG n) {
    static BCRYPT_ALG_HANDLE a[2]; int g = !wcscmp(mode, BCRYPT_CHAIN_MODE_GCM); BCRYPT_KEY_HANDLE k = NULL;
#ifdef __linux__
    if (!g) a[0] = aes_cbc();
#endif
    if (!a[g] && (BCryptOpenAlgorithmProvider(&a[g], BCRYPT_AES_ALGORITHM, NULL, 0) || BCryptSetProperty(a[g], BCRYPT_CHAINING_MODE, (u8 *)mode, ml, 0))) return NULL;
    return BCryptGenerateSymmetricKey(a[g], &k, NULL, 0, (u8 *)key, n, 0) ? NULL : k;
}
static int pad_of(const u8 *b) { int p = b[15]; if (p < 1 || p > 16) return 0; for (int i = 16 - p; i < 16; i++) if (b[i] != p) return 0; return p; }
static u32 ssl_open(void) {                                  /* tries the ways openssl makes a key, and keeps the one that gives something sensible */
    static u8 head[65536], t[65536]; u8 salt[16], tail[32], m[48]; u64 body = cmd.size - 16; int best = 0; ULONG pn = (ULONG)strlen(cmd.pass);
    if (cmd.size < 32 || cmd.size % 16) return B_DAMAGED;
    if (!pn) return B_LOCKED;
    u32 hn = body < sizeof head ? (u32)body : sizeof head; if (!raw_read(0, salt, 16) || !raw_read(16, head, hn) || !raw_read(cmd.size - 32, tail, 32)) return B_READ;
    for (int how = 0; how < 5 && best < 2; how++) {
        if (!ssl_kdf(how, (u8 *)cmd.pass, pn, salt + 8, m)) continue;
        for (ULONG l = 32; l >= 16 && best < 2; l -= 8) {
            BCRYPT_KEY_HANDLE k = aes(BCRYPT_CHAIN_MODE_CBC, sizeof BCRYPT_CHAIN_MODE_CBC, m, l); u8 v[16], b[16]; if (!k) continue;
            memcpy(v, body == 16 ? m + l : tail, 16); memcpy(b, tail + 16, 16); int p = cbc(k, v, b, 16) ? pad_of(b) : 0, score = p != 0;
            if (p) { memcpy(v, m + l, 16); memcpy(t, head, hn); if (cbc(k, v, t, hn)) { u32 n = hn == body ? hn - p : hn; const wchar_t *g = guess(t, n); if (n && wcscmp(g, L".dat")) score = 2; } }
            if (score > best) { best = score; if (ssl.key) BCryptDestroyKey(ssl.key); ssl.key = k; memcpy(ssl.iv, m + l, 16); ssl.size = body - p; } else BCryptDestroyKey(k);
        }
    }
    SecureZeroMemory(m, sizeof m); SecureZeroMemory(t, sizeof t); if (!best) return B_BADPASS;
    ssl.on = 1; wn = 0; fin.unsure = best < 2; return B_OK;
}

/* ---------- files made by BNIT (see its FORMAT.md) ---------- */
#define CHUNK (1u << 20)
static struct { u8 hdr[96], plain[CHUNK], disk[CHUNK + 20]; BCRYPT_KEY_HANDLE key; u64 at, idx; u32 n, pos; int last; } bn;
static int bn_next(void) {
    if (bn.last || cmd.size - bn.at < 21 || !src_read(bn.at, bn.disk, 4)) return 0;
    u32 w = g32(bn.disk), n = w & 0x7FFFFFFF; bn.last = w >> 31; if (!n || n > CHUNK || (!bn.last && n != CHUNK) || cmd.size - bn.at < (u64)n + 20 || !src_read(bn.at + 4, bn.disk + 4, n + 16)) return 0;
    u8 *d = bn.disk + 4, *tag = d + n;
    if (bn.key) {
        u8 non[12] = {0}, aad[100]; ULONG g; memcpy(non, &bn.idx, 8); memcpy(aad, bn.hdr, 96); memcpy(aad + 96, bn.disk, 4);
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO m; BCRYPT_INIT_AUTH_MODE_INFO(m); m.pbNonce = non; m.cbNonce = 12; m.pbAuthData = aad; m.cbAuthData = 100; m.pbTag = tag; m.cbTag = 16;
        if (BCryptDecrypt(bn.key, d, n, &m, NULL, 0, bn.plain, n, &g, 0) || g != n) return 0;
    } else { u8 h[32]; const void *p[4] = { bn.hdr, &bn.idx, bn.disk, d }; ULONG l[4] = { 96, 8, 4, n }; if (!hashes(BCRYPT_SHA256_ALGORITHM, p, l, 4, h, 32) || memcmp(h, tag, 16)) return 0; memcpy(bn.plain, d, n); }
    bn.at += (u64)n + 20; bn.idx++; bn.n = n; bn.pos = 0; return 1;
}
static int bn_take(void *p, u64 n) {                         /* p NULL: pass it on as data */
    u8 *b = p; while (n) { if (bn.pos == bn.n && !bn_next()) return 0; u32 k = bn.n - bn.pos; if (k > n) k = (u32)n; if (b) { memcpy(b, bn.plain + bn.pos, k); b += k; } else send_data(bn.plain + bn.pos, k); bn.pos += k; n -= k; } return 1;
}
static u32 bnit(void) {
    if (bn.key) BCryptDestroyKey(bn.key);
    bn.key = NULL; bn.at = 96; bn.idx = 0; bn.n = bn.pos = 0; bn.last = 0; if (!src_read(0, bn.hdr, 96)) return B_DAMAGED;
    if (g32(bn.hdr + 8) != 1) return B_UNSUP;
    u32 fl = g32(bn.hdr + 12), it = g32(bn.hdr + 16); if (fl > 1 || g32(bn.hdr + 20) != CHUNK) return B_DAMAGED;
    if (fl) {
        u8 dk[64]; if (it < 100000 || it > 10000000) return B_DAMAGED;
        if (!cmd.pass[0]) return B_LOCKED;
        if (!pbkdf(BCRYPT_SHA512_ALGORITHM, (u8 *)cmd.pass, (ULONG)strlen(cmd.pass), bn.hdr + 24, it, dk, 64)) return B_NOMEM;
        int right = !memcmp(dk + 32, bn.hdr + 56, 16); if (right) bn.key = aes(BCRYPT_CHAIN_MODE_GCM, sizeof BCRYPT_CHAIN_MODE_GCM, dk, 32); SecureZeroMemory(dk, 64); if (!right) return B_BADPASS;
        if (!bn.key) return B_NOMEM;
    }
    for (;;) {
        u8 h[24]; char u[4000]; wchar_t w[1300]; if (!bn_take(h, 24)) return B_DAMAGED;
        u32 n = g32(h + 4); u64 size = g64(h + 8); if (!h[0]) return n || size || !bn.last || bn.pos != bn.n || bn.at != cmd.size ? B_DAMAGED : B_OK;
        if (h[0] > 2 || !n || n >= sizeof u || !bn_take(u, n)) return B_DAMAGED;
        int k = MultiByteToWideChar(CP_UTF8, 0, u, (int)n, w, 1299); w[k] = 0; if (h[0] == 2) continue;
        send_entry(w, size, g64(h + 16), 0); if (!bn_take(NULL, size)) return B_DAMAGED;
        send_end();
    }
}

/* ---------- archives: Windows' own code reads them, which is libarchive, and on Linux libarchive itself ---------- */
typedef struct archive A; typedef struct archive_entry AE; typedef intptr_t (*RdCb)(A *, void *, const void **); typedef int64_t (*SkCb)(A *, void *, int64_t, int); typedef int64_t (*SpCb)(A *, void *, int64_t);
static A *(*a_new)(void); static int (*a_free)(A *), (*a_next)(A *, AE **), (*a_open)(A *, void *, void *, RdCb, SpCb, void *), (*a_seek)(A *, SkCb), (*a_pass)(A *, const char *), (*a_format)(A *), (*a_code)(A *, int), (*a_errno)(A *), (*e_enc)(AE *), (*e_hassize)(AE *);
static intptr_t (*a_data)(A *, void *, size_t); static const char *(*a_err)(A *), *(*e_name)(AE *), *(*e_hard)(AE *); static const wchar_t *(*e_namew)(AE *); static int64_t (*e_size)(AE *), (*e_mtime)(AE *); static unsigned short (*e_type)(AE *); static HMODULE lib;
static int load(void) {
    if (lib) return a_new != NULL;
#ifdef __linux__
#define GetProcAddress dlsym
#define WIDE "archive_entry_pathname_utf8"                   /* wide characters have another size in that library */
    if (!(lib = dlopen("libarchive.so.13", RTLD_NOW | RTLD_LOCAL))) return 0;
#else
#define WIDE "archive_entry_pathname_w"
    if (!(lib = LoadLibraryExW(L"archiveint.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32))) return 0;
#endif
#define G(v, n) (*(FARPROC *)&v = GetProcAddress(lib, n))
    return G(a_free, "archive_read_free") && G(a_next, "archive_read_next_header") && G(a_open, "archive_read_open2") && G(a_seek, "archive_read_set_seek_callback") && G(a_pass, "archive_read_add_passphrase") && G(a_format, "archive_format") && G(a_code, "archive_filter_code")
        && G(a_errno, "archive_errno") && G(e_enc, "archive_entry_is_encrypted") && G(e_hassize, "archive_entry_size_is_set") && G(a_data, "archive_read_data") && G(a_err, "archive_error_string") && G(e_name, "archive_entry_pathname") && G(e_hard, "archive_entry_hardlink")
        && G(e_namew, WIDE) && G(e_size, "archive_entry_size") && G(e_mtime, "archive_entry_mtime") && G(e_type, "archive_entry_filetype") && G(a_new, "archive_read_new");
}
static u64 apos; static Gz *agz; static int abad; static u8 abuf[256 << 10], obuf[256 << 10];
static int gz_src(void *c, u8 *b, u32 n) { (void)c; u64 left = src_size() - apos; if (n > left) n = (u32)left; if (n && !src_read(apos, b, n)) { abad = B_READ; return -1; } apos += n; return (int)n; }
static intptr_t on_read(A *a, void *c, const void **p) { (void)a; (void)c; int n = agz ? gz_read(agz, abuf, sizeof abuf) : gz_src(NULL, abuf, sizeof abuf); *p = abuf; if (n < 0 && !abad) abad = B_DAMAGED; return n < 0 ? -30 : n; }
static int64_t on_seek(A *a, void *c, int64_t off, int how) { (void)a; (void)c; int64_t t = off + (how == 1 ? (int64_t)apos : how == 2 ? (int64_t)src_size() : 0); if (t < 0 || (u64)t > src_size()) return -30; apos = (u64)t; return t; }
static int64_t on_skip(A *a, void *c, int64_t n) { (void)a; (void)c; if (n < 0) return 0; u64 left = src_size() - apos; if ((u64)n > left) n = (int64_t)left; apos += (u64)n; return n; }
static int rawonly;
static A *open_archive(int gz) {
    static const char *f[] = { "archive_read_support_filter_bzip2", "archive_read_support_filter_xz", "archive_read_support_filter_zstd", "archive_read_support_format_zip", "archive_read_support_format_7zip", "archive_read_support_format_rar", "archive_read_support_format_rar5", "archive_read_support_format_cab", "archive_read_support_format_tar", "archive_read_support_format_raw" };
    A *a = a_new(); apos = 0; abad = 0; free(agz); agz = NULL; if (!a) return NULL;
    for (int i = gz ? 8 : 0; i < 10; i++) { if (rawonly && i > 2 && i < 9) continue; int (*s)(A *) = (int (*)(A *))GetProcAddress(lib, f[i]); if (s) s(a); }     /* inside a .gz only .tar or one plain file is expected; anything else is opened as the next layer */
    if (cmd.pass[0]) a_pass(a, cmd.pass);
    if (gz) { if (!(agz = gz_new(gz_src, NULL))) { a_free(a); return NULL; } } else a_seek(a, on_seek);
    if (a_open(a, NULL, NULL, on_read, gz ? NULL : on_skip, NULL) < -20) { a_free(a); return NULL; }
    return a;
}
static u32 why(A *a) {
    const char *e = a_err(a); if (abad) return abad; if (!e) return B_DAMAGED; if (strstr(e, "assphrase")) return cmd.pass[0] ? B_BADPASS : B_LOCKED;
    if (strstr(e, "ncrypt") || strstr(e, "upport")) return B_UNSUP;
    return strstr(e, "memory") ? B_NOMEM : B_DAMAGED;
}
static void name_of(AE *e, wchar_t *o, int cap) {
#ifdef __linux__
    const char *w = (const char *)e_namew(e); if (w && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, w, -1, o, cap)) return;
#else
    const wchar_t *w = e_namew(e); if (w) { lstrcpynW(o, w, cap); return; }
#endif
    const char *s = e_name(e); int n = s ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, o, cap) : 0; if (s && !n) n = MultiByteToWideChar(437, 0, s, -1, o, cap); if (!n) o[0] = 0;
}

static const wchar_t *whole(void) {                          /* documents and apps are zips too, but should stay in one piece */
    A *a = open_archive(0); AE *e; wchar_t n[1300]; const wchar_t *r = NULL; int types = 0, first = 1, k; if (!a) return NULL;
    for (int i = 0; !r && i < 5000 && (k = a_next(a, &e)) <= 0 && k >= -20; i++) {
        name_of(e, n, 1300); if (!n[0]) break;
        if (first && !wcscmp(n, L"mimetype")) r = L".odt";
        first = 0; if (!wcscmp(n, L"[Content_Types].xml")) types = 1; if (!wcscmp(n, L"AndroidManifest.xml")) r = L".apk"; if (!wcscmp(n, L"META-INF/MANIFEST.MF") && i < 3) r = L".jar";
        if (types) { if (!wcsncmp(n, L"word/", 5)) r = L".docx"; else if (!wcsncmp(n, L"xl/", 3)) r = L".xlsx"; else if (!wcsncmp(n, L"ppt/", 4)) r = L".pptx"; }
    }
    a_free(a); return r ? r : types ? L".zip" : NULL;
}
/* Windows' RAR 5 reader can miss damage, so the checksums in the file's own headers are compared here too. */
static u64 rat; static int ron;
static u32 crc_of(u32 c, const u8 *p, size_t n) { static u32 t[256]; if (!t[1]) for (u32 i = 0; i < 256; i++) { u32 v = i; for (int k = 0; k < 8; k++) v = v & 1 ? v >> 1 ^ 0xEDB88320u : v >> 1; t[i] = v; } c = ~c; while (n--) c = c >> 8 ^ t[(c ^ *p++) & 255]; return ~c; }
static u64 vint(const u8 *b, u32 *at, u32 n) { u64 v = 0; for (int s = 0; *at < n && s < 63; s += 7) { u8 c = b[(*at)++]; v |= (u64)(c & 127) << s; if (!(c & 128)) return v; } *at = n + 1; return 0; }
static int rar_next(u32 *crc) {                              /* the next file header: 1 = it has a checksum, 0 = it has none */
    static u8 b[65536]; while (ron) {
        u64 left = src_size() - rat; u32 n = left < sizeof b ? (u32)left : sizeof b, p = 4; if (rat > src_size() || n < 8 || !src_read(rat, b, n)) break;
        u32 len = (u32)vint(b, &p, n), end = p + len; if (p > n || len > n - p) break;
        u64 type = vint(b, &p, end), fl = vint(b, &p, end), data = 0, ff; if (fl & 1) vint(b, &p, end);
        if (fl & 2) data = vint(b, &p, end);
        if (p > end || data > left - end || type == 4 || type == 5) break;
        rat += end + data; if (type != 2) continue;
        ff = vint(b, &p, end); vint(b, &p, end); vint(b, &p, end); if (ff & 2) p += 4;
        if (!(ff & 4) || (fl & 0x18) || p + 4 > end) return 0;               /* 0x18: split over several files */
        *crc = g32(b + p); return 1;
    }
    ron = 0; return 0;
}
static u32 unpack(int gz) {                                  /* DO_UNPACK, DO_LIST and DO_GET */
    A *a = open_archive(gz); AE *e; u32 res = B_OK, idx = 0, sent = 0; int plain = 0; if (!a) return abad ? abad : B_DAMAGED;
    u8 m[8] = {0}; ron = !gz && src_size() > 8 && src_read(0, m, 8) && !memcmp(m, "Rar!\x1A\x07\x01", 8); rat = 8;
    for (;; idx++) {
        int r = a_next(a, &e); if (r == 1) break;
        if (r < -20) { res = why(a); break; }
        if (a_format(a) == 0x90000) { plain = 1; if (!gz && a_code(a, 0) == 0) { res = B_UNSUP; break; } }
        u32 want = 0, have = 0; int check = ron && rar_next(&want); unsigned t = e_type(e) & 0170000; const char *hard = e_hard(e); wchar_t n[1300]; name_of(e, n, 1300); size_t l = wcslen(n);
        if (t == 0040000 || (l && (n[l - 1] == '/' || n[l - 1] == '\\'))) continue;
        if ((t && t != 0100000) || (hard && *hard)) { fin.skipped++; continue; }
        if (cmd.op == DO_GET && idx != cmd.index) continue;
        u64 mt = e_mtime(e) > 0 && e_mtime(e) < 0x3FFFFFFFFll ? (u64)e_mtime(e) * 10000000 + 116444736000000000ull : 0, size = e_hassize(e) && e_size(e) >= 0 ? (u64)e_size(e) : 0;
        if (cmd.op == DO_LIST) { send_entry(n, size, mt, idx); send_end(); sent++; continue; }
        int first = 1; u64 got = 0; intptr_t k;
        while ((k = a_data(a, obuf, sizeof obuf)) > 0) { if (first) { if (plain) inner_name(obuf, (size_t)k, NULL, n); send_entry(n, size, mt, idx); first = 0; } send_data(obuf, (size_t)k); got += (u64)k; if (check) have = crc_of(have, obuf, (size_t)k); }
        if (k < 0) { res = e_enc(e) > 0 && !abad ? cmd.pass[0] ? (strstr(a_err(a) ? a_err(a) : "", "assphrase") || a_format(a) == 0x50000 ? B_BADPASS : B_UNSUP) : B_LOCKED : why(a); break; }
        if (first) { if (plain) inner_name(obuf, 0, NULL, n); send_entry(n, size, mt, idx); }
        if ((!plain && e_hassize(e) && got != size) || (check && have != want && e_enc(e) <= 0)) { res = B_DAMAGED; break; }
        send_end(); sent++; if (cmd.op == DO_GET) break;
    }
    if (res == B_OK && gz && cmd.op == DO_UNPACK) { int k; while ((k = gz_read(agz, abuf, sizeof abuf)) > 0) {} if (k < 0) res = abad ? (u32)abad : B_DAMAGED; }     /* to the end, for its damage check */
    a_free(a); free(agz); agz = NULL; return res == B_OK && !sent ? B_EMPTY : res;
}
static u32 as_is(const wchar_t *type) {                      /* one ordinary file */
    u8 h[512]; wchar_t n[1300]; u64 all = src_size(), at = 0; size_t k = all < 512 ? (size_t)all : 512; static u8 big[40000]; size_t bk = all < sizeof big ? (size_t)all : sizeof big; if (cmd.nested) return B_KEEP;
    if (!src_read(0, h, k) || !src_read(0, big, bk)) return B_READ;
    inner_name(big, bk, type, n); send_entry(n, all, 0, 0);
    while (at < all) { k = all - at < sizeof obuf ? (size_t)(all - at) : sizeof obuf; if (!src_read(at, obuf, k)) return B_READ; send_data(obuf, k); at += k; }
    send_end(); return B_OK;
}
static u32 open_any(void) {
    u8 h[512] = {0}; if (!cmd.size) return B_EMPTY;
    size_t n = cmd.size < 512 ? (size_t)cmd.size : 512; if (!src_read(0, h, n)) return B_READ;
    if (n > 16 && !memcmp(h, "BNITBIN\x1A", 8)) return bnit();
    if (n > 16 && !memcmp(h, "Salted__", 8)) { u32 r = ssl_open(); if (r) return r; memset(h, 0, 512); n = ssl.size < 512 ? (size_t)ssl.size : 512; if (!src_read(0, h, n)) return B_READ; if (n > 16 && !memcmp(h, "BNITBIN\x1A", 8)) return as_is(NULL); }
    if (!is_archive(h, n)) return as_is(NULL);
    if (!load()) return B_UNSUP;
    if (h[0] == 'P') { const wchar_t *w = whole(); if (w) return cmd.op == DO_UNPACK ? as_is(w) : B_KEEP; }
    int one = h[0] == 0x1F || h[0] == 'B' || h[0] == 0xFD || h[0] == 0x28; rawonly = 0; u32 r = unpack(h[0] == 0x1F);
    if (r == B_EMPTY && one) { rawonly = 1; r = unpack(h[0] == 0x1F); rawonly = 0; }       /* a file of only zeros looks like an empty .tar */
    return r;
}

/* ---------- pictures ---------- */
#ifdef __linux__
static void psize(GdkPixbufLoader *l, int w, int h, gpointer big) { if (w < 1 || h < 1 || (u64)w * (u64)h > 250000000ull) { *(int *)big = 1; gdk_pixbuf_loader_set_size(l, 1, 1); } }
/* The library would ask the system's list of file types, which cannot be read from here. */
static const char *ptype(const u8 *b, u64 n) {
    static const struct { const char *t, *m; int at, n; } k[] = { { "png", "\x89PNG", 0, 4 }, { "jpeg", "\xFF\xD8\xFF", 0, 3 }, { "gif", "GIF8", 0, 4 }, { "bmp", "BM", 0, 2 }, { "tiff", "II*\0", 0, 4 }, { "tiff", "MM\0*", 0, 4 }, { "ico", "\0\0\1\0", 0, 4 }, { "webp", "WEBP", 8, 4 }, { "heif/avif", "ftyphe", 4, 6 }, { "heif/avif", "ftypmif1", 4, 8 }, { "heif/avif", "ftypmsf1", 4, 8 }, { "heif/avif", "ftypavi", 4, 7 } };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) if (n >= (u64)(k[i].at + k[i].n) && !memcmp(b + k[i].at, k[i].m, (size_t)k[i].n)) return k[i].t;
    return NULL;
}
/* The biggest picture of an icon is often a PNG, which the library's icon reader does not know. Returns where it is. */
static const u8 *icon_png(const u8 *b, u64 n, u64 *len) {
    if (n < 6) return NULL;
    u32 k = b[4] | b[5] << 8, best = 0; const u8 *o = NULL; for (u32 i = 0; i < k && 6 + (u64)(i + 1) * 16 <= n; i++) { const u8 *e = b + 6 + i * 16; u32 w = (e[0] ? e[0] : 256u) * (e[1] ? e[1] : 256u), z = e[8] | e[9] << 8 | e[10] << 16 | (u32)e[11] << 24, at = e[12] | e[13] << 8 | e[14] << 16 | (u32)e[15] << 24; if (w <= best || (u64)at + z > n || z < 8) continue; best = w; o = memcmp(b + at, "\x89PNG", 4) ? NULL : b + at; if (o) *len = z; }
    return o;
}
static u32 picture(void) {
    int big = 0; u8 *b, *row; if (gdk_pixbuf_major_version > 2 || gdk_pixbuf_minor_version > 42) return B_UNSUP;      /* newer ones start helpers of their own, which is not possible here */
    if (!cmd.size || cmd.size > (512u << 20)) return B_UNSUP;
    if (!(b = malloc((size_t)cmd.size))) return B_NOMEM;
    if (!src_read(0, b, (size_t)cmd.size)) return B_READ;
    const char *t = ptype(b, cmd.size); const u8 *from = b, *ip; u64 len = cmd.size, il; if (t && !strcmp(t, "ico") && (ip = icon_png(b, len, &il))) { t = "png"; from = ip; len = il; } GdkPixbufLoader *l = t ? gdk_pixbuf_loader_new_with_type(t, NULL) : NULL; if (!l) return B_DAMAGED;
    g_signal_connect(l, "size-prepared", G_CALLBACK(psize), &big); int ok = gdk_pixbuf_loader_write(l, from, (gsize)len, NULL); ok &= gdk_pixbuf_loader_close(l, NULL); free(b);
    GdkPixbuf *p = ok && !big ? gdk_pixbuf_loader_get_pixbuf(l) : NULL; if (!p || !(p = gdk_pixbuf_apply_embedded_orientation(p))) return B_DAMAGED;
    u32 x = (u32)gdk_pixbuf_get_width(p), y = (u32)gdk_pixbuf_get_height(p), n = (u32)gdk_pixbuf_get_n_channels(p), step = (u32)gdk_pixbuf_get_rowstride(p); const u8 *s = gdk_pixbuf_read_pixels(p); if (!(row = malloc((size_t)x * 4))) return B_NOMEM;
    Pic h = { x, y }; say(M_PICTURE, &h, sizeof h, NULL, 0);
    for (u32 j = 0; j < y; j++) { const u8 *q = s + (size_t)j * step; for (u32 i = 0; i < x; i++, q += n) { u32 a = n == 4 ? q[3] : 255; u8 *o = row + i * 4; o[0] = (u8)((q[2] * a + 127) / 255); o[1] = (u8)((q[1] * a + 127) / 255); o[2] = (u8)((q[0] * a + 127) / 255); o[3] = (u8)a; } send_data(row, (size_t)x * 4); }
    return B_OK;
}
/* Everything that is read from the disk is read now, because afterwards nothing can be. */
static void prepare(void) {
    static const char *const types[] = { "png", "jpeg", "gif", "bmp", "tiff", "ico", "webp", "heif/avif" }; u8 o[64], k[32] = {0}; BCRYPT_KEY_HANDLE q; ULONG g; const void *p[1] = { k }; ULONG n[1] = { 32 }; static const wchar_t *const h[] = { BCRYPT_MD5_ALGORITHM, BCRYPT_SHA1_ALGORITHM, BCRYPT_SHA256_ALGORITHM, BCRYPT_SHA512_ALGORITHM }; static const ULONG hl[] = { 16, 20, 32, 64 };
    setlocale(LC_ALL, "C.UTF-8"); tzset(); time_t t = 0; struct tm m; localtime_r(&t, &m); load();
    OPENSSL_init_crypto(OPENSSL_INIT_LOAD_CONFIG, NULL); for (int i = 0; i < 4; i++) hashes(h[i], p, n, 1, o, hl[i]); pbkdf(BCRYPT_SHA256_ALGORITHM, k, 8, k, 1, o, 48); pbkdf(BCRYPT_SHA512_ALGORITHM, k, 8, k, 1, o, 64);
    for (ULONG l = 32; l >= 16; l -= 8) if ((q = aes(BCRYPT_CHAIN_MODE_CBC, sizeof BCRYPT_CHAIN_MODE_CBC, k, l))) { BCryptDecrypt(q, k, 16, NULL, k, 16, o, 16, &g, 0); BCryptDestroyKey(q); }
    if ((q = aes(BCRYPT_CHAIN_MODE_GCM, sizeof BCRYPT_CHAIN_MODE_GCM, k, 32))) BCryptDestroyKey(q);
    for (size_t i = 0; i < sizeof types / sizeof *types; i++) { GdkPixbufLoader *l = gdk_pixbuf_loader_new_with_type(types[i], NULL); if (l) { gdk_pixbuf_loader_close(l, NULL); g_object_unref(l); } }
    void *heif = dlopen("libheif.so.1", RTLD_NOW | RTLD_NOLOAD); if (heif) { void *(*f)(void *) = (void *(*)(void *))dlsym(heif, "heif_init"); if (f) f(NULL); }      /* its decoders are files too */
}
#else
static u32 picture(void) {
    HMODULE w = LoadLibraryExW(L"windowscodecs.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32); HRESULT (WINAPI *mk)(UINT, IWICImagingFactory **) = w ? (HRESULT (WINAPI *)(UINT, IWICImagingFactory **))GetProcAddress(w, "WICCreateImagingFactory_Proxy") : NULL;
    IWICImagingFactory *k = NULL; IWICStream *s = NULL; IWICBitmapDecoder *d = NULL; IWICBitmapFrameDecode *f = NULL; IWICMetadataQueryReader *q = NULL; IWICFormatConverter *c = NULL; IWICBitmapFlipRotator *t = NULL; IWICBitmapSource *src; UINT x = 0, y = 0; int turn = 0; u32 res = B_DAMAGED; u8 *b, *row = NULL;
    if (!cmd.size || cmd.size > (512u << 20)) return B_UNSUP;
    if (!(b = malloc((size_t)cmd.size))) return B_NOMEM;
    if (!src_read(0, b, (size_t)cmd.size)) return B_READ;
    if (!mk || FAILED(mk(0x236, &k)) || FAILED(IWICImagingFactory_CreateStream(k, &s)) || FAILED(IWICStream_InitializeFromMemory(s, b, (DWORD)cmd.size)) || FAILED(IWICImagingFactory_CreateDecoderFromStream(k, (IStream *)s, NULL, WICDecodeMetadataCacheOnDemand, &d)) || FAILED(IWICBitmapDecoder_GetFrame(d, 0, &f))) goto out;
    if (SUCCEEDED(IWICBitmapFrameDecode_GetMetadataQueryReader(f, &q))) {
        PROPVARIANT v; memset(&v, 0, sizeof v);
        if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(q, L"/app1/ifd/{ushort=274}", &v)) && v.vt == VT_UI2 && v.uiVal >= 1 && v.uiVal <= 8) { static const int o[9] = { 0, 0, 8, 2, 16, 1 | 8, 1, 3 | 8, 3 }; turn = o[v.uiVal]; }
    }
    if (FAILED(IWICImagingFactory_CreateFormatConverter(k, &c)) || FAILED(IWICFormatConverter_Initialize(c, (IWICBitmapSource *)f, &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom))) goto out;
    src = (IWICBitmapSource *)c;
    if (turn) { IWICBitmap *m = NULL; if (SUCCEEDED(IWICImagingFactory_CreateBitmapFromSource(k, src, WICBitmapCacheOnLoad, &m)) && SUCCEEDED(IWICImagingFactory_CreateBitmapFlipRotator(k, &t)) && SUCCEEDED(IWICBitmapFlipRotator_Initialize(t, (IWICBitmapSource *)m, turn))) src = (IWICBitmapSource *)t; }
    if (FAILED(IWICBitmapSource_GetSize(src, &x, &y)) || !x || !y || (u64)x * y > 250000000ull) goto out;
    u32 rows = (4u << 20) / (x * 4) + 1; if (!(row = malloc((size_t)rows * x * 4))) { res = B_NOMEM; goto out; }
    Pic p = { x, y }; say(M_PICTURE, &p, sizeof p, NULL, 0); res = B_OK;
    for (UINT i = 0; i < y; i += rows) { UINT n = y - i < rows ? y - i : rows; WICRect r = { 0, (INT)i, (INT)x, (INT)n }; if (FAILED(IWICBitmapSource_CopyPixels(src, &r, x * 4, x * 4 * n, row))) { res = B_DAMAGED; break; } send_data(row, (size_t)n * x * 4); }
out:
    free(row); return res;                                   /* the process ends after a picture, which frees the rest */
}

#endif

/* ---------- tables: the usual Excel and JSON readers, with everything they touch kept in memory or sent on ---------- */
struct File { LONG refs; int src, sent; u64 size; u8 *b; size_t cap; };
struct Io { File *f; };
File *file_ref(File *f) { InterlockedIncrement(&f->refs); return f; }
void file_free(File *f) { if (f && !InterlockedDecrement(&f->refs)) { free(f->b); free(f); } }
u64 file_size(File *f) { return f->size; }
File *temp_new(void) { File *f = calloc(1, sizeof *f); if (f) f->refs = 1; return f; }
int file_add(File *f, const void *p, size_t n) {
    if (f->sent) { send_data(p, n); f->size += n; return 1; }
    if (f->size + n > f->cap) { size_t c = (size_t)(f->size + n) * 3 / 2 + 65536; u8 *b = realloc(f->b, c); if (!b) return 0; f->b = b; f->cap = c; }
    memcpy(f->b + f->size, p, n); f->size += n; return 1;
}
Io *io_open(File *f) { Io *o = f ? calloc(1, sizeof *o) : NULL; if (o) o->f = file_ref(f); return o; }
void io_close(Io *o) { if (o) { file_free(o->f); free(o); } }
static CRITICAL_SECTION one;
int io_read(Io *o, u64 off, void *p, size_t n) {
    if (off > o->f->size || o->f->size - off < n) return 0;
    if (!o->f->src) { if (o->f->sent) return 0; memcpy(p, o->f->b + off, n); return 1; }
    EnterCriticalSection(&one); int ok = src_read(off, p, n); LeaveCriticalSection(&one); return ok;
}
const char *view_open(File *f) { char *p = f->size && f->size < (1ull << 30) ? VirtualAlloc(NULL, (size_t)f->size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) : NULL; if (!p) return NULL; Io o = { f }; if (!io_read(&o, 0, p, (size_t)f->size)) { VirtualFree(p, 0, MEM_RELEASE); return NULL; } return p; }
#ifdef __linux__
int view_try(int (*f)(void *), void *arg, int *r) { *r = f(arg); return 1; }        /* all of it is in memory already */
#endif
void view_close(const char *p) { if (p) VirtualFree((void *)p, 0, MEM_RELEASE); }
Csv *csv_begin(File *f, int header, Prog *pr) { Csv *c = calloc(1, sizeof *c); (void)pr; if (!c) return NULL; c->file = f; c->header = header; f->sent = 1; if (f->size) send_data(f->b, (size_t)f->size); return c; }
int csv_add_block(Csv *c, u64 off) { (void)c; (void)off; return 1; }
void csv_finish(Csv *c, u64 size, u64 rows, int ncols) { (void)c; (void)size; (void)rows; (void)ncols; }
void csv_close(Csv *c) { if (c) { file_free(c->file); free(c); } }
/* Tells how far a JSON file is: finding its tables is the first 100 of 1000, and making them the rest. */
static struct { Prog *pr; volatile LONG quit, part, parts; HANDLE t; } howfar;
static DWORD WINAPI tell_run(void *a) {
    u32 last = 0; (void)a;
    while (!howfar.quit) {
        LONG64 t = howfar.pr->total, d = howfar.pr->done; double f = t > 0 && d > 0 ? d < t ? (double)d / t : 1 : 0; LONG n = howfar.parts; u32 v = (u32)(n ? 100 + 900 * (howfar.part + f) / n : 100 * f);
        if (v > last && v <= 1000) { last = v; say(M_PROGRESS, &v, 4, NULL, 0); }
        for (int i = 0; i < 10 && !howfar.quit; i++) Sleep(20);
    }
    return 0;
}
static void tell_end(void) { if (!howfar.t) return; howfar.quit = 1; WaitForSingleObject(howfar.t, INFINITE); CloseHandle(howfar.t); howfar.t = NULL; }
static u32 tables_run(Prog *made);
static u32 tables(void) { static Prog pr; howfar.pr = &pr; if (cmd.json) howfar.t = CreateThread(NULL, 0, tell_run, NULL, 0, NULL); u32 r = tables_run(&pr); tell_end(); return r; }
static u32 tables_run(Prog *pr) {
    File *f = temp_new(); wchar_t n[700]; u32 res = B_OK; int sent = 0; if (!f) return B_NOMEM;
    f->src = 1; f->size = cmd.size; Json *j = NULL; Xlsx *x = NULL; int k;
    if (cmd.json) { if (!(j = json_open(f, cmd.name, pr))) return B_DAMAGED; k = json_count(j); if (k > 1) k--; }           /* the last one lists every value again */
    else { if (xlsx_probe(f) != 1) return B_UNSUP; if (!(x = xlsx_open(f, pr))) return B_DAMAGED; k = xlsx_count(x); }
    pr->done = 0; howfar.parts = k < 200 ? k : 200;
    for (int i = 0; i < k && i < 200; i++) {
        pr->done = 0; howfar.part = i;
        if (x && xlsx_hidden(x, i) && k > 1) continue;
        const wchar_t *t = j ? json_name(j, i) : xlsx_name(x, i); swprintf(n, 700, L"%.300ls.csv", t && t[0] ? t : L"Table"); for (wchar_t *c = n; *c; c++) if (*c == '/' || *c == '\\') *c = '_';
        send_entry(n, 0, 0, (u32)i); Csv *c = j ? json_begin(j, pr) : xlsx_begin(x, 1, pr); int ok = c && (j ? json_load(j, i, c, pr) : xlsx_load(x, i, c, pr)); csv_close(c); if (!ok) { res = B_DAMAGED; break; }
        send_end(); sent++;
    }
    return res == B_OK && !sent ? B_EMPTY : res;
}

int main(void) {
#ifdef __linux__
    jail_early(); prepare(); jail();
#endif
    in = GetStdHandle(STD_INPUT_HANDLE); out = GetStdHandle(STD_OUTPUT_HANDLE); InitializeCriticalSection(&talk); InitializeCriticalSection(&one);
    for (;;) {
        DWORD k; u8 *p = (u8 *)&cmd; size_t n = 0; while (n < sizeof cmd) { if (!ReadFile(in, p + n, (DWORD)(sizeof cmd - n), &k, NULL) || !k) return 0; n += k; }
        cmd.name[599] = 0; cmd.pass[1099] = 0; memset(&fin, 0, sizeof fin); wn = 0; ssl.on = 0;
        fin.code = cmd.op == DO_PICTURE ? picture() : cmd.op == DO_TABLES ? tables() : open_any();
        SecureZeroMemory(cmd.pass, sizeof cmd.pass); SecureZeroMemory(win, sizeof win); say(M_DONE, &fin, sizeof fin, NULL, 0);
        if (cmd.op >= DO_PICTURE) return 0;
    }
}
