/* Proves that a vault made on one system opens on the other.
   cross make F    makes a throwaway vault F (or a version 1 folder, if F does not end in .blcit)
   cross add F N   adds a file marked N
   cross check F M checks that exactly the files marked in M are there, byte for byte, and that password, code and recovery key work
   cross merge F G merges G into F */
#ifdef __linux__
#include "../linux/test.h"
#else
#include <winsock2.h>
#endif
#include "../src/vault.h"
#include "../src/crypto.h"
#include <stdio.h>
#include <stdlib.h>
static const char *PW = "throwaway p\xC3\xA4ss \xE2\x82\xAC 1"; static const u8 OTP[21] = "cross-check-totp-key", REC[21] = "cross-check-recovery";
static u8 *data(int mark, size_t *n) { *n = 200000 + (size_t)mark * 70001; u8 *b = malloc(*n); u32 s = (u32)mark * 2654435761u + 1; for (size_t i = 0; i < *n; i++) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; b[i] = (u8)s; } return b; }
static void name(int mark, wchar_t *o) { swprintf(o, 80, L"J\x00FC" L"rgen/\x6587\x4EF6 \xD83D\xDE00/%d.bin", mark); }
static int add(Vault *v, int mark) { size_t n; u8 *b = data(mark, &n); wchar_t w[80]; u8 id[16]; name(mark, w); Wr *o = wr_new(v); int ok = o && wr_add(o, b, n) && wr_done(o, w, 0, NULL, 1, id); free(b); return ok; }
int wmain(int ac, wchar_t **av) {
    Vault *v = NULL; Prog p = {0}; if (ac < 3 || !crypto_init()) return 2; if (getenv("CROSS_PW")) PW = getenv("CROSS_PW"); int r, ok = 1, single = wcslen(av[2]) > 6 && !wcscmp(av[2] + wcslen(av[2]) - 6, L".blcit");
    if (!wcscmp(av[1], L"make")) { u8 vid[16]; r = rnd(vid, 16) ? single ? vault_make(av[2], L"Cross \x00FC", vid, PW, OTP, REC, &v) : vault_create(av[2], PW, OTP, REC, &v) : -1; ok = r == V_OK && add(v, 1); }
    else if ((r = vault_open(av[2], PW, NULL, &v)) != V_OK) ok = 0;
    else if (!wcscmp(av[1], L"add")) ok = add(v, _wtoi(av[3]));
    else if (!wcscmp(av[1], L"merge")) { Merge m = {0}; ok = vault_merge(v, av[3], 1, 0, &m, &p); printf("merged: %d added\n", m.added); }
    else {
        Item *it; int n = vault_list(v, &it), want = 0; for (const wchar_t *m = av[3]; *m; m++) { wchar_t w[80]; name(*m - '0', w); want++; int hit = 0; for (int i = 0; i < n; i++) if (!wcscmp(it[i].name, w)) { size_t l; u8 *b = data(*m - '0', &l), *t = malloc(l); File *f = vault_file(v, it[i].id); Io *io = io_open(f); hit = io && file_size(f) == l && io_read(io, 0, t, l) && !memcmp(b, t, l); io_close(io); file_free(f); free(b); free(t); } if (!hit) { printf("file %d is wrong\n", *m - '0'); ok = 0; } }
        if (n != want) { printf("%d files, not %d\n", n, want); ok = 0; } items_free(it, n); wchar_t c[10]; swprintf(c, 10, L"%06u", totp_at(OTP, 20, totp_step())); if (vault_code(v, c) != CODE_OK) { printf("the code is refused\n"); ok = 0; }
        vault_close(v); v = NULL; if ((r = vault_open(av[2], NULL, REC, &v)) != V_OK) { printf("the recovery key fails\n"); ok = 0; }
    }
    if (v) vault_close(v); printf("%ls %ls: %s (%d)\n", av[1], av[2], ok ? "ok" : "FAILED", r); return !ok;
}
