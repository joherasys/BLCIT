/* The table view: the CSVIT and JSNIT window, reading from the vault. All file work happens on background threads. */
#include "app.h"
#include "core.h"
#include "xlsx.h"
#include "json.h"
#include "resource.h"
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WM_OPENED   (WM_APP + 1)
#define WM_JOBDONE  (WM_APP + 2)
#define WM_ROWS     (WM_APP + 3)
#define WM_BOOK     (WM_APP + 4)
#define WM_PICK     (WM_APP + 5)
#define PAGE_ROWS   100000000ull      /* most rows a Windows list can hold */
#define SLOTS 512
#define MAXCOND 4

enum { J_OPEN, J_VIEW, J_SEARCH, J_TOTALS, J_EXPORT };
typedef struct {
    int type, ok, dir;
    Csv *c;
    File *file; wchar_t name[600]; int kind; Wr *w;
    int delim, quotes, header, sheet; void *x;    /* open */
    Cond k[MAXCOND]; int nk, any, refilter;       /* view, search */
    int col, desc;
    u64 *bits; u64 count; u32 *order;
    SortInfo si; Totals t;
} Job;

static HWND hw, hlist, hfind, hcol, hsheet, hstat, hstrip, hbtn[5];
static Csv *C;
static void *X; static int curSheet, kind;       /* the open workbook or JSON file, if any */
static File *curFile; static wchar_t curName[600]; static int closing;
static Job *job; static HANDLE jobThread; static Prog pr, chk;
static int colsReady, clickCol = -1; static u64 clickIdx;
static int optDelim, optQuotes = 1, optHeader = 1;
static struct { u64 *bits; u32 *order; u64 n, base; int col, desc, nk, any; Cond k[MAXCOND]; } V = { .col = -1 };
static struct { u64 *bits; u64 count; char val[1024]; int len, col; } F;
static wchar_t note[600];
static Buf scratch;
static Io *uih;

static int book_count(void *x) { return kind == G_JSON ? json_count(x) : xlsx_count(x); }
static const wchar_t *book_name(void *x, int i) { return kind == G_JSON ? json_name(x, i) : xlsx_name(x, i); }
static int book_hidden(void *x, int i) { return kind == G_XLSX && xlsx_hidden(x, i); }

/* ---------- text helpers ---------- */
static const wchar_t *num(u64 v) {
    static wchar_t b[8][32]; static int k; wchar_t *p = b[k = (k + 1) & 7] + 31; int i = 0;
    *p = 0;
    do { if (i && i % 3 == 0) *--p = ','; *--p = L'0' + v % 10; v /= 10; i++; } while (v);
    return p;
}
static int to_wide(const char *p, int n, wchar_t *o, int cap) {      /* cap includes the terminator */
    if (n > cap - 1) { n = cap - 1; while (n > 0 && ((u8)p[n] & 0xC0) == 0x80 && n > cap - 5) n--; }
    int k = n ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, n, o, cap - 1) : 0;
    if (n && !k) k = MultiByteToWideChar(CP_ACP, 0, p, n, o, cap - 1);
    o[k] = 0; return k;
}
static int from_wide(const wchar_t *w, char *o, int cap) {
    int n = WideCharToMultiByte(C && C->ansi ? CP_ACP : CP_UTF8, 0, w, -1, o, cap, NULL, NULL);
    return n > 0 ? n - 1 : 0;
}
static void say(const wchar_t *s) { lstrcpynW(note, s, 600); SendMessageW(hstat, SB_SETTEXTW, 0, (LPARAM)note); }
static void warn(const wchar_t *s) { MessageBoxW(hw, s, L"BLCIT", MB_OK | MB_ICONWARNING); }
static u32 view_row(u64 i) { return V.order ? V.order[i] : (u32)(i + (C->header ? 1 : 0)); }
static u64 total_rows(void) { u64 n = csv_visible(C), h = C->header ? 1 : 0; return n > h ? n - h : 0; }

/* ---------- block cache, filled by one fetch thread ---------- */
static struct { Block *b; u64 k, stamp; } slot[SLOTS];
static u64 want[256]; static int nwant, last;
static u64 cacheBytes, inflight = ~0ull; static volatile LONG fetchStop, posted;
static CRITICAL_SECTION lk; static CONDITION_VARIABLE cv; static HANDLE fetchThread;

static Block *cached(u64 k) {
    int i = last;
    if (!slot[i].b || slot[i].k != k) for (i = 0; i < SLOTS && !(slot[i].b && slot[i].k == k); i++);
    if (i == SLOTS) return NULL;
    last = i; slot[i].stamp = GetTickCount64();
    return slot[i].b;
}
static void drop(int i) { cacheBytes -= slot[i].b->bytes; block_free(slot[i].b); slot[i].b = NULL; }
static void request(u64 k) {
    if (k == inflight) return;
    for (int i = 0; i < nwant; i++) if (want[i] == k) return;
    if (nwant == 256) { memmove(want, want + 1, 255 * sizeof *want); nwant--; }
    want[nwant++] = k;
    WakeConditionVariable(&cv);
}
static DWORD WINAPI fetcher(void *arg) {
    Csv *c = arg; Io *h = csv_handle(c);
    EnterCriticalSection(&lk);
    while (!fetchStop) {
        if (!nwant) { SleepConditionVariableCS(&cv, &lk, INFINITE); continue; }
        u64 k = want[--nwant]; inflight = k;                          /* newest first */
        LeaveCriticalSection(&lk);
        Block *b = block_load(c, h, k);
        if (!b) b = calloc(1, sizeof *b);                             /* shown as unreadable */
        EnterCriticalSection(&lk);
        inflight = ~0ull;
        if (!b) continue;
        u64 now = GetTickCount64(); int free_ = -1;
        for (;;) {
            int old = -1; free_ = -1;
            for (int i = 0; i < SLOTS; i++) {
                if (!slot[i].b) free_ = i;
                else if (old < 0 || slot[i].stamp < slot[old].stamp) old = i;
            }
            if (old < 0 || (free_ >= 0 && (cacheBytes + b->bytes < (200u << 20) || slot[old].stamp + 2000 > now))) break;
            drop(old);
        }
        slot[free_].b = b; slot[free_].k = k; slot[free_].stamp = now; cacheBytes += b->bytes;
        if (!InterlockedExchange(&posted, 1)) PostMessageW(hw, WM_ROWS, 0, 0);
    }
    LeaveCriticalSection(&lk);
    io_close(h);
    return 0;
}
static void fetch_stop(void) {
    if (!fetchThread) return;
    EnterCriticalSection(&lk); fetchStop = 1; nwant = 0; LeaveCriticalSection(&lk);
    WakeConditionVariable(&cv);
    WaitForSingleObject(fetchThread, INFINITE); CloseHandle(fetchThread); fetchThread = NULL;
    for (int i = 0; i < SLOTS; i++) if (slot[i].b) drop(i);
    fetchStop = 0;
}
static void cell_wide(const char *p, u32 n, int col, wchar_t *o, int cap) {
    const char *e = p + n; Field f; u32 m; o[0] = 0;
    for (int i = 0; next_field(C, &p, e, &f); i++) if (i == col) {
        if (f.raw && f.n > 8192) f.n = 8192;
        const char *t = field_text(&f, &scratch, &m);
        to_wide(t, m > 8192 ? 8192 : m, o, cap);
        for (; *o; o++) if (*o < 32) *o = ' ';
        return;
    }
}
/* Direct read for one row (copy, details). Returns a block to free. */
static Block *read_row(u32 row, const char **p, u32 *n) {
    Block *b = block_load(C, uih, row / BLOCK_ROWS);
    if (b && !row_of_block(C, b, row % BLOCK_ROWS, p, n)) { block_free(b); b = NULL; }
    return b;
}

