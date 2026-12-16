/*
 * POSIX port layer: handles, files, directories, find, attributes and times.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include "posix_internal.h"

#include <dirent.h>
#include <sys/time.h>
#include <utime.h>
#include <sys/mman.h>


static int applet_stat(const char *upath, struct stat *st);
/* ------------------------------------------------------------------ handles */

#define HANDLE_MAGIC 0x434d4450u /* "CMDP" */

struct handle_box
{
    unsigned int magic;
    struct cp_handle h;
};

struct cp_handle *cp_handle_new(enum cp_kind kind)
{
    struct handle_box *b = calloc(1, sizeof(*b));
    b->magic = HANDLE_MAGIC;
    b->h.kind = kind;
    b->h.fd = -1;
    b->h.ev_r = b->h.ev_w = -1;
    return &b->h;
}

struct cp_handle *cp_handle_get(HANDLE h)
{
    struct handle_box *b;
    if (!h || h == INVALID_HANDLE_VALUE) return NULL;
    b = (struct handle_box *)((char *)h - offsetof(struct handle_box, h));
    return b->magic == HANDLE_MAGIC ? &b->h : NULL;
}

static void handle_free(struct cp_handle *h)
{
    struct handle_box *b = (struct handle_box *)((char *)h - offsetof(struct handle_box, h));
    b->magic = 0;
    free(b);
}

HANDLE cp_fd_handle(int fd)
{
    struct cp_handle *h = cp_handle_new(CP_FD);
    h->fd = fd;
    h->console = isatty(fd);
    h->console_mode = h->console ? (fd == 0 ? (ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT)
                                            : (ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT)) : 0;
    return (HANDLE)h;
}

int cp_handle_fd(HANDLE h)
{
    struct cp_handle *c = cp_handle_get(h);
    return (c && c->kind == CP_FD) ? c->fd : -1;
}

static HANDLE std_handles[3];

void cp_std_init(void)
{
    for (int i = 0; i < 3; i++)
    {
        if (fcntl(i, F_GETFD) == -1)
        {
            int fd = open("/dev/null", i ? O_WRONLY : O_RDONLY);
            if (fd >= 0 && fd != i) { dup2(fd, i); close(fd); }
        }
        std_handles[i] = cp_fd_handle(i);
    }
}

HANDLE cp_std(int which) { return std_handles[which]; }

HANDLE WINAPI GetStdHandle(DWORD which)
{
    switch (which)
    {
    case STD_INPUT_HANDLE: return std_handles[0];
    case STD_OUTPUT_HANDLE: return std_handles[1];
    case STD_ERROR_HANDLE: return std_handles[2];
    }
    SetLastError(ERROR_INVALID_HANDLE);
    return INVALID_HANDLE_VALUE;
}

BOOL WINAPI SetStdHandle(DWORD which, HANDLE h)
{
    switch (which)
    {
    case STD_INPUT_HANDLE: std_handles[0] = h; return TRUE;
    case STD_OUTPUT_HANDLE: std_handles[1] = h; return TRUE;
    case STD_ERROR_HANDLE: std_handles[2] = h; return TRUE;
    }
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}

BOOL WINAPI CloseHandle(HANDLE handle)
{
    struct cp_handle *h = cp_handle_get(handle);
    if (!h) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    switch (h->kind)
    {
    case CP_FD:
        if (h->fd > 2) close(h->fd);
        break;
    case CP_EVENT:
        close(h->ev_r);
        close(h->ev_w);
        break;
    default:
        break;
    }
    for (int i = 0; i < 3; i++) if (std_handles[i] == handle) std_handles[i] = NULL;
    handle_free(h);
    return TRUE;
}

BOOL WINAPI DuplicateHandle(HANDLE src_process, HANDLE src, HANDLE dst_process, HANDLE *dst,
                            DWORD access, BOOL inherit, DWORD options)
{
    struct cp_handle *h = cp_handle_get(src);
    (void)src_process; (void)dst_process; (void)access; (void)inherit;
    if (!h || h->kind != CP_FD) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    int fd = fcntl(h->fd, F_DUPFD_CLOEXEC, 3);
    if (fd < 0) { cp_set_errno_error(errno); return FALSE; }
    HANDLE n = cp_fd_handle(fd);
    cp_handle_get(n)->console_mode = h->console_mode;
    *dst = n;
    if (options & DUPLICATE_CLOSE_SOURCE) CloseHandle(src);
    return TRUE;
}

HANDLE WINAPI GetCurrentProcess(void) { return (HANDLE)~(ULONG_PTR)0; }

BOOL WINAPI CreatePipe(PHANDLE rd, PHANDLE wr, LPSECURITY_ATTRIBUTES sa, DWORD size)
{
    int fds[2];
    (void)sa; (void)size;
    if (pipe(fds)) { cp_set_errno_error(errno); return FALSE; }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    *rd = cp_fd_handle(fds[0]);
    *wr = cp_fd_handle(fds[1]);
    return TRUE;
}

/* ------------------------------------------------------------------ files */

static int open_device(const char *dev, DWORD access)
{
    int fl = (access & GENERIC_WRITE) ? ((access & GENERIC_READ) ? O_RDWR : O_WRONLY) : O_RDONLY;
    if (!strcmp(dev, "NUL")) return open("/dev/null", fl | O_CLOEXEC);
    if (!strcmp(dev, "CON") || !strcmp(dev, "CONIN$") || !strcmp(dev, "CONOUT$"))
    {
        int fd = open("/dev/tty", fl | O_CLOEXEC);
        if (fd < 0)
        {
            int std = !strcmp(dev, "CONIN$") || (!(access & GENERIC_WRITE)) ? 0 : 1;
            fd = fcntl(std, F_DUPFD_CLOEXEC, 3);
        }
        return fd;
    }
    errno = ENOENT;
    return -1;
}

