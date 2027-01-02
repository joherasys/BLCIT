#include "blackbox.h"
#include "crypto.h"
#ifndef __linux__
#include <userenv.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

wchar_t bb_dir[1100], bb_exe[1100];
#define GB (1ull << 30)
#define KEEP_FREE (5 * GB)                                   /* never fill the disk further than this */
static int fail(Prog *pr, const wchar_t *m) { if (InterlockedCompareExchange(&pr->failed, 1, 0) == 0) lstrcpynW(pr->err, m, 400); return 0; }
const wchar_t *bb_why(u32 c) {
    static const wchar_t *t[B_CODES] = { L"", L"This file is locked with a password.", L"That password did not open it. It may be wrong, or the file may be locked in a way BLCIT does not support.", L"This compressed file is damaged or incomplete.",
        L"BLCIT cannot open this kind of file, or the way it is compressed or locked.", L"There is nothing to unpack in this file.", L"This file needs more memory than BLCIT allows it to use.", L"This file is damaged in the vault, or could not be read.", L"This compressed file is empty.",
        L"The Black Box stopped because this file made it fail. The file may be damaged, or made to cause harm. Nothing was kept.", L"Stopped.", L"The Black Box could not be started, so the file was not opened. A security program may be blocking it.",
        L"There is not enough free disk space. BLCIT always leaves 5 GB free.", L"Stopped, because this file unpacks to far more than expected. Nothing was kept." };
    return c < B_CODES ? t[c] : t[B_CRASH];
}