/* ---------- view ---------- */
static void update_status(void) {
    wchar_t t[200] = L"";
    if (C) {
        if (V.nk) swprintf(t, 200, L"%ls of %ls rows", num(V.n), num(total_rows()));
        else swprintf(t, 200, L"%ls rows", num(total_rows()));
        if (V.n > PAGE_ROWS) { size_t l = wcslen(t); swprintf(t + l, 200 - l, L" (from %ls)", num(V.base + 1)); }
    }
    SendMessageW(hstat, SB_SETTEXTW, 1, (LPARAM)t);
}
static void set_count(int keep) {
    u64 n = V.n > V.base ? V.n - V.base : 0; if (n > PAGE_ROWS) n = PAGE_ROWS;
    SendMessageW(hlist, LVM_SETITEMCOUNT, (WPARAM)n, keep ? LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL : 0);
    if (!keep) InvalidateRect(hlist, NULL, FALSE);
    update_status();
}
static void show_index(u64 i) {
    u64 b = i / PAGE_ROWS * PAGE_ROWS;
    if (b != V.base) { V.base = b; set_count(0); }
    int k = (int)(i - b);
    ListView_SetItemState(hlist, -1, 0, LVIS_SELECTED);
    ListView_SetItemState(hlist, k, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetSelectionMark(hlist, k);
    ListView_EnsureVisible(hlist, k, FALSE);
}
static u64 cur_index(void) { int i = ListView_GetNextItem(hlist, -1, LVNI_FOCUSED); return i < 0 ? 0 : V.base + i; }

/* With hundreds of columns every header change is slow, so touch only the two that changed. */
static int arrowCol = -1;
static void arrow_set(int col, int dir) {
    HWND h = ListView_GetHeader(hlist); HDITEMW it = { .mask = HDI_FORMAT };
    if (col < 0 || !SendMessageW(h, HDM_GETITEMW, col + 1, (LPARAM)&it)) return;
    it.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN); it.fmt |= dir;
    SendMessageW(h, HDM_SETITEMW, col + 1, (LPARAM)&it);
}
static void arrows(void) {
    if (arrowCol != V.col) arrow_set(arrowCol, 0);
    arrow_set(V.col, V.desc ? HDF_SORTDOWN : HDF_SORTUP); arrowCol = V.col;
}
static void redraw(int on) {
    HWND h = ListView_GetHeader(hlist);
    SendMessageW(hlist, WM_SETREDRAW, on, 0); SendMessageW(h, WM_SETREDRAW, on, 0); SendMessageW(hcol, WM_SETREDRAW, on, 0);
    if (on) { InvalidateRect(h, NULL, TRUE); InvalidateRect(hlist, NULL, TRUE); InvalidateRect(hcol, NULL, TRUE); }
}
static void drop_columns(void) {
    for (int i = Header_GetItemCount(ListView_GetHeader(hlist)); i-- > 0;) ListView_DeleteColumn(hlist, i);
    arrowCol = -1;
}

static void col_name(int i, wchar_t *o, int cap) {
    LVCOLUMNW c = { .mask = LVCF_TEXT, .pszText = o, .cchTextMax = cap }; o[0] = 0;
    SendMessageW(hlist, LVM_GETCOLUMNW, i + 1, (LPARAM)&c);
}
static void build_columns(void) {
    Block *b = block_load(C, uih, 0);
    if (!b) return;
    int n = C->ncols > MAX_COLS ? MAX_COLS : C->ncols; wchar_t t[260], name[260];
    SendMessageW(hlist, LVM_SETITEMCOUNT, 0, 0);
    redraw(0); drop_columns();
    LVCOLUMNW c = { .mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM, .cx = dpi(90), .pszText = L"Row" };
    SendMessageW(hlist, LVM_INSERTCOLUMNW, 0, (LPARAM)&c);
    SendMessageW(hcol, CB_RESETCONTENT, 0, 0);
    SendMessageW(hcol, CB_ADDSTRING, 0, (LPARAM)L"All columns");
    for (int i = 0; i < n; i++) {
        const char *p; u32 m; t[0] = 0;
        if (C->header && row_of_block(C, b, 0, &p, &m)) cell_wide(p, m, i, t, 200);
        if (!t[0]) swprintf(t, 260, L"Column %d", i + 1);
        SendMessageW(hcol, CB_ADDSTRING, 0, (LPARAM)t);
        int w = ListView_GetStringWidth(hlist, t) + dpi(34);
        lstrcpynW(name, t, 260); int x;
        for (u32 r = C->header ? 1 : 0; r < b->n && r < 25; r++) {
            if (!row_of_block(C, b, r, &p, &m)) break;
            cell_wide(p, m, i, t, 260);
            if (t[0] && (x = ListView_GetStringWidth(hlist, t) + dpi(18)) > w) w = x;
        }
        c.pszText = name; c.iSubItem = i + 1; c.cx = w > dpi(320) ? dpi(320) : w;
        SendMessageW(hlist, LVM_INSERTCOLUMNW, i + 1, (LPARAM)&c);
    }
    SendMessageW(hcol, CB_SETCURSEL, 0, 0);
    redraw(1);
    block_free(b); colsReady = 1;
}

/* Later rows often hold longer values (ids, for example), so widen columns to fit the last ones too. */
static void widen_columns(void) {
    Block *b = C->ncp ? block_load(C, uih, (u64)C->ncp - 1) : NULL; const char *p; u32 m; wchar_t t[260];
    if (!b) return;
    int n = C->ncols > MAX_COLS ? MAX_COLS : C->ncols;
    redraw(0);
    for (int i = 0; i < n; i++) {
        int old = ListView_GetColumnWidth(hlist, i + 1), w = old, x;
        for (u32 r = b->n > 25 ? b->n - 25 : 0; r < b->n; r++) {
            if (!row_of_block(C, b, r, &p, &m)) break;
            cell_wide(p, m, i, t, 260);
            if (t[0] && (x = ListView_GetStringWidth(hlist, t) + dpi(18)) > w) w = x;
        }
        if (w > dpi(320)) w = dpi(320);
        if (w > old) ListView_SetColumnWidth(hlist, i + 1, w);
    }
    redraw(1);
    block_free(b);
}

