/*
 * POSIX port layer: processes, events, waiting, and shell execution.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include "posix_internal.h"

#include <poll.h>
#include <sys/wait.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__) || defined(__DragonFly__)
#include <sys/sysctl.h>
#endif

extern char **environ;

static char self_exe[PATH_MAX];
static struct stat self_stat;
static int chld_pipe[2] = { -1, -1 };

static void on_sigchld(int sig)
{
    char c = 'x';
    int e = errno;
    (void)sig;
    if (chld_pipe[1] >= 0) { ssize_t r = write(chld_pipe[1], &c, 1); (void)r; }
    errno = e;
}

const char *cp_self_exe(void) { return self_exe; }

void cp_process_init(const char *argv0)
{
    char buf[PATH_MAX];
    ssize_t n = -1;
#if defined(__linux__)
    n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
#elif defined(__APPLE__)
    uint32_t sz = sizeof(buf);
    if (!_NSGetExecutablePath(buf, &sz) && realpath(buf, self_exe)) n = (ssize_t)strlen(self_exe), strcpy(buf, self_exe);
#elif defined(__FreeBSD__) || defined(__DragonFly__)
    {
        int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1 };
        size_t sz = sizeof(buf);
        if (!sysctl(mib, 4, buf, &sz, NULL, 0)) n = (ssize_t)strlen(buf);
        else n = readlink("/proc/curproc/file", buf, sizeof(buf) - 1);
    }
#elif defined(__NetBSD__)
    n = readlink("/proc/curproc/exe", buf, sizeof(buf) - 1);
#endif
    if (n > 0) { buf[n] = 0; strcpy(self_exe, buf); }
    else if (strchr(argv0, '/') && realpath(argv0, buf)) strcpy(self_exe, buf);
    else
    {
        /* Search PATH for argv[0]. */
        const char *path = getenv("PATH");
        strcpy(self_exe, argv0);
        if (path)
        {
            char *copy = strdup(path), *save = NULL;
            for (char *d = strtok_r(copy, ":", &save); d; d = strtok_r(NULL, ":", &save))
            {
                snprintf(buf, sizeof(buf), "%s/%s", d, argv0);
                if (!access(buf, X_OK)) { if (!realpath(buf, self_exe)) strcpy(self_exe, buf); break; }
            }
            free(copy);
        }
    }
    stat(self_exe, &self_stat);

    if (!pipe(chld_pipe))
    {
        fcntl(chld_pipe[0], F_SETFD, FD_CLOEXEC);
        fcntl(chld_pipe[1], F_SETFD, FD_CLOEXEC);
        fcntl(chld_pipe[0], F_SETFL, O_NONBLOCK);
        fcntl(chld_pipe[1], F_SETFL, O_NONBLOCK);
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_sigchld;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
        sigaction(SIGCHLD, &sa, NULL);
    }
}

static int is_self(const char *path)
{
    struct stat st;
    return !stat(path, &st) && st.st_dev == self_stat.st_dev && st.st_ino == self_stat.st_ino;
}

/* CommandLineToArgvW rules. */
static char **split_cmdline(const WCHAR *cmd, int *argc_out)
{
    size_t n = cp_wlen(cmd), argc = 0, cap = 8;
    char **argv = malloc(cap * sizeof(char *));
    WCHAR *arg = malloc((n + 1) * sizeof(WCHAR));
    const WCHAR *p = cmd;
    int first = 1;
    while (*p)
    {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        size_t o = 0;
        int inq = 0;
        if (first)
        {
            /* argv[0]: quotes toggle, no backslash processing. */
            while (*p && (inq || (*p != ' ' && *p != '\t')))
            {
                if (*p == '"') inq = !inq;
                else arg[o++] = *p;
                p++;
            }
            first = 0;
        }
        else
        {
            while (*p && (inq || (*p != ' ' && *p != '\t')))
            {
                size_t bs = 0;
                while (*p == '\\') { bs++; p++; }
                if (*p == '"')
                {
                    for (size_t k = 0; k < bs / 2; k++) arg[o++] = '\\';
                    if (bs % 2) { arg[o++] = '"'; p++; }
                    else
                    {
                        if (inq && p[1] == '"') { arg[o++] = '"'; p++; }
                        else inq = !inq;
                        p++;
                    }
                }
                else
                {
                    for (size_t k = 0; k < bs; k++) arg[o++] = '\\';
                    if (*p && (inq || (*p != ' ' && *p != '\t'))) arg[o++] = *p++;
                }
            }
        }
        if (argc + 2 >= cap) { cap *= 2; argv = realloc(argv, cap * sizeof(char *)); }
        argv[argc++] = cp_to_utf8(arg, (int)o);
    }
    argv[argc] = NULL;
    free(arg);
    *argc_out = (int)argc;
    return argv;
}

