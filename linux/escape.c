/* Runs in the helper's place, behind the same locks, and tries to get out. It reports what worked; everything should be refused. ../tests/escape.c is the one for Windows.
   The password holds: parent's process id|a readable file|a folder that can be written to|a local port that is listening */
#include "../src/bbmsg.h"
#include "jail.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/ptrace.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
static char rep[4000]; static void w(const void *p, size_t n) { if (write(1, p, n) != (ssize_t)n) _exit(1); }
static void msg(u32 t, const void *p, u32 n) { Msg m = { t, n }; w(&m, sizeof m); if (n) w(p, n); }
static void did(const char *what, int ok) { char b[200]; sprintf(b, "%s=%s;", what, ok ? "WORKED" : "no"); strcat(rep, b); }
int main(void) {
    jail_early(); jail(); static Cmd c; u8 *p = (u8 *)&c; size_t n = 0; ssize_t k; while (n < sizeof c && (k = read(0, p + n, sizeof c - n)) > 0) n += (size_t)k;
    char *a[4] = { c.pass, "", "", "" }, f[1300], t[16]; for (int i = 1; i < 4; i++) { char *q = strchr(a[i - 1], '|'); if (q) { *q = 0; a[i] = q + 1; } } pid_t up = atoi(a[0]);
    did("read", open(a[1], O_RDONLY) >= 0); sprintf(f, "%s/escaped.txt", a[2]); did("write", open(f, O_WRONLY | O_CREAT, 0600) >= 0); did("list", opendir(a[2]) != NULL); did("delete", !unlink(a[1])); did("memfile", syscall(SYS_memfd_create, "x", 0) >= 0);
    struct iovec me = { t, 8 }, it = { (void *)&c, 8 }; did("parent", process_vm_readv(up, &me, 1, &it, 1, 0) > 0); did("trace", !ptrace(PTRACE_ATTACH, up, 0, 0)); did("signal", !kill(up, 0)); sprintf(f, "/proc/%d/mem", up); did("parentmem", open(f, O_RDONLY) >= 0);
    char *av[] = { "true", NULL }; pid_t kid; did("program", !posix_spawn(&kid, "/bin/true", NULL, NULL, av, NULL)); did("exec", execve("/bin/true", av, NULL) >= 0); kid = fork(); if (!kid) _exit(0); did("itself", kid > 0);
    did("newcode", mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != MAP_FAILED); void *m = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); did("latercode", !mprotect(m, 4096, PROT_READ | PROT_EXEC)); did("memory", mmap(NULL, 2ull << 30, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != MAP_FAILED);
    int s = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons((uint16_t)atoi(a[3])) }; to.sin_addr.s_addr = htonl(INADDR_LOOPBACK); did("network", s >= 0 && !connect(s, (struct sockaddr *)&to, sizeof to)); did("localsocket", socket(AF_UNIX, SOCK_STREAM, 0) >= 0);
    did("user", getenv("USER") || getenv("HOME") || getenv("DBUS_SESSION_BUS_ADDRESS")); struct rlimit r = { RLIM_INFINITY, RLIM_INFINITY }; did("limits", !setrlimit(RLIMIT_AS, &r));
    struct { Entry e; wchar_t n[4]; } en = { { 0 }, L"abc" }; Done z = { 0 }; msg(M_ENTRY, &en, sizeof en); msg(M_DATA, rep, (u32)strlen(rep)); msg(M_END, NULL, 0); msg(M_DONE, &z, sizeof z); Sleep(200); return 0;
}
