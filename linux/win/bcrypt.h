/* The Windows cryptography calls that crypto.c uses, done by OpenSSL. See ../crypt.c. */
#ifndef BLCIT_BCRYPT_H
#define BLCIT_BCRYPT_H
#include "windows.h"
typedef void *BCRYPT_ALG_HANDLE, *BCRYPT_HASH_HANDLE, *BCRYPT_KEY_HANDLE; typedef LONG NTSTATUS;
#define BCRYPT_SHA1_ALGORITHM L"SHA1"
#define BCRYPT_SHA256_ALGORITHM L"SHA256"
#define BCRYPT_SHA512_ALGORITHM L"SHA512"
#define BCRYPT_MD5_ALGORITHM L"MD5"
#define BCRYPT_AES_ALGORITHM L"AES"
#define BCRYPT_ALG_HANDLE_HMAC_FLAG 8
#define BCRYPT_CHAINING_MODE L"ChainingMode"
#define BCRYPT_CHAIN_MODE_GCM L"ChainingModeGCM"
#define BCRYPT_CHAIN_MODE_CBC L"ChainingModeCBC"
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 2
typedef struct { PUCHAR pbNonce, pbAuthData, pbTag; ULONG cbNonce, cbAuthData, cbTag; } BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO;
#define BCRYPT_INIT_AUTH_MODE_INFO(i) memset(&(i), 0, sizeof(i))
NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *h, const wchar_t *id, const wchar_t *who, ULONG flags);
static inline NTSTATUS BCryptCloseAlgorithmProvider(BCRYPT_ALG_HANDLE h, ULONG flags) { (void)h; (void)flags; return 0; }
NTSTATUS BCryptSetProperty(BCRYPT_ALG_HANDLE h, const wchar_t *k, PUCHAR v, ULONG n, ULONG flags);
NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE h, PUCHAR p, ULONG n, ULONG flags);
NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE a, BCRYPT_HASH_HANDLE *h, PUCHAR o, ULONG on, PUCHAR k, ULONG kn, ULONG flags);
NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE h, PUCHAR p, ULONG n, ULONG flags);
NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE h, PUCHAR o, ULONG n, ULONG flags);
NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE h);
NTSTATUS BCryptHash(BCRYPT_ALG_HANDLE a, PUCHAR k, ULONG kn, PUCHAR p, ULONG n, PUCHAR o, ULONG on);
NTSTATUS BCryptGenerateSymmetricKey(BCRYPT_ALG_HANDLE a, BCRYPT_KEY_HANDLE *k, PUCHAR o, ULONG on, PUCHAR p, ULONG n, ULONG flags);
NTSTATUS BCryptDestroyKey(BCRYPT_KEY_HANDLE k);
NTSTATUS BCryptEncrypt(BCRYPT_KEY_HANDLE k, PUCHAR in, ULONG n, void *info, PUCHAR iv, ULONG ivn, PUCHAR out, ULONG cap, ULONG *got, ULONG flags);
NTSTATUS BCryptDecrypt(BCRYPT_KEY_HANDLE k, PUCHAR in, ULONG n, void *info, PUCHAR iv, ULONG ivn, PUCHAR out, ULONG cap, ULONG *got, ULONG flags);
NTSTATUS BCryptDeriveKeyPBKDF2(BCRYPT_ALG_HANDLE a, PUCHAR pw, ULONG pn, PUCHAR salt, ULONG sn, ULONGLONG rounds, PUCHAR o, ULONG on, ULONG flags);
#endif
