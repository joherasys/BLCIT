/* The few Windows calls that the vault engine uses, for Linux. win.c has the code. Built with -fshort-wchar, so wchar_t is UTF-16 here too. */
#ifndef BLCIT_WINDOWS_H
#define BLCIT_WINDOWS_H
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <wchar.h>
#include <pthread.h>
#include <stdarg.h>
_Static_assert(sizeof(wchar_t) == 2, "build with -fshort-wchar");

typedef int BOOL; typedef uint32_t DWORD, UINT; typedef uint16_t WORD; typedef uint8_t BYTE; typedef uint32_t ULONG; typedef int32_t LONG; typedef int64_t LONG64, LONGLONG; typedef uint64_t ULONGLONG;
typedef void *PVOID, *HMODULE, *FARPROC; typedef unsigned char *PUCHAR; typedef size_t SIZE_T; typedef struct WObj *HANDLE;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define WINAPI
#define CALLBACK
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define MAX_PATH 260
#define INFINITE 0xFFFFFFFFu

typedef struct { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;
typedef union { struct { DWORD LowPart; LONG HighPart; }; LONGLONG QuadPart; } LARGE_INTEGER;
typedef union { struct { DWORD LowPart, HighPart; }; ULONGLONG QuadPart; } ULARGE_INTEGER;

/* errors */
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_ACCESS_DENIED 5
#define ERROR_SHARING_VIOLATION 32
#define ERROR_IO_PENDING 997
#define ERROR_OTHER 31
DWORD GetLastError(void);

/* files */
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define DELETE 0x10000u
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define FILE_SHARE_DELETE 4
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define FILE_ATTRIBUTE_READONLY 1
#define FILE_ATTRIBUTE_HIDDEN 2
#define FILE_ATTRIBUTE_DIRECTORY 16
#define FILE_ATTRIBUTE_NORMAL 128
#define FILE_ATTRIBUTE_TEMPORARY 256
#define FILE_ATTRIBUTE_NOT_CONTENT_INDEXED 0x2000
#define FILE_FLAG_DELETE_ON_CLOSE 0x04000000
#define FILE_FLAG_OVERLAPPED 0x40000000
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define MOVEFILE_REPLACE_EXISTING 1
#define MOVEFILE_WRITE_THROUGH 8
typedef struct { DWORD Offset, OffsetHigh, got; HANDLE hEvent; } OVERLAPPED;
typedef struct { DWORD dwFileAttributes; FILETIME ftLastWriteTime; DWORD nFileSizeHigh, nFileSizeLow, nNumberOfLinks; } BY_HANDLE_FILE_INFORMATION;
typedef struct { DWORD dwFileAttributes; FILETIME ftLastWriteTime; DWORD nFileSizeHigh, nFileSizeLow; } WIN32_FILE_ATTRIBUTE_DATA;
typedef struct { DWORD dwFileAttributes; FILETIME ftLastWriteTime; DWORD nFileSizeHigh, nFileSizeLow; wchar_t cFileName[1100]; } WIN32_FIND_DATAW;
typedef struct { LARGE_INTEGER EndOfFile; } FILE_END_OF_FILE_INFO;
typedef struct { BOOL ReplaceIfExists; HANDLE RootDirectory; DWORD FileNameLength; wchar_t FileName[1]; } FILE_RENAME_INFO;
typedef struct { BOOL DeleteFile; } FILE_DISPOSITION_INFO;
enum { FileEndOfFileInfo, FileRenameInfo, FileDispositionInfo };
enum { GetFileExInfoStandard };
HANDLE CreateFileW(const wchar_t *path, DWORD access, DWORD share, void *sa, DWORD how, DWORD flags, HANDLE t);
HANDLE ReOpenFile(HANDLE h, DWORD access, DWORD share, DWORD flags);
HANDLE w_fd(int fd);                                                      /* takes over a pipe or file that is already open. Linux only */
BOOL CloseHandle(HANDLE h);
BOOL ReadFile(HANDLE h, void *b, DWORD n, DWORD *got, OVERLAPPED *o);
BOOL WriteFile(HANDLE h, const void *b, DWORD n, DWORD *put, OVERLAPPED *o);
BOOL GetOverlappedResult(HANDLE h, OVERLAPPED *o, DWORD *got, BOOL wait);
BOOL FlushFileBuffers(HANDLE h);
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *at, DWORD how);
BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER *s);
BOOL GetFileInformationByHandle(HANDLE h, BY_HANDLE_FILE_INFORMATION *i);
BOOL SetFileInformationByHandle(HANDLE h, int what, void *p, DWORD n);
BOOL SetFileTime(HANDLE h, const FILETIME *c, const FILETIME *a, const FILETIME *w);
DWORD GetFileAttributesW(const wchar_t *p);
BOOL SetFileAttributesW(const wchar_t *p, DWORD a);
BOOL GetFileAttributesExW(const wchar_t *p, int level, void *out);
BOOL DeleteFileW(const wchar_t *p);
BOOL MoveFileExW(const wchar_t *from, const wchar_t *to, DWORD flags);
BOOL CopyFileW(const wchar_t *from, const wchar_t *to, BOOL failIfThere);
BOOL CopyFileExW(const wchar_t *from, const wchar_t *to, void *cb, void *ctx, BOOL *stop, DWORD flags);
BOOL CreateHardLinkW(const wchar_t *to, const wchar_t *from, void *sa);
BOOL CreateDirectoryW(const wchar_t *p, void *sa);
HANDLE FindFirstFileW(const wchar_t *pattern, WIN32_FIND_DATAW *f);
BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW *f);
BOOL FindClose(HANDLE h);
BOOL GetDiskFreeSpaceExW(const wchar_t *dir, ULARGE_INTEGER *mine, ULARGE_INTEGER *all, ULARGE_INTEGER *fr);
BOOL GetVolumePathNameW(const wchar_t *path, wchar_t *root, DWORD cap);
BOOL GetVolumeInformationW(const wchar_t *root, wchar_t *name, DWORD nn, DWORD *serial, DWORD *len, DWORD *flags, wchar_t *fs, DWORD nf);
DWORD GetTempPathW(DWORD cap, wchar_t *o);
BOOL GetComputerNameW(wchar_t *o, DWORD *n);

