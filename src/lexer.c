#include "caelix.h"
#include <ctype.h>
#include <errno.h>

typedef struct { const char *w; TokType t; } Kw;
static const Kw kws[] = {
    {"display", T_DISPLAY}, {"say", T_DISPLAY}, {"let", T_LET}, {"mut", T_MUT}, {"ask", T_ASK}, {"if", T_IF}, {"elif", T_ELIF}, {"else", T_ELSE},
    {"while", T_WHILE}, {"for", T_FOR}, {"in", T_IN},
    {"repeat", T_REPEAT}, {"forever", T_FOREVER}, {"pass", T_PASS}, {"skip", T_SKIP}, {"stop", T_STOP},
    {"function", T_FUNCTION}, {"give", T_GIVE}, {"class", T_CLASS},
    {"try", T_TRY}, {"catch", T_CATCH}, {"finally", T_FINALLY}, {"use", T_USE},
    {"and", T_AND}, {"or", T_OR}, {"not", T_NOT},
    {"true", T_TRUE}, {"false", T_FALSE}, {"null", T_NULL}, {NULL, 0}
};

static Token *push(TokenList *tl, int *cap, TokType type, int line, int col, const char *s, size_t len) {
    if (tl->count == *cap) {
        *cap = *cap ? *cap * 2 : 64;
        tl->toks = vy_realloc(tl->toks, (size_t)*cap * sizeof(Token));
    }
    Token *t = &tl->toks[tl->count++];
    memset(t, 0, sizeof *t);
    t->type = type;
    t->line = line;
    t->col = col;
    t->text = vy_strndup(s, len);
    return t;
}