/* ---------- jobs ---------- */
static DWORD WINAPI job_thread(void *arg) {
    Job *j = arg; vault_checks = &chk;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    switch (j->type) {
    case J_OPEN:
        if (j->kind == G_JSON) {
            if (!j->x) { if (!(j->x = json_open(j->file, j->name, &pr))) break; j->sheet = json_default(j->x); }
            j->c = json_begin(j->x, &pr);
        } else if (j->kind == G_XLSX) {
            if (!j->x) {
                int k = xlsx_probe(j->file);
                if (k != 1) {
                    pr.failed = 1;
                    lstrcpyW(pr.err, k == 2 ? L"This is an old Excel file (.xls), or one protected with a password. Export it, open it in Excel and save it as .xlsx without a password." : L"This does not look like an Excel file.");
                    break;
                }
                if (!(j->x = xlsx_open(j->file, &pr))) break;
                for (j->sheet = 0; j->sheet < xlsx_count(j->x) - 1 && xlsx_hidden(j->x, j->sheet); j->sheet++) {}
                if (xlsx_hidden(j->x, j->sheet)) j->sheet = 0;
            }
            j->c = xlsx_begin(j->x, j->header, &pr);
        } else j->c = csv_open(j->file, j->delim, j->quotes, j->header, &pr);
        if (j->x) SendMessageW(hw, WM_BOOK, j->sheet, (LPARAM)j->x);
        if (j->c) {
            SendMessageW(hw, WM_OPENED, 0, (LPARAM)j->c);
            j->ok = !j->x ? csv_index(j->c, &pr) : j->kind == G_JSON ? json_load(j->x, j->sheet, j->c, &pr) : xlsx_load(j->x, j->sheet, j->c, &pr);
        }
        break;
    case J_VIEW:
        j->ok = 1;
        if (j->refilter && j->nk) j->ok = csv_filter(j->c, j->k, j->nk, j->any, &pr, &j->bits, &j->count);
        if (j->ok && j->col >= 0) j->ok = (j->order = csv_sort(j->c, j->bits, j->count, j->col, j->desc, &pr, &j->si)) != NULL;
        else if (j->ok && j->bits && !(j->order = csv_order(j->c, j->bits, j->count))) { j->ok = 0; lstrcpyW(pr.err, L"Out of memory."); }
        break;
    case J_SEARCH: j->ok = csv_filter(j->c, j->k, 1, 0, &pr, &j->bits, &j->count); break;
    case J_TOTALS: j->ok = csv_totals(j->c, V.bits, j->col, &pr, &j->t); break;      /* V cannot change while a job runs */
    case J_EXPORT:
        j->ok = csv_export(j->c, V.bits, V.order, V.n, V.col >= 0, j->w, &pr);
        if (!j->ok) wr_drop(j->w);
        else if (!(j->ok = wr_done(j->w, j->name, 0, NULL, 1, NULL))) lstrcpyW(pr.err, L"Writing to the vault failed. The disk may be full.");
        break;
    }
    PostMessageW(hw, WM_JOBDONE, 0, (LPARAM)j);
    return 0;
}
static int busy(void) {
    if (job) { MessageBeep(MB_OK); say(L"Still working. Press Esc to stop the current task."); return 1; }
    return 0;
}
static Job *job_new(int type) { Job *j = calloc(1, sizeof *j); if (j) { j->type = type; j->c = C; j->col = -1; } else warn(L"Out of memory."); return j; }
static wchar_t doing[60]; static LONG64 wasDone, wasTotal; static int steps;
static void strip_ask(wchar_t *t, int cap, Prog **p) {
    const wchar_t *b = wcsrchr(curName, '/'); *p = chk.total > 0 && !pr.cancel ? &chk : &pr; int l = swprintf(t, cap, L"%ls %.300ls", *p == &chk ? L"Checking the saved rows of" : doing, b ? b + 1 : curName);
    if (job && job->type == J_OPEN && C && l > 0) swprintf(t + l, cap - l, L" (%ls rows so far)", num(total_rows()));
    if (*p == &pr) { LONG64 d = pr.done, n = pr.total; steps += d < wasDone || (wasTotal && n != wasTotal); wasDone = d; wasTotal = n; }
    if (job && job->type == J_VIEW && steps && l > 0) swprintf(t + l, cap - l, L", step %d", steps + 1);      /* sorting goes over the rows several times */
}
static void job_start(Job *j, const wchar_t *msg) {
    static const wchar_t *d[] = { L"Reading", L"Sorting", L"Searching", L"Adding up a column of", L"Saving rows of" };
    memset(&pr, 0, sizeof pr); memset(&chk, 0, sizeof chk); wasDone = wasTotal = steps = 0; lstrcpynW(doing, j->type == J_VIEW && j->refilter && j->nk ? L"Filtering" : d[j->type], 60);
    job = j; jobThread = CreateThread(NULL, 0, job_thread, j, 0, NULL);
    if (!jobThread) { job = NULL; free(j); warn(L"Windows could not start the task."); return; }
    say(msg);
    EnableWindow(hbtn[4], TRUE); strip_begin(hstrip); SetTimer(hw, 1, 100, NULL);
}
static void view_job(const Cond *k, int nk, int any, int refilter, int col, int desc) {
    Job *j = job_new(J_VIEW); if (!j) return;
    memcpy(j->k, k, sizeof j->k); j->nk = nk; j->any = any; j->refilter = refilter; j->col = col; j->desc = desc;
    if (!refilter && nk) { j->bits = V.bits; j->count = V.n; } else j->count = total_rows();
    job_start(j, refilter && nk ? L"Filtering..." : col >= 0 ? L"Sorting..." : L"Updating...");
}
static void clear_search(void) { free(F.bits); memset(&F, 0, sizeof F); }
/* Deleting a temporary file of several GB takes a second or more, so it happens off this thread. */
static DWORD WINAPI close_csv(void *c) { csv_close(c); return 0; }
static DWORD WINAPI close_xlsx(void *x) { xlsx_close(x); return 0; }
static DWORD WINAPI close_json(void *x) { json_close(x); return 0; }
static void close_later(LPTHREAD_START_ROUTINE f, void *p) {
    HANDLE t = p ? CreateThread(NULL, 0, f, p, 0, NULL) : NULL;
    if (t) CloseHandle(t); else if (p) f(p);
}
static void close_file(void) {
    fetch_stop();
    io_close(uih); uih = NULL;
    SendMessageW(hlist, LVM_SETITEMCOUNT, 0, 0);
    redraw(0); drop_columns(); redraw(1);
    SendMessageW(hcol, CB_RESETCONTENT, 0, 0);
    clear_search(); free(V.bits); free(V.order); memset(&V, 0, sizeof V); V.col = -1;
    close_later(close_csv, C); C = NULL; colsReady = 0;
    update_status();
}
static void layout(void);
static void close_book(void) {
    close_later(kind == G_JSON ? close_json : close_xlsx, X); X = NULL;
    SendMessageW(hsheet, CB_RESETCONTENT, 0, 0);
    if (GetWindowLongW(hsheet, GWL_STYLE) & WS_VISIBLE) { ShowWindow(hsheet, SW_HIDE); layout(); }
}
static void show_book(void *x, int sheet) {
    wchar_t t[300];
    curSheet = sheet;
    if (X != x) {
        X = x; SendMessageW(hsheet, CB_RESETCONTENT, 0, 0);
        for (int i = 0; i < book_count(x); i++) {
            swprintf(t, 300, L"%.200ls%ls", book_name(x, i), book_hidden(x, i) ? L" (hidden)" : L"");
            SendMessageW(hsheet, CB_ADDSTRING, 0, (LPARAM)t);
        }
        SendMessageW(hsheet, CB_SETDROPPEDWIDTH, dpi(420), 0);
        ShowWindow(hsheet, SW_SHOW); layout();
    }
    SendMessageW(hsheet, CB_SETCURSEL, sheet, 0);
}
static void load_sheet(int i) {
    if (!X || i < 0 || (C && i == curSheet)) return;
    if (busy()) { SendMessageW(hsheet, CB_SETCURSEL, curSheet, 0); return; }
    Job *j = job_new(J_OPEN); if (!j) return;
    j->x = X; j->sheet = i; j->header = kind == G_JSON || optHeader; j->kind = kind;
    close_file(); job_start(j, L"Loading the table...");
}
static void open_again(void) {
    if (busy()) return;
    Job *j = job_new(J_OPEN); if (!j) return;
    j->file = curFile; lstrcpynW(j->name, curName, 600); j->kind = kind;                  /* curFile outlives every job */
    j->delim = kind == G_LINES ? 1 : optDelim; j->quotes = kind != G_LINES && optQuotes; j->header = kind == G_JSON || (kind != G_LINES && optHeader);
    close_file(); close_book(); job_start(j, L"Opening...");
}
static void reopen(void) { if (C && !X && kind == G_CSV) open_again(); }
/* Changing the header row needs no reload: only the view starts again. */
static void toggle_header(void) {
    optHeader = !optHeader;
    if (!C || kind == G_JSON || kind == G_LINES) return;
    clear_search(); free(V.bits); free(V.order); memset(&V, 0, sizeof V); V.col = -1;
    C->header = optHeader; V.n = total_rows();
    build_columns(); widen_columns(); set_count(0);
    if (V.n) ListView_EnsureVisible(hlist, 0, FALSE);
    say(L"Ready");
}

