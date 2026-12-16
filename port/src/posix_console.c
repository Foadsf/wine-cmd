/*
 * POSIX port layer: the Windows console API on a VT terminal.
 *
 * Output goes to the terminal as UTF-8 with VT escape sequences for colours, cursor moves and
 * clearing. ReadConsoleW is a small line editor in the spirit of conhost (history, cursor keys,
 * Esc, F3, insert/overwrite) that honours the Tab wake-up programs/cmd uses for completion.
 * Ctrl+C handlers run on their own thread, as on Windows.
 *
 * This library is free software; you can redistribute it and/or modify it under the terms of
 * the GNU Lesser General Public License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */
#include "posix_internal.h"

#include <poll.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <termios.h>

static struct termios orig_termios;
static int have_termios;
static int raw_active;

/* Virtual cursor: rows count from the top of an unbounded buffer; `scrolled` is how many lines
 * have scrolled off since the buffer origin, so screen row = y - scrolled. */
static int cur_x, cur_y, scrolled;
static int cursor_known;
static WORD text_attr = 7;

static unsigned char pending[256];
static size_t pending_len;

static int out_fd(HANDLE h)
{
    int fd = cp_handle_fd(h);
    return fd >= 0 && isatty(fd) ? fd : -1;
}

static void term_size(int fd, int *cols, int *rows)
{
    struct winsize ws;
    *cols = 80;
    *rows = 25;
    if (fd >= 0 && !ioctl(fd, TIOCGWINSZ, &ws))
    {
        if (ws.ws_col) *cols = ws.ws_col;
        if (ws.ws_row) *rows = ws.ws_row;
    }
}

static void write_all(int fd, const char *s, size_t n)
{
    while (n)
    {
        ssize_t r = write(fd, s, n);
        if (r < 0) { if (errno == EINTR) continue; return; }
        s += r;
        n -= r;
    }
}

static void write_str(int fd, const char *s) { write_all(fd, s, strlen(s)); }

/* Track how our own output moves the cursor. */
void cp_console_note_output(const char *buf, size_t len)
{
    int cols, rows;
    term_size(1, &cols, &rows);
    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = buf[i];
        if (c == 0x1b)
        {
            /* Skip CSI / OSC sequences. */
            if (i + 1 < len && buf[i + 1] == '[')
            {
                i += 2;
                while (i < len && !((unsigned char)buf[i] >= 0x40 && (unsigned char)buf[i] <= 0x7e)) i++;
            }
            else if (i + 1 < len && buf[i + 1] == ']')
            {
                i += 2;
                while (i < len && buf[i] != 7 && !(buf[i] == 0x1b && i + 1 < len && buf[i + 1] == '\\')) i++;
            }
            continue;
        }
        if ((c & 0xc0) == 0x80) continue; /* UTF-8 continuation */
        if (c == '\r') { cur_x = 0; continue; }
        if (c == '\n')
        {
            cur_x = 0;
            cur_y++;
            if (cur_y - scrolled >= rows) scrolled = cur_y - rows + 1;
            continue;
        }
        if (c == '\b') { if (cur_x) cur_x--; continue; }
        if (c == '\t') { cur_x = (cur_x + 8) & ~7; if (cur_x >= cols) cur_x = cols - 1; continue; }
        if (c == 7 || c < 0x20) continue;
        if (cur_x >= cols)
        {
            cur_x = 0;
            cur_y++;
            if (cur_y - scrolled >= rows) scrolled = cur_y - rows + 1;
        }
        cur_x++;
    }
}

static void console_out(int fd, const char *s, size_t n)
{
    write_all(fd, s, n);
    cp_console_note_output(s, n);
}

static void set_input_raw(int raw)
{
    struct termios t;
    if (!have_termios || raw == raw_active) return;
    t = orig_termios;
    if (raw)
    {
        t.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
        t.c_iflag &= ~(IXON);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
    }
    tcsetattr(0, TCSADRAIN, &t);
    raw_active = raw;
}

