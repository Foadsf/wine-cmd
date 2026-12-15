/*
 * Internal declarations of the POSIX port layer: the subset of the Win32 API that Wine's
 * programs/cmd uses, implemented over POSIX so the upstream sources run natively.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#ifndef CMDPORT_POSIX_INTERNAL_H
#define CMDPORT_POSIX_INTERNAL_H

#define _GNU_SOURCE 1
#define _DARWIN_C_SOURCE 1
#define _BSD_SOURCE 1
#define _DEFAULT_SOURCE 1

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "cmdport_cpu.h"
#include <windef.h>
#include <winbase.h>
#include <wincon.h>
#include <winnls.h>
#include <winuser.h>
#include <winreg.h>
#include <shellapi.h>
#include <winternl.h>

#define W(s) ((const WCHAR *)u"" s)
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

WCHAR cp_upper(WCHAR c);
WCHAR cp_lower(WCHAR c);
int cp_isalpha(WCHAR c);
int cp_isalpha_drive(WCHAR c);
int wcschr_simple(const WCHAR *s, WCHAR c);
int cp_reap(pid_t pid, int *code);

/* ---- strings (posix_base.c) ---- */
size_t cp_wlen(const WCHAR *s);
WCHAR *cp_wdup(const WCHAR *s);
int cp_wicmp(const WCHAR *a, const WCHAR *b);
int cp_wnicmp(const WCHAR *a, const WCHAR *b, size_t n);
WCHAR cp_wupper(WCHAR c);
WCHAR cp_wlower(WCHAR c);
/* UTF-16 -> UTF-8, malloc'ed; len < 0 means NUL-terminated. */
char *cp_to_utf8(const WCHAR *s, int len);
/* UTF-8 -> UTF-16, malloc'ed, NUL-terminated; *outlen gets the length without NUL. */
WCHAR *cp_from_utf8(const char *s, int len, size_t *outlen);
size_t cp_utf8_to_utf16(const char *s, size_t n, WCHAR *out, size_t outmax, size_t *consumed);

/* ---- errors ---- */
void cp_set_errno_error(int err);
DWORD cp_errno_to_win32(int err);

/* ---- paths (posix_path.c) ---- */
/* Windows path (any form, relative to the current directory) -> malloc'ed POSIX path.
 * Missing components are matched case-insensitively. Returns NULL for an unmapped drive. */
char *cp_unix_path(const WCHAR *path);
/* POSIX path -> malloc'ed Windows path on a mapped drive. */
WCHAR *cp_dos_path(const char *path);
/* Full Windows path of path (GetFullPathNameW semantics), malloc'ed. */
WCHAR *cp_full_path(const WCHAR *path);
/* Device name of a path ("NUL", "CON", ...) or NULL. */
const char *cp_device(const WCHAR *path);
void cp_path_init(void);
WCHAR *cp_unix_pathlist_to_dos(const char *list);
char *cp_dos_pathlist_to_unix(const WCHAR *list);

/* ---- handles (posix_file.c) ---- */
enum cp_kind { CP_FD, CP_PROCESS, CP_THREAD, CP_EVENT, CP_FIND };

struct cp_handle
{
    enum cp_kind kind;
    int fd;
    int console;          /* fd is a terminal */
    DWORD console_mode;
    /* process */
    pid_t pid;
    int exited;
    DWORD exit_code;
    /* event: a pipe that holds one byte while signaled */
    int ev_r, ev_w;
    BOOL manual;
    /* find */
    void *find;
};

struct cp_handle *cp_handle_new(enum cp_kind kind);
struct cp_handle *cp_handle_get(HANDLE h);
HANDLE cp_fd_handle(int fd);
int cp_handle_fd(HANDLE h);
void cp_std_init(void);
HANDLE cp_std(int which);

/* ---- file system helpers ---- */
void cp_stat_to_find(const char *name, const struct stat *st, const char *full, WIN32_FIND_DATAW *data);
DWORD cp_stat_attributes(const char *full, const char *name, const struct stat *st);
void cp_time_to_filetime(time_t sec, long nsec, FILETIME *ft);
int cp_find_matches(const WCHAR *pattern, const WCHAR *name);
int cp_is_executable(const char *path);

/* ---- environment (posix_base.c) ---- */
void cp_env_init(char **envp);
char **cp_env_build_unix(const WCHAR *block);

/* ---- console (posix_console.c) ---- */
void cp_console_init(void);
void cp_console_restore(void);
BOOL cp_console_write(int fd, const WCHAR *buf, DWORD len);
void cp_console_note_output(const char *buf, size_t len);

/* ---- process (posix_process.c) ---- */
int cp_wait_children(void);
void cp_process_init(const char *argv0);
const char *cp_self_exe(void);
extern const char *const cp_applet_names[];
const char *cp_applet(const WCHAR *path);
extern WCHAR *cp_command_line;
void cp_status_init(void);
void cp_status_report(DWORD code);

#endif
