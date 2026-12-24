/*
 * lower.c: the resolver and the lowering from the AST to the IR (ir.h).
 *
 * Caelix scoping is dynamic in one respect: `x = v` updates the nearest enclosing variable x that exists at that
 * moment, and creates x in the current scope only if there is none. A compiler that wants variables in fixed slots
 * therefore has to be exact about "exists at that moment". That is what this file does.
 *
 *  1. Scopes. Every function, module, block, loop iteration and catch clause is a scope. A scope DECLARES the
 *     variables it may create. A scope that declares nothing needs no frame at run time; a scope that declares
 *     something gets a frame whose slots are those variables (a slot is "unset" until it is first assigned).
 *  2. Analysis, two passes over the same walk (an_*). Pass 1 declares every assigned name in its scope: a safe
 *     superset. Pass 2 tracks "definitely assigned" facts (parameters, earlier statements of the same or an enclosing
 *     scope) and uses pass 1 as an oracle ("could any other scope on the chain hold this name?"). A plain
 *     assignment to a name that is definitely assigned in an enclosing scope cannot create a variable, so it
 *     declares nothing; every variable use is annotated with the innermost scope that definitely holds it.
 *  3. Lowering (lo_*). Each use becomes a list of candidate slots (hops up the frame chain, slot index), innermost
 *     first, cut off at the scope known to hold the variable. The generated check order reproduces the
 *     interpreter's search exactly, and the checks vanish whenever the facts prove them unnecessary.
 *
 * Deliberate difference from the interpreter: `x += 1` where x exists only as a built-in cannot create a local
 * (see IR_STORE with no candidates); that program is already an error in practice (a built-in is a function).
 */
#include "ir.h"

#define DYN_SITE ((void *)1)      /* lo_aux value: resolve this name by lookup at run time (class field initializers) */

/* ------------------------------------------------------------------------------------------ scopes */
typedef enum { SC_MODULE, SC_FUNC, SC_BLOCK } ScKind;
typedef struct Scope {
    struct Scope *parent;
    ScKind kind;
    bool method;
    const char **names; int n, cap;        /* declared variables, in order of first declaration = slot order */
    const char **d1; int nd1;              /* pass 1 result: a superset of `names` */
    const char **lets; int nlets, caplets; /* names declared with `let` in this scope (their stores must check) */
    IrFrame *frame;
    int ev;                                /* environment variable of this scope in the function being lowered */
} Scope;

static Scope **all_scopes;
static int n_scopes, cap_scopes;

static Scope *scope_new(Scope *parent, ScKind kind) {
    Scope *s = vy_calloc(1, sizeof *s);
    s->parent = parent; s->kind = kind;
    if (n_scopes == cap_scopes) { cap_scopes = cap_scopes ? cap_scopes * 2 : 64; all_scopes = vy_realloc(all_scopes, (size_t)cap_scopes * sizeof *all_scopes); }
    all_scopes[n_scopes++] = s;
    return s;
}
static int slot_of(const Scope *s, const char *name) {
    for (int i = 0; i < s->n; i++) if (!strcmp(s->names[i], name)) return i;
    return -1;
}
static void declare(Scope *s, const char *name) {
    if (slot_of(s, name) >= 0) return;
    if (s->n == s->cap) { s->cap = s->cap ? s->cap * 2 : 8; s->names = vy_realloc(s->names, (size_t)s->cap * sizeof *s->names); }
    s->names[s->n++] = name;
}
static void declare_let(Scope *s, const char *name) {
    for (int i = 0; i < s->nlets; i++) if (!strcmp(s->lets[i], name)) return;
    if (s->nlets == s->caplets) { s->caplets = s->caplets ? s->caplets * 2 : 4; s->lets = vy_realloc(s->lets, (size_t)s->caplets * sizeof *s->lets); }
    s->lets[s->nlets++] = name;
}
static bool has_let(const Scope *s, const char *name) {
    for (int i = 0; i < s->nlets; i++) if (!strcmp(s->lets[i], name)) return true;
    return false;
}
static bool materialized(const Scope *s) { return s->kind != SC_BLOCK || s->n > 0; }

/* ------------------------------------------------------------------------------------------ analysis */
typedef struct { Scope *s; const char *name; } Fact;
typedef struct { int run; Fact *f; int nf, cap; } An;

static void fact_add(An *A, Scope *s, const char *name) {
    if (A->run != 2) return;
    if (A->nf == A->cap) { A->cap = A->cap ? A->cap * 2 : 64; A->f = vy_realloc(A->f, (size_t)A->cap * sizeof *A->f); }
    A->f[A->nf].s = s; A->f[A->nf].name = name; A->nf++;
}
static Scope *fact_find(const An *A, const char *name) {
    if (A->run != 2) return NULL;
    for (int i = A->nf - 1; i >= 0; i--) if (!strcmp(A->f[i].name, name)) return A->f[i].s;
    return NULL;
}
/* could a scope above s (in pass 1's superset) hold `name`? */
static bool d1_other(const Scope *s, const char *name) {
    for (const Scope *t = s->parent; t; t = t->parent)
        for (int i = 0; i < t->nd1; i++) if (!strcmp(t->d1[i], name)) return true;
    return false;
}

static Scope *scope_for(An *A, Node *n, Scope *parent, ScKind kind) {
    Scope *s;
    if (A->run == 1) { s = scope_new(parent, kind); n->lo_scope = s; }
    else { s = n->lo_scope; s->n = 0; s->nlets = 0; }
    return s;
}

static void an_stmt(An *A, Scope *S, Node *n);

