#include "crypto.h"
#include <stdlib.h>
#include <string.h>

static BCRYPT_ALG_HANDLE aGcm, aSha, aH256, aH1;

int crypto_init(void) {
    if (aGcm) return 1;
    if (BCryptOpenAlgorithmProvider(&aSha, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0
        || BCryptOpenAlgorithmProvider(&aH256, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0
        || BCryptOpenAlgorithmProvider(&aH1, BCRYPT_SHA1_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0
        || BCryptOpenAlgorithmProvider(&aGcm, BCRYPT_AES_ALGORITHM, NULL, 0) < 0) return 0;
    return BCryptSetProperty(aGcm, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof BCRYPT_CHAIN_MODE_GCM, 0) >= 0;
}
int rnd(void *p, size_t n) { return BCryptGenRandom(NULL, p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0; }
void wipe(void *p, size_t n) { if (p) SecureZeroMemory(p, n); }

/* ---------- hashes ---------- */
int sha_begin(Sha *s) { s->h = NULL; return BCryptCreateHash(aSha, &s->h, NULL, 0, NULL, 0, 0) >= 0; }
int sha_add(Sha *s, const void *p, size_t n) {
    const u8 *b = p;
    while (n) { ULONG k = n > (1u << 30) ? 1u << 30 : (ULONG)n; if (BCryptHashData(s->h, (PUCHAR)b, k, 0) < 0) return 0; b += k; n -= k; }
    return 1;
}
int sha_end(Sha *s, u8 out[32]) {
    int ok = 1;
    if (s->h && out) ok = BCryptFinishHash(s->h, out, 32, 0) >= 0;
    if (s->h) BCryptDestroyHash(s->h);
    s->h = NULL; return ok;
}
static int hmac(BCRYPT_ALG_HANDLE a, const void *key, size_t kn, const void *p, size_t n, u8 *out, ULONG on) {
    return BCryptHash(a, (PUCHAR)key, (ULONG)kn, (PUCHAR)p, (ULONG)n, out, on) >= 0;
}
int hmac256(const void *key, size_t kn, const void *p, size_t n, u8 out[32]) { return hmac(aH256, key, kn, p, n, out, 32); }
int hmac1(const void *key, size_t kn, const void *p, size_t n, u8 out[20]) { return hmac(aH1, key, kn, p, n, out, 20); }

/* ---------- AES-256-GCM ---------- */
int gcm_key(Gcm *g, const u8 key[32]) { g->k = NULL; return BCryptGenerateSymmetricKey(aGcm, &g->k, NULL, 0, (PUCHAR)key, 32, 0) >= 0; }
void gcm_free(Gcm *g) { if (g->k) BCryptDestroyKey(g->k); g->k = NULL; }
int gcm_seal(Gcm *g, const u8 nonce[12], const void *aad, size_t an, const void *in, size_t n, void *out, u8 tag[16]) {
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO i; ULONG got = 0; BCRYPT_INIT_AUTH_MODE_INFO(i);
    i.pbNonce = (PUCHAR)nonce; i.cbNonce = 12; i.pbAuthData = (PUCHAR)aad; i.cbAuthData = (ULONG)an; i.pbTag = tag; i.cbTag = 16;
    return BCryptEncrypt(g->k, (PUCHAR)in, (ULONG)n, &i, NULL, 0, out, (ULONG)n, &got, 0) >= 0 && got == n;
}
int gcm_open(Gcm *g, const u8 nonce[12], const void *aad, size_t an, const void *in, size_t n, void *out, const u8 tag[16]) {
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO i; ULONG got = 0; BCRYPT_INIT_AUTH_MODE_INFO(i);
    i.pbNonce = (PUCHAR)nonce; i.cbNonce = 12; i.pbAuthData = (PUCHAR)aad; i.cbAuthData = (ULONG)an; i.pbTag = (PUCHAR)tag; i.cbTag = 16;
    return BCryptDecrypt(g->k, (PUCHAR)in, (ULONG)n, &i, NULL, 0, out, (ULONG)n, &got, 0) >= 0 && got == n;
}

/* ---------- scrypt (RFC 7914) ---------- */
static void salsa8(u32 b[16]) {
    u32 x[16]; memcpy(x, b, 64);
#define R(a, k) ((a) << (k) | (a) >> (32 - (k)))
    for (int i = 0; i < 4; i++) {
        x[4] ^= R(x[0] + x[12], 7);   x[8] ^= R(x[4] + x[0], 9);    x[12] ^= R(x[8] + x[4], 13);  x[0] ^= R(x[12] + x[8], 18);
        x[9] ^= R(x[5] + x[1], 7);    x[13] ^= R(x[9] + x[5], 9);   x[1] ^= R(x[13] + x[9], 13);  x[5] ^= R(x[1] + x[13], 18);
        x[14] ^= R(x[10] + x[6], 7);  x[2] ^= R(x[14] + x[10], 9);  x[6] ^= R(x[2] + x[14], 13);  x[10] ^= R(x[6] + x[2], 18);
        x[3] ^= R(x[15] + x[11], 7);  x[7] ^= R(x[3] + x[15], 9);   x[11] ^= R(x[7] + x[3], 13);  x[15] ^= R(x[11] + x[7], 18);
        x[1] ^= R(x[0] + x[3], 7);    x[2] ^= R(x[1] + x[0], 9);    x[3] ^= R(x[2] + x[1], 13);   x[0] ^= R(x[3] + x[2], 18);
        x[6] ^= R(x[5] + x[4], 7);    x[7] ^= R(x[6] + x[5], 9);    x[4] ^= R(x[7] + x[6], 13);   x[5] ^= R(x[4] + x[7], 18);
        x[11] ^= R(x[10] + x[9], 7);  x[8] ^= R(x[11] + x[10], 9);  x[9] ^= R(x[8] + x[11], 13);  x[10] ^= R(x[9] + x[8], 18);
        x[12] ^= R(x[15] + x[14], 7); x[13] ^= R(x[12] + x[15], 9); x[14] ^= R(x[13] + x[12], 13); x[15] ^= R(x[14] + x[13], 18);
    }
    for (int i = 0; i < 16; i++) b[i] += x[i];
}
static void blockmix(const u32 *in, u32 *out, u32 r) {
    u32 x[16]; memcpy(x, in + (2 * r - 1) * 16, 64);
    for (u32 i = 0; i < 2 * r; i++) {
        for (int k = 0; k < 16; k++) x[k] ^= in[i * 16 + k];
        salsa8(x); memcpy(out + (i / 2 + (i & 1) * r) * 16, x, 64);
    }
}
int scrypt(const void *pw, size_t pn, const void *salt, size_t sn, u32 logN, u32 r, u32 p, u8 *out, size_t on) {
    if (logN < 1 || logN > 20 || !r || r > 32 || !p || p > 16) return 0;
    size_t bl = 128 * (size_t)r, N = (size_t)1 << logN; int ok = 0;
    u8 *b = malloc(bl * p); u32 *v = VirtualAlloc(NULL, bl * (N + 2), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (b && v && BCryptDeriveKeyPBKDF2(aH256, (PUCHAR)pw, (ULONG)pn, (PUCHAR)salt, (ULONG)sn, 1, b, (ULONG)(bl * p), 0) >= 0) {
        size_t w = bl / 4; u32 *x = v + N * w, *y = x + w;
        for (u32 q = 0; q < p; q++) {
            memcpy(x, b + q * bl, bl);
            for (size_t i = 0; i < N; i++) { memcpy(v + i * w, x, bl); blockmix(v + i * w, x, r); }
            for (size_t i = 0; i < N; i++) {
                const u32 *s = v + (x[(2 * r - 1) * 16] & (N - 1)) * w;
                for (size_t k = 0; k < w; k++) y[k] = x[k] ^ s[k];
                blockmix(y, x, r);
            }
            memcpy(b + q * bl, x, bl);
        }
        ok = BCryptDeriveKeyPBKDF2(aH256, (PUCHAR)pw, (ULONG)pn, b, (ULONG)(bl * p), 1, out, (ULONG)on, 0) >= 0;
    }
    if (v) { wipe(v, bl * (N + 2)); VirtualFree(v, 0, MEM_RELEASE); }
    if (b) { wipe(b, bl * p); free(b); }
    return ok;
}

/* ---------- base32 and authenticator codes (RFC 4648, 4226, 6238) ---------- */
int b32_enc(const u8 *p, size_t n, char *out) {
    int k = 0, bits = 0; u32 v = 0;
    for (size_t i = 0; i < n; i++) { v = v << 8 | p[i]; bits += 8; while (bits >= 5) { bits -= 5; out[k++] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567"[v >> bits & 31]; } }
    if (bits) out[k++] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567"[v << (5 - bits) & 31];
    out[k] = 0; return k;
}
int b32_dec(const char *s, u8 *out, size_t cap) {
    size_t k = 0; int bits = 0; u32 v = 0;
    for (; *s; s++) {
        char c = *s; int d;
        if (c == ' ' || c == '-' || c == '\t') continue;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c >= 'A' && c <= 'Z') d = c - 'A'; else if (c >= '2' && c <= '7') d = c - '2' + 26;
        else if (c == '0') d = 'O' - 'A'; else if (c == '1') d = 'I' - 'A';      /* common reading mistakes */
        else return -1;
        v = v << 5 | d; bits += 5;
        if (bits >= 8) { bits -= 8; if (k == cap) return -1; out[k++] = (u8)(v >> bits); }
    }
    return (int)k;
}
u32 totp_at(const u8 *secret, size_t n, u64 step) {
    u8 m[8], h[20]; for (int i = 7; i >= 0; i--) { m[i] = (u8)step; step >>= 8; }
    if (!hmac1(secret, n, m, 8, h)) return 0xFFFFFFFF;
    int o = h[19] & 15;
    return (((u32)h[o] & 127) << 24 | (u32)h[o + 1] << 16 | (u32)h[o + 2] << 8 | h[o + 3]) % 1000000;
}
u64 totp_step(void) {
    FILETIME f; GetSystemTimeAsFileTime(&f);
    return (((u64)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10000000 - 11644473600ull) / 30;
}
