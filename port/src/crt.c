/*
 * The part of the C runtime and Win32 API that is pure computation on 16-bit strings:
 * wide string functions, the printf engine behind swprintf/wsprintfW, FormatMessageW and
 * _wsplitpath. Compiled in the Windows view (Wine's msvcrt headers, 16-bit wchar_t, Windows
 * calling convention), exactly like the programs/cmd sources that call it.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>
#include <wchar.h>
#include <wctype.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winuser.h>
#include <wincon.h>

/* Helpers implemented in the POSIX view (native calling convention). */
void *cp_file_open(const WCHAR *name, const WCHAR *mode, int is_pipe);
WCHAR *cp_file_getws(WCHAR *buf, int n, void *f);
int cp_file_eof(void *f);
int cp_file_close(void *f);
void *cp_file_std(unsigned int index);
int cp_file_fd(void *f);
char *cp_file_gets(char *buf, int n, void *f);
size_t cp_file_read(void *buf, size_t size, size_t count, void *f);
int cp_kbhit(void);
int *cp_errno(void);
const WCHAR *cp_system_message(DWORD id);
WCHAR cp_upper(WCHAR c);
WCHAR cp_lower(WCHAR c);
int cp_isalpha(WCHAR c);

/* ---------------------------------------------------------------- strings */

size_t __cdecl wcslen(const wchar_t *s)
{
    const wchar_t *p = s;
    while (*p) p++;
    return p - s;
}

wchar_t * __cdecl wcscpy(wchar_t *d, const wchar_t *s)
{
    wchar_t *r = d;
    while ((*d++ = *s++));
    return r;
}

wchar_t * __cdecl wcscat(wchar_t *d, const wchar_t *s)
{
    wcscpy(d + wcslen(d), s);
    return d;
}

int __cdecl wcscmp(const wchar_t *a, const wchar_t *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (*a > *b) - (*a < *b);
}

int __cdecl wcsncmp(const wchar_t *a, const wchar_t *b, size_t n)
{
    if (!n) return 0;
    while (--n && *a && *a == *b) { a++; b++; }
    return (*a > *b) - (*a < *b);
}

int __cdecl _wcsicmp(const wchar_t *a, const wchar_t *b)
{
    for (;;)
    {
        wchar_t ca = cp_lower(*a), cb = cp_lower(*b);
        if (ca != cb || !ca) return (ca > cb) - (ca < cb);
        a++; b++;
    }
}

int __cdecl _wcsnicmp(const wchar_t *a, const wchar_t *b, size_t n)
{
    while (n--)
    {
        wchar_t ca = cp_lower(*a), cb = cp_lower(*b);
        if (ca != cb || !ca) return (ca > cb) - (ca < cb);
        a++; b++;
    }
    return 0;
}

wchar_t * __cdecl wcschr(const wchar_t *s, wchar_t c)
{
    do { if (*s == c) return (wchar_t *)s; } while (*s++);
    return NULL;
}

wchar_t * __cdecl wcsrchr(const wchar_t *s, wchar_t c)
{
    const wchar_t *r = NULL;
    do { if (*s == c) r = s; } while (*s++);
    return (wchar_t *)r;
}

wchar_t * __cdecl wcsstr(const wchar_t *h, const wchar_t *n)
{
    size_t ln = wcslen(n);
    if (!ln) return (wchar_t *)h;
    for (; *h; h++)
        if (*h == *n && !wcsncmp(h, n, ln)) return (wchar_t *)h;
    return NULL;
}

wchar_t * __cdecl wcspbrk(const wchar_t *s, const wchar_t *accept)
{
    for (; *s; s++)
        if (wcschr(accept, *s)) return (wchar_t *)s;
    return NULL;
}

size_t __cdecl wcscspn(const wchar_t *s, const wchar_t *reject)
{
    const wchar_t *p = s;
    while (*p && !wcschr(reject, *p)) p++;
    return p - s;
}

size_t __cdecl wcsspn(const wchar_t *s, const wchar_t *accept)
{
    const wchar_t *p = s;
    while (*p && wcschr(accept, *p)) p++;
    return p - s;
}

wchar_t * __cdecl _wcslwr(wchar_t *s)
{
    for (wchar_t *p = s; *p; p++) *p = cp_lower(*p);
    return s;
}

wchar_t * __cdecl _wcsupr(wchar_t *s)
{
    for (wchar_t *p = s; *p; p++) *p = cp_upper(*p);
    return s;
}

wchar_t * __cdecl _wcsrev(wchar_t *s)
{
    size_t n = wcslen(s);
    for (size_t i = 0; i < n / 2; i++)
    {
        wchar_t t = s[i];
        s[i] = s[n - 1 - i];
        s[n - 1 - i] = t;
    }
    return s;
}

