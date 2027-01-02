/* Files, locks, threads and UTF-16 text for the vault engine on Linux. See win/windows.h. */
#include "win/windows.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>
#include <glib.h>

enum { O_FILE, O_THREAD, O_SEM, O_EVENT, O_FIND };
struct WObj {
    int kind, fd, joined, goes, fresh; char *path;        /* goes: delete when closed. fresh: its folder entry is not yet safe on disk */
    pthread_t th; pthread_mutex_t m; pthread_cond_t cv; LONG n;
    DIR *dir; char *glob;
};
static __thread DWORD last;
DWORD GetLastError(void) { return last; }
static int oops(void) { last = errno == ENOENT || errno == ENOTDIR ? ERROR_FILE_NOT_FOUND : errno == EACCES || errno == EPERM || errno == EROFS ? ERROR_ACCESS_DENIED : ERROR_OTHER; return 0; }

/* ---------- UTF-16 ---------- */
size_t w_len(const wchar_t *s) { size_t n = 0; while (s[n]) n++; return n; }
int lstrlenW(const wchar_t *s) { return s ? (int)w_len(s) : 0; }
wchar_t *w_chr(const wchar_t *s, int c) { for (;; s++) { if (*s == (wchar_t)c) return (wchar_t *)s; if (!*s) return NULL; } }
wchar_t *w_rchr(const wchar_t *s, int c) { const wchar_t *r = NULL; for (;; s++) { if (*s == (wchar_t)c) r = s; if (!*s) return (wchar_t *)r; } }
wchar_t *w_str(const wchar_t *s, const wchar_t *t) { size_t n = w_len(t); for (;; s++) { if (!w_ncmp(s, t, n)) return (wchar_t *)s; if (!*s) return NULL; } }
wchar_t *w_pbrk(const wchar_t *s, const wchar_t *set) { for (; *s; s++) if (w_chr(set, *s)) return (wchar_t *)s; return NULL; }
wchar_t *w_dup(const wchar_t *s) { size_t n = (w_len(s) + 1) * 2; wchar_t *o = malloc(n); if (o) memcpy(o, s, n); return o; }
int w_ncmp(const wchar_t *a, const wchar_t *b, size_t n) { for (; n; n--, a++, b++) { if (*a != *b) return *a < *b ? -1 : 1; if (!*a) break; } return 0; }
int lstrcmpW(const wchar_t *a, const wchar_t *b) { return w_ncmp(a, b, (size_t)-1); }
static uint32_t fold(wchar_t c) { return c < 128 ? (c >= 'A' && c <= 'Z' ? c + 32u : c) : c >= 0xD800 && c < 0xE000 ? c : g_unichar_tolower(g_unichar_toupper(c)); }
int w_nicmp(const wchar_t *a, const wchar_t *b, size_t n) { for (; n; n--, a++, b++) { uint32_t x = fold(*a), y = fold(*b); if (x != y) return x < y ? -1 : 1; if (!*a) break; } return 0; }
int lstrcmpiW(const wchar_t *a, const wchar_t *b) { return w_nicmp(a, b, (size_t)-1); }
wchar_t *lstrcpyW(wchar_t *o, const wchar_t *s) { memmove(o, s, (w_len(s) + 1) * 2); return o; }
wchar_t *lstrcatW(wchar_t *o, const wchar_t *s) { lstrcpyW(o + w_len(o), s); return o; }
wchar_t *lstrcpynW(wchar_t *o, const wchar_t *s, int cap) { if (cap < 1) return o; int n = 0; while (n < cap - 1 && s[n]) n++; memmove(o, s, (size_t)n * 2); o[n] = 0; return o; }