static void an_expr(An *A, Scope *S, Node *n, bool dyn) {
    if (!n) return;
    if (n->kind == N_IDENT) { n->lo_aux = dyn ? DYN_SITE : (A->run == 2 ? fact_find(A, n->name) : NULL); return; }
    if (n->kind == N_MEMBER && n->a && n->a->kind == N_IDENT && !strcmp(n->a->name, "super")) return;
    an_expr(A, S, n->a, dyn); an_expr(A, S, n->b, dyn); an_expr(A, S, n->c, dyn); an_expr(A, S, n->d, dyn);
    for (int i = 0; i < n->count; i++) an_expr(A, S, n->items[i], dyn);
}

static void an_block(An *A, Scope *S, Node *blk) { for (int i = 0; i < blk->count; i++) an_stmt(A, S, blk->items[i]); }

static void an_function(An *A, Scope *S, Node *fn, bool method) {
    int mark = A->nf;
    Scope *F = scope_for(A, fn, S, SC_FUNC);
    F->method = method;
    for (int i = 0; i < fn->nnames; i++) { declare(F, fn->names[i]); fact_add(A, F, fn->names[i]); }
    if (method) { declare(F, "self"); declare(F, "__class__"); }
    an_block(A, F, fn->d);
    A->nf = mark;
}

static void an_iteration(An *A, Scope *S, Node *body, const char *var) {
    int mark = A->nf;
    Scope *B = scope_for(A, body, S, SC_BLOCK);
    if (var) { declare(B, var); fact_add(A, B, var); }
    an_block(A, B, body);
    A->nf = mark;
}

static void an_stmt(An *A, Scope *S, Node *n) {
    switch (n->kind) {
        case N_EXPR: an_expr(A, S, n->a, false); break;
        case N_DISPLAY:
            for (int i = 0; i < n->count; i++) an_expr(A, S, n->items[i], false);
            an_expr(A, S, n->a, false);
            break;
        case N_GIVE: an_expr(A, S, n->a, false); break;
        case N_ASSIGN: {
            Node *tg = n->a;
            if (tg->kind == N_IDENT) {
                an_expr(A, S, n->b, false);
                Scope *def = fact_find(A, tg->name);
                tg->lo_aux = def;
                if (n->op != T_ASSIGN) break;                           /* `x += 1` needs an existing x: it declares nothing */
                if (n->tname || n->i) { declare(S, tg->name); fact_add(A, S, tg->name); if (n->i) declare_let(S, tg->name); }
                else if (!def) {
                    declare(S, tg->name);
                    if (A->run == 2 && !d1_other(S, tg->name)) fact_add(A, S, tg->name);
                }
            } else {
                an_expr(A, S, tg->a, false); an_expr(A, S, tg->b, false); an_expr(A, S, n->b, false);
            }
            break;
        }
        case N_BLOCK: {
            int mark = A->nf;
            Scope *B = scope_for(A, n, S, SC_BLOCK);
            an_block(A, B, n);
            A->nf = mark;
            break;
        }
        case N_IF: {
            an_expr(A, S, n->a, false);
            an_iteration(A, S, n->b, NULL);
            if (n->c) { int mark = A->nf; an_stmt(A, S, n->c); A->nf = mark; }
            break;
        }
        case N_WHILE: an_expr(A, S, n->a, false); an_iteration(A, S, n->d, NULL); break;
        case N_LOOP: an_iteration(A, S, n->d, NULL); break;
        case N_REPEAT: an_expr(A, S, n->a, false); an_iteration(A, S, n->d, NULL); break;
        case N_FOR_RANGE:
            an_expr(A, S, n->a, false); an_expr(A, S, n->b, false); an_expr(A, S, n->c, false);
            an_iteration(A, S, n->d, n->name);
            break;
        case N_FOR_EACH: an_expr(A, S, n->a, false); an_iteration(A, S, n->d, n->name); break;
        case N_TRY: {
            an_iteration(A, S, n->a, NULL);
            if (n->b) an_iteration(A, S, n->b, n->name);
            if (n->c) an_iteration(A, S, n->c, NULL);
            break;
        }
        case N_FUNC:
            declare(S, n->name); fact_add(A, S, n->name);               /* a call can only happen after this ran */
            an_function(A, S, n, false);
            break;
        case N_CLASS:
            declare(S, n->name); fact_add(A, S, n->name);
            for (int i = 0; i < n->count; i++) {
                Node *m = n->items[i];
                if (m->kind == N_FUNC) an_function(A, S, m, true);
                else if (m->kind == N_ASSIGN) an_expr(A, S, m->b, true);
            }
            break;
        case N_USE: declare(S, n->name); fact_add(A, S, n->name); break;
        default: break;
    }
}

static void copy_pass1(void) {
    for (int i = 0; i < n_scopes; i++) {               /* pass 1's answer, kept as the oracle for pass 2 */
        Scope *s = all_scopes[i];
        s->nd1 = s->n;
        s->d1 = vy_malloc((size_t)(s->n ? s->n : 1) * sizeof *s->d1);
        for (int k = 0; k < s->n; k++) s->d1[k] = s->names[k];
    }
}

/* `reuse`: the interactive session's top-level scope, which keeps its variables between inputs (it only grows) */
static void analyze(Node *prog, Scope *reuse) {
    Scope *M = reuse ? reuse : scope_new(NULL, SC_MODULE);
    prog->lo_scope = M;
    An A = {0};
    A.run = 1;
    an_block(&A, M, prog);
    copy_pass1();
    A.run = 2;
    if (!reuse) { M->n = 0; M->nlets = 0; }
    an_block(&A, M, prog);
    free(A.f);
}

static Scope *repl_scope = NULL;

