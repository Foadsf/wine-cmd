/*
 * POSIX port layer: the Windows path model on top of a POSIX file system.
 *
 * Drive letters are mapped to host directories, C: to / by default, like Wine maps Z:.
 * WINECMD_DRIVES adds or overrides mappings, e.g. "D=/mnt/data;Z=/". Paths are matched
 * case-insensitively, as on Windows, when the exact name does not exist.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include "posix_internal.h"

#include <dirent.h>
#include <sys/statvfs.h>

static char *drive_root[26];
static WCHAR *cur_dir; /* full Windows path, no trailing backslash except at a drive root */

static char *xstrdup(const char *s)
{
    char *d = malloc(strlen(s) + 1);
    strcpy(d, s);
    return d;
}

static void set_drive(int letter, const char *root)
{
    size_t n = strlen(root);
    char *r;
    while (n > 1 && root[n - 1] == '/') n--;
    r = malloc(n + 1);
    memcpy(r, root, n);
    r[n] = 0;
    free(drive_root[letter]);
    drive_root[letter] = r;
}

void cp_path_init(void)
{
    const char *spec = getenv("WINECMD_DRIVES");
    char cwd[PATH_MAX];

    set_drive('C' - 'A', "/");
    if (spec)
    {
        char *copy = xstrdup(spec), *save = NULL;
        for (char *item = strtok_r(copy, ";", &save); item; item = strtok_r(NULL, ";", &save))
        {
            char *eq = strchr(item, '=');
            if (!eq || eq - item < 1) continue;
            int c = item[0] & ~0x20;
            if (c < 'A' || c > 'Z') continue;
            if (!eq[1]) { free(drive_root[c - 'A']); drive_root[c - 'A'] = NULL; }
            else set_drive(c - 'A', eq + 1);
        }
        free(copy);
    }
    if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "/");
    cur_dir = cp_dos_path(cwd);
    if (!cur_dir) cur_dir = cp_wdup(W("C:\\"));
}

static int is_sep(WCHAR c) { return c == '\\' || c == '/'; }

/* Longest drive root that is a path prefix of the POSIX path. */
WCHAR *cp_dos_path(const char *path)
{
    int best = -1;
    size_t best_len = 0;
    for (int i = 0; i < 26; i++)
    {
        const char *r = drive_root[i];
        size_t n;
        if (!r) continue;
        n = strcmp(r, "/") ? strlen(r) : 0;
        if (strncmp(path, r, n) || (path[n] && path[n] != '/')) continue;
        if (best < 0 || n > best_len) { best = i; best_len = n; }
    }
    if (best < 0) return NULL;
    const char *rest = path + best_len;
    size_t wl;
    WCHAR *wrest = cp_from_utf8(rest, -1, &wl);
    WCHAR *out = malloc((wl + 4) * sizeof(WCHAR));
    out[0] = 'A' + best;
    out[1] = ':';
    size_t o = 2;
    for (size_t i = 0; i < wl; i++)
    {
        WCHAR c = wrest[i] == '/' ? '\\' : wrest[i];
        if (c == '\\' && o > 2 && out[o - 1] == '\\') continue;
        out[o++] = c;
    }
    if (o == 2) out[o++] = '\\';
    out[o] = 0;
    free(wrest);
    return out;
}

static const char *device_names[] = { "NUL", "CON", "CONIN$", "CONOUT$", "PRN", "AUX", "COM1", "LPT1" };

/* "nul", "C:\dir\NUL", "nul.txt" and "NUL:" all name the device on Windows. */
const char *cp_device(const WCHAR *path)
{
    const WCHAR *base = path;
    for (const WCHAR *p = path; *p; p++) if (is_sep(*p) || (*p == ':' && p - path == 1)) base = p + 1;
    size_t n = 0;
    while (base[n] && base[n] != '.' && base[n] != ':') n++;
    while (n && base[n - 1] == ' ') n--;
    for (size_t i = 0; i < ARRAY_SIZE(device_names); i++)
    {
        const char *d = device_names[i];
        size_t k;
        if (strlen(d) != n) continue;
        for (k = 0; k < n; k++) if (cp_upper(base[k]) != (WCHAR)d[k]) break;
        if (k == n) return d;
    }
    return NULL;
}

/* GetFullPathNameW semantics: absolute, '\' separators, "." and ".." resolved, trailing
 * dots and spaces of components removed. */
