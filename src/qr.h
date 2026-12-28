/* QR codes: bytes in, a square of dark and light modules out (error correction level M, versions 1 to 9). */
#ifndef QR_H
#define QR_H
#define QR_MAX 53
typedef struct { int n; unsigned char m[QR_MAX][QR_MAX]; } Qr;       /* m[y][x]: 1 = dark */
int qr_make(Qr *q, const char *text);
#endif
