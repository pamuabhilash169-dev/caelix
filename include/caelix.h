#ifndef CAELIX_H
#define CAELIX_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <setjmp.h>

#define CAELIX_VERSION "3.13.0"

/* ---------------------------------------------------------------- memory.c */
void *vy_malloc(size_t n);
void *vy_calloc(size_t n, size_t sz);
void *vy_realloc(void *p, size_t n);
char *vy_strdup(const char *s);
char *vy_strndup(const char *s, size_t n);
char *vy_format(const char *fmt, ...);

/* ----------------------------------------------------------------- error.c */
typedef struct ErrCtx {
    jmp_buf jb;
    struct ErrCtx *prev;
    int call_depth;
    const char *file;
    int root_top;               /* GC temp-root stack height at try time */
    unsigned long env_serial;   /* environments newer than this are dead after an error */
} ErrCtx;

extern ErrCtx *vy_err_top;
extern char vy_err_msg[2048];
extern const char *vy_current_file;
extern bool vy_show_prompts;  /* -p: print the REPL prompts even when input is not a terminal (used by Caelix IDLE) */
extern char *vy_exe_dir;      /* directory of the running executable (NULL if unknown); used to find ../share/caelix/stdlib */
extern const char *vy_parse_file;
int vy_edit_distance(const char *a, const char *b);   /* Damerau-Levenshtein (adjacent swaps cost 1) */
bool vy_near(const char *typed, const char *candidate);  /* close enough to suggest? */
const char *vy_keyword_hint(const char *word);           /* "did you mean ..." text or NULL */
extern int vy_err_line;          /* 0 for syntax errors */
void vy_register_source(const char *file, const char *src);

_Noreturn void vy_syntax_error(const char *file, int line, int col, const char *fmt, ...);
_Noreturn void vy_runtime_error(int line, const char *fmt, ...);
#define rt_error vy_runtime_error

/* ---------------------------------------------------------------- lexer.c */
typedef enum {
    T_EOF, T_NEWLINE, T_INT, T_FLOAT, T_STRING, T_IDENT,
    /* keywords */
    T_DISPLAY, T_ASK, T_IF, T_ELIF, T_ELSE, T_WHILE, T_FOR, T_IN,
    T_REPEAT, T_FOREVER, T_PASS, T_SKIP, T_STOP, T_FUNCTION, T_GIVE, T_CLASS,
    T_TRY, T_CATCH, T_FINALLY, T_USE, T_AND, T_OR, T_NOT, T_TRUE, T_FALSE, T_NULL, T_LET, T_MUT,
    /* operators */
    T_PLUS, T_MINUS, T_STAR, T_SLASH, T_PERCENT, T_POW,
    T_EQ, T_NE, T_GT, T_LT, T_GE, T_LE,
    T_ASSIGN, T_PLUS_EQ, T_MINUS_EQ, T_STAR_EQ, T_SLASH_EQ,
    T_LPAREN, T_RPAREN, T_LBRACKET, T_RBRACKET, T_LBRACE, T_RBRACE,
    T_COMMA, T_DOT, T_COLON,
    T_INC, T_DEC,                      /* postfix x++ / x-- (statements and expressions) */
    T_AMP, T_PIPE, T_CARET, T_SHL, T_SHR, T_TILDE,   /* bitwise: & | ^ << >> ~ */
    T_DOLLAR, T_DOLLAR_EQ,             /* floor division: $ and $= ( // stays a comment ) */
    T_SEMI,                            /* ; chains string operators: capitalize;reverse("abc") */
    T_INDENT, T_DEDENT                 /* block structure, produced by the lexer from leading spaces */
} TokType;

typedef struct {
    TokType type;
    int line, col;
    char *text;      /* lexeme; for strings: raw contents between the quotes */
    long long ival;
    double fval;
} Token;

typedef struct { Token *toks; int count; } TokenList;

/* indent_mode: produce INDENT/DEDENT tokens from leading spaces (2 spaces per level, no tabs).
 * Pass false for a single expression (string interpolation, highlighting). */
#define CAELIX_INDENT_WIDTH 2
const char *vy_token_name(int t);
const char *vy_node_name(int kind);
void vy_dump_tokens(const char *src, const char *file, FILE *out);
TokenList lex_source(const char *src, const char *file, int start_line, bool indent_mode);

/* Result of running a statement: how control leaves it. Shared by the interpreter and compiled programs. */
typedef enum { SIG_NONE, SIG_STOP, SIG_SKIP, SIG_GIVE } Sig;
struct Env;