/* One character from UTF-8. Returns its bytes, or 0 if it is not valid. */
static int u8_get(const unsigned char *s, size_t n, uint32_t *c) {
    if (s[0] < 0x80) { *c = s[0]; return 1; }
    int k = s[0] >= 0xC2 && s[0] < 0xE0 ? 2 : s[0] >= 0xE0 && s[0] < 0xF0 ? 3 : s[0] >= 0xF0 && s[0] < 0xF5 ? 4 : 0; if (!k || n < (size_t)k) return 0;
    uint32_t v = s[0] & (0xFF >> (k + 1)); for (int i = 1; i < k; i++) { if ((s[i] & 0xC0) != 0x80) return 0; v = v << 6 | (s[i] & 63); }
    if ((k == 3 && v < 0x800) || (k == 4 && (v < 0x10000 || v > 0x10FFFF)) || (v >= 0xD800 && v < 0xE000)) return 0;
    *c = v; return k;
}
static int u8_put(uint32_t c, char *o) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63)); return 4;
}
/* Everything that is not UTF-8 is read as Latin-1: only used to show old text, never to store names. */
int MultiByteToWideChar(UINT cp, DWORD flags, const char *s, int n, wchar_t *o, int cap) {
    const unsigned char *p = (const unsigned char *)s; size_t l = n < 0 ? strlen(s) + 1 : (size_t)n; int k = 0;
    for (size_t i = 0; i < l;) {
        uint32_t c; int b = cp == CP_UTF8 ? u8_get(p + i, l - i, &c) : (c = p[i], 1);
        if (!b) { if (flags & MB_ERR_INVALID_CHARS) return 0; c = 0xFFFD; b = 1; }
        int w = c > 0xFFFF ? 2 : 1; if (cap) { if (k + w > cap) return 0; if (w == 1) o[k] = (wchar_t)c; else { o[k] = (wchar_t)(0xD800 + ((c - 0x10000) >> 10)); o[k + 1] = (wchar_t)(0xDC00 + ((c - 0x10000) & 1023)); } }
        k += w; i += (size_t)b;
    }
    return k;
}
int WideCharToMultiByte(UINT cp, DWORD flags, const wchar_t *s, int n, char *o, int cap, const char *d, BOOL *lost) {
    (void)cp; (void)flags; (void)d; (void)lost; size_t l = n < 0 ? w_len(s) + 1 : (size_t)n; int k = 0;
    for (size_t i = 0; i < l; i++) {
        uint32_t c = s[i]; char t[4]; if (c >= 0xD800 && c < 0xDC00 && i + 1 < l && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00u); else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        int b = u8_put(c, t); if (cap) { if (k + b > cap) return 0; memcpy(o + k, t, (size_t)b); } k += b;
    }
    return k;
}
/* A byte that is not UTF-8 becomes U+DC80 and up, which no real text has; a real \ becomes U+F05C. */
int w_path(const char *p, wchar_t *o, int cap) {
    const unsigned char *s = (const unsigned char *)p; size_t l = strlen(p); int k = 0;
    for (size_t i = 0; i < l;) {
        uint32_t c; int b = u8_get(s + i, l - i, &c); if (!b) { c = 0xDC00u + s[i]; b = 1; } else if (c == '/') c = '\\'; else if (c == '\\') c = 0xF05C;
        if (k + 3 > cap) { o[0] = 0; return 0; }
        if (c > 0xFFFF) { o[k++] = (wchar_t)(0xD800 + ((c - 0x10000) >> 10)); o[k++] = (wchar_t)(0xDC00 + ((c - 0x10000) & 1023)); } else o[k++] = (wchar_t)c;
        i += (size_t)b;
    }
    o[k] = 0; return 1;
}
char *w_unpath(const wchar_t *p) {
    size_t l = w_len(p), k = 0; char *o = malloc(l * 3 + 1); if (!o) return NULL;
    for (size_t i = 0; i < l; i++) {
        uint32_t c = p[i];
        if (c >= 0xDC80 && c < 0xDD00) { o[k++] = (char)(c - 0xDC00); continue; }
        if (c >= 0xD800 && c < 0xDC00 && p[i + 1] >= 0xDC00 && p[i + 1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (p[++i] - 0xDC00u); else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        else if (c == '\\') c = '/'; else if (c == 0xF05C) c = '\\';
        k += (size_t)u8_put(c, o + k);
    }
    o[k] = 0; return o;
}
int w_vsprintf(wchar_t *o, size_t cap, const wchar_t *f, va_list a) {
    size_t k = 0; int full = 0;
#define OUT(c) do { if (k + 1 < cap) o[k++] = (wchar_t)(c); else full = 1; } while (0)
    while (*f) {
        if (*f != '%') { OUT(*f); f++; continue; }
        if (f[1] == '%') { OUT('%'); f += 2; continue; }
        char s[32], t[400]; int n = 0, width = 0, prec = -1, longs = 0, half = 0, left = 0; s[n++] = *f++;
        while (*f && w_chr(L"-+ #0", *f)) { left |= *f == '-'; s[n++] = (char)*f++; }
        if (*f == '*') { width = va_arg(a, int); f++; } else while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        if (*f == '.') { f++; prec = 0; if (*f == '*') { prec = va_arg(a, int); f++; } else while (*f >= '0' && *f <= '9') prec = prec * 10 + *f++ - '0'; }
        while (*f == 'l' || *f == 'h' || *f == 'z') { if (*f == 'h') half = 1; else longs += *f == 'z' ? 2 : 1; f++; }
        char c = (char)*f++; if (width) n += sprintf(s + n, "%d", width); if (prec >= 0 && c != 's') n += sprintf(s + n, ".%d", prec);
        if (c == 's' && !half && longs) { const wchar_t *p = va_arg(a, const wchar_t *); int l = 0; while ((prec < 0 || l < prec) && p[l]) l++; if (!left) for (int i = l; i < width; i++) OUT(' '); for (int i = 0; i < l; i++) OUT(p[i]); if (left) for (int i = l; i < width; i++) OUT(' '); continue; }
        if (c == 's') { const char *p = va_arg(a, const char *); wchar_t q[2]; for (size_t i = 0, z = strlen(p); i < z && (prec < 0 || i < (size_t)prec);) { uint32_t u; int b = u8_get((const unsigned char *)p + i, z - i, &u); if (!b) { u = 0xFFFD; b = 1; } int w = MultiByteToWideChar(CP_UTF8, 0, p + i, b, q, 2); for (int j = 0; j < w; j++) OUT(q[j]); i += (size_t)b; } continue; }
        if (c == 'c') { OUT(va_arg(a, int)); continue; }
        if (strchr("fgeFGE", c)) { s[n++] = c; s[n] = 0; snprintf(t, sizeof t, s, va_arg(a, double)); }
        else { if (longs > 1) { s[n++] = 'l'; s[n++] = 'l'; } else if (longs) s[n++] = 'l'; s[n++] = c; s[n] = 0;
            if (c == 'd' || c == 'i') { if (longs) snprintf(t, sizeof t, s, longs > 1 ? va_arg(a, long long) : (long long)va_arg(a, int)); else snprintf(t, sizeof t, s, va_arg(a, int)); }       /* long is 32 bits on Windows */
            else if (longs) snprintf(t, sizeof t, s, longs > 1 ? va_arg(a, unsigned long long) : (unsigned long long)va_arg(a, unsigned)); else snprintf(t, sizeof t, s, va_arg(a, unsigned)); }
        for (char *p = t; *p; p++) OUT(*p);
    }
    if (cap) o[k] = 0;
    return full ? -1 : (int)k;
}
int w_sprintf(wchar_t *o, size_t cap, const wchar_t *f, ...) { va_list a; va_start(a, f); int n = w_vsprintf(o, cap, f, a); va_end(a); return n; }
double w_tof(const wchar_t *s) { char t[64]; int i = 0; for (; s[i] && i < 63; i++) t[i] = (char)s[i]; t[i] = 0; return strtod(t, NULL); }

/* ---------- time ---------- */
#define EPOCH 116444736000000000ull
static FILETIME ft_of(struct timespec t) { uint64_t v = (uint64_t)((int64_t)t.tv_sec * 10000000 + t.tv_nsec / 100 + (int64_t)EPOCH); return (FILETIME){ (DWORD)v, (DWORD)(v >> 32) }; }
void GetSystemTimeAsFileTime(FILETIME *f) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); *f = ft_of(t); }
ULONGLONG GetTickCount64(void) { struct timespec t; clock_gettime(CLOCK_BOOTTIME, &t); return (ULONGLONG)t.tv_sec * 1000 + (ULONGLONG)t.tv_nsec / 1000000; }
void Sleep(DWORD ms) { usleep(ms * 1000); }
BOOL FileTimeToLocalFileTime(const FILETIME *f, FILETIME *o) { uint64_t v = (uint64_t)f->dwHighDateTime << 32 | f->dwLowDateTime; time_t s = (time_t)((int64_t)(v / 10000000) - 11644473600ll); struct tm t; if (!localtime_r(&s, &t)) return FALSE; v += (uint64_t)((int64_t)t.tm_gmtoff * 10000000); *o = (FILETIME){ (DWORD)v, (DWORD)(v >> 32) }; return TRUE; }
BOOL FileTimeToDosDateTime(const FILETIME *f, WORD *d, WORD *o) { uint64_t v = (uint64_t)f->dwHighDateTime << 32 | f->dwLowDateTime; time_t s = (time_t)((int64_t)(v / 10000000) - 11644473600ll); struct tm t; if (!gmtime_r(&s, &t) || t.tm_year < 80 || t.tm_year > 207) return FALSE; *d = (WORD)((t.tm_year - 80) << 9 | (t.tm_mon + 1) << 5 | t.tm_mday); *o = (WORD)(t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec / 2); return TRUE; }

