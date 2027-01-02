/* Shows a vault file as ordinary memory, decrypting 256 KB at a time when it is touched. The same idea as ../src/view.c has for Windows.
   At most POOL frames are decrypted at once, so files far bigger than RAM work, and nothing readable is written to a file. */
#define _GNU_SOURCE
#include "../src/vault.h"
#include "../src/crypto.h"
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#define FR   (256u << 10)
#define POOL 1024u                    /* 256 MB */
#define NONE 0xFFFFFFFFu
typedef struct { char *at; u64 size, span; Io *io; int fd; char *alias; u32 frames, next; u32 *holds, *where; SRWLOCK lk; } View;      /* holds: frame -> piece, where: piece -> frame */
static View *views[16]; static SRWLOCK all = PTHREAD_RWLOCK_INITIALIZER; static pthread_once_t once = PTHREAD_ONCE_INIT; static __thread sigjmp_buf *way_out; static struct sigaction before;

static int bring(View *v, u32 piece) {                                   /* 1 = that piece can be read now */
    int ok = 0; AcquireSRWLockExclusive(&v->lk);
    if (v->where[piece] != NONE) ok = 1;                                 /* another thread was faster */
    else {
        u32 f = v->next; char *a = v->alias + (u64)f * FR; u64 off = (u64)piece * FR; size_t n = v->size - off < FR ? (size_t)(v->size - off) : FR; v->next = (f + 1) % v->frames;
        if (v->holds[f] != NONE) { u32 old = v->holds[f]; if (mmap(v->at + (u64)old * FR, FR, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED) goto out; v->holds[f] = NONE; v->where[old] = NONE; }
        if (io_read(v->io, off, a, n)) { memset(a + n, 0, FR - n); if (mmap(v->at + off, FR, PROT_READ, MAP_SHARED | MAP_FIXED, v->fd, (off_t)((u64)f * FR)) != MAP_FAILED) { v->holds[f] = piece; v->where[piece] = f; ok = 1; } }
    }
out:
    ReleaseSRWLockExclusive(&v->lk); return ok;
}
static void fault(int s, siginfo_t *i, void *c) {
    int e = errno, ok = 0, ours = 0; char *p = i->si_addr; (void)c; AcquireSRWLockShared(&all);
    for (int k = 0; k < 16; k++) { View *v = views[k]; if (v && p >= v->at && p < v->at + v->span) { ours = 1; ok = bring(v, (u32)((u64)(p - v->at) / FR)); break; } }
    ReleaseSRWLockShared(&all); errno = e; if (ok) return;
    if (ours && way_out) siglongjmp(*way_out, 1);                        /* a damaged piece: view_try says so */
    sigaction(s, &before, NULL);                                         /* an ordinary crash: it happens again, without us */
}
static void init(void) { struct sigaction a = { .sa_sigaction = fault, .sa_flags = SA_SIGINFO | SA_NODEFER }; sigemptyset(&a.sa_mask); sigaction(SIGSEGV, &a, &before); }
int view_try(int (*f)(void *), void *arg, int *r) { sigjmp_buf b, *was = way_out; if (sigsetjmp(b, 1)) { way_out = was; return 0; } way_out = &b; *r = f(arg); way_out = was; return 1; }
static void view_free(View *v) {
    if (v->at) munmap(v->at, v->span);
    if (v->alias) { wipe(v->alias, (size_t)v->frames * FR); munmap(v->alias, (size_t)v->frames * FR); }
    if (v->fd >= 0) close(v->fd);
    io_close(v->io); free(v->holds); free(v->where); pthread_rwlock_destroy(&v->lk); free(v);
}
const char *view_open(File *f) {
    u64 size = file_size(f), pieces = (size + FR - 1) / FR; View *v; u8 b; if (!size || pieces >= NONE || !(v = calloc(1, sizeof *v))) return NULL;
    pthread_once(&once, init); InitializeSRWLock(&v->lk); v->size = size; v->span = pieces * FR; v->frames = pieces < POOL ? (u32)pieces : POOL; v->holds = malloc(v->frames * 4u); v->where = malloc((size_t)pieces * 4); v->io = io_open(f);
    v->fd = memfd_create("view", MFD_CLOEXEC); if (v->fd >= 0 && !ftruncate(v->fd, (off_t)v->frames * FR)) { v->alias = mmap(NULL, (size_t)v->frames * FR, PROT_READ | PROT_WRITE, MAP_SHARED, v->fd, 0); if (v->alias == MAP_FAILED) v->alias = NULL; }
    v->at = mmap(NULL, v->span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0); if (v->at == MAP_FAILED) v->at = NULL;
    if (!v->holds || !v->where || !v->io || !v->alias || !v->at || !io_read(v->io, 0, &b, 1)) { view_free(v); return NULL; }
    memset(v->holds, 255, v->frames * 4u); memset(v->where, 255, (size_t)pieces * 4); int k = 0; AcquireSRWLockExclusive(&all); while (k < 16 && views[k]) k++; if (k < 16) views[k] = v; ReleaseSRWLockExclusive(&all);
    if (k == 16) { view_free(v); return NULL; } return v->at;
}
void view_close(const char *p) { View *v = NULL; if (!p) return; AcquireSRWLockExclusive(&all); for (int i = 0; i < 16; i++) if (views[i] && views[i]->at == p) { v = views[i]; views[i] = NULL; break; } ReleaseSRWLockExclusive(&all); if (v) view_free(v); }