/* -------------------------------------------------------------------- ast.c */
typedef enum {
    N_INT, N_FLOAT, N_STR, N_BOOL, N_NULL, N_INTERP, N_IDENT, N_LIST, N_MAP,
    N_BINARY, N_UNARY, N_AND, N_OR, N_CALL, N_INDEX, N_MEMBER, N_ASK,
    N_DISPLAY, N_STROP, N_ASSIGN, N_EXPR, N_IF, N_WHILE, N_FOR_RANGE, N_FOR_EACH,
    N_REPEAT, N_LOOP, N_PASS, N_STOP, N_SKIP, N_FUNC, N_GIVE, N_CLASS, N_TRY,
    N_USE, N_BLOCK,
    N_POSTFIX                      /* x++ / x-- inside an expression: the value is the old one (op: T_INC / T_DEC) */
} NodeKind;

typedef struct Node {
    NodeKind kind;
    int line;
    int op;
    char *name;
    const char *file;            /* source file the node came from */
    char *tname;                 /* optional declared type (typed variables) */
    long long i;
    double f;
    struct Node *a, *b, *c, *d;
    struct Node **items;
    int count, cap;
    char **names;                /* function parameters */
    int nnames, ncap;
    void (*cfn)(void);           /* compiled code (`caelix build`): body of a function, or initializer of a field.
                                    NULL for nodes that come from the parser. Cast back by interpreter.c only. */
    const void *cframe;          /* compiled functions: the VycFrame describing their call frame */
    const void *irfn;            /* functions run by the IR virtual machine (vm.c): the IrFunc holding the body / initializer */
    void *lo_scope, *lo_aux;     /* annotations written by the resolver (lower.c); unused by the interpreter */
} Node;

Node *node_new(NodeKind kind, int line);
void node_add(Node *parent, Node *child);
void node_add_name(Node *n, char *name);

/* ---------------------------------------------------------------- parser.c */
Node *parse_source(const char *src, const char *file, int start_line);
bool vy_is_expression(const char *src);   /* true if src is exactly one valid expression */
bool vy_is_string_op(const char *word, size_t len);   /* uppercase, lowercase, capitalize, shred, reverse, length, ridiculous */

/* ------------------------------------------------------------ highlight.c */
enum { HL_NONE, HL_KEYWORD, HL_CMD, HL_BUILTIN, HL_LITERAL, HL_NUMBER, HL_STRING,
       HL_ESCAPE, HL_INTERP, HL_COMMENT, HL_FUNC, HL_CLASS };
bool hl_enabled(void);                     /* false when NO_COLOR is set */
void hl_classify(const char *s, size_t len, unsigned char *cls, bool *in_block_comment);
char *hl_render(const char *s, const unsigned char *cls, size_t from, size_t to);   /* malloc'd */
char *hl_line(const char *s);              /* classify + render one line (malloc'd) */
void hl_print_source(const char *src, FILE *out);

/* ---------------------------------------------------------------- edit.c */
bool edit_available(void);                 /* interactive terminal that can do line editing */
char *edit_line(const char *prompt, const char *initial);   /* malloc'd line (starts as `initial`); NULL at EOF; "\x03" if Ctrl-C */

/* -------------------------------------------------------------- runtime.c */
typedef enum {
    V_NULL, V_BOOL, V_INT, V_FLOAT, V_STR, V_LIST, V_MAP,
    V_FUNC, V_CLASS, V_INST, V_NATIVE,
    V_UNSET                       /* an environment slot that holds no variable (only inside compiled-code frames) */
} VType;

/* Garbage-collected object header (first member of every GC object). */
typedef enum { GC_STR, GC_LIST, GC_MAP, GC_FUNC, GC_CLASS, GC_INST } GcKind;
typedef struct GcHdr { struct GcHdr *next; unsigned kind; unsigned mark; } GcHdr;

struct List; struct Map; struct Func; struct Class; struct Instance; struct Native;

typedef struct Value {
    VType t;
    union {
        bool b;
        long long i;
        double f;
        char *s;
        struct List *list;
        struct Map *map;
        struct Func *fn;
        struct Class *cls;
        struct Instance *inst;
        const struct Native *native;
    } as;
} Value;

typedef struct List { GcHdr gc; Value *items; int count, cap; } List;
typedef struct Map { GcHdr gc; char **keys; Value *vals; int count, cap; int *idx; int idxcap; /* hash index, built lazily for larger maps */ } Map;

