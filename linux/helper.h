/* Part of ../src/blackbox.c: starts the locked-down helper on Linux, and talks to the virus scanner. See jail.h for the locks. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include "jail.h"
typedef struct { pid_t proc; HANDLE in, out; pthread_t dog; int watched; volatile LONG over; Prog *pr; } Box;

static char *helper_path(void) {                             /* next to this program, or in ../lib/blcit. free it */
    if (bb_exe[0]) return w_unpath(bb_exe);
    static const char *const at[] = { "blcit-box", "../lib/blcit/blcit-box" }; char me[4000], *s, *o; ssize_t n = readlink("/proc/self/exe", me, sizeof me - 1); if (n <= 0) return NULL;
    me[n] = 0; if (!(s = strrchr(me, '/')) || !(o = malloc((size_t)n + 40))) return NULL;
    s[1] = 0; for (int i = 0; i < 2; i++) { sprintf(o, "%s%s", me, at[i]); if (!access(o, X_OK)) return o; } free(o); return NULL;
}
static void *watch_stop(void *a) { Box *b = a; while (!b->over) { if (b->pr->cancel) { kill(b->proc, SIGKILL); break; } usleep(50000); } return NULL; }
static void bb_stop(Box *b) {
    if (b->watched) { InterlockedExchange(&b->over, 1); pthread_join(b->dog, NULL); }
    if (b->proc > 0) { kill(b->proc, SIGKILL); while (waitpid(b->proc, NULL, 0) < 0 && errno == EINTR) {} }      /* only now can its number be used again */
    if (b->in) CloseHandle(b->in);
    if (b->out) CloseHandle(b->out);
    memset(b, 0, sizeof *b);
}
static int locked_down(int fd, Prog *pr) {                   /* waits for the helper to say that it has locked itself in */
    char t[4]; size_t n = 0; for (int i = 0; i < 200 && n < 4 && !pr->cancel; i++) { struct pollfd p = { fd, POLLIN, 0 }; if (poll(&p, 1, 50) <= 0) continue; ssize_t k = read(fd, t + n, 4 - n); if (k <= 0) return 0; n += (size_t)k; }
    return n == 4 && !memcmp(t, JAILED, 4);
}
static int start_once(Box *b, Prog *pr) {
    int to[2] = { -1, -1 }, fro[2] = { -1, -1 }, ok = 0; char *exe = helper_path(), *av[] = { "blcit-box", NULL }, tz[300], *ev[] = { "LANG=C.UTF-8", "GIO_USE_VFS=local", tz, NULL }; const char *z = getenv("TZ");      /* it learns nothing else about the user */
    memset(b, 0, sizeof *b); b->pr = pr; if (!exe) return 0; signal(SIGPIPE, SIG_IGN); snprintf(tz, sizeof tz, "TZ=%s", z ? z : ":/etc/localtime");
    if (!pipe2(to, O_CLOEXEC) && !pipe2(fro, O_CLOEXEC)) {
        posix_spawn_file_actions_t a; posix_spawnattr_t at; sigset_t none, all; sigemptyset(&none); sigfillset(&all); fcntl(to[1], F_SETPIPE_SZ, 1 << 20); fcntl(fro[1], F_SETPIPE_SZ, 1 << 20);
        posix_spawn_file_actions_init(&a); posix_spawnattr_init(&at);
        ok = !posix_spawn_file_actions_adddup2(&a, to[0], 0) && !posix_spawn_file_actions_adddup2(&a, fro[1], 1) && !posix_spawn_file_actions_addopen(&a, 2, "/dev/null", O_WRONLY, 0) && !posix_spawn_file_actions_addclosefrom_np(&a, 3) && !posix_spawn_file_actions_addchdir_np(&a, "/")
            && !posix_spawnattr_setsigmask(&at, &none) && !posix_spawnattr_setsigdefault(&at, &all) && !posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF) && !posix_spawn(&b->proc, exe, &a, &at, av, ev);
        if (!ok) b->proc = 0;
        posix_spawn_file_actions_destroy(&a); posix_spawnattr_destroy(&at);
    }
    free(exe); if (to[0] >= 0) close(to[0]);
    if (fro[1] >= 0) close(fro[1]);
    ok = ok && locked_down(fro[0], pr);
    if (ok) { b->in = w_fd(to[1]); b->out = w_fd(fro[0]); ok = b->in && b->out; }
    if (!b->in && to[1] >= 0) close(to[1]);
    if (!b->out && fro[0] >= 0) close(fro[0]);
    ok = ok && (b->watched = !pthread_create(&b->dog, NULL, watch_stop, b)); if (!ok) bb_stop(b);
    return ok;
}
static int bb_start(Box *b, Prog *pr) { for (int i = 0; i < 4 && !pr->cancel; i++) { if (i) Sleep(50 * i); if (start_once(b, pr)) return 1; } return 0; }
static void bb_end(Box *b) { bb_stop(b); }
void bb_quit(void) {}