static void free_strv(char **v)
{
    if (!v) return;
    for (char **p = v; *p; p++) free(*p);
    free(v);
}

static char *find_in_unix_path(const char *name)
{
    const char *path = getenv("PATH");
    char buf[PATH_MAX];
    if (strchr(name, '/')) return strdup(name);
    if (!path) return NULL;
    char *copy = strdup(path), *save = NULL, *found = NULL;
    for (char *d = strtok_r(copy, ":", &save); d && !found; d = strtok_r(NULL, ":", &save))
    {
        snprintf(buf, sizeof(buf), "%s/%s", d, name);
        if (cp_is_executable(buf)) found = strdup(buf);
    }
    free(copy);
    return found;
}

static int fd_or_null(HANDLE h, int def, int write_end)
{
    int fd = h ? cp_handle_fd(h) : -1;
    if (fd >= 0) return fd;
    if (!h && def >= 0) return def;
    return open("/dev/null", write_end ? O_WRONLY : O_RDONLY);
}

/* Spawn: returns the pid, or -1 with the exec errno in *err. */
static pid_t spawn(const char *path, char **argv, char **envp, const char *dir, int fds[3], int *err)
{
    int report[2];
    pid_t pid;
    if (pipe(report)) { *err = errno; return -1; }
    fcntl(report[0], F_SETFD, FD_CLOEXEC);
    fcntl(report[1], F_SETFD, FD_CLOEXEC);
    pid = fork();
    if (pid < 0) { *err = errno; close(report[0]); close(report[1]); return -1; }
    if (!pid)
    {
        int tmp[3];
        sigset_t none;
        for (int i = 0; i < 3; i++) tmp[i] = fcntl(fds[i], F_DUPFD, 10);
        for (int i = 0; i < 3; i++) { dup2(tmp[i], i); close(tmp[i]); }
        signal(SIGINT, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        if (dir && chdir(dir)) { /* run anyway, like CreateProcess with a stale directory */ }
        execve(path, argv, envp);
        int e = errno;
        if (e == ENOEXEC)
        {
            /* A script without "#!": run it with the shell, as POSIX shells do. */
            int argc = 0;
            while (argv[argc]) argc++;
            char **sh = calloc(argc + 3, sizeof(char *));
            sh[0] = (char *)"sh";
            sh[1] = (char *)path;
            for (int i = 1; i < argc; i++) sh[i + 1] = argv[i];
            execve("/bin/sh", sh, envp);
            e = errno;
        }
        ssize_t r = write(report[1], &e, sizeof(e));
        (void)r;
        _exit(127);
    }
    close(report[1]);
    int e = 0;
    ssize_t r;
    do r = read(report[0], &e, sizeof(e)); while (r < 0 && errno == EINTR);
    close(report[0]);
    if (r == sizeof(e))
    {
        int st;
        waitpid(pid, &st, 0);
        *err = e;
        return -1;
    }
    return pid;
}

BOOL WINAPI CreateProcessW(LPCWSTR app, LPWSTR cmdline, LPSECURITY_ATTRIBUTES psa, LPSECURITY_ATTRIBUTES tsa,
                           BOOL inherit, DWORD flags, LPVOID envblock, LPCWSTR curdir,
                           LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi)
{
    char *path = NULL, **argv, **envp, *dir = NULL;
    int argc, fds[3], opened[3] = { 0, 0, 0 }, err = 0;
    const WCHAR *line = cmdline ? cmdline : app;
    (void)psa; (void)tsa; (void)inherit;

    argv = split_cmdline(line, &argc);
    if (!argc) { free_strv(argv); SetLastError(ERROR_FILE_NOT_FOUND); return FALSE; }

    const char *applet = NULL;
    if (app)
    {
        path = cp_unix_path(app);
        if ((applet = cp_applet(app)))
        {
            /* "<system dir>\start.exe" & co.: served by this very binary (applets.c). */
            free(path);
            path = strdup(self_exe);
        }
    }
    else
    {
        WCHAR *w = cp_from_utf8(argv[0], -1, NULL);
        int has_sep = strchr(argv[0], '\\') || strchr(argv[0], '/') || strchr(argv[0], ':');
        if (has_sep && (applet = cp_applet(w))) path = strdup(self_exe);
        else path = has_sep ? cp_unix_path(w) : find_in_unix_path(argv[0]);
        free(w);
    }
    if (!path) { free_strv(argv); SetLastError(ERROR_FILE_NOT_FOUND); return FALSE; }

    struct stat st;
    if (stat(path, &st))
    {
        cp_set_errno_error(errno);
        free(path); free_strv(argv);
        return FALSE;
    }
    if (S_ISDIR(st.st_mode) || (S_ISREG(st.st_mode) && access(path, X_OK)))
    {
        /* Not a program: let the caller fall back to ShellExecute, as for a document. */
        free(path); free_strv(argv);
        SetLastError(ERROR_BAD_EXE_FORMAT);
        return FALSE;
    }

    /* argv[0]: what was typed when it is a bare name, else the host path. */
    if (strchr(argv[0], '\\') || strchr(argv[0], ':') || strchr(argv[0], '/'))
    {
        free(argv[0]);
        argv[0] = strdup(path);
    }

    if (envblock)
    {
        WCHAR *wblock = envblock;
        if (!(flags & CREATE_UNICODE_ENVIRONMENT))
        {
            /* ANSI block: convert. */
            const char *a = envblock;
            size_t total = 0;
            while (a[total] || a[total + 1]) total++;
            wblock = cp_from_utf8(a, (int)total + 2, NULL);
        }
        envp = cp_env_build_unix(wblock);
        if (wblock != envblock) free(wblock);
    }
    else envp = cp_env_build_unix(NULL);

    if (is_self(path))
    {
        /* Our own binary gets the exact command line, as GetCommandLineW expects. */
        char *raw = cp_to_utf8(line, -1);
        size_t n = 0;
        while (envp[n]) n++;
        envp = realloc(envp, (n + 3) * sizeof(char *));
        envp[n] = malloc(strlen(raw) + 32);
        sprintf(envp[n], "WINECMD_CMDLINE=%s", raw);
        n++;
        if (applet)
        {
            envp[n] = malloc(strlen(applet) + 16);
            sprintf(envp[n++], "WINECMD_APPLET=%s", applet);
        }
        envp[n] = NULL;
        free(raw);
    }

    if (curdir) dir = cp_unix_path(curdir);
    else
    {
        WCHAR cwd[MAX_PATH];
        GetCurrentDirectoryW(MAX_PATH, cwd);
        dir = cp_unix_path(cwd);
    }

    HANDLE hs[3] = { NULL, NULL, NULL };
    if (si && (si->dwFlags & STARTF_USESTDHANDLES)) { hs[0] = si->hStdInput; hs[1] = si->hStdOutput; hs[2] = si->hStdError; }
    else { hs[0] = GetStdHandle(STD_INPUT_HANDLE); hs[1] = GetStdHandle(STD_OUTPUT_HANDLE); hs[2] = GetStdHandle(STD_ERROR_HANDLE); }
    for (int i = 0; i < 3; i++)
    {
        int fd = hs[i] ? cp_handle_fd(hs[i]) : -1;
        if (fd < 0) { fd = open("/dev/null", i ? O_WRONLY : O_RDONLY); opened[i] = 1; }
        fds[i] = fd;
    }

    /* A child cmd reports its full 32-bit exit code through a pipe: POSIX keeps only 8 bits. */
    int status_pipe[2] = { -1, -1 };
    if (is_self(path) && !pipe(status_pipe))
    {
        fcntl(status_pipe[0], F_SETFD, FD_CLOEXEC);
        size_t n = 0;
        while (envp[n]) n++;
        envp = realloc(envp, (n + 2) * sizeof(char *));
        envp[n] = malloc(40);
        sprintf(envp[n], "WINECMD_STATUS_FD=%d", status_pipe[1]);
        envp[n + 1] = NULL;
    }

    cp_console_restore();
    pid_t pid = spawn(path, argv, envp, dir, fds, &err);
    if (status_pipe[1] >= 0) close(status_pipe[1]);
    for (int i = 0; i < 3; i++) if (opened[i]) close(fds[i]);
    free(path); free(dir); free_strv(argv); free_strv(envp);
    if (pid < 0)
    {
        if (status_pipe[0] >= 0) close(status_pipe[0]);
        SetLastError(err == EACCES || err == ENOEXEC ? ERROR_BAD_EXE_FORMAT : cp_errno_to_win32(err));
        return FALSE;
    }
    struct cp_handle *ph = cp_handle_new(CP_PROCESS);
    ph->pid = pid;
    ph->fd = status_pipe[0];
    struct cp_handle *th = cp_handle_new(CP_THREAD);
    th->pid = pid;
    pi->hProcess = (HANDLE)ph;
    pi->hThread = (HANDLE)th;
    pi->dwProcessId = (DWORD)pid;
    pi->dwThreadId = (DWORD)pid;
    return TRUE;
}

/* The Wine programs built into this binary (port/src/applets.c). They appear as
 * "<system dir>\<name>.exe" (the directory of this binary, as GetSystemDirectoryW says) unless a
 * real file has that name. */
const char *const cp_applet_names[] = { "start", "attrib", "find", "findstr", "xcopy", "where", "timeout", "fc", "reg", NULL };

const char *cp_applet(const WCHAR *path)
{
    const WCHAR *base = path;
    for (const WCHAR *p = path; *p; p++) if (*p == '\\' || *p == '/') base = p + 1;
    for (int i = 0; cp_applet_names[i]; i++)
    {
        const char *n = cp_applet_names[i];
        size_t k = 0;
        while (n[k] && cp_lower(base[k]) == (WCHAR)n[k]) k++;
        if (n[k] || cp_wicmp(base + k, W(".exe"))) continue;
        /* Only in this binary's directory, and only while no real file takes the name. */
        char *u = cp_unix_path(path), *slash = u ? strrchr(u, '/') : NULL;
        const char *selfslash = strrchr(self_exe, '/');
        int ok = slash && selfslash && (size_t)(slash - u) == (size_t)(selfslash - self_exe) &&
                 !strncmp(u, self_exe, slash - u) && access(u, F_OK);
        free(u);
        return ok ? n : NULL;
    }
    return NULL;
}

static void set_exit(struct cp_handle *h, int status)
{
    h->exited = 1;
    if (WIFEXITED(status)) h->exit_code = (DWORD)WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) h->exit_code = WTERMSIG(status) == SIGINT ? 0xC000013A : 128 + WTERMSIG(status);
    else h->exit_code = 1;
    if (h->kind == CP_PROCESS && h->fd >= 0)
    {
        DWORD full;
        if (WIFEXITED(status) && read(h->fd, &full, sizeof(full)) == sizeof(full)) h->exit_code = full;
        close(h->fd);
        h->fd = -1;
    }
}

