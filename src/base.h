/* Types shared by every part of BLCIT. */
#ifndef BASE_H
#define BASE_H
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>

typedef uint64_t u64; typedef uint32_t u32; typedef uint16_t u16; typedef uint8_t u8;

typedef struct {                      /* progress + cancel, shared with the UI */
    volatile LONG cancel;
    volatile LONG64 done, total;
    volatile LONG failed;
    wchar_t err[400];
} Prog;
#endif