HANDLE WINAPI CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                          DWORD disposition, DWORD attrs, HANDLE templ)
{
    const char *dev = cp_device(name);
    char *u;
    int fl = 0, fd;
    struct stat st;
    (void)share; (void)sa; (void)templ;

    if (dev)
    {
        fd = open_device(dev, access);
        if (fd < 0) { cp_set_errno_error(errno); return INVALID_HANDLE_VALUE; }
        return cp_fd_handle(fd);
    }
    if (!(u = cp_unix_path(name))) return INVALID_HANDLE_VALUE;

    if ((access & (GENERIC_READ | GENERIC_WRITE)) == (GENERIC_READ | GENERIC_WRITE) ||
        (access & (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE)) && (access & (GENERIC_READ | FILE_READ_DATA)))
        fl = O_RDWR;
    else if (access & (GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES))
        fl = O_WRONLY;
    else
        fl = O_RDONLY;

    switch (disposition)
    {
    case CREATE_NEW: fl |= O_CREAT | O_EXCL; break;
    case CREATE_ALWAYS: fl |= O_CREAT | O_TRUNC; break;
    case OPEN_ALWAYS: fl |= O_CREAT; break;
    case TRUNCATE_EXISTING: fl |= O_TRUNC; break;
    default: break;
    }
    if (!stat(u, &st) && S_ISDIR(st.st_mode))
    {
        if (!(attrs & FILE_FLAG_BACKUP_SEMANTICS) || (fl & O_ACCMODE) != O_RDONLY)
        {
            free(u);
            SetLastError(ERROR_ACCESS_DENIED);
            return INVALID_HANDLE_VALUE;
        }
    }
    fd = open(u, fl | O_CLOEXEC, (attrs & FILE_ATTRIBUTE_READONLY) ? 0444 : 0666);
    if (fd < 0)
    {
        int e = errno;
        if (e == ENOENT)
        {
            /* ERROR_PATH_NOT_FOUND when the directory itself is missing. */
            char *slash = strrchr(u, '/');
            if (slash && slash != u)
            {
                *slash = 0;
                SetLastError(stat(u, &st) ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND);
            }
            else SetLastError(ERROR_FILE_NOT_FOUND);
        }
        else if (e == EEXIST) SetLastError(ERROR_FILE_EXISTS);
        else cp_set_errno_error(e);
        free(u);
        return INVALID_HANDLE_VALUE;
    }
    free(u);
    if (disposition == OPEN_ALWAYS || disposition == CREATE_ALWAYS) SetLastError(0);
    return cp_fd_handle(fd);
}

BOOL WINAPI ReadFile(HANDLE handle, LPVOID buf, DWORD len, LPDWORD read_count, LPOVERLAPPED ov)
{
    struct cp_handle *h = cp_handle_get(handle);
    ssize_t r;
    if (read_count) *read_count = 0;
    if (!h || h->kind != CP_FD) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    do r = read(h->fd, buf, len); while (r < 0 && errno == EINTR);
    if (r < 0)
    {
        if (errno == EIO && h->console) r = 0;
        else { cp_set_errno_error(errno); return FALSE; }
    }
    if (read_count) *read_count = (DWORD)r;
    if (ov && !r && len)
    {
        /* Windows: an OVERLAPPED read at end of file fails instead of completing empty. */
        SetLastError(ERROR_HANDLE_EOF);
        return FALSE;
    }
    if (ov)
    {
        ov->Internal = 0;
        ov->InternalHigh = r;
        if (ov->hEvent) SetEvent(ov->hEvent);
    }
    return TRUE;
}

BOOL WINAPI WriteFile(HANDLE handle, LPCVOID buf, DWORD len, LPDWORD written, LPOVERLAPPED ov)
{
    struct cp_handle *h = cp_handle_get(handle);
    const char *p = buf;
    DWORD done = 0;
    (void)ov;
    if (written) *written = 0;
    if (!h || h->kind != CP_FD) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    while (done < len)
    {
        ssize_t r = write(h->fd, p + done, len - done);
        if (r < 0)
        {
            if (errno == EINTR) continue;
            cp_set_errno_error(errno);
            if (written) *written = done;
            return FALSE;
        }
        done += (DWORD)r;
    }
    if (h->console) cp_console_note_output(buf, len);
    if (written) *written = done;
    return TRUE;
}

DWORD WINAPI SetFilePointer(HANDLE handle, LONG low, PLONG high, DWORD method)
{
    struct cp_handle *h = cp_handle_get(handle);
    off_t off = high ? ((off_t)*high << 32) | (DWORD)low : (off_t)low, r;
    int whence = method == FILE_BEGIN ? SEEK_SET : method == FILE_CURRENT ? SEEK_CUR : SEEK_END;
    if (!h || h->kind != CP_FD) { SetLastError(ERROR_INVALID_HANDLE); return INVALID_SET_FILE_POINTER; }
    r = lseek(h->fd, off, whence);
    if (r < 0) { cp_set_errno_error(errno); return INVALID_SET_FILE_POINTER; }
    if (high) *high = (LONG)(r >> 32);
    SetLastError(0);
    return (DWORD)r;
}

BOOL WINAPI SetFilePointerEx(HANDLE handle, LARGE_INTEGER dist, PLARGE_INTEGER newpos, DWORD method)
{
    struct cp_handle *h = cp_handle_get(handle);
    int whence = method == FILE_BEGIN ? SEEK_SET : method == FILE_CURRENT ? SEEK_CUR : SEEK_END;
    off_t r;
    if (!h || h->kind != CP_FD) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    r = lseek(h->fd, (off_t)dist.QuadPart, whence);
    if (r < 0) { cp_set_errno_error(errno); return FALSE; }
    if (newpos) newpos->QuadPart = r;
    return TRUE;
}

DWORD WINAPI GetFileType(HANDLE handle)
{
    struct cp_handle *h = cp_handle_get(handle);
    struct stat st;
    if (!h || h->kind != CP_FD || fstat(h->fd, &st)) { SetLastError(ERROR_INVALID_HANDLE); return FILE_TYPE_UNKNOWN; }
    if (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode)) return FILE_TYPE_DISK;
    if (S_ISCHR(st.st_mode)) return FILE_TYPE_CHAR;
    if (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode)) return FILE_TYPE_PIPE;
    return FILE_TYPE_UNKNOWN;
}

/* ------------------------------------------------------------------ times and attributes */

#define TICKS_PER_SEC 10000000ULL
#define SECS_1601_TO_1970 11644473600ULL

