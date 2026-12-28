/* Draws the app icon (a padlock on a blue tile) and writes it as an .ico file. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
static void put(FILE *f, uint32_t v, int n) { while (n--) { fputc((int)(v & 255), f); v >>= 8; } }
static double box(double x, double y, double cx, double cy, double w, double h, double r) {      /* distance to a rounded box */
    double a = fabs(x - cx) - w + r, b = fabs(y - cy) - h + r; return hypot(a > 0 ? a : 0, b > 0 ? b : 0) + fmin(fmax(a, b), 0) - r;
}
static int pixel(double x, double y, double *c) {
    if (box(x, y, 50, 50, 48, 48, 22) > 0) return 0;
    c[0] = 44 - y * 0.24; c[1] = 112 - y * 0.52; c[2] = 214 - y * 0.9;
    double arch = y < 40 ? fabs(hypot(x - 50, y - 40) - 17) : fabs(fabs(x - 50) - 17);
    if (arch < 5 && y < 52) c[0] = 214, c[1] = 224, c[2] = 240;
    if (box(x, y, 50, 63, 28, 20, 7) < 0) {
        c[0] = 255; c[1] = 255; c[2] = 255;
        if (hypot(x - 50, y - 59) < 6 || (fabs(x - 50) < 2.8 && y > 59 && y < 73)) c[0] = 26, c[1] = 74, c[2] = 150;
    }
    return 1;
}
int main(int argc, char **argv) {
    static const int size[] = { 16, 20, 24, 32, 40, 48, 64, 128, 256 }; enum { N = 9, SS = 8 };
    FILE *f = argc > 1 ? fopen(argv[1], "wb") : NULL; if (!f) return 1;
    put(f, 0, 2); put(f, 1, 2); put(f, N, 2); uint32_t at = 6 + 16 * N;
    for (int i = 0; i < N; i++) { uint32_t s = (uint32_t)size[i], b = 40 + s * s * 4 + (s + 31) / 32 * 4 * s; put(f, s & 255, 1); put(f, s & 255, 1); put(f, 0, 2); put(f, 1, 2); put(f, 32, 2); put(f, b, 4); put(f, at, 4); at += b; }
    for (int i = 0; i < N; i++) {
        int s = size[i]; put(f, 40, 4); put(f, (uint32_t)s, 4); put(f, (uint32_t)s * 2, 4); put(f, 1, 2); put(f, 32, 2); for (int j = 0; j < 6; j++) put(f, 0, 4);
        for (int y = s - 1; y >= 0; y--) for (int x = 0; x < s; x++) {
            double t[3] = { 0 }, c[3]; int n = 0;
            for (int k = 0; k < SS * SS; k++) if (pixel((x + (k % SS + .5) / SS) * 100 / s, (y + (k / SS + .5) / SS) * 100 / s, c)) { n++; for (int q = 0; q < 3; q++) t[q] += c[q]; }
            for (int q = 2; q >= 0; q--) put(f, n ? (uint32_t)(t[q] / n + .5) : 0, 1);
            put(f, (uint32_t)(n * 255 / (SS * SS)), 1);
        }
        for (int j = 0; j < (s + 31) / 32 * 4 * s; j++) fputc(0, f);
    }
    return fclose(f) != 0;
}