#ifdef __linux__
#include "../linux/helper.h"
#else
/* ---------- the helper process ---------- */
#define APPC L"BLCIT.BlackBox"
typedef struct { HANDLE proc, job, in, out, done, dog; Prog *pr; int used; } Box;
static int helper_path(wchar_t *o) {                         /* the helper travels inside BLCIT and is written out when first needed */
    if (bb_exe[0]) { lstrcpyW(o, bb_exe); return 1; }
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(10), RT_RCDATA); DWORD n = r ? SizeofResource(NULL, r) : 0, k; const u8 *p = r ? LockResource(LoadResource(NULL, r)) : NULL; u8 h[32]; Sha s; if (!p || !bb_dir[0]) return 0;
    if (!sha_begin(&s) || !sha_add(&s, p, n) || !sha_end(&s, h)) return 0;
    swprintf(o, 1200, L"%ls\\BlackBox-%02x%02x%02x%02x.exe", bb_dir, h[0], h[1], h[2], h[3]);
    for (int i = 0; i < 2; i++) {
        HANDLE f = CreateFileW(o, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL); int same = 0;
        if (f != INVALID_HANDLE_VALUE) { u8 *b = malloc(n + 1); same = b && ReadFile(f, b, n + 1, &k, NULL) && k == n && !memcmp(b, p, n); free(b); CloseHandle(f); }
        if (same) return 1;
        if (!i) { wchar_t t[1200]; WIN32_FIND_DATAW d; swprintf(t, 1200, L"%ls\\BlackBox-????????.exe", bb_dir); HANDLE q = FindFirstFileW(t, &d); if (q != INVALID_HANDLE_VALUE) { do { swprintf(t, 1200, L"%ls\\%ls", bb_dir, d.cFileName); DeleteFileW(t); } while (FindNextFileW(q, &d)); FindClose(q); } }     /* helpers of older versions */
        if (i || (f = CreateFileW(o, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL)) == INVALID_HANDLE_VALUE) return 0;
        int ok = WriteFile(f, p, n, &k, NULL) && k == n; CloseHandle(f); if (!ok) { DeleteFileW(o); return 0; }
    }
    return 0;
}
static DWORD WINAPI watch_stop(void *a) { Box *b = a; while (WaitForSingleObject(b->done, 100) == WAIT_TIMEOUT) if (b->pr->cancel) { TerminateJobObject(b->job, 1); break; } return 0; }
static void bb_stop(Box *b) {
    if (b->job) TerminateJobObject(b->job, 1);
    if (b->done) SetEvent(b->done);
    if (b->dog) { WaitForSingleObject(b->dog, INFINITE); CloseHandle(b->dog); }
    if (b->proc) { WaitForSingleObject(b->proc, 5000); CloseHandle(b->proc); }
    HANDLE h[] = { b->job, b->in, b->out, b->done }; for (int i = 0; i < 4; i++) if (h[i]) CloseHandle(h[i]);
    memset(b, 0, sizeof *b);
}
static int start_once(Box *b, Prog *pr) {
    wchar_t exe[1200], cmd[1300], sys[MAX_PATH]; PSID sid = NULL; HANDLE ci = NULL, co = NULL, pass[2]; int ok = 0; LPPROC_THREAD_ATTRIBUTE_LIST al = NULL; SIZE_T n = 0; PROCESS_INFORMATION pi = {0}; memset(b, 0, sizeof *b); b->pr = pr;
    if (!helper_path(exe)) return 0;
    HRESULT hr = CreateAppContainerProfile(APPC, L"BLCIT Black Box", L"Opens untrusted files for BLCIT", NULL, 0, &sid); if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) hr = DeriveAppContainerSidFromAppContainerName(APPC, &sid);
    if (FAILED(hr)) return 0;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE }; if (!CreatePipe(&ci, &b->in, &sa, 1u << 20) || !CreatePipe(&b->out, &co, &sa, 1u << 20)) goto out;
    SetHandleInformation(b->in, HANDLE_FLAG_INHERIT, 0); SetHandleInformation(b->out, HANDLE_FLAG_INHERIT, 0); pass[0] = ci; pass[1] = co;
    SECURITY_CAPABILITIES sc = { .AppContainerSid = sid }; DWORD noKids = PROCESS_CREATION_CHILD_PROCESS_RESTRICTED, less = PROCESS_CREATION_ALL_APPLICATION_PACKAGES_OPT_OUT;
    /* DEP, forced address randomising, heap checks, strict handles, no window system, no plug-ins, no new code, only Microsoft's libraries, none from the network or from untrusted places */
    DWORD64 mit = 1ull | 1ull << 8 | 1ull << 12 | 1ull << 16 | 1ull << 20 | 1ull << 24 | 1ull << 28 | 1ull << 32 | 1ull << 36 | 1ull << 44 | 1ull << 52 | 1ull << 56 | 1ull << 60;
    InitializeProcThreadAttributeList(NULL, 5, 0, &n); if (!(al = malloc(n)) || !InitializeProcThreadAttributeList(al, 5, 0, &n)) { free(al); al = NULL; goto out; }
    /* every one of these must work, or the helper is not started at all */
    if (!UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &sc, sizeof sc, NULL, NULL) || !UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, sizeof pass, NULL, NULL)
        || !UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY, &noKids, sizeof noKids, NULL, NULL) || !UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY, &less, sizeof less, NULL, NULL)
        || !UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, &mit, sizeof mit, NULL, NULL)) goto out;
    b->job = CreateJobObjectW(NULL, NULL); JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {0}; JOBOBJECT_BASIC_UI_RESTRICTIONS ui = { 0xFF };
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    li.BasicLimitInformation.ActiveProcessLimit = 1; li.ProcessMemoryLimit = (SIZE_T)(GB + GB / 2);
    if (!b->job || !SetInformationJobObject(b->job, JobObjectExtendedLimitInformation, &li, sizeof li) || !SetInformationJobObject(b->job, JobObjectBasicUIRestrictions, &ui, sizeof ui)) goto out;
    STARTUPINFOEXW si = { .StartupInfo = { .cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES | STARTF_FORCEOFFFEEDBACK, .hStdInput = ci, .hStdOutput = co, .hStdError = NULL }, .lpAttributeList = al };
    GetSystemDirectoryW(sys, MAX_PATH); swprintf(cmd, 1300, L"\"%ls\"", exe);
    wchar_t e2[MAX_PATH + 60], win[MAX_PATH]; GetWindowsDirectoryW(win, MAX_PATH); memset(e2, 0, sizeof e2); int el = swprintf(e2, 40, L"LOCALAPPDATA=C:\\") + 1; swprintf(e2 + el, MAX_PATH, L"SystemRoot=%ls", win);         /* it learns nothing about the user */
    if (!CreateProcessW(exe, cmd, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT, e2, sys, &si.StartupInfo, &pi)) goto out;
    b->proc = pi.hProcess; if (!AssignProcessToJobObject(b->job, pi.hProcess)) { TerminateProcess(pi.hProcess, 1); goto out; }
    HANDLE tok; DWORD inside = 0, k; ok = OpenProcessToken(pi.hProcess, TOKEN_QUERY, &tok) != 0; if (ok) { ok = GetTokenInformation(tok, TokenIsAppContainer, &inside, sizeof inside, &k) && inside; CloseHandle(tok); }      /* make sure before it runs */
    ok = ok && (b->done = CreateEventW(NULL, TRUE, FALSE, NULL)) && (b->dog = CreateThread(NULL, 0, watch_stop, b, 0, NULL)) && ResumeThread(pi.hThread) != (DWORD)-1;
