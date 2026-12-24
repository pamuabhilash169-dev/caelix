#include "caelix.h"
#include <stdarg.h>
#include <ctype.h>

typedef struct { Token *t; int n; int pos; const char *file; int loops; int funcs; } Parser;

static Token *peek(Parser *p) { return &p->t[p->pos]; }
static Token *peek2(Parser *p) { return p->pos + 1 < p->n ? &p->t[p->pos + 1] : &p->t[p->n - 1]; }
static Token *adv(Parser *p) { Token *t = &p->t[p->pos]; if (t->type != T_EOF) p->pos++; return t; }
static bool check(Parser *p, TokType t) { return peek(p)->type == t; }
static bool match(Parser *p, TokType t) { if (check(p, t)) { adv(p); return true; } return false; }

static const char *tok_desc(Token *t) {
    if (t->type == T_NEWLINE) return "end of line";
    if (t->type == T_EOF) return "end of file";
    return vy_format("'%s'", t->text);
}

static _Noreturn void perr(Parser *p, Token *t, const char *fmt, ...) {
    char buf[1000];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    vy_syntax_error(p->file, t->line, t->col, "%s", buf);
}

static Token *expect(Parser *p, TokType tt, const char *what) {
    if (!check(p, tt)) perr(p, peek(p), "expected %s but found %s", what, tok_desc(peek(p)));
    return adv(p);
}

static void skip_nl(Parser *p) { while (check(p, T_NEWLINE)) adv(p); }

static void end_stmt(Parser *p) {
    if (check(p, T_NEWLINE)) { skip_nl(p); return; }
    if (check(p, T_EOF)) return;
    perr(p, peek(p), "unexpected %s (expected end of line)", tok_desc(peek(p)));
}

static Token *expect_close(Parser *p, TokType tt, const char *what) {
    if (!check(p, tt)) {
        Token *t = peek(p);
        switch (t->type) {
            case T_INT: case T_FLOAT: case T_STRING: case T_IDENT: case T_TRUE: case T_FALSE: case T_NULL:
                perr(p, t, "expected %s but found %s (did you forget a comma?)", what, tok_desc(t));
            default: break;
        }
    }
    return expect(p, tt, what);
}

/* End of a block header line ("if x", "function f()", ...). A ':' here is a common habit from other languages. */
static void header_end(Parser *p) {
    if (check(p, T_COLON))
        perr(p, peek(p), "no ':' is needed here: end the line and indent the block on the next line by 2 spaces");
    end_stmt(p);
}

static Node *parse_expr(Parser *p);
static Node *parse_statement(Parser *p);
static Node *parse_additive(Parser *p);

/* The indented lines under a header (the header and its NEWLINE have been read). */
static Node *parse_block(Parser *p, const char *what, int line) {
    if (!check(p, T_INDENT))
        perr(p, peek(p), "expected an indented block after %s on line %d (indent the next line by 2 spaces; "
                         "write 'pass' on an indented line for an empty block)", what, line);
    adv(p);
    Node *b = node_new(N_BLOCK, line);
    for (;;) {
        skip_nl(p);
        if (check(p, T_DEDENT)) { adv(p); break; }
        if (check(p, T_EOF)) break;
        node_add(b, parse_statement(p));
    }
    return b;
}

