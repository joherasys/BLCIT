#include "qr.h"
#include <string.h>
#include <stdlib.h>
typedef unsigned char u8;

/* level M: error bytes per block, blocks in group 1, data bytes in each, blocks in group 2 (one byte longer) */
static const u8 T[10][4] = { {0}, {10,1,16,0}, {16,1,28,0}, {26,1,44,0}, {18,2,32,0}, {24,2,43,0}, {16,4,27,0}, {18,4,31,0}, {22,2,38,2}, {22,3,36,2} };
static const u8 AL[10][3] = { {0}, {0}, {6,18}, {6,22}, {6,26}, {6,30}, {6,34}, {6,22,38}, {6,24,42}, {6,26,46} };

static u8 mul(u8 a, u8 b) { int r = 0; for (int i = 7; i >= 0; i--) { r = r << 1 ^ (r >> 7) * 0x11D; r ^= (b >> i & 1) * a; } return (u8)r; }
static void ecc(const u8 *d, int n, int e, u8 *out) {
    u8 g[32] = {0}, root = 1; g[e - 1] = 1;
    for (int i = 0; i < e; i++) { for (int j = 0; j < e; j++) { g[j] = mul(g[j], root); if (j + 1 < e) g[j] ^= g[j + 1]; } root = mul(root, 2); }
    memset(out, 0, e);
    for (int i = 0; i < n; i++) { u8 f = d[i] ^ out[0]; memmove(out, out + 1, e - 1); out[e - 1] = 0; for (int j = 0; j < e; j++) out[j] ^= mul(g[j], f); }
}
static u8 used[QR_MAX][QR_MAX];
static void set(Qr *q, int x, int y, int v) { if (x >= 0 && y >= 0 && x < q->n && y < q->n) { q->m[y][x] = (u8)v; used[y][x] = 1; } }
static void finder(Qr *q, int cx, int cy) {
    for (int y = -4; y <= 4; y++) for (int x = -4; x <= 4; x++) { int d = abs(x) > abs(y) ? abs(x) : abs(y); set(q, cx + x, cy + y, d != 2 && d != 4); }
}
static void format(Qr *q, int mask) {
    int data = 0 << 3 | mask, r = data, b;                               /* level M is 00 */
    for (int i = 0; i < 10; i++) r = r << 1 ^ (r >> 9) * 0x537;
    b = (data << 10 | r) ^ 0x5412;
#define BIT(i) (b >> (i) & 1)
    for (int i = 0; i <= 5; i++) set(q, 8, i, BIT(i));
    set(q, 8, 7, BIT(6)); set(q, 8, 8, BIT(7)); set(q, 7, 8, BIT(8));
    for (int i = 9; i < 15; i++) set(q, 14 - i, 8, BIT(i));
    for (int i = 0; i < 8; i++) set(q, q->n - 1 - i, 8, BIT(i));
    for (int i = 8; i < 15; i++) set(q, 8, q->n - 15 + i, BIT(i));
    set(q, 8, q->n - 8, 1);
}
static int flip(int m, int x, int y) {
    switch (m) {
    case 0: return (x + y) % 2 == 0; case 1: return y % 2 == 0; case 2: return x % 3 == 0; case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0; case 5: return x * y % 2 + x * y % 3 == 0; case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    }
    return ((x + y) % 2 + x * y % 3) % 2 == 0;
}
static void apply(Qr *q, int m) { for (int y = 0; y < q->n; y++) for (int x = 0; x < q->n; x++) if (!used[y][x]) q->m[y][x] ^= flip(m, x, y); }
static int penalty(const Qr *q) {
    int n = q->n, s = 0, dark = 0;
    for (int d = 0; d < 2; d++) for (int a = 0; a < n; a++) {
        int run = 0, last = -1, h = 0;
        for (int b = 0; b < n; b++) {
            int c = d ? q->m[b][a] : q->m[a][b];
            if (c == last) { if (++run == 5) s += 3; else if (run > 5) s++; } else { run = 1; last = c; }
            h = (h << 1 | c) & 0x7FF;
            if (b >= 10 && (h == 0x5D0 || h == 0x05D)) s += 40;
        }
    }
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
        int c = q->m[y][x]; dark += c;
        if (x + 1 < n && y + 1 < n && c == q->m[y][x + 1] && c == q->m[y + 1][x] && c == q->m[y + 1][x + 1]) s += 3;
    }
    return s + abs(dark * 20 - n * n * 10) / (n * n) * 10;
}
int qr_make(Qr *q, const char *text) {
    int len = (int)strlen(text), v = 1, cap = 0; u8 d[256] = {0}, all[400]; int bits = 0, na = 0;
    for (; v <= 9; v++) { cap = T[v][1] * T[v][2] + T[v][3] * (T[v][2] + 1); if (len + 2 <= cap) break; }
    if (v > 9) return 0;
#define PUT(val, k) for (int i_ = (k) - 1; i_ >= 0; i_--, bits++) d[bits >> 3] |= ((val) >> i_ & 1) << (7 - (bits & 7))
    PUT(4, 4); PUT(len, 8);
    for (int i = 0; i < len; i++) PUT((u8)text[i], 8);
    bits += cap * 8 - bits < 4 ? cap * 8 - bits : 4; bits = (bits + 7) & ~7;
    for (int i = bits / 8, p = 0xEC; i < cap; i++, p ^= 0xEC ^ 0x11) d[i] = (u8)p;

    int nb = T[v][1] + T[v][3], e = T[v][0]; u8 ec[8][32]; int at[8], ln[8];
    for (int i = 0, o = 0; i < nb; i++) { ln[i] = T[v][2] + (i >= T[v][1]); at[i] = o; o += ln[i]; ecc(d + at[i], ln[i], e, ec[i]); }
    for (int k = 0; k <= T[v][2]; k++) for (int i = 0; i < nb; i++) if (k < ln[i]) all[na++] = d[at[i] + k];
    for (int k = 0; k < e; k++) for (int i = 0; i < nb; i++) all[na++] = ec[i][k];

    memset(q, 0, sizeof *q); memset(used, 0, sizeof used); int n = q->n = 17 + 4 * v;
    for (int i = 0; i < n; i++) { set(q, 6, i, i % 2 == 0); set(q, i, 6, i % 2 == 0); }
    finder(q, 3, 3); finder(q, n - 4, 3); finder(q, 3, n - 4);
    int na2 = v == 1 ? 0 : v < 7 ? 2 : 3;
    for (int i = 0; i < na2; i++) for (int j = 0; j < na2; j++) {
        if ((!i && !j) || (!i && j == na2 - 1) || (i == na2 - 1 && !j)) continue;
        for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) set(q, AL[v][i] + x, AL[v][j] + y, (abs(x) > abs(y) ? abs(x) : abs(y)) != 1);
    }
    format(q, 0);
    if (v >= 7) {
        int r = v; for (int i = 0; i < 12; i++) r = r << 1 ^ (r >> 11) * 0x1F25;
        long b = (long)v << 12 | r;
        for (int i = 0; i < 18; i++) { int a = n - 11 + i % 3, c = i / 3; set(q, a, c, b >> i & 1); set(q, c, a, b >> i & 1); }
    }
    int i = 0;
    for (int r = n - 1; r >= 1; r -= 2) {
        if (r == 6) r = 5;
        for (int s = 0; s < n; s++) for (int j = 0; j < 2; j++) {
            int x = r - j, y = ((r + 1) & 2) == 0 ? n - 1 - s : s;
            if (!used[y][x] && i < na * 8) { q->m[y][x] = all[i >> 3] >> (7 - (i & 7)) & 1; i++; }
        }
    }
    int best = 0, low = 1 << 30;
    for (int m = 0; m < 8; m++) { apply(q, m); format(q, m); int p = penalty(q); if (p < low) { low = p; best = m; } apply(q, m); }
    apply(q, best); format(q, best);
    return 1;
}