/* Child side of the exit-code channel. */
static int status_fd = -1;

void cp_status_init(void)
{
    const char *s = getenv("WINECMD_STATUS_FD");
    if (s)
    {
        status_fd = atoi(s);
        if (fcntl(status_fd, F_GETFD) == -1) status_fd = -1;
        else fcntl(status_fd, F_SETFD, FD_CLOEXEC);
        unsetenv("WINECMD_STATUS_FD");
    }
}

void cp_status_report(DWORD code)
{
    if (status_fd >= 0)
    {
        ssize_t r = write(status_fd, &code, sizeof(code));
        (void)r;
        close(status_fd);
        status_fd = -1;
    }
}

static int poll_process(struct cp_handle *h)
{
    int status;
    if (h->exited) return 1;
    pid_t r = waitpid(h->pid, &status, WNOHANG);
    if (r == h->pid) { set_exit(h, status); return 1; }
    if (r < 0 && errno == ECHILD) { h->exited = 1; return 1; }
    return 0;
}

int cp_reap(pid_t pid, int *code)
{
    int status;
    pid_t r;
    do r = waitpid(pid, &status, 0); while (r < 0 && errno == EINTR);
    if (r == pid && code) *code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    return 0;
}

static int event_signaled(struct cp_handle *h)
{
    struct pollfd p = { h->ev_r, POLLIN, 0 };
    return poll(&p, 1, 0) > 0;
}