static void find_step(int dir) {
    if (!F.bits) return;
    if (!V.n || !F.count) { say(L"No matches found."); return; }
    u64 at = cur_index(), i = at;
    for (u64 s = 0; s < V.n; s++) {
        int wrap = 0;
        if (dir > 0) { if (++i >= V.n) { i = 0; wrap = 1; } } else { if (!i) { i = V.n; wrap = 1; } i--; }
        (void)wrap;
        u32 r = view_row(i);
        if (F.bits[r >> 6] >> (r & 63) & 1) {
            wchar_t t[200]; u64 m = F.count;
            if (V.bits) { m = 0; for (LONG64 k = 0; k < C->ncp; k++) m += __builtin_popcountll(F.bits[k] & V.bits[k]); }
            swprintf(t, 200, L"%ls matching row%ls%ls", num(m), m == 1 ? L"" : L"s", dir > 0 ? (i <= at ? L" - continued from the top" : L"") : (i >= at ? L" - continued from the bottom" : L""));
            show_index(i); say(t); return;
        }
    }
    say(L"No matches in the rows shown.");
}
static void find(int dir) {
    if (!C || busy()) return;
    wchar_t w[512]; char v[1024]; Cond k;
    GetWindowTextW(hfind, w, 512);
    if (!w[0]) { SetFocus(hfind); return; }
    int n = from_wide(w, v, sizeof v), col = (int)SendMessageW(hcol, CB_GETCURSEL, 0, 0) - 1;
    cond_set(&k, col, OP_CONTAINS, v, n);
    if (F.bits && F.col == col && F.len == k.len && !memcmp(F.val, k.val, k.len)) { find_step(dir); return; }
    Job *j = job_new(J_SEARCH); if (!j) return;
    j->k[0] = k; j->dir = dir; job_start(j, L"Searching...");
}
static void job_done(Job *j) {
    wchar_t t[900];
    WaitForSingleObject(jobThread, INFINITE); CloseHandle(jobThread); jobThread = NULL; job = NULL;
    KillTimer(hw, 1); strip_end(hstrip); EnableWindow(hbtn[4], FALSE);
    if (!j->ok || closing) {
        if (closing) InterlockedExchange(&pr.cancel, 1);
        if (j->type == J_VIEW) free(j->order);
        int bq = j->type == J_OPEN && j->c && j->c->badQuote;
        if (j->type == J_VIEW && j->bits != V.bits) free(j->bits);
        if (j->type == J_SEARCH) free(j->bits);
        if (j->type == J_OPEN) { close_file(); if (!pr.cancel && kind == G_JSON) close_book(); }
        if (pr.cancel) say(X && !C ? L"Stopped. Choose a sheet to load it." : L"Stopped.");
        else if (bq && optQuotes && kind == G_CSV) {
            say(L"A quotation mark is never closed.");
            if (MessageBoxW(hw, L"This file has a quotation mark that is never closed, so the rows cannot be separated.\n\nOpen it again, treating quotation marks as ordinary text?", L"BLCIT", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) { optQuotes = 0; open_again(); }
        } else { say(L"The task did not finish."); warn(pr.err[0] ? pr.err : L"The task did not finish."); }
        free(j); return;
    }
    switch (j->type) {
    case J_OPEN:
        V.n = total_rows();
        if (!colsReady || Header_GetItemCount(ListView_GetHeader(hlist)) - 1 < (C->ncols < MAX_COLS ? C->ncols : MAX_COLS)) build_columns();
        if (colsReady) widen_columns();
        set_count(1); InvalidateRect(hlist, NULL, FALSE);
        if (C->ncols > MAX_COLS) { swprintf(t, 900, L"Showing the first %d of %ls columns. Double-click a row to see them all.", MAX_COLS, num(C->ncols)); say(t); }
        else say(V.n || C->nrows ? L"Ready" : X ? L"This sheet is empty" : L"This file is empty"); SetFocus(hlist);
        if (V.n) ListView_SetItemState(hlist, 0, LVIS_FOCUSED, LVIS_FOCUSED);
        if (kind == G_JSON && json_count(X) > 2) { swprintf(t, 900, L"Ready. This file has %d tables: choose one at the top left", json_count(X) - 1); say(t); }
        if (kind == G_JSON && json_note(X)[0]) { say(L"Part of this file could not be read"); warn(json_note(X)); }
        if (C->badQuote && kind == G_CSV) {
            swprintf(t, 900, L"A quotation mark in row %ls is never closed, so everything after it was read as one cell.\n\nOpen the file again, treating quotation marks as ordinary text?", num(C->badRow));
            if (MessageBoxW(hw, t, L"BLCIT", MB_OKCANCEL | MB_ICONWARNING) == IDOK) { optQuotes = 0; reopen(); }
        }
        break;
    case J_VIEW:
        if (j->bits != V.bits) free(V.bits);
        free(V.order);
        V.bits = j->bits; V.order = j->order; V.n = j->count; V.base = 0;
        V.col = j->col; V.desc = j->desc; V.nk = j->nk; V.any = j->any; memcpy(V.k, j->k, sizeof V.k);
        ListView_SetItemState(hlist, -1, 0, LVIS_SELECTED);
        set_count(0); arrows();
        if (V.n) ListView_EnsureVisible(hlist, 0, FALSE);
        if (V.col < 0) say(V.nk ? L"Filter applied" : L"Ready");
        else {
            if (!j->si.numeric) lstrcpyW(t, L"Sorted as text"); else lstrcpyW(t, L"Sorted as numbers");
            if (j->si.nonNumeric) swprintf(t, 900, L"Sorted as numbers. %ls cells are not numbers and are at the end", num(j->si.nonNumeric));
            if (j->si.compared) swprintf(t, 900, L"Sorted by the first %u characters only, to stay within free memory", j->si.compared);
            say(t);
        }
        break;
    case J_SEARCH:
        clear_search();
        F.bits = j->bits; F.count = j->count; F.col = j->k[0].col; F.len = j->k[0].len; memcpy(F.val, j->k[0].val, sizeof F.val);
        find_step(j->dir);
        break;
    case J_TOTALS: {
        wchar_t c[200]; Totals *a = &j->t; col_name(j->col, c, 200);
        int l = swprintf(t, 900, L"%ls%ls\n\nRows:\t%ls\nFilled in:\t%ls\nBlank:\t%ls\nNumbers:\t%ls", c, V.nk ? L" (filtered rows)" : L"", num(a->rows), num(a->rows - a->blank), num(a->blank), num(a->numeric));
        if (a->numeric) swprintf(t + l, 900 - l, L"\n\nSum:\t%.15g\nAverage:\t%.15g\nSmallest:\t%.15g\nLargest:\t%.15g", a->sum, a->sum / a->numeric, a->min, a->max);
        say(L"Ready"); MessageBoxW(hw, t, L"Column totals (Ctrl+C copies)", MB_OK); break; }
    case J_EXPORT: swprintf(t, 900, L"Saved %ls rows in the vault as %ls", num(V.n), j->name); say(t); app_changed(); break;
    }
    free(j);
}

/* ---------- commands ---------- */
static void clip(const wchar_t *s, size_t n) { app_clip(s, n); }
/* Appends one whole row to a growing wide buffer: tab-separated, or one "name: value" per line. */
typedef struct { wchar_t *w; size_t n, cap; } Wide;
static int wadd(Wide *o, const char *p, u32 n) {
    if (o->n + n + 4 > o->cap) { size_t c = (o->n + n + 4) * 2; wchar_t *w = realloc(o->w, c * 2); if (!w) return 0; o->w = w; o->cap = c; }
    o->n += to_wide(p, n, o->w + o->n, n + 1); return 1;
}
static void copy_rows(void) {
    Wide o = {0}; int i = -1, n = ListView_GetSelectedCount(hlist);
    if (!C || !n) return;
    if (n > 1000) { warn(L"Copy works for up to 1,000 rows at a time. For more, filter the rows and save them to the vault."); return; }
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    while ((i = ListView_GetNextItem(hlist, i, LVNI_SELECTED)) >= 0) {
        const char *p, *t; u32 m, k; Field f; Block *b = read_row(view_row(V.base + i), &p, &m);
        if (!b) continue;
        const char *e = p + m; int c = 0;
        if (o.n + m > (32u << 20)) { block_free(b); free(o.w); SetCursor(old); warn(L"That is too much text for the clipboard. Save the rows to the vault instead."); return; }
        while (next_field(C, &p, e, &f)) {
            t = field_text(&f, &scratch, &k);
            if (c++) wadd(&o, "\t", 1);
            size_t s = o.n; wadd(&o, t, k);
            for (; s < o.n; s++) if (o.w[s] == '\t' || o.w[s] == '\n' || o.w[s] == '\r') o.w[s] = ' ';
        }
        wadd(&o, "\r\n", 2); block_free(b);
    }
    SetCursor(old);
    if (o.w) { clip(o.w, o.n); wchar_t t[80]; swprintf(t, 80, L"Copied %ls row%ls", num(n), n == 1 ? L"" : L"s"); say(t); }
    free(o.w);
}
static INT_PTR CALLBACK detail_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_INITDIALOG) {
        SendDlgItemMessageW(d, IDC_TEXT, EM_SETLIMITTEXT, 0, 0);
        SetDlgItemTextW(d, IDC_TEXT, (wchar_t *)l); SetFocus(GetDlgItem(d, IDCANCEL)); return FALSE;
    }
    if (m == WM_COMMAND && (LOWORD(w) == IDCANCEL || LOWORD(w) == IDOK)) { EndDialog(d, 0); return TRUE; }
    return FALSE;
}
static void show_detail(u64 idx) {
    const char *p; u32 m, k; Field f; Wide o = {0}; wchar_t c[260]; char u[1100];
    if (!C || idx >= V.n) return;
    Block *b = read_row(view_row(idx), &p, &m);
    if (!b) { warn(L"That row could not be read."); return; }
    const char *e = p + m;
    for (int i = 0; next_field(C, &p, e, &f) && o.n < 4000000; i++) {
        c[0] = 0; if (i < MAX_COLS) col_name(i, c, 250);
        if (!c[0]) swprintf(c, 260, L"Column %d", i + 1);
        int n = WideCharToMultiByte(CP_UTF8, 0, c, -1, u, sizeof u - 4, NULL, NULL) - 1;
        if (n < 0) n = 0;
        memcpy(u + n, ": ", 2); if (!wadd(&o, u, n + 2)) break;
        const char *t = field_text(&f, &scratch, &k); if (k > 1000000) k = 1000000;
        for (u32 a = 0, z; a <= k; a = z + 1) {                       /* line breaks must be CR LF here */
            for (z = a; z < k && t[z] != '\n'; z++);
            wadd(&o, t + a, z - a - (z > a && z < k && t[z - 1] == '\r')); wadd(&o, "\r\n", 2);
        }
    }
    block_free(b);
    if (o.w) DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_DETAIL), hw, detail_proc, (LPARAM)o.w);
    free(o.w);
}
static INT_PTR CALLBACK goto_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_INITDIALOG) { SetWindowLongPtrW(d, DWLP_USER, l); return TRUE; }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) { EndDialog(d, 0); return TRUE; }
    if (LOWORD(w) == IDOK) {
        wchar_t t[64]; u64 v = 0; GetDlgItemTextW(d, IDC_ROW, t, 64);
        for (wchar_t *p = t; *p; p++) if (*p >= '0' && *p <= '9' && v < 100000000000ull) v = v * 10 + (*p - '0');
        if (!v) { MessageBeep(MB_OK); return TRUE; }
        *(u64 *)GetWindowLongPtrW(d, DWLP_USER) = v; EndDialog(d, 1); return TRUE;
    }
    return FALSE;
}
static void go_to(void) {
    u64 v = 0;
    if (!C || !V.n || !DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_GOTO), hw, goto_proc, (LPARAM)&v)) return;
    if (v > total_rows()) { say(L"The file does not have that many rows."); MessageBeep(MB_OK); return; }
    u32 r = (u32)(v - 1 + (C->header ? 1 : 0)); u64 i = v - 1;
    if (V.order) { for (i = 0; i < V.n && V.order[i] != r; i++) {} if (i == V.n) { say(L"That row is hidden by the filter."); MessageBeep(MB_OK); return; } }
    show_index(i); SetFocus(hlist);
}
static const wchar_t *opname[OP_COUNT] = { L"contains", L"does not contain", L"equals", L"does not equal", L"starts with",
    L"greater than", L"at least", L"less than", L"at most", L"is blank", L"is not blank" };
