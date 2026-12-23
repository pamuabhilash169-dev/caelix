/* Minimal terminal line editor for the REPL: live syntax highlighting, cursor movement,
 * history (saved in ~/.caelix_history) and the usual Ctrl-key shortcuts. Only used on a real terminal. */
#define _POSIX_C_SOURCE 200809L
#include "caelix.h"
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/select.h>

static struct termios orig_term;
static bool raw_active = false, atexit_set = false;

static void raw_off(void) {
    if (raw_active) { tcsetattr(0, TCSADRAIN, &orig_term); raw_active = false; }
}

static bool raw_on(void) {
    if (tcgetattr(0, &orig_term) != 0) return false;
    struct termios t = orig_term;
    t.c_iflag &= (tcflag_t) ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    t.c_lflag &= (tcflag_t) ~(ECHO | ICANON | IEXTEN | ISIG);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(0, TCSADRAIN, &t) != 0) return false;
    raw_active = true;
    if (!atexit_set) { atexit(raw_off); atexit_set = true; }
    return true;
}

bool edit_available(void) {
    const char *term = getenv("TERM");
    return isatty(0) && isatty(1) && term && strcmp(term, "dumb") != 0;
}

/* ---------------------------------------------------------------- history */
#define HIST_MAX 500
static char *hist[HIST_MAX];
static int nhist = 0;
static bool hist_loaded = false;

static char *hist_path(void) {
    const char *home = getenv("HOME");
    return home && *home ? vy_format("%s/.caelix_history", home) : NULL;
}

static void hist_add_mem(const char *line) {
    if (nhist && !strcmp(hist[nhist - 1], line)) return;
    if (nhist == HIST_MAX) { free(hist[0]); memmove(hist, hist + 1, (HIST_MAX - 1) * sizeof(char *)); nhist--; }
    hist[nhist++] = vy_strdup(line);
}

static void hist_load(void) {
    hist_loaded = true;
    char *p = hist_path();
    if (!p) return;
    FILE *f = fopen(p, "r");
    free(p);
    if (!f) return;
    char buf[4096];
    while (fgets(buf, sizeof buf, f)) {
        buf[strcspn(buf, "\r\n")] = 0;
        if (*buf) hist_add_mem(buf);
    }
    fclose(f);
}

static void hist_remember(const char *line) {
    if (!*line) return;
    bool dup = nhist && !strcmp(hist[nhist - 1], line);
    hist_add_mem(line);
    if (dup) return;
    char *p = hist_path();
    if (!p) return;
    FILE *f = fopen(p, "a");
    free(p);
    if (f) { fprintf(f, "%s\n", line); fclose(f); }
}

/* ---------------------------------------------------------------- editor */
typedef struct { char *buf; size_t len, cap, pos, off; } Ed;

static bool is_cont(unsigned char b) { return (b & 0xC0) == 0x80; }
static size_t prev_char(const Ed *e, size_t p) { if (p) { p--; while (p && is_cont((unsigned char)e->buf[p])) p--; } return p; }
static size_t next_char(const Ed *e, size_t p) { if (p < e->len) { p++; while (p < e->len && is_cont((unsigned char)e->buf[p])) p++; } return p; }
static int cols_between(const Ed *e, size_t a, size_t b) {
    int n = 0;
    for (size_t i = a; i < b; i++) if (!is_cont((unsigned char)e->buf[i])) n++;
    return n;
}

static int term_cols(void) {
    struct winsize ws;
    if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return ws.ws_col;
    return 80;
}

static void refresh(const char *prompt, Ed *e) {
    int plen = (int)strlen(prompt);
    int avail = term_cols() - plen - 1;
    if (avail < 8) avail = 8;
    if (e->pos < e->off) e->off = e->pos;
    while (cols_between(e, e->off, e->pos) >= avail) e->off = next_char(e, e->off);
    size_t end = e->off;
    for (int c = 0; end < e->len && c < avail; c++) end = next_char(e, end);

    unsigned char *cls = vy_malloc(e->len + 1);
    bool blk = false;
    hl_classify(e->buf, e->len, cls, &blk);
    char *text = hl_render(e->buf, cls, e->off, end);
    free(cls);

    bool color = hl_enabled();
    const char *pc = !color ? "" : prompt[0] == '.' ? "\x1b[90m" : "\x1b[1;32m";
    const char *pr = color ? "\x1b[0m" : "";
    int col = plen + cols_between(e, e->off, e->pos);
    printf("\r%s%s%s%s\x1b[K\r", pc, prompt, pr, text);
    if (col > 0) printf("\x1b[%dC", col);
    fflush(stdout);
    free(text);
}

static void insert_bytes(Ed *e, const char *s, size_t n) {
    if (e->len + n + 1 > e->cap) {
        while (e->len + n + 1 > e->cap) e->cap *= 2;
        e->buf = vy_realloc(e->buf, e->cap);
    }
    memmove(e->buf + e->pos + n, e->buf + e->pos, e->len - e->pos);
    memcpy(e->buf + e->pos, s, n);
    e->len += n;
    e->pos += n;
    e->buf[e->len] = 0;
}

