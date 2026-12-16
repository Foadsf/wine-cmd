/*
 * POSIX port layer: process entry, strings and code pages, errors, memory, environment and
 * the C runtime functions that need the host libc.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include "posix_internal.h"

#include <locale.h>

extern char **environ;

/* ------------------------------------------------------------------ case and classes */

WCHAR cp_upper(WCHAR c)
{
    if (c < 0x80) return (c >= 'a' && c <= 'z') ? c - 32 : c;
    if (c >= 0xe0 && c <= 0xfe && c != 0xf7) return c - 32;
    if (c == 0xff) return 0x178;
    if (c >= 0x100 && c <= 0x17f && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17f)
    {
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) return (c & 1) ? c : c - 1;
        return (c & 1) ? c - 1 : c;
    }
    if (c >= 0x3b1 && c <= 0x3c9 && c != 0x3c2) return c - 32;
    if (c >= 0x430 && c <= 0x44f) return c - 32;
    if (c >= 0x450 && c <= 0x45f) return c - 80;
    return c;
}

WCHAR cp_lower(WCHAR c)
{
    if (c < 0x80) return (c >= 'A' && c <= 'Z') ? c + 32 : c;
    if (c >= 0xc0 && c <= 0xde && c != 0xd7) return c + 32;
    if (c == 0x178) return 0xff;
    if (c >= 0x100 && c <= 0x17f && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17f)
    {
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) return (c & 1) ? c + 1 : c;
        return (c & 1) ? c : c + 1;
    }
    if (c >= 0x391 && c <= 0x3a9) return c + 32;
    if (c >= 0x410 && c <= 0x42f) return c + 32;
    if (c >= 0x400 && c <= 0x40f) return c + 80;
    return c;
}

int cp_isalpha(WCHAR c)
{
    if (c < 0x80) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    if (c < 0xc0) return c == 0xaa || c == 0xb5 || c == 0xba;
    if (c == 0xd7 || c == 0xf7) return 0;
    if (c >= 0x2000 && c <= 0x2bff) return 0;
    if (c >= 0x3000 && c <= 0x303f) return 0;
    if (c >= 0xd800 && c <= 0xdfff) return 0;
    if (c >= 0xff00 && c <= 0xff20) return 0;
    return 1;
}

WCHAR cp_wupper(WCHAR c) { return cp_upper(c); }
WCHAR cp_wlower(WCHAR c) { return cp_lower(c); }

size_t cp_wlen(const WCHAR *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

WCHAR *cp_wdup(const WCHAR *s)
{
    size_t n = (cp_wlen(s) + 1) * sizeof(WCHAR);
    WCHAR *d = malloc(n);
    memcpy(d, s, n);
    return d;
}

int cp_wnicmp(const WCHAR *a, const WCHAR *b, size_t n)
{
    while (n--)
    {
        WCHAR ca = cp_lower(*a++), cb = cp_lower(*b++);
        if (ca != cb || !ca) return (int)ca - (int)cb;
    }
    return 0;
}

int cp_wicmp(const WCHAR *a, const WCHAR *b)
{
    return cp_wnicmp(a, b, (size_t)-1);
}

/* ------------------------------------------------------------------ UTF-8 <-> UTF-16 */

size_t cp_utf8_to_utf16(const char *s, size_t n, WCHAR *out, size_t outmax, size_t *consumed)
{
    const unsigned char *p = (const unsigned char *)s, *end = p + n;
    size_t o = 0;
    while (p < end)
    {
        unsigned int c = *p, need = 0;
        if (c < 0x80) need = 0;
        else if ((c & 0xe0) == 0xc0) { c &= 0x1f; need = 1; }
        else if ((c & 0xf0) == 0xe0) { c &= 0x0f; need = 2; }
        else if ((c & 0xf8) == 0xf0) { c &= 0x07; need = 3; }
        else { c = 0xfffd; need = 0; }
        if (need && (size_t)(end - p) <= need)
        {
            /* Truncated sequence at the end of the buffer. */
            if (consumed) break;
            c = 0xfffd;
            p = end - 1;
            need = 0;
        }
        const unsigned char *q = p + 1;
        int bad = 0;
        for (unsigned i = 0; i < need; i++, q++)
        {
            if ((*q & 0xc0) != 0x80) { bad = 1; break; }
            c = (c << 6) | (*q & 0x3f);
        }
        if (bad)
        {
            /* Not UTF-8: take the byte as Latin-1, as many Windows tools would show it. */
            c = *p;
            q = p + 1;
        }
        p = q;
        if (c >= 0x10000)
        {
            c -= 0x10000;
            if (out && o + 1 < outmax) { out[o] = 0xd800 | (c >> 10); out[o + 1] = 0xdc00 | (c & 0x3ff); }
            o += 2;
        }
        else
        {
            if (out && o < outmax) out[o] = (WCHAR)c;
            o++;
        }
    }
    if (consumed) *consumed = (const char *)p - s;
    return o;
}

WCHAR *cp_from_utf8(const char *s, int len, size_t *outlen)
{
    size_t n = len < 0 ? strlen(s) : (size_t)len;
    size_t need = cp_utf8_to_utf16(s, n, NULL, 0, NULL);
    WCHAR *w = malloc((need + 1) * sizeof(WCHAR));
    cp_utf8_to_utf16(s, n, w, need, NULL);
    w[need] = 0;
    if (outlen) *outlen = need;
    return w;
}

static size_t utf16_to_utf8(const WCHAR *s, size_t n, char *out, size_t outmax)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i++)
    {
        unsigned int c = s[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000)
        {
            c = 0x10000 + ((c - 0xd800) << 10) + (s[i + 1] - 0xdc00);
            i++;
        }
        else if (c >= 0xd800 && c < 0xe000) c = 0xfffd;
        unsigned char b[4];
        int k;
        if (c < 0x80) { b[0] = c; k = 1; }
        else if (c < 0x800) { b[0] = 0xc0 | (c >> 6); b[1] = 0x80 | (c & 0x3f); k = 2; }
        else if (c < 0x10000) { b[0] = 0xe0 | (c >> 12); b[1] = 0x80 | ((c >> 6) & 0x3f); b[2] = 0x80 | (c & 0x3f); k = 3; }
        else { b[0] = 0xf0 | (c >> 18); b[1] = 0x80 | ((c >> 12) & 0x3f); b[2] = 0x80 | ((c >> 6) & 0x3f); b[3] = 0x80 | (c & 0x3f); k = 4; }
        for (int j = 0; j < k; j++)
        {
            if (out && o < outmax) out[o] = b[j];
            o++;
        }
    }
    return o;
}