static INT_PTR CALLBACK filter_proc(HWND d, UINT m, WPARAM w, LPARAM l) {
    static Job *j; wchar_t t[512]; char v[1024];
    if (m == WM_INITDIALOG) {
        j = (Job *)l;
        CheckRadioButton(d, IDC_ALL, IDC_ANY, V.nk && V.any ? IDC_ANY : IDC_ALL);
        for (int i = 0; i < MAXCOND; i++) {
            HWND a = GetDlgItem(d, IDC_FCOL + i), b = GetDlgItem(d, IDC_FOP + i);
            SendMessageW(a, CB_ADDSTRING, 0, (LPARAM)(i ? L"(not used)" : L"(choose a column)"));
            SendMessageW(a, CB_ADDSTRING, 0, (LPARAM)L"Any column");
            int n = Header_GetItemCount(ListView_GetHeader(hlist)) - 1;
            for (int k = 0; k < n; k++) { col_name(k, t, 250); SendMessageW(a, CB_ADDSTRING, 0, (LPARAM)t); }
            for (int k = 0; k < OP_COUNT; k++) SendMessageW(b, CB_ADDSTRING, 0, (LPARAM)opname[k]);
            SendMessageW(a, CB_SETCURSEL, i < V.nk ? V.k[i].col + 2 : 0, 0);
            SendMessageW(b, CB_SETCURSEL, i < V.nk ? V.k[i].op : 0, 0);
            SendDlgItemMessageW(d, IDC_FVAL + i, EM_SETLIMITTEXT, 300, 0);
            if (i < V.nk) { to_wide(V.k[i].val, V.k[i].len, t, 512); SetDlgItemTextW(d, IDC_FVAL + i, t); }
        }
        return TRUE;
    }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) { EndDialog(d, 0); return TRUE; }
    if (LOWORD(w) == IDOK) {
        j->nk = 0; j->any = IsDlgButtonChecked(d, IDC_ANY) == BST_CHECKED;
        for (int i = 0; i < MAXCOND; i++) {
            int c = (int)SendDlgItemMessageW(d, IDC_FCOL + i, CB_GETCURSEL, 0, 0), o = (int)SendDlgItemMessageW(d, IDC_FOP + i, CB_GETCURSEL, 0, 0);
            GetDlgItemTextW(d, IDC_FVAL + i, t, 512);
            if (c <= 0) {
                if (!t[0]) continue;
                MessageBoxW(d, L"Choose a column for each value you typed.", L"Filter rows", MB_OK | MB_ICONINFORMATION); return TRUE;
            }
            if (!t[0] && o < OP_BLANK) { MessageBoxW(d, L"Type a value, or choose \"is blank\".", L"Filter rows", MB_OK | MB_ICONINFORMATION); SetFocus(GetDlgItem(d, IDC_FVAL + i)); return TRUE; }
            cond_set(&j->k[j->nk++], c - 2, o, v, from_wide(t, v, sizeof v));
        }
        EndDialog(d, 1); return TRUE;
    }
    return FALSE;
}
static void do_filter(void) {
    Job t = {0};
    if (!C || busy() || !DialogBoxParamW(hin, MAKEINTRESOURCEW(IDD_FILTER), hw, filter_proc, (LPARAM)&t)) return;
    if (t.nk || V.nk) view_job(t.k, t.nk, t.any, 1, V.col, V.desc);
}
static void do_sort(int col, int desc) {
    if (!C || busy() || (col < 0 && V.col < 0)) return;
    view_job(V.k, V.nk, V.any, 0, col, desc);
}
static void do_export(void) {
    wchar_t p[600];
    if (!C || busy()) return;
    lstrcpynW(p, curName, 560); wchar_t *cut = wcsrchr(p, L'.'), *dir = wcsrchr(p, L'/'); if (cut && dir && cut < dir) cut = NULL;      /* a dot in a folder's name */
    lstrcpyW(cut ? cut : p + lstrlenW(p), kind == G_LINES ? L" rows.txt" : L" rows.csv");
    if (!app_ask_name(L"Save rows to the vault", L"The rows you see now are saved as a new encrypted file:", p, 600)) return;
    Job *j = job_new(J_EXPORT); if (!j) return;
    if (!(j->w = wr_new(vlt))) { free(j); warn(L"The vault folder could not be written."); return; }
    lstrcpynW(j->name, p, 600); job_start(j, L"Saving to the vault...");
}
static void cell_action(int id) {
    const char *p, *t; u32 n, m; Field f;
    if (!C || clickCol < 0 || clickIdx >= V.n || (id == IDM_FILTERVAL && busy())) return;
    Block *b = read_row(view_row(clickIdx), &p, &n);
    if (!b) return;
    const char *e = p + n; int i = 0, got = 0;
    while ((got = next_field(C, &p, e, &f)) && i < clickCol) i++;
    if (got) t = field_text(&f, &scratch, &m); else { t = ""; m = 0; }
    if (id == IDM_COPYCELL) { Wide o = {0}; if (wadd(&o, t, m)) clip(o.w, o.n); free(o.w); say(L"Copied"); }
    else if (V.nk == MAXCOND && !V.any) warn(L"The filter already has four conditions. Clear one first.");
    else if (m > sizeof ((Cond *)0)->val) warn(L"This cell is too long to filter by.");
    else {
        Cond k[MAXCOND]; int nk = V.any ? 0 : V.nk; memcpy(k, V.k, sizeof k);   /* narrows an "all" filter */
        int blank = 1; for (u32 x = 0; x < m; x++) if (t[x] != ' ' && t[x] != '\t') blank = 0;
        cond_set(&k[nk], clickCol, blank ? OP_BLANK : OP_EQ, t, blank ? 0 : m);
        view_job(k, nk + 1, 0, 1, V.col, V.desc);
    }
    block_free(b);
}
static void context_menu(int x, int y) {
    HWND h = ListView_GetHeader(hlist); POINT pt = { x, y }; RECT r; int onCell = 0;
    if (!C || !colsReady) return;
    clickCol = -1;
    if (x == -1 && y == -1) { GetWindowRect(hlist, &r); pt.x = r.left + dpi(40); pt.y = r.top + dpi(40); clickIdx = cur_index(); }
    else {
        GetWindowRect(h, &r); POINT q = pt;
        if (PtInRect(&r, pt)) { ScreenToClient(h, &q); HDHITTESTINFO t = { .pt = q }; clickCol = (int)SendMessageW(h, HDM_HITTEST, 0, (LPARAM)&t) - 1; }
        else {
            ScreenToClient(hlist, &q); LVHITTESTINFO t = { .pt = q };
            if (ListView_SubItemHitTest(hlist, &t) < 0) return;
            clickCol = t.iSubItem - 1; clickIdx = V.base + t.iItem; onCell = 1;
        }
    }
    HMENU m = LoadMenuW(hin, MAKEINTRESOURCEW(2)), s = GetSubMenu(m, 0);
    UINT g = MF_BYCOMMAND | MF_GRAYED;
    if (clickCol < 0) { EnableMenuItem(s, IDM_SORTASC, g); EnableMenuItem(s, IDM_SORTDESC, g); EnableMenuItem(s, IDM_TOTALS, g); }
    if (clickCol < 0 || !onCell) { EnableMenuItem(s, IDM_FILTERVAL, g); EnableMenuItem(s, IDM_COPYCELL, g); }
    if (!onCell && x != -1) EnableMenuItem(s, IDM_DETAIL, g);
    if (V.col < 0) EnableMenuItem(s, IDM_UNSORT, g);
    TrackPopupMenu(s, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hw, NULL);
    DestroyMenu(m);
}
static void command(int id) {
    static const char ds[] = { 0, ',', ';', '\t', '|' };
    HWND fo = GetFocus();
    switch (id) {
    case IDM_EXPORT: do_export(); break;
    case IDM_COPY: if (fo == hfind) SendMessageW(hfind, WM_COPY, 0, 0); else copy_rows(); break;
    case IDM_FIND: SetFocus(hfind); SendMessageW(hfind, EM_SETSEL, 0, -1); break;
    case IDM_NEXT: find(1); break;
    case IDM_PREV: find(-1); break;
    case IDM_GOTO: go_to(); break;
    case IDM_FILTER: do_filter(); break;
    case IDM_CLEAR: if (C && V.nk && !busy()) { Cond k[MAXCOND] = {0}; view_job(k, 0, 0, 1, V.col, V.desc); } break;
    case IDM_CANCEL: if (job) { InterlockedExchange(&pr.cancel, 1); say(L"Stopping..."); } break;
    case IDM_SORTASC: case IDM_SORTDESC: do_sort(clickCol, id == IDM_SORTDESC); break;
    case IDM_UNSORT: do_sort(-1, 0); break;
    case IDM_FILTERVAL: case IDM_COPYCELL: cell_action(id); break;
    case IDM_DETAIL: show_detail(clickIdx); break;
    case IDM_TOTALS: if (C && clickCol >= 0 && !busy()) { Job *j = job_new(J_TOTALS); if (j) { j->col = clickCol; job_start(j, L"Adding up..."); } } break;
    case IDM_HEADER: if (!busy()) toggle_header(); break;
    case IDM_QUOTES: if (!X && !busy()) { optQuotes = !optQuotes; reopen(); } break;
    case IDM_DAUTO: case IDM_DCOMMA: case IDM_DSEMI: case IDM_DTAB: case IDM_DPIPE: if (!X && !busy()) { optDelim = ds[id - IDM_DAUTO]; reopen(); } break;
    case IDM_PAGEDN: if (V.base + PAGE_ROWS < V.n) show_index(V.base + PAGE_ROWS); break;
    case IDM_PAGEUP: if (V.base) show_index(V.base - PAGE_ROWS); break;
    }
}

