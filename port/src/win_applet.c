/*
 * Windows build: cmd's START builtin runs "<system dir>\start.exe", which Windows does not
 * ship (its START is internal to cmd). When that file is missing, run this binary instead,
 * as its start applet (see applets.c).
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#undef CreateProcessW /* the forced include renames it for cmd's sources, not here */
#include <wchar.h>
#include <windows.h>

BOOL WINAPI cmdport_CreateProcessW(LPCWSTR app, LPWSTR cmdline, LPSECURITY_ATTRIBUTES psa,
                                   LPSECURITY_ATTRIBUTES tsa, BOOL inherit, DWORD flags, LPVOID env,
                                   LPCWSTR dir, LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi)
{
    const WCHAR *base = app, *p;
    WCHAR self[MAX_PATH];
    BOOL ret;

    if (!app) return CreateProcessW(app, cmdline, psa, tsa, inherit, flags, env, dir, si, pi);
    for (p = app; *p; p++) if (*p == '\\' || *p == '/') base = p + 1;
    if (_wcsicmp(base, L"start.exe") || GetFileAttributesW(app) != INVALID_FILE_ATTRIBUTES ||
        !GetModuleFileNameW(NULL, self, MAX_PATH))
        return CreateProcessW(app, cmdline, psa, tsa, inherit, flags, env, dir, si, pi);

    SetEnvironmentVariableW(L"WINECMD_APPLET", L"start");
    ret = CreateProcessW(self, cmdline, psa, tsa, inherit, flags, env, dir, si, pi);
    SetEnvironmentVariableW(L"WINECMD_APPLET", NULL);
    return ret;
}