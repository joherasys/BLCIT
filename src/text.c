/* The text editor. Text is decrypted into memory and saved straight back into the vault. */
#include "app.h"
#include "resource.h"
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HWND hw, ed, hfind, hbtn[4], hstat;
static HFONT mono;
static u8 id[16]; static int open_, ro, wrap = 1, enc, unix_;            /* unix_: lines end in \n alone */
enum { E_UTF8, E_BOM, E_LE, E_BE, E_ANSI };
static const wchar_t *ename[] = { L"UTF-8", L"UTF-8", L"UTF-16", L"UTF-16", L"Windows text" };

static void status(const wchar_t *s) {
    wchar_t t[120]; swprintf(t, 120, L"%ls%ls", ename[enc], ro ? L", view only" : L"");
    SendMessageW(hstat, SB_SETTEXTW, 0, (LPARAM)s); SendMessageW(hstat, SB_SETTEXTW, 1, (LPARAM)(open_ ? t : L""));
}
static void layout(void) {
    RECT r, s; GetClientRect(hw, &r); int g = dpi(8), h = dpi(26), x = g;
    MoveWindow(hbtn[0], x, g, dpi(82), h, TRUE); x += dpi(94);
    MoveWindow(hfind, x, g + dpi(1), dpi(240), dpi(24), TRUE); x += dpi(246);
    for (int i = 1; i < 4; i++) { MoveWindow(hbtn[i], x, g, dpi(i == 3 ? 100 : 82), h, TRUE); x += dpi(88); }
    SendMessageW(hstat, WM_SIZE, 0, 0); GetWindowRect(hstat, &s);
    int parts[2] = { r.right - dpi(180), -1 }; SendMessageW(hstat, SB_SETPARTS, 2, (LPARAM)parts);
    int top = g + h + g; MoveWindow(ed, 0, top, r.right, r.bottom - top - (s.bottom - s.top), TRUE);
}
void text_font(void) {
    HFONT old = mono; mono = CreateFontW(-dpi(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Consolas");
    HWND a[] = { hfind, hbtn[0], hbtn[1], hbtn[2], hbtn[3], hstat }; for (int i = 0; i < 6; i++) SendMessageW(a[i], WM_SETFONT, (WPARAM)font, TRUE);
    int d = text_dirty(); SendMessageW(ed, WM_SETFONT, (WPARAM)mono, TRUE); SendMessageW(ed, EM_SETMODIFY, d, 0);
    if (old) DeleteObject(old);
}
static void set_wrap(void) { SendMessageW(ed, EM_SETTARGETDEVICE, 0, wrap ? 0 : 1); SendMessageW(hbtn[3], BM_SETCHECK, wrap ? BST_CHECKED : BST_UNCHECKED, 0); }
static void set_text(const wchar_t *w) {
    SETTEXTEX s = { ST_DEFAULT, 1200 }; SendMessageW(ed, EM_SETTEXTEX, (WPARAM)&s, (LPARAM)w);
    SendMessageW(ed, EM_EMPTYUNDOBUFFER, 0, 0); SendMessageW(ed, EM_SETMODIFY, FALSE, 0);
}
static void copy_sel(int cut) {
    CHARRANGE c; SendMessageW(ed, EM_EXGETSEL, 0, (LPARAM)&c); if (c.cpMax <= c.cpMin && c.cpMax != -1) return;
    GETTEXTLENGTHEX g = { GTL_NUMCHARS | GTL_PRECISE, 1200 }; size_t cap = (size_t)SendMessageW(ed, EM_GETTEXTLENGTHEX, (WPARAM)&g, 0) + 2; wchar_t *w = calloc(cap, 2), *o; if (!w) return;
    LRESULT n = SendMessageW(ed, EM_GETSELTEXT, 0, (LPARAM)w);
    if ((o = malloc((size_t)(n * 2 + 2) * 2))) {
        size_t k = 0; for (LRESULT i = 0; i < n; i++) { o[k++] = w[i]; if (w[i] == '\r' && w[i + 1] != '\n') o[k++] = '\n'; }
        app_clip(o, k); SecureZeroMemory(o, k * 2); free(o); if (cut && !ro) SendMessageW(ed, EM_REPLACESEL, TRUE, (LPARAM)L"");
    }
    SecureZeroMemory(w, cap * 2); free(w);
}
static LRESULT CALLBACK edit_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR i, DWORD_PTR d) {
    (void)i; (void)d; int ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (m == WM_KEYDOWN && ((ctrl && (w == 'C' || w == 'X' || w == VK_INSERT)) || (shift && w == VK_DELETE))) { copy_sel(w == 'X' || w == VK_DELETE); return 0; }
    if (m == WM_COPY || m == WM_CUT) { copy_sel(m == WM_CUT); return 0; }
    if (m == WM_CONTEXTMENU) {
        POINT p = { (short)LOWORD(l), (short)HIWORD(l) }; if (p.x == -1 && p.y == -1) { RECT r; GetWindowRect(h, &r); p.x = r.left + dpi(30); p.y = r.top + dpi(30); }
        HMENU k = LoadMenuW(hin, MAKEINTRESOURCEW(4)); HMENU s = GetSubMenu(k, 0); if (ro) { EnableMenuItem(s, IDM_CUT, MF_GRAYED); EnableMenuItem(s, IDM_PASTE, MF_GRAYED); EnableMenuItem(s, IDM_UNDO, MF_GRAYED); }
        TrackPopupMenu(s, TPM_RIGHTBUTTON, p.x, p.y, 0, hw, NULL); DestroyMenu(k); return 0;
    }
    return DefSubclassProc(h, m, w, l);
}
static void find(int dir) {
    wchar_t t[302]; int again = 0; GetWindowTextW(hfind, t, 300); if (!t[0]) { SetFocus(hfind); return; }
    CHARRANGE c; SendMessageW(ed, EM_EXGETSEL, 0, (LPARAM)&c);
    for (int pass = 0; pass < 2; pass++) {
        FINDTEXTEXW f = { { dir > 0 ? c.cpMax : c.cpMin, dir > 0 ? -1 : 0 }, t, { 0, 0 } };
        if (SendMessageW(ed, EM_FINDTEXTEXW, dir > 0 ? FR_DOWN : 0, (LPARAM)&f) >= 0) {
            SendMessageW(ed, EM_EXSETSEL, 0, (LPARAM)&f.chrgText); SendMessageW(ed, EM_HIDESELECTION, FALSE, 0); SendMessageW(ed, EM_SCROLLCARET, 0, 0);
            status(again ? (dir > 0 ? L"Continued from the top" : L"Continued from the bottom") : L""); return;
        }
        again = 1; c.cpMin = c.cpMax = dir > 0 ? 0 : 0x7FFFFFFF;
    }
    status(L"No matches found.");
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_SIZE: if (hw) layout(); return 0;
    case WM_SETFOCUS: SetFocus(ed); return 0;
    case WM_COMMAND: if (!l || HIWORD(w) == BN_CLICKED) text_command(LOWORD(w)); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
HWND text_create(HWND parent) {
    static const struct { const wchar_t *t; int id; } b[4] = { { L"Save", IDM_SAVE }, { L"Find next", IDM_NEXT }, { L"Find back", IDM_PREV }, { L"Wrap lines", IDM_WRAP } }; DWORD ch = WS_CHILD | WS_VISIBLE | WS_TABSTOP;
    LoadLibraryExW(L"msftedit.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    WNDCLASSEXW wc = { .cbSize = sizeof wc, .lpfnWndProc = proc, .hInstance = hin, .hCursor = LoadCursor(NULL, IDC_ARROW), .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1), .lpszClassName = L"BLCIT text" };
    RegisterClassExW(&wc);
    HWND h = CreateWindowExW(WS_EX_CONTROLPARENT, L"BLCIT text", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, NULL, hin, NULL);
    for (int i = 0; i < 4; i++) hbtn[i] = CreateWindowExW(0, L"BUTTON", b[i].t, ch | (i == 3 ? BS_AUTOCHECKBOX : 0), 0, 0, 0, 0, h, (HMENU)(INT_PTR)b[i].id, hin, NULL);
    hfind = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", ch | ES_AUTOHSCROLL, 0, 0, 0, 0, h, (HMENU)IDC_FIND, hin, NULL);
    SendMessageW(hfind, EM_SETCUEBANNER, TRUE, (LPARAM)L"Find text (Ctrl+F)"); SendMessageW(hfind, EM_SETLIMITTEXT, 299, 0);
    ed = CreateWindowExW(0, MSFTEDIT_CLASS, L"", ch | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_WANTRETURN | ES_NOHIDESEL, 0, 0, 0, 0, h, (HMENU)IDC_TEXT, hin, NULL);
    SendMessageW(ed, EM_SETTEXTMODE, TM_PLAINTEXT | TM_MULTILEVELUNDO, 0); SendMessageW(ed, EM_EXLIMITTEXT, 0, 256 << 20); SendMessageW(ed, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(dpi(8), dpi(8)));
    SetWindowSubclass(ed, edit_proc, 1, 0);
    hstat = CreateWindowExW(0, STATUSCLASSNAMEW, L"", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, h, NULL, hin, NULL);
    { int parts[2] = { 100, -1 }; SendMessageW(hstat, SB_SETPARTS, 2, (LPARAM)parts); }
    hw = h; text_font(); set_wrap(); return h;
}
int text_open(File *f, const u8 fid[16], int readonly) {
    size_t n = (size_t)file_size(f), at = 0; if (n > TEXT_MAX) return 0;
    char *b = malloc(n + 2); wchar_t *w = NULL; int k = 0, ok; Io *io = io_open(f); ok = b && io && (!n || io_read(io, 0, b, n)); io_close(io);
    if (!ok) { free(b); return 0; }
    b[n] = b[n + 1] = 0; const u8 *u = (u8 *)b; enc = E_UTF8;
    if (n >= 3 && !memcmp(b, "\xEF\xBB\xBF", 3)) { enc = E_BOM; at = 3; } else if (n >= 2 && u[0] == 0xFF && u[1] == 0xFE) enc = E_LE; else if (n >= 2 && u[0] == 0xFE && u[1] == 0xFF) enc = E_BE;
    if (enc == E_LE || enc == E_BE) {
        k = (int)(n / 2) - 1; if ((w = calloc((size_t)k + 1, 2))) for (int i = 0; i < k; i++) { const u8 *q = u + 2 + i * 2; w[i] = enc == E_LE ? q[0] | q[1] << 8 : q[0] << 8 | q[1]; }
    } else {
        int len = (int)(n - at); UINT cp = CP_UTF8;
        if (len && !(k = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, b + at, len, NULL, 0))) { cp = CP_ACP; enc = E_ANSI; k = MultiByteToWideChar(cp, 0, b, len, NULL, 0); }
        if ((w = calloc((size_t)k + 1, 2)) && len) MultiByteToWideChar(cp, 0, b + at, len, w, k);
    }
    SecureZeroMemory(b, n); free(b); if (!w) return 0;
    int crlf = 0, lf = 0, nul = 0; for (int i = 0; i < k; i++) { if (!w[i]) nul = 1; if (w[i] == '\n') { if (i && w[i - 1] == '\r') crlf++; else lf++; } }
    if (nul) { SecureZeroMemory(w, (size_t)k * 2); free(w); return 0; }     /* binary */
    unix_ = lf > crlf; ro = readonly; memcpy(id, fid, 16); open_ = 1;
    set_text(w); SecureZeroMemory(w, (size_t)k * 2); free(w);
    SendMessageW(ed, EM_SETREADONLY, ro, 0); EnableWindow(hbtn[0], !ro); SendMessageW(ed, EM_SETSEL, 0, 0); status(ro ? L"" : L"Ctrl+S saves into the vault"); return 1;
}
int text_dirty(void) { return open_ && !ro && SendMessageW(ed, EM_GETMODIFY, 0, 0); }
static int save(int quiet) {
    GETTEXTLENGTHEX g = { GTL_NUMCHARS | GTL_PRECISE | GTL_USECRLF, 1200 }; LRESULT cap = SendMessageW(ed, EM_GETTEXTLENGTHEX, (WPARAM)&g, 0); wchar_t *w = calloc((size_t)cap + 2, 2); int ok = 0; if (!open_ || ro || !w) { free(w); return 0; }
    GETTEXTEX t = { (DWORD)(cap + 1) * 2, GT_USECRLF, 1200, NULL, NULL }; int n = (int)SendMessageW(ed, EM_GETTEXTEX, (WPARAM)&t, (LPARAM)w), e = enc;
    if (unix_) { int k = 0; for (int i = 0; i < n; i++) if (w[i] != '\r' || w[i + 1] != '\n') w[k++] = w[i]; n = k; }
    Wr *o = wr_new(vlt); char *b = NULL; int bn = 0;
    if (e == E_ANSI) { BOOL lost = FALSE; WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w, n, NULL, 0, NULL, &lost); if (lost) e = E_UTF8; }     /* new letters need UTF-8 */
    if (e == E_LE || e == E_BE) { bn = n * 2 + 2; if ((b = malloc(bn))) { u8 *q = (u8 *)b; for (int i = -1; i < n; i++) { wchar_t c = i < 0 ? 0xFEFF : w[i]; *q++ = (u8)(e == E_LE ? c : c >> 8); *q++ = (u8)(e == E_LE ? c >> 8 : c); } } }
    else {
        UINT cp = e == E_ANSI ? CP_ACP : CP_UTF8; int at = e == E_BOM ? 3 : 0; bn = at + (n ? WideCharToMultiByte(cp, 0, w, n, NULL, 0, NULL, NULL) : 0);
        if ((b = malloc(bn + 1))) { memcpy(b, "\xEF\xBB\xBF", at); if (n) WideCharToMultiByte(cp, 0, w, n, b + at, bn - at, NULL, NULL); }
    }
    if (o && b && wr_add(o, b, bn)) ok = wr_done(o, L"Text.txt", 0, id, 1, id); else wr_drop(o);
    if (b) SecureZeroMemory(b, bn);
    SecureZeroMemory(w, (size_t)cap * 2); free(b); free(w);
    if (ok) { enc = e; SendMessageW(ed, EM_SETMODIFY, FALSE, 0); status(L"Saved, encrypted, in the vault"); app_changed(); }
    else { status(L"Not saved"); if (!quiet) MessageBoxW(hmain, L"The text could not be saved. The disk may be full.\n\nIt is still here in the window.", L"BLCIT", MB_OK | MB_ICONWARNING); }
    return ok;
}
int text_save(void) { return save(0); }
void text_close(void) { set_text(L""); SetWindowTextW(hfind, L""); open_ = 0; SecureZeroMemory(id, 16); status(L""); }
/* Text that could not be saved when the vault locked. Only the same vault can open it again. */
typedef struct Kept { struct Kept *next; u8 *b; size_t n; } Kept; static Kept *kept;
typedef struct { u8 id[16]; int enc, unix_; wchar_t name[600]; } KeptHead;                 /* then the text */
void text_lock(void) {
    wchar_t name[600]; GetWindowTextW(hmain, name, 600); wchar_t *z = wcsstr(name, L" - BLCIT"); if (z) *z = 0;
    if (text_dirty() && !save(1)) {
        GETTEXTLENGTHEX g = { GTL_NUMCHARS | GTL_PRECISE | GTL_USECRLF, 1200 }; size_t cap = (size_t)SendMessageW(ed, EM_GETTEXTLENGTHEX, (WPARAM)&g, 0) + 1, n = sizeof(KeptHead) + cap * 2; u8 *b = calloc(n, 1); Kept *k = calloc(1, sizeof *k);
        if (b && k) {
            KeptHead *h = (KeptHead *)b; memcpy(h->id, id, 16); h->enc = enc; h->unix_ = unix_; lstrcpynW(h->name, name, 600);
            GETTEXTEX t = { (DWORD)cap * 2, GT_USECRLF, 1200, NULL, NULL }; SendMessageW(ed, EM_GETTEXTEX, (WPARAM)&t, (LPARAM)(b + sizeof *h));
            if ((k->b = vault_seal(vlt, b, n, &k->n))) { k->next = kept; kept = k; k = NULL; }
        }
        if (b) SecureZeroMemory(b, n);
        free(b); free(k);
    }
    text_close();
}
int text_kept(void) { return kept != NULL; }
int text_restore(wchar_t *name, int cap) {
    for (Kept **p = &kept; *p; p = &(*p)->next) {
        Kept *k = *p; size_t n; u8 *b = vault_unseal(vlt, k->b, k->n, &n); if (!b) continue;
        KeptHead *h = (KeptHead *)b; memcpy(id, h->id, 16); enc = h->enc; unix_ = h->unix_; ro = 0; open_ = 1; lstrcpynW(name, h->name, cap);
        set_text((wchar_t *)(b + sizeof *h)); SendMessageW(ed, EM_SETREADONLY, 0, 0); EnableWindow(hbtn[0], TRUE); SendMessageW(ed, EM_SETMODIFY, TRUE, 0); status(L"Not saved yet");
        *p = k->next; free(k->b); free(k); SecureZeroMemory(b, n); free(b); return 1;
    }
    return 0;
}
void text_command(int c) {
    HWND fo = GetFocus();
    switch (c) {
    case IDM_SAVE: if (open_ && !ro) text_save(); break;
    case IDM_FIND: SetFocus(hfind); SendMessageW(hfind, EM_SETSEL, 0, -1); break;
    case IDM_NEXT: find(1); break;
    case IDM_PREV: find(-1); break;
    case IDM_WRAP: wrap = !wrap; set_wrap(); break;
    case IDM_COPY: if (fo == hfind) SendMessageW(hfind, WM_COPY, 0, 0); else copy_sel(0); break;
    case IDM_CUT: copy_sel(1); break;
    case IDM_PASTE: if (!ro) SendMessageW(ed, EM_PASTESPECIAL, CF_UNICODETEXT, 0); break;
    case IDM_UNDO: SendMessageW(ed, EM_UNDO, 0, 0); break;
    case IDM_SELALL: SendMessageW(ed, EM_SETSEL, 0, -1); break;
    }
}
int text_key(MSG *q) {
    if (q->message != WM_KEYDOWN) return 0;
    if (q->hwnd == hfind && q->wParam == VK_RETURN) { find(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 1; }
    if (q->hwnd == ed && (q->wParam == VK_TAB || q->wParam == VK_RETURN) && GetKeyState(VK_CONTROL) >= 0) { TranslateMessage(q); DispatchMessageW(q); return 1; }     /* typed, not used to move around */
    return 0;
}
