/*
 * POSIX port layer: time and locale formatting (en-US, as Wine's default), and the parts of
 * the registry, security and NT APIs that have no POSIX counterpart.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include "posix_internal.h"

#include <sys/time.h>

/* ------------------------------------------------------------------ time */

#define TICKS_PER_SEC 10000000ULL
#define SECS_1601_TO_1970 11644473600ULL

static ULONGLONG ft64(const FILETIME *ft) { return ((ULONGLONG)ft->dwHighDateTime << 32) | ft->dwLowDateTime; }
static void set_ft(FILETIME *ft, ULONGLONG v) { ft->dwLowDateTime = (DWORD)v; ft->dwHighDateTime = (DWORD)(v >> 32); }

static void tm_to_systemtime(const struct tm *tm, WORD ms, SYSTEMTIME *st)
{
    st->wYear = (WORD)(tm->tm_year + 1900);
    st->wMonth = (WORD)(tm->tm_mon + 1);
    st->wDayOfWeek = (WORD)tm->tm_wday;
    st->wDay = (WORD)tm->tm_mday;
    st->wHour = (WORD)tm->tm_hour;
    st->wMinute = (WORD)tm->tm_min;
    st->wSecond = (WORD)tm->tm_sec;
    st->wMilliseconds = ms;
}

void WINAPI GetSystemTime(LPSYSTEMTIME st)
{
    struct timeval tv;
    struct tm tm;
    gettimeofday(&tv, NULL);
    time_t t = tv.tv_sec;
    gmtime_r(&t, &tm);
    tm_to_systemtime(&tm, (WORD)(tv.tv_usec / 1000), st);
}

void WINAPI GetLocalTime(LPSYSTEMTIME st)
{
    struct timeval tv;
    struct tm tm;
    gettimeofday(&tv, NULL);
    time_t t = tv.tv_sec;
    localtime_r(&t, &tm);
    tm_to_systemtime(&tm, (WORD)(tv.tv_usec / 1000), st);
}

static int days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int)doe - 719468;
}

BOOL WINAPI SystemTimeToFileTime(const SYSTEMTIME *st, LPFILETIME ft)
{
    if (st->wMonth < 1 || st->wMonth > 12 || st->wDay < 1 || st->wDay > 31) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    long long days = days_from_civil(st->wYear, st->wMonth, st->wDay);
    long long secs = days * 86400 + st->wHour * 3600 + st->wMinute * 60 + st->wSecond;
    set_ft(ft, (ULONGLONG)(secs + (long long)SECS_1601_TO_1970) * TICKS_PER_SEC + st->wMilliseconds * 10000ULL);
    return TRUE;
}

BOOL WINAPI FileTimeToSystemTime(const FILETIME *ft, LPSYSTEMTIME st)
{
    ULONGLONG v = ft64(ft);
    long long secs = (long long)(v / TICKS_PER_SEC) - (long long)SECS_1601_TO_1970;
    time_t t = (time_t)secs;
    struct tm tm;
    gmtime_r(&t, &tm);
    tm_to_systemtime(&tm, (WORD)((v % TICKS_PER_SEC) / 10000), st);
    return TRUE;
}

BOOL WINAPI FileTimeToLocalFileTime(const FILETIME *utc, LPFILETIME local)
{
    ULONGLONG v = ft64(utc);
    time_t t = (time_t)((long long)(v / TICKS_PER_SEC) - (long long)SECS_1601_TO_1970);
    struct tm tm;
    localtime_r(&t, &tm);
#if defined(__sun)
    long off = 0;
#else
    long off = tm.tm_gmtoff;
#endif
    set_ft(local, v + (long long)off * (long long)TICKS_PER_SEC);
    return TRUE;
}

/* ------------------------------------------------------------------ locale (en-US) */

