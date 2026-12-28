/* The picture viewer: Windows decodes the picture from memory. */
#define COBJMACROS
#include "app.h"
#include "resource.h"
#include <windowsx.h>
#include <initguid.h>
#include <wincodec.h>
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
int img_open(File *f) {
    u64 n = file_size(f); u8 *b; Io *io; int ok = 0; UINT w = 0, h = 0; WICBitmapTransformOptions turn = WICBitmapTransformRotate0;
    IWICImagingFactory *k = NULL; IWICStream *s = NULL; IWICBitmapDecoder *d = NULL; IWICBitmapFrameDecode *fr = NULL; IWICMetadataQueryReader *q = NULL; IWICFormatConverter *c = NULL; IWICBitmapFlipRotator *t = NULL; IWICBitmapSource *src;
    img_close(); if (!n || n > (512u << 20) || !(b = malloc((size_t)n))) return 0;
    io = io_open(f); ok = io && io_read(io, 0, b, (size_t)n); io_close(io);
    ok = ok && SUCCEEDED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&k))
        && SUCCEEDED(IWICImagingFactory_CreateStream(k, &s)) && SUCCEEDED(IWICStream_InitializeFromMemory(s, b, (DWORD)n))
        && SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(k, (IStream *)s, NULL, WICDecodeMetadataCacheOnDemand, &d)) && SUCCEEDED(IWICBitmapDecoder_GetFrame(d, 0, &fr));
    if (ok && SUCCEEDED(IWICBitmapFrameDecode_GetMetadataQueryReader(fr, &q))) {                /* phones store photos sideways with a note */
        PROPVARIANT v; PropVariantInit(&v);
        if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(q, L"/app1/ifd/{ushort=274}", &v)) && v.vt == VT_UI2 && v.uiVal >= 1 && v.uiVal <= 8) {
            static const int o[9] = { 0, 0, WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate180, WICBitmapTransformFlipVertical, WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate90, WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate270 }; turn = o[v.uiVal];
        }
        PropVariantClear(&v);
    }
    ok = ok && SUCCEEDED(IWICImagingFactory_CreateFormatConverter(k, &c)) && SUCCEEDED(IWICFormatConverter_Initialize(c, (IWICBitmapSource *)fr, &GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom));
    src = (IWICBitmapSource *)c;
    if (ok && turn) {                                                    /* turning needs the pixels in memory first, or it is very slow */
        IWICBitmap *m = NULL; if (SUCCEEDED(IWICImagingFactory_CreateBitmapFromSource(k, src, WICBitmapCacheOnLoad, &m))) { if (SUCCEEDED(IWICImagingFactory_CreateBitmapFlipRotator(k, &t)) && SUCCEEDED(IWICBitmapFlipRotator_Initialize(t, (IWICBitmapSource *)m, turn))) src = (IWICBitmapSource *)t; IWICBitmap_Release(m); }
    }
    ok = ok && SUCCEEDED(IWICBitmapSource_GetSize(src, &w, &h)) && w && h && (u64)w * h <= 250000000ull;
    if (ok) {
        BITMAPINFO bi = { .bmiHeader = { sizeof bi.bmiHeader, (LONG)w, -(LONG)h, 1, 32, BI_RGB, 0, 0, 0, 0, 0 } }; HDC sc = GetDC(NULL);
        bmp = CreateDIBSection(sc, &bi, DIB_RGB_COLORS, &bits, NULL, 0); mem = CreateCompatibleDC(sc); ReleaseDC(NULL, sc); iw = (int)w; ih = (int)h;
        ok = bmp && mem; for (UINT y = 0; ok && y < h; y += 256) { WICRect r = { 0, (INT)y, (INT)w, (INT)(h - y < 256 ? h - y : 256) }; ok = SUCCEEDED(IWICBitmapSource_CopyPixels(src, &r, w * 4, w * 4 * r.Height, (BYTE *)bits + (size_t)y * w * 4)); }
        if (ok) { SelectObject(mem, bmp); u8 *p = bits; for (size_t i = 0, z = (size_t)w * h; i < z; i++, p += 4) if (p[3] != 255) { int a = 255 - p[3]; p[0] += a; p[1] += a; p[2] += a; } }        /* see-through parts become white */
        else img_close();
    }
#define REL(x, T) if (x) T##_Release(x)
    REL(t, IWICBitmapFlipRotator); REL(c, IWICFormatConverter); REL(q, IWICMetadataQueryReader); REL(fr, IWICBitmapFrameDecode); REL(d, IWICBitmapDecoder); REL(s, IWICStream); REL(k, IWICImagingFactory);
    SecureZeroMemory(b, (size_t)n); free(b); fit = 1; refit(); return ok;
}