char *cp_to_utf8(const WCHAR *s, int len)
{
    size_t n = len < 0 ? cp_wlen(s) : (size_t)len;
    size_t need = utf16_to_utf8(s, n, NULL, 0);
    char *a = malloc(need + 1);
    utf16_to_utf8(s, n, a, need);
    a[need] = 0;
    return a;
}

INT WINAPI MultiByteToWideChar(UINT cp, DWORD flags, LPCSTR src, INT srclen, LPWSTR dst, INT dstlen)
{
    size_t n, out;
    (void)flags;
    if (!src) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    n = srclen < 0 ? strlen(src) + 1 : (size_t)srclen;
    if (cp == 437 || cp == 850 || cp == 1252 || cp == 28591)
    {
        /* Single-byte: Latin-1 is close enough for the characters cmd emits itself. */
        if (!dstlen) return (INT)n;
        if ((size_t)dstlen < n) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
        for (size_t i = 0; i < n; i++) dst[i] = (unsigned char)src[i];
        return (INT)n;
    }
    out = cp_utf8_to_utf16(src, n, NULL, 0, NULL);
    if (!dstlen) return (INT)out;
    if ((size_t)dstlen < out) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    cp_utf8_to_utf16(src, n, dst, dstlen, NULL);
    return (INT)out;
}

INT WINAPI WideCharToMultiByte(UINT cp, DWORD flags, LPCWSTR src, INT srclen, LPSTR dst, INT dstlen,
                               LPCSTR defchar, BOOL *used)
{
    size_t n, out;
    (void)flags; (void)defchar;
    if (used) *used = FALSE;
    if (!src) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    n = srclen < 0 ? cp_wlen(src) + 1 : (size_t)srclen;
    (void)cp;
    out = utf16_to_utf8(src, n, NULL, 0);
    if (!dstlen) return (INT)out;
    if ((size_t)dstlen < out) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    utf16_to_utf8(src, n, dst, dstlen);
    return (INT)out;
}

LPSTR WINAPI CharNextExA(WORD cp, LPCSTR ptr, DWORD flags)
{
    const unsigned char *p = (const unsigned char *)ptr;
    (void)cp; (void)flags;
    if (!*p) return (LPSTR)ptr;
    p++;
    while ((*p & 0xc0) == 0x80) p++;
    return (LPSTR)p;
}

DWORD WINAPI CharUpperBuffW(LPWSTR s, DWORD len)
{
    for (DWORD i = 0; i < len; i++) s[i] = cp_upper(s[i]);
    return len;
}

BOOL WINAPI IsCharAlphaW(WCHAR c) { return cp_isalpha(c); }

