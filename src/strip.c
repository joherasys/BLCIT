/* The progress strip: what is being done, how far it is, how long it may take, and a Stop button.
   It shows itself when a task takes longer than a moment. The parent makes room for it in its layout. */
#include "app.h"
#include "resource.h"
#include <commctrl.h>
#include <wchar.h>

#define WAIT_MS  400                                       /* quicker tasks never show it */
#define STILL_MS 2000                                      /* no movement for this long: stop claiming a percentage */
typedef struct {
    HWND text, info, bar, stop; StripAsk ask; int busy, on, moving; u64 began;
    Prog *p; LONG64 done, total, from; u64 since, moved;   /* the step being timed */
    wchar_t was[2][700];
} Strip;

static Strip *of(HWND h) { return (Strip *)GetWindowLongPtrW(h, GWLP_USERDATA); }
static void put(Strip *s, int i, const wchar_t *t) { if (!lstrcmpW(s->was[i], t)) return; lstrcpynW(s->was[i], t, 700); SetWindowTextW(i ? s->info : s->text, t); }
static void moving(Strip *s, int on) {                     /* the bar that only says "busy" */
    if (s->moving == on) return;
    s->moving = on; LONG st = GetWindowLongW(s->bar, GWL_STYLE); SetWindowLongW(s->bar, GWL_STYLE, on ? st | PBS_MARQUEE : st & ~PBS_MARQUEE); SendMessageW(s->bar, PBM_SETMARQUEE, on, 30);
}
static void time_text(u64 sec, wchar_t *o, int cap) {
    if (sec < 60) swprintf(o, cap, L"%llu s", sec); else if (sec < 3600) swprintf(o, cap, L"%llu min %llu s", sec / 60, sec % 60); else swprintf(o, cap, L"%llu h %llu min", sec / 3600, sec / 60 % 60);
}
static void tick(HWND h) {
    Strip *s = of(h); wchar_t t[700] = L"", n[200], e[60]; Prog *p = NULL; if (!s->busy) return;
    s->ask(t, 700, &p); if (!p) return;
    LONG64 done = p->done, total = p->total; u64 now = GetTickCount64();
    if (p != s->p || done < s->done || total != s->total) { s->p = p; s->total = total; s->from = done; s->since = s->moved = now; }      /* a new step has its own bar and its own estimate */
    if (done != s->done) { if (now - s->moved >= STILL_MS) { s->from = done; s->since = now; } s->moved = now; }      /* waiting does not count towards the estimate */
    s->done = done;
    int known = total > 1 && done < total - total / 100 && now - s->moved < STILL_MS;
    if (p->cancel) { lstrcpyW(t, L"Stopping..."); n[0] = 0; known = 0; if (IsWindowEnabled(s->stop)) { if (GetFocus() == s->stop) SetFocus(GetParent(h)); EnableWindow(s->stop, FALSE); } }
    else if (!known) { time_text((now - s->began) / 1000, e, 60); swprintf(n, 200, L"Working, %ls so far", e); }
    else {
        int l = swprintf(n, 200, L"%d%%", (int)((double)done * 100 / total)); u64 ms = now - s->since; LONG64 got = done - s->from;
        if (ms > 2000 && got > total / 50) { time_text((u64)((double)(total - done) * ms / got / 1000) + 1, e, 60); swprintf(n + l, 200 - l, L", about %ls left", e); }
    }
    put(s, 0, t); put(s, 1, n); moving(s, !known); if (known) SendMessageW(s->bar, PBM_SETPOS, (WPARAM)((double)done * 1000 / total), 0);
    if (!s->on && now - s->began >= WAIT_MS && !IsIconic(GetAncestor(h, GA_ROOT))) { s->on = 1; SendMessageW(GetParent(h), WM_SIZE, 0, 0); }
}
static void place(HWND h) {
    Strip *s = of(h); RECT r; GetClientRect(h, &r); int g = dpi(8), bw = dpi(70), x = r.right - g - bw, iw = dpi(230);
    MoveWindow(s->stop, x, dpi(10), bw, dpi(28), TRUE); x -= g;
    MoveWindow(s->info, x - iw, dpi(6), iw, dpi(18), TRUE); MoveWindow(s->text, g, dpi(6), x - iw - 2 * g, dpi(18), TRUE); MoveWindow(s->bar, g, dpi(28), x - g, dpi(12), TRUE);
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCCREATE: SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)l)->lpCreateParams); break;
    case WM_CREATE: { Strip *s = of(h); DWORD c = WS_CHILD | WS_VISIBLE;
        s->text = CreateWindowExW(0, L"STATIC", L"", c | SS_NOPREFIX | SS_ENDELLIPSIS, 0, 0, 0, 0, h, NULL, hin, NULL); s->info = CreateWindowExW(0, L"STATIC", L"", c | SS_NOPREFIX | SS_RIGHT, 0, 0, 0, 0, h, NULL, hin, NULL);
        s->bar = CreateWindowExW(0, PROGRESS_CLASSW, L"", c, 0, 0, 0, 0, h, NULL, hin, NULL); SendMessageW(s->bar, PBM_SETRANGE32, 0, 1000);
        s->stop = CreateWindowExW(0, L"BUTTON", L"Stop", c | WS_TABSTOP, 0, 0, 0, 0, h, (HMENU)IDM_CANCEL, hin, NULL); return 0; }
    case WM_SIZE: place(h); return 0;
    case WM_SETFONT: { Strip *s = of(h); HWND a[] = { s->text, s->info, s->stop }; for (int i = 0; i < 3; i++) SendMessageW(a[i], m, w, l); return 0; }
    case WM_TIMER: tick(h); return 0;
    case WM_COMMAND: if (LOWORD(w) == IDM_CANCEL) SendMessageW(GetParent(h), WM_COMMAND, IDM_CANCEL, 0); return 0;
    case WM_NCDESTROY: { Strip *s = of(h); SetWindowLongPtrW(h, GWLP_USERDATA, 0); free(s); return 0; }
    }
    return DefWindowProcW(h, m, w, l);
}
HWND strip_create(HWND parent, StripAsk ask) {
    WNDCLASSEXW wc = { .cbSize = sizeof wc, .lpfnWndProc = proc, .hInstance = hin, .hCursor = LoadCursor(NULL, IDC_ARROW), .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1), .lpszClassName = L"BLCIT progress" };
    RegisterClassExW(&wc); Strip *s = calloc(1, sizeof *s); if (!s) return NULL; s->ask = ask;
    return CreateWindowExW(WS_EX_CONTROLPARENT, L"BLCIT progress", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, NULL, hin, s);
}
void strip_begin(HWND h) {
    Strip *s = h ? of(h) : NULL; if (!s) return;
    s->busy = 1; s->began = GetTickCount64(); s->p = NULL; s->done = s->total = 0; EnableWindow(s->stop, TRUE); moving(s, 0); SendMessageW(s->bar, PBM_SETPOS, 0, 0); SetTimer(h, 1, 100, NULL);
}
void strip_end(HWND h) {
    Strip *s = h ? of(h) : NULL; if (!s) return; KillTimer(h, 1); s->busy = 0; moving(s, 0); put(s, 0, L""); put(s, 1, L""); SecureZeroMemory(s->was, sizeof s->was);      /* file names must not stay behind */
    if (IsChild(h, GetFocus())) SetFocus(GetParent(h));
    if (s->on) { s->on = 0; SendMessageW(GetParent(h), WM_SIZE, 0, 0); }
}
/* Puts it at the bottom of an area, just above y, and returns the height it takes there. */
int strip_place(HWND h, int show, int width, int y) {
    Strip *s = h ? of(h) : NULL; if (!s) return 0;
    show = show && s->on; int k = show ? dpi(48) : 0; if (show) MoveWindow(h, 0, y - k, width, k, TRUE);
    ShowWindow(h, show ? SW_SHOWNA : SW_HIDE); return k;
}