/* ---------- files ---------- */
static HANDLE obj(int kind) { HANDLE h = calloc(1, sizeof *h); if (h) { h->kind = kind; h->fd = -1; } return h; }
static void sync_parent(const char *path) {
    char *p = strdup(path), *s = p ? strrchr(p, '/') : NULL; if (s) { s[s == p] = 0; int d = open(p, O_RDONLY | O_DIRECTORY | O_CLOEXEC); if (d >= 0) { fsync(d); close(d); } } free(p);
}
static int parent_writable(const char *path) { char *p = strdup(path), *s = p ? strrchr(p, '/') : NULL; int ok = 1; if (s) { s[s == p] = 0; ok = !access(p, W_OK); } free(p); return ok; }
/* Is the file we hold still the one under that name? */
static int still(int fd, const char *path) { struct stat a, b; return !fstat(fd, &a) && !lstat(path, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev; }
HANDLE w_fd(int fd) { HANDLE h = obj(O_FILE); if (h) h->fd = fd; return h; }
/* Windows' sharing rules become a lock on the whole file: a holder that shares nothing keeps every other BLCIT out. */
HANDLE CreateFileW(const wchar_t *wp, DWORD access_, DWORD share, void *sa, DWORD how, DWORD flags, HANDLE t) {
    (void)sa; (void)t; char *p = w_unpath(wp); HANDLE h = p ? obj(O_FILE) : NULL; struct stat st; int wr = (access_ & GENERIC_WRITE) != 0, rd = (access_ & GENERIC_READ) != 0;
    if (!h) { free(p); last = ERROR_OTHER; return INVALID_HANDLE_VALUE; }
    int f = O_CLOEXEC | O_NOCTTY | O_NONBLOCK | (wr ? rd ? O_RDWR : O_WRONLY : O_RDONLY) | (how == CREATE_NEW ? O_CREAT | O_EXCL : how == CREATE_ALWAYS || how == OPEN_ALWAYS ? O_CREAT : 0); h->path = p;
    for (int i = 0; i < 20; i++) {
        h->fd = open(p, f, 0600); if (h->fd < 0) { oops(); goto bad; }
        if (fstat(h->fd, &st) || !S_ISREG(st.st_mode)) { last = ERROR_ACCESS_DENIED; goto bad; }
        if ((access_ & DELETE) && !(flags & FILE_FLAG_DELETE_ON_CLOSE) && how == OPEN_EXISTING && !parent_writable(p)) { last = ERROR_ACCESS_DENIED; goto bad; }
        if (!(share & FILE_SHARE_WRITE) && flock(h->fd, (wr || !share ? LOCK_EX : LOCK_SH) | LOCK_NB) && errno == EWOULDBLOCK) { last = ERROR_SHARING_VIOLATION; goto bad; }
        if (how != OPEN_ALWAYS || still(h->fd, p)) break;                  /* another program deleted it between our two steps: make it again */
        close(h->fd); h->fd = -1;
    }
    if (h->fd < 0) { last = ERROR_SHARING_VIOLATION; goto bad; }
    if (how == CREATE_ALWAYS && ftruncate(h->fd, 0)) { oops(); goto bad; }
    h->fresh = how != OPEN_EXISTING;
    if (flags & FILE_FLAG_DELETE_ON_CLOSE) { if (how == CREATE_NEW) unlink(p); else h->goes = 1; }          /* scratch files lose their name at once, so even a crash leaves nothing */
    return h;
bad: if (h->fd >= 0) close(h->fd); free(h->path); free(h); return INVALID_HANDLE_VALUE;
}
HANDLE ReOpenFile(HANDLE h, DWORD a, DWORD s, DWORD f) { (void)a; (void)s; (void)f; HANDLE n = obj(O_FILE); if (!n) return INVALID_HANDLE_VALUE; n->fd = fcntl(h->fd, F_DUPFD_CLOEXEC, 3); if (n->fd < 0) { oops(); free(n); return INVALID_HANDLE_VALUE; } return n; }
BOOL CloseHandle(HANDLE h) {
    if (!h || h == INVALID_HANDLE_VALUE || h->kind == O_EVENT) return FALSE;
    if (h->kind == O_FILE) { if (h->goes && still(h->fd, h->path)) unlink(h->path); close(h->fd); }
    if (h->kind == O_THREAD && !h->joined) pthread_detach(h->th);
    if (h->kind == O_SEM) { pthread_mutex_destroy(&h->m); pthread_cond_destroy(&h->cv); }
    free(h->path); free(h); return TRUE;
}
BOOL ReadFile(HANDLE h, void *b, DWORD n, DWORD *got, OVERLAPPED *o) {
    ssize_t k; do k = o ? pread(h->fd, b, n, (off_t)((uint64_t)o->OffsetHigh << 32 | o->Offset)) : read(h->fd, b, n); while (k < 0 && errno == EINTR);
    if (k < 0) { oops(); k = 0; if (got) *got = 0; if (o) o->got = 0; return FALSE; } if (got) *got = (DWORD)k; if (o) o->got = (DWORD)k; return TRUE;
}
BOOL WriteFile(HANDLE h, const void *b, DWORD n, DWORD *put, OVERLAPPED *o) {
    ssize_t k; do k = o ? pwrite(h->fd, b, n, (off_t)((uint64_t)o->OffsetHigh << 32 | o->Offset)) : write(h->fd, b, n); while (k < 0 && errno == EINTR);
    if (k < 0) { oops(); if (put) *put = 0; if (o) o->got = 0; return FALSE; } if (put) *put = (DWORD)k; if (o) o->got = (DWORD)k; return TRUE;
}
BOOL GetOverlappedResult(HANDLE h, OVERLAPPED *o, DWORD *got, BOOL wait) { (void)h; (void)wait; *got = o->got; return TRUE; }
BOOL FlushFileBuffers(HANDLE h) { if (fsync(h->fd)) return oops(); if (h->fresh && h->path) { sync_parent(h->path); h->fresh = 0; } return TRUE; }
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *at, DWORD how) { (void)how; off_t r = lseek(h->fd, to.QuadPart, SEEK_SET); if (at) at->QuadPart = r; return r >= 0; }
BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER *s) { struct stat t; if (fstat(h->fd, &t)) return oops(); s->QuadPart = t.st_size; return TRUE; }
BOOL GetFileInformationByHandle(HANDLE h, BY_HANDLE_FILE_INFORMATION *i) {
    struct stat t; if (fstat(h->fd, &t)) return oops(); memset(i, 0, sizeof *i); i->nFileSizeHigh = (DWORD)((uint64_t)t.st_size >> 32); i->nFileSizeLow = (DWORD)t.st_size; i->nNumberOfLinks = (DWORD)t.st_nlink; i->ftLastWriteTime = ft_of(t.st_mtim); return TRUE;
}
static int move(const char *a, const char *b, int replace) {
    if (replace) return !rename(a, b) || oops();
    if (!syscall(SYS_renameat2, AT_FDCWD, a, AT_FDCWD, b, 1u)) return 1;      /* 1: never replace */
    if (errno != EINVAL && errno != ENOSYS) return oops();
    struct stat t; if (!lstat(b, &t)) { errno = EEXIST; return oops(); } return !rename(a, b) || oops();           /* some USB file systems cannot do it in one step */
}
BOOL SetFileInformationByHandle(HANDLE h, int what, void *p, DWORD n) {
    (void)n; if (what == FileEndOfFileInfo) return !ftruncate(h->fd, ((FILE_END_OF_FILE_INFO *)p)->EndOfFile.QuadPart) || oops();
    if (!h->path || !still(h->fd, h->path)) { last = ERROR_OTHER; return FALSE; }                                /* never touch another file that took its name */
    if (what == FileDispositionInfo) { if (unlink(h->path)) return oops(); sync_parent(h->path); return TRUE; }
    char *to = w_unpath(((FILE_RENAME_INFO *)p)->FileName); if (!to) return FALSE;
    if (!move(h->path, to, 0)) { free(to); return FALSE; } free(h->path); h->path = to; return TRUE;
}
BOOL SetFileTime(HANDLE h, const FILETIME *c, const FILETIME *a, const FILETIME *w) {
    (void)c; (void)a; int64_t v = (int64_t)((uint64_t)w->dwHighDateTime << 32 | w->dwLowDateTime) - (int64_t)EPOCH, s = v / 10000000, r = v % 10000000; if (r < 0) { r += 10000000; s--; }
    struct timespec t[2] = { { 0, UTIME_OMIT }, { s, r * 100 } }; return !futimens(h->fd, t) || oops();
}
static DWORD attrs(const struct stat *t) { return S_ISDIR(t->st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL; }
#define WITH(p, e) char *s_ = w_unpath(p); if (!s_) return 0; BOOL r_ = (e); free(s_); return r_
DWORD GetFileAttributesW(const wchar_t *p) { struct stat t; char *s = w_unpath(p); int ok = s && !stat(s, &t); if (!ok) oops(); free(s); return ok ? attrs(&t) : INVALID_FILE_ATTRIBUTES; }
BOOL SetFileAttributesW(const wchar_t *p, DWORD a) { WITH(p, !chmod(s_, a & FILE_ATTRIBUTE_READONLY ? 0400 : 0600) || oops()); }
BOOL GetFileAttributesExW(const wchar_t *p, int level, void *out) {
    (void)level; struct stat t; WIN32_FILE_ATTRIBUTE_DATA *o = out; char *s = w_unpath(p); int ok = s && !stat(s, &t); if (!ok) oops(); free(s); if (!ok) return FALSE;
    *o = (WIN32_FILE_ATTRIBUTE_DATA){ attrs(&t), ft_of(t.st_mtim), (DWORD)((uint64_t)t.st_size >> 32), (DWORD)t.st_size }; return TRUE;
}
BOOL DeleteFileW(const wchar_t *p) { WITH(p, !unlink(s_) || oops()); }
BOOL CreateDirectoryW(const wchar_t *p, void *sa) { (void)sa; WITH(p, !mkdir(s_, 0700) || oops()); }
BOOL MoveFileExW(const wchar_t *from, const wchar_t *to, DWORD flags) {
    char *a = w_unpath(from), *b = w_unpath(to); int ok = a && b && move(a, b, flags & MOVEFILE_REPLACE_EXISTING); if (ok && (flags & MOVEFILE_WRITE_THROUGH)) sync_parent(b); free(a); free(b); return ok;
}
BOOL CopyFileW(const wchar_t *from, const wchar_t *to, BOOL failIfThere) {
    char *a = w_unpath(from), *b = w_unpath(to), *m = malloc(1 << 20); struct stat t; int in = a ? open(a, O_RDONLY | O_CLOEXEC) : -1, out = -1, ok = 0;
    if (in >= 0 && m && b && !fstat(in, &t) && S_ISREG(t.st_mode) && (out = open(b, O_WRONLY | O_CREAT | O_CLOEXEC | (failIfThere ? O_EXCL : O_TRUNC), 0600)) >= 0) {
        ssize_t n; ok = 1; while (ok && (n = read(in, m, 1 << 20))) { if (n < 0) { ok = errno == EINTR; continue; } for (ssize_t k = 0; ok && k < n;) { ssize_t w = write(out, m + k, (size_t)(n - k)); if (w < 0 && errno == EINTR) continue; if (w <= 0) ok = 0; else k += w; } }
        struct timespec u[2] = { { 0, UTIME_OMIT }, t.st_mtim }; if (ok) { futimens(out, u); ok = !fsync(out); }
    }
    if (!ok) oops();
    if (in >= 0) close(in);
    if (out >= 0) { if (close(out)) ok = 0; if (!ok) unlink(b); }
    free(a); free(b); free(m); return ok;
}
BOOL CopyFileExW(const wchar_t *from, const wchar_t *to, void *cb, void *ctx, BOOL *stop, DWORD flags) { (void)cb; (void)ctx; (void)stop; (void)flags; return CopyFileW(from, to, FALSE); }
BOOL CreateHardLinkW(const wchar_t *to, const wchar_t *from, void *sa) { (void)sa; char *a = w_unpath(from), *b = w_unpath(to); int ok = a && b && !link(a, b); free(a); free(b); return ok; }

/* only the patterns the engine uses: *, *.end and start* */
static int fits(const char *g, const char *n) { const char *s = strchr(g, '*'); size_t a = s ? (size_t)(s - g) : strlen(g), z = s ? strlen(s + 1) : 0, l = strlen(n); return s ? l >= a + z && !strncmp(g, n, a) && !strcmp(n + l - z, s + 1) : !strcmp(g, n); }
BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW *f) {
    struct dirent *e; struct stat t;
    while ((e = readdir(h->dir))) {
        if (!fits(h->glob, e->d_name) || fstatat(dirfd(h->dir), e->d_name, &t, AT_SYMLINK_NOFOLLOW) || S_ISLNK(t.st_mode)) continue;
        *f = (WIN32_FIND_DATAW){ attrs(&t), ft_of(t.st_mtim), (DWORD)((uint64_t)t.st_size >> 32), (DWORD)t.st_size, { 0 } }; if (w_path(e->d_name, f->cFileName, 1100)) return TRUE;
    }
    last = ERROR_FILE_NOT_FOUND; return FALSE;
}
BOOL FindClose(HANDLE h) { closedir(h->dir); free(h->path); free(h); return TRUE; }
HANDLE FindFirstFileW(const wchar_t *pattern, WIN32_FIND_DATAW *f) {
    HANDLE h = obj(O_FIND); char *p = w_unpath(pattern), *s = p ? strrchr(p, '/') : NULL; if (!h || !s) { free(h); free(p); last = ERROR_OTHER; return INVALID_HANDLE_VALUE; }
    *s = 0; h->path = p; h->glob = s + 1; if (!(h->dir = opendir(*p ? p : "/"))) { oops(); if (last == ERROR_FILE_NOT_FOUND) last = ERROR_OTHER; free(p); free(h); return INVALID_HANDLE_VALUE; }     /* a folder that is gone is not an empty folder */
    if (!FindNextFileW(h, f)) { FindClose(h); last = ERROR_FILE_NOT_FOUND; return INVALID_HANDLE_VALUE; } return h;
}
BOOL GetDiskFreeSpaceExW(const wchar_t *dir, ULARGE_INTEGER *mine, ULARGE_INTEGER *all, ULARGE_INTEGER *fr) { (void)all; (void)fr; struct statvfs v; char *s = w_unpath(dir); int ok = s && !statvfs(*s ? s : "/", &v); free(s); if (ok) mine->QuadPart = (ULONGLONG)v.f_bavail * v.f_frsize; return ok; }
BOOL GetVolumePathNameW(const wchar_t *path, wchar_t *root, DWORD cap) { lstrcpynW(root, path, (int)cap); wchar_t *s = w_rchr(root, '\\'); if (s) s[s == root] = 0; return s != NULL; }
BOOL GetVolumeInformationW(const wchar_t *root, wchar_t *name, DWORD nn, DWORD *serial, DWORD *len, DWORD *flags, wchar_t *fs, DWORD nf) {
    (void)name; (void)nn; (void)serial; (void)len; (void)flags; struct statfs v; char *s = w_unpath(root); int ok = s && !statfs(s, &v); free(s); if (ok) lstrcpynW(fs, v.f_type == 0x4d44 ? L"FAT32" : L"other", (int)nf); return ok;
}
DWORD GetTempPathW(DWORD cap, wchar_t *o) {                                /* on the disk, not in /tmp, which is often memory */
    const char *c = g_get_user_cache_dir(); g_mkdir_with_parents(c, 0700); if (!w_path(c, o, (int)cap - 1)) return 0; lstrcatW(o, L"\\"); return (DWORD)w_len(o);
}
BOOL GetComputerNameW(wchar_t *o, DWORD *n) { char h[256] = ""; gethostname(h, 255); wchar_t t[300]; if (!h[0] || !w_path(h, t, 300)) return FALSE; lstrcpynW(o, t, (int)*n); return TRUE; }

