/* Small wrappers over Windows CNG, plus scrypt, base32 and authenticator codes. */
#ifndef CRYPTO_H
#define CRYPTO_H
#include "base.h"
#include <bcrypt.h>

int  crypto_init(void);
int  rnd(void *p, size_t n);
void wipe(void *p, size_t n);

typedef struct { BCRYPT_HASH_HANDLE h; } Sha;
int  sha_begin(Sha *s);
int  sha_add(Sha *s, const void *p, size_t n);
int  sha_end(Sha *s, u8 out[32]);     /* out may be NULL: just frees */
int  hmac256(const void *key, size_t kn, const void *p, size_t n, u8 out[32]);
int  hmac1(const void *key, size_t kn, const void *p, size_t n, u8 out[20]);

typedef struct { BCRYPT_KEY_HANDLE k; } Gcm;                /* AES-256-GCM */
int  gcm_key(Gcm *g, const u8 key[32]);
void gcm_free(Gcm *g);
int  gcm_seal(Gcm *g, const u8 nonce[12], const void *aad, size_t an, const void *in, size_t n, void *out, u8 tag[16]);
int  gcm_open(Gcm *g, const u8 nonce[12], const void *aad, size_t an, const void *in, size_t n, void *out, const u8 tag[16]);

int  scrypt(const void *pw, size_t pn, const void *salt, size_t sn, u32 logN, u32 r, u32 p, u8 *out, size_t on);

int  b32_enc(const u8 *p, size_t n, char *out);             /* returns the length, adds a terminator */
int  b32_dec(const char *s, u8 *out, size_t cap);           /* skips spaces and dashes; -1 = not base32 */
u32  totp_at(const u8 *secret, size_t n, u64 step);         /* 6 digits */
u64  totp_step(void);                                       /* 30-second steps since 1970 */
#endif
