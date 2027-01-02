/* What tests/test.c needs on Linux. */
#include "win/windows.h"
#include <arpa/inet.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
static int w_printf(const char *f, ...) {
    static wchar_t g[1000], o[8000]; static char b[24000]; va_list a; va_start(a, f); MultiByteToWideChar(CP_UTF8, 0, f, -1, g, 1000); w_vsprintf(o, 8000, g, a); va_end(a);
    WideCharToMultiByte(CP_UTF8, 0, o, -1, b, sizeof b, NULL, NULL); return fputs(b, stdout);
}
#define printf w_printf
int wmain(int ac, wchar_t **av);
int main(int ac, char **av) { static wchar_t w[8][1000], *p[8]; if (ac > 8) ac = 8; for (int i = 0; i < ac; i++) { w_path(av[i], w[i], 1000); p[i] = w[i]; } return wmain(ac, p); }
