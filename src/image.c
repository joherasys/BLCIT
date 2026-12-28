/* The picture viewer. The pictures themselves are decoded in the Black Box (kid.c). */
#include "app.h"
#include "resource.h"
#include <windowsx.h>
#include <string.h>
#include <stdlib.h>

static HWND hw; static HBITMAP bmp; static HDC mem; static int iw, ih, fit = 1; static double zoom = 1, ox, oy; static POINT grab; static int held; static void *bits;

static double fit_zoom(void) { RECT r; GetClientRect(hw, &r); double a = (double)r.right / iw, b = (double)r.bottom / ih, z = a < b ? a : b; return z > 1 ? 1 : z > 0 ? z : 1; }
static void clamp(void) {
    RECT r; GetClientRect(hw, &r); double w = iw * zoom, h = ih * zoom;
    ox = w <= r.right ? (r.right - w) / 2 : ox > 0 ? 0 : ox < r.right - w ? r.right - w : ox;
    oy = h <= r.bottom ? (r.bottom - h) / 2 : oy > 0 ? 0 : oy < r.bottom - h ? r.bottom - h : oy;
}
static void refit(void) { if (!bmp) return; if (fit) zoom = fit_zoom(); clamp(); InvalidateRect(hw, NULL, FALSE); }
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_SIZE: refit(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT p; HDC d = BeginPaint(h, &p); RECT r; GetClientRect(h, &r); HBRUSH b = CreateSolidBrush(RGB(32, 34, 38));
        if (bmp) {
            int x = (int)ox, y = (int)oy, w2 = (int)(iw * zoom + 0.5), h2 = (int)(ih * zoom + 0.5);
            SetStretchBltMode(d, zoom < 1 ? HALFTONE : COLORONCOLOR); SetBrushOrgEx(d, 0, 0, NULL); StretchBlt(d, x, y, w2, h2, mem, 0, 0, iw, ih, SRCCOPY);
            ExcludeClipRect(d, x, y, x + w2, y + h2);
        }
        FillRect(d, &r, b); DeleteObject(b); EndPaint(h, &p); return 0; }
    case WM_MOUSEWHEEL: {
        if (!bmp) return 0;
        POINT q = { GET_X_LPARAM(l), GET_Y_LPARAM(l) }; ScreenToClient(h, &q); double old = zoom, low = fit_zoom() < 0.1 ? fit_zoom() : 0.1; zoom *= GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1.25 : 0.8;
        if (zoom > 16) zoom = 16;
        if (zoom < low) zoom = low;
        ox = q.x - (q.x - ox) * zoom / old; oy = q.y - (q.y - oy) * zoom / old; fit = 0; clamp(); InvalidateRect(h, NULL, FALSE); return 0; }
    case WM_LBUTTONDOWN: SetFocus(h); SetCapture(h); held = 1; grab.x = GET_X_LPARAM(l); grab.y = GET_Y_LPARAM(l); return 0;
    case WM_MOUSEMOVE: if (held) { ox += GET_X_LPARAM(l) - grab.x; oy += GET_Y_LPARAM(l) - grab.y; grab.x = GET_X_LPARAM(l); grab.y = GET_Y_LPARAM(l); clamp(); InvalidateRect(h, NULL, FALSE); } return 0;
    case WM_LBUTTONUP: held = 0; ReleaseCapture(); return 0;
    case WM_CAPTURECHANGED: held = 0; return 0;
    case WM_LBUTTONDBLCLK: img_command(IDM_FIT); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
HWND img_create(HWND parent) {
    WNDCLASSEXW wc = { .cbSize = sizeof wc, .style = CS_DBLCLKS, .lpfnWndProc = proc, .hInstance = hin, .hCursor = LoadCursor(NULL, IDC_ARROW), .lpszClassName = L"BLCIT picture" }; RegisterClassExW(&wc);
    return hw = CreateWindowExW(0, L"BLCIT picture", L"", WS_CHILD, 0, 0, 0, 0, parent, NULL, hin, NULL);
}
void img_command(int c) { if (c == IDM_FIT && bmp) { fit = !fit; if (!fit) zoom = 1; refit(); } }
void img_close(void) {
    if (bits) SecureZeroMemory(bits, (size_t)iw * ih * 4);
    if (mem) DeleteDC(mem);
    if (bmp) DeleteObject(bmp);
    mem = NULL; bmp = NULL; bits = NULL; iw = ih = 0; fit = 1; InvalidateRect(hw, NULL, FALSE);
}
int img_show(BoxPic *p) {                                                 /* the Black Box's helper has already decoded it */
    img_close(); if (!p->px) return 0;
    BITMAPINFO bi = { .bmiHeader = { sizeof bi.bmiHeader, (LONG)p->w, -(LONG)p->h, 1, 32, BI_RGB, 0, 0, 0, 0, 0 } }; HDC sc = GetDC(NULL);
    bmp = CreateDIBSection(sc, &bi, DIB_RGB_COLORS, &bits, NULL, 0); mem = CreateCompatibleDC(sc); ReleaseDC(NULL, sc); if (!bmp || !mem) { img_close(); return 0; }
    iw = (int)p->w; ih = (int)p->h; size_t z = (size_t)iw * ih; memcpy(bits, p->px, z * 4); SelectObject(mem, bmp);
    u8 *q = bits; for (size_t i = 0; i < z; i++, q += 4) if (q[3] != 255) { int a = 255 - q[3]; for (int c = 0; c < 3; c++) q[c] = (u8)(q[c] + a > 255 ? 255 : q[c] + a); }        /* see-through parts become white */
    fit = 1; refit(); return 1;
}