void cp_time_to_filetime(time_t sec, long nsec, FILETIME *ft)
{
    ULONGLONG t = ((ULONGLONG)sec + SECS_1601_TO_1970) * TICKS_PER_SEC + nsec / 100;
    ft->dwLowDateTime = (DWORD)t;
    ft->dwHighDateTime = (DWORD)(t >> 32);
}

static ULONGLONG ft64(const FILETIME *ft) { return ((ULONGLONG)ft->dwHighDateTime << 32) | ft->dwLowDateTime; }

static void filetime_to_timespec(const FILETIME *ft, struct timespec *ts)
{
    ULONGLONG t = ft64(ft);
    ts->tv_sec = (time_t)(t / TICKS_PER_SEC) - (time_t)SECS_1601_TO_1970;
    ts->tv_nsec = (long)(t % TICKS_PER_SEC) * 100;
}

#if defined(__APPLE__)
#define ST_MTIM(st) ((st)->st_mtimespec)
#define ST_ATIM(st) ((st)->st_atimespec)
#define ST_CTIM(st) ((st)->st_ctimespec)
#else
#define ST_MTIM(st) ((st)->st_mtim)
#define ST_ATIM(st) ((st)->st_atim)
#define ST_CTIM(st) ((st)->st_ctim)
#endif

int cp_is_executable(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode) && !access(path, X_OK);
}

DWORD cp_stat_attributes(const char *full, const char *name, const struct stat *st)
{
    DWORD a = 0;
    if (S_ISDIR(st->st_mode)) a |= FILE_ATTRIBUTE_DIRECTORY;
    /* A read-only directory only carries the flag on Windows (children can still be created
     * and removed): the sticky bit holds it, write permission stays. */
    if (S_ISDIR(st->st_mode) ? (st->st_mode & S_ISVTX) != 0 : !(st->st_mode & 0222)) a |= FILE_ATTRIBUTE_READONLY;
    if (name && name[0] == '.' && strcmp(name, ".") && strcmp(name, "..")) a |= FILE_ATTRIBUTE_HIDDEN;
    if (full)
    {
        struct stat lst;
        if (!lstat(full, &lst) && S_ISLNK(lst.st_mode)) a |= FILE_ATTRIBUTE_REPARSE_POINT;
    }
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) a |= FILE_ATTRIBUTE_ARCHIVE;
    if (!a) a = FILE_ATTRIBUTE_NORMAL;
    return a;
}

void cp_stat_to_find(const char *name, const struct stat *st, const char *full, WIN32_FIND_DATAW *data)
{
    memset(data, 0, sizeof(*data));
    data->dwFileAttributes = cp_stat_attributes(full, name, st);
    cp_time_to_filetime(ST_CTIM(st).tv_sec, ST_CTIM(st).tv_nsec, &data->ftCreationTime);
    cp_time_to_filetime(ST_ATIM(st).tv_sec, ST_ATIM(st).tv_nsec, &data->ftLastAccessTime);
    cp_time_to_filetime(ST_MTIM(st).tv_sec, ST_MTIM(st).tv_nsec, &data->ftLastWriteTime);
    if (!S_ISDIR(st->st_mode))
    {
        data->nFileSizeHigh = (DWORD)((ULONGLONG)st->st_size >> 32);
        data->nFileSizeLow = (DWORD)st->st_size;
    }
    if (data->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) data->dwReserved0 = IO_REPARSE_TAG_SYMLINK;
    /* Port extension read by patches/: 1 when a host executable (no extension needed). */
    data->dwReserved1 = (S_ISREG(st->st_mode) && full && !access(full, X_OK)) ? 1 : 0;
    size_t wl;
    WCHAR *w = cp_from_utf8(name, -1, &wl);
    if (wl >= MAX_PATH) wl = MAX_PATH - 1;
    memcpy(data->cFileName, w, wl * sizeof(WCHAR));
    data->cFileName[wl] = 0;
    free(w);
}

DWORD WINAPI GetFileAttributesW(LPCWSTR name)
{
    char *u;
    struct stat st;
    DWORD a;
    if (cp_device(name)) return FILE_ATTRIBUTE_ARCHIVE;
    if (!(u = cp_unix_path(name))) return INVALID_FILE_ATTRIBUTES;
    if (stat(u, &st) && lstat(u, &st) && applet_stat(u, &st))
    {
        int e = errno;
        char *slash = strrchr(u, '/');
        if (e == ENOENT && slash && slash != u)
        {
            *slash = 0;
            SetLastError(stat(u, &st) ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND);
        }
        else cp_set_errno_error(e);
        free(u);
        return INVALID_FILE_ATTRIBUTES;
    }
    const char *base = strrchr(u, '/');
    a = cp_stat_attributes(u, base ? base + 1 : u, &st);
    free(u);
    return a;
}

BOOL WINAPI GetFileAttributesExW(LPCWSTR name, GET_FILEEX_INFO_LEVELS level, LPVOID info)
{
    WIN32_FILE_ATTRIBUTE_DATA *d = info;
    WIN32_FIND_DATAW fd;
    char *u;
    struct stat st;
    (void)level;
    if (!(u = cp_unix_path(name))) return FALSE;
    if (stat(u, &st) && lstat(u, &st)) { cp_set_errno_error(errno); free(u); return FALSE; }
    const char *base = strrchr(u, '/');
    cp_stat_to_find(base ? base + 1 : u, &st, u, &fd);
    free(u);
    d->dwFileAttributes = fd.dwFileAttributes;
    d->ftCreationTime = fd.ftCreationTime;
    d->ftLastAccessTime = fd.ftLastAccessTime;
    d->ftLastWriteTime = fd.ftLastWriteTime;
    d->nFileSizeHigh = fd.nFileSizeHigh;
    d->nFileSizeLow = fd.nFileSizeLow;
    return TRUE;
}