/* ------------------------------------------------------------------------------------------ lowering */
typedef struct {
    Scope *outer;                  /* scope in which the loop statement stands */
    int stop_lbl, skip_lbl;
} Loop;

typedef struct {
    IrProgram *P;
    IrFunc *fn;
    Scope *scope;                  /* innermost lexical scope at this point */
    Scope *base;                   /* scope whose frame this function was entered with (not released by it) */
    int cur_ev;                    /* innermost environment: -1 = entry environment */
    bool dyn;                      /* class field initializer: names are looked up at run time */
    bool repl;                     /* an interactive input: the value of a top-level expression statement is echoed */
    Loop loops[64];
    int nloops;
} Lo;

static IrInst *emit(Lo *L, IrOp op, int line) {
    IrInst *in = ir_emit(L->fn, op, line);
    in->ev = L->cur_ev;
    return in;
}
static void place(Lo *L, int label, int line) { IrInst *in = emit(L, IR_LABEL, line); in->i = label; }
static void jump(Lo *L, int label, int line) { IrInst *in = emit(L, IR_JMP, line); in->i = label; }

static bool has_call(const Node *n) {
    if (!n) return false;
    if (n->kind == N_CALL) return true;
    if (has_call(n->a) || has_call(n->b) || has_call(n->c) || has_call(n->d)) return true;
    for (int i = 0; i < n->count; i++) if (has_call(n->items[i])) return true;
    return false;
}

static int compound_op(int op) {
    switch (op) { case T_PLUS_EQ: return T_PLUS; case T_MINUS_EQ: return T_MINUS; case T_STAR_EQ: return T_STAR; case T_DOLLAR_EQ: return T_DOLLAR; default: return T_SLASH; }
}

static IrFrame *frame_of(Lo *L, Scope *S) {
    if (!S->frame) {
        int np = 0, *ps = NULL, self = -1, cls = -1;
        S->frame = NULL;
        (void)np; (void)ps;
        S->frame = ir_frame_new(L->P, S->n, S->names, 0, NULL, -1, -1);
        (void)self; (void)cls;
    }
    return S->frame;
}

typedef struct { Scope *saved_scope; int saved_ev; bool pushed; } Enter;

static Enter enter(Lo *L, Scope *B, int line) {
    Enter e = { L->scope, L->cur_ev, false };
    if (materialized(B)) {
        int ev = L->fn->nenvs++;
        IrInst *in = emit(L, IR_ENVPUSH, line);
        in->i = ev;
        in->frame = frame_of(L, B);
        B->ev = ev;
        L->cur_ev = ev;
        e.pushed = true;
    }
    L->scope = B;
    return e;
}
static void leave(Lo *L, Enter e, int line) {
    if (e.pushed) { IrInst *in = emit(L, IR_ENVPOP, line); in->i = L->cur_ev; }
    L->scope = e.saved_scope;
    L->cur_ev = e.saved_ev;
}
/* releases the frames of the scopes between the current one and `until` (exclusive): used before jumping out */
static void pops_until(Lo *L, Scope *until, int line) {
    for (Scope *t = L->scope; t && t != until; t = t->parent)
        if (t->kind == SC_BLOCK && materialized(t)) { IrInst *in = emit(L, IR_ENVPOP, line); in->i = t->ev; }
}

/* the candidates for `name` seen from scope S, innermost first, ending at `def` (a scope known to hold it) */
static int cands_for(Scope *S, const char *name, const Scope *def, IrRef *out, int max) {
    int n = 0, hops = 0;
    for (Scope *t = S; t; t = t->parent) {
        if (!materialized(t)) continue;
        int idx = slot_of(t, name);
        if (idx >= 0 && n < max) { out[n].depth = hops; out[n].slot = idx; out[n].ro = has_let(t, name); n++; if (t == def) break; }
        hops++;
    }
    return n;
}

static int lo_expr(Lo *L, Node *n);
static void emit_store(Lo *L, Node *tg, int v, int line);
static void lo_stmt(Lo *L, Node *n);
static int lower_function(Lo *L, Node *d, bool method);

static int lo_load(Lo *L, Node *id, int flags) {
    int line = id->line, d = ir_reg(L->fn);
    if (L->dyn || id->lo_aux == DYN_SITE) {
        IrInst *in = emit(L, IR_LOADDYN, line);
        in->d = d; in->s = id->name;
        return d;
    }
    const Scope *def = id->lo_aux;
    IrRef refs[64];
    int n = cands_for(L->scope, id->name, def, refs, 64);
    if (n == 0) { IrInst *in = emit(L, IR_LOADDYN, line); in->d = d; in->s = id->name; return d; }
    IrInst *in = emit(L, IR_LOAD, line);
    in->d = d; in->s = id->name; in->flags = flags | (def ? 0 : IRF_DYN);
    in->ncands = n; in->cands = vy_malloc((size_t)n * sizeof(IrRef));
    memcpy(in->cands, refs, (size_t)n * sizeof(IrRef));
    return d;
}

static int konst(Lo *L, IrOp op, int line, long long i) {
    int d = ir_reg(L->fn);
    IrInst *in = emit(L, op, line);
    in->d = d; in->i = i;
    return d;
}

static void root_guard_begin(Lo *L, int line, int *mark, int reg) {
    *mark = L->fn->nmarks++;
    IrInst *m = emit(L, IR_ROOTMARK, line); m->i = *mark;
    IrInst *p = emit(L, IR_ROOTPUSH, line); p->a = reg;
}
static void root_guard_end(Lo *L, int line, int mark) { IrInst *r = emit(L, IR_ROOTRESTORE, line); r->i = mark; }