INT WINAPI CompareStringW(LCID lcid, DWORD flags, LPCWSTR a, INT alen, LPCWSTR b, INT blen)
{
    size_t la = alen < 0 ? cp_wlen(a) : (size_t)alen, lb = blen < 0 ? cp_wlen(b) : (size_t)blen;
    (void)lcid;
    for (size_t i = 0; i < la && i < lb; i++)
    {
        WCHAR ca = a[i], cb = b[i];
        if (flags & (NORM_IGNORECASE | LINGUISTIC_IGNORECASE)) { ca = cp_lower(ca); cb = cp_lower(cb); }
        if (ca != cb) return ca < cb ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
    }
    if (la == lb) return CSTR_EQUAL;
    return la < lb ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
}

UINT WINAPI GetOEMCP(void) { return CP_UTF8; }
UINT WINAPI GetACP(void) { return CP_UTF8; }

/* ------------------------------------------------------------------ errors */

static __thread DWORD last_error;

void WINAPI SetLastError(DWORD err) { last_error = err; }
DWORD WINAPI GetLastError(void) { return last_error; }

DWORD cp_errno_to_win32(int err)
{
    switch (err)
    {
    case 0: return ERROR_SUCCESS;
    case ENOENT: return ERROR_FILE_NOT_FOUND;
    case ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case EACCES: case EPERM: case EISDIR: return ERROR_ACCESS_DENIED;
    case EEXIST: return ERROR_ALREADY_EXISTS;
    case ENOTEMPTY: return ERROR_DIR_NOT_EMPTY;
    case ENOSPC: return ERROR_DISK_FULL;
    case EXDEV: return ERROR_NOT_SAME_DEVICE;
    case ENAMETOOLONG: return ERROR_FILENAME_EXCED_RANGE;
    case EINVAL: return ERROR_INVALID_PARAMETER;
    case EBADF: return ERROR_INVALID_HANDLE;
    case ENOEXEC: return ERROR_BAD_EXE_FORMAT;
    case EBUSY: case ETXTBSY: return ERROR_SHARING_VIOLATION;
    case EROFS: return ERROR_WRITE_PROTECT;
    case EMFILE: case ENFILE: return ERROR_TOO_MANY_OPEN_FILES;
    case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
    case EPIPE: return ERROR_BROKEN_PIPE;
    case ELOOP: return ERROR_CANT_RESOLVE_FILENAME;
    case ENOSYS: case ENOTSUP: return ERROR_NOT_SUPPORTED;
    default: return ERROR_GEN_FAILURE;
    }
}

void cp_set_errno_error(int err) { SetLastError(cp_errno_to_win32(err)); }

static const struct { DWORD id; const char *text; } system_messages[] =
{
    { ERROR_SUCCESS, "The operation completed successfully." },
    { ERROR_INVALID_FUNCTION, "Incorrect function." },
    { ERROR_FILE_NOT_FOUND, "The system cannot find the file specified." },
    { ERROR_PATH_NOT_FOUND, "The system cannot find the path specified." },
    { ERROR_TOO_MANY_OPEN_FILES, "The system cannot open the file." },
    { ERROR_ACCESS_DENIED, "Access is denied." },
    { ERROR_INVALID_HANDLE, "The handle is invalid." },
    { ERROR_NOT_ENOUGH_MEMORY, "Not enough memory resources are available to process this command." },
    { ERROR_INVALID_DRIVE, "The system cannot find the drive specified." },
    { ERROR_NOT_SAME_DEVICE, "The system cannot move the file to a different disk drive." },
    { ERROR_WRITE_PROTECT, "The media is write protected." },
    { ERROR_GEN_FAILURE, "A device attached to the system is not functioning." },
    { ERROR_SHARING_VIOLATION, "The process cannot access the file because it is being used by another process." },
    { ERROR_NOT_SUPPORTED, "The request is not supported." },
    { ERROR_FILE_EXISTS, "The file exists." },
    { ERROR_INVALID_PARAMETER, "The parameter is incorrect." },
    { ERROR_BROKEN_PIPE, "The pipe has been ended." },
    { ERROR_DISK_FULL, "There is not enough space on the disk." },
    { ERROR_INSUFFICIENT_BUFFER, "The data area passed to a system call is too small." },
    { ERROR_INVALID_NAME, "The filename, directory name, or volume label syntax is incorrect." },
    { ERROR_DIR_NOT_EMPTY, "The directory is not empty." },
    { ERROR_ALREADY_EXISTS, "Cannot create a file when that file already exists." },
    { ERROR_BAD_EXE_FORMAT, "%1 is not a valid Win32 application." },
    { ERROR_FILENAME_EXCED_RANGE, "The filename or extension is too long." },
    { ERROR_DIRECTORY, "The directory name is invalid." },
    { ERROR_CANT_RESOLVE_FILENAME, "The name of the file cannot be resolved by the system." },
    { ERROR_PRIVILEGE_NOT_HELD, "A required privilege is not held by the client." },
    { ERROR_NOT_A_REPARSE_POINT, "The file or directory is not a reparse point." },
    { ERROR_NO_ASSOCIATION, "No application is associated with the specified file for this operation." },
    { ERROR_ENVVAR_NOT_FOUND, "The system could not find the environment option that was entered." },
    { ERROR_NO_MORE_FILES, "There are no more files." },
    { ERROR_BAD_PATHNAME, "The specified path is invalid." },
};