static void erase_range(Ed *e, size_t a, size_t b) {
    memmove(e->buf + a, e->buf + b, e->len - b);
    e->len -= b - a;
    e->pos = a;
    e->buf[e->len] = 0;
}

static void load_line(Ed *e, const char *s) {
    size_t n = strlen(s);
    e->len = 0;
    e->pos = 0;
    e->off = 0;
    e->buf[0] = 0;
    insert_bytes(e, s, n);
}

static int read_key_timeout(int ms) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(0, &fds);
    struct timeval tv = { 0, ms * 1000 };
    if (select(1, &fds, NULL, NULL, &tv) <= 0) return -1;
    unsigned char c;
    return read(0, &c, 1) == 1 ? c : -1;
}

char *edit_line(const char *prompt, const char *initial) {
    if (!hist_loaded) hist_load();
    if (!raw_on()) {
        /* cannot go raw: plain prompt + line read */
        fputs(prompt, stdout);
        fflush(stdout);
        char tmp[4096];
        if (!fgets(tmp, sizeof tmp, stdin)) return NULL;
        tmp[strcspn(tmp, "\r\n")] = 0;
        return vy_strdup(tmp);
    }
    Ed e = { vy_malloc(128), 0, 128, 0, 0 };
    e.buf[0] = 0;
    if (initial && *initial) load_line(&e, initial);
    int hi = nhist;
    char *saved = NULL;
    char *result = NULL;
    bool eof = false, interrupted = false;

    refresh(prompt, &e);
    for (;;) {
        unsigned char c;
        if (read(0, &c, 1) != 1) { eof = true; break; }
        if (c == '\r' || c == '\n') break;
        switch (c) {
            case 3: interrupted = true; break;
            case 4:
                if (e.len == 0) { eof = true; break; }
                if (e.pos < e.len) erase_range(&e, e.pos, next_char(&e, e.pos));
                break;
            case 127: case 8:
                if (e.pos) {
                    /* inside leading spaces, Backspace removes one indentation level (2 spaces) at a time */
                    size_t k = 0;
                    while (k < e.pos && e.buf[k] == ' ') k++;
                    if (k == e.pos && e.pos >= 2 && e.pos % 2 == 0) erase_range(&e, e.pos - 2, e.pos);
                    else erase_range(&e, prev_char(&e, e.pos), e.pos);
                }
                break;
            case 1: e.pos = 0; break;
            case 5: e.pos = e.len; break;
            case 2: e.pos = prev_char(&e, e.pos); break;
            case 6: e.pos = next_char(&e, e.pos); break;
            case 21: erase_range(&e, 0, e.pos); break;
            case 11: e.len = e.pos; e.buf[e.len] = 0; break;
            case 23: {
                size_t p = e.pos;
                while (p && e.buf[p - 1] == ' ') p--;
                while (p && e.buf[p - 1] != ' ') p--;
                erase_range(&e, p, e.pos);
                break;
            }
            case 12: fputs("\x1b[H\x1b[2J", stdout); break;
            case 9: insert_bytes(&e, "    ", 4); break;
            case 27: {
                int k = read_key_timeout(40);
                if (k == '[' || k == 'O') {
                    int num = 0, f;
                    while ((f = read_key_timeout(40)) >= '0' && f <= '9') num = num * 10 + (f - '0');
                    if (f == 'A' || f == 'B') {
                        if (f == 'A' && hi > 0) {
                            if (hi == nhist) { free(saved); saved = vy_strdup(e.buf); }
                            hi--;
                            load_line(&e, hist[hi]);
                        } else if (f == 'B' && hi < nhist) {
                            hi++;
                            load_line(&e, hi == nhist ? (saved ? saved : "") : hist[hi]);
                        }
                    }
                    else if (f == 'C') e.pos = next_char(&e, e.pos);
                    else if (f == 'D') e.pos = prev_char(&e, e.pos);
                    else if (f == 'H') e.pos = 0;
                    else if (f == 'F') e.pos = e.len;
                    else if (f == '~') {
                        if (num == 3 && e.pos < e.len) erase_range(&e, e.pos, next_char(&e, e.pos));
                        else if (num == 1 || num == 7) e.pos = 0;
                        else if (num == 4 || num == 8) e.pos = e.len;
                    }
                }
                break;
            }
            default:
                if (c >= 32) insert_bytes(&e, (const char *)&c, 1);
                break;
        }
        if (eof || interrupted) break;
        refresh(prompt, &e);
    }

    if (interrupted) { e.len = 0; e.buf[0] = 0; e.pos = 0; fputs("^C", stdout); }
    else if (!eof) { e.pos = e.len; refresh(prompt, &e); }
    fputs("\r\n", stdout);
    fflush(stdout);
    raw_off();

    if (interrupted) result = vy_strdup("\x03");
    else if (eof) result = NULL;
    else { hist_remember(e.buf); result = vy_strdup(e.buf); }
    free(e.buf);
    free(saved);
    return result;
}
