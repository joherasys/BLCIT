/* BLCIT: the window, the lock screen, the file list and everything that moves files in and out. */
#define COBJMACROS
#include "app.h"
#include "crypto.h"
#include "qr.h"
#include "zip.h"
#include "resource.h"
#include <commctrl.h>
#include <commdlg.h>
#include <cderr.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <wtsapi32.h>
#include <werapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x11
#endif
#define WM_VDONE   (WM_APP + 1)
#define WM_LIST    (WM_APP + 2)
#define WM_BKDONE  (WM_APP + 3)
#define IDLE_MS    (5 * 60 * 1000)
#define P 1100

HINSTANCE hin; HWND hmain; HFONT font; Vault *vlt;
static HFONT big, title; static HWND hgrid, htext, himg;
enum { S_WELCOME, S_LOCKED, S_FILES, S_GRID, S_TEXT, S_IMG }; static int state = -1;
static wchar_t setPath[P], vaultDir[P], backupDir[P], openName[600];
static int wantLock; static u64 lastInput; static POINT lastMouse; static int idleMs = IDLE_MS;

int dpi(int v) { return MulDiv(v, hmain ? GetDpiForWindow(hmain) : GetDpiForSystem(), 96); }

/* ---------- settings: only where things are, never anything secret ---------- */
static void set_get(const wchar_t *k, wchar_t *o) { GetPrivateProfileStringW(L"BLCIT", k, L"", o, P, setPath); }
static void set_put(const wchar_t *k, const wchar_t *v) { WritePrivateProfileStringW(L"BLCIT", k, v, setPath); }
static void settings_init(void) {
    wchar_t d[P] = L""; int ac; wchar_t **av = CommandLineToArgvW(GetCommandLineW(), &ac);
    for (int i = 1; av && i + 1 < ac; i++) { if (!lstrcmpiW(av[i], L"/data")) GetFullPathNameW(av[i + 1], 900, d, NULL); }
    LocalFree(av);
    if (!d[0]) { SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, d); lstrcatW(d, L"\\BLCIT"); }
    CreateDirectoryW(d, NULL); swprintf(setPath, P, L"%ls\\settings.ini", d);
    if (GetFileAttributesW(setPath) == INVALID_FILE_ATTRIBUTES) {                                /* the byte mark makes Windows keep every language */
        HANDLE h = CreateFileW(setPath, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL); DWORD w; if (h != INVALID_HANDLE_VALUE) { WriteFile(h, L"\xFEFF[BLCIT]\r\n", 20, &w, NULL); CloseHandle(h); }
    }
    set_get(L"vault", vaultDir); set_get(L"backup", backupDir);
    wchar_t t[P]; set_get(L"idle_seconds", t); int s = _wtoi(t); if (s >= 10 && s < 300) idleMs = s * 1000;     /* can only be made stricter */
}

/* ---------- messages ---------- */
static void warn(HWND h, const wchar_t *s) { MessageBoxW(h ? h : hmain, s, L"BLCIT", MB_OK | MB_ICONWARNING); }
/* Returns the number of the chosen button (0, 1, ...), or -1. */
static int choose(const wchar_t *head, const wchar_t *text, const wchar_t *const *b, int n, PCWSTR icon) {
    TASKDIALOG_BUTTON t[4]; for (int i = 0; i < n; i++) { t[i].nButtonID = 100 + i; t[i].pszButtonText = b[i]; }
    TASKDIALOGCONFIG c = { .cbSize = sizeof c, .hwndParent = hmain, .dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW, .dwCommonButtons = TDCBF_CANCEL_BUTTON,
        .pszWindowTitle = L"BLCIT", .pszMainInstruction = head, .pszContent = text, .cButtons = (UINT)n, .pButtons = t, .nDefaultButton = 100 }; c.pszMainIcon = icon;
    int r = 0; if (FAILED(TaskDialogIndirect(&c, &r, NULL, NULL))) return -1;
    return r >= 100 && r < 100 + n ? r - 100 : -1;
}
static const wchar_t *commas(u64 v) {
    static wchar_t b[4][32]; static int k; wchar_t *p = b[k = (k + 1) & 3] + 31; int i = 0; *p = 0;
    do { if (i && i % 3 == 0) *--p = ','; *--p = L'0' + v % 10; v /= 10; i++; } while (v); return p;
}
static const wchar_t *size_text(u64 v) { static wchar_t b[4][40]; static int k; k = (k + 1) & 3; StrFormatByteSizeW((LONGLONG)v, b[k], 40); return b[k]; }
static const wchar_t *files_text(u64 n) { static wchar_t b[2][50]; static int k; k ^= 1; swprintf(b[k], 50, L"%ls file%ls", commas(n), n == 1 ? L"" : L"s"); return b[k]; }

/* ---------- clipboard ---------- */
static DWORD clipSeq;
void app_clip(const wchar_t *s, size_t n) {
    static const wchar_t *keep[] = { L"ExcludeClipboardContentFromMonitorProcessing", L"CanIncludeInClipboardHistory", L"CanUploadToCloudClipboard" };
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (n + 1) * 2); if (!g) return;
    wchar_t *p = GlobalLock(g); memcpy(p, s, n * 2); p[n] = 0; GlobalUnlock(g);
    if (!OpenClipboard(hmain)) { GlobalFree(g); return; }
    EmptyClipboard(); if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    for (int i = 0; i < 3; i++) { HGLOBAL z = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 4); if (z && !SetClipboardData(RegisterClipboardFormatW(keep[i]), z)) GlobalFree(z); }
    CloseClipboard(); clipSeq = GetClipboardSequenceNumber();
}
static void clip_clear(void) { if (clipSeq && clipSeq == GetClipboardSequenceNumber() && OpenClipboard(hmain)) { EmptyClipboard(); CloseClipboard(); } clipSeq = 0; }

/* ---------- small dialogs ---------- */
static int get_secret(HWND d, int id, char *o, int cap) {                /* password as UTF-8; the box's own copy is overwritten */
    wchar_t w[300]; int n = GetDlgItemTextW(d, id, w, 300); int k = WideCharToMultiByte(CP_UTF8, 0, w, -1, o, cap, NULL, NULL); wipe(w, sizeof w); if (!k) o[0] = 0; return n;
}
static void clear_box(HWND d, int id) { SetDlgItemTextW(d, id, L"********************************"); SetDlgItemTextW(d, id, L""); }
static int pick_folder(HWND owner, const wchar_t *head, wchar_t *o) {
    IFileOpenDialog *f = NULL; IShellItem *s = NULL; PWSTR p = NULL; int ok = 0; DWORD fl;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&f))) return 0;
    IFileOpenDialog_GetOptions(f, &fl); IFileOpenDialog_SetOptions(f, fl | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM); IFileOpenDialog_SetTitle(f, head);
    if (SUCCEEDED(IFileOpenDialog_Show(f, owner)) && SUCCEEDED(IFileOpenDialog_GetResult(f, &s)) && SUCCEEDED(IShellItem_GetDisplayName(s, SIGDN_FILESYSPATH, &p)) && lstrlenW(p) < 690) { lstrcpyW(o, p); ok = 1; }
    if (p) CoTaskMemFree(p);
    if (s) IShellItem_Release(s);
    IFileOpenDialog_Release(f); return ok;
}
typedef struct { const wchar_t *title, *note; wchar_t *name; int cap; } Name;
static INT_PTR CALLBACK name_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    static Name *a;
    if (m == WM_INITDIALOG) {
        a = (Name *)l; SetWindowTextW(d, a->title); SetDlgItemTextW(d, IDC_NOTE, a->note); SendDlgItemMessageW(d, IDC_NAME, EM_SETLIMITTEXT, a->cap - 1, 0); SetDlgItemTextW(d, IDC_NAME, a->name);
        const wchar_t *s = wcsrchr(a->name, '/'), *e = wcsrchr(a->name, '.'); s = s ? s + 1 : a->name; if (!e || e < s) e = a->name + lstrlenW(a->name);
        SetFocus(GetDlgItem(d, IDC_NAME)); SendDlgItemMessageW(d, IDC_NAME, EM_SETSEL, s - a->name, e - a->name); return FALSE;
    }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) { EndDialog(d, 0); return TRUE; }
    if (LOWORD(w) == IDOK) { wchar_t t[600], c[600]; GetDlgItemTextW(d, IDC_NAME, t, 580); if (!t[0]) { MessageBeep(MB_OK); return TRUE; } name_clean(t, c, 600); lstrcpynW(a->name, c, a->cap); EndDialog(d, 1); return TRUE; }
    return FALSE;
}
int app_ask_name(const wchar_t *t, const wchar_t *note, wchar_t *name, int cap) { Name a = { t, note, name, cap }; return (int)DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_NAME), hmain, name_proc, (LPARAM)&a) == 1; }

static const wchar_t *code_why(int r) {
    return r == CODE_USED ? L"That code was already used. Wait for the next one." : r == CODE_WAIT ? L"Too many wrong codes. Wait 30 seconds, then try again."
        : L"That code is not right. If it keeps failing, check that the clocks on this PC and your phone are correct.";
}
static INT_PTR CALLBACK code_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_INITDIALOG) { SetDlgItemTextW(d, IDC_NOTE, (wchar_t *)l); SendDlgItemMessageW(d, IDC_CODE, EM_SETLIMITTEXT, 7, 0); return TRUE; }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) { EndDialog(d, 0); return TRUE; }
    if (LOWORD(w) == IDOK) { wchar_t t[16]; GetDlgItemTextW(d, IDC_CODE, t, 16); int r = vlt ? vault_code(vlt, t) : CODE_WRONG; if (r == CODE_OK) EndDialog(d, 1); else { warn(d, code_why(r)); SetDlgItemTextW(d, IDC_CODE, L""); SetFocus(GetDlgItem(d, IDC_CODE)); } return TRUE; }
    return FALSE;
}
static int ask_code(const wchar_t *note) { return (int)DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_CODE), hmain, code_proc, (LPARAM)note) == 1; }