/* for the helper of the Black Box */
#define STD_INPUT_HANDLE 0
#define STD_OUTPUT_HANDLE 1
#define GetStdHandle w_fd
#define ExitProcess _exit
void _exit(int) __attribute__((noreturn));

/* memory */
#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define MEM_RELEASE 0x8000
#define PAGE_READWRITE 4
void *VirtualAlloc(void *at, size_t n, DWORD type, DWORD prot);
BOOL VirtualFree(void *p, size_t n, DWORD type);
BOOL VirtualLock(void *p, size_t n);
BOOL VirtualUnlock(void *p, size_t n);
static inline void SecureZeroMemory(void *p, size_t n) { explicit_bzero(p, n); }
typedef struct { DWORD dwLength; ULONGLONG ullAvailPhys; } MEMORYSTATUSEX;
BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX *m);
typedef struct { DWORD dwNumberOfProcessors; } SYSTEM_INFO;
void GetSystemInfo(SYSTEM_INFO *s);

/* threads and locks */
typedef DWORD (*LPTHREAD_START_ROUTINE)(void *);
#define THREAD_PRIORITY_BELOW_NORMAL (-1)
HANDLE CreateThread(void *sa, size_t stack, LPTHREAD_START_ROUTINE f, void *arg, DWORD flags, DWORD *id);
static inline HANDLE GetCurrentThread(void) { return NULL; }
static inline BOOL SetThreadPriority(HANDLE h, int p) { (void)h; (void)p; return TRUE; }
HANDLE CreateEventW(void *sa, BOOL manual, BOOL on, const wchar_t *name);
HANDLE CreateSemaphoreW(void *sa, LONG n, LONG max, const wchar_t *name);
BOOL ReleaseSemaphore(HANDLE h, LONG n, LONG *was);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);                             /* ms is always INFINITE here */
DWORD WaitForMultipleObjects(DWORD n, const HANDLE *h, BOOL all, DWORD ms);
typedef struct { pthread_mutex_t m; int done; } INIT_ONCE, *PINIT_ONCE;
#define INIT_ONCE_STATIC_INIT { PTHREAD_MUTEX_INITIALIZER, 0 }
static inline BOOL InitOnceExecuteOnce(INIT_ONCE *o, BOOL (*f)(PINIT_ONCE, PVOID, PVOID *), PVOID a, PVOID *b) { pthread_mutex_lock(&o->m); if (!o->done) o->done = f(o, a, b); int ok = o->done; pthread_mutex_unlock(&o->m); return ok; }
typedef pthread_mutex_t CRITICAL_SECTION; typedef pthread_cond_t CONDITION_VARIABLE; typedef pthread_rwlock_t SRWLOCK;
void InitializeCriticalSection(CRITICAL_SECTION *c);
static inline void DeleteCriticalSection(CRITICAL_SECTION *c) { pthread_mutex_destroy(c); }
static inline void EnterCriticalSection(CRITICAL_SECTION *c) { pthread_mutex_lock(c); }
static inline void LeaveCriticalSection(CRITICAL_SECTION *c) { pthread_mutex_unlock(c); }
static inline void InitializeConditionVariable(CONDITION_VARIABLE *c) { pthread_cond_init(c, NULL); }
static inline BOOL SleepConditionVariableCS(CONDITION_VARIABLE *c, CRITICAL_SECTION *m, DWORD ms) { (void)ms; return !pthread_cond_wait(c, m); }
static inline void WakeConditionVariable(CONDITION_VARIABLE *c) { pthread_cond_signal(c); }
static inline void WakeAllConditionVariable(CONDITION_VARIABLE *c) { pthread_cond_broadcast(c); }
static inline void InitializeSRWLock(SRWLOCK *l) { pthread_rwlock_init(l, NULL); }
static inline void AcquireSRWLockShared(SRWLOCK *l) { pthread_rwlock_rdlock(l); }
static inline void ReleaseSRWLockShared(SRWLOCK *l) { pthread_rwlock_unlock(l); }
static inline void AcquireSRWLockExclusive(SRWLOCK *l) { pthread_rwlock_wrlock(l); }
static inline void ReleaseSRWLockExclusive(SRWLOCK *l) { pthread_rwlock_unlock(l); }
#define InterlockedIncrement(p) __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST)
#define InterlockedDecrement(p) __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST)
#define InterlockedExchange(p, v) __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)
#define InterlockedExchange64(p, v) __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)
#define InterlockedExchangeAdd64(p, v) __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST)
static inline LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG was) { __atomic_compare_exchange_n(p, &was, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return was; }

/* time */
void GetSystemTimeAsFileTime(FILETIME *f);
BOOL FileTimeToLocalFileTime(const FILETIME *f, FILETIME *o);
BOOL FileTimeToDosDateTime(const FILETIME *f, WORD *d, WORD *t);
ULONGLONG GetTickCount64(void);
void Sleep(DWORD ms);

/* text */
#define CP_ACP 0
#define CP_UTF8 65001
#define MB_ERR_INVALID_CHARS 8
int MultiByteToWideChar(UINT cp, DWORD flags, const char *s, int n, wchar_t *o, int cap);
int WideCharToMultiByte(UINT cp, DWORD flags, const wchar_t *s, int n, char *o, int cap, const char *d, BOOL *lost);
int lstrlenW(const wchar_t *s);
int lstrcmpW(const wchar_t *a, const wchar_t *b);
int lstrcmpiW(const wchar_t *a, const wchar_t *b);
wchar_t *lstrcpyW(wchar_t *o, const wchar_t *s);
wchar_t *lstrcatW(wchar_t *o, const wchar_t *s);
wchar_t *lstrcpynW(wchar_t *o, const wchar_t *s, int cap);
/* the C library's own versions expect 4-byte characters */
size_t w_len(const wchar_t *s); wchar_t *w_chr(const wchar_t *s, int c); wchar_t *w_rchr(const wchar_t *s, int c); wchar_t *w_str(const wchar_t *s, const wchar_t *t); wchar_t *w_pbrk(const wchar_t *s, const wchar_t *set); wchar_t *w_dup(const wchar_t *s);
int w_ncmp(const wchar_t *a, const wchar_t *b, size_t n); int w_nicmp(const wchar_t *a, const wchar_t *b, size_t n); double w_tof(const wchar_t *s);
int w_vsprintf(wchar_t *o, size_t cap, const wchar_t *f, va_list a);
int w_sprintf(wchar_t *o, size_t cap, const wchar_t *f, ...);              /* %ls %hs %c and every number; -1 if it did not fit */
#undef wcslen
#undef wcschr
#undef wcsrchr
#undef wcsstr
#undef wcspbrk
#undef swprintf
#define wcslen w_len
#define wcschr w_chr
#define wcsrchr w_rchr
#define wcsstr w_str
#define wcspbrk w_pbrk
#define wcscmp lstrcmpW
#define wcsncmp w_ncmp
#define wcscpy lstrcpyW
#define wcscat lstrcatW
#define swprintf w_sprintf
#define _wcsdup w_dup
#define _wcsnicmp w_nicmp
#define _wcsicmp lstrcmpiW
static inline char *lstrcpynA(char *o, const char *s, int cap) { snprintf(o, (size_t)cap, "%s", s); return o; }
#define _wtof w_tof
#define _wtoi(s) ((int)w_tof(s))
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _strdup strdup

/* Linux only: paths between the two worlds. The engine writes \ between folders. A real \ in a name, and bytes that are not UTF-8, survive the trip. */
int   w_path(const char *p, wchar_t *o, int cap);                          /* 0 = too long */
char *w_unpath(const wchar_t *p);                                          /* free it */
#endif