const WCHAR *cp_system_message(DWORD id)
{
    static WCHAR *cache[sizeof(system_messages) / sizeof(system_messages[0])];
    for (size_t i = 0; i < ARRAY_SIZE(system_messages); i++)
    {
        if (system_messages[i].id == id)
        {
            if (!cache[i]) cache[i] = cp_from_utf8(system_messages[i].text, -1, NULL);
            return cache[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ memory */

void * __cdecl cmdport_malloc(size_t n) { return malloc(n ? n : 1); }
void * __cdecl cmdport_calloc(size_t n, size_t s) { return calloc(n ? n : 1, s ? s : 1); }
void * __cdecl cmdport_realloc(void *p, size_t n) { return realloc(p, n ? n : 1); }
void __cdecl cmdport_free(void *p) { free(p); }
void * __cdecl cmdport_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
void * __cdecl cmdport_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }
void * __cdecl cmdport_memset(void *d, int c, size_t n) { return memset(d, c, n); }
void * __cdecl cmdport_memchr(const void *s, int c, size_t n) { return memchr(s, c, n); }
int __cdecl cmdport_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
size_t __cdecl cmdport_strlen(const char *s) { return strlen(s); }
char * __cdecl cmdport_strcpy(char *d, const char *s) { return strcpy(d, s); }
int __cdecl cmdport_strcmp(const char *a, const char *b) { return strcmp(a, b); }
char * __cdecl cmdport_strchr(const char *s, int c) { return strchr(s, c); }
char * __cdecl cmdport_strrchr(const char *s, int c) { return strrchr(s, c); }
int __cdecl cmdport_strncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }
char * __cdecl cmdport_strpbrk(const char *s, const char *set) { return strpbrk(s, set); }
char * __cdecl cmdport_strstr(const char *s, const char *f) { return strstr(s, f); }
/* ctype in the "C" locale, as the applets expect: never the host's locale tables */
int __cdecl cmdport_isupper(int c) { return c >= 'A' && c <= 'Z'; }
int __cdecl cmdport_islower(int c) { return c >= 'a' && c <= 'z'; }
int __cdecl cmdport_isalpha(int c) { return cmdport_isupper(c) || cmdport_islower(c); }
int __cdecl cmdport_isdigit(int c) { return c >= '0' && c <= '9'; }
int __cdecl cmdport_isalnum(int c) { return cmdport_isalpha(c) || cmdport_isdigit(c); }
int __cdecl cmdport_isxdigit(int c) { return cmdport_isdigit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'); }
int __cdecl cmdport_isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int __cdecl cmdport_isprint(int c) { return c >= 0x20 && c < 0x7f; }
int __cdecl cmdport_toupper(int c) { return cmdport_islower(c) ? c - 32 : c; }
int __cdecl cmdport_tolower(int c) { return cmdport_isupper(c) ? c + 32 : c; }
int __cdecl cmdport_atoi(const char *s) { return atoi(s); }
char * __cdecl cmdport_getenv(const char *s) { return getenv(s); }
void __cdecl cmdport_exit(int code) { cp_console_restore(); cp_status_report((DWORD)code); exit(code); }

/* qsort as Wine's msvcrt implements it (dlls/msvcrt/misc.c, LGPL-2.1-or-later): it makes the
 * comparisons native makes, so DIR /O with cmd's partial orderings lists entries like Windows.
 * The comparators are __cdecl, which Wine's headers make ms_abi on x86_64 (patches/0002). */
typedef int (__cdecl *crt_compare)(const void *, const void *);

static void msvcrt_swap(char *l, char *r, size_t size)
{
    while (size--) { char tmp = *l; *l++ = *r; *r++ = tmp; }
}

static void msvcrt_small_sort(void *base, size_t nmemb, size_t size, crt_compare compar)
{
    for (size_t e = nmemb; e > 1; e--)
    {
        char *max = base, *p = NULL;
        for (size_t i = 1; i < e; i++)
        {
            p = (char *)base + i * size;
            if (compar(p, max) > 0) max = p;
        }
        if (p != max) msvcrt_swap(p, max, size);
    }
}

void __cdecl cmdport_qsort(void *base, size_t nmemb, size_t size, crt_compare compar)
{
    size_t stack_lo[8 * sizeof(size_t)], stack_hi[8 * sizeof(size_t)];
    size_t beg, end, lo, hi, med;
    int stack_pos = 0;

    if (!base || !size || !compar || nmemb < 2 || (nmemb * size) / size != nmemb) return;
    stack_lo[0] = 0;
    stack_hi[0] = nmemb - 1;
#define X(i) ((char *)base + size * (i))
    while (stack_pos >= 0)
    {
        beg = stack_lo[stack_pos];
        end = stack_hi[stack_pos--];
        if (end - beg < 8)
        {
            msvcrt_small_sort(X(beg), end - beg + 1, size, compar);
            continue;
        }
        lo = beg;
        hi = end;
        med = lo + (hi - lo + 1) / 2;
        if (compar(X(lo), X(med)) > 0) msvcrt_swap(X(lo), X(med), size);
        if (compar(X(lo), X(hi)) > 0) msvcrt_swap(X(lo), X(hi), size);
        if (compar(X(med), X(hi)) > 0) msvcrt_swap(X(med), X(hi), size);
        lo++;
        hi--;
        for (;;)
        {
            while (lo <= hi)
            {
                if (lo != med && compar(X(lo), X(med)) > 0) break;
                lo++;
            }
            while (med != hi)
            {
                if (compar(X(hi), X(med)) <= 0) break;
                hi--;
            }
            if (hi < lo) break;
            msvcrt_swap(X(lo), X(hi), size);
            if (hi == med) med = lo;
            lo++;
            hi--;
        }
        while (hi > beg)
        {
            if (hi != med && compar(X(hi), X(med)) != 0) break;
            hi--;
        }
        if (hi - beg >= end - lo)
        {
            stack_lo[++stack_pos] = beg; stack_hi[stack_pos] = hi;
            stack_lo[++stack_pos] = lo;  stack_hi[stack_pos] = end;
        }
        else
        {
            stack_lo[++stack_pos] = lo;  stack_hi[stack_pos] = end;
            stack_lo[++stack_pos] = beg; stack_hi[stack_pos] = hi;
        }
    }
#undef X
}

static unsigned int rand_state = 1;
void __cdecl cmdport_srand(unsigned int seed) { rand_state = seed; }
int __cdecl cmdport_rand(void)
{
    /* The MSVCRT generator, so RANDOM behaves like on Windows. */
    rand_state = rand_state * 214013 + 2531011;
    return (rand_state >> 16) & 0x7fff;
}

__int64 __cdecl cmdport_time(__int64 *t)
{
    __int64 now = (__int64)time(NULL);
    if (t) *t = now;
    return now;
}

HANDLE WINAPI GetProcessHeap(void) { return (HANDLE)1; }

LPVOID WINAPI HeapAlloc(HANDLE heap, DWORD flags, SIZE_T size)
{
    (void)heap;
    return (flags & HEAP_ZERO_MEMORY) ? calloc(1, size ? size : 1) : malloc(size ? size : 1);
}

LPVOID WINAPI HeapReAlloc(HANDLE heap, DWORD flags, LPVOID p, SIZE_T size)
{
    (void)heap; (void)flags;
    return realloc(p, size ? size : 1);
}

BOOL WINAPI HeapFree(HANDLE heap, DWORD flags, LPVOID p)
{
    (void)heap; (void)flags;
    free(p);
    return TRUE;
}

HLOCAL WINAPI LocalAlloc(UINT flags, SIZE_T size)
{
    return (flags & LMEM_ZEROINIT) ? calloc(1, size ? size : 1) : malloc(size ? size : 1);
}

HLOCAL WINAPI LocalFree(HLOCAL p)
{
    free(p);
    return NULL;
}

/* ------------------------------------------------------------------ environment */

static WCHAR **env;      /* "NAME=value", kept sorted case-insensitively by name */
static size_t env_count, env_cap;

static size_t name_len(const WCHAR *entry)
{
    /* Hidden "=C:=C:\dir" entries start with '='. */
    const WCHAR *p = entry + (entry[0] == '=');
    while (*p && *p != '=') p++;
    return p - entry;
}

static int env_cmp_name(const WCHAR *a, size_t alen, const WCHAR *b, size_t blen)
{
    size_t n = alen < blen ? alen : blen;
    for (size_t i = 0; i < n; i++)
    {
        WCHAR ca = cp_upper(a[i]), cb = cp_upper(b[i]);
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    return alen == blen ? 0 : (alen < blen ? -1 : 1);
}

static long env_find(const WCHAR *name, size_t len, size_t *insert)
{
    size_t lo = 0, hi = env_count;
    while (lo < hi)
    {
        size_t mid = (lo + hi) / 2;
        int c = env_cmp_name(env[mid], name_len(env[mid]), name, len);
        if (!c) return (long)mid;
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    if (insert) *insert = lo;
    return -1;
}

static void env_set(const WCHAR *name, size_t nlen, const WCHAR *value)
{
    size_t pos;
    long i = env_find(name, nlen, &pos);
    if (!value)
    {
        if (i >= 0)
        {
            free(env[i]);
            memmove(env + i, env + i + 1, (env_count - i - 1) * sizeof(*env));
            env_count--;
        }
        return;
    }
    size_t vlen = cp_wlen(value);
    WCHAR *e = malloc((nlen + vlen + 2) * sizeof(WCHAR));
    if (i >= 0) memcpy(e, env[i], nlen * sizeof(WCHAR)); /* keep the existing case of the name */
    else memcpy(e, name, nlen * sizeof(WCHAR));
    e[nlen] = '=';
    memcpy(e + nlen + 1, value, (vlen + 1) * sizeof(WCHAR));
    if (i >= 0)
    {
        free(env[i]);
        env[i] = e;
        return;
    }
    if (env_count == env_cap)
    {
        env_cap = env_cap ? env_cap * 2 : 64;
        env = realloc(env, env_cap * sizeof(*env));
    }
    memmove(env + pos + 1, env + pos, (env_count - pos) * sizeof(*env));
    env[pos] = e;
    env_count++;
}

static void env_set_a(const char *name, const WCHAR *value)
{
    WCHAR *n = cp_from_utf8(name, -1, NULL);
    env_set(n, cp_wlen(n), value);
    free(n);
}

static const WCHAR *env_get_a(const char *name)
{
    WCHAR *n = cp_from_utf8(name, -1, NULL);
    long i = env_find(n, cp_wlen(n), NULL);
    free(n);
    return i >= 0 ? env[i] + name_len(env[i]) + 1 : NULL;
}

static void env_default_a(const char *name, const WCHAR *value)
{
    if (!env_get_a(name) && value) env_set_a(name, value);
}

static void env_default_path(const char *name, const char *unix_path)
{
    if (!env_get_a(name) && unix_path)
    {
        WCHAR *d = cp_dos_path(unix_path);
        if (d) env_set_a(name, d);
        free(d);
    }
}

void cp_env_init(char **envp)
{
    for (char **e = envp; e && *e; e++)
    {
        size_t len;
        WCHAR *w = cp_from_utf8(*e, -1, &len);
        size_t nl = name_len(w);
        if (nl < len && w[nl] == '=' && nl > 0)
        {
            /* Names used for the Windows view are converted below. */
            if (env_find(w, nl, NULL) < 0) env_set(w, nl, w + nl + 1);
        }
        free(w);
    }

    /* A COMSPEC in host form (set by a POSIX parent) names this shell: Windows form instead. */
    const char *comspec = getenv("COMSPEC");
    if (comspec && comspec[0] == '/')
    {
        WCHAR *d = cp_dos_path(comspec);
        if (d) env_set_a("COMSPEC", d);
        free(d);
    }

    /* PATH: the host list becomes a Windows path list on the mapped drive. */
    const char *path = getenv("PATH");
    if (path)
    {
        WCHAR *dos = cp_unix_pathlist_to_dos(path);
        env_set_a("PATH", dos);
        free(dos);
    }

    char host[256] = "localhost";
    gethostname(host, sizeof(host) - 1);
    for (char *p = host; *p; p++) { if (*p == '.') { *p = 0; break; } if (*p >= 'a' && *p <= 'z') *p -= 32; }
    WCHAR *whost = cp_from_utf8(host, -1, NULL);
    env_default_a("COMPUTERNAME", whost);
    free(whost);

    const char *user = getenv("USER");
    if (!user) user = getenv("LOGNAME");
    if (user)
    {
        WCHAR *u = cp_from_utf8(user, -1, NULL);
        env_default_a("USERNAME", u);
        free(u);
    }
    env_default_a("OS", W("Windows_NT"));
    env_default_a("PATHEXT", W(".COM;.EXE;.BAT;.CMD;."));
    env_default_a("SystemDrive", W("C:"));
    /* Windows always has these; scripts test them. The "Windows directory" is where this binary
     * is (GetSystemDirectoryW agrees), and COMSPEC names this binary. */
    env_default_path("COMSPEC", cp_self_exe());
    {
        char *dir = strdup(cp_self_exe()), *slash = strrchr(dir, '/');
        if (slash) { if (slash == dir) slash[1] = 0; else *slash = 0; }
        env_default_path("SystemRoot", dir);
        env_default_path("windir", dir);
        /* PATH starts with the system directory on Windows, so "find" or "timeout" is Windows'
         * own program and not a host one of the same name: here that directory is this binary's,
         * where the applets appear. Put it first, once. */
        WCHAR *ddir = cp_dos_path(dir);
        if (ddir)
        {
            const WCHAR *cur = env_get_a("PATH");
            size_t dl = cp_wlen(ddir), cl = cur ? cp_wlen(cur) : 0, n = dl;
            WCHAR *np = malloc((cl + dl + 2) * sizeof(WCHAR));
            memcpy(np, ddir, dl * sizeof(WCHAR));
            for (const WCHAR *p = cur; p && *p; )
            {
                const WCHAR *e = p;
                while (*e && *e != ';') e++;
                if (e > p && !((size_t)(e - p) == dl && !cp_wnicmp(p, ddir, dl)))
                {
                    np[n++] = ';';
                    memcpy(np + n, p, (e - p) * sizeof(WCHAR));
                    n += e - p;
                }
                p = *e ? e + 1 : e;
            }
            np[n] = 0;
            env_set_a("PATH", np);
            free(np);
            free(ddir);
        }
        free(dir);
    }
    const char *home = getenv("HOME");
    env_default_path("USERPROFILE", home);
    if (home)
    {
        WCHAR *d = cp_dos_path(home);
        if (d && d[0] && d[1] == ':')
        {
            WCHAR drive[3] = { d[0], ':', 0 };
            env_default_a("HOMEDRIVE", drive);
            env_default_a("HOMEPATH", d[2] ? d + 2 : W("\\"));
        }
        free(d);
    }
    const char *tmp = getenv("TMPDIR");
    if (!tmp || access(tmp, W_OK)) tmp = "/tmp";
    env_default_path("TEMP", tmp);
    env_default_path("TMP", tmp);
}

/* Environment for a host process: PATH back to the host form, hidden entries dropped. */
char **cp_env_build_unix(const WCHAR *block)
{
    size_t n = 0, i = 0;
    const WCHAR *p;
    if (!block)
    {
        char **out = malloc((env_count + 1) * sizeof(char *));
        for (size_t k = 0; k < env_count; k++)
        {
            if (env[k][0] == '=') continue;
            size_t nl = name_len(env[k]);
            if (nl == 4 && !cp_wnicmp(env[k], W("PATH"), 4))
            {
                char *list = cp_dos_pathlist_to_unix(env[k] + 5);
                out[i] = malloc(strlen(list) + 6);
                sprintf(out[i], "PATH=%s", list);
                free(list);
                i++;
            }
            else out[i++] = cp_to_utf8(env[k], -1);
        }
        out[i] = NULL;
        return out;
    }
    for (p = block; *p; p += cp_wlen(p) + 1) n++;
    char **out = malloc((n + 1) * sizeof(char *));
    for (p = block; *p; p += cp_wlen(p) + 1)
    {
        if (p[0] == '=') continue;
        size_t nl = name_len(p);
        if (nl == 4 && !cp_wnicmp(p, W("PATH"), 4))
        {
            char *list = cp_dos_pathlist_to_unix(p + 5);
            out[i] = malloc(strlen(list) + 6);
            sprintf(out[i], "PATH=%s", list);
            free(list);
            i++;
        }
        else out[i++] = cp_to_utf8(p, -1);
    }
    out[i] = NULL;
    return out;
}

DWORD WINAPI GetEnvironmentVariableW(LPCWSTR name, LPWSTR buf, DWORD size)
{
    long i = env_find(name, cp_wlen(name), NULL);
    if (i < 0)
    {
        SetLastError(ERROR_ENVVAR_NOT_FOUND);
        if (buf && size) buf[0] = 0;
        return 0;
    }
    const WCHAR *v = env[i] + name_len(env[i]) + 1;
    DWORD len = (DWORD)cp_wlen(v);
    if (!buf || len + 1 > size) return len + 1;
    memcpy(buf, v, (len + 1) * sizeof(WCHAR));
    return len;
}

BOOL WINAPI SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value)
{
    if (!name || !name[0] || (name[0] != '=' && name[cp_wlen(name) - 1] == '='))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    for (const WCHAR *p = name + 1; *p; p++)
        if (*p == '=') { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    env_set(name, cp_wlen(name), value);
    return TRUE;
}

LPWCH WINAPI GetEnvironmentStringsW(void)
{
    size_t total = 1;
    for (size_t i = 0; i < env_count; i++) total += cp_wlen(env[i]) + 1;
    WCHAR *block = malloc(total * sizeof(WCHAR)), *p = block;
    for (size_t i = 0; i < env_count; i++)
    {
        size_t l = cp_wlen(env[i]) + 1;
        memcpy(p, env[i], l * sizeof(WCHAR));
        p += l;
    }
    *p = 0;
    return block;
}

BOOL WINAPI FreeEnvironmentStringsW(LPWCH block)
{
    free(block);
    return TRUE;
}

/* ------------------------------------------------------------------ entry point */

WCHAR *cp_command_line;
int __cdecl wmain(int argc, WCHAR *argv[]);

/* Windows command-line quoting (the inverse of CommandLineToArgvW). */
static void append_quoted(char **buf, size_t *len, size_t *cap, const char *arg)
{
    int needs = !*arg || strpbrk(arg, " \t\"") != NULL;
#define PUT(c) do { if (*len + 2 >= *cap) { *cap = *cap * 2 + 64; *buf = realloc(*buf, *cap); } (*buf)[(*len)++] = (c); } while (0)
    if (!needs)
    {
        for (const char *p = arg; *p; p++) PUT(*p);
        return;
    }
    PUT('"');
    for (const char *p = arg;; p++)
    {
        size_t bs = 0;
        while (*p == '\\') { bs++; p++; }
        if (!*p) { for (size_t k = 0; k < bs * 2; k++) PUT('\\'); break; }
        if (*p == '"') { for (size_t k = 0; k < bs * 2 + 1; k++) PUT('\\'); PUT('"'); }
        else { for (size_t k = 0; k < bs; k++) PUT('\\'); PUT(*p); }
    }
    PUT('"');
#undef PUT
}

LPWSTR WINAPI GetCommandLineW(void) { return cp_command_line; }

int main(int argc, char **argv)
{
    setlocale(LC_CTYPE, "");
    cp_process_init(argv[0]);
    cp_status_init();
    cp_path_init();
    cp_env_init(environ);
    cp_std_init();
    cp_console_init();

    const char *raw = getenv("WINECMD_CMDLINE");
    if (raw)
    {
        cp_command_line = cp_from_utf8(raw, -1, NULL);
        unsetenv("WINECMD_CMDLINE");
        SetEnvironmentVariableW(W("WINECMD_CMDLINE"), NULL);
    }
    else
    {
        size_t len = 0, cap = 256;
        char *buf = malloc(cap);
        for (int i = 0; i < argc; i++)
        {
            if (i) { if (len + 2 >= cap) buf = realloc(buf, cap *= 2); buf[len++] = ' '; }
            append_quoted(&buf, &len, &cap, i ? argv[i] : "cmd");
        }
        buf[len] = 0;
        cp_command_line = cp_from_utf8(buf, -1, NULL);
        free(buf);
    }

    WCHAR **wargv = calloc(argc + 1, sizeof(WCHAR *));
    for (int i = 0; i < argc; i++) wargv[i] = cp_from_utf8(argv[i], -1, NULL);
    int rc = wmain(argc, wargv);
    cp_console_restore();
    cp_status_report((DWORD)rc);
    return rc;
}

void WINAPI ExitProcess(UINT code)
{
    cp_console_restore();
    cp_status_report(code);
    fflush(stdout);
    _exit((int)code);
}

HMODULE WINAPI GetModuleHandleW(LPCWSTR name)
{
    (void)name;
    return (HMODULE)1;
}

DWORD WINAPI GetModuleFileNameW(HMODULE mod, LPWSTR buf, DWORD size)
{
    WCHAR *d = cp_dos_path(cp_self_exe());
    DWORD len;
    (void)mod;
    if (!d) return 0;
    len = (DWORD)cp_wlen(d);
    if (len >= size)
    {
        if (size) { memcpy(buf, d, (size - 1) * sizeof(WCHAR)); buf[size - 1] = 0; }
        free(d);
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return size;
    }
    memcpy(buf, d, (len + 1) * sizeof(WCHAR));
    free(d);
    return len;
}

void WINAPI GetStartupInfoW(LPSTARTUPINFOW si)
{
    DWORD cb = si->cb;
    memset(si, 0, sizeof(*si));
    si->cb = cb ? cb : sizeof(*si);
}

NTSTATUS WINAPI RtlGetVersion(RTL_OSVERSIONINFOEXW *info)
{
    /* The Windows release Wine itself reports by default. */
    info->dwMajorVersion = 10;
    info->dwMinorVersion = 0;
    info->dwBuildNumber = 19045;
    info->dwPlatformId = VER_PLATFORM_WIN32_NT;
    info->szCSDVersion[0] = 0;
    if (info->dwOSVersionInfoSize >= sizeof(RTL_OSVERSIONINFOEXW))
    {
        info->wServicePackMajor = info->wServicePackMinor = 0;
        info->wSuiteMask = 0;
        info->wProductType = VER_NT_WORKSTATION;
    }
    return 0;
}

UINT WINAPI GetSystemDirectoryW(LPWSTR buf, UINT size)
{
    /* Where the executable lives: START looks for helpers there. */
    WCHAR *d = cp_dos_path(cp_self_exe());
    UINT len;
    if (!d) return 0;
    WCHAR *slash = NULL;
    for (WCHAR *p = d; *p; p++) if (*p == '\\') slash = p;
    if (slash && slash > d + 2) *slash = 0;
    else if (slash) slash[1] = 0;
    len = (UINT)cp_wlen(d);
    if (len + 1 > size) { free(d); return len + 1; }
    memcpy(buf, d, (len + 1) * sizeof(WCHAR));
    free(d);
    return len;
}
