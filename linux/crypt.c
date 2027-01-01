/* AES-256-GCM, SHA, HMAC and PBKDF2 from OpenSSL, behind the calls crypto.c makes on Windows. */
#include "win/bcrypt.h"
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

typedef struct { EVP_CIPHER_CTX *enc, *dec; pthread_mutex_t m; } Key;
static const EVP_MD *md(BCRYPT_ALG_HANDLE a) { return a; }
#define R(x) ((x) ? 0 : -1)

NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *h, const wchar_t *id, const wchar_t *who, ULONG flags) {
    (void)who; (void)flags; *h = !lstrcmpW(id, BCRYPT_SHA1_ALGORITHM) ? (void *)EVP_sha1() : !lstrcmpW(id, BCRYPT_SHA256_ALGORITHM) ? (void *)EVP_sha256() : (void *)EVP_aes_256_gcm(); return R(*h);
}
NTSTATUS BCryptSetProperty(BCRYPT_ALG_HANDLE h, const wchar_t *k, PUCHAR v, ULONG n, ULONG flags) { (void)h; (void)k; (void)v; (void)n; (void)flags; return 0; }      /* it is GCM already */
NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE h, PUCHAR p, ULONG n, ULONG flags) { (void)h; (void)flags; return R(RAND_bytes(p, (int)n) == 1); }
NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE a, BCRYPT_HASH_HANDLE *h, PUCHAR o, ULONG on, PUCHAR k, ULONG kn, ULONG flags) {
    (void)o; (void)on; (void)k; (void)kn; (void)flags; EVP_MD_CTX *c = EVP_MD_CTX_new(); if (c && !EVP_DigestInit_ex(c, md(a), NULL)) { EVP_MD_CTX_free(c); c = NULL; } *h = c; return R(c);
}
NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE h, PUCHAR p, ULONG n, ULONG flags) { (void)flags; return R(EVP_DigestUpdate(h, p, n)); }
NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE h, PUCHAR o, ULONG n, ULONG flags) { (void)n; (void)flags; return R(EVP_DigestFinal_ex(h, o, NULL)); }
NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE h) { EVP_MD_CTX_free(h); return 0; }
NTSTATUS BCryptHash(BCRYPT_ALG_HANDLE a, PUCHAR k, ULONG kn, PUCHAR p, ULONG n, PUCHAR o, ULONG on) {
    unsigned got = 0; return R(HMAC(md(a), k ? k : (PUCHAR)"", (int)kn, p, n, o, &got) && got == on);
}
NTSTATUS BCryptDestroyKey(BCRYPT_KEY_HANDLE h) { Key *k = h; if (k) { EVP_CIPHER_CTX_free(k->enc); EVP_CIPHER_CTX_free(k->dec); pthread_mutex_destroy(&k->m); free(k); } return 0; }       /* OpenSSL wipes the key */
NTSTATUS BCryptGenerateSymmetricKey(BCRYPT_ALG_HANDLE a, BCRYPT_KEY_HANDLE *o, PUCHAR ob, ULONG on, PUCHAR p, ULONG n, ULONG flags) {
    (void)a; (void)ob; (void)on; (void)flags; *o = NULL; Key *k = n == 32 ? calloc(1, sizeof *k) : NULL; if (!k) return -1;
    pthread_mutex_init(&k->m, NULL); k->enc = EVP_CIPHER_CTX_new(); k->dec = EVP_CIPHER_CTX_new();
    if (!k->enc || !k->dec || !EVP_EncryptInit_ex(k->enc, EVP_aes_256_gcm(), NULL, p, NULL) || !EVP_DecryptInit_ex(k->dec, EVP_aes_256_gcm(), NULL, p, NULL)) { BCryptDestroyKey(k); return -1; }
    *o = k; return 0;
}
NTSTATUS BCryptEncrypt(BCRYPT_KEY_HANDLE h, PUCHAR in, ULONG n, void *info, PUCHAR iv, ULONG ivn, PUCHAR out, ULONG cap, ULONG *got, ULONG flags) {
    (void)iv; (void)ivn; (void)flags; BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO *i = info; Key *k = h; int l = 0, z = 0, ok; unsigned char end[16]; if (cap < n || n > INT32_MAX || i->cbNonce != 12) return -1;
    pthread_mutex_lock(&k->m);
    ok = EVP_EncryptInit_ex(k->enc, NULL, NULL, NULL, i->pbNonce) && (!i->cbAuthData || EVP_EncryptUpdate(k->enc, NULL, &z, i->pbAuthData, (int)i->cbAuthData)) && (!n || EVP_EncryptUpdate(k->enc, out, &l, in, (int)n))
        && EVP_EncryptFinal_ex(k->enc, end, &z) && EVP_CIPHER_CTX_ctrl(k->enc, EVP_CTRL_GCM_GET_TAG, (int)i->cbTag, i->pbTag);
    pthread_mutex_unlock(&k->m); *got = (ULONG)l; return R(ok);
}
NTSTATUS BCryptDecrypt(BCRYPT_KEY_HANDLE h, PUCHAR in, ULONG n, void *info, PUCHAR iv, ULONG ivn, PUCHAR out, ULONG cap, ULONG *got, ULONG flags) {
    (void)iv; (void)ivn; (void)flags; BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO *i = info; Key *k = h; int l = 0, z = 0, ok; unsigned char end[16], tag[16]; if (cap < n || n > INT32_MAX || i->cbNonce != 12 || i->cbTag != 16) return -1;
    memcpy(tag, i->pbTag, 16); pthread_mutex_lock(&k->m);
    ok = EVP_DecryptInit_ex(k->dec, NULL, NULL, NULL, i->pbNonce) && (!i->cbAuthData || EVP_DecryptUpdate(k->dec, NULL, &z, i->pbAuthData, (int)i->cbAuthData)) && (!n || EVP_DecryptUpdate(k->dec, out, &l, in, (int)n))
        && EVP_CIPHER_CTX_ctrl(k->dec, EVP_CTRL_GCM_SET_TAG, 16, tag) && EVP_DecryptFinal_ex(k->dec, end, &z) > 0;
    pthread_mutex_unlock(&k->m); if (!ok && n) explicit_bzero(out, n);        /* nothing unchecked is ever handed on */
    *got = (ULONG)l; return R(ok);
}
NTSTATUS BCryptDeriveKeyPBKDF2(BCRYPT_ALG_HANDLE a, PUCHAR pw, ULONG pn, PUCHAR salt, ULONG sn, ULONGLONG rounds, PUCHAR o, ULONG on, ULONG flags) {
    (void)flags; return R(PKCS5_PBKDF2_HMAC((const char *)pw, (int)pn, salt, (int)sn, (int)rounds, md(a), (int)on, o));
}