wchar_t * __cdecl _wcsdup(const wchar_t *s)
{
    size_t n = (wcslen(s) + 1) * sizeof(wchar_t);
    wchar_t *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

errno_t __cdecl wcsncpy_s(wchar_t *d, size_t dsize, const wchar_t *s, size_t count)
{
    size_t i;
    if (!d || !dsize) return 22;
    if (!s) { d[0] = 0; return count ? 22 : 0; }
    for (i = 0; i < count && s[i] && i < dsize - 1; i++) d[i] = s[i];
    d[i] = 0;
    if (i < count && s[i] && count != (size_t)-1) return 80; /* STRUNCATE-ish */
    return 0;
}

errno_t __cdecl wcsncat_s(wchar_t *d, size_t dsize, const wchar_t *s, size_t count)
{
    size_t len;
    if (!d || !dsize) return 22;
    len = wcslen(d);
    if (len >= dsize) return 22;
    return wcsncpy_s(d + len, dsize - len, s, count);
}

int __cdecl iswspace(wint_t c) { return c == ' ' || (c >= 9 && c <= 13) || c == 0xa0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200a); }
int __cdecl iswdigit(wint_t c) { return c >= '0' && c <= '9'; }
int __cdecl iswxdigit(wint_t c) { return iswdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int __cdecl iswalpha(wint_t c) { return cp_isalpha(c); }
int __cdecl iswalnum(wint_t c) { return iswalpha(c) || iswdigit(c); }
int __cdecl iswupper(wint_t c) { return cp_isalpha(c) && cp_lower(c) != c; }
int __cdecl iswlower(wint_t c) { return cp_isalpha(c) && cp_upper(c) != c; }
int __cdecl iswprint(wint_t c) { return c >= 0x20 && c != 0x7f && !(c >= 0x80 && c < 0xa0); }
wint_t __cdecl towlower(wint_t c) { return cp_lower(c); }
wint_t __cdecl towupper(wint_t c) { return cp_upper(c); }

static unsigned long long parse_unsigned(const wchar_t *s, wchar_t **end, int base, int *neg, int *any)
{
    unsigned long long v = 0;
    *neg = 0;
    *any = 0;
    while (iswspace(*s)) s++;
    if (*s == '-') { *neg = 1; s++; }
    else if (*s == '+') s++;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') && iswxdigit(s[2]))
    {
        s += 2;
        base = 16;
    }
    else if (base == 0)
        base = (s[0] == '0') ? 8 : 10;
    for (;; s++)
    {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'z') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z') d = *s - 'A' + 10;
        else break;
        if (d >= base) break;
        v = v * base + d;
        *any = 1;
    }
    if (end) *end = (wchar_t *)s;
    return v;
}

__msvcrt_long __cdecl wcstol(const wchar_t *s, wchar_t **end, int base)
{
    int neg, any;
    const wchar_t *start = s;
    unsigned long long v = parse_unsigned(s, end, base, &neg, &any);
    if (!any && end) *end = (wchar_t *)start;
    /* Windows long is 32 bits: saturate like the real wcstol. */
    if (neg) return v > 0x80000000ull ? (__msvcrt_long)(-2147483647 - 1) : (__msvcrt_long)(0 - v);
    return v > 0x7fffffffull ? 2147483647 : (__msvcrt_long)v;
}

__msvcrt_ulong __cdecl wcstoul(const wchar_t *s, wchar_t **end, int base)
{
    int neg, any;
    const wchar_t *start = s;
    unsigned long long v = parse_unsigned(s, end, base, &neg, &any);
    if (!any && end) *end = (wchar_t *)start;
    if (v > 0xffffffffull) v = 0xffffffffull;
    return neg ? (__msvcrt_ulong)(0u - (unsigned int)v) : (__msvcrt_ulong)v;
}

int __cdecl _wtoi(const wchar_t *s) { return (int)wcstol(s, NULL, 10); }
__msvcrt_long __cdecl _wtol(const wchar_t *s) { return wcstol(s, NULL, 10); }

/* ---------------------------------------------------------------- printf engine */

struct out
{
    wchar_t *buf;
    size_t size;     /* capacity, (size_t)-1 for unbounded */
    size_t len;      /* characters produced */
};

static void put(struct out *o, wchar_t c)
{
    if (o->size == (size_t)-1 || o->len < o->size) o->buf[o->len] = c;
    o->len++;
}

static void put_n(struct out *o, wchar_t c, int n)
{
    while (n-- > 0) put(o, c);
}

enum arg_size { SZ_INT, SZ_LONG, SZ_LONGLONG, SZ_SIZE, SZ_SHORT, SZ_CHAR };

