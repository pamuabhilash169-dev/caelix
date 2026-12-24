/* Syntax highlighting for Caelix source: classifies every byte of a line, then renders ANSI colors.
 * Used by the REPL line editor and by `caelix --highlight file.clx`. */
#include "caelix.h"
#include <ctype.h>

static const char *keywords[] = {"if", "elif", "else", "while", "for", "in", "repeat", "forever", "pass",
    "skip", "stop", "function", "give", "class", "try", "catch", "finally", "use", "and", "or", "not", "let", "mut", NULL};
static const char *cmds[] = {"display", "say", "ask", NULL};
static const char *builtins[] = {"length", "type", "number", "string", "add", "remove", "keys", "has",
    "read", "fail", "exit", "quit", "is_a", NULL};
static const char *literals[] = {"true", "false", "null", "self", "super", NULL};

static bool in_list(const char **l, const char *w, size_t n) {
    for (; *l; l++) if (strlen(*l) == n && !strncmp(*l, w, n)) return true;
    return false;
}

bool hl_enabled(void) {
    const char *nc = getenv("NO_COLOR");
    return !(nc && *nc);
}

static void mark(unsigned char *cls, size_t from, size_t to, int c) {
    for (size_t i = from; i < to; i++) cls[i] = (unsigned char)c;
}

void hl_classify(const char *s, size_t len, unsigned char *cls, bool *blk) {
    memset(cls, 0, len);
    size_t i = 0;
    const char *first = NULL;
    size_t firstlen = 0;
    const char *prev = NULL;
    size_t prevlen = 0;

    while (i < len) {
        if (*blk) {
            size_t j = i;
            while (j < len && !(s[j] == '*' && j + 1 < len && s[j + 1] == '/')) j++;
            if (j < len) { j += 2; *blk = false; } else j = len;
            mark(cls, i, j, HL_COMMENT);
            i = j;
            continue;
        }
        char c = s[i];
        if (c == '/' && i + 1 < len && s[i + 1] == '/') { mark(cls, i, len, HL_COMMENT); break; }
        if (c == '/' && i + 1 < len && s[i + 1] == '*') { *blk = true; mark(cls, i, i + 2, HL_COMMENT); i += 2; continue; }

        if (c == '"' || c == '\'') {
            size_t endq = i + 1;                       /* find the closing quote first, like the lexer */
            while (endq < len && s[endq] != c) endq += (s[endq] == '\\' && endq + 1 < len) ? 2 : 1;
            size_t stop = endq < len ? endq : len;
            mark(cls, i, endq < len ? endq + 1 : len, HL_STRING);
            for (size_t j = i + 1; j < stop;) {
                if (s[j] == '\\' && j + 1 < stop) { mark(cls, j, j + 2, HL_ESCAPE); j += 2; continue; }
                if (s[j] == '/' && j + 2 < stop && s[j + 1] == 'n' && s[j + 2] == '/') { mark(cls, j, j + 3, HL_ESCAPE); j += 3; continue; }
                if (s[j] == '{') {
                    int d = 1;
                    size_t k = j + 1;
                    while (k < stop && d) { if (s[k] == '{') d++; else if (s[k] == '}') d--; k++; }
                    if (!d) {
                        char *inner = vy_strndup(s + j + 1, k - j - 2);
                        bool ok = vy_is_expression(inner);
                        free(inner);
                        if (ok) { mark(cls, j, k, HL_INTERP); j = k; continue; }
                    }
                }
                j++;
            }
            i = endq < len ? endq + 1 : len;
            continue;
        }

        if (isdigit((unsigned char)c)) {
            size_t j = i;
            while (j < len && isdigit((unsigned char)s[j])) j++;
            if (j + 1 < len && s[j] == '.' && isdigit((unsigned char)s[j + 1])) {
                j++;
                while (j < len && isdigit((unsigned char)s[j])) j++;
            }
            if (j < len && (s[j] == 'e' || s[j] == 'E')) {
                size_t k = j + 1;
                if (k < len && (s[k] == '+' || s[k] == '-')) k++;
                if (k < len && isdigit((unsigned char)s[k])) {
                    while (k < len && isdigit((unsigned char)s[k])) k++;
                    j = k;
                }
            }
            mark(cls, i, j, HL_NUMBER);
            i = j;
            continue;
        }

        if (isalpha((unsigned char)c) || c == '_') {
            size_t j = i;
            while (j < len && (isalnum((unsigned char)s[j]) || s[j] == '_')) j++;
            size_t n = j - i;
            const char *w = s + i;
            size_t look = j;
            while (look < len && (s[look] == ' ' || s[look] == '\t')) look++;
            bool call = look < len && s[look] == '(';
            int k = HL_NONE;
            bool strop = false;            /* uppercase(x), capitalize;reverse(x) */
            if (vy_is_string_op(w, n) && !(n == 6 && !strncmp(w, "length", 6)) && j < len && (s[j] == '(' || s[j] == ';')) strop = true;
            bool castword = false;         /* the int in  ask (int) "..."  */
            if (vy_is_ask_type(w, n) && look < len && s[look] == ')' && prev && prevlen == 3 && !strncmp(prev, "ask", 3)) {
                size_t b = i;
                while (b > 0 && (s[b - 1] == ' ' || s[b - 1] == '\t')) b--;
                castword = b > 0 && s[b - 1] == '(';
            }
            if (castword) k = HL_CLASS;
            else if (strop) k = HL_BUILTIN;
            else if (i > 0 && s[i - 1] == '.') k = call ? HL_FUNC : HL_NONE;
            else if (prev && prevlen == 3 && !strncmp(prev, "use", 3)) k = HL_CLASS;
            else if (in_list(keywords, w, n)) k = HL_KEYWORD;
            else if (n == 5 && !strncmp(w, "times", 5) && first && firstlen == 6 && !strncmp(first, "repeat", 6)) k = HL_KEYWORD;
            else if (n == 3 && !strncmp(w, "sep", 3) && first && ((firstlen == 7 && !strncmp(first, "display", 7)) || (firstlen == 3 && !strncmp(first, "say", 3)))
                     && look < len && s[look] == '=') k = HL_KEYWORD;
            else if (n == 7 && !strncmp(w, "extends", 7) && first && firstlen == 5 && !strncmp(first, "class", 5)) k = HL_KEYWORD;
            else if (in_list(cmds, w, n)) k = HL_CMD;
            else if (in_list(literals, w, n)) k = HL_LITERAL;
            else if (in_list(builtins, w, n)) k = HL_BUILTIN;
            else if (call) k = HL_FUNC;
            else if (isupper((unsigned char)w[0])) k = HL_CLASS;
            mark(cls, i, j, k);
            if (!first) { first = w; firstlen = n; }
            prev = w; prevlen = n;
            i = j;
            continue;
        }
        i++;
    }
}

