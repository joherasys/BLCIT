/* Shows a vault file as ordinary memory, decrypting 256 KB at a time when it is touched.
   At most POOL frames are decrypted at once, so files far bigger than RAM work, and nothing readable reaches the disk. */
#include "vault.h"
#include "crypto.h"
#include <stdlib.h>
#include <string.h>

#define FR   (256u << 10)
#define POOL 1024u                    /* 256 MB */
#define NONE 0xFFFFFFFFu
#ifndef MEM_RESERVE_PLACEHOLDER
#define MEM_RESERVE_PLACEHOLDER 0x00040000
#define MEM_REPLACE_PLACEHOLDER 0x00004000
#define MEM_PRESERVE_PLACEHOLDER 0x00000002
#endif
typedef struct { char *at; u64 size, span; Io *io; HANDLE sec; char *alias; u32 frames, next; u32 *holds, *where; SRWLOCK lk; } View;   /* holds: frame -> piece, where: piece -> frame */

typedef PVOID (WINAPI *Alloc2)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, void *, ULONG);
typedef PVOID (WINAPI *Map3)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG, void *, ULONG);
typedef BOOL (WINAPI *Unmap2)(HANDLE, PVOID, ULONG);
static Alloc2 alloc2; static Map3 map3; static Unmap2 unmap2;
static View *views[16]; static SRWLOCK all = SRWLOCK_INIT; static INIT_ONCE once = INIT_ONCE_STATIC_INIT;

static int bring(View *v, u32 piece) {                                   /* 1 = that piece can be read now */
    int ok = 0; AcquireSRWLockExclusive(&v->lk);
    if (v->where[piece] != NONE) ok = 1;                                 /* another thread was faster */
    else {
        u32 f = v->next; char *a = v->alias + (u64)f * FR; u64 off = (u64)piece * FR; size_t n = v->size - off < FR ? (size_t)(v->size - off) : FR;
        v->next = (f + 1) % v->frames;
        if (v->holds[f] != NONE) { u32 old = v->holds[f]; v->holds[f] = NONE; v->where[old] = NONE; unmap2(GetCurrentProcess(), v->at + (u64)old * FR, MEM_PRESERVE_PLACEHOLDER); }
        if (io_read(v->io, off, a, n)) {
            memset(a + n, 0, FR - n);
            VirtualFree(v->at + off, FR, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER);        /* splits this piece off; fails harmlessly the second time */
            if (map3(v->sec, GetCurrentProcess(), v->at + off, (ULONG64)f * FR, FR, MEM_REPLACE_PLACEHOLDER, PAGE_READONLY, NULL, 0)) { v->holds[f] = piece; v->where[piece] = f; ok = 1; }
        }
    }
    ReleaseSRWLockExclusive(&v->lk); return ok;
}
static LONG CALLBACK fault(EXCEPTION_POINTERS *x) {
    EXCEPTION_RECORD *r = x->ExceptionRecord; int ok = 0;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2 || r->ExceptionInformation[0] != 0) return EXCEPTION_CONTINUE_SEARCH;
    char *p = (char *)r->ExceptionInformation[1];
    AcquireSRWLockShared(&all);
    for (int i = 0; i < 16; i++) { View *v = views[i]; if (v && p >= v->at && p < v->at + v->span) { ok = bring(v, (u32)((p - v->at) / FR)); break; } }
    ReleaseSRWLockShared(&all);
    return ok ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}
static BOOL CALLBACK init(PINIT_ONCE o, PVOID a, PVOID *b) {
    (void)o; (void)a; (void)b; HMODULE m = GetModuleHandleW(L"kernelbase.dll");
    alloc2 = (Alloc2)(void *)GetProcAddress(m, "VirtualAlloc2"); map3 = (Map3)(void *)GetProcAddress(m, "MapViewOfFile3"); unmap2 = (Unmap2)(void *)GetProcAddress(m, "UnmapViewOfFile2");
    return alloc2 && map3 && unmap2 && AddVectoredExceptionHandler(1, fault);
}
static void view_free(View *v) {
    if (v->at) for (char *p = v->at; p < v->at + v->span;) {
        MEMORY_BASIC_INFORMATION m; if (!VirtualQuery(p, &m, sizeof m)) break;
        if (m.Type == MEM_MAPPED) { UnmapViewOfFile(m.AllocationBase); p = (char *)m.BaseAddress + m.RegionSize; continue; }
        size_t n = m.RegionSize; if (m.State == MEM_RESERVE) VirtualFree(m.AllocationBase, 0, MEM_RELEASE);
        p = (char *)m.BaseAddress + n;
    }
    if (v->alias) { wipe(v->alias, (size_t)v->frames * FR); UnmapViewOfFile(v->alias); }
    if (v->sec) CloseHandle(v->sec);
    io_close(v->io); free(v->holds); free(v->where); free(v);
}
const char *view_open(File *f) {
    u64 size = file_size(f), pieces = (size + FR - 1) / FR; View *v; u8 b;
    if (!size || pieces >= NONE || !InitOnceExecuteOnce(&once, init, NULL, NULL) || !(v = calloc(1, sizeof *v))) return NULL;
    InitializeSRWLock(&v->lk); v->size = size; v->span = pieces * FR; v->frames = pieces < POOL ? (u32)pieces : POOL;
    v->holds = malloc(v->frames * 4); v->where = malloc((size_t)pieces * 4); v->io = io_open(f);
    v->sec = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, v->frames * FR, NULL);
    v->alias = v->sec ? MapViewOfFile(v->sec, FILE_MAP_ALL_ACCESS, 0, 0, 0) : NULL;
    v->at = alloc2(GetCurrentProcess(), NULL, v->span, MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, NULL, 0);
    if (!v->holds || !v->where || !v->io || !v->alias || !v->at || !io_read(v->io, 0, &b, 1)) { view_free(v); return NULL; }
    memset(v->holds, 255, v->frames * 4); memset(v->where, 255, (size_t)pieces * 4);
    int k = 0; AcquireSRWLockExclusive(&all);
    while (k < 16 && views[k]) k++;
    if (k < 16) views[k] = v;
    ReleaseSRWLockExclusive(&all);
    if (k == 16) { view_free(v); return NULL; }
    return v->at;
}
void view_close(const char *p) {
    View *v = NULL; if (!p) return;
    AcquireSRWLockExclusive(&all);
    for (int i = 0; i < 16; i++) if (views[i] && views[i]->at == p) { v = views[i]; views[i] = NULL; break; }
    ReleaseSRWLockExclusive(&all);
    if (v) view_free(v);
}