#define ENV_INLINE 6
typedef struct Env {
    struct Env *parent;
    struct Env *prev, *next;     /* registry of live environments (GC roots) */
    unsigned long serial;
    const char **names;
    Value *vals;
    unsigned *hashes;            /* hash of each name: a mismatch is rejected without strcmp */
    int count, cap;
    bool slots;                  /* a compiled-code frame: names/hashes are static tables, vals[i] is V_UNSET until assigned */
    unsigned char *ro;           /* NULL, or one flag per slot: 1 = declared with `let` (read-only); allocated on first use */
    bool captured;   /* referenced by a closure: must not be freed */
    bool builtin;    /* root environment holding built-ins */
    const char *inl_names[ENV_INLINE];     /* first few variables live inside the Env itself: no extra allocation */
    Value inl_vals[ENV_INLINE];
    unsigned inl_hashes[ENV_INLINE];
} Env;

typedef struct Func { GcHdr gc; Node *decl; Env *env; bool bound; Value self; struct Class *owner; } Func;
typedef struct Class { GcHdr gc; const char *name; Node *decl; Env *env; struct Class *parent; } Class;
typedef struct Instance { GcHdr gc; Class *cls; Map *fields; } Instance;
typedef struct Native {
    const char *name;
    int min_args, max_args;      /* max_args < 0: variadic */
    Value (*fn)(Value *args, int argc, int line);
} Native;

Value v_null(void);
Value v_bool(bool b);
Value v_int(long long i);
Value v_float(double f);
Value v_str(char *owned);
Value v_list(List *l);
Value v_map(Map *m);

const char *type_name(Value v);
char *value_to_string(Value v, bool quoted);
bool value_truthy(Value v);
bool value_equals(Value a, Value b);

List *list_new(void);
void list_push(List *l, Value v);
Map *map_new(void);
int map_find(Map *m, const char *key);
void map_set(Map *m, const char *key, Value v);
void map_remove_at(Map *m, int i);                    /* deletes entry i, keeping insertion order */

Env *env_new(Env *parent);
unsigned vy_name_hash(const char *name);
bool env_get_h(Env *e, const char *name, unsigned hash, Value *out);          /* same, with the name's hash precomputed */
void env_define_h(Env *e, const char *name, unsigned hash, Value v);
int env_assign_h(Env *e, const char *name, unsigned hash, Value v);
bool env_get(Env *e, const char *name, Value *out);
void env_define(Env *e, const char *name, Value v);
int env_assign(Env *e, const char *name, Value v);                      /* returns 1 (and assigns nothing) when the variable is read-only */
void env_define_let(Env *e, const char *name, Value v);               /* define a read-only variable (`let`) */
void env_mark_captured(Env *e);
void env_release(Env *e);
void env_unwind(unsigned long serial);   /* free non-captured envs newer than serial */
extern Env *vy_env_head;
extern unsigned long vy_env_serial;

/* gc.c */
void *gc_new(GcKind kind, size_t size);          /* zeroed, registered object */
void gc_account(long delta);                     /* note extra bytes owned by an object */
void gc_safepoint(void);                         /* collect if enough was allocated */
extern size_t vy_gc_since, vy_gc_threshold;
extern bool vy_gc_stress;
static inline void vyc_safepoint(void) { if (__builtin_expect(vy_gc_since > vy_gc_threshold || vy_gc_stress, 0)) gc_safepoint(); }
size_t gc_collect(void);                         /* returns number of live objects */
void gc_mark_value(Value v);
void gc_add_root_callback(void (*cb)(void));
void root_push(Value v);
int root_top(void);
void root_restore(int top);

Value rt_binary(int op, Value l, Value r, int line);
Value rt_negate(Value v, int line);
Value rt_bitnot(Value v, int line);
extern int vy_max_depth;                              /* recursion limit (default 2000; system.set_depth changes it) */
extern int vy_depth_ceiling;                          /* largest limit the stack can carry (set by vy_run_big_stack) */
extern char *vy_stack_base;                           /* top of the stack the program runs on, and how many bytes of it may be used */
extern size_t vy_stack_limit, vy_stack_total;
int vy_run_big_stack(int (*fn)(void *), void *arg);    /* sysutil.c: run fn on a large stack so deep recursion works */
Value rt_string_op(const char *op, Value v, int line);
Value rt_convert_input(Value raw, const char *type, int line);   /* ask (int|float|bool) casts; raw is a String or Null */
const char *vy_canon_type(const char *name);                    /* any case: int Int INT, str String ... -> "Int" "String" ..., or NULL */
const char *vy_canon_ask_type(const char *name);                /* any case -> "int" "float" "bool" "str", or NULL */
bool vy_is_ask_type(const char *word, size_t len);                 /* int, float, bool, str */   /* the word.{x} / word."text" operations */
Value rt_index_get(Value obj, Value idx, int line);
void rt_index_set(Value obj, Value idx, Value val, int line);