/* ---------- setting up: password, QR code, recovery key ---------- */
typedef struct { char pw[900]; u8 otp[20], rec[20]; wchar_t dir[P], bk[P]; int mode; } Setup;     /* mode for IDD_PASSWORD: 0 change, 1 after recovery, 2 only confirm */
static int new_password(HWND d, char *o) {                               /* checks the two boxes */
    char a[900], b[900]; int n = get_secret(d, IDC_PASS1, a, sizeof a); get_secret(d, IDC_PASS2, b, sizeof b); const wchar_t *e = NULL;
    if (n < 10) e = L"Use at least 10 characters. A few random words are strong and easy to remember."; else if (strcmp(a, b)) e = L"The two passwords are not the same.";
    if (!e) strcpy(o, a);
    wipe(a, sizeof a); wipe(b, sizeof b); if (e) { warn(d, e); SetFocus(GetDlgItem(d, IDC_PASS1)); } return !e;
}
static int inside(const wchar_t *p, const wchar_t *dir) { int n = lstrlenW(dir); while (n && dir[n - 1] == '\\') n--; return n && !_wcsnicmp(p, dir, n) && (!p[n] || p[n] == '\\'); }
static INT_PTR CALLBACK new_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    static Setup *s;
    if (m == WM_INITDIALOG) { s = (Setup *)l; SetDlgItemTextW(d, IDC_DIR, s->dir); SetDlgItemTextW(d, IDC_BKDIR, s->bk); CheckDlgButton(d, IDC_BKON, s->bk[0] != 0); return TRUE; }
    if (m != WM_COMMAND) return FALSE;
    int id = LOWORD(w); wchar_t t[P];
    if (id == IDCANCEL) { EndDialog(d, 0); return TRUE; }
    if ((id == IDC_BROWSE || id == IDC_BKBROWSE) && pick_folder(d, id == IDC_BROWSE ? L"Where should the vault live?" : L"Where should the encrypted backup go?", t)) {
        PathAppendW(t, id == IDC_BROWSE ? L"BLCIT Vault" : L"BLCIT Backup"); SetDlgItemTextW(d, id == IDC_BROWSE ? IDC_DIR : IDC_BKDIR, t); if (id == IDC_BKBROWSE) CheckDlgButton(d, IDC_BKON, 1); return TRUE;
    }
    if (id == IDOK) {
        if (!new_password(d, s->pw)) return TRUE;
        GetDlgItemTextW(d, IDC_DIR, s->dir, 690); s->bk[0] = 0; if (IsDlgButtonChecked(d, IDC_BKON)) GetDlgItemTextW(d, IDC_BKDIR, s->bk, 690);
        if (PathIsRelativeW(s->dir) || lstrlenW(s->dir) < 4) warn(d, L"Choose a folder for the vault.");
        else if (vault_exists(s->dir)) warn(d, L"There is already a vault in that folder. Choose another folder, or cancel and open the existing vault.");
        else if (s->bk[0] && (PathIsRelativeW(s->bk) || inside(s->bk, s->dir) || inside(s->dir, s->bk))) warn(d, L"The backup folder must be separate from the vault folder.");
        else { clear_box(d, IDC_PASS1); clear_box(d, IDC_PASS2); EndDialog(d, 1); }
        return TRUE;
    }
    return FALSE;
}
static INT_PTR CALLBACK qr_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    static Setup *s; static Qr q;
    if (m == WM_INITDIALOG) {
        s = (Setup *)l; char b[40], u[200]; wchar_t t[60]; b32_enc(s->otp, 20, b); sprintf(u, "otpauth://totp/BLCIT:Vault?secret=%s&issuer=BLCIT", b); qr_make(&q, u);
        int k = 0; for (int i = 0; b[i]; i++) { if (i && i % 4 == 0) t[k++] = ' '; t[k++] = b[i]; } t[k] = 0; SetDlgItemTextW(d, IDC_SECRET, t); wipe(t, sizeof t); wipe(b, sizeof b); wipe(u, sizeof u);
        SendDlgItemMessageW(d, IDC_CODE, EM_SETLIMITTEXT, 7, 0); SetFocus(GetDlgItem(d, IDC_CODE)); return FALSE;
    }
    if (m == WM_DRAWITEM && w == IDC_QR) {
        DRAWITEMSTRUCT *i = (DRAWITEMSTRUCT *)l; int c = (i->rcItem.right < i->rcItem.bottom ? i->rcItem.right : i->rcItem.bottom) / (q.n + 8), x0 = (i->rcItem.right - c * q.n) / 2, y0 = (i->rcItem.bottom - c * q.n) / 2;
        FillRect(i->hDC, &i->rcItem, GetStockObject(WHITE_BRUSH));
        for (int y = 0; y < q.n; y++) for (int x = 0; x < q.n; x++) if (q.m[y][x]) { RECT r = { x0 + x * c, y0 + y * c, x0 + (x + 1) * c, y0 + (y + 1) * c }; FillRect(i->hDC, &r, GetStockObject(BLACK_BRUSH)); }
        return TRUE;
    }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) { wipe(&q, sizeof q); EndDialog(d, 0); return TRUE; }
    if (LOWORD(w) == IDOK) { wchar_t t[16]; GetDlgItemTextW(d, IDC_CODE, t, 16); int r = code_check(s->otp, t); if (r == CODE_OK) { wipe(&q, sizeof q); EndDialog(d, 1); } else { warn(d, code_why(r)); SetDlgItemTextW(d, IDC_CODE, L""); SetFocus(GetDlgItem(d, IDC_CODE)); } return TRUE; }
    return FALSE;
}
static void rec_text(const u8 rec[20], wchar_t *t) { char b[40]; b32_enc(rec, 20, b); int k = 0; for (int i = 0; b[i]; i++) { if (i && i % 4 == 0) t[k++] = '-'; t[k++] = b[i]; } t[k] = 0; wipe(b, sizeof b); }
static void print_key(HWND d, const wchar_t *key) {
    PRINTDLGW p = { .lStructSize = sizeof p, .hwndOwner = d, .Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION }; if (!PrintDlgW(&p) || !p.hDC) return;
    DOCINFOW i = { .cbSize = sizeof i, .lpszDocName = L"BLCIT" }; int y = GetDeviceCaps(p.hDC, LOGPIXELSY), x = GetDeviceCaps(p.hDC, LOGPIXELSX), ok = StartDocW(p.hDC, &i) > 0 && StartPage(p.hDC) > 0;
    HFONT a = CreateFontW(-y * 12 / 72, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI"), b = CreateFontW(-y * 14 / 72, 0, 0, 0, 700, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Consolas"); HGDIOBJ o = SelectObject(p.hDC, a);
    if (ok) {
        static const wchar_t *t[] = { L"BLCIT recovery key", L"", NULL, L"", L"This key opens the vault without the password or the phone.", L"Keep this page somewhere safe, away from the computer.", L"Anyone who has this key and the vault can read everything in it." };
        for (int k = 0; k < 7; k++) { const wchar_t *s = t[k] ? t[k] : key; SelectObject(p.hDC, t[k] ? a : b); TextOutW(p.hDC, x, y + k * y * 22 / 72, s, lstrlenW(s)); }
        ok = EndPage(p.hDC) > 0 && EndDoc(p.hDC) > 0;
    }
    SelectObject(p.hDC, o); DeleteObject(a); DeleteObject(b); DeleteDC(p.hDC); if (p.hDevMode) GlobalFree(p.hDevMode);
    if (p.hDevNames) GlobalFree(p.hDevNames);
    if (!ok) warn(d, L"The page could not be printed. Write the key down instead.");
}
static INT_PTR CALLBACK rec_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    static wchar_t key[60]; static HFONT f;
    if (m == WM_INITDIALOG) {
        rec_text((u8 *)l, key); f = CreateFontW(-dpi(16), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Consolas");
        SendDlgItemMessageW(d, IDC_KEY, WM_SETFONT, (WPARAM)f, 0); SetDlgItemTextW(d, IDC_KEY, key); SendDlgItemMessageW(d, IDC_LAST4, EM_SETLIMITTEXT, 4, 0); SetFocus(GetDlgItem(d, IDC_PRINT)); return FALSE;
    }
    if (m == WM_DESTROY) { DeleteObject(f); wipe(key, sizeof key); return FALSE; }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDC_PRINT) { print_key(d, key); return TRUE; }
    if (LOWORD(w) == IDCANCEL) { EndDialog(d, 0); return TRUE; }
    if (LOWORD(w) == IDOK) { wchar_t t[8]; GetDlgItemTextW(d, IDC_LAST4, t, 8); if (!lstrcmpiW(t, key + lstrlenW(key) - 4)) EndDialog(d, 1); else { warn(d, L"Those are not the last 4 characters of the key. Check what you wrote down or printed."); SetFocus(GetDlgItem(d, IDC_LAST4)); } return TRUE; }
    return FALSE;
}
static int ask_qr(Setup *s) { return rnd(s->otp, 20) && DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_QR), hmain, qr_proc, (LPARAM)s) == 1; }
static int ask_rec(Setup *s) { return rnd(s->rec, 20) && DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_REC), hmain, rec_proc, (LPARAM)s->rec) == 1; }
static INT_PTR CALLBACK pass_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    static Setup *s;
    if (m == WM_INITDIALOG) {
        s = (Setup *)l; int o = s->mode != 1, n = s->mode != 2; EnableWindow(GetDlgItem(d, IDC_OLD), o); EnableWindow(GetDlgItem(d, IDC_PASS1), n); EnableWindow(GetDlgItem(d, IDC_PASS2), n);
        SetWindowTextW(d, s->mode == 2 ? L"Confirm it is you" : s->mode == 1 ? L"Choose a new password" : L"Change password"); SetFocus(GetDlgItem(d, o ? IDC_OLD : IDC_PASS1)); return FALSE;
    }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) { EndDialog(d, 0); return TRUE; }
    if (LOWORD(w) == IDOK) {
        if (s->mode != 1) { char o[900]; get_secret(d, IDC_OLD, o, sizeof o); HCURSOR c = SetCursor(LoadCursor(NULL, IDC_WAIT)); int ok = vault_password_ok(vlt, o); SetCursor(c); wipe(o, sizeof o); if (!ok) { warn(d, L"The current password is not right."); SetFocus(GetDlgItem(d, IDC_OLD)); return TRUE; } }
        if (s->mode == 2 || new_password(d, s->pw)) { clear_box(d, IDC_OLD); clear_box(d, IDC_PASS1); clear_box(d, IDC_PASS2); EndDialog(d, 1); }
        return TRUE;
    }
    return FALSE;
}
static int ask_pass(Setup *s, int mode) { s->mode = mode; return DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_PASSWORD), hmain, pass_proc, (LPARAM)s) == 1; }
static INT_PTR CALLBACK userec_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    static u8 *o;
    if (m == WM_INITDIALOG) { o = (u8 *)l; return TRUE; }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) { EndDialog(d, 0); return TRUE; }
    if (LOWORD(w) == IDOK) { char t[200]; u8 b[24]; get_secret(d, IDC_KEY, t, sizeof t); int n = b32_dec(t, b, 24); wipe(t, sizeof t); if (n == 20) { memcpy(o, b, 20); EndDialog(d, 1); } else warn(d, L"A recovery key has 32 letters and numbers. Check that none is missing."); wipe(b, sizeof b); return TRUE; }
    return FALSE;
}

/* ---------- the file list ---------- */
typedef struct { u8 id[16]; wchar_t *name; const wchar_t *base; int fl; u64 size, added; int missing, icon; } Row;
static Row *row; static int nrow, *view, nview, sortCol, sortDesc; static u64 total;
static HWND hlist, hsearch, hstat, hprog, hbtn[9], hback, hname, hlock;
static HWND hTitle, hSub, hPass, hCode, hGo, hAlt, hL1, hL2;
static wchar_t note[600];
static void say(const wchar_t *s) { lstrcpynW(note, s, 600); SendMessageW(hstat, SB_SETTEXTW, 0, (LPARAM)note); }

