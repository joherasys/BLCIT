/* A helper that has been taken over: sends BLCIT things it never should. The password says which. */
#include "../src/bbmsg.h"
#include <stdlib.h>
#ifdef __linux__
#include "../linux/jail.h"
#endif
static HANDLE o; static void w(const void *p, DWORD n) { DWORD k; WriteFile(o, p, n, &k, NULL); }
static void msg(u32 t, const void *p, u32 n) { Msg m = { t, n }; w(&m, sizeof m); if (n) w(p, n); }
int main(void) {
#ifdef __linux__
    jail_early(); jail();
#endif
    static Cmd c; static u8 b[MSG_MAX]; DWORD k; u8 *p = (u8 *)&c; size_t n = 0; o = GetStdHandle(STD_OUTPUT_HANDLE); while (n < sizeof c && ReadFile(GetStdHandle(STD_INPUT_HANDLE), p + n, (DWORD)(sizeof c - n), &k, NULL) && k) n += k;
    struct { Entry e; wchar_t n[4]; } e = { { 0 }, L"abc" }; Done d = { 0 }; AskRead a = { 0 }; Msg m;
    if (c.op == DO_TABLES) {                                                                                     /* how far it is: 0 is honest, the rest are not. The file's name says which */
        u32 v[] = { 10, 500, 1000 }; int lie = _wtoi(c.name); if (lie == 1) v[1] = 10; if (lie == 2) v[2] = 1001; if (lie == 3) v[1] = 5; if (lie == 4) v[0] = 0;
        for (int i = 0; i < 3; i++) msg(M_PROGRESS, &v[i], lie == 5 ? 3 : 4);
        msg(M_ENTRY, &e, sizeof e); msg(M_DATA, "a,b\n", 4); msg(M_END, NULL, 0); msg(M_DONE, &d, sizeof d); Sleep(50); return 0;
    }
    switch (atoi(c.pass)) {
    case 0: m.type = M_DATA; m.len = 0xFFFFFFF0; w(&m, sizeof m); w(b, sizeof b); break;                          /* a huge length */
    case 1: msg(M_DATA, b, 100); break;                                                                          /* data before any file */
    case 2: msg(M_END, NULL, 0); break;
    case 3: a.off = ~0ull; a.n = 100; msg(M_READ, &a, sizeof a); break;                                           /* outside the file */
    case 4: a.off = 0; a.n = 0x7FFFFFFF; msg(M_READ, &a, sizeof a); break;
    case 5: a.off = c.size - 1; a.n = 2; msg(M_READ, &a, sizeof a); break;
    case 6: msg(M_ENTRY, &e, sizeof e); msg(M_ENTRY, &e, sizeof e); break;                                        /* a file inside a file */
    case 7: msg(M_ENTRY, &e, 5); break;
    case 8: msg(M_ENTRY, &e, sizeof e); msg(M_DONE, &d, sizeof d); break;                                         /* done, but not finished */
    case 9: d.code = 4000; msg(M_DONE, &d, sizeof d); break;
    case 10: for (;;) { msg(M_ENTRY, &e, sizeof e); for (int i = 0; i < 3; i++) msg(M_DATA, b, sizeof b); msg(M_END, NULL, 0); } /* never stops */
    case 11: { Pic q = { 100000, 100000 }; msg(M_PICTURE, &q, sizeof q); break; }
    case 12: { u32 v = 5; msg(M_PROGRESS, &v, 4); break; }                                                       /* only for tables */
    }
    Sleep(50); return 0;
}