BOOL WINAPI SetFileAttributesW(LPCWSTR name, DWORD attrs)
{
    char *u = cp_unix_path(name);
    struct stat st;
    if (!u) return FALSE;
    if (stat(u, &st)) { cp_set_errno_error(errno); free(u); return FALSE; }
    mode_t m = st.st_mode & 07777;
    if (S_ISDIR(st.st_mode))
    {
        if (attrs & FILE_ATTRIBUTE_READONLY) m |= S_ISVTX;
        else m &= ~S_ISVTX;
    }
    else if (attrs & FILE_ATTRIBUTE_READONLY) m &= ~0222;
    else if (!(m & 0200)) m |= 0200;
    if (chmod(u, m)) { cp_set_errno_error(errno); free(u); return FALSE; }
    free(u);
    return TRUE;
}

BOOL WINAPI GetFileInformationByHandle(HANDLE handle, LPBY_HANDLE_FILE_INFORMATION info)
{
    struct cp_handle *h = cp_handle_get(handle);
    struct stat st;
    WIN32_FIND_DATAW fd;
    if (!h || h->kind != CP_FD || fstat(h->fd, &st)) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    cp_stat_to_find("", &st, NULL, &fd);
    memset(info, 0, sizeof(*info));
    info->dwFileAttributes = fd.dwFileAttributes;
    info->ftCreationTime = fd.ftCreationTime;
    info->ftLastAccessTime = fd.ftLastAccessTime;
    info->ftLastWriteTime = fd.ftLastWriteTime;
    info->dwVolumeSerialNumber = (DWORD)st.st_dev;
    info->nFileSizeHigh = fd.nFileSizeHigh;
    info->nFileSizeLow = fd.nFileSizeLow;
    info->nNumberOfLinks = (DWORD)st.st_nlink;
    info->nFileIndexHigh = (DWORD)((ULONGLONG)st.st_ino >> 32);
    info->nFileIndexLow = (DWORD)st.st_ino;
    return TRUE;
}

BOOL WINAPI GetFileTime(HANDLE handle, LPFILETIME c, LPFILETIME a, LPFILETIME w)
{
    struct cp_handle *h = cp_handle_get(handle);
    struct stat st;
    if (!h || h->kind != CP_FD || fstat(h->fd, &st)) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (c) cp_time_to_filetime(ST_CTIM(&st).tv_sec, ST_CTIM(&st).tv_nsec, c);
    if (a) cp_time_to_filetime(ST_ATIM(&st).tv_sec, ST_ATIM(&st).tv_nsec, a);
    if (w) cp_time_to_filetime(ST_MTIM(&st).tv_sec, ST_MTIM(&st).tv_nsec, w);
    return TRUE;
}

BOOL WINAPI SetFileTime(HANDLE handle, const FILETIME *c, const FILETIME *a, const FILETIME *w)
{
    struct cp_handle *h = cp_handle_get(handle);
    struct timespec ts[2];
    (void)c;
    if (!h || h->kind != CP_FD) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    ts[0].tv_nsec = ts[1].tv_nsec = UTIME_OMIT;
    if (a) filetime_to_timespec(a, &ts[0]);
    if (w) filetime_to_timespec(w, &ts[1]);
    if (futimens(h->fd, ts)) { cp_set_errno_error(errno); return FALSE; }
    return TRUE;
}

/* ------------------------------------------------------------------ applets */

/* Is upath the directory of this binary (where the applets appear, see cp_applet)? */
static int is_self_dir(const char *udir, size_t len)
{
    const char *self = cp_self_exe(), *slash = strrchr(self, '/');
    while (len > 1 && udir[len - 1] == '/') len--;
    return slash && (size_t)(slash - self) == len && !strncmp(udir, self, len);
}

/* A file name "<applet>.exe" in the binary's directory, absent from disk: it stats as the
 * binary itself. Only the .exe name, as in System32 (WHERE would list a bare name too). */
static int applet_stat(const char *upath, struct stat *st)
{
    const char *base = strrchr(upath, '/');
    if (!base || !is_self_dir(upath, base - upath) || !access(upath, F_OK)) return -1;
    base++;
    for (int i = 0; cp_applet_names[i]; i++)
    {
        size_t n = strlen(cp_applet_names[i]);
        if (!strncasecmp(base, cp_applet_names[i], n) && !strcasecmp(base + n, ".exe"))
            return stat(cp_self_exe(), st);
    }
    return -1;
}

/* ------------------------------------------------------------------ find */

struct find_state
{
    DIR *dir;
    char **names;      /* directory entries, sorted the way NTFS returns them */
    size_t count, next;
    char *dirpath;
    WCHAR *pattern;
    int single;        /* pattern without wildcards: one result already returned */
    int dots;          /* "." and ".." still to report */
};

/* Windows wildcard semantics as FindFirstFile applies them: case-insensitive, '*' and '?',
 * "*.*" matches everything, "name.*" also matches "name", "*." matches names without a dot. */
static int match(const WCHAR *p, const WCHAR *n)
{
    while (*p)
    {
        if (*p == '*')
        {
            while (*p == '*') p++;
            if (!*p) return 1;
            for (const WCHAR *s = n; ; s++)
            {
                if (match(p, s)) return 1;
                if (!*s) return 0;
            }
        }
        if (*p == '?')
        {
            if (!*n)
            {
                /* trailing '?'s match nothing */
                while (*p == '?') p++;
                return !*p || (p[0] == '.' && match(p + 1, n));
            }
            p++; n++;
            continue;
        }
        if (cp_lower(*p) != cp_lower(*n)) return 0;
        p++; n++;
    }
    return !*n;
}

int cp_find_matches(const WCHAR *pattern, const WCHAR *name)
{
    size_t pl = cp_wlen(pattern);
    if (!cp_wicmp(pattern, W("*.*")) || !cp_wicmp(pattern, W("*"))) return 1;
    if (pl >= 2 && pattern[pl - 1] == '*' && pattern[pl - 2] == '.')
    {
        /* "foo.*": also "foo" without extension */
        WCHAR *stem = cp_wdup(pattern);
        stem[pl - 2] = 0;
        int ok = match(stem, name) && !wcschr_simple(name, '.');
        free(stem);
        if (ok) return 1;
    }
    if (pl >= 1 && pattern[pl - 1] == '.')
    {
        WCHAR *stem = cp_wdup(pattern);
        size_t k = pl;
        while (k && stem[k - 1] == '.') stem[--k] = 0;
        int ok = !wcschr_simple(name, '.') && match(stem, name);
        free(stem);
        return ok;
    }
    return match(pattern, name);
}