/* ------------------------------------------------------------ strings */
static Node *parse_string_token(Parser *p, Token *t) {
    const char *s = t->text;
    size_t len = strlen(s);
    char *lit = vy_malloc(len + 1);
    size_t ll = 0;
    Node *interp = NULL;

    for (size_t i = 0; i < len;) {
        if (s[i] == '\\' && i + 1 < len) {
            char c = s[i + 1], r;
            switch (c) {
                case 'n': r = '\n'; break;
                case 't': r = '\t'; break;
                case 'r': r = '\r'; break;
                case '"': case '\'': case '\\': case '{': case '}': case '/': r = c; break;
                case '\n': i += 2; continue;
                default: perr(p, t, "unknown escape sequence '\\%c' in string", c);
            }
            lit[ll++] = r;
            i += 2;
        } else if (s[i] == '/' && i + 2 < len && s[i + 1] == 'n' && s[i + 2] == '/') {
            lit[ll++] = '\n';          /* "/n/" is a newline; write "\/n/" for the literal text /n/ */
            i += 3;
        } else if (s[i] == '{') {
            /* '{expr}' interpolates when the contents parse as one expression;
             * otherwise the brace is just text (so JSON-like text needs no escaping). */
            int depth = 1;
            size_t j = i + 1;
            while (j < len && depth) {
                if (s[j] == '{') depth++;
                else if (s[j] == '}') depth--;
                j++;
            }
            Node *volatile e = NULL;
            char *inner = NULL;
            if (!depth) {
                inner = vy_strndup(s + i + 1, j - i - 2);
                if (inner[strspn(inner, " \t")] != '\0') {
                    ErrCtx ctx;
                    ctx.prev = vy_err_top;
                    vy_err_top = &ctx;
                    if (setjmp(ctx.jb) == 0) {
                        TokenList tl = lex_source(inner, p->file, t->line, false);
                        Parser sub = { tl.toks, tl.count, 0, p->file, 0, 0 };
                        Node *parsed = parse_expr(&sub);
                        if (check(&sub, T_NEWLINE) || check(&sub, T_EOF)) e = parsed;
                    }
                    vy_err_top = ctx.prev;
                }
            }
            if (e) {
                if (!interp) interp = node_new(N_INTERP, t->line);
                if (ll) {
                    Node *ln = node_new(N_STR, t->line);
                    ln->name = vy_strndup(lit, ll);
                    node_add(interp, ln);
                    ll = 0;
                }
                node_add(interp, e);
                i = j;
            } else {
                lit[ll++] = s[i++];     /* literal '{' */
            }
        } else {
            lit[ll++] = s[i++];
        }
    }
    if (!interp) {
        Node *n = node_new(N_STR, t->line);
        n->name = vy_strndup(lit, ll);
        free(lit);
        return n;
    }
    if (ll) {
        Node *ln = node_new(N_STR, t->line);
        ln->name = vy_strndup(lit, ll);
        node_add(interp, ln);
    }
    free(lit);
    return interp;
}

/* -------------------------------------------------------- expressions */
static bool starts_expr(TokType t) {
    switch (t) {
        case T_INT: case T_FLOAT: case T_STRING: case T_IDENT: case T_TRUE:
        case T_FALSE: case T_NULL: case T_LPAREN: case T_LBRACKET: case T_LBRACE:
        case T_MINUS: case T_TILDE: case T_NOT: case T_ASK:
            return true;
        default: return false;
    }
}

bool vy_is_ask_type(const char *w, size_t n) {
    char buf[16];
    if (n >= sizeof buf) return false;
    memcpy(buf, w, n); buf[n] = 0;
    return vy_canon_ask_type(buf) != NULL;
}

static const char *string_ops[] = {"uppercase", "lowercase", "capitalize", "shred", "reverse", "length", "ridiculous", NULL};

bool vy_is_string_op(const char *w, size_t n) {
    for (int i = 0; string_ops[i]; i++)
        if (strlen(string_ops[i]) == n && !strncmp(string_ops[i], w, n)) return true;
    return false;
}

/* Functions the program defines itself. `reverse(x)` is the string operator unless the program defined its own
 * function called reverse before that point: existing programs keep working. */
static char **ufn;
static int nufn, cufn;
static void note_user_function(const char *name) {
    for (int i = 0; i < nufn; i++) if (!strcmp(ufn[i], name)) return;
    if (nufn == cufn) { cufn = cufn ? cufn * 2 : 16; ufn = vy_realloc(ufn, (size_t)cufn * sizeof *ufn); }
    ufn[nufn++] = vy_strdup(name);
}
static bool is_user_function(const char *name, size_t n) {
    for (int i = 0; i < nufn; i++) if (strlen(ufn[i]) == n && !strncmp(ufn[i], name, n)) return true;
    return false;
}
/* `length` is also an ordinary function (it works on lists and maps), so only the other operators take the call form */
static bool call_form_op(const Token *t) {
    return t->type == T_IDENT && vy_is_string_op(t->text, strlen(t->text)) && strcmp(t->text, "length") != 0 && !is_user_function(t->text, strlen(t->text));
}

/* A chain of operators, applied right to left, the last one to the value in parentheses:
 *   uppercase(text)        capitalize;reverse("abc")  ==  capitalize(reverse("abc"))
 * Only when the parentheses really follow, so a variable named like an operator keeps working. */
static bool strop_ahead(Parser *p, int i) {
    for (;;) {
        if (i + 1 >= p->n) return false;
        Token *a = &p->t[i], *b = &p->t[i + 1];
        if (!call_form_op(a)) return false;
        if (b->type == T_LPAREN) return true;
        if (b->type != T_SEMI) return false;
        i += 2;
    }
}

static Node *parse_strop(Parser *p) {
    Token *op = adv(p);
    Node *n = node_new(N_STROP, op->line);
    n->name = vy_strdup(op->text);
    if (check(p, T_SEMI)) { adv(p); n->a = parse_strop(p); return n; }          /* op;op... */
    adv(p);                                                                     /* the '(' */
    n->a = parse_expr(p);
    if (check(p, T_COMMA)) perr(p, peek(p), "a string operator takes one value: %s(text)", op->text);
    expect_close(p, T_RPAREN, "')'");
    return n;
}