void rt_define_builtins(Env *root);
Value rt_native_module(const char *name, int line);
Value http_module(void);                              /* http.c */
Value core_module(void);                              /* core.c */
Value date_module(void);                              /* date.c */
Value network_module(void);                           /* network.c */
Value database_module(void);                          /* database.c */
char *rt_json_stringify(Value v, int line);           /* malloc'd; raises on unencodable values */
Value rt_json_parse(const char *text, int line);
extern int vy_script_argc;
extern char **vy_script_argv;                         /* arguments after the script name */   /* v_null() if unknown */

/* ------------------------------------------------------------ interpreter.c */
void interp_init(const char *script_path);

void interp_repl(bool interactive);
char *vy_find_module_file(const char *name);          /* malloc'd path of a .clx module, or NULL */
char *vy_find_exe_dir(const char *argv0);             /* sysutil.c: directory of the running executable (malloc'd) */

/* A compiled function / module frame: the names of its variables in slot order (see src/lower.c). */
typedef struct VycFrame {
    int n;                        /* number of slots */
    const char *const *names;
    const unsigned *hashes;
    int nparams;
    const int *pslots;            /* slot of each parameter */
    int self_slot, cls_slot;      /* slots of `self` and `__class__` in a method, else -1 */
} VycFrame;
Env *vyc_frame_new(Env *parent, const VycFrame *fr);

/* ------------------------------------------------------------- compiler.c */
/* `caelix build prog.clx -o prog`: translates the AST to C and runs the system C compiler. argv[0] is "build". */
int vy_build_main(int argc, char **argv);

/* ------------------------------------------------------ compiled-code runtime
 * Everything below is called only by C generated by `caelix build` (src/compiler.c). Each function mirrors one
 * step of the tree-walking interpreter, so a compiled program behaves exactly like the interpreted one:
 * same evaluation order, same GC rooting, same error messages and line numbers. Shipped in libcaelix.a. */
typedef Sig (*VycBody)(Env *env);                     /* compiled function / module / try body */
typedef Value (*VycField)(Env *env);                  /* compiled class-field initializer */

/* Fast paths the generated code uses for Int/Float operands; everything else (and every error, including
 * overflow) goes through rt_binary, so results and messages are identical to the interpreter's. */
static inline Value vyc_mkint(long long x) { Value v = {V_INT, {0}}; v.as.i = x; return v; }
static inline Value vyc_mkbool(bool b) { Value v = {V_BOOL, {0}}; v.as.b = b; return v; }
static inline Value vyc_mkflt(double d) { Value v = {V_FLOAT, {0}}; v.as.f = d; return v; }
#define VYC_ARITH(fn, tok, ovf, fop) \
    static inline Value fn(Value l, Value r, int line) { \
        long long res; \
        if (l.t == V_INT && r.t == V_INT && !ovf(l.as.i, r.as.i, &res)) return vyc_mkint(res); \
        if (l.t == V_FLOAT && r.t == V_FLOAT) return vyc_mkflt(l.as.f fop r.as.f); \
        return rt_binary(tok, l, r, line); }
VYC_ARITH(vyc_add, T_PLUS, __builtin_add_overflow, +)
VYC_ARITH(vyc_sub, T_MINUS, __builtin_sub_overflow, -)
VYC_ARITH(vyc_mul, T_STAR, __builtin_mul_overflow, *)
#define VYC_CMP(fn, tok, op) \
    static inline Value fn(Value l, Value r, int line) { \
        if (l.t == V_INT && r.t == V_INT) return vyc_mkbool(l.as.i op r.as.i); \
        if (l.t == V_FLOAT && r.t == V_FLOAT) return vyc_mkbool(l.as.f op r.as.f); \
        return rt_binary(tok, l, r, line); }