static void fmt_number(struct out *o, unsigned long long v, int neg, int base, int upper,
                       int left, int plus, int space, int zero, int alt, int width, int prec)
{
    wchar_t tmp[70];
    int n = 0, total;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    wchar_t sign = 0;
    if (neg) sign = '-';
    else if (plus) sign = '+';
    else if (space) sign = ' ';
    if (v == 0 && prec == 0) n = 0;
    else do { tmp[n++] = digits[v % base]; v /= base; } while (v);
    int pad0 = (prec > n) ? prec - n : 0;
    int prefix = 0;
    if (alt && base == 16 && n) prefix = 2;
    if (alt && base == 8 && !pad0) pad0 = 1;
    total = n + pad0 + prefix + (sign ? 1 : 0);
    if (zero && !left && prec < 0 && width > total) { pad0 += width - total; total = width; }
    if (!left) put_n(o, ' ', width - total);
    if (sign) put(o, sign);
    if (prefix) { put(o, '0'); put(o, upper ? 'X' : 'x'); }
    put_n(o, '0', pad0);
    while (n) put(o, tmp[--n]);
    if (left) put_n(o, ' ', width - total);
}

static void fmt_wstr(struct out *o, const wchar_t *s, int left, int width, int prec)
{
    int n = 0;
    if (!s) s = L"(null)";
    while ((prec < 0 || n < prec) && s[n]) n++;
    if (!left) put_n(o, ' ', width - n);
    for (int i = 0; i < n; i++) put(o, s[i]);
    if (left) put_n(o, ' ', width - n);
}

static void fmt_astr(struct out *o, const char *s, int left, int width, int prec)
{
    int n = 0;
    if (!s) s = "(null)";
    while ((prec < 0 || n < prec) && s[n]) n++;
    if (!left) put_n(o, ' ', width - n);
    for (int i = 0; i < n; i++) put(o, (unsigned char)s[i]);
    if (left) put_n(o, ' ', width - n);
}

/* Formats with Windows semantics. In a wide format %s/%c are wide unless 'h'; in a narrow
 * format they are narrow unless 'l'/'w'. %S/%C swap. */