static const char *day_names[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *month_names[] = { "January", "February", "March", "April", "May", "June", "July",
                                     "August", "September", "October", "November", "December" };

static int copy_out(const char *s, LPWSTR buf, int len)
{
    size_t n;
    WCHAR *w = cp_from_utf8(s, -1, &n);
    if (!len) { free(w); return (int)n + 1; }
    if ((int)n + 1 > len) { free(w); SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    memcpy(buf, w, (n + 1) * sizeof(WCHAR));
    free(w);
    return (int)n + 1;
}

INT WINAPI GetLocaleInfoW(LCID lcid, LCTYPE type, LPWSTR buf, INT len)
{
    const char *v = NULL;
    char tmp[64];
    (void)lcid;
    switch (type & ~(LOCALE_NOUSEROVERRIDE | LOCALE_RETURN_NUMBER | LOCALE_USE_CP_ACP))
    {
    case LOCALE_SSHORTDATE: v = "M/d/yyyy"; break;
    case LOCALE_SLONGDATE: v = "dddd, MMMM d, yyyy"; break;
    case LOCALE_STIMEFORMAT: v = "h:mm:ss tt"; break;
    case LOCALE_SSHORTTIME: v = "h:mm tt"; break;
    case LOCALE_SDATE: v = "/"; break;
    case LOCALE_STIME: v = ":"; break;
    case LOCALE_SDECIMAL: v = "."; break;
    case LOCALE_STHOUSAND: v = ","; break;
    case LOCALE_SGROUPING: v = "3;0"; break;
    case LOCALE_S1159: v = "AM"; break;
    case LOCALE_S2359: v = "PM"; break;
    case LOCALE_IDATE: v = "0"; break;
    case LOCALE_ILDATE: v = "0"; break;
    case LOCALE_ITIME: v = "0"; break;
    case LOCALE_ITLZERO: v = "0"; break;
    case LOCALE_IDAYLZERO: v = "0"; break;
    case LOCALE_IMONLZERO: v = "0"; break;
    case LOCALE_SNAME: v = "en-US"; break;
    case LOCALE_SISO639LANGNAME: v = "en"; break;
    case LOCALE_SISO3166CTRYNAME: v = "US"; break;
    default:
        if (type >= LOCALE_SDAYNAME1 && type <= LOCALE_SDAYNAME7) v = day_names[(type - LOCALE_SDAYNAME1 + 1) % 7];
        else if (type >= LOCALE_SABBREVDAYNAME1 && type <= LOCALE_SABBREVDAYNAME7)
        {
            snprintf(tmp, sizeof(tmp), "%.3s", day_names[(type - LOCALE_SABBREVDAYNAME1 + 1) % 7]);
            v = tmp;
        }
        else if (type >= LOCALE_SMONTHNAME1 && type <= LOCALE_SMONTHNAME12) v = month_names[type - LOCALE_SMONTHNAME1];
        else if (type >= LOCALE_SABBREVMONTHNAME1 && type <= LOCALE_SABBREVMONTHNAME12)
        {
            snprintf(tmp, sizeof(tmp), "%.3s", month_names[type - LOCALE_SABBREVMONTHNAME1]);
            v = tmp;
        }
    }
    if (!v) { SetLastError(ERROR_INVALID_FLAGS); return 0; }
    return copy_out(v, buf, len);
}

/* Expand a Windows date/time picture. */
static void picture(const WCHAR *fmt, const SYSTEMTIME *st, char *out, size_t cap)
{
    size_t o = 0;
#define ADD(s) do { const char *s_ = (s); while (*s_ && o + 1 < cap) out[o++] = *s_++; } while (0)
    while (*fmt)
    {
        WCHAR c = *fmt;
        int n = 1;
        char tmp[32];
        if (c == '\'')
        {
            fmt++;
            while (*fmt && *fmt != '\'') { if (o + 1 < cap) out[o++] = (char)*fmt; fmt++; }
            if (*fmt) fmt++;
            continue;
        }
        while (fmt[n] == c) n++;
        switch (c)
        {
        case 'd':
            if (n == 1) snprintf(tmp, sizeof(tmp), "%d", st->wDay);
            else if (n == 2) snprintf(tmp, sizeof(tmp), "%02d", st->wDay);
            else if (n == 3) snprintf(tmp, sizeof(tmp), "%.3s", day_names[st->wDayOfWeek % 7]);
            else snprintf(tmp, sizeof(tmp), "%s", day_names[st->wDayOfWeek % 7]);
            ADD(tmp);
            break;
        case 'M':
            if (n == 1) snprintf(tmp, sizeof(tmp), "%d", st->wMonth);
            else if (n == 2) snprintf(tmp, sizeof(tmp), "%02d", st->wMonth);
            else if (n == 3) snprintf(tmp, sizeof(tmp), "%.3s", month_names[(st->wMonth + 11) % 12]);
            else snprintf(tmp, sizeof(tmp), "%s", month_names[(st->wMonth + 11) % 12]);
            ADD(tmp);
            break;
        case 'y':
            if (n <= 2) snprintf(tmp, sizeof(tmp), n == 1 ? "%d" : "%02d", st->wYear % 100);
            else snprintf(tmp, sizeof(tmp), "%04d", st->wYear);
            ADD(tmp);
            break;
        case 'g':
            ADD("A.D.");
            break;
        case 'h':
            snprintf(tmp, sizeof(tmp), n == 1 ? "%d" : "%02d", st->wHour % 12 ? st->wHour % 12 : 12);
            ADD(tmp);
            break;
        case 'H':
            snprintf(tmp, sizeof(tmp), n == 1 ? "%d" : "%02d", st->wHour);
            ADD(tmp);
            break;
        case 'm':
            snprintf(tmp, sizeof(tmp), n == 1 ? "%d" : "%02d", st->wMinute);
            ADD(tmp);
            break;
        case 's':
            snprintf(tmp, sizeof(tmp), n == 1 ? "%d" : "%02d", st->wSecond);
            ADD(tmp);
            break;
        case 't':
            if (n == 1) ADD(st->wHour < 12 ? "A" : "P");
            else ADD(st->wHour < 12 ? "AM" : "PM");
            break;
        default:
            for (int i = 0; i < n; i++) if (o + 1 < cap) out[o++] = (char)c;
        }
        fmt += n;
    }
    out[o] = 0;
#undef ADD
}

INT WINAPI GetDateFormatW(LCID lcid, DWORD flags, const SYSTEMTIME *st, LPCWSTR fmt, LPWSTR buf, INT len)
{
    SYSTEMTIME now;
    char out[256];
    (void)lcid;
    if (!st) { GetLocalTime(&now); st = &now; }
    if (!fmt) fmt = (flags & DATE_LONGDATE) ? W("dddd, MMMM d, yyyy") : W("M/d/yyyy");
    picture(fmt, st, out, sizeof(out));
    return copy_out(out, buf, len);
}

INT WINAPI GetTimeFormatW(LCID lcid, DWORD flags, const SYSTEMTIME *st, LPCWSTR fmt, LPWSTR buf, INT len)
{
    SYSTEMTIME now;
    char out[256];
    WCHAR tmp[64];
    (void)lcid;
    if (!st) { GetLocalTime(&now); st = &now; }
    if (!fmt) fmt = W("h:mm:ss tt");
    if (flags & (TIME_NOSECONDS | TIME_NOMINUTESORSECONDS | TIME_NOTIMEMARKER | TIME_FORCE24HOURFORMAT))
    {
        /* Drop the parts the flags exclude, with the separator before them. */
        size_t o = 0;
        for (const WCHAR *p = fmt; *p && o < ARRAY_SIZE(tmp) - 1; p++)
        {
            if ((flags & (TIME_NOSECONDS | TIME_NOMINUTESORSECONDS)) && *p == 's') { while (o && (tmp[o - 1] == ':' || tmp[o - 1] == '.')) o--; continue; }
            if ((flags & TIME_NOMINUTESORSECONDS) && *p == 'm') { while (o && tmp[o - 1] == ':') o--; continue; }
            if ((flags & TIME_NOTIMEMARKER) && *p == 't') { while (o && tmp[o - 1] == ' ') o--; continue; }
            WCHAR c = *p;
            if ((flags & TIME_FORCE24HOURFORMAT) && c == 'h') c = 'H';
            tmp[o++] = c;
        }
        tmp[o] = 0;
        fmt = tmp;
    }
    picture(fmt, st, out, sizeof(out));
    return copy_out(out, buf, len);
}

/* ------------------------------------------------------------------ registry: empty */

LSTATUS WINAPI RegOpenKeyExW(HKEY key, LPCWSTR sub, DWORD opts, REGSAM sam, PHKEY out)
{
    (void)opts; (void)sam;
    /* An empty registry: the predefined roots open (and enumerate nothing), subkeys do not exist. */
    if ((!sub || !sub[0]) && ((ULONG_PTR)key & 0x80000000u))
    {
        *out = key;
        return ERROR_SUCCESS;
    }
    *out = NULL;
    return ERROR_FILE_NOT_FOUND;
}

LSTATUS WINAPI RegCreateKeyExW(HKEY key, LPCWSTR sub, DWORD reserved, LPWSTR cls, DWORD opts, REGSAM sam,
                               LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp)
{
    (void)key; (void)sub; (void)reserved; (void)cls; (void)opts; (void)sam; (void)sa; (void)disp;
    *out = NULL;
    return ERROR_ACCESS_DENIED;
}

LSTATUS WINAPI RegCloseKey(HKEY key) { (void)key; return ERROR_SUCCESS; }

LSTATUS WINAPI RegQueryValueExW(HKEY key, LPCWSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD size)
{
    (void)key; (void)name; (void)reserved; (void)type; (void)data; (void)size;
    return ERROR_FILE_NOT_FOUND;
}

LSTATUS WINAPI RegSetValueExW(HKEY key, LPCWSTR name, DWORD reserved, DWORD type, const BYTE *data, DWORD size)
{
    (void)key; (void)name; (void)reserved; (void)type; (void)data; (void)size;
    return ERROR_ACCESS_DENIED;
}

LSTATUS WINAPI RegDeleteValueW(HKEY key, LPCWSTR name) { (void)key; (void)name; return ERROR_FILE_NOT_FOUND; }
LSTATUS WINAPI RegDeleteKeyW(HKEY key, LPCWSTR name) { (void)key; (void)name; return ERROR_FILE_NOT_FOUND; }

LSTATUS WINAPI RegEnumKeyExW(HKEY key, DWORD index, LPWSTR name, LPDWORD name_len, LPDWORD reserved,
                             LPWSTR cls, LPDWORD cls_len, PFILETIME ft)
{
    (void)key; (void)index; (void)name; (void)name_len; (void)reserved; (void)cls; (void)cls_len; (void)ft;
    return ERROR_NO_MORE_ITEMS;
}

LSTATUS WINAPI RegEnumValueW(HKEY key, DWORD index, LPWSTR name, LPDWORD name_len, LPDWORD reserved,
                             LPDWORD type, LPBYTE data, LPDWORD data_len)
{
    (void)key; (void)index; (void)name; (void)name_len; (void)reserved; (void)type; (void)data; (void)data_len;
    return ERROR_NO_MORE_ITEMS;
}

/* The registry here holds empty root keys only (see RegOpenKeyExW). */
LSTATUS WINAPI RegQueryInfoKeyW(HKEY key, LPWSTR cls, LPDWORD cls_len, LPDWORD reserved, LPDWORD subkeys,
                                LPDWORD max_subkey, LPDWORD max_class, LPDWORD values, LPDWORD max_value_name,
                                LPDWORD max_value, LPDWORD security, PFILETIME last_write)
{
    (void)key; (void)reserved;
    if (cls && cls_len && *cls_len) cls[0] = 0;
    if (cls_len) *cls_len = 0;
    if (subkeys) *subkeys = 0;
    if (max_subkey) *max_subkey = 0;
    if (max_class) *max_class = 0;
    if (values) *values = 0;
    if (max_value_name) *max_value_name = 0;
    if (max_value) *max_value = 0;
    if (security) *security = 0;
    if (last_write) last_write->dwLowDateTime = last_write->dwHighDateTime = 0;
    return ERROR_SUCCESS;
}

LSTATUS WINAPI RegDeleteTreeW(HKEY key, LPCWSTR sub) { (void)key; (void)sub; return ERROR_FILE_NOT_FOUND; }

void WINAPI Sleep(DWORD ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) && errno == EINTR) {}
}