static Node *parse_primary(Parser *p) {
    Token *t = peek(p);
    Node *n;
    switch (t->type) {
        case T_INT: adv(p); n = node_new(N_INT, t->line); n->i = t->ival; return n;
        case T_FLOAT: adv(p); n = node_new(N_FLOAT, t->line); n->f = t->fval; return n;
        case T_STRING: adv(p); return parse_string_token(p, t);
        case T_TRUE: adv(p); n = node_new(N_BOOL, t->line); n->i = 1; return n;
        case T_FALSE: adv(p); n = node_new(N_BOOL, t->line); n->i = 0; return n;
        case T_NULL: adv(p); return node_new(N_NULL, t->line);
        case T_IDENT:
            if (strop_ahead(p, p->pos)) return parse_strop(p);
            adv(p); n = node_new(N_IDENT, t->line); n->name = vy_strdup(t->text); return n;
        case T_LPAREN: {
            adv(p);
            n = parse_expr(p);
            expect(p, T_RPAREN, "')'");
            return n;
        }
        case T_LBRACKET: {
            adv(p);
            n = node_new(N_LIST, t->line);
            if (!check(p, T_RBRACKET)) {
                do {
                    if (check(p, T_RBRACKET)) break;
                    node_add(n, parse_expr(p));
                } while (match(p, T_COMMA));
            }
            expect_close(p, T_RBRACKET, "']'");
            return n;
        }
        case T_LBRACE: {
            adv(p);
            n = node_new(N_MAP, t->line);
            if (!check(p, T_RBRACE)) {
                do {
                    if (check(p, T_RBRACE)) break;
                    Token *k = peek(p);
                    if (k->type != T_IDENT && k->type != T_STRING)
                        perr(p, k, "expected a map key (name or string) but found %s", tok_desc(k));
                    adv(p);
                    Node *kn = node_new(N_STR, k->line);
                    kn->name = vy_strdup(k->text);
                    expect(p, T_COLON, "':' after map key");
                    node_add(n, kn);
                    node_add(n, parse_expr(p));
                } while (match(p, T_COMMA));
            }
            expect_close(p, T_RBRACE, "'}'");
            return n;
        }
        case T_ASK: {
            adv(p);
            n = node_new(N_ASK, t->line);
            /* optional cast:  ask (int) "prompt"   -- exactly ( word ) right after 'ask' */
            if (check(p, T_LPAREN) && p->pos + 2 < p->n && p->t[p->pos + 1].type == T_IDENT && p->t[p->pos + 2].type == T_RPAREN) {
                Token *w = &p->t[p->pos + 1];
                if (vy_is_ask_type(w->text, strlen(w->text))) {
                    n->tname = vy_strdup(vy_canon_ask_type(w->text));
                    p->pos += 3;
                } else {
                    TokType after = p->pos + 3 < p->n ? p->t[p->pos + 3].type : T_EOF;
                    if (after == T_STRING || after == T_IDENT)
                        perr(p, w, "unknown type '%s' in ask (...); use int, float, bool or str", w->text);
                }
            }
            if (starts_expr(peek(p)->type)) n->a = parse_additive(p);
            return n;
        }
        default:
            perr(p, t, "unexpected %s in expression", tok_desc(t));
    }
}

static Node *parse_postfix(Parser *p) {
    Node *e = parse_primary(p);
    for (;;) {
        Token *t = peek(p);
        if (t->type == T_LPAREN) {
            adv(p);
            Node *c = node_new(N_CALL, t->line);
            c->a = e;
            if (!check(p, T_RPAREN)) {
                do { node_add(c, parse_expr(p)); } while (match(p, T_COMMA));
            }
            expect_close(p, T_RPAREN, "')' after arguments");
            e = c;
        } else if (t->type == T_LBRACKET) {
            adv(p);
            Node *c = node_new(N_INDEX, t->line);
            c->a = e;
            c->b = parse_expr(p);
            expect(p, T_RBRACKET, "']'");
            e = c;
        } else if (t->type == T_DOT) {
            adv(p);
            if (check(p, T_DOT))
                perr(p, peek(p), "'..' is not used in Caelix: write a range with a comma, for example: for i in 1, 5");
            if (e->kind == N_IDENT && vy_is_string_op(e->name, strlen(e->name)) && (check(p, T_STRING) || check(p, T_LBRACE)))
                perr(p, peek(p), "the form %s.\"text\" was removed: write %s(\"text\") (several operators: capitalize;reverse(\"text\"))", e->name, e->name);
            Token *nm = expect(p, T_IDENT, "a member name after '.'");
            Node *c = node_new(N_MEMBER, t->line);
            c->a = e;
            c->name = vy_strdup(nm->text);
            e = c;
        } else if ((t->type == T_INC || t->type == T_DEC) && (e->kind == N_IDENT || e->kind == N_INDEX || e->kind == N_MEMBER)) {
            adv(p);                                   /* x++ / x--: the value is the old one */
            Node *c = node_new(N_POSTFIX, t->line);
            c->a = e;
            c->op = t->type;
            e = c;
        } else if (t->type == T_INC || t->type == T_DEC) {
            perr(p, t, "'%s' needs a variable, list item or field on its left", t->text);
        } else break;
    }
    return e;
}