static int read_byte(int timeout_ms)
{
    unsigned char c;
    if (pending_len)
    {
        c = pending[0];
        memmove(pending, pending + 1, --pending_len);
        return c;
    }
    if (timeout_ms >= 0)
    {
        struct pollfd p = { 0, POLLIN, 0 };
        int r;
        do r = poll(&p, 1, timeout_ms); while (r < 0 && errno == EINTR);
        if (r <= 0) return -2;
    }
    for (;;)
    {
        ssize_t r = read(0, &c, 1);
        if (r == 1) return c;
        if (r < 0 && errno == EINTR) continue;
        return -1;
    }
}

/* Ask the terminal where the cursor is (DSR). Stray input is kept for later reads. */
static int sync_cursor(void)
{
    int was_raw = raw_active, row = 0, col = 0, ok = 0;
    char resp[32];
    size_t n = 0;
    if (!have_termios || !isatty(1)) return 0;
    set_input_raw(1);
    write_str(1, "\x1b[6n");
    for (;;)
    {
        int c;
        unsigned char ch;
        struct pollfd p = { 0, POLLIN, 0 };
        if (poll(&p, 1, 200) <= 0) break;
        if (read(0, &ch, 1) != 1) break;
        c = ch;
        if (n == 0 && c != 0x1b)
        {
            if (pending_len < sizeof(pending)) pending[pending_len++] = (unsigned char)c;
            continue;
        }
        resp[n++] = (char)c;
        if (c == 'R' || n >= sizeof(resp) - 1) break;
        if (n > 2 && c >= 0x40 && c <= 0x7e)
        {
            /* A key typed ahead (arrow, F-key): not the reply, keep it for the line editor. */
            for (size_t i = 0; i < n && pending_len < sizeof(pending); i++) pending[pending_len++] = (unsigned char)resp[i];
            n = 0;
        }
    }
    resp[n] = 0;
    if (n > 3 && sscanf(resp, "\x1b[%d;%dR", &row, &col) == 2)
    {
        cur_y = scrolled + row - 1;
        cur_x = col - 1;
        cursor_known = 1;
        ok = 1;
    }
    else
    {
        /* No reply (not a terminal emulator, or it timed out): whatever was read is input. */
        for (size_t i = 0; i < n && pending_len < sizeof(pending); i++) pending[pending_len++] = (unsigned char)resp[i];
    }
    if (!was_raw) set_input_raw(0);
    return ok;
}

static void move_to(int fd, int x, int y)
{
    int cols, rows;
    char seq[32];
    term_size(fd, &cols, &rows);
    int row = y - scrolled;
    if (row < 0) row = 0;
    if (row >= rows) row = rows - 1;
    snprintf(seq, sizeof(seq), "\x1b[%d;%dH", row + 1, x + 1);
    write_str(fd, seq);
    cur_x = x;
    cur_y = scrolled + row;
}

/* ------------------------------------------------------------------ Ctrl+C */

static PHANDLER_ROUTINE handlers[16];
static int handler_count;
static int ctrl_pipe[2] = { -1, -1 };

static void on_sigint(int sig)
{
    char c = 'c';
    (void)sig;
    if (ctrl_pipe[1] >= 0) { ssize_t r = write(ctrl_pipe[1], &c, 1); (void)r; }
}

static void *ctrl_thread(void *arg)
{
    char c;
    (void)arg;
    for (;;)
    {
        ssize_t r = read(ctrl_pipe[0], &c, 1);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return NULL;
        BOOL handled = FALSE;
        for (int i = handler_count - 1; i >= 0 && !handled; i--)
            if (handlers[i]) handled = handlers[i](CTRL_C_EVENT);
        if (!handled) { cp_console_restore(); _exit(130); }
    }
}