out:
    if (pi.hThread) CloseHandle(pi.hThread);
    if (ci) CloseHandle(ci);
    if (co) CloseHandle(co);
    if (al) { DeleteProcThreadAttributeList(al); free(al); }
    if (sid) FreeSid(sid);
    if (!ok) bb_stop(b);
    return ok;
}
static int bb_start(Box *b, Prog *pr) {                      /* Windows can refuse for a moment, for example when several start at once */
    for (int i = 0; i < 6 && !pr->cancel; i++) { if (i) Sleep(50 * i); if (start_once(b, pr)) return 1; } return 0;
}
static void bb_end(Box *b) { bb_stop(b); }
void bb_quit(void) { DeleteAppContainerProfile(APPC); }     /* leaves nothing behind in Windows */

#endif

/* ---------- one conversation ---------- */
typedef struct { Io *io; HANDLE h; u64 base, size; } From;
typedef struct Sink { void *ctx; int (*entry)(void *, const Entry *, const wchar_t *); int (*data)(void *, const u8 *, size_t); int (*end)(void *); int (*pic)(void *, const Pic *); u32 stop; } Sink;   /* a 0 stops everything, with stop as the reason */
static int from_read(From *s, u64 off, u8 *p, u32 n) {
    if (s->io) return io_read(s->io, s->base + off, p, n);
    while (n) { OVERLAPPED o = { .Offset = (DWORD)off, .OffsetHigh = (DWORD)(off >> 32) }; DWORD k; if (!ReadFile(s->h, p, n, &k, &o) || !k) return 0; p += k; off += k; n -= k; } return 1;
}
static int get(Box *b, void *p, u32 n) { u8 *d = p; while (n) { DWORD k; if (!ReadFile(b->out, d, n, &k, NULL) || !k) return 0; d += k; n -= k; } return 1; }
static int put(Box *b, const void *p, u32 n) { DWORD k; return WriteFile(b->in, p, n, &k, NULL) && k == n; }
static u32 talk(Box *b, Cmd *c, From *s, Sink *k, Prog *pr, Done *d) {
    u8 *m = malloc(READ_MAX + 8); u32 res = B_CRASH; int open = 0, fresh = 0; u32 told = 0; u64 reach = 0; int js = c->op == DO_TABLES && c->json; Msg h; c->size = s->size; memset(d, 0, sizeof *d); if (!m) return B_NOMEM;
    if (!b->proc) { if (!bb_start(b, pr)) { free(m); return B_START; } fresh = 1; }
again:
    if (!put(b, c, sizeof *c)) { bb_stop(b); if (!fresh && !pr->cancel && bb_start(b, pr)) { fresh = 1; goto again; } goto out; }
    for (;;) {
        if (!get(b, &h, sizeof h) || h.len > MSG_MAX + 8192 || !get(b, m, h.len)) break;
        if (h.type == M_READ && h.len == sizeof(AskRead)) {
            AskRead *a = (AskRead *)m; u64 off = a->off; u32 n = a->n; if (off > s->size || s->size - off < n || n > READ_MAX) break;
            u32 ok = (u32)from_read(s, off, m + 4, n); memcpy(m, &ok, 4); if (!put(b, m, ok ? n + 4 : 4)) break;
            if (off + n > reach) { if (!js) InterlockedExchangeAdd64(&pr->done, off + n - reach); reach = off + n; if (js && !told) { InterlockedExchange64(&pr->total, 1001); InterlockedExchange64(&pr->done, (LONG64)(250.0 * reach / s->size)); } }      /* JSON: a quarter for reading it, the rest as the helper says */
        } else if (h.type == M_PROGRESS && js && h.len == 4) {        /* at most 1000 of these, so a helper that hangs cannot look busy for ever */
            u32 v; memcpy(&v, m, 4); if (v <= told || v > 1000) break; told = v; InterlockedExchange64(&pr->total, 1001); InterlockedExchange64(&pr->done, 250 + v * 3 / 4);
        } else if (h.type == M_ENTRY && !open && k->entry && h.len >= sizeof(Entry) && h.len <= sizeof(Entry) + 2400) {
            Entry e; wchar_t n[1210]; u32 l = (h.len - (u32)sizeof e) / 2; memcpy(&e, m, sizeof e); memcpy(n, m + sizeof e, l * 2); n[l] = 0; open = 1; if (!k->entry(k->ctx, &e, n)) { res = k->stop; break; }
        } else if (h.type == M_PICTURE && !open && k->pic && h.len == sizeof(Pic)) { open = 1; if (!k->pic(k->ctx, (Pic *)m)) { res = k->stop; break; } }
        else if (h.type == M_DATA && open) { if (!k->data(k->ctx, m, h.len)) { res = k->stop; break; } }
        else if (h.type == M_END && open && !h.len && k->end) { open = 0; if (!k->end(k->ctx)) { res = k->stop; break; } }
        else if (h.type == M_DONE && h.len == sizeof(Done)) { memcpy(d, m, sizeof *d); if (d->code >= B_CRASH || (d->code == B_OK && open && !k->pic)) break; res = d->code; SecureZeroMemory(m, READ_MAX); free(m); return res; }
        else break;                                          /* it said something it never should */
    }
out:
    bb_stop(b); SecureZeroMemory(m, READ_MAX); free(m); return pr->cancel ? B_STOP : res ? res : B_CRASH;
}