static const char *codes[] = {
    "", "\x1b[35m", "\x1b[1;36m", "\x1b[36m", "\x1b[33m", "\x1b[33m", "\x1b[32m",
    "\x1b[1;35m", "\x1b[1;33m", "\x1b[90m", "\x1b[94m", "\x1b[93m",
};

char *hl_render(const char *s, const unsigned char *cls, size_t from, size_t to) {
    char *out = vy_malloc((to - from) * 12 + 16);
    size_t n = 0;
    int cur = 0;
    bool on = hl_enabled();
    for (size_t i = from; i < to; i++) {
        if (on && cls[i] != cur) {
            if (cur) { memcpy(out + n, "\x1b[0m", 4); n += 4; }
            if (cls[i]) { size_t cl = strlen(codes[cls[i]]); memcpy(out + n, codes[cls[i]], cl); n += cl; }
            cur = cls[i];
        }
        out[n++] = s[i];
    }
    if (cur) { memcpy(out + n, "\x1b[0m", 4); n += 4; }
    out[n] = 0;
    return out;
}

char *hl_line(const char *s) {
    size_t len = strlen(s);
    unsigned char *cls = vy_malloc(len + 1);
    bool blk = false;
    hl_classify(s, len, cls, &blk);
    char *r = hl_render(s, cls, 0, len);
    free(cls);
    return r;
}

void hl_print_source(const char *src, FILE *out) {
    bool blk = false;
    const char *p = src;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        unsigned char *cls = vy_malloc(len + 1);
        hl_classify(p, len, cls, &blk);
        char *r = hl_render(p, cls, 0, len);
        fputs(r, out);
        free(r);
        free(cls);
        if (nl) { fputc('\n', out); p = nl + 1; } else break;
    }
}