static Node *parse_unary(Parser *p);

static Node *parse_power(Parser *p) {
    Node *base = parse_postfix(p);
    if (check(p, T_POW)) {
        Token *t = adv(p);
        Node *n = node_new(N_BINARY, t->line);
        n->op = T_POW; n->a = base; n->b = parse_unary(p);
        return n;
    }
    return base;
}

static Node *parse_unary(Parser *p) {
    if (check(p, T_MINUS)) {
        Token *t = adv(p);
        Node *n = node_new(N_UNARY, t->line);
        n->op = T_MINUS; n->a = parse_unary(p);
        return n;
    }
    if (check(p, T_TILDE)) {
        Token *t = adv(p);
        Node *n = node_new(N_UNARY, t->line);
        n->op = T_TILDE; n->a = parse_unary(p);
        return n;
    }
    return parse_power(p);
}

static Node *bin(Token *t, Node *l, Node *r) {
    Node *n = node_new(N_BINARY, t->line);
    n->op = t->type; n->a = l; n->b = r;
    return n;
}

static Node *parse_mult(Parser *p) {
    Node *l = parse_unary(p);
    while (check(p, T_STAR) || check(p, T_SLASH) || check(p, T_PERCENT) || check(p, T_DOLLAR)) {
        Token *t = adv(p);
        l = bin(t, l, parse_unary(p));
    }
    return l;
}

static Node *parse_additive(Parser *p) {
    Node *l = parse_mult(p);
    while (check(p, T_PLUS) || check(p, T_MINUS)) {
        Token *t = adv(p);
        l = bin(t, l, parse_mult(p));
    }
    return l;
}

/* bitwise levels, loosest to tightest (as in Python): |  ^  &  << >>   -- all tighter than comparisons */
static Node *parse_shift(Parser *p) {
    Node *l = parse_additive(p);
    while (check(p, T_SHL) || check(p, T_SHR)) {
        Token *t = adv(p);
        l = bin(t, l, parse_additive(p));
    }
    return l;
}
static Node *parse_bitand(Parser *p) {
    Node *l = parse_shift(p);
    while (check(p, T_AMP)) { Token *t = adv(p); l = bin(t, l, parse_shift(p)); }
    return l;
}
static Node *parse_bitxor(Parser *p) {
    Node *l = parse_bitand(p);
    while (check(p, T_CARET)) { Token *t = adv(p); l = bin(t, l, parse_bitand(p)); }
    return l;
}
static Node *parse_bitor(Parser *p) {
    Node *l = parse_bitxor(p);
    while (check(p, T_PIPE)) { Token *t = adv(p); l = bin(t, l, parse_bitxor(p)); }
    return l;
}

static Node *parse_comparison(Parser *p) {
    Node *l = parse_bitor(p);
    for (;;) {
        TokType tt = peek(p)->type;
        if (tt == T_EQ || tt == T_NE || tt == T_LT || tt == T_GT || tt == T_LE || tt == T_GE || tt == T_IN) {
            Token *t = adv(p);
            l = bin(t, l, parse_bitor(p));
        } else if (tt == T_NOT && peek2(p)->type == T_IN) {      /* x not in y */
            Token *nt = adv(p);
            Token *it = adv(p);
            Node *inner = bin(it, l, parse_bitor(p));
            l = node_new(N_UNARY, nt->line);
            l->op = T_NOT;
            l->a = inner;
        } else break;
    }
    return l;
}

static Node *parse_not(Parser *p) {
    if (check(p, T_NOT)) {
        Token *t = adv(p);
        Node *n = node_new(N_UNARY, t->line);
        n->op = T_NOT; n->a = parse_not(p);
        return n;
    }
    return parse_comparison(p);
}

static Node *parse_and(Parser *p) {
    Node *l = parse_not(p);
    while (check(p, T_AND)) {
        Token *t = adv(p);
        Node *n = node_new(N_AND, t->line);
        n->a = l; n->b = parse_not(p);
        l = n;
    }
    return l;
}

static Node *parse_expr(Parser *p) {
    Node *l = parse_and(p);
    while (check(p, T_OR)) {
        Token *t = adv(p);
        Node *n = node_new(N_OR, t->line);
        n->a = l; n->b = parse_and(p);
        l = n;
    }
    return l;
}