TokenList lex_source(const char *src, const char *file, int start_line, bool indent_mode) {
    TokenList tl = {0};
    int cap = 0, line = start_line, depth = 0;
    size_t i = 0, ls = 0;
    /* indentation state (only used when indent_mode is true) */
    int levels[256];
    int top = 0;
    levels[0] = 0;
    bool at_line_start = true;      /* no token yet on this logical line */
    bool in_leading = true;         /* still reading this physical line's leading spaces */
    int pending_indent = 0;

    while (src[i]) {
        char c = src[i];
        int col = (int)(i - ls) + 1;

        if (c == ' ' || c == '\t' || c == '\r') {
            if (indent_mode && at_line_start && in_leading && depth == 0) {
                if (c == '\t')
                    vy_syntax_error(file, line, col, "tabs are not allowed in indentation; use %d spaces per level", CAELIX_INDENT_WIDTH);
                if (c == ' ') pending_indent++;
            }
            i++;
            continue;
        }

        if (c == '\n') {
            if (depth == 0 && tl.count > 0 && tl.toks[tl.count - 1].type != T_NEWLINE)
                push(&tl, &cap, T_NEWLINE, line, col, "\\n", 2);
            i++; line++; ls = i;
            if (depth == 0) { at_line_start = true; in_leading = true; pending_indent = 0; }
            continue;
        }
        in_leading = false;

        /* first real token of a logical line: turn the leading spaces into INDENT / DEDENT */
        if (indent_mode && at_line_start && depth == 0 && !(c == '/' && (src[i + 1] == '/' || src[i + 1] == '*'))) {
            int n = pending_indent;
            if (n % CAELIX_INDENT_WIDTH != 0)
                vy_syntax_error(file, line, 1, "indentation must be a multiple of %d spaces (this line has %d)", CAELIX_INDENT_WIDTH, n);
            if (n > levels[top]) {
                if (n != levels[top] + CAELIX_INDENT_WIDTH)
                    vy_syntax_error(file, line, 1, "indented too far: use exactly %d spaces more than the line above (expected %d, found %d)",
                                    CAELIX_INDENT_WIDTH, levels[top] + CAELIX_INDENT_WIDTH, n);
                if (top >= 255) vy_syntax_error(file, line, 1, "blocks are nested too deeply");
                levels[++top] = n;
                push(&tl, &cap, T_INDENT, line, n + 1, "", 0);
            } else {
                while (levels[top] > n) { top--; push(&tl, &cap, T_DEDENT, line, n + 1, "", 0); }
            }
            at_line_start = false;
        }

        if (c == '/' && src[i + 1] == '/') {
            while (src[i] && src[i] != '\n') i++;
            continue;
        }
        if (c == '/' && src[i + 1] == '*') {
            int sl = line;
            i += 2;
            while (src[i] && !(src[i] == '*' && src[i + 1] == '/')) {
                if (src[i] == '\n') { line++; ls = i + 1; }
                i++;
            }
            if (!src[i]) vy_syntax_error(file, sl, col, "unterminated block comment");
            i += 2;
            continue;
        }

        if (isdigit((unsigned char)c)) {
            size_t st = i;
            bool isf = false;
            if (src[i] == '0' && (src[i + 1] == 'x' || src[i + 1] == 'X' || src[i + 1] == 'b' || src[i + 1] == 'B')) {
                int base = (src[i + 1] == 'x' || src[i + 1] == 'X') ? 16 : 2;
                size_t j = i + 2;
                while (base == 16 ? isxdigit((unsigned char)src[j]) : (src[j] == '0' || src[j] == '1')) j++;
                if (j > i + 2 && !isalnum((unsigned char)src[j]) && src[j] != '_') {
                    Token *t = push(&tl, &cap, T_INT, line, col, src + st, j - st);
                    errno = 0;
                    t->ival = strtoll(src + i + 2, NULL, base);
                    if (errno == ERANGE) vy_syntax_error(file, line, col, "integer literal '%s' is too large", t->text);
                    i = j;
                    continue;
                }
            }
            while (isdigit((unsigned char)src[i])) i++;
            if (src[i] == '.' && isdigit((unsigned char)src[i + 1])) {
                isf = true; i++;
                while (isdigit((unsigned char)src[i])) i++;
            }
            if ((src[i] == 'e' || src[i] == 'E') &&
                (isdigit((unsigned char)src[i + 1]) ||
                 ((src[i + 1] == '+' || src[i + 1] == '-') && isdigit((unsigned char)src[i + 2])))) {
                isf = true; i += 2;
                while (isdigit((unsigned char)src[i])) i++;
            }
            Token *t = push(&tl, &cap, isf ? T_FLOAT : T_INT, line, col, src + st, i - st);
            errno = 0;
            if (isf) t->fval = strtod(t->text, NULL);
            else {
                t->ival = strtoll(t->text, NULL, 10);
                if (errno == ERANGE) vy_syntax_error(file, line, col, "integer literal '%s' is too large", t->text);
            }
            continue;
        }

        if (isalpha((unsigned char)c) || c == '_') {
            size_t st = i;
            while (isalnum((unsigned char)src[i]) || src[i] == '_') i++;
            TokType tt = T_IDENT;
            for (const Kw *k = kws; k->w; k++)
                if (strlen(k->w) == i - st && strncmp(k->w, src + st, i - st) == 0) { tt = k->t; break; }
            push(&tl, &cap, tt, line, col, src + st, i - st);
            continue;
        }

        if (c == '"' || c == '\'') {
            char q = c;
            int sl = line;
            size_t j = i + 1;
            while (src[j] && src[j] != q) {
                if (src[j] == '\\' && src[j + 1]) {
                    if (src[j + 1] == '\n') { line++; ls = j + 2; }
                    j += 2;
                    continue;
                }
                if (src[j] == '\n') { line++; ls = j + 1; }
                j++;
            }
            if (!src[j]) vy_syntax_error(file, sl, col, "unterminated string");
            push(&tl, &cap, T_STRING, sl, col, src + i + 1, j - i - 1);
            i = j + 1;
            continue;
        }

        TokType tt;
        size_t len = 1;
        char n = src[i + 1];
        if ((c == '+' && n == '+') || (c == '-' && n == '-')) {
            /* x++ / x-- : only directly after a name or ']' and at the end of the line */
            TokType pt = tl.count ? tl.toks[tl.count - 1].type : T_EOF;
            if (pt == T_IDENT || pt == T_RBRACKET) {
                size_t k = i + 2;
                while (src[k] == ' ' || src[k] == '\t' || src[k] == '\r') k++;
                char nx = src[k];
                bool word_op = false;                       /* x++ and y, x-- or y, x++ in list */
                if (isalpha((unsigned char)nx)) {
                    size_t e = k;
                    while (isalnum((unsigned char)src[e]) || src[e] == '_') e++;
                    word_op = (e - k == 3 && !strncmp(src + k, "and", 3)) || (e - k == 2 && !strncmp(src + k, "or", 2)) ||
                              (e - k == 2 && !strncmp(src + k, "in", 2));
                }
                /* postfix only when what follows cannot start an operand: so `a--b` still means a - (-b) */
                bool ends = !nx || nx == '\n' || (nx == '/' && src[k + 1] == '/') || strchr("),]}:,", nx) != NULL;
                bool operator_next = strchr("*/%=<>!&|^$", nx) != NULL || (nx == '+') || (nx == '-' && c == '+');
                if (ends || word_op || (operator_next && nx != '=') || (nx == '=' && src[k + 1] == '=')) {
                    push(&tl, &cap, c == '+' ? T_INC : T_DEC, line, col, src + i, 2);
                    i += 2;
                    continue;
                }
            }
        }
        switch (c) {
            case '+': if (n == '=') { tt = T_PLUS_EQ; len = 2; } else tt = T_PLUS; break;
            case '-': if (n == '=') { tt = T_MINUS_EQ; len = 2; } else tt = T_MINUS; break;
            case '*':
                if (n == '*') { tt = T_POW; len = 2; }
                else if (n == '=') { tt = T_STAR_EQ; len = 2; }
                else tt = T_STAR;
                break;
            case '/': if (n == '=') { tt = T_SLASH_EQ; len = 2; } else tt = T_SLASH; break;
            case '%': tt = T_PERCENT; break;
            case '=': if (n == '=') { tt = T_EQ; len = 2; } else tt = T_ASSIGN; break;
            case '!':
                if (n == '=') { tt = T_NE; len = 2; }
                else vy_syntax_error(file, line, col, "unexpected '!' (use 'not' for negation, '!=' for inequality)");
                break;
            case '<': if (n == '=') { tt = T_LE; len = 2; } else if (n == '<') { tt = T_SHL; len = 2; } else tt = T_LT; break;
            case '>': if (n == '=') { tt = T_GE; len = 2; } else if (n == '>') { tt = T_SHR; len = 2; } else tt = T_GT; break;
            case '$': if (n == '=') { tt = T_DOLLAR_EQ; len = 2; } else tt = T_DOLLAR; break;
            case ';': tt = T_SEMI; break;
            case '&': tt = T_AMP; break;
            case '|': tt = T_PIPE; break;
            case '^': tt = T_CARET; break;
            case '~': tt = T_TILDE; break;
            case '(': tt = T_LPAREN; depth++; break;
            case ')': tt = T_RPAREN; if (depth > 0) depth--; break;
            case '[': tt = T_LBRACKET; depth++; break;
            case ']': tt = T_RBRACKET; if (depth > 0) depth--; break;
            case '{': tt = T_LBRACE; depth++; break;
            case '}': tt = T_RBRACE; if (depth > 0) depth--; break;
            case ',': tt = T_COMMA; break;
            case '.': tt = T_DOT; break;
            case ':': tt = T_COLON; break;
            default:
                vy_syntax_error(file, line, col, "unexpected character '%c'", c);
        }
        push(&tl, &cap, tt, line, col, src + i, len);
        i += len;
    }

    if (tl.count > 0 && tl.toks[tl.count - 1].type != T_NEWLINE)
        push(&tl, &cap, T_NEWLINE, line, (int)(i - ls) + 1, "\\n", 2);
    while (top > 0) { top--; push(&tl, &cap, T_DEDENT, line, 1, "", 0); }
    push(&tl, &cap, T_EOF, line, (int)(i - ls) + 1, "", 0);
    return tl;
}