VYC_CMP(vyc_lt, T_LT, <)
VYC_CMP(vyc_gt, T_GT, >)
VYC_CMP(vyc_le, T_LE, <=)
VYC_CMP(vyc_ge, T_GE, >=)
static inline Value vyc_eq(Value l, Value r, int line) {
    if (l.t == V_INT && r.t == V_INT) return vyc_mkbool(l.as.i == r.as.i);
    return rt_binary(T_EQ, l, r, line);
}
static inline Value vyc_ne(Value l, Value r, int line) {
    if (l.t == V_INT && r.t == V_INT) return vyc_mkbool(l.as.i != r.as.i);
    return rt_binary(T_NE, l, r, line);
}
static inline Value vyc_mod(Value l, Value r, int line) {
    if (l.t == V_INT && r.t == V_INT && r.as.i > 0 && l.as.i >= 0) return vyc_mkint(l.as.i % r.as.i);
    return rt_binary(T_PERCENT, l, r, line);
}
Value vyc_ident_slow(Env *env, const char *name, int line);            /* the error path of vyc_ident_h */
Value vyc_cur_slow(Env *env, const char *name, int line);
/* Variable read: walks the scope chain right here (names are compared by precomputed hash first). */
static inline bool vyc_lookup(Env *e, const char *name, unsigned h, Value *out) {
    for (; e; e = e->parent)
        for (int i = e->count - 1; i >= 0; i--)
            if (e->hashes[i] == h && e->vals[i].t != V_UNSET && (e->names[i] == name || !strcmp(e->names[i], name))) { *out = e->vals[i]; return true; }
    return false;
}
static inline Value vyc_ident_h(Env *env, const char *name, unsigned h, int line) {
    Value v;
    if (__builtin_expect(vyc_lookup(env, name, h, &v), 1)) return v;
    return vyc_ident_slow(env, name, line);
}
static inline Value vyc_cur_h(Env *env, const char *name, unsigned h, int line) {
    Value v;
    if (__builtin_expect(vyc_lookup(env, name, h, &v), 1)) return v;
    return vyc_cur_slow(env, name, line);
}
static inline bool vyc_truthy(Value v) { return v.t == V_BOOL ? v.as.b : value_truthy(v); }

/* The loop protocol and the operator dispatch. Shared by the C backend (cgen.c) and the IR virtual machine (vm.c):
 * there is exactly one definition of what each of these instructions does. */
static inline void vyc_rngchk(Value a, Value b, Value c, int has_step, int line) {
    if (a.t != V_INT || b.t != V_INT || c.t != V_INT) {
        if (has_step) rt_error(line, "range loop values must all be Int (got %s, %s, %s)", type_name(a), type_name(b), type_name(c));
        rt_error(line, "range loop values must all be Int (got %s, %s%s%s)", type_name(a), type_name(b), "", "");
    }
    if (c.as.i == 0) rt_error(line, "range loop step cannot be 0");
}
static inline Value vyc_rngtest(Value a, Value b, Value c) { return vyc_mkbool(c.as.i > 0 ? a.as.i <= b.as.i : a.as.i >= b.as.i); }
static inline bool vyc_rngstep(Value *a, Value c) { return !__builtin_add_overflow(a->as.i, c.as.i, &a->as.i); }
static inline Value vyc_iterchk(Value a, int line) {
    if (a.t != V_LIST && a.t != V_STR && a.t != V_MAP)
        rt_error(line, "cannot loop over a value of type %s (use 'for i in a, b' for number ranges)", type_name(a));
    return vyc_mkint(a.t == V_STR ? (long long)strlen(a.as.s) : 0);
}
static inline bool vyc_iternext(Value *item, Value it, Value *k, Value len) {
    size_t i = (size_t)k->as.i;
    if (it.t == V_LIST) { if (i >= (size_t)it.as.list->count) return false; *item = it.as.list->items[i]; }
    else if (it.t == V_STR) { if (i >= (size_t)len.as.i) return false; *item = v_str(vy_strndup(it.as.s + i, 1)); }
    else { if (i >= (size_t)it.as.map->count) return false; *item = v_str(vy_strdup(it.as.map->keys[i])); }
    k->as.i++;
    return true;
}
static inline void vyc_repchk(Value a, int line) { if (a.t != V_INT) rt_error(line, "repeat count must be an Int, got %s", type_name(a)); }
static inline Value vyc_binop(int tok, Value l, Value r, int line) {
    switch (tok) {
        case T_PLUS: return vyc_add(l, r, line); case T_MINUS: return vyc_sub(l, r, line); case T_STAR: return vyc_mul(l, r, line);
        case T_LT: return vyc_lt(l, r, line); case T_GT: return vyc_gt(l, r, line); case T_LE: return vyc_le(l, r, line); case T_GE: return vyc_ge(l, r, line);
        case T_EQ: return vyc_eq(l, r, line); case T_NE: return vyc_ne(l, r, line); case T_PERCENT: return vyc_mod(l, r, line);
        default: return rt_binary(tok, l, r, line);
    }
}