/* ---------- the virus scanner: ClamAV's service, if this computer has it ---------- */
char bb_clam[108];
static int clam_open(int secs) {
    static const char *const p[] = { "/run/clamav/clamd.ctl", "/run/clamav/clamd.sock", "/run/clamd.scan/clamd.sock", "/run/clamd/clamd.sock" };
    for (int i = 0; i < (bb_clam[0] ? 1 : 4); i++) {
        struct sockaddr_un a = { .sun_family = AF_UNIX }; struct timeval t = { secs, 0 }; int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); if (s < 0) return -1;
        strcpy(a.sun_path, bb_clam[0] ? bb_clam : p[i]); setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t); if (!connect(s, (struct sockaddr *)&a, sizeof a)) return s;
        close(s);
    }
    return -1;
}
static int clam_send(int s, const void *p, size_t n) { const char *b = p; while (n) { ssize_t k = send(s, b, n, MSG_NOSIGNAL); if (k < 0 && errno == EINTR) continue; if (k <= 0) return 0; b += k; n -= (size_t)k; } return 1; }
static void clam_answer(int s, char *o, size_t cap) { size_t n = 0; while (n + 1 < cap) { ssize_t k = recv(s, o + n, cap - 1 - n, 0); if (k < 0 && errno == EINTR) continue; if (k <= 0) break; n += (size_t)k; if (!o[n - 1]) break; } o[n] = 0; }
int bb_scanner(void) { char t[40]; int s = clam_open(5); if (s < 0) return 0; if (clam_send(s, "zPING", 6)) clam_answer(s, t, sizeof t); else t[0] = 0; close(s); return !strcmp(t, "PONG"); }
int bb_scan(File *f, const wchar_t *name, Prog *pr) {
    enum { PART = 20 << 20, OVER = 1 << 20, STEP = 64 << 10 }; (void)name; u64 n = file_size(f), at = 0; int res = 1; if (!n) return 1;
    Io *io = io_open(f); u8 *b = malloc(STEP); if (!io || !b) res = -1;
    while (res == 1 && !pr->cancel) {                        /* big files go in parts that overlap, because the service refuses long ones */
        u64 end = n - at < PART ? n : at + PART; char t[400] = ""; int s = clam_open(300); if (s < 0) { res = -1; break; } int ok = clam_send(s, "zINSTREAM", 10);
        for (u64 i = at; ok && i < end && !pr->cancel;) { u32 k = end - i < STEP ? (u32)(end - i) : STEP; u8 l[4] = { (u8)(k >> 24), (u8)(k >> 16), (u8)(k >> 8), (u8)k }; if (!io_read(io, i, b, k)) { ok = 0; break; } ok = clam_send(s, l, 4) && clam_send(s, b, k); i += k; }
        if (ok && !pr->cancel && clam_send(s, "\0\0\0\0", 4)) clam_answer(s, t, sizeof t);
        close(s); size_t l = strlen(t); res = l > 6 && !strcmp(t + l - 6, " FOUND") ? 0 : l > 3 && !strcmp(t + l - 3, " OK") ? 1 : -1; if (end == n) break;
        at = end - OVER;
    }
    if (b) explicit_bzero(b, STEP);
    free(b); io_close(io); return res;
}