/* --------------------------------------------------------- statements */
static Node *parse_if_chain(Parser *p, int line) {
    Node *n = node_new(N_IF, line);
    n->a = parse_expr(p);
    header_end(p);
    n->b = parse_block(p, "'if'", line);
    if (check(p, T_ELIF)) {
        Token *t = adv(p);
        n->c = parse_if_chain(p, t->line);
        return n;
    }
    if (check(p, T_ELSE)) {
        Token *et = adv(p);
        if (check(p, T_IF) && peek(p)->line == et->line)
            perr(p, peek(p), "'else if' is not supported; use 'elif'");
        header_end(p);
        n->c = parse_block(p, "'else'", et->line);
    }
    return n;
}

static Node *parse_function(Parser *p) {
    Token *ft = adv(p);
    Token *nm = expect(p, T_IDENT, "a function name");
    Node *n = node_new(N_FUNC, ft->line);
    n->name = vy_strdup(nm->text);
    note_user_function(nm->text);
    expect(p, T_LPAREN, "'(' after function name");
    if (!check(p, T_RPAREN)) {
        do {
            Token *pt = expect(p, T_IDENT, "a parameter name");
            node_add_name(n, vy_strdup(pt->text));
        } while (match(p, T_COMMA));
    }
    expect(p, T_RPAREN, "')'");
    header_end(p);
    int sl = p->loops;
    p->loops = 0;
    p->funcs++;
    n->d = parse_block(p, "'function'", ft->line);
    p->funcs--;
    p->loops = sl;
    return n;
}

static bool is_assign_op(TokType t) {
    return t == T_ASSIGN || t == T_PLUS_EQ || t == T_MINUS_EQ || t == T_STAR_EQ || t == T_SLASH_EQ || t == T_DOLLAR_EQ;
}

/* type names are accepted in any case, with short aliases: int Int INT, str Str String, ... */
const char *vy_canon_type(const char *s) {
    static const struct { const char *alias, *canon; } t[] = {
        {"string", "String"}, {"str", "String"}, {"int", "Int"}, {"float", "Float"},
        {"bool", "Bool"}, {"list", "List"}, {"map", "Map"}, {"null", "Null"}, {NULL, NULL}
    };
    char low[16];
    size_t n = strlen(s);
    if (n >= sizeof low) return NULL;
    for (size_t i = 0; i <= n; i++) low[i] = (char)tolower((unsigned char)s[i]);
    for (int i = 0; t[i].alias; i++) if (!strcmp(t[i].alias, low)) return t[i].canon;
    return NULL;
}
const char *vy_canon_ask_type(const char *s) {
    const char *c = vy_canon_type(s);
    if (!c) return NULL;
    if (!strcmp(c, "Int")) return "int";
    if (!strcmp(c, "Float")) return "float";
    if (!strcmp(c, "Bool")) return "bool";
    if (!strcmp(c, "String")) return "str";
    return NULL;
}

static bool is_command_name(const char *s) {
    return !strcmp(s, "add") || !strcmp(s, "remove") || !strcmp(s, "read") || !strcmp(s, "fail");
}

static bool cmd_arg_start(TokType t) {
    return t == T_INT || t == T_FLOAT || t == T_STRING || t == T_IDENT ||
           t == T_TRUE || t == T_FALSE || t == T_NULL;
}

static const struct { const char *word, *hint; } alias_hints[] = {
    {"print", "did you mean 'display'?"}, {"println", "did you mean 'display'?"}, {"echo", "did you mean 'display'?"},
    {"puts", "did you mean 'display'?"}, {"printf", "did you mean 'display'?"}, {"input", "did you mean 'ask'?"},
    {"def", "did you mean 'function'?"}, {"func", "did you mean 'function'?"}, {"fn", "did you mean 'function'?"},
    {"fun", "did you mean 'function'?"}, {"return", "did you mean 'give'?"}, {"break", "did you mean 'stop'?"},
    {"continue", "did you mean 'skip'?"}, {"elseif", "did you mean 'elif'?"}, {"elsif", "did you mean 'elif'?"},
    {"end", "blocks are closed by indentation; there is no 'end'"}, {"endif", "blocks are closed by indentation; there is no 'end'"},
    {"endwhile", "blocks are closed by indentation; there is no 'end'"}, {"endfor", "blocks are closed by indentation; there is no 'end'"},
    {"endfunction", "blocks are closed by indentation; there is no 'end'"}, {"fi", "blocks are closed by indentation; there is no 'end'"},
    {"done", "blocks are closed by indentation; there is no 'end'"}, {"loop", "'loop' was renamed to 'forever'"}, {"pass", "use 'pass' on its own line"},
    {"import", "did you mean 'use'?"}, {"include", "did you mean 'use'?"}, {"require", "did you mean 'use'?"},
    {"nil", "did you mean 'null'?"}, {"none", "did you mean 'null'?"}, {"None", "did you mean 'null'?"},
    {"True", "did you mean 'true'?"}, {"False", "did you mean 'false'?"},
    {"let", "variables are created by assigning: name = value"}, {"var", "variables are created by assigning: name = value"},
    {"const", "variables are created by assigning: name = value"},
    {"switch", "use if / elif / else"}, {"do", "start the block on the next line"}, {"then", "start the block on the next line"},
    {NULL, NULL}
};