/* ---------- memory ---------- */
#define PG 4096u                                                          /* the page before each block remembers its size */
void *VirtualAlloc(void *at, size_t n, DWORD type, DWORD prot) {
    (void)prot; if (at) { uint64_t a = (uintptr_t)at & ~(uint64_t)(PG - 1); return mprotect((void *)a, (uintptr_t)at + n - a, PROT_READ | PROT_WRITE) ? NULL : at; }
    size_t all = n + PG; char *p = mmap(NULL, all, type & MEM_COMMIT ? PROT_READ | PROT_WRITE : PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | (type & MEM_COMMIT ? 0 : MAP_NORESERVE), -1, 0); if (p == MAP_FAILED) return NULL;
    if (mprotect(p, PG, PROT_READ | PROT_WRITE)) { munmap(p, all); return NULL; } *(size_t *)p = all; return p + PG;
}
BOOL VirtualFree(void *p, size_t n, DWORD type) { (void)n; (void)type; char *q = (char *)p - PG; return !munmap(q, *(size_t *)q); }
BOOL VirtualLock(void *p, size_t n) { return !mlock(p, n); }
BOOL VirtualUnlock(void *p, size_t n) { return !munlock(p, n); }
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX *m) { FILE *f = fopen("/proc/meminfo", "r"); char t[200]; unsigned long long k = 1 << 20; if (f) { while (fgets(t, sizeof t, f)) if (!strncmp(t, "MemAvailable:", 13)) { k = 0; for (char *q = t + 13; *q; q++) if (*q >= '0' && *q <= '9') k = k * 10 + (unsigned)(*q - '0'); break; }      /* sscanf would need a newer libc than we ask for */ fclose(f); } m->ullAvailPhys = k * 1024; return TRUE; }
void GetSystemInfo(SYSTEM_INFO *s) { long n = sysconf(_SC_NPROCESSORS_ONLN); s->dwNumberOfProcessors = n < 1 ? 1 : (DWORD)n; }