/* ---------- unpacking ---------- */
typedef struct { wchar_t *name; u64 off, size, mtime; int depth, dead; } Got;
typedef struct {
    File *tmp; Got *g; int n, cap; const wchar_t *base; int depth; BoxHow *how; Prog *pr; Sink *k; u64 maxOut, maxRatio, maxFiles, in, all, checked;       /* all: every byte ever unpacked */
    int (*entry)(void *, const wchar_t *, u64); int (*data)(void *, const u8 *, size_t); int (*end)(void *); void *to;       /* or straight on to somewhere else */
} Un;
static int room(Un *u, size_t n) {                           /* zip bombs: this side counts, so the helper cannot cheat */
    u->all += n;
    if (u->all >= u->checked) { wchar_t t[MAX_PATH]; ULARGE_INTEGER f; u->checked = u->all + (64u << 20); if (GetTempPathW(MAX_PATH, t) && GetDiskFreeSpaceExW(t, &f, NULL, NULL) && f.QuadPart < KEEP_FREE) { u->k->stop = B_FULL; return 0; } }
    if (u->all <= u->maxOut && u->all <= u->maxRatio && (u64)u->n <= u->maxFiles) return 1;
    BoxSoFar s = { u->all, (u64)u->n, u->in }; if (!u->how->ask || !u->how->ask(u->how->ctx, &s)) { u->k->stop = u->pr->cancel ? B_STOP : B_LIMIT; return 0; }
    if (u->all > u->maxOut) u->maxOut = u->all * 4;          /* the user wants more: ask again at four times as much */
    if (u->all > u->maxRatio) u->maxRatio = u->all * 4;
    if ((u64)u->n > u->maxFiles) u->maxFiles = (u64)u->n * 4;
    return 1;
}
static int un_entry(void *c, const Entry *e, const wchar_t *name) {
    Un *u = c; wchar_t j[2500], o[600]; swprintf(j, 2500, L"%ls%ls%ls", u->base, u->base[0] ? L"/" : L"", name); name_clean(j, o, 600); if (!o[0]) lstrcpyW(o, L"file");
    if (u->n == u->cap) { int k = u->cap * 2 + 256; Got *g = realloc(u->g, (size_t)k * sizeof *g); if (!g) { u->k->stop = B_NOMEM; return 0; } u->g = g; u->cap = k; }
    u->g[u->n] = (Got){ .name = _wcsdup(o), .off = u->tmp ? file_size(u->tmp) : 0, .mtime = e->mtime, .depth = u->depth }; if (!u->g[u->n].name) { u->k->stop = B_NOMEM; return 0; }
    u->n++; if (u->entry && !u->entry(u->to, o, e->mtime)) { u->k->stop = B_FULL; return 0; } return room(u, 0);
}
static int un_data(void *c, const u8 *p, size_t n) {
    Un *u = c; if (u->pr->cancel) { u->k->stop = B_STOP; return 0; } if (!room(u, n)) return 0;
    if (u->tmp ? !file_add(u->tmp, p, n) : !u->data(u->to, p, n)) { u->k->stop = B_FULL; return 0; } u->g[u->n - 1].size += n; return 1;
}
static int un_end(void *c) { Un *u = c; if (u->end && !u->end(u->to)) { u->k->stop = B_FULL; return 0; } return 1; }
static void cut(Un *u, int n) { while (u->n > n) free(u->g[--u->n].name); }
static void un_free(Un *u) { for (int i = 0; i < u->n; i++) SecureZeroMemory(u->g[i].name, wcslen(u->g[i].name) * 2); cut(u, 0); free(u->g); file_free(u->tmp); }
static int is_wrap(const wchar_t *d) { static const wchar_t *w[] = { L".zip", L".7z", L".rar", L".tar", L".gz", L".tgz", L".xz", L".txz", L".bz2", L".tbz2", L".zst", L".cab", L".bin" }; for (int i = 0; i < 13; i++) if (!_wcsicmp(d, w[i])) return 1; return 0; }
static void folder_of(const wchar_t *name, wchar_t *o) {     /* "site/old.tar.gz" unpacks into "site/old" */
    lstrcpynW(o, name, 600); for (int i = 0; i < 2; i++) { wchar_t *d = wcsrchr(o, '.'), *s = wcsrchr(o, '/'); if (!d || d == o || (s && d <= s + 1) || !is_wrap(d) || (i && _wcsicmp(d, L".tar"))) break; *d = 0; }
}
static void set_cmd(Cmd *c, u32 op, const wchar_t *name, const char *pass) { memset(c, 0, sizeof *c); c->op = op; lstrcpynW(c->name, name, 600); if (pass) lstrcpynA(c->pass, pass, sizeof c->pass); }
static void inner(Un *u, Box *b, Sink *k, Cmd *c) {          /* opens archives among what came out, and archives inside those, until only real files are left */
    Io *io = io_open(u->tmp); if (!io) return;
    for (int i = 0; i < u->n && !u->pr->cancel; i++) {
        Got g = u->g[i]; u8 h[512]; size_t l = g.size < 512 ? (size_t)g.size : 512; if (g.depth >= 16 || l < 22 || !io_read(io, g.off, h, l) || !is_archive(h, l)) continue;
        wchar_t into[600]; int was = u->n; u64 all = u->all; From s = { .io = io, .base = g.off, .size = g.size }; Done d; folder_of(g.name, into); u->base = into; u->depth = g.depth + 1; set_cmd(c, DO_UNPACK, g.name, u->how->pass); c->nested = 1; k->stop = 0;
        InterlockedExchangeAdd64(&u->pr->total, (LONG64)g.size); (void)all; u32 r = talk(b, c, &s, k, u->pr, &d); u->base = L"";
        if (r == B_STOP || r == B_FULL || r == B_LIMIT || r == B_START) { u->how->code = r; break; }
        if (r != B_OK) { cut(u, was); continue; }            /* locked, damaged or a document: it stays as it is */
        u->how->skipped += d.skipped; u->g[i].dead = 1;
        if (u->n == was + 1) { const wchar_t *x = wcsrchr(u->g[was].name, '/'), *y = wcsrchr(into, '/'); wchar_t t[600]; size_t p = y ? (size_t)(y - into) + 1 : 0; if (h[0] == 0x1F || h[0] == 'B' || h[0] == 0xFD || h[0] == 0x28) if (x && (size_t)(x - u->g[was].name) == wcslen(into)) { swprintf(t, 600, L"%.*ls%ls", (int)p, into, x + 1); wchar_t *z = _wcsdup(t); if (z) { free(u->g[was].name); u->g[was].name = z; } } }     /* "a.txt.gz" is just "a.txt", not a folder */
    }
    io_close(io);
}
static u32 run(Un *u, From *s, const wchar_t *name, int deep) {
    Box b = {0}; Sink k = { .ctx = u, .entry = un_entry, .data = un_data, .end = un_end }; Cmd *c = malloc(sizeof *c); Done d; if (!c) return B_NOMEM;
    u->k = &k; u->in = s->size; u->maxOut = u->how->maxOut ? u->how->maxOut : 20 * GB; u->maxFiles = u->how->maxFiles ? u->how->maxFiles : 200000; u->maxRatio = u->in * 100 > GB ? u->in * 100 : GB;        /* up to 1 GB does no harm, however small it was */ if (!u->base) u->base = L"";
    InterlockedExchange64(&u->pr->done, 0); InterlockedExchange64(&u->pr->total, (LONG64)s->size + 1); set_cmd(c, DO_UNPACK, name, u->how->pass);
    u->how->code = talk(&b, c, s, &k, u->pr, &d); u->how->skipped = d.skipped; u->how->unsure = d.unsure; if (u->how->code == B_OK && deep) inner(u, &b, &k, c);
    bb_end(&b); SecureZeroMemory(c, sizeof *c); free(c); if (u->pr->cancel) u->how->code = B_STOP; return u->how->code;
}
static int from_open(From *s, File *f, const wchar_t *path) {
    LARGE_INTEGER z; memset(s, 0, sizeof *s); if (f) { s->size = file_size(f); return (s->io = io_open(f)) != NULL; }
    s->h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL); if (s->h == INVALID_HANDLE_VALUE) { s->h = NULL; return 0; } if (!GetFileSizeEx(s->h, &z)) return 0; s->size = (u64)z.QuadPart; return 1;
}
static void from_close(From *s) { io_close(s->io); if (s->h) CloseHandle(s->h); }
Peek *bb_open(File *f, const wchar_t *path, const wchar_t *name, BoxHow *how, Prog *pr) {
    Un u = { .how = how, .pr = pr }; From s; Peek *a = NULL; how->code = B_READ; how->skipped = how->unsure = 0;
    if (from_open(&s, f, path) && (u.tmp = temp_new()) && run(&u, &s, name, how->deep) == B_OK && (a = peek_new(u.tmp)))
        for (int i = 0; i < u.n; i++) { PeekItem t = { .size = u.g[i].size, .csize = u.g[i].size, .mtime = u.g[i].mtime, .at = u.g[i].off }; if (!u.g[i].dead && !peek_add(a, u.g[i].name, &t)) { peek_free(a); a = NULL; how->code = B_NOMEM; break; } }
    if (a && !peek_count(a)) { peek_free(a); a = NULL; how->code = B_EMPTY; }
    from_close(&s); un_free(&u); if (!a && how->code != B_STOP && !pr->cancel) fail(pr, bb_why(how->code)); return a;
}