static const char *keyword_names[] = {"if", "elif", "else", "while", "for", "repeat", "forever", "pass", "skip", "stop",
    "function", "give", "class", "try", "catch", "finally", "use", "display", "ask", "extends", NULL};

const char *vy_keyword_hint(const char *word) {
    for (int i = 0; alias_hints[i].word; i++)
        if (!strcmp(alias_hints[i].word, word)) return alias_hints[i].hint;
    for (int i = 0; keyword_names[i]; i++)
        if (vy_near(word, keyword_names[i])) return vy_format("did you mean '%s'?", keyword_names[i]);
    return NULL;
}

static Node *parse_simple(Parser *p) {
    Token *t = peek(p);
    int line = t->line;

    if (t->type == T_IDENT && (peek2(p)->type == T_NEWLINE || peek2(p)->type == T_EOF)) {
        if (!strcmp(t->text, "end"))
            perr(p, t, "'end' is not used any more: blocks are closed by indentation. Delete this line.");
        /* a word on its own line followed by an indented block: someone's old or foreign block keyword */
        if (peek2(p)->type == T_NEWLINE && p->pos + 2 < p->n && p->t[p->pos + 2].type == T_INDENT) {
            const char *hint = vy_keyword_hint(t->text);
            perr(p, t, "'%s' does not start a block%s%s%s (blocks start with if, elif, else, while, for, repeat, forever, function, class, try, catch, finally)",
                 t->text, hint ? " (" : "", hint ? hint : "", hint ? ")" : "");
        }
    }

    if (t->type == T_IDENT && peek2(p)->type == T_COLON) {
        adv(p); adv(p);
        Token *ty = expect(p, T_IDENT, "a type name after ':'");
        const char *canon = vy_canon_type(ty->text);
        if (!canon)
            perr(p, ty, "unknown type '%s' (expected String, Int, Float, Bool, List, Map or Null; any capitalisation, and str works for String)", ty->text);
        expect(p, T_ASSIGN, "'=' in typed variable declaration");
        Node *n = node_new(N_ASSIGN, line);
        n->a = node_new(N_IDENT, line);
        n->a->name = vy_strdup(t->text);
        n->op = T_ASSIGN;
        n->tname = vy_strdup(canon);
        n->b = parse_expr(p);
        end_stmt(p);
        return n;
    }

    if (t->type == T_IDENT && !is_command_name(t->text) && cmd_arg_start(peek2(p)->type)) {
        const char *hint = vy_keyword_hint(t->text);      /* "print x", "whiel x", "return x" ... */
        if (hint) perr(p, t, "unknown command '%s' (%s)", t->text, hint);
    }

    if (t->type == T_IDENT && is_command_name(t->text) && cmd_arg_start(peek2(p)->type)) {
        adv(p);
        Node *call = node_new(N_CALL, line);
        call->a = node_new(N_IDENT, line);
        call->a->name = vy_strdup(t->text);
        do { node_add(call, parse_expr(p)); } while (match(p, T_COMMA));
        Node *n = node_new(N_EXPR, line);
        n->a = call;
        end_stmt(p);
        return n;
    }

    Node *e = parse_expr(p);
    if (e->kind == N_POSTFIX && (check(p, T_NEWLINE) || check(p, T_EOF))) {      /* `x++` on its own is a statement */
        Node *n = node_new(N_ASSIGN, line);
        n->a = e->a;
        n->op = e->op == T_INC ? T_PLUS_EQ : T_MINUS_EQ;
        n->b = node_new(N_INT, line);
        n->b->i = 1;
        end_stmt(p);
        return n;
    }
    if (is_assign_op(peek(p)->type)) {
        Token *op = adv(p);
        if (e->kind != N_IDENT && e->kind != N_INDEX && e->kind != N_MEMBER)
            perr(p, op, "invalid assignment target (expected a variable, list item or field)");
        Node *n = node_new(N_ASSIGN, line);
        n->a = e;
        n->op = op->type;
        n->b = parse_expr(p);
        end_stmt(p);
        return n;
    }
    Node *n = node_new(N_EXPR, line);
    n->a = e;
    end_stmt(p);
    return n;
}

