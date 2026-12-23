#include "caelix.h"
#include <stdarg.h>

static void oom(void) {
    fputs("caelix: out of memory\n", stderr);
    exit(70);
}

void *vy_malloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) oom(); return p; }
void *vy_calloc(size_t n, size_t s) { void *p = calloc(n ? n : 1, s ? s : 1); if (!p) oom(); return p; }
void *vy_realloc(void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) oom(); return p; }

char *vy_strndup(const char *s, size_t n) {
    char *r = vy_malloc(n + 1);
    memcpy(r, s, n);
    r[n] = '\0';
    return r;
}

char *vy_strdup(const char *s) { return vy_strndup(s, strlen(s)); }

char *vy_format(const char *fmt, ...) {
    va_list ap, cp;
    va_start(ap, fmt);
    va_copy(cp, ap);
    int n = vsnprintf(NULL, 0, fmt, cp);
    va_end(cp);
    char *r = vy_malloc((size_t)n + 1);
    vsnprintf(r, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return r;
}
