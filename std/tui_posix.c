/*
 * POSIX terminal backend for std/tui.clsp.
 *
 * The screen grid, diffing and ANSI rendering live in clasp.  This file only
 * owns the OS-specific part: termios raw mode, terminal size and key decoding.
 * Compile and link it on POSIX; it is empty on Windows.
 */
#if !defined(_WIN32)

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#define TUI_KEY_EOF   (-1)
#define TUI_KEY_UP    (-2)
#define TUI_KEY_DOWN  (-3)
#define TUI_KEY_LEFT  (-4)
#define TUI_KEY_RIGHT (-5)
#define TUI_KEY_DEL   (-6)
#define TUI_KEY_HOME  (-7)
#define TUI_KEY_END   (-8)
#define TUI_KEY_PGUP  (-9)
#define TUI_KEY_PGDN  (-10)

struct TuiPosixState {
    struct termios saved;
};

static int tui_wait_input(int timeout_ms)
{
    struct pollfd pfd;
    int rc;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;
    do {
        rc = poll(&pfd, 1, timeout_ms);
    } while (rc < 0 && errno == EINTR);
    return rc > 0;
}

static int tui_read_byte(void)
{
    unsigned char b;
    for (;;) {
        ssize_t n = read(STDIN_FILENO, &b, 1);
        if (n == 1) { return (int)b; }
        if (n == 0) { return -1; }
        if (errno == EINTR) { continue; }
        return -1;
    }
}

void *tui_posix_init(void)
{
    struct TuiPosixState *st = (struct TuiPosixState *)calloc(1, sizeof(*st));
    struct termios raw;
    if (st == NULL) { return NULL; }
    if (tcgetattr(STDIN_FILENO, &st->saved) != 0) {
        free(st);
        return NULL;
    }
    raw = st->saved;
    raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= ~(OPOST);
    raw.c_cflag &= ~(CSIZE | PARENB);
    raw.c_cflag |= CS8;
    raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) {
        free(st);
        return NULL;
    }
    return st;
}

void tui_posix_shutdown(void *state)
{
    struct TuiPosixState *st = (struct TuiPosixState *)state;
    if (st == NULL) { return; }
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &st->saved);
    free(st);
}

void tui_posix_measure(void *state, int *rows, int *cols)
{
    struct winsize ws;
    (void)state;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_col > 0) {
        *rows = (int)ws.ws_row;
        *cols = (int)ws.ws_col;
    }
}

int tui_posix_read_key(void *state)
{
    int c;
    (void)state;
    c = tui_read_byte();
    if (c < 0) { return TUI_KEY_EOF; }
    if (c != 27) { return c; }

    /* A bare ESC is the ESC key; a sequence has its next byte ready quickly. */
    if (!tui_wait_input(30)) { return 27; }
    c = tui_read_byte();
    if (c < 0) { return TUI_KEY_EOF; }
    if (c != '[' && c != 'O') { return 27; }

    c = tui_read_byte();
    if (c < 0) { return TUI_KEY_EOF; }
    if (c >= '0' && c <= '9') {
        int value = 0;
        while (c >= '0' && c <= '9') {
            value = value * 10 + (c - '0');
            c = tui_read_byte();
            if (c < 0) { return TUI_KEY_EOF; }
        }
        if (c == '~') {
            switch (value) {
                case 1:
                case 7: return TUI_KEY_HOME;
                case 3: return TUI_KEY_DEL;
                case 4:
                case 8: return TUI_KEY_END;
                case 5: return TUI_KEY_PGUP;
                case 6: return TUI_KEY_PGDN;
                default: return 0;
            }
        }
    }

    switch (c) {
        case 'A': return TUI_KEY_UP;
        case 'B': return TUI_KEY_DOWN;
        case 'C': return TUI_KEY_RIGHT;
        case 'D': return TUI_KEY_LEFT;
        case 'H': return TUI_KEY_HOME;
        case 'F': return TUI_KEY_END;
        default: return 0;
    }
}

#endif