WCHAR *cp_full_path(const WCHAR *path)
{
    size_t plen = cp_wlen(path), cap;
    WCHAR *in, *out;
    size_t o;
    int trailing;

    if (plen >= 4 && is_sep(path[0]) && is_sep(path[1]) && (path[2] == '?' || path[2] == '.') && is_sep(path[3]))
    {
        path += 4;
        plen -= 4;
    }
    if (is_sep(path[0]) && is_sep(path[1]))
        return cp_wdup(path); /* UNC: left alone */

    /* Build "D:\rest" in `in`. */
    cap = plen + cp_wlen(cur_dir) + 8;
    in = malloc(cap * sizeof(WCHAR));
    if (plen >= 2 && path[1] == ':' && cp_isalpha_drive(path[0]))
    {
        WCHAR d = cp_upper(path[0]);
        if (is_sep(path[2]))
        {
            in[0] = path[0]; in[1] = ':'; /* GetFullPathName keeps the drive letter's case */
            memcpy(in + 2, path + 2, (plen - 1) * sizeof(WCHAR));
        }
        else
        {
            /* Drive-relative: the drive's current directory from the hidden "=D:" variable. */
            WCHAR var[4] = { '=', d, ':', 0 }, dir[MAX_PATH];
            const WCHAR *base;
            if (d == cur_dir[0]) base = cur_dir;
            else if (GetEnvironmentVariableW(var, dir, MAX_PATH) && dir[0]) base = dir;
            else { dir[0] = d; dir[1] = ':'; dir[2] = '\\'; dir[3] = 0; base = dir; }
            size_t bl = cp_wlen(base);
            free(in);
            cap = plen + bl + 8;
            in = malloc(cap * sizeof(WCHAR));
            memcpy(in, base, bl * sizeof(WCHAR));
            in[bl] = '\\';
            memcpy(in + bl + 1, path + 2, (plen - 1) * sizeof(WCHAR));
        }
    }
    else if (is_sep(path[0]))
    {
        in[0] = cur_dir[0]; in[1] = ':';
        memcpy(in + 2, path, (plen + 1) * sizeof(WCHAR));
    }
    else
    {
        size_t bl = cp_wlen(cur_dir);
        memcpy(in, cur_dir, bl * sizeof(WCHAR));
        in[bl] = '\\';
        memcpy(in + bl + 1, path, (plen + 1) * sizeof(WCHAR));
    }

    /* Normalise components. */
    size_t il = cp_wlen(in);
    trailing = il > 2 && is_sep(in[il - 1]);
    out = malloc((il + 4) * sizeof(WCHAR));
    out[0] = in[0]; out[1] = ':'; out[2] = '\\';
    o = 3;
    size_t i = 2;
    while (i < il)
    {
        while (i < il && is_sep(in[i])) i++;
        size_t start = i;
        while (i < il && !is_sep(in[i])) i++;
        size_t len = i - start;
        if (!len) continue;
        if (len == 1 && in[start] == '.') continue;
        if (len == 2 && in[start] == '.' && in[start + 1] == '.')
        {
            if (o > 3)
            {
                o--; /* drop the separator after the previous component */
                while (o > 3 && out[o - 1] != '\\') o--;
            }
            continue;
        }
        /* Windows drops trailing dots and spaces from a component. */
        size_t keep = len;
        while (keep && (in[start + keep - 1] == '.' || in[start + keep - 1] == ' ')) keep--;
        if (!keep) continue;
        memcpy(out + o, in + start, keep * sizeof(WCHAR));
        o += keep;
        out[o++] = '\\';
    }
    if (o > 3 && !trailing) o--;
    out[o] = 0;
    free(in);
    return out;
}