/* ---------- .zip and other compressed files kept in the vault ---------- */
static int li_entry(void *c, const Entry *e, const wchar_t *n) { PeekItem t = { .size = e->size, .csize = e->size, .mtime = e->mtime, .at = e->index }; return peek_add(c, n, &t); }
static int li_data(void *c, const u8 *p, size_t n) { (void)c; (void)p; (void)n; return 0; }
static int li_end(void *c) { (void)c; return 1; }
Peek *zip_look(File *f, const wchar_t *name, BoxHow *how, Prog *pr) {         /* a .zip has a list of what is in it, so nothing is unpacked yet */
    From s; Box b = {0}; Cmd *c = malloc(sizeof *c); Done d; Peek *a = peek_new(f); Sink k = { .ctx = a, .entry = li_entry, .data = li_data, .end = li_end, .stop = B_NOMEM }; how->code = B_NOMEM; u8 h[4] = {0};
    if (from_open(&s, f, NULL) && a && c) { set_cmd(c, DO_LIST, name, how->pass); InterlockedExchange64(&pr->done, 0); InterlockedExchange64(&pr->total, (LONG64)s.size + 1); if (s.size < 4 || !from_read(&s, 0, h, 4) || h[0] != 'P') how->code = B_DAMAGED; else how->code = talk(&b, c, &s, &k, pr, &d); bb_end(&b); }
    from_close(&s); if (c) SecureZeroMemory(c, sizeof *c); free(c); if (how->code != B_OK) { peek_free(a); a = NULL; } else peek_lazy(a, name, how->pass); return a;
}
static int on_file(void *c, const u8 *p, size_t n) { Un *u = c; if (u->pr->cancel || u->all + n > u->maxOut) { u->k->stop = B_DAMAGED; return 0; } u->all += n; if (!file_add(u->tmp, p, n)) { u->k->stop = B_FULL; return 0; } return 1; }
static int one_entry(void *c, const Entry *e, const wchar_t *n) { (void)n; Un *u = c; (void)e; return u->n++ == 0; }
File *zip_take(File *f, const wchar_t *name, const char *pass, const PeekItem *t, Prog *pr) {
    From s; Box b = {0}; Cmd *c = malloc(sizeof *c); Done d; Un u = { .pr = pr, .tmp = temp_new(), .maxOut = t->size }; Sink k = { .ctx = &u, .entry = one_entry, .data = on_file, .end = li_end, .stop = B_DAMAGED }; u32 r = B_NOMEM; u.k = &k;
    if (from_open(&s, f, NULL) && c && u.tmp) { set_cmd(c, DO_GET, name, pass); c->index = (u32)t->at; InterlockedExchange64(&pr->done, 0); InterlockedExchange64(&pr->total, (LONG64)s.size + 1); r = talk(&b, c, &s, &k, pr, &d); bb_end(&b); }
    from_close(&s); if (c) SecureZeroMemory(c, sizeof *c); free(c); if (r == B_OK && (u.n != 1 || u.all != t->size)) r = B_DAMAGED;
    if (r != B_OK) { file_free(u.tmp); if (r != B_STOP && !pr->cancel) fail(pr, bb_why(r)); return NULL; } return u.tmp;
}
int bb_extract(File *f, const wchar_t *name, const wchar_t *into, BoxHow *how, Prog *pr, int (*entry)(void *, const wchar_t *, u64), int (*data)(void *, const u8 *, size_t), int (*end)(void *), void *to) {
    From s; Un u = { .how = how, .pr = pr, .base = into, .entry = entry, .data = data, .end = end, .to = to }; how->code = B_READ; if (from_open(&s, f, NULL)) run(&u, &s, name, 0); from_close(&s); int n = u.n; un_free(&u); return how->code == B_OK ? n : 0;
}