BOOL WINAPI SetConsoleCtrlHandler(PHANDLER_ROUTINE func, BOOL add)
{
    static int started;
    if (!func) return TRUE;
    if (add)
    {
        if (handler_count < (int)ARRAY_SIZE(handlers)) handlers[handler_count++] = func;
    }
    else
    {
        for (int i = 0; i < handler_count; i++)
            if (handlers[i] == func) { memmove(handlers + i, handlers + i + 1, (handler_count - i - 1) * sizeof(*handlers)); handler_count--; break; }
    }
    if (!started)
    {
        pthread_t t;
        struct sigaction sa;
        if (pipe(ctrl_pipe)) return FALSE;
        fcntl(ctrl_pipe[0], F_SETFD, FD_CLOEXEC);
        fcntl(ctrl_pipe[1], F_SETFD, FD_CLOEXEC);
        pthread_create(&t, NULL, ctrl_thread, NULL);
        pthread_detach(t);
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_sigint;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;
        sigaction(SIGINT, &sa, NULL);
        started = 1;
    }
    return TRUE;
}

/* ------------------------------------------------------------------ setup */

void cp_console_init(void)
{
    signal(SIGPIPE, SIG_IGN);
    if (isatty(0) && !tcgetattr(0, &orig_termios)) have_termios = 1;
}

void cp_console_restore(void)
{
    if (have_termios && raw_active)
    {
        tcsetattr(0, TCSADRAIN, &orig_termios);
        raw_active = 0;
    }
    if (isatty(1) && text_attr != 7) write_str(1, "\x1b[0m");
}

/* ------------------------------------------------------------------ output */

BOOL cp_console_write(int fd, const WCHAR *buf, DWORD len)
{
    char *u = cp_to_utf8(buf, (int)len);
    console_out(fd, u, strlen(u));
    free(u);
    return TRUE;
}

BOOL WINAPI WriteConsoleW(HANDLE h, const void *buf, DWORD len, LPDWORD written, void *reserved)
{
    int fd = out_fd(h);
    (void)reserved;
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    cp_console_write(fd, buf, len);
    if (written) *written = len;
    return TRUE;
}

BOOL WINAPI GetConsoleMode(HANDLE h, LPDWORD mode)
{
    struct cp_handle *c = cp_handle_get(h);
    if (!c || c->kind != CP_FD || !isatty(c->fd)) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (mode) *mode = c->console_mode;
    return TRUE;
}

BOOL WINAPI SetConsoleMode(HANDLE h, DWORD mode)
{
    struct cp_handle *c = cp_handle_get(h);
    if (!c || c->kind != CP_FD || !isatty(c->fd)) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    c->console_mode = mode;
    if (c->fd == 0 || (have_termios && c->fd != 1 && c->fd != 2 && !(mode & ENABLE_PROCESSED_OUTPUT)))
        set_input_raw(!(mode & ENABLE_LINE_INPUT));
    return TRUE;
}

BOOL WINAPI VerifyConsoleIoHandle(HANDLE h)
{
    struct cp_handle *c = cp_handle_get(h);
    return c && c->kind == CP_FD && isatty(c->fd);
}

UINT WINAPI GetConsoleOutputCP(void) { return CP_UTF8; }
UINT WINAPI GetConsoleCP(void) { return CP_UTF8; }

BOOL WINAPI GetConsoleScreenBufferInfo(HANDLE h, LPCONSOLE_SCREEN_BUFFER_INFO info)
{
    int fd = out_fd(h), cols, rows;
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    term_size(fd, &cols, &rows);
    if (isatty(0)) sync_cursor();
    if (cur_x >= cols) cur_x = cols - 1;
    info->dwSize.X = (SHORT)cols;
    info->dwSize.Y = (SHORT)(scrolled + rows > 32000 ? 32000 : scrolled + rows);
    info->dwCursorPosition.X = (SHORT)cur_x;
    info->dwCursorPosition.Y = (SHORT)(cur_y > 32000 ? 32000 : cur_y);
    info->wAttributes = text_attr;
    info->srWindow.Left = 0;
    info->srWindow.Right = (SHORT)(cols - 1);
    info->srWindow.Top = (SHORT)scrolled;
    info->srWindow.Bottom = (SHORT)(scrolled + rows - 1);
    info->dwMaximumWindowSize.X = (SHORT)cols;
    info->dwMaximumWindowSize.Y = (SHORT)rows;
    return TRUE;
}

