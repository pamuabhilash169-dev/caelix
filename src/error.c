#include "caelix.h"
#include <stdarg.h>

ErrCtx *vy_err_top = NULL;
char vy_err_msg[2048];
int vy_err_line = 0;
const char *vy_current_file = "<stdin>";
const char *vy_parse_file = "<unknown>";

#define MAX_SOURCES 256
static struct { char *file; const char *src; } sources[MAX_SOURCES];
static int nsources = 0;

void vy_register_source(const char *file, const char *src) {
    for (int i = 0; i < nsources; i++)
        if (!strcmp(sources[i].file, file)) { sources[i].src = src; return; }
    if (nsources < MAX_SOURCES) {
        sources[nsources].file = vy_strdup(file);
        sources[nsources].src = src;
        nsources++;
    }
}

/* Prints the offending source line, and a caret under `col` if col > 0. */
static void print_snippet(const char *file, int line, int col) {
    const char *src = NULL;
    for (int i = 0; i < nsources; i++) if (!strcmp(sources[i].file, file)) src = sources[i].src;
    if (!src || line < 1) return;
    const char *p = src;
    for (int l = 1; l < line && *p; l++) {
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    size_t len = 0;
    while (p[len] && p[len] != '\n' && p[len] != '\r') len++;
    fprintf(stderr, " %4d | %.*s\n", line, (int)len, p);
    if (col > 0) {
        fputs("      | ", stderr);
        for (int k = 0; k < col - 1 && (size_t)k < len; k++) fputc(p[k] == '\t' ? '\t' : ' ', stderr);
        fputs("^\n", stderr);
    }
}

_Noreturn void vy_syntax_error(const char *file, int line, int col, const char *fmt, ...) {
    char buf[1500];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (vy_err_top) {
        vy_err_line = 0;
        snprintf(vy_err_msg, sizeof vy_err_msg, "syntax error in %s:%d:%d: %s", file, line, col, buf);
        longjmp(vy_err_top->jb, 1);
    }
    fflush(stdout);
    fprintf(stderr, "Syntax error [%s:%d:%d]: %s\n", file, line, col, buf);
    print_snippet(file, line, col);
    exit(65);
}

_Noreturn void vy_runtime_error(int line, const char *fmt, ...) {
    char buf[1500];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (vy_err_top) {
        vy_err_line = line;
        snprintf(vy_err_msg, sizeof vy_err_msg, "%s", buf);
        longjmp(vy_err_top->jb, 1);
    }
    fflush(stdout);
    fprintf(stderr, "Runtime error [%s:%d]: %s\n", vy_current_file, line, buf);
    print_snippet(vy_current_file, line, 0);
    exit(70);
}

int vy_edit_distance(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    if (la > 63 || lb > 63) return 99;
    int d[64][64];
    for (size_t i = 0; i <= la; i++) d[i][0] = (int)i;
    for (size_t j = 0; j <= lb; j++) d[0][j] = (int)j;
    for (size_t i = 1; i <= la; i++)
        for (size_t j = 1; j <= lb; j++) {
            int cost = a[i - 1] != b[j - 1];
            int v = d[i - 1][j] + 1;
            if (d[i][j - 1] + 1 < v) v = d[i][j - 1] + 1;
            if (d[i - 1][j - 1] + cost < v) v = d[i - 1][j - 1] + cost;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && d[i - 2][j - 2] + 1 < v)
                v = d[i - 2][j - 2] + 1;
            d[i][j] = v;
        }
    return d[la][lb];
}

bool vy_near(const char *typed, const char *cand) {
    size_t n = strlen(typed);
    if (n < 3 || !strcmp(typed, cand)) return false;
    int d = vy_edit_distance(typed, cand);
    return d <= (n <= 5 ? 1 : 2);
}