static int lo_expr(Lo *L, Node *n) {
    int line = n->line;
    switch (n->kind) {
        case N_INT: return konst(L, IR_CINT, line, n->i);
        case N_FLOAT: { int d = ir_reg(L->fn); IrInst *in = emit(L, IR_CFLT, line); in->d = d; in->f = n->f; return d; }
        case N_STR: { int d = ir_reg(L->fn); IrInst *in = emit(L, IR_CSTR, line); in->d = d; in->s = n->name; return d; }
        case N_BOOL: return konst(L, IR_CBOOL, line, n->i != 0);
        case N_NULL: return konst(L, IR_CNULL, line, 0);
        case N_INTERP: {
            int id = L->fn->nbufs++;
            IrInst *b = emit(L, IR_BUFBEGIN, line); b->i = id;
            for (int i = 0; i < n->count; i++) {
                Node *p = n->items[i];
                if (p->kind == N_STR) { IrInst *l = emit(L, IR_BUFLIT, line); l->i = id; l->s = p->name; }
                else { int r = lo_expr(L, p); IrInst *v = emit(L, IR_BUFVAL, line); v->i = id; v->a = r; }
            }
            int d = ir_reg(L->fn);
            IrInst *e = emit(L, IR_BUFEND, line); e->d = d; e->i = id;
            return d;
        }
        case N_IDENT: return lo_load(L, n, 0);
        case N_LIST: case N_MAP: {
            bool is_map = n->kind == N_MAP;
            int d = ir_reg(L->fn), mark = L->fn->nmarks++;
            IrInst *m = emit(L, IR_ROOTMARK, line); m->i = mark;
            IrInst *c = emit(L, is_map ? IR_MAP : IR_LIST, line); c->d = d;
            if (is_map) {
                for (int i = 0; i + 1 < n->count; i += 2) {
                    int v = lo_expr(L, n->items[i + 1]);
                    IrInst *s = emit(L, IR_MAPSET, line); s->d = d; s->a = v; s->s = n->items[i]->name;
                }
            } else {
                for (int i = 0; i < n->count; i++) { int v = lo_expr(L, n->items[i]); IrInst *s = emit(L, IR_LISTADD, line); s->d = d; s->a = v; }
            }
            root_guard_end(L, line, mark);
            return d;
        }
        case N_BINARY: {
            bool guard = has_call(n->b);                  /* only a call in the right operand can run a collection */
            int mark = 0;
            int l = lo_expr(L, n->a);
            if (guard) root_guard_begin(L, line, &mark, l);
            int r = lo_expr(L, n->b);
            if (guard) root_guard_end(L, line, mark);
            int d = ir_reg(L->fn);
            IrInst *in = emit(L, IR_BIN, line); in->d = d; in->a = l; in->b = r; in->tok = n->op;
            return d;
        }
        case N_POSTFIX: {                                    /* x++ / x--: store the new value, the result is the old one */
            Node *tg = n->a;
            int tok = n->op == T_INC ? T_PLUS : T_MINUS;
            int one = konst(L, IR_CINT, line, 1), old, nv = ir_reg(L->fn);
            if (tg->kind == N_IDENT) {
                old = lo_load(L, tg, IRF_CUR);
                IrInst *b = emit(L, IR_BIN, line); b->d = nv; b->a = old; b->b = one; b->tok = tok;
                emit_store(L, tg, nv, line);
            } else if (tg->kind == N_INDEX) {
                int mark = L->fn->nmarks++;
                int obj = lo_expr(L, tg->a);
                IrInst *m = emit(L, IR_ROOTMARK, line); m->i = mark;
                IrInst *p = emit(L, IR_ROOTPUSH, line); p->a = obj;
                int idx = lo_expr(L, tg->b);
                root_guard_end(L, line, mark);
                old = ir_reg(L->fn);
                IrInst *g = emit(L, IR_INDEX, line); g->d = old; g->a = obj; g->b = idx;
                IrInst *b = emit(L, IR_BIN, line); b->d = nv; b->a = old; b->b = one; b->tok = tok;
                IrInst *st = emit(L, IR_SETINDEX, line); st->a = obj; st->b = idx; st->c = nv;
            } else {
                int obj = lo_expr(L, tg->a);
                old = ir_reg(L->fn);
                IrInst *g = emit(L, IR_MEMBER, line); g->d = old; g->a = obj; g->s = tg->name;
                IrInst *b = emit(L, IR_BIN, line); b->d = nv; b->a = old; b->b = one; b->tok = tok;
                IrInst *st = emit(L, IR_SETMEMBER, line); st->a = obj; st->b = nv; st->s = tg->name;
            }
            return old;
        }
        case N_UNARY: {
            int v = lo_expr(L, n->a), d = ir_reg(L->fn);
            IrInst *in = emit(L, IR_UN, line); in->d = d; in->a = v; in->tok = n->op;
            return d;
        }
        case N_AND: case N_OR: {
            bool is_and = n->kind == N_AND;
            int d = ir_reg(L->fn), lrhs = ir_label(L->fn), lshort = ir_label(L->fn), lend = ir_label(L->fn);
            int l = lo_expr(L, n->a);
            IrInst *br = emit(L, IR_BR, line); br->a = l;
            if (is_and) { br->i = lrhs; br->b = lshort; } else { br->i = lshort; br->b = lrhs; }
            place(L, lrhs, line);
            int r = lo_expr(L, n->b);
            IrInst *t = emit(L, IR_TRUTHY, line); t->d = d; t->a = r;
            jump(L, lend, line);
            place(L, lshort, line);
            IrInst *k = emit(L, IR_CBOOL, line); k->d = d; k->i = is_and ? 0 : 1;
            place(L, lend, line);
            return d;
        }
        case N_CALL: {
            int mark = L->fn->nmarks++;
            int callee = lo_expr(L, n->a);
            IrInst *m = emit(L, IR_ROOTMARK, line); m->i = mark;
            IrInst *p = emit(L, IR_ROOTPUSH, line); p->a = callee;
            int *regs = vy_malloc((size_t)(n->count ? n->count : 1) * sizeof(int));
            for (int i = 0; i < n->count; i++) {
                regs[i] = lo_expr(L, n->items[i]);
                IrInst *q = emit(L, IR_ROOTPUSH, line); q->a = regs[i];
            }
            int d = ir_reg(L->fn);
            IrInst *c = emit(L, IR_CALL, line);
            c->d = d; c->a = callee; c->nargs = n->count;
            c->args = vy_malloc((size_t)(n->count ? n->count : 1) * sizeof(IrArg));
            for (int i = 0; i < n->count; i++) { c->args[i].reg = regs[i]; c->args[i].lit = NULL; }
            free(regs);
            root_guard_end(L, line, mark);
            return d;
        }
        case N_STROP: {
            int v = lo_expr(L, n->a), d = ir_reg(L->fn);
            IrInst *in = emit(L, IR_STROP, line); in->d = d; in->a = v; in->s = n->name;
            return d;
        }
        case N_INDEX: {
            bool guard = has_call(n->b);
            int mark = 0;
            int o = lo_expr(L, n->a);
            if (guard) root_guard_begin(L, line, &mark, o);
            int i = lo_expr(L, n->b);
            if (guard) root_guard_end(L, line, mark);
            int d = ir_reg(L->fn);
            IrInst *in = emit(L, IR_INDEX, line); in->d = d; in->a = o; in->b = i;
            return d;
        }
        case N_MEMBER: {
            int d = ir_reg(L->fn);
            if (n->a->kind == N_IDENT && !strcmp(n->a->name, "super")) {
                IrInst *in = emit(L, IR_SUPER, line); in->d = d; in->s = n->name;
                return d;
            }
            int o = lo_expr(L, n->a);
            IrInst *in = emit(L, IR_MEMBER, line); in->d = d; in->a = o; in->s = n->name;
            return d;
        }
        case N_ASK: {
            int p = n->a ? lo_expr(L, n->a) : -1, d = ir_reg(L->fn);
            IrInst *in = emit(L, IR_ASK, line); in->d = d; in->a = p; in->s = n->tname;
            return d;
        }
        default: {
            fprintf(stderr, "caelix build: internal error: cannot compile expression node kind %d (line %d)\n", n->kind, line);
            exit(70);
        }
    }
}