/* ---------- window ---------- */
static void layout(void) {
    RECT r, s; GetClientRect(hw, &r);
    int g = dpi(8), h = dpi(26), x = g, bw = dpi(82);
    SendMessageW(hstat, WM_SIZE, 0, 0); GetWindowRect(hstat, &s);
    int parts[3] = { r.right - dpi(430), r.right - dpi(170), -1 };
    if (parts[0] < dpi(100)) parts[0] = dpi(100);
    if (parts[1] < parts[0]) parts[1] = parts[0];
    SendMessageW(hstat, SB_SETPARTS, 3, (LPARAM)parts);
    if (GetWindowLongW(hsheet, GWL_STYLE) & WS_VISIBLE) { MoveWindow(hsheet, x, g + dpi(1), dpi(160), dpi(400), TRUE); x += dpi(166); }
    MoveWindow(hfind, x, g + dpi(1), dpi(240), dpi(24), TRUE); x += dpi(246);
    MoveWindow(hcol, x, g + dpi(1), dpi(150), dpi(400), TRUE); x += dpi(156);
    for (int i = 0; i < 5; i++) { MoveWindow(hbtn[i], x, g, bw, h, TRUE); x += bw + dpi(6); }
    int top = g + h + g, end = r.bottom - (s.bottom - s.top); end -= strip_place(hstrip, 1, r.right, end);
    MoveWindow(hlist, 0, top, r.right, end - top, TRUE);
}
void grid_font(void) {
    HWND a[] = { hsheet, hlist, hfind, hcol, hstat, hstrip, hbtn[0], hbtn[1], hbtn[2], hbtn[3], hbtn[4] };
    for (int i = 0; i < 11; i++) SendMessageW(a[i], WM_SETFONT, (WPARAM)font, TRUE);
}
static void create_children(void) {
    static const struct { const wchar_t *t; int id; } b[5] = { { L"Find next", IDM_NEXT }, { L"Filter...", IDM_FILTER }, { L"Clear filter", IDM_CLEAR }, { L"Save rows...", IDM_EXPORT }, { L"Stop", IDM_CANCEL } };
    DWORD ch = WS_CHILD | WS_VISIBLE;
    hsheet = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 0, 0, hw, (HMENU)IDC_SHEET, hin, NULL);
    hfind = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", ch | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, hw, (HMENU)IDC_FIND, hin, NULL);
    SendMessageW(hfind, EM_SETCUEBANNER, TRUE, (LPARAM)L"Find text (Ctrl+F)"); SendMessageW(hfind, EM_SETLIMITTEXT, 300, 0);
    hcol = CreateWindowExW(0, L"COMBOBOX", L"", ch | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 0, 0, hw, (HMENU)IDC_COL, hin, NULL);
    for (int i = 0; i < 5; i++) hbtn[i] = CreateWindowExW(0, L"BUTTON", b[i].t, ch | WS_TABSTOP, 0, 0, 0, 0, hw, (HMENU)(INT_PTR)b[i].id, hin, NULL);
    EnableWindow(hbtn[4], FALSE);
    hlist = CreateWindowExW(0, WC_LISTVIEWW, L"", ch | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS, 0, 0, 0, 0, hw, (HMENU)IDC_LIST, hin, NULL);
    ListView_SetExtendedListViewStyle(hlist, LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT);
    hstat = CreateWindowExW(0, STATUSCLASSNAMEW, L"", ch | SBARS_SIZEGRIP, 0, 0, 0, 0, hw, (HMENU)IDC_STATUS, hin, NULL);
    hstrip = strip_create(hw, strip_ask);
}
static void cell_text(int item, int sub, wchar_t *o, int cap) {
    o[0] = 0;
    u64 i = V.base + item; if (!C || i >= V.n) return;
    u32 r = view_row(i);
    if (!sub) { lstrcpynW(o, num((u64)r + (C->header ? 0 : 1)), cap); return; }
    EnterCriticalSection(&lk);
    Block *b = cached(r / BLOCK_ROWS); const char *p; u32 n;
    if (!b) { request(r / BLOCK_ROWS); if (sub == 1) lstrcpynW(o, L"...", cap); }
    else if (row_of_block(C, b, r % BLOCK_ROWS, &p, &n)) cell_wide(p, n, sub - 1, o, cap);
    else if (sub == 1) lstrcpynW(o, L"(could not be read)", cap);
    LeaveCriticalSection(&lk);
}
/* The list control draws every column, even those scrolled out of sight, which takes seconds on wide
   files. So rows are drawn here, visible columns only. */