int cp_isalpha_drive(WCHAR c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* Case-insensitive lookup of one component in dir. */
static char *match_component(const char *dir, const char *name)
{
    DIR *d = opendir(*dir ? dir : "/");
    struct dirent *de;
    char *found = NULL;
    if (!d) return NULL;
    WCHAR *wname = cp_from_utf8(name, -1, NULL);
    while ((de = readdir(d)))
    {
        WCHAR *wde = cp_from_utf8(de->d_name, -1, NULL);
        int eq = !cp_wicmp(wde, wname);
        free(wde);
        if (eq) { found = xstrdup(de->d_name); break; }
    }
    closedir(d);
    free(wname);
    return found;
}

char *cp_unix_path(const WCHAR *path)
{
    WCHAR *full;
    int letter;
    const char *root;

    /* Wine's escape for a host path: \\?\unix/home/user/file (used by start /unix). */
    if (path[0] == '\\' && path[1] == '\\' && path[2] == '?' && path[3] == '\\' &&
        path[4] == 'u' && path[5] == 'n' && path[6] == 'i' && path[7] == 'x' && path[8] == '/')
        return cp_to_utf8(path + 8, -1);
    full = cp_full_path(path);

    if (!(full[0] && full[1] == ':'))
    {
        free(full);
        SetLastError(ERROR_BAD_PATHNAME);
        return NULL;
    }
    letter = cp_upper(full[0]) - 'A';
    root = (letter >= 0 && letter < 26) ? drive_root[letter] : NULL;
    if (!root)
    {
        free(full);
        SetLastError(ERROR_PATH_NOT_FOUND);
        return NULL;
    }
    char *rest = cp_to_utf8(full + 2, -1);
    free(full);
    size_t rl = strlen(rest), base = strcmp(root, "/") ? strlen(root) : 0;
    char *out = malloc(base + rl * 2 + 4);
    memcpy(out, root, base);
    size_t o = base;
    int exists = 1;
    char *p = rest;
    while (*p)
    {
        while (*p == '\\') p++;
        if (!*p) break;
        char *e = p;
        while (*e && *e != '\\') e++;
        char save = *e;
        *e = 0;
        out[o] = '/';
        out[o + 1] = 0;
        size_t dirlen = o;
        strcpy(out + o + 1, p);
        o += 1 + strlen(p);
        if (exists)
        {
            struct stat st;
            if (lstat(out, &st))
            {
                char dirbuf[PATH_MAX];
                memcpy(dirbuf, out, dirlen);
                dirbuf[dirlen] = 0;
                char *real = match_component(dirlen ? dirbuf : "/", p);
                if (real)
                {
                    strcpy(out + dirlen + 1, real);
                    o = dirlen + 1 + strlen(real);
                    free(real);
                }
                else exists = 0;
            }
        }
        *e = save;
        p = e;
    }
    if (o == 0) out[o++] = '/';
    out[o] = 0;
    free(rest);
    return out;
}

/* ------------------------------------------------------------------ Win32 path API */

DWORD WINAPI GetFullPathNameW(LPCWSTR name, DWORD size, LPWSTR buf, LPWSTR *filepart)
{
    WCHAR *full;
    DWORD len;
    if (!name || !name[0]) { SetLastError(ERROR_INVALID_NAME); return 0; }
    const char *dev = cp_device(name);
    const WCHAR *base = name;
    for (const WCHAR *p = name; *p; p++) if (is_sep(*p) || (*p == ':' && p - name == 1)) base = p + 1;
    if (dev && !wcschr_simple(base, '.'))
    {
        /* A device name in any directory is the device: "nul" -> "\\.\nul" (COPY relies on it). */
        size_t n = 0;
        while (base[n] && base[n] != ':' && base[n] != ' ') n++;
        full = malloc((n + 5) * sizeof(WCHAR));
        full[0] = full[1] = full[3] = '\\'; full[2] = '.';
        memcpy(full + 4, base, n * sizeof(WCHAR));
        full[n + 4] = 0;
    }
    else full = cp_full_path(name);
    len = (DWORD)cp_wlen(full);
    if (len + 1 > size)
    {
        free(full);
        return len + 1;
    }
    memcpy(buf, full, (len + 1) * sizeof(WCHAR));
    free(full);
    if (filepart)
    {
        WCHAR *last = NULL;
        for (WCHAR *p = buf; *p; p++) if (*p == '\\') last = p;
        *filepart = (last && last[1]) ? last + 1 : NULL;
    }
    return len;
}

DWORD WINAPI GetCurrentDirectoryW(DWORD size, LPWSTR buf)
{
    DWORD len = (DWORD)cp_wlen(cur_dir);
    if (len + 1 > size) return len + 1;
    memcpy(buf, cur_dir, (len + 1) * sizeof(WCHAR));
    return len;
}

BOOL WINAPI SetCurrentDirectoryW(LPCWSTR dir)
{
    WCHAR *full = cp_full_path(dir);
    char *u = cp_unix_path(full);
    struct stat st;
    if (!u) { free(full); return FALSE; }
    if (stat(u, &st))
    {
        cp_set_errno_error(errno);
        if (GetLastError() == ERROR_FILE_NOT_FOUND) SetLastError(ERROR_PATH_NOT_FOUND);
        free(u); free(full);
        return FALSE;
    }
    if (!S_ISDIR(st.st_mode))
    {
        SetLastError(ERROR_DIRECTORY);
        free(u); free(full);
        return FALSE;
    }
    if (chdir(u)) { /* keep going: our notion of the directory is authoritative */ }
    free(u);
    size_t l = cp_wlen(full);
    if (l > 3 && full[l - 1] == '\\') full[l - 1] = 0;
    free(cur_dir);
    cur_dir = full;
    return TRUE;
}

DWORD WINAPI GetShortPathNameW(LPCWSTR longpath, LPWSTR shortpath, DWORD size)
{
    char *u = cp_unix_path(longpath);
    struct stat st;
    DWORD len;
    if (!u) return 0;
    if (stat(u, &st)) { cp_set_errno_error(errno); free(u); return 0; }
    free(u);
    len = (DWORD)cp_wlen(longpath);
    if (len + 1 > size) return len + 1;
    if (shortpath != longpath) memmove(shortpath, longpath, (len + 1) * sizeof(WCHAR));
    return len;
}

DWORD WINAPI SearchPathW(LPCWSTR path, LPCWSTR file, LPCWSTR ext, DWORD size, LPWSTR buf, LPWSTR *filepart)
{
    WCHAR pathbuf[32767];
    const WCHAR *list = path;
    if (!list)
    {
        if (!GetEnvironmentVariableW(W("PATH"), pathbuf, ARRAY_SIZE(pathbuf))) pathbuf[0] = 0;
        list = pathbuf;
    }
    size_t fl = cp_wlen(file), el = (ext && !wcschr_simple(file, '.')) ? cp_wlen(ext) : 0;
    const WCHAR *p = list;
    for (;;)
    {
        const WCHAR *e = p;
        while (*e && *e != ';') e++;
        if (e > p)
        {
            size_t dl = e - p;
            WCHAR *cand = malloc((dl + fl + el + 3) * sizeof(WCHAR));
            memcpy(cand, p, dl * sizeof(WCHAR));
            size_t o = dl;
            if (cand[o - 1] != '\\') cand[o++] = '\\';
            memcpy(cand + o, file, fl * sizeof(WCHAR));
            o += fl;
            if (el) { memcpy(cand + o, ext, el * sizeof(WCHAR)); o += el; }
            cand[o] = 0;
            char *u = cp_unix_path(cand);
            struct stat st;
            int ok = u && !stat(u, &st);
            free(u);
            if (ok)
            {
                DWORD r = GetFullPathNameW(cand, size, buf, filepart);
                free(cand);
                return r;
            }
            free(cand);
        }
        if (!*e) break;
        p = e + 1;
    }
    SetLastError(ERROR_FILE_NOT_FOUND);
    return 0;
}

int wcschr_simple(const WCHAR *s, WCHAR c)
{
    for (; *s; s++) if (*s == c) return 1;
    return 0;
}

HRESULT WINAPI PathAllocCombine(PCWSTR dir, PCWSTR file, ULONG flags, PWSTR *out)
{
    size_t dl = dir ? cp_wlen(dir) : 0, fl = file ? cp_wlen(file) : 0;
    WCHAR *r;
    (void)flags;
    if (file && (is_sep(file[0]) || (fl > 1 && file[1] == ':'))) dl = 0;
    r = LocalAlloc(LMEM_FIXED, (dl + fl + 2) * sizeof(WCHAR));
    if (!r) return E_OUTOFMEMORY;
    memcpy(r, dir, dl * sizeof(WCHAR));
    size_t o = dl;
    if (o && !is_sep(r[o - 1]) && fl) r[o++] = '\\';
    memcpy(r + o, file, fl * sizeof(WCHAR));
    r[o + fl] = 0;
    *out = r;
    return S_OK;
}

LPWSTR WINAPI PathFindFileNameW(LPCWSTR path)
{
    const WCHAR *r = path;
    for (const WCHAR *p = path; *p; p++)
        if ((is_sep(*p) || *p == ':') && p[1] && !is_sep(p[1])) r = p + 1;
    return (LPWSTR)r;
}

WCHAR *cp_unix_pathlist_to_dos(const char *list)
{
    size_t cap = strlen(list) * 2 + 16, o = 0;
    WCHAR *out = malloc(cap * sizeof(WCHAR));
    char *copy = xstrdup(list), *save = NULL;
    for (char *item = strtok_r(copy, ":", &save); item; item = strtok_r(NULL, ":", &save))
    {
        WCHAR *d = item[0] == '/' ? cp_dos_path(item) : cp_from_utf8(item, -1, NULL);
        if (!d) continue;
        size_t dl = cp_wlen(d);
        if (o + dl + 2 >= cap) { cap = (o + dl) * 2 + 16; out = realloc(out, cap * sizeof(WCHAR)); }
        if (o) out[o++] = ';';
        memcpy(out + o, d, dl * sizeof(WCHAR));
        o += dl;
        free(d);
    }
    out[o] = 0;
    free(copy);
    return out;
}

char *cp_dos_pathlist_to_unix(const WCHAR *list)
{
    size_t cap = cp_wlen(list) * 3 + 16, o = 0;
    char *out = malloc(cap);
    const WCHAR *p = list;
    out[0] = 0;
    for (;;)
    {
        const WCHAR *e = p;
        while (*e && *e != ';') e++;
        if (e > p)
        {
            size_t n = e - p;
            WCHAR *item = malloc((n + 1) * sizeof(WCHAR));
            memcpy(item, p, n * sizeof(WCHAR));
            item[n] = 0;
            if (item[0] == '"') { memmove(item, item + 1, n * sizeof(WCHAR)); n--; if (n && item[n - 1] == '"') item[--n] = 0; }
            char *u = (n >= 2 && item[1] == ':') || is_sep(item[0]) ? cp_unix_path(item) : cp_to_utf8(item, -1);
            if (u)
            {
                size_t ul = strlen(u);
                if (o + ul + 2 >= cap) { cap = (o + ul) * 2 + 16; out = realloc(out, cap); }
                if (o) out[o++] = ':';
                memcpy(out + o, u, ul);
                o += ul;
                out[o] = 0;
                free(u);
            }
            free(item);
        }
        if (!*e) break;
        p = e + 1;
    }
    return out;
}

/* ------------------------------------------------------------------ volumes */

DWORD WINAPI GetLogicalDrives(void)
{
    DWORD mask = 0;
    for (int i = 0; i < 26; i++) if (drive_root[i]) mask |= 1u << i;
    return mask;
}

static const char *root_of(LPCWSTR root)
{
    int letter = root && root[0] && root[1] == ':' ? cp_upper(root[0]) - 'A' : cur_dir[0] - 'A';
    return (letter >= 0 && letter < 26) ? drive_root[letter] : NULL;
}

BOOL WINAPI GetVolumeInformationW(LPCWSTR root, LPWSTR label, DWORD label_len, LPDWORD serial,
                                  LPDWORD maxlen, LPDWORD flags, LPWSTR fsname, DWORD fsname_len)
{
    const char *r = root_of(root);
    struct stat st;
    if (!r || stat(r, &st)) { SetLastError(ERROR_INVALID_DRIVE); return FALSE; }
    if (label && label_len) label[0] = 0;
    if (serial)
    {
        uint64_t dev = (uint64_t)st.st_dev;
        *serial = (DWORD)((dev * 0x9e3779b97f4a7c15ull) >> 32);
    }
    if (maxlen) *maxlen = 255;
    if (flags) *flags = FILE_CASE_PRESERVED_NAMES | FILE_UNICODE_ON_DISK;
    if (fsname && fsname_len)
    {
        const WCHAR *n = W("NTFS");
        size_t l = cp_wlen(n);
        if (l + 1 <= fsname_len) memcpy(fsname, n, (l + 1) * sizeof(WCHAR));
    }
    return TRUE;
}

BOOL WINAPI SetVolumeLabelW(LPCWSTR root, LPCWSTR label)
{
    (void)root; (void)label;
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

BOOL WINAPI GetDiskFreeSpaceExW(LPCWSTR dir, PULARGE_INTEGER avail, PULARGE_INTEGER total, PULARGE_INTEGER free_bytes)
{
    char *u = dir ? cp_unix_path(dir) : NULL;
    struct statvfs sv;
    int rc = statvfs(u ? u : ".", &sv);
    free(u);
    if (rc) { cp_set_errno_error(errno); return FALSE; }
    if (avail) avail->QuadPart = (ULONGLONG)sv.f_bavail * sv.f_frsize;
    if (total) total->QuadPart = (ULONGLONG)sv.f_blocks * sv.f_frsize;
    if (free_bytes) free_bytes->QuadPart = (ULONGLONG)sv.f_bfree * sv.f_frsize;
    return TRUE;
}
