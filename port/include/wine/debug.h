/*
 * Minimal replacement for Wine's <wine/debug.h> so programs/cmd builds without the Wine
 * runtime. Debug channels compile to nothing; set WINECMD_DEBUG=1 to print FIXME/ERR lines.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#ifndef __WINE_WINE_DEBUG_H
#define __WINE_WINE_DEBUG_H

#include "cmdport_cpu.h"
#include <windef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Native calling convention on purpose: implemented in port/src/debug.c without Wine headers. */
const char *wine_dbg_sprintf(const char *format, ...);
const char *wine_dbgstr_wn(const WCHAR *s, int n);
void cmdport_dbg_printf(const char *cls, const char *func, const char *format, ...);

static inline const char *wine_dbgstr_w(const WCHAR *s) { return wine_dbgstr_wn(s, -1); }
static inline const char *debugstr_w(const WCHAR *s) { return wine_dbgstr_wn(s, -1); }
static inline const char *debugstr_wn(const WCHAR *s, int n) { return wine_dbgstr_wn(s, n); }
static inline const char *wine_dbgstr_a(const char *s) { return s ? s : "(null)"; }
static inline const char *debugstr_a(const char *s) { return s ? s : "(null)"; }

#define WINE_DEFAULT_DEBUG_CHANNEL(ch) extern int cmdport_debug_channel_##ch
#define WINE_DECLARE_DEBUG_CHANNEL(ch) extern int cmdport_debug_channel_##ch

#define WINE_TRACE(...) do { } while (0)
#define WINE_WARN(...)  do { } while (0)
#define WINE_FIXME(...) cmdport_dbg_printf("fixme", __func__, __VA_ARGS__)
#define WINE_ERR(...)   cmdport_dbg_printf("err", __func__, __VA_ARGS__)

#define TRACE WINE_TRACE
#define WARN  WINE_WARN
#define FIXME WINE_FIXME
#define ERR   WINE_ERR

#define TRACE_ON(ch) 0
#define WARN_ON(ch)  0

#ifdef __cplusplus
}
#endif

#endif