HANDLE WINAPI CreateEventW(LPSECURITY_ATTRIBUTES sa, BOOL manual, BOOL initial, LPCWSTR name)
{
    int fds[2];
    struct cp_handle *h;
    (void)sa; (void)name;
    if (pipe(fds)) { cp_set_errno_error(errno); return NULL; }
    for (int i = 0; i < 2; i++)
    {
        fcntl(fds[i], F_SETFD, FD_CLOEXEC);
        fcntl(fds[i], F_SETFL, O_NONBLOCK);
    }
    h = cp_handle_new(CP_EVENT);
    h->ev_r = fds[0];
    h->ev_w = fds[1];
    h->manual = manual;
    if (initial) SetEvent((HANDLE)h);
    return (HANDLE)h;
}

BOOL WINAPI SetEvent(HANDLE handle)
{
    struct cp_handle *h = cp_handle_get(handle);
    char c = 1;
    if (!h || h->kind != CP_EVENT) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (!event_signaled(h)) { ssize_t r = write(h->ev_w, &c, 1); (void)r; }
    return TRUE;
}

BOOL WINAPI ResetEvent(HANDLE handle)
{
    struct cp_handle *h = cp_handle_get(handle);
    char buf[16];
    if (!h || h->kind != CP_EVENT) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    while (read(h->ev_r, buf, sizeof(buf)) > 0) {}
    return TRUE;
}