static const wchar_t *ext_of(const wchar_t *n) { const wchar_t *d = wcsrchr(n, '.'), *s = wcsrchr(n, '/'); return d && (!s || d > s) ? d : L""; }
static int in_list(const wchar_t *e, const wchar_t *list) { int n = lstrlenW(e); if (!n) return 0; for (const wchar_t *p = list; (p = StrStrIW(p, e)); p++) if (p[n] == ' ' || !p[n]) return 1; return 0; }
enum { K_OTHER, K_CSV, K_XLSX, K_JSON, K_TEXT, K_IMG, K_AR };
static int kind_of(const wchar_t *n) {
    const wchar_t *e = ext_of(n);
    if (archive_kind(n)) return K_AR;
    if (in_list(e, L".csv .tsv")) return K_CSV;
    if (in_list(e, L".xlsx .xlsm")) return K_XLSX;
    if (in_list(e, L".json .jsonl .ndjson .ldjson .geojson .topojson .jsonc .json5 .jsonld .har .ipynb .webmanifest .map")) return K_JSON;
    if (in_list(e, L".jpg .jpeg .png .bmp .gif .jfif .tif .tiff .ico .webp .heic")) return K_IMG;
    return in_list(e, L".txt .log .md .ini .cfg .conf .xml .html .htm .css .js .ts .c .h .cpp .py .bat .ps1 .sh .sql .yml .yaml .toml .srt .env .tex .rtf") ? K_TEXT : K_OTHER;
}
static const wchar_t *type_text(const Row *r) {
    static wchar_t t[40]; static const wchar_t *k[] = { NULL, L"CSV table", L"Excel workbook", L"JSON", L"Text", L"Picture", L"Compressed" }; int i = kind_of(r->name); if (r->missing) return L"Missing"; if (i) return k[i];
    const wchar_t *e = ext_of(r->name); if (!e[0] || lstrlenW(e) > 12) return L"File"; swprintf(t, 40, L"%ls file", e + 1); CharUpperBuffW(t, lstrlenW(e) - 1); return t;
}
static int icon_of(const wchar_t *n) {
    static struct { wchar_t e[16]; int i; } c[64]; static int k; const wchar_t *e = ext_of(n); wchar_t f[24]; if (lstrlenW(e) > 14) e = L"";
    for (int i = 0; i < k; i++) if (!lstrcmpiW(c[i].e, e)) return c[i].i;
    SHFILEINFOW s = {0}; swprintf(f, 24, L"x%ls", e); SHGetFileInfoW(f, FILE_ATTRIBUTE_NORMAL, &s, sizeof s, SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
    if (k < 64) { lstrcpyW(c[k].e, e); c[k++].i = s.iIcon; } return s.iIcon;
}
static int cmp_row(const void *a, const void *b) {
    const Row *x = &row[*(int *)a], *y = &row[*(int *)b]; int r = 0;
    if (sortCol == 1) { int n = x->fl < y->fl ? x->fl : y->fl; r = StrCmpNIW(x->name, y->name, n); if (!r) r = x->fl - y->fl; }
    else if (sortCol == 2) { wchar_t t[40]; lstrcpynW(t, type_text(x), 40); r = lstrcmpiW(t, type_text(y)); }
    else if (sortCol == 3) r = x->size < y->size ? -1 : x->size > y->size;
    else if (sortCol == 4) r = x->added < y->added ? -1 : x->added > y->added;
    if (!r) r = StrCmpLogicalW(x->base, y->base);
    if (!r) r = memcmp(x->id, y->id, 16);
    return sortDesc ? -r : r;
}
static void list_show(void) {                                            /* applies the search box and the order */
    wchar_t q[200]; u8 (*keep)[16] = NULL; int nk = 0, i = -1; GetWindowTextW(hsearch, q, 200);
    if (nview && (keep = malloc((size_t)nview * 16))) while ((i = ListView_GetNextItem(hlist, i, LVNI_SELECTED)) >= 0 && i < nview) memcpy(keep[nk++], row[view[i]].id, 16);
    nview = 0; for (i = 0; i < nrow; i++) if (!q[0] || StrStrIW(row[i].name, q)) view[nview++] = i;
    qsort(view, nview, sizeof *view, cmp_row);
    ListView_SetItemState(hlist, -1, 0, LVIS_SELECTED); SendMessageW(hlist, LVM_SETITEMCOUNT, nview, 0);
    if (nk && nk < 2000) for (i = 0; i < nview; i++) for (int k = 0; k < nk; k++) if (!memcmp(row[view[i]].id, keep[k], 16)) { ListView_SetItemState(hlist, i, LVIS_SELECTED, LVIS_SELECTED); break; }
    free(keep); HWND h = ListView_GetHeader(hlist);
    for (i = 0; i < 5; i++) { HDITEMW t = { .mask = HDI_FORMAT }; SendMessageW(h, HDM_GETITEMW, i, (LPARAM)&t); t.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN); if (i == sortCol) t.fmt |= sortDesc ? HDF_SORTDOWN : HDF_SORTUP; SendMessageW(h, HDM_SETITEMW, i, (LPARAM)&t); }
    InvalidateRect(hlist, NULL, TRUE); wchar_t t[120]; swprintf(t, 120, L"%ls, %ls", files_text(nrow), size_text(total)); SendMessageW(hstat, SB_SETTEXTW, 1, (LPARAM)t);
}
static void list_free(void) { SendMessageW(hlist, LVM_SETITEMCOUNT, 0, 0); for (int i = 0; i < nrow; i++) { wipe(row[i].name, lstrlenW(row[i].name) * 2); free(row[i].name); } free(row); free(view); row = NULL; view = NULL; nrow = nview = 0; total = 0; }
static void list_load(void) {
    Item *it; int n = vlt ? vault_list(vlt, &it) : 0; if (n < 0) return;
    Row *r = calloc(n + 1, sizeof *r); int *v = malloc((n + 1) * sizeof *v); if (!r || !v) { free(r); free(v); if (vlt) items_free(it, n); return; }
    for (int i = 0; i < n; i++) {
        memcpy(r[i].id, it[i].id, 16); r[i].name = it[i].name; it[i].name = NULL; r[i].size = it[i].size; r[i].added = it[i].added; r[i].missing = it[i].missing;
        const wchar_t *s = wcsrchr(r[i].name, '/'); r[i].base = s ? s + 1 : r[i].name; r[i].fl = s ? (int)(s - r[i].name) : 0; r[i].icon = icon_of(r[i].name);
    }
    /* swap the rows in only after the selection has been read from the old ones */
    Row *old = row; int on = nrow; u8 (*sel)[16] = nview ? malloc((size_t)nview * 16) : NULL; int ns = 0, i = -1; while (sel && (i = ListView_GetNextItem(hlist, i, LVNI_SELECTED)) >= 0 && i < nview) memcpy(sel[ns++], row[view[i]].id, 16);
    free(view); row = r; view = v; nrow = n; nview = 0; total = 0; for (i = 0; i < n; i++) total += r[i].size;
    for (i = 0; i < on; i++) free(old[i].name);
    free(old); if (vlt) items_free(it, n);
    list_show(); if (ns < 2000) for (i = 0; i < nview; i++) for (int k = 0; k < ns; k++) if (!memcmp(row[view[i]].id, sel[k], 16)) { ListView_SetItemState(hlist, i, LVIS_SELECTED, LVIS_SELECTED); break; }
    free(sel);
}
static int selected(u8 (**out)[16]) { int n = ListView_GetSelectedCount(hlist), k = 0, i = -1; u8 (*a)[16] = malloc((size_t)(n + 1) * 16); *out = a; if (!a) return 0; while (k < n && (i = ListView_GetNextItem(hlist, i, LVNI_SELECTED)) >= 0 && i < nview) memcpy(a[k++], row[view[i]].id, 16); return k; }
static Row *focused(void) { int i = ListView_GetNextItem(hlist, -1, LVNI_SELECTED); return i >= 0 && i < nview ? &row[view[i]] : NULL; }

/* ---------- backup: a quiet thread of its own, run after every change ---------- */
static HANDLE bkThread; static Prog bpr; static CRITICAL_SECTION bkLock; static int bkAgain; static wchar_t bkErr[400];
static int backup_now(Prog *p) { int n; if (!backupDir[0]) return 1; EnterCriticalSection(&bkLock); int ok = vault_backup(vlt, backupDir, p, &n); LeaveCriticalSection(&bkLock); return ok; }
static void bk_text(const wchar_t *s) { SendMessageW(hstat, SB_SETTEXTW, 2, (LPARAM)s); }
static DWORD WINAPI bk_run(void *a) { (void)a; SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); int ok = backup_now(&bpr); PostMessageW(hmain, WM_BKDONE, ok, 0); return 0; }
static void bk_start(void) {
    if (!vlt) return;
    if (!backupDir[0]) { bk_text(L"No backup"); return; }
    if (bkThread) { bkAgain = 1; return; }
    memset(&bpr, 0, sizeof bpr); bkAgain = 0; bkThread = CreateThread(NULL, 0, bk_run, NULL, 0, NULL); if (bkThread) bk_text(L"Backing up...");
}
static void bk_done(int ok) {
    if (!bkThread) return;
    WaitForSingleObject(bkThread, INFINITE); CloseHandle(bkThread); bkThread = NULL; if (!vlt) return;
    lstrcpynW(bkErr, ok ? L"" : bpr.err, 400); bk_text(ok ? L"Backup is up to date" : L"Backup failed (click)"); if (ok) list_load();
    if (bkAgain) bk_start();
}
static void bk_stop(void) { if (bkThread) { InterlockedExchange(&bpr.cancel, 1); WaitForSingleObject(bkThread, INFINITE); CloseHandle(bkThread); bkThread = NULL; } bkAgain = 0; }
void app_changed(void) { list_load(); bk_start(); }

/* ---------- jobs on the vault ---------- */
enum { VJ_IN, VJ_OUT, VJ_ZIP, VJ_UNZIP };
typedef struct { wchar_t *path, *name; u64 size; } In1;
typedef struct {
    int type, ok, scramble; In1 *in; int nin, cin; wchar_t **dirs; int nd, cd; u64 bytes; int cloud;
    u8 (*ids)[16]; int n; wchar_t path[P], name[600];
    int done, gone, kept, failed, count; wchar_t report[3000]; int bkFail;
} VJob;
static VJob *vj; static HANDLE vjThread; static Prog vpr;
static void vj_free(VJob *j) { for (int i = 0; i < j->nin; i++) { free(j->in[i].path); free(j->in[i].name); } for (int i = 0; i < j->nd; i++) free(j->dirs[i]); free(j->in); free(j->dirs); free(j->ids); wipe(j, sizeof *j); free(j); }
static void note_line(VJob *j, const wchar_t *name, const wchar_t *why) { size_t l = wcslen(j->report); if (l < 2400) swprintf(j->report + l, 3000 - l, L"%.200ls: %ls\n", name, why); else if (l < 2900 && !wcsstr(j->report + l - 10, L"...")) lstrcatW(j->report, L"..."); }

