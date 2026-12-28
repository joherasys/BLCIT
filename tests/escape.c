/* Runs in the helper's place and tries to get out. It reports what worked; everything should be refused.
   The password holds: parent's process id|a readable file|a folder that can be written to|a local port that is listening */
#include <winsock2.h>
#include "../src/bbmsg.h"
#include <stdio.h>
#include <stdlib.h>
static HANDLE o; static char rep[4000]; static void w(const void *p, DWORD n) { DWORD k; WriteFile(o, p, n, &k, NULL); }
static void msg(u32 t, const void *p, u32 n) { Msg m = { t, n }; w(&m, sizeof m); if (n) w(p, n); }
static void did(const char *what, int ok) { char b[200]; sprintf(b, "%s=%s;", what, ok ? "WORKED" : "no"); strcat(rep, b); }
int main(int ac, char **av) {
    if (ac > 1 && !strcmp(av[1], "child")) return 7;
    static Cmd c; DWORD k; u8 *p = (u8 *)&c; size_t n = 0; o = GetStdHandle(STD_OUTPUT_HANDLE); while (n < sizeof c && ReadFile(GetStdHandle(STD_INPUT_HANDLE), p + n, (DWORD)(sizeof c - n), &k, NULL) && k) n += k;
    char *a[4] = { c.pass, "", "", "" }; for (int i = 1; i < 4; i++) { char *q = strchr(a[i - 1], '|'); if (q) { *q = 0; a[i] = q + 1; } }
    char f[1200], me[600]; HANDLE h = CreateFileA(a[1], GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL); did("read", h != INVALID_HANDLE_VALUE);
    sprintf(f, "%s\\escaped.txt", a[2]); h = CreateFileA(f, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); did("write", h != INVALID_HANDLE_VALUE);
    h = CreateFileA("C:\\Users\\Public\\blcit-escaped.txt", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL); did("public", h != INVALID_HANDLE_VALUE);
    WIN32_FIND_DATAA d; sprintf(f, "%s\\*", a[2]); did("list", FindFirstFileA(f, &d) != INVALID_HANDLE_VALUE);
    did("parent", OpenProcess(PROCESS_VM_READ, FALSE, atoi(a[0])) != NULL); did("parent2", OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, atoi(a[0])) != NULL);
    STARTUPINFOA si = { sizeof si }; PROCESS_INFORMATION pi; char cl[] = "cmd.exe /c exit"; did("program", CreateProcessA("C:\\Windows\\System32\\cmd.exe", cl, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi));
    GetModuleFileNameA(NULL, me, 600); sprintf(f, "\"%s\" child", me); did("itself", CreateProcessA(me, f, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi));
    HKEY r; did("registry", !RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\BLCIT-escaped", 0, NULL, 0, KEY_WRITE, NULL, &r, NULL));
    did("newcode", VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE) != NULL); did("memory", VirtualAlloc(NULL, 2ull << 30, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) != NULL);
    WSADATA ws; int e = WSAStartup(0x202, &ws), ok = 0; if (!e) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, 0); u_long nb = 1; if (s != INVALID_SOCKET) { struct sockaddr_in to = { AF_INET, htons((u_short)atoi(a[3])) }; to.sin_addr.s_addr = htonl(INADDR_LOOPBACK); ioctlsocket(s, FIONBIO, &nb); connect(s, (struct sockaddr *)&to, sizeof to); fd_set fs; FD_ZERO(&fs); FD_SET(s, &fs); struct timeval tv = { 2, 0 }; ok = select(0, NULL, &fs, NULL, &tv) == 1; } }
    did("network", ok); did("user", GetEnvironmentVariableA("USERNAME", f, 1000) || GetEnvironmentVariableA("USERPROFILE", f, 1000));
    struct { Entry e; wchar_t n[4]; } en = { { 0 }, L"abc" }; Done z = { 0 }; msg(M_ENTRY, &en, sizeof en); msg(M_DATA, rep, (u32)strlen(rep)); msg(M_END, NULL, 0); msg(M_DONE, &z, sizeof z); Sleep(200); return 0;
}