/* ---------- threads ---------- */
typedef struct { LPTHREAD_START_ROUTINE f; void *a; } Start;
static void *begin(void *p) { Start s = *(Start *)p; free(p); s.f(s.a); return NULL; }
HANDLE CreateThread(void *sa, size_t stack, LPTHREAD_START_ROUTINE f, void *arg, DWORD flags, DWORD *id) {
    (void)sa; (void)stack; (void)flags; (void)id; HANDLE h = obj(O_THREAD); Start *s = malloc(sizeof *s); if (!h || !s) { free(h); free(s); return NULL; }
    *s = (Start){ f, arg }; if (pthread_create(&h->th, NULL, begin, s)) { free(h); free(s); return NULL; } return h;
}
HANDLE CreateEventW(void *sa, BOOL manual, BOOL on, const wchar_t *name) { (void)sa; (void)manual; (void)on; (void)name; static struct WObj e = { .kind = O_EVENT, .fd = -1 }; return &e; }       /* reads and writes here finish before they return, so nobody waits for one */
HANDLE CreateSemaphoreW(void *sa, LONG n, LONG max, const wchar_t *name) { (void)sa; (void)max; (void)name; HANDLE h = obj(O_SEM); if (h) { h->n = n; pthread_mutex_init(&h->m, NULL); pthread_cond_init(&h->cv, NULL); } return h; }
BOOL ReleaseSemaphore(HANDLE h, LONG n, LONG *was) { (void)was; pthread_mutex_lock(&h->m); h->n += n; pthread_cond_broadcast(&h->cv); pthread_mutex_unlock(&h->m); return TRUE; }
DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    (void)ms; if (h->kind == O_THREAD) { if (!h->joined) { pthread_join(h->th, NULL); h->joined = 1; } }
    else if (h->kind == O_SEM) { pthread_mutex_lock(&h->m); while (h->n <= 0) pthread_cond_wait(&h->cv, &h->m); h->n--; pthread_mutex_unlock(&h->m); }
    return 0;
}
DWORD WaitForMultipleObjects(DWORD n, const HANDLE *h, BOOL all, DWORD ms) { (void)all; for (DWORD i = 0; i < n; i++) WaitForSingleObject(h[i], ms); return 0; }
void InitializeCriticalSection(CRITICAL_SECTION *c) { pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(c, &a); pthread_mutexattr_destroy(&a); }