static void import_run(VJob *j) {
    enum { BATCH = 64 }; Source *s = calloc(BATCH, sizeof *s); int *who = malloc(BATCH * sizeof *who), i = 0; if (!s || !who) { free(s); free(who); vpr.failed = 1; lstrcpyW(vpr.err, L"Out of memory."); return; }
    while (i < j->nin && !vpr.cancel) {
        int k = 0; u64 sum = 0;
        while (i < j->nin && k < BATCH && sum < (1ull << 30) && !vpr.cancel) {                    /* encrypt and check a group, keeping the originals locked */
            Prog one = {0}; volatile LONG64 before = vpr.done; In1 *a = &j->in[i]; (void)before; one.cancel = 0;
            vpr.failed = 0; vpr.err[0] = 0; if (vault_import(vlt, a->path, a->name, &s[k], &vpr)) { who[k++] = i; sum += a->size; j->done++; } else if (!vpr.cancel) { j->failed++; note_line(j, a->name, vpr.err); }
            i++;
        }
        vpr.failed = 0; vpr.err[0] = 0;
        int safe = k && vault_save(vlt); if (k && !safe) { vpr.failed = 1; lstrcpyW(vpr.err, L"The vault's list could not be saved. The disk may be full. No originals were touched."); }
        if (safe && j->scramble && backupDir[0]) { Prog b = {0}; if (!backup_now(&b)) { safe = 0; j->bkFail = 1; } }        /* nothing is ruined until both copies exist */
        for (int q = 0; q < k; q++) {
            if (!j->scramble || !safe) { source_close(&s[q]); j->kept++; continue; }
            int r = source_scramble(&s[q]); if (r == ORIG_GONE) j->gone++;
            else { j->kept++; note_line(j, j->in[who[q]].name, r == ORIG_LINKED ? L"original kept, because it has a second name (hard link)" : r == ORIG_LOCKED ? L"original kept, because it is read-only or in use" : L"the original could not be fully removed. Check it yourself"); }
        }
        PostMessageW(hmain, WM_LIST, 0, 0); if (vpr.failed) break;
    }
    if (j->scramble && !j->bkFail) for (int d = j->nd; d-- > 0;) RemoveDirectoryW(j->dirs[d]);     /* only works on folders that are now empty */
    j->ok = !vpr.failed; free(s); free(who);
}
static void export_run(VJob *j) {
    u64 sum = 0; for (int i = 0; i < j->n; i++) { Item x; if (vault_item(vlt, j->ids[i], &x)) { sum += x.size; free(x.name); } }
    InterlockedExchange64(&vpr.total, sum + 1);
    for (int i = 0; i < j->n && !vpr.cancel; i++) {
        Item x; wchar_t p[P + 700], t[P + 700]; if (!vault_item(vlt, j->ids[i], &x)) continue;
        if (!j->name[0]) lstrcpynW(p, j->path, P);                       /* one file with a chosen name */
        else {
            swprintf(p, P + 700, L"%ls\\%ls", j->path, x.name); for (wchar_t *c = p + lstrlenW(j->path); *c; c++) if (*c == '/') { *c = 0; CreateDirectoryW(p, NULL); *c = '\\'; }
            lstrcpyW(t, p); const wchar_t *e = PathFindExtensionW(t); int l = (int)(e - t); for (int k = 2; GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; k++) swprintf(p, P + 700, L"%.*ls (%d)%ls", l, t, k, e);
        }
        vpr.failed = 0; vpr.err[0] = 0; if (vault_export(vlt, j->ids[i], p, &vpr)) j->done++; else if (!vpr.cancel) { j->failed++; note_line(j, x.name, vpr.err); }
        free(x.name);
    }
    vpr.failed = 0; j->ok = 1;
}
static DWORD WINAPI vj_run(void *a) {
    VJob *j = a; SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); u8 id[16];
    if (j->type == VJ_IN) import_run(j); else if (j->type == VJ_OUT) export_run(j);
    else if (j->type == VJ_ZIP) j->ok = zip_make(vlt, (const u8 (*)[16])j->ids, j->n, j->name, &vpr, id); else j->ok = archive_extract(vlt, j->ids[0], &vpr, &j->count);
    PostMessageW(hmain, WM_VDONE, 0, (LPARAM)j); return 0;
}
static int busy(void) { if (vj) { MessageBeep(MB_OK); say(L"Still working. Press Esc to stop."); } return vj != NULL; }
static void buttons(void);
static void vj_start(VJob *j, const wchar_t *msg) {
    memset(&vpr, 0, sizeof vpr); InterlockedExchange64(&vpr.total, j->bytes + 1); vj = j; vjThread = CreateThread(NULL, 0, vj_run, j, 0, NULL);
    if (!vjThread) { vj = NULL; vj_free(j); warn(NULL, L"Windows could not start the task."); return; }
    say(msg); ShowWindow(hprog, SW_SHOW); buttons();
}
static void vj_done(VJob *j) {
    wchar_t t[4000]; WaitForSingleObject(vjThread, INFINITE); CloseHandle(vjThread); vjThread = NULL; vj = NULL; ShowWindow(hprog, SW_HIDE); int stop = vpr.cancel; app_changed(); buttons();
    if (wantLock) { vj_free(j); return; }
    if (j->type == VJ_IN) {
        int l = swprintf(t, 4000, L"Added %ls", files_text(j->done)); if (j->scramble) l += swprintf(t + l, 4000 - l, L". Originals scrambled and deleted: %ls", commas(j->gone)); if (stop) l += swprintf(t + l, 4000 - l, L". Stopped early"); say(t);
        if (j->bkFail) swprintf(t + l, 4000 - l, L"\n\nThe backup could not be written, so the originals were kept. Check the backup folder under Settings.");
        else if (!j->ok) swprintf(t + l, 4000 - l, L"\n\n%ls", vpr.err); else if (j->report[0]) swprintf(t + l, 4000 - l, L"\n\n%ls", j->report);
        if (j->bkFail || !j->ok || j->report[0]) warn(NULL, t);
        else if (j->cloud && j->gone) MessageBoxW(hmain, L"Some of these files were in OneDrive, which can keep readable copies.\n\nTo finish, open onedrive.com, go to the Recycle bin and empty it.", L"One more step for OneDrive", MB_OK | MB_ICONINFORMATION);
    } else if (stop) say(L"Stopped.");
    else if (j->type == VJ_OUT) { swprintf(t, 4000, L"Exported %ls", files_text(j->done)); say(t); if (j->report[0]) warn(NULL, j->report); }
    else if (!j->ok) { say(L"The task did not finish."); warn(NULL, vpr.err[0] ? vpr.err : L"The task did not finish."); }
    else if (j->type == VJ_ZIP) { swprintf(t, 4000, L"Made %ls", j->name); say(t); } else { swprintf(t, 4000, L"Extracted %ls", files_text(j->count)); say(t); }
    vj_free(j);
}
/* ---------- choosing what goes in ---------- */
static int forbidden(const wchar_t *p) {
    static const int sys[] = { CSIDL_WINDOWS, CSIDL_PROGRAM_FILES, CSIDL_PROGRAM_FILESX86, CSIDL_COMMON_APPDATA }; wchar_t d[MAX_PATH], me[P];
    for (int i = 0; i < 4; i++) if (SUCCEEDED(SHGetFolderPathW(NULL, sys[i], NULL, 0, d)) && (inside(p, d) || inside(d, p))) return 1;
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL, 0, d)) && inside(d, p)) return 1;
    GetModuleFileNameW(NULL, me, P); if (!lstrcmpiW(me, p)) return 1;
    return inside(p, vaultDir) || inside(vaultDir, p) || (backupDir[0] && (inside(p, backupDir) || inside(backupDir, p)));
}
static int in_cloud(const wchar_t *p) { static const wchar_t *v[] = { L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial" }; wchar_t d[P]; for (int i = 0; i < 3; i++) if (GetEnvironmentVariableW(v[i], d, P) && inside(p, d)) return 1; return 0; }
static int add_in(VJob *j, const wchar_t *path, const wchar_t *name, u64 size) {
    if (j->nin == j->cin) { int c = j->cin * 2 + 64; In1 *z = realloc(j->in, c * sizeof *z); if (!z) return 0; j->in = z; j->cin = c; }
    In1 *a = &j->in[j->nin]; a->path = _wcsdup(path); a->name = _wcsdup(name); a->size = size; if (!a->path || !a->name) { free(a->path); free(a->name); return 0; } j->nin++; j->bytes += size; j->cloud |= in_cloud(path); return 1;
}
static void gather(VJob *j, const wchar_t *path, const wchar_t *name, int depth) {
    WIN32_FIND_DATAW f; wchar_t p[P + 10], n[P]; if (depth > 40 || lstrlenW(path) > 1000 || j->nin >= 200000) return;
    HANDLE h = FindFirstFileW(path, &f); if (h == INVALID_HANDLE_VALUE) return; FindClose(h);
    int link = (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && (f.dwReserved0 == IO_REPARSE_TAG_SYMLINK || f.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT); if (link || forbidden(path)) return;
    if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) { if (lstrcmpiW(f.cFileName, L"desktop.ini") && lstrcmpiW(f.cFileName, L"thumbs.db")) add_in(j, path, name, (u64)f.nFileSizeHigh << 32 | f.nFileSizeLow); return; }
    if (j->nd == j->cd) { int c = j->cd * 2 + 64; wchar_t **z = realloc(j->dirs, c * sizeof *z); if (!z) return; j->dirs = z; j->cd = c; }
    if ((j->dirs[j->nd] = _wcsdup(path))) j->nd++;
    swprintf(p, P + 10, L"%ls\\*", path); h = FindFirstFileW(p, &f); if (h == INVALID_HANDLE_VALUE) return;
    do { if (!lstrcmpW(f.cFileName, L".") || !lstrcmpW(f.cFileName, L"..")) continue; swprintf(p, P + 10, L"%ls\\%ls", path, f.cFileName); swprintf(n, P, L"%ls/%ls", name, f.cFileName); gather(j, p, n, depth + 1); } while (FindNextFileW(h, &f));
    FindClose(h);
}
static void add_paths(wchar_t **p, int n) {
    if (!vlt || busy()) return;
    VJob *j = calloc(1, sizeof *j); if (!j) return; int no = 0;
    HCURSOR c = SetCursor(LoadCursor(NULL, IDC_WAIT)); for (int i = 0; i < n; i++) { if (forbidden(p[i])) no++; else gather(j, p[i], PathFindFileNameW(p[i]), 0); } SetCursor(c);
    if (!j->nin) { vj_free(j); warn(NULL, no ? L"Windows' own folders, whole drives and the vault itself cannot be added." : L"There are no files to add."); return; }
    static const wchar_t *b[] = { L"Encrypt, then scramble and delete the originals\nEach original is ruined with a random key that is never saved, but only after its vault copy has been checked. This cannot be undone.", L"Encrypt and keep the originals\nReadable copies stay where they are now." };
    wchar_t h[200], t[900]; swprintf(h, 200, L"Add %ls (%ls) to the vault?", files_text(j->nin), size_text(j->bytes));
    swprintf(t, 900, L"%ls%ls%ls", backupDir[0] ? L"Your backup copy is updated before any original is touched." : L"You have no backup. If the vault is lost, these files are lost too.", j->cloud ? L"\n\nSome of these files are in OneDrive, which can keep older readable copies. BLCIT will remind you to empty its recycle bin." : L"", no ? L"\n\nWindows' own folders, whole drives and the vault itself are left out." : L"");
    int r = choose(h, t, b, 2, backupDir[0] ? NULL : TD_WARNING_ICON); if (r < 0 || !vlt || wantLock || vj) { vj_free(j); return; }
    j->type = VJ_IN; j->scramble = r == 0; vj_start(j, L"Encrypting...");
}
static void do_drop(HDROP h) {
    int n = (int)DragQueryFileW(h, 0xFFFFFFFF, NULL, 0); wchar_t **p = calloc(n + 1, sizeof *p); int k = 0;
    for (int i = 0; p && i < n; i++) { UINT l = DragQueryFileW(h, i, NULL, 0) + 1; if (l < 1000 && (p[k] = malloc(l * 2))) DragQueryFileW(h, i, p[k++], l); }
    DragFinish(h); SetForegroundWindow(hmain); if (!vlt) say(L"Unlock the vault first."); else if (p) add_paths(p, k);
    for (int i = 0; p && i < k; i++) free(p[i]);
    free(p);
}
static void do_add(void) {
    enum { CAP = 65536 }; wchar_t *b = calloc(CAP, 2), *p[1000]; int n = 0; if (!b || busy()) { free(b); return; }
    OPENFILENAMEW o = { .lStructSize = sizeof o, .hwndOwner = hmain, .lpstrFilter = L"All files\0*.*\0", .lpstrFile = b, .nMaxFile = CAP, .lpstrTitle = L"Add files to the vault", .Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_DONTADDTORECENT };
    if (GetOpenFileNameW(&o)) {
        wchar_t *s = b + lstrlenW(b) + 1; if (!*s) p[n++] = _wcsdup(b);
        for (; *s && n < 1000; s += lstrlenW(s) + 1) if ((p[n] = malloc(P * 2))) { swprintf(p[n], P, L"%ls\\%ls", b, s); n++; }
        add_paths(p, n); for (int i = 0; i < n; i++) free(p[i]);
    } else if (CommDlgExtendedError() == FNERR_BUFFERTOOSMALL) warn(NULL, L"That is too many files to pick at once. Drag them into the window instead.");
    free(b);
}

/* ---------- moving between screens ---------- */
static void layout(void) {
    RECT r, s; GetClientRect(hmain, &r); int g = dpi(8), h = dpi(28), x = g, w;
    if (state <= S_LOCKED) {
        int cx = r.right / 2, y = r.bottom / 2 - dpi(150), bw = dpi(300); if (y < dpi(10)) y = dpi(10);
        MoveWindow(hTitle, cx - dpi(200), y, dpi(400), dpi(52), TRUE); y += dpi(56); MoveWindow(hSub, cx - dpi(260), y, dpi(520), dpi(44), TRUE); y += dpi(56);
        if (state == S_LOCKED) {
            MoveWindow(hL1, cx - bw / 2, y, bw, dpi(18), TRUE); y += dpi(20); MoveWindow(hPass, cx - bw / 2, y, bw, dpi(26), TRUE); y += dpi(36);
            MoveWindow(hL2, cx - bw / 2, y, bw, dpi(18), TRUE); y += dpi(20); MoveWindow(hCode, cx - bw / 2, y, bw, dpi(26), TRUE); y += dpi(42);
        }
        MoveWindow(hGo, cx - bw / 2, y, bw, dpi(34), TRUE); y += dpi(42); MoveWindow(hAlt, cx - bw / 2, y, bw, dpi(30), TRUE); InvalidateRect(hmain, NULL, TRUE); return;
    }
    MoveWindow(hlock, r.right - g - dpi(70), g, dpi(70), h, TRUE);
    if (state == S_FILES) {
        static const int bw[9] = { 82, 104, 62, 74, 88, 74, 74, 68, 60 }; for (int i = 0; i < 9; i++) { w = dpi(bw[i]); MoveWindow(hbtn[i], x, g, w, h, TRUE); x += w + dpi(5); }
        w = r.right - g - dpi(78) - x; if (w > dpi(260)) w = dpi(260); MoveWindow(hsearch, r.right - g - dpi(78) - w, g + dpi(2), w, dpi(24), TRUE);
        SendMessageW(hstat, WM_SIZE, 0, 0); GetWindowRect(hstat, &s); int pt[3] = { r.right - dpi(430), r.right - dpi(230), -1 }; SendMessageW(hstat, SB_SETPARTS, 3, (LPARAM)pt);
        RECT p; SendMessageW(hstat, SB_GETRECT, 0, (LPARAM)&p); MoveWindow(hprog, p.right - dpi(200), p.top + 2, dpi(190), p.bottom - p.top - 4, TRUE);
        MoveWindow(hlist, 0, h + 2 * g, r.right, r.bottom - h - 2 * g - (s.bottom - s.top), TRUE);
    } else {
        MoveWindow(hback, g, g, dpi(90), h, TRUE); MoveWindow(hname, g + dpi(102), g + dpi(5), r.right - dpi(200) - g * 2, h - dpi(5), TRUE);
        MoveWindow(state == S_GRID ? hgrid : state == S_TEXT ? htext : himg, 0, h + 2 * g, r.right, r.bottom - h - 2 * g, TRUE);
    }
}
static void buttons(void) {
    int n = ListView_GetSelectedCount(hlist); Row *f = focused(); int job = vj != NULL;
    int on[9] = { !job, 1, n == 1, n > 0 && !job, n > 0 && !job, n == 1 && f && archive_kind(f->name) && !job, n == 1 && !job, n > 0 && !job, job }; for (int i = 0; i < 9; i++) if (!IsWindowEnabled(hbtn[i]) != !on[i]) EnableWindow(hbtn[i], on[i]);
}
static void go(int s) {
    state = s; HWND lk[] = { hTitle, hSub, hGo, hAlt }, un[] = { hL1, hL2, hPass, hCode }; int locked = s <= S_LOCKED;
    HMENU m = GetMenu(hmain); static HMENU bar; if (!bar) bar = LoadMenuW(hin, MAKEINTRESOURCEW(1)); if (locked && m) SetMenu(hmain, NULL); else if (!locked && !m) SetMenu(hmain, bar);
    for (int i = 0; i < 4; i++) { ShowWindow(lk[i], locked ? SW_SHOW : SW_HIDE); ShowWindow(un[i], s == S_LOCKED ? SW_SHOW : SW_HIDE); }
    for (int i = 0; i < 9; i++) ShowWindow(hbtn[i], s == S_FILES ? SW_SHOW : SW_HIDE);
    ShowWindow(hsearch, s == S_FILES ? SW_SHOW : SW_HIDE); ShowWindow(hlist, s == S_FILES ? SW_SHOW : SW_HIDE); ShowWindow(hstat, s == S_FILES ? SW_SHOW : SW_HIDE); ShowWindow(hlock, locked ? SW_HIDE : SW_SHOW);
    ShowWindow(hback, s > S_FILES ? SW_SHOW : SW_HIDE); ShowWindow(hname, s > S_FILES ? SW_SHOW : SW_HIDE); ShowWindow(hgrid, s == S_GRID ? SW_SHOW : SW_HIDE); ShowWindow(htext, s == S_TEXT ? SW_SHOW : SW_HIDE); ShowWindow(himg, s == S_IMG ? SW_SHOW : SW_HIDE);
    if (locked) {
        SetWindowTextW(hSub, s == S_WELCOME ? L"A locked place for your files. Everything you drop in is encrypted, and opens only here." : L"The vault is locked."); SetWindowTextW(hGo, s == S_WELCOME ? L"Create a new vault" : L"Unlock"); SetWindowTextW(hAlt, s == S_WELCOME ? L"Open an existing vault" : L"I lost my password or phone");
        SetWindowTextW(hmain, L"BLCIT");
    } else if (s == S_FILES) SetWindowTextW(hmain, L"BLCIT");
    else { wchar_t t[700]; swprintf(t, 700, L"%ls - BLCIT", openName); SetWindowTextW(hmain, t); SetWindowTextW(hname, openName); }
    layout(); InvalidateRect(hmain, NULL, TRUE); buttons();
    SetFocus(s == S_WELCOME ? hGo : s == S_LOCKED ? hPass : s == S_FILES ? hlist : s == S_GRID ? hgrid : s == S_TEXT ? htext : himg);
}
static int leave_view(void) {                                            /* 0 = the user wants to stay */
    if (state == S_TEXT) {
        if (text_dirty()) { static const wchar_t *b[] = { L"Save the changes", L"Throw the changes away" }; int r = choose(L"Save your changes?", openName, b, 2, NULL); if (r < 0 || (r == 0 && !text_save())) return 0; }
        text_close();
    } else if (state == S_GRID) grid_close(); else if (state == S_IMG) img_close();
    if (state > S_FILES) { wipe(openName, sizeof openName); go(S_FILES); } return 1;
}
static void open_text(File *f, const Row *r, int must) {
    if (file_size(f) > TEXT_MAX) { grid_open(f, r->name, G_LINES); go(S_GRID); }
    else if (text_open(f, r->id, 0)) go(S_TEXT);
    else warn(NULL, must ? L"This file is not text." : L"BLCIT can keep this kind of file safe, but cannot show it. Use Export to open it in another program.");
}
static void do_unzip(void);
static void do_open(int asText) {
    Row *q = focused(); if (!q || !vlt) return; Row r = *q; int k = asText ? K_TEXT : kind_of(r.name);
    if (r.missing) { warn(NULL, L"This file is missing from the vault folder, and the backup does not have it either."); return; }
    if (k == K_AR) { do_unzip(); return; }
    File *f = vault_file(vlt, r.id); if (!f) { warn(NULL, L"This file could not be opened."); return; }
    lstrcpynW(openName, r.name, 600); HCURSOR c = SetCursor(LoadCursor(NULL, IDC_WAIT));
    if (k == K_CSV || k == K_XLSX || k == K_JSON) { go(S_GRID); grid_open(f, openName, k == K_CSV ? G_CSV : k == K_XLSX ? G_XLSX : G_JSON); }
    else if (k == K_IMG) { if (img_open(f)) go(S_IMG); else { SetCursor(c); warn(NULL, L"This picture could not be opened. It may be damaged, or of a type Windows cannot show."); } }
    else open_text(f, &r, k == K_TEXT);
    SetCursor(c); file_free(f);
}
static void do_newtext(void) {
    wchar_t n[600] = L"Notes.txt"; u8 id[16]; if (!app_ask_name(L"New text file", L"Name (use / to put it in a folder):", n, 580) || !vlt) return;
    if (!ext_of(n)[0]) lstrcatW(n, L".txt");
    Wr *w = wr_new(vlt); if (!w || !wr_done(w, n, 0, NULL, 1, id)) { warn(NULL, L"The file could not be created. The disk may be full."); return; }
    if (!leave_view()) return;
    app_changed(); Item x; File *f = vault_file(vlt, id); if (f && vault_item(vlt, id, &x)) { lstrcpynW(openName, x.name, 600); free(x.name); if (text_open(f, id, 0)) go(S_TEXT); } file_free(f);
}
static void do_export(void) {
    if (!vlt || busy()) return;
    VJob *j = calloc(1, sizeof *j); if (!j) return; j->type = VJ_OUT; j->n = selected(&j->ids); if (!j->n) { vj_free(j); return; }
    int ok;
    if (j->n == 1) {
        lstrcpynW(j->path, focused()->base, 600); OPENFILENAMEW o = { .lStructSize = sizeof o, .hwndOwner = hmain, .lpstrFilter = L"All files\0*.*\0", .lpstrFile = j->path, .nMaxFile = 1000, .lpstrTitle = L"Export a readable copy", .Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_DONTADDTORECENT };
        ok = GetSaveFileNameW(&o); if (ok && !*PathFindExtensionW(j->path) && focused()) lstrcatW(j->path, ext_of(focused()->name));      /* Windows may hide the ending while a new name is typed */
        if (ok && GetFileAttributesW(j->path) != INVALID_FILE_ATTRIBUTES) { warn(NULL, L"A file with that name is already there. BLCIT never replaces files, so choose another name."); ok = 0; }
    } else { lstrcpyW(j->name, L"*"); ok = pick_folder(hmain, L"Export readable copies to this folder", j->path); }
    if (ok && inside(j->path, vaultDir)) { warn(NULL, L"Choose a folder outside the vault."); ok = 0; }
    if (!ok || !vlt || !ask_code(L"The exported copy will NOT be encrypted. Enter a new code from your authenticator app to continue.") || vj) { vj_free(j); return; }
    vj_start(j, L"Exporting...");
}
static void do_zip(void) {
    if (!vlt || busy()) return;
    VJob *j = calloc(1, sizeof *j); if (!j) return; j->type = VJ_ZIP; j->n = selected(&j->ids); if (!j->n) { vj_free(j); return; }
    if (j->n == 1) { lstrcpynW(j->name, focused()->name, 560); wchar_t *d = wcsrchr(j->name, '.'), *s = wcsrchr(j->name, '/'); if (d && (!s || d > s)) *d = 0; } else lstrcpyW(j->name, L"Archive"); lstrcatW(j->name, L".zip");
    if (!app_ask_name(L"Compress to a zip file", L"The zip file stays inside the vault. Name:", j->name, 590) || !vlt || vj) { vj_free(j); return; }
    if (lstrcmpiW(ext_of(j->name), L".zip")) lstrcatW(j->name, L".zip");
    vj_start(j, L"Compressing...");
}
static void do_unzip(void) {
    Row *r = focused(); if (!r || !vlt || busy()) return; if (!archive_kind(r->name)) { warn(NULL, L"Only .zip, .gz, .tar and .tar.gz files can be extracted."); return; }
    static const wchar_t *b[] = { L"Extract inside the vault\nThe files go into a folder with the same name. The compressed file stays." }; VJob *j = calloc(1, sizeof *j); if (!j) return; j->type = VJ_UNZIP; j->n = selected(&j->ids); wchar_t t[700]; swprintf(t, 700, L"%ls", r->name);
    if (j->n != 1 || choose(L"Extract this file?", t, b, 1, NULL) != 0 || !vlt || vj) { vj_free(j); return; } vj_start(j, L"Extracting...");
}
static void do_rename(void) {
    Row *r = focused(); u8 id[16]; wchar_t n[600]; if (!r || busy()) return; memcpy(id, r->id, 16); lstrcpynW(n, r->name, 600);
    if (app_ask_name(L"Rename", L"New name (use / to put it in a folder):", n, 580) && vlt) { if (!vault_rename(vlt, id, n)) warn(NULL, L"The name could not be changed."); app_changed(); }
}
static void do_delete(void) {
    u8 (*ids)[16]; if (!vlt || busy()) return; int n = selected(&ids); if (!n) { free(ids); return; }
    static const wchar_t *b[] = { L"Delete for good" }; wchar_t h[200], t[700]; swprintf(h, 200, L"Delete %ls from the vault?", files_text(n)); swprintf(t, 700, L"%ls%lsThis also removes the backup copy. It cannot be undone.", n == 1 ? focused()->name : L"", n == 1 ? L"\n\n" : L"");
    if (choose(h, t, b, 1, TD_WARNING_ICON) == 0 && vlt && !vj) { if (!vault_delete(vlt, (const u8 (*)[16])ids, n)) warn(NULL, L"The vault's list could not be saved."); app_changed(); say(L"Deleted"); }
    free(ids);
}

/* ---------- locking and unlocking ---------- */
static void opened(Vault *v) {
    vlt = v; lstrcpynW(vaultDir, vault_dir(v), P); set_put(L"vault", vaultDir); clear_box(hmain, IDC_PASS); clear_box(hmain, IDC_CODE); SetWindowTextW(hsearch, L""); lastInput = GetTickCount64(); sortCol = 0; sortDesc = 0;
    list_load(); say(nrow ? L"Ready" : L"Drag files into this window to encrypt them"); go(S_FILES);
    if (vault_repaired(v)) warn(NULL, L"The vault's list was damaged, so BLCIT rebuilt it from an older copy and from the files themselves. Please check that everything is here.\n\nSome names may be older ones.");
    bk_start();
}
static void do_lock(void) {
    MSG q; wantLock = 0; if (!vlt) return;
    if (vj) { InterlockedExchange(&vpr.cancel, 1); wantLock = 1; WaitForSingleObject(vjThread, INFINITE); while (PeekMessageW(&q, hmain, WM_VDONE, WM_VDONE, PM_REMOVE)) vj_done((VJob *)q.lParam); wantLock = 0; }
    if (state == S_TEXT) { if (text_dirty()) text_save(); text_close(); }
    grid_close(); img_close(); bk_stop(); clip_clear(); list_free(); SetWindowTextW(hsearch, L""); SetWindowTextW(hname, L""); wipe(openName, sizeof openName); say(L"");
    vault_close(vlt); vlt = NULL; go(S_LOCKED);
}
static BOOL CALLBACK close_dialog(HWND h, LPARAM l) {
    (void)l; wchar_t c[20]; if (h == hmain || !IsWindowVisible(h)) return TRUE;
    GetClassNameW(h, c, 20); if (!lstrcmpW(c, L"#32770")) { PostMessageW(h, WM_COMMAND, IDCANCEL, 0); PostMessageW(h, WM_CLOSE, 0, 0); } return TRUE;
}
/* Hides everything at once; the main loop does the real work once any open dialog has closed. */
static void lock_soon(void) {
    if (!vlt) return;
    wantLock = 1; if (vj) InterlockedExchange(&vpr.cancel, 1);
    HWND a[] = { hlist, hgrid, htext, himg, hname }; for (int i = 0; i < 5; i++) ShowWindow(a[i], SW_HIDE);
    SendMessageW(hmain, WM_CANCELMODE, 0, 0); EnumThreadWindows(GetCurrentThreadId(), close_dialog, 0); PostMessageW(hmain, WM_NULL, 0, 0);
}
static void do_unlock(void) {
    char pw[900]; wchar_t c[16]; Vault *v; GetWindowTextW(hCode, c, 16); if (!get_secret(hmain, IDC_PASS, pw, sizeof pw)) { SetFocus(hPass); return; } if (!c[0]) { wipe(pw, sizeof pw); SetFocus(hCode); return; }
    HCURSOR k = SetCursor(LoadCursor(NULL, IDC_WAIT)); int r = vault_open(vaultDir, pw, NULL, &v); SetCursor(k); wipe(pw, sizeof pw);
    if (r != V_OK) { warn(NULL, vault_why(r)); if (r == V_BADKEY) clear_box(hmain, IDC_PASS); SetFocus(hPass); return; }
    if ((r = vault_code(v, c)) != CODE_OK) { vault_close(v); warn(NULL, code_why(r)); SetWindowTextW(hCode, L""); SetFocus(hCode); return; }
    opened(v);
}
static void do_recover(void) {
    Setup *s = calloc(1, sizeof *s); u8 rec[20]; Vault *v = NULL; if (!s) return;
    if (DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_USEREC), hmain, userec_proc, (LPARAM)rec) == 1) {
        int r = vault_open(vaultDir, NULL, rec, &v); wipe(rec, 20);
        if (r != V_OK) warn(NULL, r == V_BADKEY ? L"That recovery key does not open this vault. Check it letter by letter." : vault_why(r));
        else if (ask_pass(s, 1) && ask_qr(s)) { if (vault_rekey(v, s->pw, s->otp, NULL)) { opened(v); v = NULL; MessageBoxW(hmain, L"Your new password and authenticator code now work. The old ones do not.\n\nYour recovery key has not changed. Delete the old BLCIT entry from your authenticator app if it is still there.", L"BLCIT", MB_OK | MB_ICONINFORMATION); } else warn(NULL, L"The changes could not be saved. Nothing was changed."); }
        else MessageBoxW(hmain, L"Nothing was changed. The vault is still locked.", L"BLCIT", MB_OK);
    }
    vault_close(v); wipe(s, sizeof *s); free(s);
}
static void default_dirs(Setup *s) {
    SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL, 0, s->dir); PathAppendW(s->dir, L"BLCIT Vault"); wchar_t b[P]; lstrcpyW(b, s->dir); for (int i = 2; GetFileAttributesW(s->dir) != INVALID_FILE_ATTRIBUTES; i++) swprintf(s->dir, P, L"%ls %d", b, i);
    if (GetEnvironmentVariableW(L"OneDrive", s->bk, 600)) { PathAppendW(s->bk, L"BLCIT Backup"); lstrcpyW(b, s->bk); for (int i = 2; vault_exists(s->bk); i++) swprintf(s->bk, P, L"%ls %d", b, i); } else s->bk[0] = 0;
}
static void do_create(void) {
    Setup *s = calloc(1, sizeof *s); Vault *v; if (!s) return; default_dirs(s);
    if (DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_NEW), hmain, new_proc, (LPARAM)s) == 1 && ask_qr(s) && ask_rec(s)) {
        HCURSOR k = SetCursor(LoadCursor(NULL, IDC_WAIT)); int r = vault_create(s->dir, s->pw, s->otp, s->rec, &v); SetCursor(k);
        if (r == V_OK) { lstrcpynW(backupDir, s->bk, P); set_put(L"backup", backupDir); opened(v); } else warn(NULL, vault_why(r));
    }
    wipe(s, sizeof *s); free(s);
}
static void do_existing(void) {
    wchar_t p[P], q[P + 20]; if (!pick_folder(hmain, L"Pick the vault or backup folder", p)) return;
    if (!vault_exists(p)) { warn(NULL, L"There is no vault in that folder. Pick the folder that has \"vault.key\" in it."); return; }
    swprintf(q, P + 20, L"%ls\\READ ME.txt", p); int bk = GetFileAttributesW(q) != INVALID_FILE_ATTRIBUTES || in_cloud(p);
    if (bk) {
        static const wchar_t *b[] = { L"Restore it to this PC\nCopies it to a new vault folder and keeps this one as the backup.", L"Use it where it is" }; int r = choose(L"This looks like a backup", p, b, 2, NULL); if (r < 0) return;
        if (r == 0) {
            Setup *s = calloc(1, sizeof *s); if (!s) return; default_dirs(s); wchar_t from[P + 4], to[P + 4]; swprintf(from, P + 4, L"%ls\\*", p); lstrcpyW(to, s->dir); from[lstrlenW(from) + 1] = 0; to[lstrlenW(to) + 1] = 0; free(s);
            SHFILEOPSTRUCTW f = { hmain, FO_COPY, from, to, FOF_NOCONFIRMMKDIR | FOF_NOCONFIRMATION, FALSE, NULL, NULL }; if (SHFileOperationW(&f) || f.fAnyOperationsAborted || !vault_exists(to)) { warn(NULL, L"The backup could not be copied completely. Check the free disk space."); return; }
            swprintf(q, P + 20, L"%ls\\READ ME.txt", to); DeleteFileW(q); lstrcpynW(backupDir, p, P); lstrcpynW(p, to, P);
        } else backupDir[0] = 0;
    } else backupDir[0] = 0;
    set_put(L"backup", backupDir); lstrcpynW(vaultDir, p, P); set_put(L"vault", vaultDir); go(S_LOCKED);
}
static void do_setting(int id) {
    Setup *s = calloc(1, sizeof *s); if (!s || !vlt) { free(s); return; } int ok = 0;
    if (id == IDM_PASSWORD) { if (ask_pass(s, 0) && vlt) ok = vault_rekey(vlt, s->pw, NULL, NULL) ? 1 : -1; }
    else if (ask_pass(s, 2) && (id == IDM_NEWCODE ? ask_qr(s) : ask_rec(s)) && vlt) ok = vault_rekey(vlt, NULL, id == IDM_NEWCODE ? s->otp : NULL, id == IDM_NEWREC ? s->rec : NULL) ? 1 : -1;
    if (ok < 0) warn(NULL, L"The change could not be saved. Nothing was changed."); else if (ok) { bk_start(); MessageBoxW(hmain, id == IDM_PASSWORD ? L"The new password is set." : id == IDM_NEWCODE ? L"The new authenticator code is set. Delete the old BLCIT entry from your app." : L"The new recovery key is set. The old one no longer works, so destroy it.", L"BLCIT", MB_OK | MB_ICONINFORMATION); }
    wipe(s, sizeof *s); free(s);
}
static void do_backupdir(void) {
    static const wchar_t *b[] = { L"Choose a folder", L"Turn the backup off\nThe copy that is already there is not deleted." }; wchar_t p[P]; int r = choose(L"Encrypted backup", backupDir[0] ? backupDir : L"The backup is off.", b, backupDir[0] ? 2 : 1, NULL); if (r < 0 || !vlt || vj) return;
    if (r == 0) {
        if (!pick_folder(hmain, L"Where should the encrypted backup go?", p) || !vlt) return;
        if (!vault_exists(p) && lstrcmpiW(PathFindFileNameW(p), L"BLCIT Backup")) PathAppendW(p, L"BLCIT Backup");
        if (inside(p, vaultDir) || inside(vaultDir, p)) { warn(NULL, L"The backup folder must be separate from the vault folder."); return; }
    } else p[0] = 0;
    bk_stop(); lstrcpynW(backupDir, p, P); set_put(L"backup", backupDir); bk_start();
}