/* ------------------------------------------------------------------ security and NT: unsupported */

BOOL WINAPI GetFileSecurityW(LPCWSTR name, SECURITY_INFORMATION info, PSECURITY_DESCRIPTOR sd, DWORD len, LPDWORD needed)
{
    (void)name; (void)info; (void)sd; (void)len;
    if (needed) *needed = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI GetSecurityDescriptorOwner(PSECURITY_DESCRIPTOR sd, PSID *owner, LPBOOL defaulted)
{
    (void)sd; (void)owner; (void)defaulted;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI LookupAccountSidW(LPCWSTR system, PSID sid, LPWSTR name, LPDWORD name_len, LPWSTR domain,
                              LPDWORD domain_len, PSID_NAME_USE use)
{
    (void)system; (void)sid; (void)name; (void)name_len; (void)domain; (void)domain_len; (void)use;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

NTSTATUS WINAPI RtlDosPathNameToNtPathName_U_WithStatus(PCWSTR dos, PUNICODE_STRING nt, PWSTR *part, CURDIR *rel)
{
    (void)dos; (void)nt; (void)part; (void)rel;
    return ((NTSTATUS)0xC00000BBL);
}

void WINAPI RtlFreeUnicodeString(PUNICODE_STRING s) { (void)s; }

NTSTATUS WINAPI NtCreateFile(PHANDLE h, ACCESS_MASK access, POBJECT_ATTRIBUTES attr, PIO_STATUS_BLOCK io,
                             PLARGE_INTEGER alloc, ULONG attributes, ULONG share, ULONG disp, ULONG options,
                             PVOID ea, ULONG ea_len)
{
    (void)h; (void)access; (void)attr; (void)io; (void)alloc; (void)attributes; (void)share; (void)disp;
    (void)options; (void)ea; (void)ea_len;
    return ((NTSTATUS)0xC00000BBL);
}

BOOL WINAPI DeviceIoControl(HANDLE h, DWORD code, LPVOID in, DWORD in_len, LPVOID out, DWORD out_len,
                            LPDWORD ret, LPOVERLAPPED ov)
{
    (void)h; (void)code; (void)in; (void)in_len; (void)out; (void)out_len; (void)ov;
    if (ret) *ret = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}