/* the interactive session prints the value of an expression statement through this hook (set by the REPL) */
extern void (*vy_echo_hook)(Value v);

/* ------------------------------------------------------------- vm.c: the IR virtual machine (direct execution) */
int vm_run_main(Node *program, const char *file, const char *src);          /* run a parsed program: lower to IR, then interpret the IR */
Sig vm_call_body(const void *irfn, Env *frame);                              /* run a function body (IrFunc) in a call frame */
Value vm_call_field(const void *irfn, Env *instance_env);                    /* run a class field initializer */
int interp_run(Node *program);                                             /* the AST tree-walking backend: `caelix dev_ops -tree_walk_int` */
extern bool vy_use_ast_engine;
void vy_dump_ast(const Node *program, FILE *out);
Env *vm_run_module(Node *prog, const char *path, const char *src);          /* run a module body; returns its frame (the exports) */
void vm_repl_exec(Node *chunk, const char *name, const char *src);          /* one REPL input in the persistent top-level scope */
Env *vy_main_env(void);
Env *vy_root_env(void);
void vyc_env_extend(Env *e, const char *name, unsigned hash);               /* append an unassigned variable (REPL: the top-level scope grows) */

typedef struct { char *p; size_t len, cap; } VycBuf;  /* string interpolation buffer */
void vyc_buf_init(VycBuf *b);
void vyc_buf_lit(VycBuf *b, const char *s);
void vyc_buf_val(VycBuf *b, Value v);
Value vyc_buf_done(VycBuf *b);

Value vyc_ident(Env *env, const char *name, int line);                 /* variable read (with "did you mean") */
void vyc_set_ro(Env *e, int slot);                                      /* `let`: the slot becomes read-only */
void vyc_immutable(int line, const char *name);                         /* raises the "cannot change a let variable" error */
Value vyc_cur(Env *env, const char *name, int line);                   /* current value for `x += 1` */
Value vyc_load_dyn(Env *cur, const char *name, unsigned hash, int line, int cur_mode);   /* variable read by name (no candidate was assigned) */
Value vyc_apply_type(const char *type, Value v, const char *var, int line);
Value vyc_member(Value obj, const char *name, int line);
Value vyc_super_member(Env *env, const char *name, int line);
void vyc_set_member(Value obj, const char *name, Value v, int line);
Value vyc_call(Value callee, int argc, Value *args, int line);
Value vyc_ask(const Value *prompt, const char *type, int line);
void vyc_display(char **parts, int n, const Value *sep, int line);     /* takes ownership of parts[] */
void vyc_set_ret(Value v);                                              /* `give` */

Node *vyc_decl_func(const char *name, const char *file, int line, int nparams, const char **params, VycBody body, const VycFrame *frame);
Node *vyc_decl_field(const char *name, const char *type, int line, VycField init);
Node *vyc_decl_class(const char *name, int line, int nitems, Node **items);
void vyc_define_func(Env *cur, Env *where, int slot, Node *decl);                       /* closure over `cur`, stored in where->vals[slot] */
void vyc_define_class(Env *cur, Env *where, int slot, Node *decl, const char *parent, int line);

/* try with a finally block, shared by every engine. part(u, 0) runs the try block, 1 the catch block, 2 finally. */
Sig vy_try_finally(Sig (*part)(void *u, int which), void *u, bool has_catch);
/* the same for compiled C programs; handler may be NULL */
Sig vyc_try_finally(Sig (*body)(Env *), Sig (*handler)(Env *), Sig (*fin)(Env *), Env *env);
void vyc_ctx_init(ErrCtx *c);                          /* try/catch support */
void vyc_ctx_unwind(ErrCtx *c);

void vyc_register_module(const char *name, const char *path, const char *src, VycBody body, const VycFrame *frame);
Value vyc_load_module(const char *name, int line);
int vyc_run(int argc, char **argv, const char *file, const char *src, void (*setup)(void), VycBody main_body, const VycFrame *main_frame);

#endif