static int object_ready(struct cp_handle *h, int consume)
{
    switch (h->kind)
    {
    case CP_PROCESS:
    case CP_THREAD:
        return poll_process(h);
    case CP_EVENT:
        if (!event_signaled(h)) return 0;
        if (consume && !h->manual) { char c; ssize_t r = read(h->ev_r, &c, 1); (void)r; }
        return 1;
    case CP_FD:
    {
        struct pollfd p = { h->fd, POLLIN, 0 };
        return poll(&p, 1, 0) > 0;
    }
    default:
        return 1;
    }
}

DWORD WINAPI WaitForMultipleObjects(DWORD count, const HANDLE *handles, BOOL all, DWORD timeout)
{
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (;;)
    {
        DWORD ready = 0, first = WAIT_TIMEOUT;
        for (DWORD i = 0; i < count; i++)
        {
            struct cp_handle *h = cp_handle_get(handles[i]);
            if (!h) { SetLastError(ERROR_INVALID_HANDLE); return WAIT_FAILED; }
            if (object_ready(h, 0))
            {
                ready++;
                if (first == WAIT_TIMEOUT) first = i;
            }
        }
        if ((all && ready == count) || (!all && ready))
        {
            DWORD idx = all ? 0 : first;
            struct cp_handle *h = cp_handle_get(handles[idx]);
            object_ready(h, 1);
            return WAIT_OBJECT_0 + idx;
        }
        int wait_ms = -1;
        if (timeout != INFINITE)
        {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            long elapsed = (now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000;
            if (elapsed >= (long)timeout) return WAIT_TIMEOUT;
            wait_ms = (int)(timeout - elapsed);
        }
        struct pollfd pfd[MAXIMUM_WAIT_OBJECTS + 1];
        int n = 0, has_process = 0;
        for (DWORD i = 0; i < count && n < MAXIMUM_WAIT_OBJECTS; i++)
        {
            struct cp_handle *h = cp_handle_get(handles[i]);
            if (h->kind == CP_EVENT) { pfd[n].fd = h->ev_r; pfd[n].events = POLLIN; n++; }
            else if (h->kind == CP_FD) { pfd[n].fd = h->fd; pfd[n].events = POLLIN; n++; }
            else has_process = 1;
        }
        if (has_process)
        {
            if (chld_pipe[0] >= 0) { pfd[n].fd = chld_pipe[0]; pfd[n].events = POLLIN; n++; }
            /* Belt and braces against a lost SIGCHLD. */
            if (wait_ms < 0 || wait_ms > 200) wait_ms = 200;
        }
        int r = poll(pfd, n, wait_ms);
        if (r > 0 && has_process && chld_pipe[0] >= 0)
        {
            char buf[64];
            while (read(chld_pipe[0], buf, sizeof(buf)) > 0) {}
        }
    }
}

DWORD WINAPI WaitForSingleObject(HANDLE h, DWORD timeout)
{
    return WaitForMultipleObjects(1, &h, TRUE, timeout);
}

BOOL WINAPI GetExitCodeProcess(HANDLE handle, LPDWORD code)
{
    struct cp_handle *h = cp_handle_get(handle);
    if (!h || (h->kind != CP_PROCESS && h->kind != CP_THREAD)) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    *code = poll_process(h) ? h->exit_code : STILL_ACTIVE;
    return TRUE;
}

BOOL WINAPI TerminateProcess(HANDLE handle, UINT code)
{
    struct cp_handle *h = cp_handle_get(handle);
    if (!h || h->kind != CP_PROCESS) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (!h->exited)
    {
        kill(h->pid, SIGTERM);
        h->exit_code = code;
    }
    return TRUE;
}

/* ------------------------------------------------------------------ shell */

static const char *opener(void)
{
#if defined(__APPLE__)
    return "/usr/bin/open";
#else
    static char *found;
    if (!found) found = find_in_unix_path("xdg-open");
    return found;
#endif
}

BOOL WINAPI ShellExecuteExW(SHELLEXECUTEINFOW *sei)
{
    const char *open_cmd = opener();
    char *target, *argv[3];
    int fds[3], err = 0;
    pid_t pid;
    int is_url = 0;
    for (const WCHAR *p = sei->lpFile; *p && *p != '\\' && *p != '/'; p++)
        if (*p == ':' && p - sei->lpFile > 1) { is_url = 1; break; }
    target = is_url ? cp_to_utf8(sei->lpFile, -1) : cp_unix_path(sei->lpFile);
    struct stat st;
    if (target && !is_url && !stat(target, &st) && S_ISREG(st.st_mode))
    {
        /* Programs and batch files run the way Windows' shell runs them: directly, or "cmd /c". */
        const WCHAR *dot = NULL;
        for (const WCHAR *p = sei->lpFile; *p; p++)
            if (*p == '.') dot = p; else if (*p == '\\' || *p == '/') dot = NULL;
        int batch = dot && (!cp_wicmp(dot, W(".bat")) || !cp_wicmp(dot, W(".cmd")));
        if (batch || !access(target, X_OK))
        {
            const WCHAR *params = sei->lpParameters ? sei->lpParameters : W("");
            WCHAR *self = batch ? cp_dos_path(self_exe) : NULL;
            size_t n = cp_wlen(sei->lpFile) + cp_wlen(params) + (self ? cp_wlen(self) : 0) + 16;
            WCHAR *line = calloc(n, sizeof(WCHAR)), *o = line;
#define CAT(s) do { for (const WCHAR *q_ = (s); *q_; q_++) *o++ = *q_; } while (0)
            if (batch) { CAT(W("\"")); CAT(self); CAT(W("\" /c \"")); }
            CAT(W("\"")); CAT(sei->lpFile); CAT(W("\""));
            if (*params) { CAT(W(" ")); CAT(params); }
            if (batch) CAT(W("\""));
#undef CAT
            STARTUPINFOW si = { sizeof(si) };
            PROCESS_INFORMATION pi;
            BOOL ok = CreateProcessW(batch ? self : sei->lpFile, line, NULL, NULL, TRUE, 0, NULL,
                                     sei->lpDirectory, &si, &pi);
            free(line); free(self); free(target);
            if (!ok)
            {
                sei->hInstApp = (HINSTANCE)SE_ERR_FNF;
                return FALSE;
            }
            sei->hInstApp = (HINSTANCE)42;
            CloseHandle(pi.hThread);
            if (sei->fMask & SEE_MASK_NOCLOSEPROCESS) sei->hProcess = pi.hProcess;
            else { CloseHandle(pi.hProcess); sei->hProcess = NULL; }
            return TRUE;
        }
    }
    if (!target || !open_cmd)
    {
        free(target);
        sei->hInstApp = (HINSTANCE)SE_ERR_NOASSOC;
        SetLastError(ERROR_NO_ASSOCIATION);
        return FALSE;
    }
    argv[0] = (char *)open_cmd;
    argv[1] = target;
    argv[2] = NULL;
    char **envp = cp_env_build_unix(NULL);
    fds[0] = open("/dev/null", O_RDONLY);
    fds[1] = open("/dev/null", O_WRONLY);
    fds[2] = open("/dev/null", O_WRONLY);
    pid = spawn(open_cmd, argv, envp, NULL, fds, &err);
    for (int i = 0; i < 3; i++) close(fds[i]);
    free(target);
    free_strv(envp);
    if (pid < 0)
    {
        sei->hInstApp = (HINSTANCE)SE_ERR_NOASSOC;
        SetLastError(ERROR_NO_ASSOCIATION);
        return FALSE;
    }
    sei->hInstApp = (HINSTANCE)42;
    if (sei->fMask & SEE_MASK_NOCLOSEPROCESS)
    {
        struct cp_handle *ph = cp_handle_new(CP_PROCESS);
        ph->pid = pid;
        sei->hProcess = (HANDLE)ph;
    }
    else sei->hProcess = NULL;
    return TRUE;
}

HINSTANCE WINAPI FindExecutableW(LPCWSTR file, LPCWSTR dir, LPWSTR result)
{
    char *u = cp_unix_path(file);
    (void)dir;
    /* The applets have no file on disk, but are console programs cmd must wait for. */
    if ((u && cp_is_executable(u)) || cp_applet(file))
    {
        size_t l = cp_wlen(file);
        memcpy(result, file, (l + 1) * sizeof(WCHAR));
        free(u);
        return (HINSTANCE)42;
    }
    free(u);
    result[0] = 0;
    return (HINSTANCE)SE_ERR_NOASSOC;
}

DWORD_PTR WINAPI SHGetFileInfoW(LPCWSTR path, DWORD attrs, SHFILEINFOW *info, UINT size, UINT flags)
{
    (void)path; (void)attrs; (void)info; (void)size;
    /* Host programs are console programs: "PE" in the low word, no subsystem version. */
    if (flags & SHGFI_EXETYPE) return 0x4550;
    return 0;
}

/* ------------------------------------------------------------------ used by start.exe */

BOOL WINAPI GetBinaryTypeW(LPCWSTR name, LPDWORD type)
{
    /* Programs CreateProcess runs directly: executable regular files that are not batch files. */
    char *u = name ? cp_unix_path(name) : NULL;
    struct stat st;
    BOOL ok = u && !stat(u, &st) && S_ISREG(st.st_mode) && !access(u, X_OK);
    free(u);
    if (ok)
    {
        const WCHAR *dot = NULL;
        for (const WCHAR *p = name; *p; p++)
            if (*p == '.') dot = p; else if (*p == '\\' || *p == '/') dot = NULL;
        if (dot && (!cp_wicmp(dot, W(".bat")) || !cp_wicmp(dot, W(".cmd")))) ok = FALSE;
    }
    if (!ok) { SetLastError(ERROR_BAD_EXE_FORMAT); return FALSE; }
    if (type) *type = sizeof(void *) == 8 ? SCS_64BIT_BINARY : SCS_32BIT_BINARY;
    return TRUE;
}

BOOL WINAPI InitializeProcThreadAttributeList(struct _PROC_THREAD_ATTRIBUTE_LIST *list, DWORD count, DWORD flags, SIZE_T *size)
{
    (void)list; (void)count; (void)flags;
    if (size) *size = 64;
    return TRUE;
}

BOOL WINAPI UpdateProcThreadAttribute(struct _PROC_THREAD_ATTRIBUTE_LIST *list, DWORD flags, DWORD_PTR attr,
                                      void *value, SIZE_T size, void *prev, SIZE_T *ret)
{
    (void)list; (void)flags; (void)attr; (void)value; (void)size; (void)prev; (void)ret;
    return TRUE;
}

/* Job objects: a child of start /wait keeps running if start itself is killed. */
HANDLE WINAPI CreateJobObjectA(LPSECURITY_ATTRIBUTES sa, LPCSTR name) { (void)sa; (void)name; return NULL; }
BOOL WINAPI SetInformationJobObject(HANDLE job, JOBOBJECTINFOCLASS cls, LPVOID info, DWORD len)
{
    (void)job; (void)cls; (void)info; (void)len;
    return TRUE;
}
BOOL WINAPI AssignProcessToJobObject(HANDLE job, HANDLE process) { (void)job; (void)process; return TRUE; }

DWORD WINAPI GetFinalPathNameByHandleW(HANDLE handle, LPWSTR buf, DWORD size, DWORD flags)
{
    struct cp_handle *h = cp_handle_get(handle);
    char path[PATH_MAX];
    (void)flags;
    if (!h || h->kind != CP_FD) { SetLastError(ERROR_INVALID_HANDLE); return 0; }
#if defined(F_GETPATH)
    if (fcntl(h->fd, F_GETPATH, path) < 0) { cp_set_errno_error(errno); return 0; }
#else
    char link[64];
    snprintf(link, sizeof(link), "/proc/self/fd/%d", h->fd);
    ssize_t n = readlink(link, path, sizeof(path) - 1);
    if (n < 0) { cp_set_errno_error(errno); return 0; }
    path[n] = 0;
#endif
    WCHAR *dos = cp_dos_path(path);
    if (!dos) { SetLastError(ERROR_PATH_NOT_FOUND); return 0; }
    DWORD len = (DWORD)cp_wlen(dos) + 4; /* "\\?\" prefix, as VOLUME_NAME_DOS returns it */
    if (len + 1 > size) { free(dos); return len + 1; }
    buf[0] = buf[1] = buf[3] = '\\'; buf[2] = '?';
    for (DWORD i = 4; i <= len; i++) buf[i] = dos[i - 4];
    free(dos);
    return len;
}