static void engine(struct out *o, const wchar_t *wfmt, const char *afmt, int wide, va_list *ap)
{
    for (size_t i = 0;; i++)
    {
        wchar_t c = wfmt ? wfmt[i] : (unsigned char)afmt[i];
        if (!c) break;
        if (c != '%') { put(o, c); continue; }
#define NEXT() (wfmt ? wfmt[++i] : (unsigned char)afmt[++i])
#define PEEK() (wfmt ? wfmt[i + 1] : (unsigned char)afmt[i + 1])
        int left = 0, plus = 0, space = 0, zero = 0, alt = 0, width = 0, prec = -1;
        enum arg_size sz = SZ_INT;
        int hflag = 0, lflag = 0;
        for (;;)
        {
            c = NEXT();
            if (c == '-') left = 1;
            else if (c == '+') plus = 1;
            else if (c == ' ') space = 1;
            else if (c == '0') zero = 1;
            else if (c == '#') alt = 1;
            else break;
        }
        if (c == '*') { width = va_arg(*ap, int); if (width < 0) { left = 1; width = -width; } c = NEXT(); }
        else while (c >= '0' && c <= '9') { width = width * 10 + (c - '0'); c = NEXT(); }
        if (c == '.')
        {
            prec = 0;
            c = NEXT();
            if (c == '*') { prec = va_arg(*ap, int); c = NEXT(); }
            else while (c >= '0' && c <= '9') { prec = prec * 10 + (c - '0'); c = NEXT(); }
        }
        for (;;)
        {
            if (c == 'h') { hflag = 1; sz = (sz == SZ_SHORT) ? SZ_CHAR : SZ_SHORT; c = NEXT(); }
            else if (c == 'l') { lflag = 1; sz = (sz == SZ_LONG) ? SZ_LONGLONG : SZ_LONG; c = NEXT(); }
            else if (c == 'w') { lflag = 1; c = NEXT(); }
            else if (c == 'L' || c == 'q') { sz = SZ_LONGLONG; c = NEXT(); }
            else if (c == 'z' || c == 't' || c == 'j') { sz = (c == 'j') ? SZ_LONGLONG : SZ_SIZE; c = NEXT(); }
            else if (c == 'I')
            {
                wchar_t n1 = PEEK();
                if (n1 == '6') { NEXT(); NEXT(); sz = SZ_LONGLONG; }
                else if (n1 == '3') { NEXT(); NEXT(); sz = SZ_INT; }
                else sz = SZ_SIZE;
                c = NEXT();
            }
            else break;
        }
        switch (c)
        {
        case '%': put(o, '%'); break;
        case 'c': case 'C':
        {
            int is_wide = (c == 'c') ? (wide ? !hflag : lflag) : !(wide ? 1 : !hflag && !lflag ? 0 : lflag);
            int ch = va_arg(*ap, int);
            if (c == 'C') is_wide = !wide || lflag;
            if (!left) put_n(o, ' ', width - 1);
            put(o, is_wide ? (wchar_t)ch : (wchar_t)(unsigned char)ch);
            if (left) put_n(o, ' ', width - 1);
            break;
        }
        case 's': case 'S':
        {
            int is_wide = wide ? !hflag : lflag;
            if (c == 'S') is_wide = wide ? (lflag ? 1 : 0) : !hflag;
            void *p = va_arg(*ap, void *);
            if (is_wide) fmt_wstr(o, p, left, width, prec);
            else fmt_astr(o, p, left, width, prec);
            break;
        }
        case 'd': case 'i':
        {
            long long v;
            if (sz == SZ_LONGLONG) v = va_arg(*ap, long long);
            else if (sz == SZ_SIZE) v = (long long)va_arg(*ap, intptr_t);
            else if (sz == SZ_LONG) v = (int)va_arg(*ap, long); /* Windows long is 32-bit */
            else v = va_arg(*ap, int);
            if (sz == SZ_SHORT) v = (short)v;
            if (sz == SZ_CHAR) v = (signed char)v;
            fmt_number(o, v < 0 ? 0ull - (unsigned long long)v : (unsigned long long)v, v < 0, 10, 0,
                       left, plus, space, zero, 0, width, prec);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': case 'p':
        {
            unsigned long long v;
            int base = (c == 'u') ? 10 : (c == 'o') ? 8 : 16;
            if (c == 'p') { v = (uintptr_t)va_arg(*ap, void *); prec = sizeof(void *) * 2; c = 'X'; }
            else if (sz == SZ_LONGLONG) v = va_arg(*ap, unsigned long long);
            else if (sz == SZ_SIZE) v = va_arg(*ap, uintptr_t);
            else if (sz == SZ_LONG) v = (unsigned int)va_arg(*ap, unsigned long);
            else v = va_arg(*ap, unsigned int);
            if (sz == SZ_SHORT) v = (unsigned short)v;
            if (sz == SZ_CHAR) v = (unsigned char)v;
            fmt_number(o, v, 0, base, c == 'X', left, 0, 0, zero, alt, width, prec);
            break;
        }
        case 'n':
            (void)va_arg(*ap, void *);
            break;
        case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a': case 'A':
        {
            double d = va_arg(*ap, double);
            long long ip = (long long)d;
            fmt_number(o, ip < 0 ? 0ull - (unsigned long long)ip : (unsigned long long)ip, d < 0, 10, 0,
                       left, plus, space, zero, 0, width, -1);
            break;
        }
        default:
            if (!c) return;
            put(o, c);
            break;
        }
#undef NEXT
#undef PEEK
    }
}

#define OPT_STANDARD_SNPRINTF 0x2

static int finish(struct out *o, unsigned __int64 options)
{
    if (o->size == (size_t)-1)
    {
        o->buf[o->len] = 0;
        return (int)o->len;
    }
    if (!o->size) return (options & OPT_STANDARD_SNPRINTF) ? (int)o->len : -1;
    if (o->len < o->size)
    {
        o->buf[o->len] = 0;
        return (int)o->len;
    }
    o->buf[o->size - 1] = 0;
    return (options & OPT_STANDARD_SNPRINTF) ? (int)o->len : -1;
}

int __cdecl __stdio_common_vswprintf(unsigned __int64 options, wchar_t *str, size_t len,
                                     const wchar_t *format, _locale_t locale, va_list valist)
{
    struct out o = { str, len, 0 };
    va_list ap;
    (void)locale;
    va_copy(ap, valist);
    engine(&o, format, NULL, 1, &ap);
    va_end(ap);
    return finish(&o, options);
}

int __cdecl __stdio_common_vsprintf(unsigned __int64 options, char *str, size_t len,
                                    const char *format, _locale_t locale, va_list valist)
{
    wchar_t tmp[4096];
    struct out o = { tmp, ARRAY_SIZE(tmp) - 1, 0 };
    va_list ap;
    size_t n, i;
    (void)locale;
    va_copy(ap, valist);
    engine(&o, NULL, format, 0, &ap);
    va_end(ap);
    n = o.len < ARRAY_SIZE(tmp) - 1 ? o.len : ARRAY_SIZE(tmp) - 1;
    if (len == (size_t)-1) len = n + 1;
    for (i = 0; i < n && i + 1 < len; i++) str[i] = (char)tmp[i];
    if (len) str[i] = 0;
    if (n >= len) return (options & OPT_STANDARD_SNPRINTF) ? (int)n : -1;
    return (int)n;
}

INT WINAPIV wsprintfW(LPWSTR buffer, LPCWSTR format, ...)
{
    /* wsprintf: at most 1024 characters, %s is wide. */
    struct out o = { buffer, 1024, 0 };
    va_list ap;
    va_start(ap, format);
    engine(&o, format, NULL, 1, &ap);
    va_end(ap);
    return finish(&o, 0) < 0 ? 1023 : (int)o.len;
}

INT WINAPI wvsprintfW(LPWSTR buffer, LPCWSTR format, va_list args)
{
    struct out o = { buffer, 1024, 0 };
    va_list ap;
    va_copy(ap, args);
    engine(&o, format, NULL, 1, &ap);
    va_end(ap);
    return finish(&o, 0) < 0 ? 1023 : (int)o.len;
}

/* ---------------------------------------------------------------- FormatMessageW */

DWORD WINAPI FormatMessageW(DWORD flags, LPCVOID source, DWORD id, DWORD lang, LPWSTR buffer,
                            DWORD size, __ms_va_list *args)
{
    const WCHAR *fmt;
    WCHAR *out = NULL;
    size_t cap = 256, n = 0;
    ULONG_PTR argv[100] = { 0 };
    int maxarg = 0;
    BOOL use_array = (flags & FORMAT_MESSAGE_ARGUMENT_ARRAY) != 0;
    (void)lang;

    if (flags & FORMAT_MESSAGE_FROM_STRING)
        fmt = source;
    else if (flags & FORMAT_MESSAGE_FROM_SYSTEM)
    {
        fmt = cp_system_message(id);
        if (!fmt)
        {
            SetLastError(ERROR_MR_MID_NOT_FOUND);
            return 0;
        }
    }
    else
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    /* First pass: which inserts are used and as what, so the va_list can be walked in order. */
    char types[100] = { 0 };
    if (!(flags & FORMAT_MESSAGE_IGNORE_INSERTS))
    {
        for (const WCHAR *p = fmt; *p; p++)
        {
            if (*p != '%') continue;
            p++;
            if (*p >= '1' && *p <= '9')
            {
                int idx = *p - '0';
                if (p[1] >= '0' && p[1] <= '9') { idx = idx * 10 + (p[1] - '0'); p++; }
                char t = 's';
                if (p[1] == '!')
                {
                    const WCHAR *q = p + 2;
                    while (*q && *q != '!') q++;
                    if (*q == '!') t = (char)q[-1];
                    /* I64 forms */
                    for (const WCHAR *r = p + 2; r < q; r++) if (r[0] == 'I' && r[1] == '6') t = 'L';
                }
                if (idx > maxarg) maxarg = idx;
                types[idx] = t;
            }
            else if (!*p) break;
        }
        for (int i = 1; i <= maxarg; i++)
        {
            if (use_array)
                argv[i] = ((ULONG_PTR *)args)[i - 1];
            else if (args)
            {
                if (types[i] == 'L') argv[i] = (ULONG_PTR)va_arg(*args, ULONGLONG);
                else if (types[i] == 's' || types[i] == 'S' || types[i] == 'p' || types[i] == 0) argv[i] = (ULONG_PTR)va_arg(*args, void *);
                else argv[i] = (ULONG_PTR)(unsigned int)va_arg(*args, int);
            }
        }
    }

    out = malloc(cap * sizeof(WCHAR));
#define EMIT(ch) do { if (n + 2 >= cap) { cap *= 2; out = realloc(out, cap * sizeof(WCHAR)); } out[n++] = (ch); } while (0)
    for (const WCHAR *p = fmt; *p; p++)
    {
        if (*p != '%') { EMIT(*p); continue; }
        p++;
        if (!*p) break;
        if (flags & FORMAT_MESSAGE_IGNORE_INSERTS)
        {
            if (*p >= '0' && *p <= '9') { EMIT('%'); EMIT(*p); continue; }
        }
        if (*p >= '1' && *p <= '9')
        {
            int idx = *p - '0';
            WCHAR spec[16] = { '%', 's', 0 };
            if (p[1] >= '0' && p[1] <= '9') { idx = idx * 10 + (p[1] - '0'); p++; }
            if (p[1] == '!')
            {
                const WCHAR *q = p + 2;
                int k = 1;
                while (*q && *q != '!' && k < 14) spec[k++] = *q++;
                spec[k] = 0;
                if (*q == '!') p = q;
            }
            WCHAR tmp[512];
            struct out o = { tmp, ARRAY_SIZE(tmp) - 1, 0 };
            /* Build a one-argument call to the engine. */
            if (spec[1] == 's' && spec[2] == 0)
                fmt_wstr(&o, (const WCHAR *)argv[idx], 0, 0, -1);
            else if (spec[1] == 'S' && spec[2] == 0)
                fmt_astr(&o, (const char *)argv[idx], 0, 0, -1);
            else
            {
                /* Re-dispatch through a tiny va_list-free formatter: flags "-" and "0" and a
                 * width ("%1!9u!", "%1!04x!") are honoured, as by Windows' printf-style inserts. */
                WCHAR t = spec[wcslen(spec) - 1];
                const WCHAR *f = spec + 1;
                int left = 0, zero = 0, width = 0;
                for (; *f == '-' || *f == '0'; f++) { if (*f == '-') left = 1; else zero = 1; }
                for (; *f >= '0' && *f <= '9'; f++) width = width * 10 + (*f - '0');
                if (t == 's')
                    fmt_wstr(&o, (const WCHAR *)argv[idx], left, width, -1);
                else if (t == 'S')
                    fmt_astr(&o, (const char *)argv[idx], left, width, -1);
                else if (t == 'd' || t == 'i')
                    fmt_number(&o, (int)argv[idx] < 0 ? 0u - (unsigned)argv[idx] : (unsigned)argv[idx],
                               (int)argv[idx] < 0, 10, 0, left, 0, 0, zero, 0, width, -1);
                else if (t == 'x' || t == 'X')
                    fmt_number(&o, argv[idx], 0, 16, t == 'X', left, 0, 0, zero, 0, width, -1);
                else if (t == 'c')
                    put(&o, (WCHAR)argv[idx]);
                else
                    fmt_number(&o, argv[idx], 0, 10, 0, left, 0, 0, zero, 0, width, -1);
            }
            for (size_t k = 0; k < o.len && k < ARRAY_SIZE(tmp) - 1; k++) EMIT(tmp[k]);
            continue;
        }
        switch (*p)
        {
        case '0': goto done;
        case 'n': EMIT('\r'); EMIT('\n'); break;
        case 'r': EMIT('\r'); break;
        case 't': EMIT('\t'); break;
        case 'b': EMIT(' '); break;
        default: EMIT(*p); break;
        }
    }
done:
    out[n] = 0;
#undef EMIT
    if (flags & FORMAT_MESSAGE_ALLOCATE_BUFFER)
    {
        WCHAR *l = LocalAlloc(LMEM_FIXED, (n + 1) * sizeof(WCHAR));
        memcpy(l, out, (n + 1) * sizeof(WCHAR));
        *(WCHAR **)buffer = l;
    }
    else
    {
        if (n + 1 > size)
        {
            free(out);
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return 0;
        }
        memcpy(buffer, out, (n + 1) * sizeof(WCHAR));
    }
    free(out);
    return (DWORD)n;
}

/* ---------------------------------------------------------------- misc */

void __cdecl _wsplitpath(const wchar_t *path, wchar_t *drive, wchar_t *dir, wchar_t *fname, wchar_t *ext)
{
    const wchar_t *p = path, *end, *last_slash = NULL, *dot = NULL;
    if (path[0] && path[1] == ':')
    {
        if (drive) { drive[0] = path[0]; drive[1] = ':'; drive[2] = 0; }
        p += 2;
    }
    else if (drive) drive[0] = 0;
    for (end = p; *end; end++)
    {
        if (*end == '\\' || *end == '/') last_slash = end;
        else if (*end == '.') dot = end;
    }
    if (last_slash)
    {
        if (dir) { memcpy(dir, p, (last_slash + 1 - p) * sizeof(wchar_t)); dir[last_slash + 1 - p] = 0; }
        p = last_slash + 1;
    }
    else if (dir) dir[0] = 0;
    if (dot && dot >= p)
    {
        if (fname) { memcpy(fname, p, (dot - p) * sizeof(wchar_t)); fname[dot - p] = 0; }
        if (ext) wcscpy(ext, dot);
    }
    else
    {
        if (fname) wcscpy(fname, p);
        if (ext) ext[0] = 0;
    }
}

FILE * __cdecl _wfopen(const wchar_t *name, const wchar_t *mode)
{
    return (FILE *)cp_file_open(name, mode, 0);
}

FILE * __cdecl _wpopen(const wchar_t *command, const wchar_t *mode)
{
    return (FILE *)cp_file_open(command, mode, 1);
}

wchar_t * __cdecl fgetws(wchar_t *buf, int n, FILE *f)
{
    return cp_file_getws(buf, n, f);
}

int __cdecl feof(FILE *f)
{
    return cp_file_eof(f);
}

int __cdecl fclose(FILE *f)
{
    return cp_file_close(f);
}

int __cdecl _pclose(FILE *f)
{
    return cp_file_close(f);
}

/* ---------------------------------------------------------------- stdio for the applets
 * find, findstr, xcopy, where, timeout, fc and reg read files and the standard streams through
 * the port's FILE, and print with printf/wprintf. Output goes to the standard handles: to a
 * console as text (WriteConsoleW), elsewhere in the console code page. Text mode turns "\n"
 * into "\r\n" as msvcrt does; _setmode(fd, _O_BINARY) turns that off. */

static int std_binary[3];

FILE * __cdecl __acrt_iob_func(unsigned index)
{
    return (FILE *)cp_file_std(index);
}

int __cdecl _fileno(FILE *f)
{
    return cp_file_fd(f);
}

int __cdecl _setmode(int fd, int mode)
{
    int old;
    if (fd < 0 || fd > 2) return _O_BINARY;
    old = std_binary[fd] ? _O_BINARY : _O_TEXT;
    std_binary[fd] = (mode & _O_BINARY) != 0;
    return old;
}

static HANDLE stream_handle(FILE *f, int *fd)
{
    *fd = cp_file_fd(f);
    if (*fd == 1) return GetStdHandle(STD_OUTPUT_HANDLE);
    if (*fd == 2) return GetStdHandle(STD_ERROR_HANDLE);
    return NULL;
}

/* Write wide characters, or (wide == 0) bytes kept in the low half of each character. */
static int stream_write(FILE *f, const wchar_t *s, size_t n, int wide)
{
    int fd;
    HANDLE h = stream_handle(f, &fd);
    DWORD mode, done;
    size_t i, k = 0;
    wchar_t *t;

    if (!h) return -1;
    t = malloc((2 * n + 1) * sizeof(wchar_t));
    for (i = 0; i < n; i++)
    {
        if (s[i] == '\n' && !std_binary[fd]) t[k++] = '\r';
        t[k++] = s[i];
    }
    if (wide && GetConsoleMode(h, &mode))
        WriteConsoleW(h, t, (DWORD)k, &done, NULL);
    else if (wide)
    {
        int len = WideCharToMultiByte(GetConsoleOutputCP(), 0, t, (int)k, NULL, 0, NULL, NULL);
        char *b = malloc(len + 1);
        WideCharToMultiByte(GetConsoleOutputCP(), 0, t, (int)k, b, len, NULL, NULL);
        WriteFile(h, b, len, &done, NULL);
        free(b);
    }
    else
    {
        char *b = malloc(k + 1);
        for (i = 0; i < k; i++) b[i] = (char)t[i];
        WriteFile(h, b, (DWORD)k, &done, NULL);
        free(b);
    }
    free(t);
    return (int)n;
}

/* Run the printf engine into a buffer of the right size. */
static wchar_t *format_alloc(const wchar_t *wfmt, const char *afmt, int wide, va_list valist, size_t *len)
{
    struct out o = { NULL, 0, 0 };
    wchar_t *buf;
    va_list ap;
    va_copy(ap, valist);
    engine(&o, wfmt, afmt, wide, &ap);
    va_end(ap);
    buf = malloc((o.len + 1) * sizeof(wchar_t));
    o.buf = buf;
    o.size = o.len + 1;
    o.len = 0;
    va_copy(ap, valist);
    engine(&o, wfmt, afmt, wide, &ap);
    va_end(ap);
    buf[o.len] = 0;
    *len = o.len;
    return buf;
}

int __cdecl __stdio_common_vfwprintf(unsigned __int64 options, FILE *file, const wchar_t *format,
                                     _locale_t locale, va_list valist)
{
    size_t len;
    wchar_t *buf = format_alloc(format, NULL, 1, valist, &len);
    int ret = stream_write(file, buf, len, 1);
    (void)options; (void)locale;
    free(buf);
    return ret < 0 ? -1 : (int)len;
}

int __cdecl __stdio_common_vfprintf(unsigned __int64 options, FILE *file, const char *format,
                                    _locale_t locale, va_list valist)
{
    size_t len;
    wchar_t *buf = format_alloc(NULL, format, 0, valist, &len);
    int ret = stream_write(file, buf, len, 0);
    (void)options; (void)locale;
    free(buf);
    return ret < 0 ? -1 : (int)len;
}

int __cdecl fputs(const char *s, FILE *f)
{
    size_t i, n = strlen(s);
    wchar_t *w = malloc((n + 1) * sizeof(wchar_t));
    int ret;
    for (i = 0; i < n; i++) w[i] = (unsigned char)s[i];
    ret = stream_write(f, w, n, 0);
    free(w);
    return ret < 0 ? EOF : 0;
}

int __cdecl putc(int c, FILE *f)
{
    wchar_t w = (unsigned char)c;
    return stream_write(f, &w, 1, 0) < 0 ? EOF : (c & 0xff);
}

char * __cdecl fgets(char *buf, int n, FILE *f)
{
    return cp_file_gets(buf, n, f);
}

size_t __cdecl fread(void *buf, size_t size, size_t count, FILE *f)
{
    return cp_file_read(buf, size, count, f);
}

int __cdecl _kbhit(void)
{
    return cp_kbhit();
}

int * __cdecl _errno(void)
{
    return cp_errno();
}

wchar_t * __cdecl wcstok(wchar_t *s, const wchar_t *delim, wchar_t **ctx)
{
    static wchar_t *last;
    wchar_t **p = ctx ? ctx : &last, *start;
    if (!s) s = *p;
    if (!s) return NULL;
    s += wcsspn(s, delim);
    if (!*s) { *p = s; return NULL; }
    start = s;
    s += wcscspn(s, delim);
    if (*s) *s++ = 0;
    *p = s;
    return start;
}

wchar_t * __cdecl _wgetenv(const wchar_t *name)
{
    /* Each variable's value stays valid, as msvcrt's environment copy does, until it changes. */
    static struct { wchar_t *name, *value; } cache[64];
    static unsigned int next;
    DWORD n = GetEnvironmentVariableW(name, NULL, 0);
    wchar_t *value;
    unsigned int i;
    if (!n) return NULL;
    value = malloc(n * sizeof(wchar_t));
    GetEnvironmentVariableW(name, value, n);
    for (i = 0; i < ARRAY_SIZE(cache); i++)
        if (cache[i].name && !_wcsicmp(cache[i].name, name))
        {
            if (!wcscmp(cache[i].value, value)) { free(value); return cache[i].value; }
            break;
        }
    if (i == ARRAY_SIZE(cache)) { i = next++ % ARRAY_SIZE(cache); free(cache[i].name); cache[i].name = _wcsdup(name); }
    /* The old value may still be in use: keep it (a few bytes per change). */
    cache[i].value = value;
    return value;
}

unsigned __int64 __cdecl _wcstoui64(const wchar_t *s, wchar_t **end, int base)
{
    int neg = 0, any = 0;
    unsigned __int64 v = parse_unsigned(s, end, base, &neg, &any);
    return neg ? 0 - v : v;
}

int __cdecl _memicmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a, *q = b;
    size_t i;
    for (i = 0; i < n; i++)
    {
        int x = p[i], y = q[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return x - y;
    }
    return 0;
}

LONG WINAPI CompareFileTime(const FILETIME *a, const FILETIME *b)
{
    ULONGLONG x = ((ULONGLONG)a->dwHighDateTime << 32) | a->dwLowDateTime;
    ULONGLONG y = ((ULONGLONG)b->dwHighDateTime << 32) | b->dwLowDateTime;
    return x < y ? -1 : x > y;
}

LPWSTR WINAPI StrStrIW(LPCWSTR haystack, LPCWSTR needle)
{
    size_t n;
    if (!haystack || !needle) return NULL;
    n = wcslen(needle);
    for (; *haystack; haystack++)
        if (!_wcsnicmp(haystack, needle, n)) return (LPWSTR)haystack;
    return NULL;
}

/* dir + "\" + file, or file alone when it is absolute; "." and ".." folded as Windows does. */
LPWSTR WINAPI PathCombineW(LPWSTR out, LPCWSTR dir, LPCWSTR file)
{
    wchar_t tmp[MAX_PATH * 2], *parts[MAX_PATH];
    size_t n = 0, i, root = 0;
    wchar_t *p, *ctx = NULL;
    if (!out || (!dir && !file)) return NULL;
    if (file && (file[0] == '\\' || (file[0] && file[1] == ':'))) wcscpy(tmp, file);
    else
    {
        wcscpy(tmp, dir ? dir : L"");
        if (file && *file)
        {
            if (*tmp && tmp[wcslen(tmp) - 1] != '\\') wcscat(tmp, L"\\");
            wcscat(tmp, file);
        }
    }
    out[0] = 0;
    if (tmp[0] && tmp[1] == ':') { out[0] = tmp[0]; out[1] = ':'; out[2] = 0; root = 2; }
    if (tmp[root] == '\\') wcscat(out, L"\\");
    for (p = wcstok(tmp + root, L"\\", &ctx); p; p = wcstok(NULL, L"\\", &ctx))
    {
        if (!wcscmp(p, L".")) continue;
        if (!wcscmp(p, L"..")) { if (n) n--; continue; }
        parts[n++] = p;
    }
    for (i = 0; i < n; i++)
    {
        if (i) wcscat(out, L"\\");
        wcscat(out, parts[i]);
    }
    if (!out[0]) wcscpy(out, L"\\");
    return out;
}

int WINAPI lstrcmpW(LPCWSTR a, LPCWSTR b)
{
    if (!a || !b) return a ? 1 : (b ? -1 : 0);
    return CompareStringW(LOCALE_USER_DEFAULT, 0, a, -1, b, -1) - CSTR_EQUAL;
}

int WINAPI lstrcmpiW(LPCWSTR a, LPCWSTR b)
{
    if (!a || !b) return a ? 1 : (b ? -1 : 0);
    return CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, a, -1, b, -1) - CSTR_EQUAL;
}

int WINAPI lstrlenW(LPCWSTR s)
{
    return s ? (int)wcslen(s) : 0;
}

LPWSTR WINAPI lstrcpyW(LPWSTR d, LPCWSTR s)
{
    return wcscpy(d, s);
}

LPWSTR WINAPI lstrcatW(LPWSTR d, LPCWSTR s)
{
    return wcscat(d, s);
}

LPWSTR WINAPI lstrcpynW(LPWSTR d, LPCWSTR s, INT n)
{
    INT i;
    if (n <= 0) return d;
    for (i = 0; i < n - 1 && s[i]; i++) d[i] = s[i];
    d[i] = 0;
    return d;
}