static int find_name_cmp(const void *a, const void *b)
{
    WCHAR *wa = cp_from_utf8(*(char *const *)a, -1, NULL), *wb = cp_from_utf8(*(char *const *)b, -1, NULL);
    const WCHAR *p = wa, *q = wb;
    while (*p && cp_upper(*p) == cp_upper(*q)) { p++; q++; }
    int r = (int)cp_upper(*p) - (int)cp_upper(*q);
    free(wa); free(wb);
    return r;
}

static void find_state_free(struct find_state *fs)
{
    if (fs->dir) closedir(fs->dir);
    for (size_t i = 0; i < fs->count; i++) free(fs->names[i]);
    free(fs->names);
    free(fs->dirpath);
    free(fs->pattern);
    free(fs);
}

static BOOL find_next(struct find_state *fs, WIN32_FIND_DATAW *data)
{
    for (;;)
    {
        const char *name;
        if (fs->dots)
        {
            name = fs->dots == 2 ? "." : "..";
            fs->dots--;
        }
        else
        {
            if (fs->next >= fs->count) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
            name = fs->names[fs->next++];
        }
        WCHAR *wn = cp_from_utf8(name, -1, NULL);
        int ok = cp_find_matches(fs->pattern, wn);
        free(wn);
        if (!ok) continue;
        size_t dl = strlen(fs->dirpath);
        char *full = malloc(dl + strlen(name) + 2);
        sprintf(full, "%s%s%s", fs->dirpath, (dl && fs->dirpath[dl - 1] == '/') ? "" : "/", name);
        struct stat st;
        if (stat(full, &st) && lstat(full, &st) && applet_stat(full, &st)) { free(full); continue; }
        cp_stat_to_find(name, &st, full, data);
        free(full);
        return TRUE;
    }
}