/* ---------- main window ---------- */
static void fonts(void) {
    HFONT a = font, b = big, c = title; font = CreateFontW(-dpi(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); big = CreateFontW(-dpi(15), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); title = CreateFontW(-dpi(36), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HWND s[] = { hlist, hsearch, hstat, hback, hlock, hL1, hL2, hname }; for (int i = 0; i < 8; i++) SendMessageW(s[i], WM_SETFONT, (WPARAM)font, TRUE);
    for (int i = 0; i < 9; i++) SendMessageW(hbtn[i], WM_SETFONT, (WPARAM)font, TRUE);
    HWND l[] = { hSub, hPass, hCode, hGo, hAlt }; for (int i = 0; i < 5; i++) SendMessageW(l[i], WM_SETFONT, (WPARAM)big, TRUE);
    SendMessageW(hTitle, WM_SETFONT, (WPARAM)title, TRUE); if (hgrid) { grid_font(); text_font(); } if (a) DeleteObject(a);
    if (b) DeleteObject(b);
    if (c) DeleteObject(c);
}
static HWND child(const wchar_t *cls, const wchar_t *t, DWORD st, int id, DWORD ex) { return CreateWindowExW(ex, cls, t, WS_CHILD | st, 0, 0, 0, 0, hmain, (HMENU)(INT_PTR)id, hin, NULL); }
static void create_all(void) {
    static const struct { const wchar_t *t; int id; } b[9] = { { L"Add files", IDM_ADD }, { L"New text file", IDM_NEWTXT }, { L"Open", IDM_OPEN }, { L"Export", IDM_OUT }, { L"Compress", IDM_ZIP }, { L"Extract", IDM_UNZIP }, { L"Rename", IDM_RENAME }, { L"Delete", IDM_DELETE }, { L"Stop", IDM_CANCEL } };
    static const struct { const wchar_t *t; int w, f; } col[5] = { { L"Name", 380, LVCFMT_LEFT }, { L"Folder", 220, LVCFMT_LEFT }, { L"Type", 130, LVCFMT_LEFT }, { L"Size", 100, LVCFMT_RIGHT }, { L"Added", 150, LVCFMT_LEFT } };
    hTitle = child(L"STATIC", L"BLCIT", SS_CENTER, 0, 0); hSub = child(L"STATIC", L"", SS_CENTER, 0, 0); hL1 = child(L"STATIC", L"Password", 0, 0, 0); hPass = child(L"EDIT", L"", WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL, IDC_PASS, WS_EX_CLIENTEDGE);
    hL2 = child(L"STATIC", L"Code from your authenticator app", 0, 0, 0); hCode = child(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, IDC_CODE, WS_EX_CLIENTEDGE); hGo = child(L"BUTTON", L"", WS_TABSTOP | BS_DEFPUSHBUTTON, IDC_UNLOCK, 0); hAlt = child(L"BUTTON", L"", WS_TABSTOP, IDC_FORGOT, 0);
    SendMessageW(hPass, EM_SETLIMITTEXT, 250, 0); SendMessageW(hCode, EM_SETLIMITTEXT, 7, 0);
    for (int i = 0; i < 9; i++) hbtn[i] = child(L"BUTTON", b[i].t, WS_TABSTOP, b[i].id, 0);
    hsearch = child(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, IDC_SEARCH, WS_EX_CLIENTEDGE); SendMessageW(hsearch, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search names (Ctrl+F)"); SendMessageW(hsearch, EM_SETLIMITTEXT, 190, 0);
    hlock = child(L"BUTTON", L"Lock", WS_TABSTOP, IDM_LOCK, 0); hback = child(L"BUTTON", L"\x2190 Files", WS_TABSTOP, IDM_BACK, 0); hname = child(L"STATIC", L"", SS_ENDELLIPSIS | SS_NOPREFIX, 0, 0);
    hlist = child(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS, IDC_FILES, 0); ListView_SetExtendedListViewStyle(hlist, LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT); SetWindowTheme(hlist, L"Explorer", NULL);
    SHFILEINFOW s = {0}; HIMAGELIST im = (HIMAGELIST)SHGetFileInfoW(L"x", FILE_ATTRIBUTE_NORMAL, &s, sizeof s, SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON); ListView_SetImageList(hlist, im, LVSIL_SMALL);
    for (int i = 0; i < 5; i++) { LVCOLUMNW c = { .mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT, .fmt = col[i].f, .cx = dpi(col[i].w), .pszText = (wchar_t *)col[i].t }; SendMessageW(hlist, LVM_INSERTCOLUMNW, i, (LPARAM)&c); }
    hstat = child(STATUSCLASSNAMEW, L"", SBARS_SIZEGRIP, 0, 0); hprog = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD, 0, 0, 0, 0, hstat, NULL, hin, NULL); SendMessageW(hprog, PBM_SETRANGE32, 0, 1000);
    fonts(); hgrid = grid_create(hmain); htext = text_create(hmain); himg = img_create(hmain);
}
static void cell(NMLVDISPINFOW *d) {
    LVITEMW *it = &d->item; if (it->iItem < 0 || it->iItem >= nview) return; Row *r = &row[view[it->iItem]];
    if (it->mask & LVIF_IMAGE) it->iImage = r->icon;
    if (!(it->mask & LVIF_TEXT) || !it->cchTextMax) return;
    switch (it->iSubItem) {
    case 0: lstrcpynW(it->pszText, r->base, it->cchTextMax); break; case 1: lstrcpynW(it->pszText, r->name, r->fl + 1 < it->cchTextMax ? r->fl + 1 : it->cchTextMax); break;
    case 2: lstrcpynW(it->pszText, type_text(r), it->cchTextMax); break; case 3: lstrcpynW(it->pszText, size_text(r->size), it->cchTextMax); break;
    case 4: { FILETIME f = { (DWORD)r->added, (DWORD)(r->added >> 32) }; SYSTEMTIME u, s; FileTimeToSystemTime(&f, &u); SystemTimeToTzSpecificLocalTime(NULL, &u, &s); swprintf(it->pszText, it->cchTextMax, L"%04d-%02d-%02d %02d:%02d", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute); break; }
    }
}
static LRESULT notify(NMHDR *h) {
    if (h->hwndFrom == hstat && (h->code == NM_CLICK || h->code == NM_DBLCLK) && ((NMMOUSE *)h)->dwItemSpec == 2 && bkErr[0]) { warn(NULL, bkErr); return 0; }
    if (h->hwndFrom != hlist) return 0;
    switch (h->code) {
    case LVN_GETDISPINFOW: cell((NMLVDISPINFOW *)h); break;
    case LVN_COLUMNCLICK: { int c = ((NMLISTVIEW *)h)->iSubItem; if (c == sortCol) sortDesc = !sortDesc; else { sortCol = c; sortDesc = c >= 3; } list_show(); break; }
    case LVN_ITEMCHANGED: case LVN_ODSTATECHANGED: buttons(); break;
    case NM_DBLCLK: case NM_RETURN: do_open(0); break;
    case LVN_GETEMPTYMARKUP: { NMLVEMPTYMARKUP *e = (NMLVEMPTYMARKUP *)h; e->dwFlags = EMF_CENTERED; lstrcpynW(e->szMarkup, nrow ? L"No file matches your search." : L"Drag files or folders here to encrypt them.", L_MAX_URL_LENGTH); return TRUE; }
    }
    return 0;
}
static void command(int id) {
    HWND fo = GetFocus(); wchar_t cls[16] = L""; if (fo) GetClassNameW(fo, cls, 16);
    if (!vlt) { if (id == IDC_UNLOCK) { if (state == S_WELCOME) do_create(); else do_unlock(); } else if (id == IDC_FORGOT) { if (state == S_WELCOME) do_existing(); else do_recover(); } return; }
    switch (id) {
    case IDM_LOCK: lock_soon(); return; case IDM_EXIT: SendMessageW(hmain, WM_CLOSE, 0, 0); return; case IDM_BACK: leave_view(); return; case IDM_NEWTXT: do_newtext(); return;
    case IDM_PASSWORD: case IDM_NEWCODE: case IDM_NEWREC: do_setting(id); return; case IDM_BACKUPDIR: do_backupdir(); return; case IDM_SHOWDIR: ShellExecuteW(hmain, NULL, vaultDir, NULL, NULL, SW_SHOW); return;
    case IDM_BACKUPNOW: if (backupDir[0]) bk_start(); else do_backupdir(); return;
    case IDM_ABOUT: MessageBoxW(hmain, L"BLCIT 1.0.0\n\nAn encrypted vault with table, text, picture and zip tools inside. AES-256-GCM, with keys made by scrypt.\n\nMIT licence. github.com/joherasys/BLCIT", L"About BLCIT", MB_OK); return;
    }
    if (state == S_GRID) { if (id >= IDM_EXPORT && id <= IDM_DPIPE) { if (id == IDM_CANCEL && !grid_busy()) leave_view(); else grid_command(id); } return; }
    if (state == S_TEXT) { if (id == IDM_CANCEL) leave_view(); else text_command(id); return; }
    if (state == S_IMG) { if (id == IDM_CANCEL) leave_view(); else img_command(id); return; }
    switch (id) {
    case IDM_ADD: do_add(); break; case IDM_OPEN: do_open(0); break; case IDM_OPENTXT: do_open(1); break; case IDM_OUT: do_export(); break; case IDM_ZIP: do_zip(); break; case IDM_UNZIP: do_unzip(); break; case IDM_RENAME: do_rename(); break;
    case IDM_DELETE: if (fo == hlist || GetKeyState(VK_DELETE) >= 0) do_delete(); break;
    case IDM_CANCEL: if (vj) { InterlockedExchange(&vpr.cancel, 1); say(L"Stopping..."); } else if (GetWindowTextLengthW(hsearch)) { SetWindowTextW(hsearch, L""); SetFocus(hlist); } break;
    case IDM_FIND: SetFocus(hsearch); SendMessageW(hsearch, EM_SETSEL, 0, -1); break; case IDM_COPY: if (fo == hsearch) SendMessageW(fo, WM_COPY, 0, 0); break;
    case IDM_SELALL: if (fo == hsearch) SendMessageW(fo, EM_SETSEL, 0, -1); else ListView_SetItemState(hlist, -1, LVIS_SELECTED, LVIS_SELECTED); break;
    }
}
static void menu_state(HMENU k) {
    int f = state == S_FILES, n = f ? ListView_GetSelectedCount(hlist) : 0, t = state == S_TEXT; Row *r = n == 1 ? focused() : NULL;
#define EN(id, c) EnableMenuItem(k, id, (c) ? MF_ENABLED : MF_GRAYED)
    grid_menu(k); if (state != S_GRID) { for (int i = IDM_EXPORT; i <= IDM_DPIPE; i++) EN(i, 0); }
    EN(IDM_ADD, f && !vj); EN(IDM_OPEN, n == 1); EN(IDM_OPENTXT, n == 1); EN(IDM_OUT, n && !vj); EN(IDM_ZIP, n && !vj); EN(IDM_UNZIP, r && archive_kind(r->name) && !vj); EN(IDM_RENAME, n == 1 && !vj); EN(IDM_DELETE, n && !vj); EN(IDM_BACK, state > S_FILES);
    EN(IDM_FIND, state != S_IMG); EN(IDM_SAVE, t); EN(IDM_WRAP, t); EN(IDM_NEXT, t || state == S_GRID); EN(IDM_PREV, t || state == S_GRID); EN(IDM_COPY, t || state == S_GRID); EN(IDM_SELALL, f || t); EN(IDM_FIT, state == S_IMG); if (vj && f) EN(IDM_CANCEL, 1);
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: hmain = h; create_all(); DragAcceptFiles(h, TRUE); WTSRegisterSessionNotification(h, NOTIFY_FOR_THIS_SESSION); SetTimer(h, 1, 250, NULL); return 0;
    case WM_SIZE: if (w != SIZE_MINIMIZED && state >= 0) layout(); return 0;
    case WM_DPICHANGED: { RECT *r = (RECT *)l; fonts(); SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); layout(); return 0; }
    case WM_GETMINMAXINFO: if (hmain) { ((MINMAXINFO *)l)->ptMinTrackSize.x = dpi(1060); ((MINMAXINFO *)l)->ptMinTrackSize.y = dpi(440); } return 0;
    case WM_ERASEBKGND: { RECT r; GetClientRect(h, &r); FillRect((HDC)w, &r, GetSysColorBrush(state <= S_LOCKED ? COLOR_WINDOW : COLOR_BTNFACE)); return 1; }
    case WM_CTLCOLORSTATIC: if (state <= S_LOCKED) { SetBkColor((HDC)w, GetSysColor(COLOR_WINDOW)); if ((HWND)l == hTitle) SetTextColor((HDC)w, RGB(24, 74, 140)); return (LRESULT)GetSysColorBrush(COLOR_WINDOW); } break;
    case WM_SETFOCUS: if (state >= 0) SetFocus(state == S_WELCOME ? hGo : state == S_LOCKED ? hPass : state == S_FILES ? hlist : state == S_GRID ? hgrid : state == S_TEXT ? htext : himg); return 0;
    case WM_NOTIFY: return notify((NMHDR *)l);
    case WM_COMMAND: if (l && LOWORD(w) == IDC_SEARCH) { if (HIWORD(w) == EN_CHANGE && vlt) { list_show(); buttons(); } return 0; } if (l && (LOWORD(w) == IDC_PASS || LOWORD(w) == IDC_CODE)) return 0; if (!l || HIWORD(w) == BN_CLICKED) command(LOWORD(w)); return 0;
    case WM_CONTEXTMENU: if ((HWND)w == hlist && focused()) { POINT p = { (short)LOWORD(l), (short)HIWORD(l) }; if (p.x == -1 && p.y == -1) { RECT r; GetWindowRect(hlist, &r); p.x = r.left + dpi(40); p.y = r.top + dpi(40); } HMENU k = LoadMenuW(hin, MAKEINTRESOURCEW(3)); TrackPopupMenu(GetSubMenu(k, 0), TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL); DestroyMenu(k); return 0; } break;
    case WM_INITMENUPOPUP: if (!HIWORD(l)) menu_state((HMENU)w); return 0;
    case WM_DROPFILES: if (state > S_FILES && !leave_view()) { DragFinish((HDROP)w); return 0; } do_drop((HDROP)w); return 0;
    case WM_TIMER:
        if (vj && vpr.total > 0) SendMessageW(hprog, PBM_SETPOS, (WPARAM)(vpr.done * 1000 / vpr.total), 0);
        if (vj || (state == S_GRID && grid_busy())) lastInput = GetTickCount64();
        if (vlt && !wantLock && GetTickCount64() - lastInput > (u64)idleMs) lock_soon(); else if (wantLock) EnumThreadWindows(GetCurrentThreadId(), close_dialog, 0);
        return 0;
    case WM_LIST: list_load(); return 0;
    case WM_VDONE: if ((VJob *)l == vj) vj_done((VJob *)l); return 0;
    case WM_BKDONE: bk_done((int)w); return 0;
    case WM_WTSSESSION_CHANGE: if (w == WTS_SESSION_LOCK || w == WTS_SESSION_LOGOFF || w == WTS_CONSOLE_DISCONNECT || w == WTS_REMOTE_DISCONNECT) lock_soon(); return 0;
    case WM_POWERBROADCAST: if (w == PBT_APMSUSPEND) lock_soon(); return TRUE;
    case WM_ENDSESSION: if (w && vlt) do_lock(); return 0;
    case WM_CLOSE:
        if (vlt && !leave_view()) return 0;
        if (vj) { static const wchar_t *b[] = { L"Stop and close\nFiles that are already in the vault stay there." }; if (choose(L"BLCIT is still working", note, b, 1, NULL) != 0) return 0; }
        ShowWindow(h, SW_HIDE); do_lock(); DestroyWindow(h); return 0;
    case WM_DESTROY: WTSUnRegisterSessionNotification(h); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static LRESULT CALLBACK watch(int c, WPARAM w, LPARAM l) {               /* notices real use, also while a dialog is open */
    MSG *m = (MSG *)l;
    if (c >= 0 && w == PM_REMOVE) {
        if ((m->message >= WM_KEYFIRST && m->message <= WM_KEYLAST) || (m->message > WM_MOUSEMOVE && m->message <= WM_MOUSELAST) || (m->message > WM_NCMOUSEMOVE && m->message <= WM_NCXBUTTONDBLCLK)) lastInput = GetTickCount64();
        else if ((m->message == WM_MOUSEMOVE || m->message == WM_NCMOUSEMOVE) && (m->pt.x != lastMouse.x || m->pt.y != lastMouse.y)) { lastMouse = m->pt; lastInput = GetTickCount64(); }
    }
    return CallNextHookEx(NULL, c, w, l);
}
/* Keeps every window of the app (dialogs, menus and tips too) out of screenshots, recordings and screen sharing. */
static LRESULT CALLBACK hide(int c, WPARAM w, LPARAM l) {
    CWPRETSTRUCT *m = (CWPRETSTRUCT *)l; HWND h = NULL; DWORD a = 0;
    if (c >= 0 && m->message == WM_ENTERIDLE && m->wParam == MSGF_MENU) h = (HWND)m->lParam;              /* an open menu */
    else if (c >= 0 && (m->message == WM_CREATE || m->message == WM_INITDIALOG || m->message == WM_SHOWWINDOW || m->message == WM_WINDOWPOSCHANGED) && GetAncestor(m->hwnd, GA_ROOT) == m->hwnd) h = m->hwnd;
    if (h && (!GetWindowDisplayAffinity(h, &a) || !a) && !SetWindowDisplayAffinity(h, WDA_EXCLUDEFROMCAPTURE)) SetWindowDisplayAffinity(h, WDA_MONITOR);
    return CallNextHookEx(NULL, c, w, l);
}
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE hp, PWSTR cmd, int show) {
    (void)hp; (void)cmd; hin = hi; SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32); WerSetFlags(WER_FAULT_REPORTING_FLAG_NOHEAP);        /* crash reports must not carry decrypted data */
    if (FAILED(OleInitialize(NULL)) || !crypto_init()) { MessageBoxW(NULL, L"Windows encryption could not be started.", L"BLCIT", MB_OK | MB_ICONERROR); return 1; }
    INITCOMMONCONTROLSEX ic = { sizeof ic, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES }; InitCommonControlsEx(&ic); InitializeCriticalSection(&bkLock); settings_init(); temp_clean();
    WNDCLASSEXW wc = { .cbSize = sizeof wc, .lpfnWndProc = proc, .hInstance = hi, .hCursor = LoadCursor(NULL, IDC_ARROW), .hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1)), .hIconSm = LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0), .lpszClassName = L"BLCIT" }; RegisterClassExW(&wc);
