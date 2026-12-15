/*
 * Forced include (-include cmdport.h) for every Wine programs/cmd translation unit.
 *
 * It redirects the few functions the port provides itself, so the upstream sources build
 * unchanged. On non-Windows hosts it also renames the wide-character C runtime functions: the
 * sources use 16-bit wchar_t (Windows ABI) while the host libc uses 32-bit wchar_t, so they
 * must never bind to the host's wcslen & co.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#ifndef CMDPORT_H
#define CMDPORT_H

#include "cmdport_cpu.h"

#define LoadStringW cmdport_LoadStringW

#ifdef _WIN32
/* START runs start.exe: served by this binary (win_applet.c). */
#define CreateProcessW cmdport_CreateProcessW
#else
#include "cmdport_posix.h"
#endif

#endif