BOOL WINAPI SetConsoleCursorPosition(HANDLE h, COORD pos)
{
    int fd = out_fd(h);
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    move_to(fd, pos.X, pos.Y);
    return TRUE;
}

static int cursor_visible = 1;

BOOL WINAPI GetConsoleCursorInfo(HANDLE h, LPCONSOLE_CURSOR_INFO info)
{
    if (out_fd(h) < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    info->dwSize = 25;
    info->bVisible = cursor_visible;
    return TRUE;
}

BOOL WINAPI SetConsoleCursorInfo(HANDLE h, LPCONSOLE_CURSOR_INFO info)
{
    int fd = out_fd(h);
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (!!info->bVisible != cursor_visible)
    {
        cursor_visible = !!info->bVisible;
        write_str(fd, cursor_visible ? "\x1b[?25h" : "\x1b[?25l");
    }
    return TRUE;
}

static void emit_attr(int fd, WORD attr)
{
    static const int map[8] = { 0, 4, 2, 6, 1, 5, 3, 7 }; /* Windows BGR -> ANSI RGB index */
    char seq[48];
    if (attr == 7)
    {
        write_str(fd, "\x1b[0m");
        return;
    }
    int fg = map[attr & 7], bg = map[(attr >> 4) & 7];
    snprintf(seq, sizeof(seq), "\x1b[0;%d;%dm", (attr & FOREGROUND_INTENSITY) ? 90 + fg : 30 + fg,
             (attr & BACKGROUND_INTENSITY) ? 100 + bg : 40 + bg);
    write_str(fd, seq);
}

BOOL WINAPI SetConsoleTextAttribute(HANDLE h, WORD attr)
{
    int fd = out_fd(h);
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    text_attr = attr;
    emit_attr(fd, attr);
    return TRUE;
}

BOOL WINAPI FillConsoleOutputAttribute(HANDLE h, WORD attr, DWORD len, COORD coord, LPDWORD written)
{
    int fd = out_fd(h), cols, rows;
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    term_size(fd, &cols, &rows);
    /* A whole-screen fill is COLOR or CLS: make it the current colour and repaint. */
    if (coord.X == 0 && coord.Y <= scrolled && len >= (DWORD)(cols * rows))
    {
        text_attr = attr;
        emit_attr(fd, attr);
    }
    if (written) *written = len;
    return TRUE;
}

BOOL WINAPI FillConsoleOutputCharacterW(HANDLE h, WCHAR ch, DWORD len, COORD coord, LPDWORD written)
{
    int fd = out_fd(h), cols, rows;
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    term_size(fd, &cols, &rows);
    if (coord.X == 0 && coord.Y <= scrolled && len >= (DWORD)(cols * rows))
    {
        /* CLS */
        emit_attr(fd, text_attr);
        write_str(fd, "\x1b[2J\x1b[3J\x1b[H");
        cur_x = cur_y = scrolled = 0;
    }
    else
    {
        int sx = cur_x, sy = cur_y;
        move_to(fd, coord.X, coord.Y);
        char *line = malloc(len + 1);
        char c = (ch < 0x80 && ch >= 0x20) ? (char)ch : ' ';
        memset(line, c, len);
        console_out(fd, line, len);
        free(line);
        move_to(fd, sx, sy);
    }
    if (written) *written = len;
    return TRUE;
}

BOOL WINAPI SetConsoleTitleW(LPCWSTR title)
{
    if (!isatty(1)) return TRUE;
    char *u = cp_to_utf8(title, -1);
    write_str(1, "\x1b]0;");
    write_str(1, u);
    write_str(1, "\x07");
    free(u);
    return TRUE;
}

/* ------------------------------------------------------------------ input */

BOOL WINAPI FlushConsoleInputBuffer(HANDLE h)
{
    int fd = cp_handle_fd(h);
    pending_len = 0;
    if (fd >= 0 && isatty(fd)) tcflush(fd, TCIFLUSH);
    return TRUE;
}

BOOL WINAPI GetNumberOfConsoleInputEvents(HANDLE h, LPDWORD count)
{
    int fd = cp_handle_fd(h);
    struct pollfd p = { fd, POLLIN, 0 };
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    *count = (pending_len || poll(&p, 1, 0) > 0) ? 1 : 0;
    return TRUE;
}

BOOL WINAPI ReadConsoleInputA(HANDLE h, PINPUT_RECORD rec, DWORD n, LPDWORD count)
{
    int fd = cp_handle_fd(h), was_raw = raw_active, c;
    if (fd < 0 || !n) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    set_input_raw(1);
    c = read_byte(-1);
    if (!was_raw) set_input_raw(0);
    if (c < 0) { *count = 0; return FALSE; }
    memset(rec, 0, sizeof(*rec));
    rec->EventType = KEY_EVENT;
    rec->Event.KeyEvent.bKeyDown = TRUE;
    rec->Event.KeyEvent.wRepeatCount = 1;
    rec->Event.KeyEvent.uChar.AsciiChar = (CHAR)c;
    rec->Event.KeyEvent.wVirtualKeyCode = (c >= 'a' && c <= 'z') ? c - 32 : c;
    *count = 1;
    return TRUE;
}

/* Line editor state */
#define HISTORY_MAX 50
static WCHAR *history[HISTORY_MAX];
static int history_count;

static int disp_width(const WCHAR *s, int n)
{
    int w = 0;
    for (int i = 0; i < n; i++)
    {
        if (s[i] >= 0xdc00 && s[i] < 0xe000) continue;
        w += (s[i] == '\t') ? 1 : 1;
    }
    return w;
}

static void advance(int *x, int *y, int n, int cols)
{
    int lin = *y * cols + *x + n;
    *y = lin / cols;
    *x = lin % cols;
}

static void redraw(int fd, int sx, int sy, const WCHAR *buf, int len, int pos)
{
    int cols, rows;
    term_size(fd, &cols, &rows);
    move_to(fd, sx, sy);
    char *u = cp_to_utf8(buf, len);
    console_out(fd, u, strlen(u));
    free(u);
    /* At the exact end of a row the terminal defers the wrap: force it so the cursor math holds. */
    if (len && cur_x >= cols) console_out(fd, " \r", 2);
    write_str(fd, "\x1b[J");
    int x = sx, y = sy;
    advance(&x, &y, disp_width(buf, pos), cols);
    move_to(fd, x, y);
}

static BOOL line_editor(int fd_in, WCHAR *buf, DWORD size, LPDWORD read_count, LPCONSOLE_READCONSOLE_CONTROL ctrl)
{
    int out = isatty(1) ? 1 : (isatty(2) ? 2 : -1);
    int len = 0, pos = 0, hist = history_count, insert = 1, cols, rows;
    int sx, sy;
    (void)fd_in;

    if (ctrl && ctrl->nInitialChars && ctrl->nInitialChars < size) len = pos = (int)ctrl->nInitialChars;
    if (!cursor_known) sync_cursor();
    term_size(out, &cols, &rows);
    /* The initial characters were written just before: the line starts that many cells back. */
    sx = cur_x;
    sy = cur_y;
    {
        int lin = sy * cols + sx - disp_width(buf, len);
        if (lin < 0) lin = 0;
        sy = lin / cols;
        sx = lin % cols;
    }

    set_input_raw(1);
    for (;;)
    {
        int c = read_byte(-1);
        if (c < 0)
        {
            set_input_raw(0);
            *read_count = 0;
            return TRUE; /* end of input */
        }
        if (c == '\r' || c == '\n')
        {
            redraw(out, sx, sy, buf, len, len);
            console_out(out, "\r\n", 2);
            if (len)
            {
                if (!history_count || cp_wlen(history[history_count - 1]) != (size_t)len ||
                    memcmp(history[history_count - 1], buf, len * sizeof(WCHAR)))
                {
                    if (history_count == HISTORY_MAX) { free(history[0]); memmove(history, history + 1, (HISTORY_MAX - 1) * sizeof(*history)); history_count--; }
                    WCHAR *h = malloc((len + 1) * sizeof(WCHAR));
                    memcpy(h, buf, len * sizeof(WCHAR));
                    h[len] = 0;
                    history[history_count++] = h;
                }
            }
            if ((DWORD)len + 2 <= size) { buf[len++] = '\r'; buf[len++] = '\n'; }
            set_input_raw(0);
            *read_count = len;
            return TRUE;
        }
        if (c == 3)
        {
            /* Ctrl+C at the prompt abandons the line. */
            console_out(out, "^C\r\n", 4);
            set_input_raw(0);
            buf[0] = '\r';
            buf[1] = '\n';
            *read_count = 2;
            return TRUE;
        }
        if (c == '\t' && ctrl && (ctrl->dwCtrlWakeupMask & (1u << '\t')))
        {
            if ((DWORD)len + 1 < size)
            {
                memmove(buf + pos + 1, buf + pos, (len - pos) * sizeof(WCHAR));
                buf[pos] = '\t';
                len++;
            }
            set_input_raw(0);
            *read_count = len;
            return TRUE;
        }
        if (c == 0x7f || c == 8)
        {
            if (pos > 0)
            {
                memmove(buf + pos - 1, buf + pos, (len - pos) * sizeof(WCHAR));
                pos--; len--;
            }
        }
        else if (c == 0x1b)
        {
            int c2 = read_byte(40);
            if (c2 == -2 || c2 == 0x1b)
            {
                len = pos = 0; /* Esc clears the line */
                if (c2 == 0x1b && pending_len < sizeof(pending)) pending[pending_len++] = 0x1b;
            }
            else if (c2 == '[' || c2 == 'O')
            {
                char seq[16];
                int n = 0, k;
                while ((k = read_byte(40)) >= 0 && n < 15)
                {
                    seq[n++] = (char)k;
                    if (k >= 0x40 && k <= 0x7e) break;
                }
                seq[n] = 0;
                char fin = n ? seq[n - 1] : 0;
                int ctrlmod = strstr(seq, ";5") != NULL;
                if (fin == 'A' || fin == 'B')
                {
                    if (history_count)
                    {
                        if (fin == 'A' && hist > 0) hist--;
                        else if (fin == 'B' && hist < history_count) hist++;
                        if (hist < history_count)
                        {
                            len = (int)cp_wlen(history[hist]);
                            if ((DWORD)len >= size) len = size - 1;
                            memcpy(buf, history[hist], len * sizeof(WCHAR));
                        }
                        else len = 0;
                        pos = len;
                    }
                }
                else if (fin == 'C')
                {
                    if (ctrlmod) { while (pos < len && buf[pos] != ' ') pos++; while (pos < len && buf[pos] == ' ') pos++; }
                    else if (pos < len) pos++;
                }
                else if (fin == 'D')
                {
                    if (ctrlmod) { while (pos > 0 && buf[pos - 1] == ' ') pos--; while (pos > 0 && buf[pos - 1] != ' ') pos--; }
                    else if (pos > 0) pos--;
                }
                else if (fin == 'H' || !strcmp(seq, "1~") || !strcmp(seq, "7~")) pos = 0;
                else if (fin == 'F' || !strcmp(seq, "4~") || !strcmp(seq, "8~")) pos = len;
                else if (!strcmp(seq, "3~"))
                {
                    if (pos < len) { memmove(buf + pos, buf + pos + 1, (len - pos - 1) * sizeof(WCHAR)); len--; }
                }
                else if (!strcmp(seq, "2~")) insert = !insert;
                else if (fin == 'R' || !strcmp(seq, "13~"))
                {
                    /* F3: complete from the previous command */
                    if (history_count)
                    {
                        const WCHAR *last = history[history_count - 1];
                        int ll = (int)cp_wlen(last);
                        while (pos < ll && (DWORD)pos + 1 < size) { buf[pos] = last[pos]; pos++; if (pos > len) len = pos; }
                    }
                }
            }
        }
        else if (c >= 0x20 || c == '\t')
        {
            unsigned char seq[4] = { (unsigned char)c };
            int need = (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : 0, k = 1;
            for (; k <= need; k++)
            {
                int b = read_byte(100);
                if (b < 0) break;
                seq[k] = (unsigned char)b;
            }
            WCHAR w[2];
            size_t m = cp_utf8_to_utf16((const char *)seq, k, w, 2, NULL);
            for (size_t j = 0; j < m; j++)
            {
                if (insert || pos >= len)
                {
                    if ((DWORD)len + 3 >= size) break;
                    memmove(buf + pos + 1, buf + pos, (len - pos) * sizeof(WCHAR));
                    len++;
                }
                buf[pos++] = w[j];
            }
        }
        redraw(out, sx, sy, buf, len, pos);
        /* If the redraw scrolled the screen, the start row moved with it. */
        if (sy < scrolled) sy = scrolled;
    }
}

BOOL WINAPI ReadConsoleW(HANDLE h, void *buffer, DWORD size, DWORD *read_count, void *vctrl)
{
    LPCONSOLE_READCONSOLE_CONTROL ctrl = vctrl;
    struct cp_handle *c = cp_handle_get(h);
    WCHAR *buf = buffer;
    if (!c || c->kind != CP_FD) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (isatty(c->fd) && c->fd == 0 && have_termios && (c->console_mode & ENABLE_LINE_INPUT) && isatty(1))
        return line_editor(c->fd, buf, size, read_count, ctrl);

    /* Not an interactive terminal: read what is there, as UTF-8. */
    char tmp[4096];
    size_t want = size < sizeof(tmp) ? size : sizeof(tmp), n = 0;
    while (pending_len && n < want) { tmp[n++] = (char)pending[0]; memmove(pending, pending + 1, --pending_len); }
    if (!n)
    {
        ssize_t r;
        do r = read(c->fd, tmp, (c->console_mode & ENABLE_LINE_INPUT) ? want : 1); while (r < 0 && errno == EINTR);
        if (r < 0) { cp_set_errno_error(errno); return FALSE; }
        n = (size_t)r;
    }
    size_t out = cp_utf8_to_utf16(tmp, n, buf, size, NULL);
    *read_count = (DWORD)(out < size ? out : size);
    return TRUE;
}

/* _kbhit (crt.c), for TIMEOUT: has a key been pressed? A terminal stays in raw mode from the first
 * call until exit (cp_console_restore), so a key counts without Enter, as on a Windows console;
 * the key is left for the next reader. */
int cp_kbhit(void)
{
    struct pollfd p = { 0, POLLIN, 0 };
    int r;
    if (!have_termios) return 0;
    set_input_raw(1);
    if (pending_len) return 1;
    do r = poll(&p, 1, 0); while (r < 0 && errno == EINTR);
    return r > 0;
}

BOOL WINAPI WriteConsoleA(HANDLE h, const void *buf, DWORD len, LPDWORD written, void *reserved)
{
    int fd = out_fd(h);
    (void)reserved;
    if (fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    console_out(fd, buf, len); /* the console code page is UTF-8 */
    if (written) *written = len;
    return TRUE;
}