/* the statements of a block run in the current scope */
static void lo_items(Lo *L, Node *blk) { for (int i = 0; i < blk->count; i++) lo_stmt(L, blk->items[i]); }

/* a block with its own scope (if body, block statement, ...) */
static void lo_scoped(Lo *L, Node *blk) {
    Enter e = enter(L, blk->lo_scope, blk->line);
    lo_items(L, blk);
    leave(L, e, blk->line);
}

/* one loop iteration: the scope, the loop variable (from register `item`), the body */
static void lo_iteration(Lo *L, Node *body, const char *var, int item) {
    Scope *B = body->lo_scope;
    Enter e = enter(L, B, body->line);
    if (var) {
        IrInst *in = emit(L, IR_SET, body->line);
        in->ref.depth = 0; in->ref.slot = slot_of(B, var); in->a = item;
    }
    lo_items(L, body);
    leave(L, e, body->line);
}

static void loop_push(Lo *L, int stop, int skip) {
    if (L->nloops >= 64) { fprintf(stderr, "caelix build: loops are nested too deeply\n"); exit(70); }
    L->loops[L->nloops].outer = L->scope; L->loops[L->nloops].stop_lbl = stop; L->loops[L->nloops].skip_lbl = skip;
    L->nloops++;
}

static void emit_return(Lo *L, int sig, int line) { IrInst *in = emit(L, IR_RETURN, line); in->i = sig; }

/* leave the innermost loop (stop / skip), or the function when the signal has to travel up */
static void lo_exit(Lo *L, int sig, int line) {
    if (L->nloops) {
        Loop *lp = &L->loops[L->nloops - 1];
        pops_until(L, lp->outer, line);
        jump(L, sig == SIG_STOP ? lp->stop_lbl : lp->skip_lbl, line);
    } else {
        pops_until(L, L->base, line);
        emit_return(L, sig, line);
    }
}

/* assignment to a variable: the Caelix assignment rule over the resolved candidates */
static void emit_store(Lo *L, Node *tg, int v, int line) {
    IrRef refs[64];
    int nc = cands_for(L->scope, tg->name, tg->lo_aux, refs, 64);
    IrInst *s = emit(L, IR_STORE, line);
    s->s = tg->name; s->a = v; s->ncands = nc;
    s->cands = vy_malloc((size_t)(nc ? nc : 1) * sizeof(IrRef));
    memcpy(s->cands, refs, (size_t)nc * sizeof(IrRef));
}