HANDLE WINAPI FindFirstFileW(LPCWSTR spec, LPWIN32_FIND_DATAW data)
{
    WCHAR *full, *last;
    char *udir;
    struct find_state *fs;

    if (!spec || !spec[0]) { SetLastError(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
    full = cp_full_path(spec);
    last = NULL;
    for (WCHAR *p = full; *p; p++) if (*p == '\\') last = p;
    if (!last) { free(full); SetLastError(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
    /* "dir\" lists nothing on Windows: ERROR_FILE_NOT_FOUND */
    size_t sl = cp_wlen(spec);
    if (spec[sl - 1] == '\\' || spec[sl - 1] == '/')
    {
        free(full);
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    WCHAR *pattern = cp_wdup(last + 1);
    last[1] = 0;
    udir = cp_unix_path(full);
    free(full);
    if (!udir) { free(pattern); return INVALID_HANDLE_VALUE; }

    fs = calloc(1, sizeof(*fs));
    fs->dirpath = udir;
    fs->pattern = pattern;

    int wild = 0;
    for (WCHAR *p = pattern; *p; p++) if (*p == '*' || *p == '?') wild = 1;
    if (!wild)
    {
        /* A plain name: report that entry with its real on-disk case. */
        size_t dl = strlen(udir);
        char *uname = cp_to_utf8(pattern, -1);
        char *fullu = malloc(dl + strlen(uname) + 2);
        sprintf(fullu, "%s%s%s", udir, (dl && udir[dl - 1] == '/') ? "" : "/", uname);
        WCHAR *wfull = cp_dos_path(fullu);
        char *real = wfull ? cp_unix_path(wfull) : NULL;
        struct stat st;
        BOOL ok = real && (!stat(real, &st) || !lstat(real, &st));
        BOOL virt = !ok && !applet_stat(fullu, &st);
        if (virt) cp_stat_to_find(uname, &st, fullu, data);
        else if (ok)
        {
            const char *base = strrchr(real, '/');
            cp_stat_to_find((base && base[1]) ? base + 1 : uname, &st, real, data);
            if (!strcmp(uname, ".") || !strcmp(uname, "..")) cp_stat_to_find(uname, &st, real, data);
        }
        free(uname); free(fullu); free(wfull); free(real);
        if (!ok && !virt)
        {
            /* As on Windows: ERROR_PATH_NOT_FOUND when the directory itself is missing */
            struct stat dst;
            DWORD err = (!stat(udir, &dst) && S_ISDIR(dst.st_mode)) ? ERROR_FILE_NOT_FOUND : ERROR_PATH_NOT_FOUND;
            free(udir); free(pattern); free(fs);
            SetLastError(err);
            return INVALID_HANDLE_VALUE;
        }
        fs->single = 1;
        struct cp_handle *h = cp_handle_new(CP_FIND);
        h->find = fs;
        return (HANDLE)h;
    }

    fs->dir = opendir(udir);
    if (!fs->dir)
    {
        int e = errno;
        free(udir); free(pattern); free(fs);
        SetLastError(e == ENOENT || e == ENOTDIR ? ERROR_PATH_NOT_FOUND : cp_errno_to_win32(e));
        return INVALID_HANDLE_VALUE;
    }
    /* NTFS hands entries back in upper-cased name order; scripts (and the tests) see that order. */
    {
        struct dirent *de;
        size_t cap = 0;
        while ((de = readdir(fs->dir)))
        {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            if (fs->count == cap) fs->names = realloc(fs->names, (cap = cap ? cap * 2 : 32) * sizeof(char *));
            fs->names[fs->count++] = strdup(de->d_name);
        }
        closedir(fs->dir);
        fs->dir = NULL;
        if (is_self_dir(udir, strlen(udir)))
        {
            /* The applets, as "<name>.exe" beside this binary (Windows' System32 has them). */
            for (int i = 0; cp_applet_names[i]; i++)
            {
                char exe[64];
                snprintf(exe, sizeof(exe), "%s.exe", cp_applet_names[i]);
                size_t k;
                for (k = 0; k < fs->count; k++) if (!strcasecmp(fs->names[k], exe)) break;
                if (k < fs->count) continue;
                if (fs->count == cap) fs->names = realloc(fs->names, (cap = cap ? cap * 2 : 32) * sizeof(char *));
                fs->names[fs->count++] = strdup(exe);
            }
        }
        if (fs->count) qsort(fs->names, fs->count, sizeof(char *), find_name_cmp);
    }
    /* Windows reports "." and ".." except at a drive root. */
    fs->dots = strcmp(udir, "/") ? 2 : 0;
    if (!find_next(fs, data))
    {
        find_state_free(fs);
        SetLastError(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    struct cp_handle *h = cp_handle_new(CP_FIND);
    h->find = fs;
    return (HANDLE)h;
}

BOOL WINAPI FindNextFileW(HANDLE handle, LPWIN32_FIND_DATAW data)
{
    struct cp_handle *h = cp_handle_get(handle);
    struct find_state *fs;
    if (!h || h->kind != CP_FIND) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    fs = h->find;
    if (fs->single) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
    return find_next(fs, data);
}

BOOL WINAPI FindClose(HANDLE handle)
{
    struct cp_handle *h = cp_handle_get(handle);
    struct find_state *fs;
    if (!h || h->kind != CP_FIND) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    find_state_free(h->find);
    handle_free(h);
    return TRUE;
}

/* ------------------------------------------------------------------ file operations */

static BOOL copy_fd(int in, int out)
{
    char buf[65536];
    for (;;)
    {
        ssize_t r = read(in, buf, sizeof(buf));
        if (r < 0) { if (errno == EINTR) continue; return FALSE; }
        if (!r) return TRUE;
        for (ssize_t done = 0; done < r;)
        {
            ssize_t w = write(out, buf + done, r - done);
            if (w < 0) { if (errno == EINTR) continue; return FALSE; }
            done += w;
        }
    }
}

BOOL WINAPI CopyFileW(LPCWSTR src, LPCWSTR dst, BOOL fail_if_exists)
{
    char *us = cp_unix_path(src), *ud;
    struct stat st;
    int in, out;
    if (!us) return FALSE;
    if (!(ud = cp_unix_path(dst))) { free(us); return FALSE; }
    in = open(us, O_RDONLY | O_CLOEXEC);
    if (in < 0) { cp_set_errno_error(errno); free(us); free(ud); return FALSE; }
    fstat(in, &st);
    if (S_ISDIR(st.st_mode)) { close(in); free(us); free(ud); SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    out = open(ud, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | (fail_if_exists ? O_EXCL : 0), st.st_mode & 0777);
    if (out < 0)
    {
        int e = errno;
        close(in); free(us); free(ud);
        SetLastError(e == EEXIST ? ERROR_FILE_EXISTS : cp_errno_to_win32(e));
        return FALSE;
    }
    BOOL ok = copy_fd(in, out);
    int e = errno;
    struct timespec ts[2] = { ST_ATIM(&st), ST_MTIM(&st) };
    futimens(out, ts);
    close(in);
    close(out);
    free(us); free(ud);
    if (!ok) cp_set_errno_error(e);
    return ok;
}

BOOL WINAPI MoveFileExW(LPCWSTR src, LPCWSTR dst, DWORD flags)
{
    char *us = cp_unix_path(src), *ud;
    struct stat st;
    if (!us) return FALSE;
    if (!(ud = cp_unix_path(dst))) { free(us); return FALSE; }
    if (lstat(us, &st)) { cp_set_errno_error(errno); free(us); free(ud); return FALSE; }
    struct stat dt;
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && !lstat(ud, &dt) && strcmp(us, ud))
    {
        /* Allow a pure case change of the same file. */
        if (dt.st_ino != st.st_ino || dt.st_dev != st.st_dev)
        {
            free(us); free(ud);
            SetLastError(ERROR_ALREADY_EXISTS);
            return FALSE;
        }
    }
    if (rename(us, ud))
    {
        int e = errno;
        if (e == EXDEV && (flags & MOVEFILE_COPY_ALLOWED) && !S_ISDIR(st.st_mode))
        {
            BOOL ok = CopyFileW(src, dst, FALSE) && !unlink(us);
            free(us); free(ud);
            return ok;
        }
        cp_set_errno_error(e);
        free(us); free(ud);
        return FALSE;
    }
    free(us); free(ud);
    return TRUE;
}

BOOL WINAPI MoveFileW(LPCWSTR src, LPCWSTR dst)
{
    return MoveFileExW(src, dst, MOVEFILE_COPY_ALLOWED);
}

BOOL WINAPI DeleteFileW(LPCWSTR name)
{
    char *u = cp_unix_path(name);
    struct stat st;
    if (!u) return FALSE;
    if (!lstat(u, &st) && S_ISDIR(st.st_mode)) { free(u); SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    if (!lstat(u, &st) && !(st.st_mode & 0222) && !S_ISLNK(st.st_mode))
    {
        /* Read-only files cannot be deleted on Windows. */
        free(u);
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (unlink(u)) { cp_set_errno_error(errno); free(u); return FALSE; }
    free(u);
    return TRUE;
}

BOOL WINAPI CreateDirectoryW(LPCWSTR name, LPSECURITY_ATTRIBUTES sa)
{
    char *u;
    (void)sa;
    /* Characters Windows file names cannot hold (POSIX would accept them). */
    const WCHAR *start = name;
    if (start[0] == '\\' && start[1] == '\\' && (start[2] == '?' || start[2] == '.') && start[3] == '\\') start += 4;
    if (start[0] && start[1] == ':') start += 2;
    for (const WCHAR *p = start; *p; p++)
        if (*p == '*' || *p == '?' || *p == '<' || *p == '>' || *p == '|' || *p == '"' || *p == ':')
        {
            SetLastError(ERROR_INVALID_NAME);
            return FALSE;
        }
    u = cp_unix_path(name);
    if (!u) return FALSE;
    if (mkdir(u, 0777))
    {
        int e = errno;
        free(u);
        SetLastError(e == ENOENT ? ERROR_PATH_NOT_FOUND : cp_errno_to_win32(e));
        return FALSE;
    }
    free(u);
    return TRUE;
}

BOOL WINAPI RemoveDirectoryW(LPCWSTR name)
{
    char *u = cp_unix_path(name);
    struct stat st;
    if (!u) return FALSE;
    if (!lstat(u, &st) && S_ISLNK(st.st_mode))
    {
        /* A symbolic link to a directory is removed like a directory on Windows. */
        int r = unlink(u);
        free(u);
        if (r) { cp_set_errno_error(errno); return FALSE; }
        return TRUE;
    }
    if (rmdir(u))
    {
        int e = errno;
        if (e == ENOENT)
        {
            /* Like CreateFile: ERROR_PATH_NOT_FOUND when the parent itself is missing. */
            char *slash = strrchr(u, '/');
            struct stat pst;
            int parent_missing = 0;
            if (slash && slash != u) { *slash = 0; parent_missing = stat(u, &pst) != 0; }
            SetLastError(parent_missing ? ERROR_PATH_NOT_FOUND : ERROR_FILE_NOT_FOUND);
        }
        else SetLastError(e == ENOTDIR ? ERROR_DIRECTORY : cp_errno_to_win32(e));
        free(u);
        return FALSE;
    }
    free(u);
    return TRUE;
}

BOOL WINAPI CreateHardLinkW(LPCWSTR link_name, LPCWSTR target, LPSECURITY_ATTRIBUTES sa)
{
    char *ul = cp_unix_path(link_name), *ut;
    (void)sa;
    if (!ul) return FALSE;
    if (!(ut = cp_unix_path(target))) { free(ul); return FALSE; }
    int r = link(ut, ul);
    int e = errno;
    free(ul); free(ut);
    if (r) { cp_set_errno_error(e); return FALSE; }
    return TRUE;
}

BOOLEAN WINAPI CreateSymbolicLinkW(LPCWSTR link_name, LPCWSTR target, DWORD flags)
{
    char *ul = cp_unix_path(link_name), *ut;
    (void)flags;
    if (!ul) return FALSE;
    /* Keep relative targets relative, with '/' separators. */
    int absolute = (target[0] && target[1] == ':') || target[0] == '\\' || target[0] == '/';
    if (absolute) ut = cp_unix_path(target);
    else
    {
        ut = cp_to_utf8(target, -1);
        for (char *p = ut; *p; p++) if (*p == '\\') *p = '/';
    }
    if (!ut) { free(ul); return FALSE; }
    int r = symlink(ut, ul);
    int e = errno;
    free(ul); free(ut);
    if (r) { cp_set_errno_error(e); return FALSE; }
    return TRUE;
}

static int remove_tree(const char *path)
{
    struct stat st;
    if (lstat(path, &st)) return -1;
    if (S_ISDIR(st.st_mode))
    {
        DIR *d = opendir(path);
        struct dirent *de;
        if (!d) return -1;
        while ((de = readdir(d)))
        {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char *child = malloc(strlen(path) + strlen(de->d_name) + 2);
            sprintf(child, "%s/%s", path, de->d_name);
            int r = remove_tree(child);
            free(child);
            if (r) { closedir(d); return -1; }
        }
        closedir(d);
        return rmdir(path);
    }
    return unlink(path);
}

int WINAPI SHFileOperationW(LPSHFILEOPSTRUCTW op)
{
    if (op->wFunc != FO_DELETE) return ERROR_NOT_SUPPORTED;
    for (const WCHAR *p = op->pFrom; *p; p += cp_wlen(p) + 1)
    {
        char *u = cp_unix_path(p);
        if (!u) return ERROR_PATH_NOT_FOUND;
        int r = remove_tree(u);
        int e = errno;
        free(u);
        if (r) return (int)cp_errno_to_win32(e);
    }
    return 0;
}

/* ------------------------------------------------------------------ FILE for FOR /F */

struct cp_file
{
    int fd;
    pid_t pid;
    int eof;
    int utf16;        /* 0 unknown/UTF-8, 1 UTF-16LE */
    int bom_checked;
    int is_std;       /* stdin/stdout/stderr: never closed or freed */
    unsigned char buf[8192];
    size_t pos, len;
};

static int file_fill(struct cp_file *f)
{
    if (f->pos < f->len) return 1;
    for (;;)
    {
        ssize_t r = read(f->fd, f->buf, sizeof(f->buf));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { f->eof = 1; return 0; }
        f->pos = 0;
        f->len = (size_t)r;
        return 1;
    }
}

static int file_byte(struct cp_file *f)
{
    if (!file_fill(f)) return -1;
    return f->buf[f->pos++];
}

void *cp_file_open(const WCHAR *name, const WCHAR *mode, int is_pipe)
{
    struct cp_file *f = calloc(1, sizeof(*f));
    (void)mode;
    if (!is_pipe)
    {
        char *u = cp_unix_path(name);
        if (!u) { free(f); return NULL; }
        f->fd = open(u, O_RDONLY | O_CLOEXEC);
        free(u);
        if (f->fd < 0) { cp_set_errno_error(errno); free(f); return NULL; }
        f->pid = -1;
        return f;
    }
    /* Run the command line with this interpreter, reading its standard output. */
    HANDLE rd, wr;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    if (!CreatePipe(&rd, &wr, NULL, 0)) { free(f); return NULL; }
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = wr;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    WCHAR *cmdline = cp_wdup(name);
    WCHAR self[MAX_PATH];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    BOOL ok = CreateProcessW(self, cmdline, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    free(cmdline);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); free(f); return NULL; }
    struct cp_handle *ph = cp_handle_get(pi.hProcess);
    f->pid = ph ? ph->pid : -1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    struct cp_handle *rh = cp_handle_get(rd);
    f->fd = fcntl(rh->fd, F_DUPFD_CLOEXEC, 3);
    CloseHandle(rd);
    return f;
}

WCHAR *cp_file_getws(WCHAR *out, int n, void *vf)
{
    struct cp_file *f = vf;
    int o = 0;
    if (!f || n <= 0) return NULL;
    if (!f->bom_checked)
    {
        f->bom_checked = 1;
        if (file_fill(f))
        {
            /* A short read may split the BOM: top it up. */
            while (f->len < 3)
            {
                ssize_t r = read(f->fd, f->buf + f->len, sizeof(f->buf) - f->len);
                if (r <= 0) break;
                f->len += r;
            }
            if (f->len >= 2 && f->buf[0] == 0xff && f->buf[1] == 0xfe) { f->utf16 = 1; f->pos = 2; }
            else if (f->len >= 3 && f->buf[0] == 0xef && f->buf[1] == 0xbb && f->buf[2] == 0xbf) f->pos = 3;
        }
    }
    while (o < n - 1)
    {
        unsigned int c;
        if (f->utf16)
        {
            int lo = file_byte(f), hi;
            if (lo < 0) break;
            hi = file_byte(f);
            if (hi < 0) break;
            c = lo | (hi << 8);
        }
        else
        {
            int b = file_byte(f);
            if (b < 0) break;
            c = (unsigned)b;
            if (c >= 0x80)
            {
                unsigned char seq[4] = { (unsigned char)b };
                int need = (b & 0xe0) == 0xc0 ? 1 : (b & 0xf0) == 0xe0 ? 2 : (b & 0xf8) == 0xf0 ? 3 : 0, k = 1;
                for (; k <= need; k++)
                {
                    if (!file_fill(f) || (f->buf[f->pos] & 0xc0) != 0x80) break;
                    seq[k] = f->buf[f->pos++];
                }
                WCHAR tmp[2];
                size_t m = cp_utf8_to_utf16((const char *)seq, k, tmp, 2, NULL);
                if (m == 2 && o < n - 2) { out[o++] = tmp[0]; c = tmp[1]; }
                else c = tmp[0];
            }
        }
        if (c == '\r') continue; /* text mode */
        out[o++] = (WCHAR)c;
        if (c == '\n') break;
    }
    if (!o) return NULL;
    out[o] = 0;
    return out;
}

int cp_file_eof(void *vf)
{
    struct cp_file *f = vf;
    if (f->pos < f->len) return 0;
    if (f->eof) return 1;
    return !file_fill(f);
}

int cp_file_close(void *vf)
{
    struct cp_file *f = vf;
    int status = 0;
    if (!f) return -1;
    if (f->is_std) return 0;
    close(f->fd);
    if (f->pid > 0) cp_reap(f->pid, &status);
    free(f);
    return status;
}

/* The standard streams as FILEs, for the applets' stdin/stdout/stderr (crt.c). */
static struct cp_file std_files[3] = {
    { .fd = 0, .pid = -1, .is_std = 1 }, { .fd = 1, .pid = -1, .is_std = 1 }, { .fd = 2, .pid = -1, .is_std = 1 },
};

void *cp_file_std(unsigned int index)
{
    return index < 3 ? &std_files[index] : NULL;
}

int cp_file_fd(void *vf)
{
    struct cp_file *f = vf;
    return f ? f->fd : -1;
}

/* fgets: bytes as they are (binary), up to and including a newline. */
char *cp_file_gets(char *out, int n, void *vf)
{
    struct cp_file *f = vf;
    int o = 0;
    if (!f || n <= 0) return NULL;
    f->bom_checked = 1;
    while (o < n - 1)
    {
        int b = file_byte(f);
        if (b < 0) break;
        out[o++] = (char)b;
        if (b == '\n') break;
    }
    if (!o) return NULL;
    out[o] = 0;
    return out;
}

size_t cp_file_read(void *buf, size_t size, size_t count, void *vf)
{
    struct cp_file *f = vf;
    size_t want = size * count, got = 0;
    if (!f || !want) return 0;
    f->bom_checked = 1;
    while (got < want && file_fill(f))
    {
        size_t k = f->len - f->pos;
        if (k > want - got) k = want - got;
        memcpy((char *)buf + got, f->buf + f->pos, k);
        f->pos += k;
        got += k;
    }
    return got / size;
}

int *cp_errno(void)
{
    return &errno;
}

/* ------------------------------------------------------------------ sizes and mappings */

DWORD WINAPI GetFileSize(HANDLE h, LPDWORD high)
{
    struct stat st;
    int fd = cp_handle_fd(h);
    if (fd < 0 || fstat(fd, &st)) { SetLastError(ERROR_INVALID_HANDLE); return INVALID_FILE_SIZE; }
    if (high) *high = (DWORD)((ULONGLONG)st.st_size >> 32);
    SetLastError(NO_ERROR);
    return (DWORD)st.st_size;
}

HANDLE WINAPI FindFirstFileExW(LPCWSTR spec, FINDEX_INFO_LEVELS level, LPVOID data, FINDEX_SEARCH_OPS op,
                               LPVOID filter, DWORD flags)
{
    (void)level; (void)op; (void)filter; (void)flags; /* the basic search does what these ask */
    return FindFirstFileW(spec, data);
}

/* A file mapping is the file's descriptor; a view is a private read-only mmap of it. */
HANDLE WINAPI CreateFileMappingW(HANDLE file, LPSECURITY_ATTRIBUTES sa, DWORD protect, DWORD size_high,
                                 DWORD size_low, LPCWSTR name)
{
    int fd = cp_handle_fd(file);
    struct cp_handle *h;
    (void)sa; (void)protect; (void)size_high; (void)size_low; (void)name;
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return NULL; }
    h = cp_handle_new(CP_FD);
    h->fd = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    return (HANDLE)h;
}

static struct { void *addr; size_t len; } views[16];

LPVOID WINAPI MapViewOfFile(HANDLE mapping, DWORD access, DWORD off_high, DWORD off_low, SIZE_T size)
{
    int fd = cp_handle_fd(mapping);
    struct stat st;
    off_t off = (off_t)(((ULONGLONG)off_high << 32) | off_low);
    void *p;
    (void)access;
    if (fd < 0 || fstat(fd, &st)) { SetLastError(ERROR_INVALID_HANDLE); return NULL; }
    if (!size) size = (SIZE_T)(st.st_size - off);
    if (!size) size = 1; /* an empty file still maps */
    p = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, off);
    if (p == MAP_FAILED) { cp_set_errno_error(errno); return NULL; }
    for (int i = 0; i < 16; i++) if (!views[i].addr) { views[i].addr = p; views[i].len = size; break; }
    return p;
}

BOOL WINAPI UnmapViewOfFile(LPCVOID addr)
{
    for (int i = 0; i < 16; i++)
        if (views[i].addr == addr)
        {
            munmap(views[i].addr, views[i].len);
            views[i].addr = NULL;
            return TRUE;
        }
    SetLastError(ERROR_INVALID_ADDRESS);
    return FALSE;
}