static LRESULT draw_row(NMLVCUSTOMDRAW *d) {
    static struct { int col, l, r; } vis[256]; static int nv; static RECT area;
    HDC dc = d->nmcd.hdc; RECT rc; wchar_t t[260];
    if (d->nmcd.dwDrawStage == CDDS_PREPAINT) {
        HWND h = ListView_GetHeader(hlist); POINT o = { 0, 0 }; int n = Header_GetItemCount(h);
        /* where the rows are, not where the header is: while scrolling sideways the header moves later than the rows */
        if (ListView_GetItemRect(hlist, ListView_GetTopIndex(hlist), &rc, LVIR_BOUNDS)) o.x = rc.left;
        GetClientRect(hlist, &area); nv = 0;
        for (int i = 0; i < n && nv < 256; i++) {
            Header_GetItemRect(h, i, &rc);
            if (rc.left + o.x >= area.right) break;
            if (rc.right + o.x > 0) { vis[nv].col = i; vis[nv].l = rc.left + o.x; vis[nv++].r = rc.right + o.x; }
        }
        return CDRF_NOTIFYITEMDRAW;
    }
    if (d->nmcd.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    int item = (int)d->nmcd.dwItemSpec;
    if (!ListView_GetItemRect(hlist, item, &rc, LVIR_BOUNDS)) return CDRF_SKIPDEFAULT;
    UINT st = ListView_GetItemState(hlist, item, LVIS_SELECTED | LVIS_FOCUSED); int act = GetFocus() == hlist, sel = (st & LVIS_SELECTED) != 0;
    int bg = !sel ? COLOR_WINDOW : act ? COLOR_HIGHLIGHT : COLOR_BTNFACE;
    RECT all = { 0, rc.top, nv ? vis[nv - 1].r : 0, rc.bottom };
    FillRect(dc, &all, GetSysColorBrush(bg));
    HGDIOBJ old = SelectObject(dc, font); SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GetSysColor(sel && act ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
    for (int i = 0; i < nv; i++) {
        RECT c = { vis[i].l + dpi(6), rc.top, vis[i].r - dpi(6), rc.bottom };
        if (c.right <= c.left) continue;
        cell_text(item, vis[i].col, t, 260);
        if (t[0]) DrawTextW(dc, t, -1, &c, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(dc, old);
    /* the grid belongs to the row: lines drawn by the list itself vanish when a row is redrawn, for example under the mouse */
    HBRUSH line = GetSysColorBrush(COLOR_BTNFACE); RECT g = { 0, rc.bottom - 1, all.right, rc.bottom }; FillRect(dc, &g, line);
    for (int i = 0; i < nv; i++) { RECT v = { vis[i].r - 1, rc.top, vis[i].r, rc.bottom }; FillRect(dc, &v, line); }
    if ((st & LVIS_FOCUSED) && act && !sel) DrawFocusRect(dc, &all);
    return CDRF_SKIPDEFAULT;
}
static LRESULT notify(NMHDR *h) {
    if (h->hwndFrom != hlist) return 0;
    if (h->code == NM_CUSTOMDRAW) return draw_row((NMLVCUSTOMDRAW *)h);
    if (h->code == LVN_GETDISPINFOW) {
        LVITEMW *it = &((NMLVDISPINFOW *)h)->item;
        if ((it->mask & LVIF_TEXT) && it->cchTextMax) cell_text(it->iItem, it->iSubItem, it->pszText, it->cchTextMax);
    } else if (h->code == LVN_COLUMNCLICK) {
        int c = ((NMLISTVIEW *)h)->iSubItem - 1;
        if (c < 0) do_sort(-1, 0);
        else if (V.col != c) do_sort(c, 0);
        else if (!V.desc) do_sort(c, 1);
        else do_sort(-1, 0);
    } else if (h->code == NM_DBLCLK || h->code == NM_RETURN) {
        int i = h->code == NM_DBLCLK ? ((NMITEMACTIVATE *)h)->iItem : ListView_GetNextItem(hlist, -1, LVNI_FOCUSED);
        if (i >= 0) show_detail(V.base + i);
    }
    return 0;
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: hw = h; create_children(); grid_font(); return 0;
    case WM_SIZE: layout(); return 0;
    case WM_SETFOCUS: SetFocus(hlist); return 0;
    case WM_NOTIFY: return notify((NMHDR *)l);
    case WM_COMMAND:
        if (LOWORD(w) == IDC_SHEET && l) { if (HIWORD(w) == CBN_SELENDOK) PostMessageW(h, WM_PICK, 0, 0); return 0; }
        if (!l || HIWORD(w) == BN_CLICKED) { if (LOWORD(w) >= IDM_EXPORT && LOWORD(w) <= IDM_DPIPE) command(LOWORD(w)); } return 0;
    case WM_CONTEXTMENU: if ((HWND)w == hlist || (HWND)w == ListView_GetHeader(hlist)) { context_menu((short)LOWORD(l), (short)HIWORD(l)); return 0; } break;
    case WM_TIMER:
        if (job && job->type == J_OPEN && C && !closing) {            /* rows appear while the file is still loading */
            if (!colsReady && csv_visible(C)) build_columns();
            if (colsReady) { V.n = total_rows(); set_count(1); }
        }
        return 0;
    case WM_OPENED:
        C = (Csv *)l; if (closing) return 0;
        uih = csv_handle(C); PostMessageW(h, WM_TIMER, 1, 0); fetchThread = CreateThread(NULL, 0, fetcher, C, 0, NULL);
        lstrcpyW(doing, L"Loading"); say(X ? L"Loading the table..." : L"Loading..."); return 0;
    case WM_PICK: load_sheet((int)SendMessageW(hsheet, CB_GETCURSEL, 0, 0)); return 0;
    case WM_BOOK: show_book((void *)l, (int)w); return 0;
    case WM_JOBDONE: job_done((Job *)l); return 0;
    case WM_ROWS: InterlockedExchange(&posted, 0); InvalidateRect(hlist, NULL, FALSE); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

/* ---------- used by the main window ---------- */
HWND grid_create(HWND parent) {
    InitializeCriticalSection(&lk); InitializeConditionVariable(&cv);
    WNDCLASSEXW wc = { .cbSize = sizeof wc, .lpfnWndProc = proc, .hInstance = hin, .hCursor = LoadCursor(NULL, IDC_ARROW), .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1), .lpszClassName = L"BLCIT table" };
    RegisterClassExW(&wc);
    return CreateWindowExW(WS_EX_CONTROLPARENT, L"BLCIT table", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, NULL, hin, NULL);
}
void grid_open(File *f, const wchar_t *name, int k) {
    grid_close(); curFile = file_ref(f); lstrcpynW(curName, name, 600); kind = k;
    optDelim = 0; optQuotes = optHeader = 1; open_again();
}
void grid_close(void) {
    MSG q; closing = 1;
    while (job) {                                                     /* let the task tidy up; it may still send messages here */
        InterlockedExchange(&pr.cancel, 1);
        while (MsgWaitForMultipleObjects(1, &jobThread, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1) PeekMessageW(&q, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        if (PeekMessageW(&q, hw, WM_JOBDONE, WM_JOBDONE, PM_REMOVE)) job_done((Job *)q.lParam);
    }
    close_file(); close_book(); closing = 0;
    file_free(curFile); curFile = NULL; SecureZeroMemory(curName, sizeof curName);
    if (scratch.b) SecureZeroMemory(scratch.b, scratch.cap);
    SetWindowTextW(hfind, L""); say(L"");
}
int grid_busy(void) { return job != NULL; }
void grid_command(int id) { command(id); }
int grid_key(MSG *q) {
    if (q->message != WM_KEYDOWN || q->wParam != VK_RETURN) return 0;
    if (q->hwnd == hfind) { find(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 1; }
    if (q->hwnd == hlist) { TranslateMessage(q); DispatchMessageW(q); return 1; }
    return 0;
}
void grid_menu(HMENU k) {
    char d = C ? C->delim : 0; UINT off = MF_GRAYED, on = MF_ENABLED; int csv = kind == G_CSV && C;
    CheckMenuItem(k, IDM_HEADER, optHeader ? MF_CHECKED : 0); CheckMenuItem(k, IDM_QUOTES, optQuotes ? MF_CHECKED : 0);
    CheckMenuItem(k, IDM_DAUTO, optDelim ? 0 : MF_CHECKED);
    CheckMenuItem(k, IDM_DCOMMA, d == ',' ? MF_CHECKED : 0); CheckMenuItem(k, IDM_DSEMI, d == ';' ? MF_CHECKED : 0);
    CheckMenuItem(k, IDM_DTAB, d == '\t' ? MF_CHECKED : 0); CheckMenuItem(k, IDM_DPIPE, d == '|' ? MF_CHECKED : 0);
    for (int i = IDM_DAUTO; i <= IDM_DPIPE; i++) EnableMenuItem(k, i, csv ? on : off);
    EnableMenuItem(k, IDM_QUOTES, csv ? on : off); EnableMenuItem(k, IDM_HEADER, C && (kind == G_CSV || kind == G_XLSX) ? on : off);
    EnableMenuItem(k, IDM_EXPORT, C && !job ? on : off); EnableMenuItem(k, IDM_FILTER, C && !job ? on : off); EnableMenuItem(k, IDM_GOTO, C ? on : off);
    EnableMenuItem(k, IDM_CLEAR, V.nk && !job ? on : off); EnableMenuItem(k, IDM_CANCEL, job ? on : off); EnableMenuItem(k, IDM_UNSORT, V.col >= 0 && !job ? on : off);
    EnableMenuItem(k, IDM_PAGEUP, V.base ? on : off); EnableMenuItem(k, IDM_PAGEDN, V.base + PAGE_ROWS < V.n ? on : off);
}