static void lo_assign(Lo *L, Node *n) {
    int line = n->line;
    Node *tg = n->a;
    if (tg->kind == N_IDENT) {
        int v = lo_expr(L, n->b);
        if (n->op != T_ASSIGN) {
            int cu = lo_load(L, tg, IRF_CUR), d = ir_reg(L->fn);
            IrInst *b = emit(L, IR_BIN, line); b->d = d; b->a = cu; b->b = v; b->tok = compound_op(n->op);
            v = d;
        }
        if (n->tname || n->i) {                              /* typed variable or `let`: defined in this scope */
            int d = v;
            if (n->tname) {
                d = ir_reg(L->fn);
                IrInst *t = emit(L, IR_TYPED, line); t->d = d; t->a = v; t->s = n->tname; t->s2 = tg->name;
            }
            IrInst *s = emit(L, IR_SET, line);
            s->ref.depth = 0; s->ref.slot = slot_of(L->scope, tg->name); s->a = d;
            if (n->i) s->flags |= IRF_LET;
            return;
        }
        emit_store(L, tg, v, line);
        return;
    }
    int mark = L->fn->nmarks++;
    int obj = lo_expr(L, tg->a);
    IrInst *m = emit(L, IR_ROOTMARK, line); m->i = mark;
    IrInst *p = emit(L, IR_ROOTPUSH, line); p->a = obj;
    if (tg->kind == N_INDEX) {
        int idx = lo_expr(L, tg->b);
        IrInst *q = emit(L, IR_ROOTPUSH, line); q->a = idx;
        int v = lo_expr(L, n->b);
        root_guard_end(L, line, mark);
        if (n->op != T_ASSIGN) {
            int cu = ir_reg(L->fn), d = ir_reg(L->fn);
            IrInst *g = emit(L, IR_INDEX, line); g->d = cu; g->a = obj; g->b = idx;
            IrInst *b = emit(L, IR_BIN, line); b->d = d; b->a = cu; b->b = v; b->tok = compound_op(n->op);
            v = d;
        }
        IrInst *s = emit(L, IR_SETINDEX, line); s->a = obj; s->b = idx; s->c = v;
    } else {
        int v = lo_expr(L, n->b);
        root_guard_end(L, line, mark);
        if (n->op != T_ASSIGN) {
            int cu = ir_reg(L->fn), d = ir_reg(L->fn);
            IrInst *g = emit(L, IR_MEMBER, line); g->d = cu; g->a = obj; g->s = tg->name;
            IrInst *b = emit(L, IR_BIN, line); b->d = d; b->a = cu; b->b = v; b->tok = compound_op(n->op);
            v = d;
        }
        IrInst *s = emit(L, IR_SETMEMBER, line); s->a = obj; s->b = v; s->s = tg->name;
    }
}

static void lo_try(Lo *L, Node *n) {
    int line = n->line;
    IrFunc *bf = ir_func_new(L->P, IRF_TRYBODY, "try");
    IrFunc *cf = n->b ? ir_func_new(L->P, IRF_CATCH, "catch") : NULL;
    IrFunc *ff = n->c ? ir_func_new(L->P, IRF_CATCH, "finally") : NULL;
    {   /* the try body: its own function, so that setjmp/longjmp unwinding behaves as in the interpreter */
        Lo R = {0};
        R.P = L->P; R.fn = bf; R.scope = L->scope; R.base = L->scope; R.cur_ev = -1;
        lo_scoped(&R, n->a);
        emit_return(&R, SIG_NONE, line);
    }
    if (cf) {   /* the catch clause: a scope holding the error message, statements run directly inside it */
        Lo C = {0};
        C.P = L->P; C.fn = cf; C.scope = L->scope; C.base = L->scope; C.cur_ev = -1;
        Scope *B = n->b->lo_scope;
        Enter e = enter(&C, B, n->b->line);
        if (n->name) {
            int r = ir_reg(cf);
            IrInst *m = emit(&C, IR_ERRMSG, line); m->d = r;
            IrInst *s = emit(&C, IR_SET, line); s->ref.depth = 0; s->ref.slot = slot_of(B, n->name); s->a = r;
        }
        lo_items(&C, n->b);
        leave(&C, e, line);
        emit_return(&C, SIG_NONE, line);
    }
    if (ff) {   /* the finally clause, like the try body */
        Lo F = {0};
        F.P = L->P; F.fn = ff; F.scope = L->scope; F.base = L->scope; F.cur_ev = -1;
        lo_scoped(&F, n->c);
        emit_return(&F, SIG_NONE, line);
    }
    int sig = ir_reg(L->fn);
    IrInst *t = emit(L, IR_TRY, line);
    t->d = sig; t->a = bf->id; t->b = cf ? cf->id : 0; t->c = ff ? ff->id : 0;      /* 0 (the main function): none */
    int lg = ir_label(L->fn), ls = ir_label(L->fn), lk = ir_label(L->fn), lc = ir_label(L->fn);
    IrInst *bs = emit(L, IR_BRSIG, line);
    bs->d = sig; bs->a = lg; bs->b = ls; bs->c = lk;
    jump(L, lc, line);
    place(L, lg, line); pops_until(L, L->base, line); emit_return(L, SIG_GIVE, line);
    place(L, ls, line); lo_exit(L, SIG_STOP, line);
    place(L, lk, line); lo_exit(L, SIG_SKIP, line);
    place(L, lc, line);
}

static void lo_class(Lo *L, Node *n) {
    int line = n->line, nitems = 0;
    int *items = vy_malloc((size_t)(n->count ? n->count : 1) * sizeof(int));
    for (int i = 0; i < n->count; i++) {
        Node *m = n->items[i];
        if (m->kind == N_FUNC) items[nitems++] = lower_function(L, m, true);
        else if (m->kind == N_ASSIGN) {
            IrFunc *ff = ir_func_new(L->P, IRF_FIELD, m->a->name);
            Lo F = {0};
            F.P = L->P; F.fn = ff; F.scope = L->scope; F.base = L->scope; F.cur_ev = -1; F.dyn = true;
            int r = lo_expr(&F, m->b);
            IrInst *rv = emit(&F, IR_RETV, m->line); rv->a = r;
            IrDecl d = {0};
            d.kind = IRD_FIELD; d.name = m->a->name; d.type = m->tname; d.line = m->line; d.fn = ff->id;
            items[nitems++] = ir_decl_new(L->P, d);
        }
    }
    IrDecl cd = {0};
    cd.kind = IRD_CLASS; cd.name = n->name; cd.line = line; cd.items = items; cd.nitems = nitems; cd.fn = -1;
    int id = ir_decl_new(L->P, cd);
    IrInst *in = emit(L, IR_DEFCLASS, line);
    in->ref.depth = 0; in->ref.slot = slot_of(L->scope, n->name); in->i = id;
    in->s = n->a ? n->a->name : NULL;
}

