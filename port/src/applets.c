/*
 * One binary, several Wine programs: cmd.exe plus the helpers cmd scripts expect beside it,
 * each built unchanged from Wine's programs/<name> with its wmain renamed <name>_wmain:
 *   start   cmd's START builtin runs "<system dir>\start.exe"
 *   attrib, find, findstr, xcopy, where, timeout, fc, reg
 *           external programs on Windows, which scripts expect to find on the PATH
 *
 * An applet runs when the binary is invoked under its name ("attrib", "start.exe": a link or
 * copy), or when the port's CreateProcessW starts this binary for "<system dir>\<name>.exe"
 * (environment WINECMD_APPLET=<name>). Otherwise it is cmd.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include <wchar.h>
#include <windows.h>
#include "cmdport_strings.h"

int __cdecl cmd_wmain(int argc, WCHAR *argv[]);
int __cdecl start_wmain(int argc, WCHAR *argv[]);
int __cdecl attrib_wmain(int argc, WCHAR *argv[]);
int __cdecl find_wmain(int argc, WCHAR *argv[]);
int __cdecl findstr_wmain(int argc, WCHAR *argv[]);
int __cdecl xcopy_wmain(int argc, WCHAR *argv[]);
int __cdecl where_wmain(int argc, WCHAR *argv[]);
int __cdecl timeout_wmain(int argc, WCHAR *argv[]);
int __cdecl fc_wmain(int argc, WCHAR *argv[]);
int __cdecl reg_wmain(int argc, WCHAR *argv[]);

static const struct
{
    const WCHAR *name;
    int (__cdecl *wmain)(int, WCHAR **);
    const struct cmdport_string *strings;
} applets[] =
{
    { L"start",  start_wmain,  cmdport_start_strings },
    { L"attrib",  attrib_wmain,  cmdport_attrib_strings },
    { L"find",    find_wmain,    cmdport_find_strings },
    { L"findstr", findstr_wmain, cmdport_findstr_strings },
    { L"xcopy",   xcopy_wmain,   cmdport_xcopy_strings },
    { L"where",   where_wmain,   NULL }, /* no .rc: its texts are in the code */
    { L"timeout", timeout_wmain, cmdport_timeout_strings },
    { L"fc",      fc_wmain,      NULL },
    { L"reg",     reg_wmain,     cmdport_reg_strings },
};

static BOOL invoked_as(const WCHAR *argv0, const WCHAR *name)
{
    const WCHAR *base = argv0, *p;
    size_t n = lstrlenW(name);
    for (p = argv0; *p; p++) if (*p == '\\' || *p == '/') base = p + 1;
    if (_wcsnicmp(base, name, n)) return FALSE;
    return !base[n] || !lstrcmpiW(base + n, L".exe");
}

int __cdecl wmain(int argc, WCHAR *argv[])
{
    WCHAR want[16];
    DWORD n = GetEnvironmentVariableW(L"WINECMD_APPLET", want, ARRAY_SIZE(want));
    unsigned int i;

    if (n) SetEnvironmentVariableW(L"WINECMD_APPLET", NULL);
    if (n >= ARRAY_SIZE(want)) n = 0;
    for (i = 0; i < ARRAY_SIZE(applets); i++)
    {
        if ((n && !lstrcmpiW(want, applets[i].name)) || (argc > 0 && invoked_as(argv[0], applets[i].name)))
        {
            if (applets[i].strings) cmdport_strings_active = applets[i].strings;
            return applets[i].wmain(argc, argv);
        }
    }
    return cmd_wmain(argc, argv);
}