/* ---------- looking at files that came out ---------- */
File *bb_table(File *f, const wchar_t *name, int json, Peek **many, Prog *pr) {
    BoxHow how = {0}; Un u = { .how = &how, .pr = pr, .tmp = temp_new(), .base = L"", .maxOut = 20 * GB, .maxFiles = 1000, .maxRatio = ~0ull }; From s; Box b = {0}; Cmd *c = malloc(sizeof *c); Done d; Sink k = { .ctx = &u, .entry = un_entry, .data = un_data, .end = un_end }; u32 r = B_NOMEM; File *one = NULL; u.k = &k; *many = NULL;
    if (from_open(&s, f, NULL) && c && u.tmp) { u.in = s.size; set_cmd(c, DO_TABLES, name, NULL); c->json = (u32)json; InterlockedExchange64(&pr->done, 0); InterlockedExchange64(&pr->total, (LONG64)s.size + 1); r = talk(&b, c, &s, &k, pr, &d); bb_end(&b); }
    from_close(&s); free(c);
    if (r == B_OK && u.n == 1) one = file_ref(u.tmp);
    else if (r == B_OK && (*many = peek_new(u.tmp))) for (int i = 0; i < u.n; i++) { PeekItem t = { .size = u.g[i].size, .csize = u.g[i].size, .at = u.g[i].off }; if (!peek_add(*many, u.g[i].name, &t)) break; }
    un_free(&u); if (r != B_OK && r != B_STOP && !pr->cancel) fail(pr, r == B_CRASH || r == B_START || r == B_FULL ? bb_why(r) : L"This table could not be opened. It may be damaged, locked with a password, or too big."); return one;
}
typedef struct { BoxPic *p; u64 at, all; } Px;
static int px_pic(void *c, const Pic *h) { Px *x = c; if (!h->w || !h->h || h->w > 100000 || h->h > 100000 || (u64)h->w * h->h > 250000000ull) return 0; x->all = (u64)h->w * h->h * 4; x->p->w = h->w; x->p->h = h->h; return (x->p->px = VirtualAlloc(NULL, (size_t)x->all, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) != NULL; }
static int px_data(void *c, const u8 *p, size_t n) { Px *x = c; if (n > x->all - x->at) return 0; memcpy(x->p->px + x->at, p, n); x->at += n; return 1; }
int bb_picture(File *f, BoxPic *o, Prog *pr) {
    Px x = { .p = o }; From s; Box b = {0}; Cmd *c = malloc(sizeof *c); Done d; Sink k = { .ctx = &x, .data = px_data, .pic = px_pic, .stop = B_DAMAGED }; u32 r = B_NOMEM; memset(o, 0, sizeof *o);
    if (from_open(&s, f, NULL) && c) { set_cmd(c, DO_PICTURE, L"", NULL); InterlockedExchange64(&pr->done, 0); InterlockedExchange64(&pr->total, (LONG64)s.size + 1); r = talk(&b, c, &s, &k, pr, &d); bb_end(&b); }
    from_close(&s); free(c); if (r == B_OK && x.at == x.all && x.all) return 1;
    if (o->px) VirtualFree(o->px, 0, MEM_RELEASE);
    o->px = NULL; if (r != B_STOP && !pr->cancel) fail(pr, r == B_CRASH || r == B_START ? bb_why(r) : L"This picture could not be opened. It may be damaged, or of a type this computer cannot show."); return 0;
}

#ifndef __linux__
/* ---------- the virus scanner ---------- */
int bb_scan(File *f, const wchar_t *name, Prog *pr) {
    static HRESULT (WINAPI *init)(LPCWSTR, void **), (WINAPI *scan)(void *, void *, ULONG, LPCWSTR, void *, int *); static void (WINAPI *uninit)(void *); enum { PART = 64 << 20, OVER = 1 << 20 };
    HMODULE m = LoadLibraryExW(L"amsi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32); void *c = NULL; int res = 1; u64 n = file_size(f), at = 0; if (!n) return 1;
    if (!m || !(*(FARPROC *)&init = GetProcAddress(m, "AmsiInitialize")) || !(*(FARPROC *)&scan = GetProcAddress(m, "AmsiScanBuffer")) || !(*(FARPROC *)&uninit = GetProcAddress(m, "AmsiUninitialize")) || FAILED(init(L"BLCIT", &c))) return -1;
    size_t cap = n < PART ? (size_t)n : PART; Io *io = io_open(f); u8 *b = malloc(cap); if (!io || !b) res = -1;
    while (res == 1 && !pr->cancel) {
        size_t k = n - at < cap ? (size_t)(n - at) : cap; int r = 0; if (!io_read(io, at, b, k) || FAILED(scan(c, b, (ULONG)k, name, NULL, &r))) { res = -1; break; }
        if (r >= 32768 || (r >= 0x4000 && r <= 0x4FFF)) res = 0;                     /* known to be harmful, or not allowed on this PC */
        if (at + k >= n) break;
        at += k - OVER;                                      /* big files go in parts that overlap */
    }
    if (b) { SecureZeroMemory(b, cap); free(b); }
    io_close(io); uninit(c); return res;
}
#endif
int bb_can_run(const wchar_t *name) {
    static const wchar_t *x[] = { L"exe", L"com", L"scr", L"msi", L"msix", L"appx", L"dll", L"sys", L"cpl", L"bat", L"cmd", L"ps1", L"psm1", L"vbs", L"vbe", L"js", L"jse", L"wsf", L"wsh", L"hta", L"lnk", L"url", L"reg", L"jar", L"py", L"sh", L"php", L"apk", L"docm", L"dotm", L"xlsm", L"xltm", L"xlam", L"pptm", L"chm", L"iso", L"img", L"vhd", L"vhdx" };
    const wchar_t *d = wcsrchr(name, '.'); if (d) for (size_t i = 0; i < sizeof x / sizeof *x; i++) if (!_wcsicmp(d + 1, x[i])) return 1;
    return 0;
}