static void lo_stmt(Lo *L, Node *n) {
    int line = n->line;
    emit(L, IR_SAFEPOINT, line);
    switch (n->kind) {
        case N_BLOCK: lo_scoped(L, n); break;
        case N_EXPR: {
            int r = lo_expr(L, n->a);
            if (L->repl && L->scope == L->base) { IrInst *e = emit(L, IR_ECHO, line); e->a = r; }
            break;
        }
        case N_DISPLAY: {
            int id = L->fn->ndisp++;
            IrInst *b = emit(L, IR_DSPBEGIN, line); b->i = id; b->c = n->count;
            for (int i = 0; i < n->count; i++) {
                int r = lo_expr(L, n->items[i]);
                IrInst *p = emit(L, IR_DSPPART, line); p->i = id; p->b = i; p->a = r;
            }
            int sep = n->a ? lo_expr(L, n->a) : -1;
            IrInst *e = emit(L, IR_DSPEND, line); e->i = id; e->a = sep; e->c = n->count;
            break;
        }
        case N_ASSIGN: lo_assign(L, n); break;
        case N_IF: {
            int c = lo_expr(L, n->a);
            int lthen = ir_label(L->fn), lelse = ir_label(L->fn), lend = ir_label(L->fn);
            IrInst *br = emit(L, IR_BR, line); br->a = c; br->i = lthen; br->b = lelse;
            place(L, lthen, line);
            lo_scoped(L, n->b);
            jump(L, lend, line);
            place(L, lelse, line);
            if (n->c) lo_stmt(L, n->c);
            place(L, lend, line);
            break;
        }
        case N_WHILE: {
            int lhead = ir_label(L->fn), lbody = ir_label(L->fn), lskip = ir_label(L->fn), lend = ir_label(L->fn);
            place(L, lhead, line);
            int c = lo_expr(L, n->a);
            IrInst *br = emit(L, IR_BR, line); br->a = c; br->i = lbody; br->b = lend;
            place(L, lbody, line);
            loop_push(L, lend, lskip);
            lo_iteration(L, n->d, NULL, -1);
            L->nloops--;
            place(L, lskip, line);
            jump(L, lhead, line);
            place(L, lend, line);
            break;
        }
        case N_LOOP: {
            int lhead = ir_label(L->fn), lskip = ir_label(L->fn), lend = ir_label(L->fn);
            place(L, lhead, line);
            loop_push(L, lend, lskip);
            lo_iteration(L, n->d, NULL, -1);
            L->nloops--;
            place(L, lskip, line);
            jump(L, lhead, line);
            place(L, lend, line);
            break;
        }
        case N_REPEAT: {
            int count = lo_expr(L, n->a);
            IrInst *chk = emit(L, IR_REPCHK, line); chk->a = count;
            int k = konst(L, IR_CINT, line, 0), one = konst(L, IR_CINT, line, 1);
            int lhead = ir_label(L->fn), lbody = ir_label(L->fn), lskip = ir_label(L->fn), lend = ir_label(L->fn);
            place(L, lhead, line);
            int t = ir_reg(L->fn);
            IrInst *lt = emit(L, IR_BIN, line); lt->d = t; lt->a = k; lt->b = count; lt->tok = T_LT;
            IrInst *br = emit(L, IR_BR, line); br->a = t; br->i = lbody; br->b = lend;
            place(L, lbody, line);
            loop_push(L, lend, lskip);
            lo_iteration(L, n->d, NULL, -1);
            L->nloops--;
            place(L, lskip, line);
            IrInst *inc = emit(L, IR_BIN, line); inc->d = k; inc->a = k; inc->b = one; inc->tok = T_PLUS;
            jump(L, lhead, line);
            place(L, lend, line);
            break;
        }
        case N_FOR_RANGE: {
            int a = lo_expr(L, n->a), b = lo_expr(L, n->b);
            int st = n->c ? lo_expr(L, n->c) : konst(L, IR_CINT, line, 1);
            IrInst *chk = emit(L, IR_RNGCHK, line); chk->a = a; chk->b = b; chk->c = st; chk->i = n->c ? 1 : 0;
            int cnt = ir_reg(L->fn);
            IrInst *mv = emit(L, IR_MOV, line); mv->d = cnt; mv->a = a;
            int lhead = ir_label(L->fn), lbody = ir_label(L->fn), lskip = ir_label(L->fn), lend = ir_label(L->fn);
            place(L, lhead, line);
            int t = ir_reg(L->fn);
            IrInst *tst = emit(L, IR_RNGTEST, line); tst->d = t; tst->a = cnt; tst->b = b; tst->c = st;
            IrInst *br = emit(L, IR_BR, line); br->a = t; br->i = lbody; br->b = lend;
            place(L, lbody, line);
            loop_push(L, lend, lskip);
            lo_iteration(L, n->d, n->name, cnt);
            L->nloops--;
            place(L, lskip, line);
            IrInst *step = emit(L, IR_RNGSTEP, line); step->a = cnt; step->c = st; step->i = lend;
            jump(L, lhead, line);
            place(L, lend, line);
            break;
        }
        case N_FOR_EACH: {
            int it = lo_expr(L, n->a);
            int mark = L->fn->nmarks++;
            IrInst *m = emit(L, IR_ROOTMARK, line); m->i = mark;
            IrInst *p = emit(L, IR_ROOTPUSH, line); p->a = it;
            int len = ir_reg(L->fn);
            IrInst *chk = emit(L, IR_ITERCHK, line); chk->a = it; chk->d = len;
            int k = konst(L, IR_CINT, line, 0), item = ir_reg(L->fn);
            int lhead = ir_label(L->fn), lskip = ir_label(L->fn), lend = ir_label(L->fn);
            place(L, lhead, line);
            IrInst *nx = emit(L, IR_ITERNEXT, line); nx->d = item; nx->a = it; nx->b = k; nx->c = len; nx->i = lend;
            loop_push(L, lend, lskip);
            lo_iteration(L, n->d, n->name, item);
            L->nloops--;
            place(L, lskip, line);
            jump(L, lhead, line);
            place(L, lend, line);
            root_guard_end(L, line, mark);
            break;
        }
        case N_PASS: break;
        case N_STOP: lo_exit(L, SIG_STOP, line); break;
        case N_SKIP: lo_exit(L, SIG_SKIP, line); break;
        case N_GIVE: {
            int v = n->a ? lo_expr(L, n->a) : -1;
            IrInst *r = emit(L, IR_SETRET, line); r->a = v;
            pops_until(L, L->base, line);
            emit_return(L, SIG_GIVE, line);
            break;
        }
        case N_FUNC: {
            int id = lower_function(L, n, false);
            IrInst *in = emit(L, IR_DEFFUNC, line);
            in->ref.depth = 0; in->ref.slot = slot_of(L->scope, n->name); in->i = id;
            break;
        }
        case N_CLASS: lo_class(L, n); break;
        case N_TRY: lo_try(L, n); break;
        case N_USE: {
            IrInst *in = emit(L, IR_USE, line);
            in->ref.depth = 0; in->ref.slot = slot_of(L->scope, n->name); in->s = n->name;
            break;
        }
        default:
            fprintf(stderr, "caelix build: internal error: cannot compile statement node kind %d (line %d)\n", n->kind, line);
            exit(70);
    }
}

