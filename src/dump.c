/* dump.c: stable text dumps of the token stream and the AST: `caelix --tokens f.clx`, `caelix --ast f.clx`.
 * They exist so that a lexer and parser written in Caelix can be checked against these ones by diffing output.
 * The format is documented in docs/SELFHOST.md and is covered by golden tests (tests/ast). */
#include "caelix.h"

static const char *const tok_names[] = {
    "T_EOF",
    "T_NEWLINE",
    "T_INT",
    "T_FLOAT",
    "T_STRING",
    "T_IDENT",
    "T_DISPLAY",
    "T_ASK",
    "T_IF",
    "T_ELIF",
    "T_ELSE",
    "T_WHILE",
    "T_FOR",
    "T_IN",
    "T_REPEAT",
    "T_FOREVER",
    "T_PASS",
    "T_SKIP",
    "T_STOP",
    "T_FUNCTION",
    "T_GIVE",
    "T_CLASS",
    "T_TRY",
    "T_CATCH",
    "T_FINALLY",
    "T_USE",
    "T_AND",
    "T_OR",
    "T_NOT",
    "T_TRUE",
    "T_FALSE",
    "T_NULL",
    "T_LET",
    "T_MUT",
    "T_PLUS",
    "T_MINUS",
    "T_STAR",
    "T_SLASH",
    "T_PERCENT",
    "T_POW",
    "T_EQ",
    "T_NE",
    "T_GT",
    "T_LT",
    "T_GE",
    "T_LE",
    "T_ASSIGN",
    "T_PLUS_EQ",
    "T_MINUS_EQ",
    "T_STAR_EQ",
    "T_SLASH_EQ",
    "T_LPAREN",
    "T_RPAREN",
    "T_LBRACKET",
    "T_RBRACKET",
    "T_LBRACE",
    "T_RBRACE",
    "T_COMMA",
    "T_DOT",
    "T_COLON",
    "T_INC",
    "T_DEC",
    "T_AMP",
    "T_PIPE",
    "T_CARET",
    "T_SHL",
    "T_SHR",
    "T_TILDE",
    "T_DOLLAR",
    "T_DOLLAR_EQ",
    "T_SEMI",
    "T_INDENT",
    "T_DEDENT",
};
static const char *const node_names[] = {
    "N_INT",
    "N_FLOAT",
    "N_STR",
    "N_BOOL",
    "N_NULL",
    "N_INTERP",
    "N_IDENT",
    "N_LIST",
    "N_MAP",
    "N_BINARY",
    "N_UNARY",
    "N_AND",
    "N_OR",
    "N_CALL",
    "N_INDEX",
    "N_MEMBER",
    "N_ASK",
    "N_DISPLAY",
    "N_STROP",
    "N_ASSIGN",
    "N_EXPR",
    "N_IF",
    "N_WHILE",
    "N_FOR_RANGE",
    "N_FOR_EACH",
    "N_REPEAT",
    "N_LOOP",
    "N_PASS",
    "N_STOP",
    "N_SKIP",
    "N_FUNC",
    "N_GIVE",
    "N_CLASS",
    "N_TRY",
    "N_USE",
    "N_BLOCK",
    "N_POSTFIX",
};

const char *vy_token_name(int t) { return (unsigned)t < sizeof tok_names / sizeof *tok_names ? tok_names[t] : "?"; }
const char *vy_node_name(int k) { return (unsigned)k < sizeof node_names / sizeof *node_names ? node_names[k] : "?"; }

static void put_text(FILE *o, const char *s) {
    fputc('"', o);
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { fputc('\\', o); fputc(c, o); }
        else if (c == '\n') fputs("\\n", o);
        else if (c == '\t') fputs("\\t", o);
        else if (c == '\r') fputs("\\r", o);
        else if (c < 32 || c >= 127) fprintf(o, "\\x%02x", c);
        else fputc(c, o);
    }
    fputc('"', o);
}

/* one token per line: LINE:COL TYPE [value] */
void vy_dump_tokens(const char *src, const char *file, FILE *o) {
    TokenList tl = lex_source(src, file, 1, true);
    for (int i = 0; i < tl.count; i++) {
        const Token *t = &tl.toks[i];
        fprintf(o, "%d:%d %s", t->line, t->col, vy_token_name(t->type));
        if (t->type == T_INT) fprintf(o, " %lld", t->ival);
        else if (t->type == T_FLOAT) fprintf(o, " %s", t->text);        /* the source text: the value is the parser's business */
        else if (t->type == T_STRING || t->type == T_IDENT) { fputc(' ', o); put_text(o, t->text); }
        fputc('\n', o);
    }
}

static void dump_node(const Node *n, int ind, const char *label, FILE *o) {
    if (!n) return;
    fprintf(o, "%*s", ind * 2, "");
    if (label) fprintf(o, "%s: ", label);
    fprintf(o, "%s @%d", vy_node_name(n->kind), n->line);
    if (n->name) { fputs(" name=", o); put_text(o, n->name); }
    if (n->tname) { fputs(" type=", o); put_text(o, n->tname); }
    if (n->kind == N_INT || n->kind == N_BOOL) fprintf(o, " value=%lld", n->i);
    else if (n->kind == N_ASSIGN && n->i) fputs(" let", o);
    if (n->kind == N_FLOAT) {                            /* shown the way Caelix displays a float: a parser written in Caelix can match it */
        char *fs = value_to_string(v_float(n->f), false);
        fprintf(o, " value=%s", fs);
        free(fs);
    }
    if (n->op) fprintf(o, " op=%s", vy_token_name(n->op));
    if (n->nnames) { fputs(" params=[", o); for (int i = 0; i < n->nnames; i++) fprintf(o, "%s%s", i ? " " : "", n->names[i]); fputc(']', o); }
    fputc('\n', o);
    dump_node(n->a, ind + 1, "a", o);
    dump_node(n->b, ind + 1, "b", o);
    dump_node(n->c, ind + 1, "c", o);
    dump_node(n->d, ind + 1, "d", o);
    for (int i = 0; i < n->count; i++) dump_node(n->items[i], ind + 1, NULL, o);
}

void vy_dump_ast(const Node *program, FILE *o) { dump_node(program, 0, NULL, o); }
