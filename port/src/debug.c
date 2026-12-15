/*
 * Debug-channel helpers behind port/include/wine/debug.h. They use the native calling
 * convention (no __cdecl in the header) and format %ls as 16-bit strings, the Windows way.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef unsigned short cp_wchar;

static char dbg_buf[8][512];
static int dbg_slot;

static char *next_slot(void)
{
    dbg_slot = (dbg_slot + 1) % 8;
    return dbg_buf[dbg_slot];
}

static size_t put_wide(char *out, size_t o, size_t cap, const cp_wchar *s)
{
    if (!s) s = (const cp_wchar *)u"(null)";
    for (; *s && o + 7 < cap; s++)
    {
        if (*s >= 0x20 && *s < 0x7f) out[o++] = (char)*s;
        else o += snprintf(out + o, cap - o, "\\x%04x", *s);
    }
    return o;
}

/* A small formatter: %s %ls %c %d %i %u %x %X %p %%, with l/ll/z/h length modifiers. */
static void dbg_vformat(char *out, size_t cap, const char *fmt, va_list ap)
{
    size_t o = 0;
    for (const char *p = fmt; *p && o + 1 < cap; p++)
    {
        if (*p != '%') { out[o++] = *p; continue; }
        p++;
        int l = 0, z = 0;
        while (*p == 'l' || *p == 'h' || *p == 'z' || (*p >= '0' && *p <= '9') || *p == '-' || *p == '.')
        {
            if (*p == 'l') l++;
            if (*p == 'z') z = 1;
            p++;
        }
        char tmp[64];
        switch (*p)
        {
        case 's':
            if (l) o = put_wide(out, o, cap, va_arg(ap, const cp_wchar *));
            else o += snprintf(out + o, cap - o, "%s", va_arg(ap, const char *));
            break;
        case 'c': out[o++] = (char)va_arg(ap, int); break;
        case 'd': case 'i':
            if (l >= 2) snprintf(tmp, sizeof(tmp), "%lld", va_arg(ap, long long));
            else if (z || l) snprintf(tmp, sizeof(tmp), "%ld", va_arg(ap, long));
            else snprintf(tmp, sizeof(tmp), "%d", va_arg(ap, int));
            o += snprintf(out + o, cap - o, "%s", tmp);
            break;
        case 'u': case 'x': case 'X':
        {
            unsigned long long v = (l >= 2) ? va_arg(ap, unsigned long long) : (z || l) ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int);
            snprintf(tmp, sizeof(tmp), *p == 'u' ? "%llu" : *p == 'x' ? "%llx" : "%llX", v);
            o += snprintf(out + o, cap - o, "%s", tmp);
            break;
        }
        case 'p': o += snprintf(out + o, cap - o, "%p", va_arg(ap, void *)); break;
        case '%': out[o++] = '%'; break;
        default: if (!*p) goto end; out[o++] = *p; break;
        }
        if (o >= cap) o = cap - 1;
    }
end:
    out[o < cap ? o : cap - 1] = 0;
}

const char *wine_dbg_sprintf(const char *format, ...)
{
    char *buf = next_slot();
    va_list ap;
    va_start(ap, format);
    dbg_vformat(buf, sizeof(dbg_buf[0]), format, ap);
    va_end(ap);
    return buf;
}

const char *wine_dbgstr_wn(const cp_wchar *s, int n)
{
    char *buf = next_slot();
    size_t o = 0;
    if (!s) return "(null)";
    buf[o++] = '"';
    for (int i = 0; (n < 0 ? s[i] != 0 : i < n) && o < sizeof(dbg_buf[0]) - 8; i++)
    {
        cp_wchar c = s[i];
        if (c >= 0x20 && c < 0x7f) buf[o++] = (char)c;
        else o += snprintf(buf + o, sizeof(dbg_buf[0]) - o, "\\x%04x", c);
    }
    buf[o++] = '"';
    buf[o] = 0;
    return buf;
}

void cmdport_dbg_printf(const char *cls, const char *func, const char *format, ...)
{
    static int enabled = -1;
    char buf[1024];
    va_list ap;
    if (enabled < 0)
    {
        const char *e = getenv("WINECMD_DEBUG");
        enabled = e && *e && *e != '0';
    }
    if (!enabled) return;
    va_start(ap, format);
    dbg_vformat(buf, sizeof(buf), format, ap);
    va_end(ap);
    fprintf(stderr, "%s:cmd:%s %s", cls, func, buf);
}