/* returns the declaration id; the body becomes an IR function with its own frame */
static int lower_function(Lo *L, Node *d, bool method) {
    Scope *F = d->lo_scope;
    IrFunc *fn = ir_func_new(L->P, IRF_FUNC, d->name);
    int *ps = vy_malloc((size_t)(d->nnames ? d->nnames : 1) * sizeof(int));
    for (int i = 0; i < d->nnames; i++) ps[i] = slot_of(F, d->names[i]);
    int self = method ? slot_of(F, "self") : -1, cls = method ? slot_of(F, "__class__") : -1;
    F->frame = ir_frame_new(L->P, F->n, F->names, d->nnames, ps, self, cls);
    free(ps);
    fn->frame = F->frame;
    Lo B = {0};
    B.P = L->P; B.fn = fn; B.scope = F; B.base = F; B.cur_ev = -1;
    lo_items(&B, d->d);
    emit_return(&B, SIG_NONE, d->line);
    IrDecl decl = {0};
    decl.kind = IRD_FUNC; decl.name = d->name; decl.file = d->file; decl.line = d->line; decl.fn = fn->id;
    decl.nparams = d->nnames;
    decl.params = vy_malloc((size_t)(d->nnames ? d->nnames : 1) * sizeof(char *));
    for (int i = 0; i < d->nnames; i++) decl.params[i] = d->names[i];
    return ir_decl_new(L->P, decl);
}

static IrFunc *lower_program(IrProgram *P, Node *prog, IrFnKind kind, const char *name, bool repl) {
    Scope *M = prog->lo_scope;
    IrFunc *fn = ir_func_new(P, kind, name);
    M->frame = ir_frame_new(P, M->n, M->names, 0, NULL, -1, -1);
    fn->frame = M->frame;
    Lo B = {0};
    B.P = P; B.fn = fn; B.scope = M; B.base = M; B.cur_ev = -1; B.repl = repl;
    lo_items(&B, prog);
    emit_return(&B, SIG_NONE, 0);
    return fn;
}

IrProgram *ir_lower(Node *main_prog, const char *file, const char *src, int nmods, Node **mod_progs, const char **mod_names,
                    const char **mod_paths, const char **mod_srcs) {
    IrProgram *P = ir_program_new(file, src);
    analyze(main_prog, NULL);
    for (int i = 0; i < nmods; i++) analyze(mod_progs[i], NULL);
    P->main_fn = lower_program(P, main_prog, IRF_MAIN, "main", false)->id;
    P->mods = vy_calloc((size_t)(nmods ? nmods : 1), sizeof(IrModule));
    P->nmods = nmods;
    for (int i = 0; i < nmods; i++) {
        P->mods[i].name = mod_names[i]; P->mods[i].path = mod_paths[i]; P->mods[i].src = mod_srcs[i];
        P->mods[i].fn = lower_program(P, mod_progs[i], IRF_MODULE, mod_names[i], false)->id;
    }
    ir_finish(P);
    return P;
}

IrProgram *ir_lower_repl(Node *chunk, const char *file, const char *src) {
    IrProgram *P = ir_program_new(file, src);
    if (!repl_scope) repl_scope = scope_new(NULL, SC_MODULE);
    analyze(chunk, repl_scope);
    P->main_fn = lower_program(P, chunk, IRF_MAIN, "repl", true)->id;
    ir_finish(P);
    return P;
}