#ifndef BLCIT_CAPTURE                                                    /* only the test build can be photographed */
    SetWindowsHookExW(WH_CALLWNDPROCRET, hide, NULL, GetCurrentThreadId());
#else
    (void)hide;
#endif
    UINT d = GetDpiForSystem(); CreateWindowExW(0, L"BLCIT", L"BLCIT", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1160, d, 96), MulDiv(700, d, 96), NULL, NULL, hi, NULL); if (!hmain) return 1;
    go(vaultDir[0] && vault_exists(vaultDir) ? S_LOCKED : S_WELCOME); ShowWindow(hmain, show); SetWindowsHookExW(WH_GETMESSAGE, watch, NULL, GetCurrentThreadId());
    if (vaultDir[0] && state == S_WELCOME) { wchar_t t[P + 200]; swprintf(t, P + 200, L"Your vault was not found at:\n%ls\n\nIf it was moved, or you want to restore a backup, choose \"Open an existing vault\".", vaultDir); warn(NULL, t); }
    HACCEL ha = LoadAcceleratorsW(hi, MAKEINTRESOURCEW(1)); MSG q;
    while (GetMessageW(&q, NULL, 0, 0) > 0) {
        if (!wantLock) {
            if (state == S_GRID && grid_key(&q)) goto next;
            if (state == S_TEXT && text_key(&q)) goto next;
            if (state == S_FILES && q.message == WM_KEYDOWN && q.wParam == VK_RETURN && q.hwnd == hlist) { TranslateMessage(&q); DispatchMessageW(&q); goto next; }
            if (state == S_FILES && q.message == WM_KEYDOWN && q.wParam == VK_DELETE && q.hwnd == hlist) { command(IDM_DELETE); goto next; }
            if (vlt && TranslateAcceleratorW(hmain, ha, &q)) goto next;
        }
        if (IsDialogMessageW(hmain, &q)) goto next;
        TranslateMessage(&q); DispatchMessageW(&q);
next:   if (wantLock) do_lock();
    }
    ExitProcess(0);
}