static Node *parse_loop_body(Parser *p, Node *n, const char *what, int line) {
    p->loops++;
    n->d = parse_block(p, what, line);
    p->loops--;
    return n;
}

static Node *parse_statement(Parser *p) {
    Token *t = peek(p);
    int line = t->line;
    Node *n;

    switch (t->type) {
        case T_DISPLAY: {
            const char *kw = adv(p)->text;               /* `display` or `say` */
            n = node_new(N_DISPLAY, line);
            if (!check(p, T_NEWLINE) && !check(p, T_EOF)) {
                do { node_add(n, parse_expr(p)); } while (match(p, T_COMMA));
                /* optional separator:  display a, b sep = "-"   ('sep' is only special right here) */
                if (check(p, T_IDENT) && !strcmp(peek(p)->text, "sep") && peek2(p)->type == T_ASSIGN) {
                    adv(p);
                    adv(p);
                    n->a = parse_expr(p);
                }
            }
            if (!check(p, T_NEWLINE) && !check(p, T_EOF) && starts_expr(peek(p)->type))
                perr(p, peek(p), "unexpected %s after '%s' values (did you forget a comma? %s a, b)", tok_desc(peek(p)), kw, kw);
            end_stmt(p);
            return n;
        }
        case T_MUT: {                                     /* `mut x = 5` is the same as `x = 5` */
            adv(p);
            if (!check(p, T_IDENT)) perr(p, peek(p), "expected a variable name after 'mut' (for example: mut x = 5)");
            Node *m = parse_simple(p);
            if (m->kind != N_ASSIGN || m->a->kind != N_IDENT || m->op != T_ASSIGN)
                perr(p, t, "'mut' declares a variable: write mut x = value");
            return m;
        }
        case T_LET: {                                     /* `let x = 5`: a variable that cannot be changed afterwards */
            adv(p);
            Token *nm = expect(p, T_IDENT, "a variable name after 'let' (for example: let x = 5)");
            Node *l = node_new(N_ASSIGN, line);
            l->a = node_new(N_IDENT, line);
            l->a->name = vy_strdup(nm->text);
            l->op = T_ASSIGN;
            l->i = 1;                                     /* 1 = let */
            if (match(p, T_COLON)) {
                Token *ty = expect(p, T_IDENT, "a type name after ':'");
                const char *canon = vy_canon_type(ty->text);
                if (!canon) perr(p, ty, "unknown type '%s' (expected String, Int, Float, Bool, List, Map or Null)", ty->text);
                l->tname = vy_strdup(canon);
            }
            expect(p, T_ASSIGN, "'=' in 'let' (a let variable needs a value: let x = 5)");
            l->b = parse_expr(p);
            end_stmt(p);
            return l;
        }
        case T_IF:
            adv(p);
            return parse_if_chain(p, line);
        case T_WHILE:
            adv(p);
            n = node_new(N_WHILE, line);
            n->a = parse_expr(p);
            header_end(p);
            return parse_loop_body(p, n, "'while'", line);
        case T_FOR: {
            adv(p);
            Token *v = expect(p, T_IDENT, "a loop variable name");
            expect(p, T_IN, "'in'");
            Node *first = parse_expr(p);
            if (match(p, T_COMMA)) {                        /* for i in 1, 5   or   for i in 0, 100, 5 */
                n = node_new(N_FOR_RANGE, line);
                n->a = first;
                n->b = parse_expr(p);
                if (match(p, T_COMMA)) n->c = parse_expr(p);
            } else {
                n = node_new(N_FOR_EACH, line);
                n->a = first;
            }
            n->name = vy_strdup(v->text);
            header_end(p);
            return parse_loop_body(p, n, "'for'", line);
        }
        case T_REPEAT: {
            adv(p);
            n = node_new(N_REPEAT, line);
            n->a = parse_expr(p);
            Token *tm = peek(p);
            if (tm->type != T_IDENT || strcmp(tm->text, "times"))
                perr(p, tm, "expected 'times' after repeat count but found %s", tok_desc(tm));
            adv(p);
            header_end(p);
            return parse_loop_body(p, n, "'repeat'", line);
        }
        case T_FOREVER:
            adv(p);
            n = node_new(N_LOOP, line);
            header_end(p);
            return parse_loop_body(p, n, "'forever'", line);
        case T_PASS:
            adv(p);
            n = node_new(N_PASS, line);
            end_stmt(p);
            return n;
        case T_SKIP:
        case T_STOP:
            if (p->loops == 0) perr(p, t, "'%s' can only be used inside a loop", t->text);
            adv(p);
            n = node_new(t->type == T_SKIP ? N_SKIP : N_STOP, line);
            end_stmt(p);
            return n;
        case T_FUNCTION:
            return parse_function(p);
        case T_GIVE:
            if (p->funcs == 0) perr(p, t, "'give' can only be used inside a function");
            adv(p);
            n = node_new(N_GIVE, line);
            if (!check(p, T_NEWLINE) && !check(p, T_EOF)) n->a = parse_expr(p);
            end_stmt(p);
            return n;
        case T_CLASS: {
            adv(p);
            Token *nm = expect(p, T_IDENT, "a class name");
            n = node_new(N_CLASS, line);
            n->name = vy_strdup(nm->text);
            if (check(p, T_IDENT) && !strcmp(peek(p)->text, "extends")) {
                adv(p);
                Token *pn = expect(p, T_IDENT, "the parent class name after 'extends'");
                n->a = node_new(N_IDENT, pn->line);
                n->a->name = vy_strdup(pn->text);
            }
            header_end(p);
            if (!check(p, T_INDENT))
                perr(p, peek(p), "expected an indented block after 'class' on line %d (indent the next line by 2 spaces; "
                                 "write 'pass' on an indented line for an empty class)", line);
            adv(p);
            for (;;) {
                skip_nl(p);
                if (check(p, T_DEDENT)) { adv(p); break; }
                if (check(p, T_EOF)) break;
                if (check(p, T_PASS)) { adv(p); end_stmt(p); continue; }
                if (check(p, T_FUNCTION)) { node_add(n, parse_function(p)); continue; }
                if (check(p, T_IDENT)) {
                    Node *f = parse_simple(p);
                    if (f->kind != N_ASSIGN || f->a->kind != N_IDENT || f->op != T_ASSIGN)
                        perr(p, t, "class bodies may only contain 'name = value' fields and functions");
                    node_add(n, f);
                    continue;
                }
                perr(p, peek(p), "unexpected %s in class body (expected a field or function)", tok_desc(peek(p)));
            }
            return n;
        }
        case T_TRY: {
            adv(p);
            n = node_new(N_TRY, line);
            header_end(p);
            n->a = parse_block(p, "'try'", line);
            if (!check(p, T_CATCH) && !check(p, T_FINALLY))
                perr(p, peek(p), "expected 'catch' or 'finally' after the 'try' block (opened on line %d) but found %s", line, tok_desc(peek(p)));
            if (check(p, T_CATCH)) {
                Token *ct = adv(p);
                if (check(p, T_IDENT)) n->name = vy_strdup(adv(p)->text);
                header_end(p);
                n->b = parse_block(p, "'catch'", ct->line);
            }
            if (check(p, T_FINALLY)) {
                Token *ft = adv(p);
                header_end(p);
                n->c = parse_block(p, "'finally'", ft->line);
            }
            return n;
        }
        case T_USE: {
            adv(p);
            Token *m = expect(p, T_IDENT, "a module name after 'use'");
            n = node_new(N_USE, line);
            n->name = vy_strdup(m->text);
            end_stmt(p);
            return n;
        }
        case T_ELSE: case T_ELIF: case T_CATCH: case T_FINALLY:
            perr(p, t, "unexpected '%s': it must come right after the matching if / try block, at the same indentation", t->text);
        case T_INDENT:
            perr(p, t, "unexpected indent: nothing above opens a block here (blocks start after if, elif, else, while, for, repeat, "
                       "forever, function, class, try, catch, finally)");
        case T_DEDENT:
            perr(p, t, "internal error: unexpected end of block");
        default:
            return parse_simple(p);
    }
}

Node *parse_source(const char *src, const char *file, int start_line) {
    vy_parse_file = vy_strdup(file);
    file = vy_parse_file;
    TokenList tl = lex_source(src, file, start_line, true);
    if (file[0] != '<') nufn = 0;            /* a new program forgets the functions of the last one (an interactive session, named <...>, keeps them) */
    Parser p = { tl.toks, tl.count, 0, file, 0, 0 };
    Node *prog = node_new(N_BLOCK, start_line);
    for (;;) {
        skip_nl(&p);
        if (check(&p, T_EOF)) break;
        node_add(prog, parse_statement(&p));
    }
    return prog;
}

bool vy_is_expression(const char *src) {
    ErrCtx ctx;
    ctx.prev = vy_err_top;
    vy_err_top = &ctx;
    volatile bool ok = false;
    if (setjmp(ctx.jb) == 0) {
        TokenList tl = lex_source(src, "<expr>", 1, false);
        Parser sub = { tl.toks, tl.count, 0, "<expr>", 0, 0 };
        (void)parse_expr(&sub);
        ok = check(&sub, T_NEWLINE) || check(&sub, T_EOF);
    }
    vy_err_top = ctx.prev;
    return ok;
}
