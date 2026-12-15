/*
 * LoadStringW for the strings of cmd.rc and start.rc, compiled into the binary instead of a PE resource.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include <windows.h>
#include "cmdport_strings.h"

const struct cmdport_string *cmdport_strings_active = cmdport_strings;

INT WINAPI cmdport_LoadStringW(HINSTANCE instance, UINT id, LPWSTR buffer, INT buflen)
{
    const struct cmdport_string *s;
    (void)instance;
    for (s = cmdport_strings_active; s->text; s++)
    {
        if (s->id == id)
        {
            INT len = 0;
            while (s->text[len]) len++;
            if (!buffer) return 0;
            if (buflen == 0)
            {
                *(const WCHAR **)buffer = s->text;
                return len;
            }
            if (len > buflen - 1) len = buflen - 1;
            for (INT i = 0; i < len; i++) buffer[i] = s->text[i];
            buffer[len] = 0;
            return len;
        }
    }
    if (buffer && buflen > 0) buffer[0] = 0;
    return 0;
}
