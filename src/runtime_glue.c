#include "caelix.h"
#include <ctype.h>

int vy_max_depth = 2000;
int vy_depth_ceiling = 2000;                 /* raised by vy_run_big_stack when a big stack is available */

static int call_depth = 0;
static Value ret_val;
static Env *root_env = NULL;
static Env *main_env = NULL;
static char *script_dir = NULL;

#define MAX_MODS 64
static struct { char *name; Value mod; } modcache[MAX_MODS];
static int nmods = 0;

static Value eval(Node *n, Env *env);
static Sig exec(Node *n, Env *env);
static Value call_value(Value callee, int argc, Value *args, int line);

static void ctx_init(ErrCtx *c) {
    c->prev = vy_err_top;
    c->call_depth = call_depth;
    c->file = vy_current_file;
    c->root_top = root_top();
    c->env_serial = vy_env_serial;
}

/* Called after a longjmp back to a handler: drop everything the dead frames owned. */
static void ctx_unwind(ErrCtx *c) {
    vy_err_top = c->prev;
    call_depth = c->call_depth;
    vy_current_file = c->file;
    root_restore(c->root_top);
    env_unwind(c->env_serial);
}

static void mark_interp_roots(void) {
    gc_mark_value(ret_val);
    for (int i = 0; i < nmods; i++) gc_mark_value(modcache[i].mod);
}

/* ------------------------------------------------------------ helpers */
static Value make_func(Node *decl, Env *env, bool bound, Value self, Class *owner) {
    Func *f = gc_new(GC_FUNC, sizeof(Func));
    f->decl = decl; f->env = env; f->bound = bound; f->self = self; f->owner = owner;
    env_mark_captured(env);
    Value v = {V_FUNC, {0}};
    v.as.fn = f;
    return v;
}

/* Finds a method on the class or its parents; *owner is the class that defines it. */
static Node *find_method(Class *c, const char *name, Class **owner) {
    for (; c; c = c->parent)
        for (int i = 0; i < c->decl->count; i++) {
            Node *m = c->decl->items[i];
            if (m->kind == N_FUNC && !strcmp(m->name, name)) { if (owner) *owner = c; return m; }
        }
    return NULL;
}

/* "did you mean" for a missing name: closest visible variable, or NULL */
static const char *suggest_var(Env *env, const char *name) {
    const char *best = NULL;
    int bestd = 99;
    for (Env *e = env; e; e = e->parent)
        for (int i = 0; i < e->count; i++) {
            const char *cand = e->names[i];
            if (e->vals[i].t == V_UNSET || cand[0] == '_' || !vy_near(name, cand)) continue;
            int d = vy_edit_distance(name, cand);
            if (d < bestd) { bestd = d; best = cand; }
        }
    return best;
}

static Value apply_type(const char *tn, Value v, const char *var, int line) {
    if (!tn) return v;
    if (!strcmp(tn, "Float") && v.t == V_INT) return v_float((double)v.as.i);
    if (strcmp(tn, type_name(v)) != 0)
        rt_error(line, "variable '%s' is declared as %s but was given a %s", var, tn, type_name(v));
    return v;
}

static int compound_op(int op) {
    switch (op) {
        case T_PLUS_EQ: return T_PLUS;
        case T_MINUS_EQ: return T_MINUS;
        case T_STAR_EQ: return T_STAR;
        case T_DOLLAR_EQ: return T_DOLLAR;
        default: return T_SLASH;
    }
}

static Value get_member(Value obj, const char *name, int line) {
    if (obj.t == V_INST) {
        Instance *in = obj.as.inst;
        int i = map_find(in->fields, name);
        if (i >= 0) return in->fields->vals[i];
        Class *owner = NULL;
        Node *m = find_method(in->cls, name, &owner);
        if (m) return make_func(m, owner->env, true, obj, owner);
        for (int k = 0; k < in->fields->count; k++)
            if (vy_near(name, in->fields->keys[k]))
                rt_error(line, "'%s' object has no field or method '%s' (did you mean '%s'?)", in->cls->name, name, in->fields->keys[k]);
        for (Class *c = in->cls; c; c = c->parent)
            for (int k = 0; k < c->decl->count; k++)
                if (c->decl->items[k]->kind == N_FUNC && vy_near(name, c->decl->items[k]->name))
                    rt_error(line, "'%s' object has no field or method '%s' (did you mean '%s'?)", in->cls->name, name, c->decl->items[k]->name);
        rt_error(line, "'%s' object has no field or method '%s'", in->cls->name, name);
    }
    if (obj.t == V_MAP) {
        int i = map_find(obj.as.map, name);
        if (i < 0) {
            for (int k = 0; k < obj.as.map->count; k++)
                if (vy_near(name, obj.as.map->keys[k]))
                    rt_error(line, "map has no key '%s' (did you mean '%s'?)", name, obj.as.map->keys[k]);
            rt_error(line, "map has no key '%s'", name);
        }
        return obj.as.map->vals[i];
    }
    rt_error(line, "cannot access '.%s' on a value of type %s", name, type_name(obj));
}

static void set_member(Value obj, const char *name, Value v, int line) {
    if (obj.t == V_INST) { map_set(obj.as.inst->fields, name, v); return; }
    if (obj.t == V_MAP) { map_set(obj.as.map, name, v); return; }
    rt_error(line, "cannot assign '.%s' on a value of type %s", name, type_name(obj));
}

static Value read_line(const char *prompt) {
    if (prompt) { fputs(prompt, stdout); fflush(stdout); }
    size_t cap = 64, len = 0;
    char *buf = vy_malloc(cap);
    int c;
    while ((c = getchar()) != EOF && c != '\n') {
        if (len + 1 >= cap) { cap *= 2; buf = vy_realloc(buf, cap); }
        buf[len++] = (char)c;
    }
    if (c == EOF && len == 0) { free(buf); return v_null(); }
    if (len && buf[len - 1] == '\r') len--;
    buf[len] = 0;
    return v_str(buf);
}

static Value lookup_ident(Env *env, const char *name, int line) {
    Value v;
    if (!env_get(env, name, &v)) {
        const char *kw = vy_keyword_hint(name);
        const char *near = suggest_var(env, name);
        if (kw && !near) rt_error(line, "undefined variable '%s' (%s)", name, kw);
        if (near) rt_error(line, "undefined variable '%s' (did you mean '%s'?)", name, near);
        rt_error(line, "undefined variable '%s'", name);
    }
    return v;
}

/* super.name: the parent's method, bound to the current object */
static Value super_member(Env *env, const char *name, int line) {
    Value selfv, clsv;
    if (!env_get(env, "self", &selfv) || !env_get(env, "__class__", &clsv))
        rt_error(line, "'super' can only be used inside a method");
    Class *owner = clsv.as.cls;
    if (!owner->parent) rt_error(line, "class '%s' has no parent class, so 'super' cannot be used", owner->name);
    Class *mo = NULL;
    Node *m = find_method(owner->parent, name, &mo);
    if (!m) rt_error(line, "the parent class of '%s' has no method '%s'", owner->name, name);
    return make_func(m, mo->env, true, selfv, mo);
}

/* `ask`: read one line (after an optional prompt) and convert it if a type was given */
static Value do_ask(const Value *prompt, const char *tname, int line) {
    Value r;
    if (!prompt) r = read_line(NULL);
    else {
        char *p = value_to_string(*prompt, false);
        r = read_line(p);
        free(p);
    }
    if (!tname || !strcmp(tname, "str")) return r;     /* default: String (null at end of input) */
    return rt_convert_input(r, tname, line);
}

/* display: print already-converted parts joined by the separator; takes ownership of parts */
static void do_display(char **parts, int count, const Value *sepv, int line, bool heap_array) {
    const char *sep = " ";
    char *sep_owned = NULL;
    if (sepv) {
        if (sepv->t != V_STR) {
            const char *tn = type_name(*sepv);
            for (int i = 0; i < count; i++) free(parts[i]);
            if (heap_array) free(parts);
            rt_error(line, "display: sep must be a String but got %s", tn);
        }
        sep = sep_owned = vy_strdup(sepv->as.s);
    }
    for (int i = 0; i < count; i++) {
        if (i) fputs(sep, stdout);
        fputs(parts[i], stdout);
        free(parts[i]);
    }
    fputc('\n', stdout);
    if (heap_array) free(parts);
    free(sep_owned);
}

/* class statement: build the class object, link its parent, bind its name */
static void define_class(Env *env, Node *n, const char *parent, int line) {
    Class *c = gc_new(GC_CLASS, sizeof(Class));
    c->name = n->name; c->decl = n; c->env = env;
    if (parent) {
        Value pv;
        if (!env_get(env, parent, &pv)) rt_error(line, "undefined parent class '%s'", parent);
        if (pv.t != V_CLASS) rt_error(line, "'%s' is not a class and cannot be extended", parent);
        c->parent = pv.as.cls;
    }
    env_mark_captured(env);
    Value v = {V_CLASS, {0}};
    v.as.cls = c;
    env_define(env, n->name, v);
}

/* -------------------------------------------------------------- calls */
static Value instantiate(Class *c, int argc, Value *args, int line) {
    Instance *in = gc_new(GC_INST, sizeof(Instance));
    in->cls = c;
    in->fields = map_new();
    Value self = {V_INST, {0}};
    self.as.inst = in;
    int rt = root_top();
    root_push(self);

    /* fields: oldest ancestor first, so children can override defaults */
    Class *chain[64];
    int depth = 0;
    for (Class *k = c; k && depth < 64; k = k->parent) chain[depth++] = k;
    for (int d = depth - 1; d >= 0; d--) {
        Class *k = chain[d];
        Env *ce = env_new(k->env);
        for (int i = 0; i < k->decl->count; i++) {
            Node *f = k->decl->items[i];
            if (f->kind != N_ASSIGN) continue;
            Value v = f->cfn ? ((VycField)f->cfn)(ce) : f->irfn ? vm_call_field(f->irfn, ce) : eval(f->b, ce);
            v = apply_type(f->tname, v, f->a->name, f->line);
            map_set(in->fields, f->a->name, v);
        }
        env_release(ce);
    }

    Class *owner = NULL;
    Node *init = find_method(c, "init", &owner);
    if (init) {
        Value fn = make_func(init, owner->env, true, self, owner);
        call_value(fn, argc, args, line);
    } else if (argc > 0) {
        rt_error(line, "class '%s' takes no arguments (define 'function init(...)' to accept some)", c->name);
    }
    root_restore(rt);
    return self;
}

static Value call_value(Value callee, int argc, Value *args, int line) {
    if (callee.t == V_NATIVE) {
        const Native *nf = callee.as.native;
        if (argc < nf->min_args || (nf->max_args >= 0 && argc > nf->max_args)) {
            if (nf->min_args == nf->max_args)
                rt_error(line, "%s() expects %d argument(s) but got %d", nf->name, nf->min_args, argc);
            rt_error(line, "%s() expects %d to %d arguments but got %d", nf->name, nf->min_args, nf->max_args, argc);
        }
        return nf->fn(args, argc, line);
    }
    if (callee.t == V_FUNC) {
        Func *f = callee.as.fn;
        if (argc != f->decl->nnames)
            rt_error(line, "function '%s' expects %d argument(s) but got %d", f->decl->name, f->decl->nnames, argc);
        char stack_probe;
        if (++call_depth > vy_max_depth)
            rt_error(line, "stack overflow: recursion is too deep (limit %d)", vy_max_depth);
#if !defined(__SANITIZE_ADDRESS__)       /* AddressSanitizer keeps locals on a separate fake stack: the address test is meaningless there */
        {
            size_t used = (size_t)(vy_stack_base - &stack_probe);     /* an address outside the real stack gives a huge value and is ignored */
            if (vy_stack_base && used > vy_stack_limit && used <= vy_stack_total)
                rt_error(line, "stack overflow: recursion is too deep (out of stack space at depth %d)", call_depth);
        }
#endif
        Env *fe;
        if (f->decl->cframe) {                                     /* compiled: a frame with fixed slots */
            const VycFrame *fr = f->decl->cframe;
            fe = vyc_frame_new(f->env, fr);
            for (int i = 0; i < argc; i++) fe->vals[fr->pslots[i]] = args[i];
            if (f->bound && fr->self_slot >= 0) fe->vals[fr->self_slot] = f->self;
            if (f->owner && fr->cls_slot >= 0) { Value cv = {V_CLASS, {0}}; cv.as.cls = f->owner; fe->vals[fr->cls_slot] = cv; }
        } else {
            fe = env_new(f->env);
            if (f->bound) env_define(fe, "self", f->self);
            if (f->owner) { Value cv = {V_CLASS, {0}}; cv.as.cls = f->owner; env_define(fe, "__class__", cv); }
            for (int i = 0; i < argc; i++) env_define(fe, f->decl->names[i], args[i]);
        }
        const char *saved_file = vy_current_file;
        vy_current_file = f->decl->file;
        ret_val = v_null();
        Sig sg = SIG_NONE;
        if (f->decl->cfn) sg = ((VycBody)f->decl->cfn)(fe);                 /* compiled by `caelix build` */
        else if (f->decl->irfn) sg = vm_call_body(f->decl->irfn, fe);       /* run by the IR virtual machine */
        else {
            Node *body = f->decl->d;
            for (int i = 0; i < body->count && sg == SIG_NONE; i++) sg = exec(body->items[i], fe);
        }
        Value result = (sg == SIG_GIVE) ? ret_val : v_null();
        ret_val = v_null();
        vy_current_file = saved_file;
        env_release(fe);
        call_depth--;
        return result;
    }
    if (callee.t == V_CLASS) return instantiate(callee.as.cls, argc, args, line);
    rt_error(line, "a value of type %s is not callable", type_name(callee));
}

/* --------------------------------------------------------- expressions */
static Value eval(Node *n, Env *env) {
    switch (n->kind) {
        case N_INT: return v_int(n->i);
        case N_FLOAT: return v_float(n->f);
        case N_STR: return v_str(vy_strdup(n->name));
        case N_BOOL: return v_bool(n->i != 0);
        case N_NULL: return v_null();
        case N_INTERP: {
            size_t cap = 64, len = 0;
            char *out = vy_malloc(cap);
            for (int i = 0; i < n->count; i++) {
                char *piece;
                Node *p = n->items[i];
                if (p->kind == N_STR) piece = vy_strdup(p->name);
                else { Value v = eval(p, env); piece = value_to_string(v, false); }
                size_t pl = strlen(piece);
                while (len + pl + 1 > cap) { cap *= 2; out = vy_realloc(out, cap); }
                memcpy(out + len, piece, pl);
                len += pl;
                free(piece);
            }
            out[len] = 0;
            return v_str(out);
        }
        case N_IDENT: return lookup_ident(env, n->name, n->line);
        case N_LIST: {
            List *l = list_new();
            int rt = root_top();
            root_push(v_list(l));
            for (int i = 0; i < n->count; i++) list_push(l, eval(n->items[i], env));
            root_restore(rt);
            return v_list(l);
        }
        case N_MAP: {
            Map *m = map_new();
            int rt = root_top();
            root_push(v_map(m));
            for (int i = 0; i + 1 < n->count; i += 2) map_set(m, n->items[i]->name, eval(n->items[i + 1], env));
            root_restore(rt);
            return v_map(m);
        }
        case N_BINARY: {
            Value l = eval(n->a, env);
            int rt = root_top();
            root_push(l);
            Value r = eval(n->b, env);
            root_restore(rt);
            return rt_binary(n->op, l, r, n->line);
        }
        case N_POSTFIX: {                                  /* x++ / x--: the new value is stored, the old one is the result */
            Node *tg = n->a;
            int pop = n->op == T_INC ? T_PLUS : T_MINUS;
            Value one = v_int(1);
            if (tg->kind == N_IDENT) {
                Value old;
                if (!env_get(env, tg->name, &old)) rt_error(n->line, "undefined variable '%s'", tg->name);
                Value nv = rt_binary(pop, old, one, n->line);
                if (env_assign(env, tg->name, nv)) vyc_immutable(n->line, tg->name);
                return old;
            } else if (tg->kind == N_INDEX) {
                Value obj = eval(tg->a, env);
                int rt = root_top();
                root_push(obj);
                Value idx = eval(tg->b, env);
                root_restore(rt);
                Value old = rt_index_get(obj, idx, n->line);
                rt_index_set(obj, idx, rt_binary(pop, old, one, n->line), n->line);
                return old;
            }
            Value obj = eval(tg->a, env);
            Value old = get_member(obj, tg->name, n->line);
            set_member(obj, tg->name, rt_binary(pop, old, one, n->line), n->line);
            return old;
        }
        case N_UNARY: {
            Value v = eval(n->a, env);
            if (n->op == T_NOT) return v_bool(!value_truthy(v));
            if (n->op == T_TILDE) return rt_bitnot(v, n->line);
            return rt_negate(v, n->line);
        }
        case N_AND: {
            Value l = eval(n->a, env);
            if (!value_truthy(l)) return v_bool(false);
            return v_bool(value_truthy(eval(n->b, env)));
        }
        case N_OR: {
            Value l = eval(n->a, env);
            if (value_truthy(l)) return v_bool(true);
            return v_bool(value_truthy(eval(n->b, env)));
        }
        case N_CALL: {
            Value callee = eval(n->a, env);
            int rt = root_top();
            root_push(callee);
            Value *args = vy_malloc((size_t)(n->count ? n->count : 1) * sizeof(Value));
            for (int i = 0; i < n->count; i++) { args[i] = eval(n->items[i], env); root_push(args[i]); }
            Value r = call_value(callee, n->count, args, n->line);
            free(args);
            root_restore(rt);
            return r;
        }
        case N_STROP: {
            Value v = eval(n->a, env);
            return rt_string_op(n->name, v, n->line);
        }
        case N_INDEX: {
            Value o = eval(n->a, env);
            int rt = root_top();
            root_push(o);
            Value i = eval(n->b, env);
            root_restore(rt);
            return rt_index_get(o, i, n->line);
        }
        case N_MEMBER:
            if (n->a->kind == N_IDENT && !strcmp(n->a->name, "super")) return super_member(env, n->name, n->line);
            return get_member(eval(n->a, env), n->name, n->line);
        case N_ASK:
            if (!n->a) return do_ask(NULL, n->tname, n->line);
            else { Value pv = eval(n->a, env); return do_ask(&pv, n->tname, n->line); }
        default:
            rt_error(n->line, "internal error: cannot evaluate node kind %d", n->kind);
    }
}

/* ---------------------------------------------------------- statements */
static Sig exec_block(Node *b, Env *env) {
    for (int i = 0; i < b->count; i++) {
        Sig s = exec(b->items[i], env);
        if (s != SIG_NONE) return s;
    }
    return SIG_NONE;
}

static Sig exec_scoped(Node *b, Env *env) {
    Env *e = env_new(env);
    Sig s = exec_block(b, e);
    env_release(e);
    return s;
}

/* Runs one loop iteration with the loop variable bound. */
static Sig iterate(Node *n, Env *env, Value item) {
    Env *e = env_new(env);
    env_define(e, n->name, item);
    Sig s = exec_block(n->d, e);
    env_release(e);
    return s;
}

static bool file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

/* Search order: next to the script, ./, installed packages (clx_modules),
 * ./stdlib, $CAELIX_STDLIB, <executable dir>/../share/caelix/stdlib, then the compiled-in stdlib directory. */
char *vy_find_module_file(const char *name) {
    char *cands[12];
    int n = 0;
    cands[n++] = vy_format("%s/%s.clx", script_dir, name);
    cands[n++] = vy_format("./%s.clx", name);
    cands[n++] = vy_format("%s/clx_modules/%s/main.clx", script_dir, name);
    cands[n++] = vy_format("./clx_modules/%s/main.clx", name);
    cands[n++] = vy_format("%s/stdlib/%s.clx", script_dir, name);
    cands[n++] = vy_format("./stdlib/%s.clx", name);
    const char *sd = getenv("CAELIX_STDLIB");
    if (sd) cands[n++] = vy_format("%s/%s.clx", sd, name);
    if (vy_exe_dir) cands[n++] = vy_format("%s/../share/caelix/stdlib/%s.clx", vy_exe_dir, name);
#ifdef CAELIX_STDLIB_DIR
    cands[n++] = vy_format("%s/%s.clx", CAELIX_STDLIB_DIR, name);
#endif
    char *found = NULL;
    for (int i = 0; i < n; i++) {
        if (!found && file_exists(cands[i])) found = vy_strdup(cands[i]);
        free(cands[i]);
    }
    return found;
}

static char *find_module_file(const char *name) { return vy_find_module_file(name); }

/* Modules bundled into a compiled program at build time (see compiler.c). */
static struct { char *name, *path; VycBody body; const VycFrame *frame; const void *irfn; } cmods[MAX_MODS];
static int ncmods = 0;

static Value load_module(const char *name, int line) {
    for (int i = 0; i < nmods; i++) if (!strcmp(modcache[i].name, name)) return modcache[i].mod;
    if (nmods >= MAX_MODS) rt_error(line, "too many modules loaded");

    Value m = rt_native_module(name, line);
    if (m.t == V_NULL) {
        for (int i = 0; i < ncmods; i++) {
            if (strcmp(cmods[i].name, name) != 0) continue;
            Map *exports = map_new();
            m = v_map(exports);
            modcache[nmods].name = vy_strdup(name);
            modcache[nmods].mod = m;
            nmods++;
            Env *me = vyc_frame_new(root_env, cmods[i].frame);
            me->captured = true;
            const char *saved_file = vy_current_file;
            vy_current_file = cmods[i].path;
            if (cmods[i].irfn) vm_call_body(cmods[i].irfn, me);
            else cmods[i].body(me);
            vy_current_file = saved_file;
            for (int k = 0; k < me->count; k++) if (me->vals[k].t != V_UNSET) map_set(exports, me->names[k], me->vals[k]);
            return m;
        }
        char *path = find_module_file(name);
        if (!path) rt_error(line, "module '%s' not found (looked next to the script, in ./, ./clx_modules and ./stdlib)", name, name);
        FILE *f = fopen(path, "rb");
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *src = vy_malloc((size_t)sz + 1);
        size_t got = fread(src, 1, (size_t)sz, f);
        src[got] = 0;
        fclose(f);
        vy_register_source(path, src);
        Node *prog = parse_source(src, path, 1);
        Map *exports = map_new();
        m = v_map(exports);
        modcache[nmods].name = vy_strdup(name);
        modcache[nmods].mod = m;
        nmods++;
        const char *saved_file = vy_current_file;
        vy_current_file = prog->file;
        Env *me;
        if (vy_use_ast_engine) {                       /* the AST tree-walking backend */
            me = env_new(root_env);
            me->captured = true;
            exec_block(prog, me);
        } else {
            me = vm_run_module(prog, path, src);       /* lower to IR and interpret it */
        }
        vy_current_file = saved_file;
        for (int i = 0; i < me->count; i++) if (me->vals[i].t != V_UNSET) map_set(exports, me->names[i], me->vals[i]);
        return m;
    }
    modcache[nmods].name = vy_strdup(name);
    modcache[nmods].mod = m;
    nmods++;
    return m;
}

typedef struct { Node *n; Env *env; } TryNode;
static Sig try_part(void *u, int which);

static Sig exec(Node *n, Env *env) {
    gc_safepoint();
    switch (n->kind) {
        case N_BLOCK: return exec_scoped(n, env);
        case N_EXPR: eval(n->a, env); return SIG_NONE;
        case N_DISPLAY: {
            char **parts = vy_malloc((size_t)(n->count ? n->count : 1) * sizeof(char *));
            for (int i = 0; i < n->count; i++) parts[i] = value_to_string(eval(n->items[i], env), false);
            if (n->a) { Value sv = eval(n->a, env); do_display(parts, n->count, &sv, n->line, true); }
            else do_display(parts, n->count, NULL, n->line, true);
            return SIG_NONE;
        }
        case N_ASSIGN: {
            Node *tg = n->a;
            if (tg->kind == N_IDENT) {
                Value v = eval(n->b, env);
                if (n->op != T_ASSIGN) {
                    Value cur;
                    if (!env_get(env, tg->name, &cur)) rt_error(n->line, "undefined variable '%s'", tg->name);
                    v = rt_binary(compound_op(n->op), cur, v, n->line);
                }
                v = apply_type(n->tname, v, tg->name, n->line);
                if (n->i) env_define_let(env, tg->name, v);                         /* let: a read-only variable of this scope */
                else if (n->tname) env_define(env, tg->name, v);
                else if (env_assign(env, tg->name, v)) vyc_immutable(n->line, tg->name);
            } else if (tg->kind == N_INDEX) {
                Value obj = eval(tg->a, env);
                int rt = root_top();
                root_push(obj);
                Value idx = eval(tg->b, env);
                root_push(idx);
                Value v = eval(n->b, env);
                root_restore(rt);
                if (n->op != T_ASSIGN) v = rt_binary(compound_op(n->op), rt_index_get(obj, idx, n->line), v, n->line);
                rt_index_set(obj, idx, v, n->line);
            } else {
                Value obj = eval(tg->a, env);
                int rt = root_top();
                root_push(obj);
                Value v = eval(n->b, env);
                root_restore(rt);
                if (n->op != T_ASSIGN) v = rt_binary(compound_op(n->op), get_member(obj, tg->name, n->line), v, n->line);
                set_member(obj, tg->name, v, n->line);
            }
            return SIG_NONE;
        }
        case N_IF:
            if (value_truthy(eval(n->a, env))) return exec_scoped(n->b, env);
            if (n->c) return exec(n->c, env);
            return SIG_NONE;
        case N_WHILE:
            while (value_truthy(eval(n->a, env))) {
                Sig s = exec_scoped(n->d, env);
                if (s == SIG_STOP) break;
                if (s == SIG_GIVE) return s;
            }
            return SIG_NONE;
        case N_LOOP:
            for (;;) {
                Sig s = exec_scoped(n->d, env);
                if (s == SIG_STOP) break;
                if (s == SIG_GIVE) return s;
            }
            return SIG_NONE;
        case N_REPEAT: {
            Value c = eval(n->a, env);
            if (c.t != V_INT) rt_error(n->line, "repeat count must be an Int, got %s", type_name(c));
            for (long long k = 0; k < c.as.i; k++) {
                Sig s = exec_scoped(n->d, env);
                if (s == SIG_STOP) break;
                if (s == SIG_GIVE) return s;
            }
            return SIG_NONE;
        }
        case N_FOR_RANGE: {
            Value a = eval(n->a, env), b = eval(n->b, env);
            Value st = n->c ? eval(n->c, env) : v_int(1);
            if (a.t != V_INT || b.t != V_INT || st.t != V_INT)
                rt_error(n->line, "range loop values must all be Int (got %s, %s%s%s)", type_name(a), type_name(b),
                         n->c ? ", " : "", n->c ? type_name(st) : "");
            if (st.as.i == 0) rt_error(n->line, "range loop step cannot be 0");
            long long i = a.as.i;
            while (st.as.i > 0 ? i <= b.as.i : i >= b.as.i) {
                Sig s = iterate(n, env, v_int(i));
                if (s == SIG_STOP) break;
                if (s == SIG_GIVE) return s;
                if (__builtin_add_overflow(i, st.as.i, &i)) break;
            }
            return SIG_NONE;
        }
        case N_FOR_EACH: {
            Value it = eval(n->a, env);
            int rt_it = root_top();
            root_push(it);
            if (it.t == V_LIST) {
                for (int k = 0; k < it.as.list->count; k++) {
                    Sig s = iterate(n, env, it.as.list->items[k]);
                    if (s == SIG_STOP) break;
                    if (s == SIG_GIVE) return s;
                }
            } else if (it.t == V_STR) {
                size_t len = strlen(it.as.s);
                for (size_t k = 0; k < len; k++) {
                    Sig s = iterate(n, env, v_str(vy_strndup(it.as.s + k, 1)));
                    if (s == SIG_STOP) break;
                    if (s == SIG_GIVE) return s;
                }
            } else if (it.t == V_MAP) {
                for (int k = 0; k < it.as.map->count; k++) {
                    Sig s = iterate(n, env, v_str(vy_strdup(it.as.map->keys[k])));
                    if (s == SIG_STOP) break;
                    if (s == SIG_GIVE) return s;
                }
            } else {
                rt_error(n->line, "cannot loop over a value of type %s (use 'for i in a, b' for number ranges)", type_name(it));
            }
            root_restore(rt_it);
            return SIG_NONE;
        }
        case N_PASS: return SIG_NONE;
        case N_STOP: return SIG_STOP;
        case N_SKIP: return SIG_SKIP;
        case N_FUNC:
            env_define(env, n->name, make_func(n, env, false, v_null(), NULL));
            return SIG_NONE;
        case N_GIVE:
            ret_val = n->a ? eval(n->a, env) : v_null();
            return SIG_GIVE;
        case N_CLASS:
            define_class(env, n, n->a ? n->a->name : NULL, n->line);
            return SIG_NONE;
        case N_TRY: {
            if (n->c) {
                TryNode t = { n, env };
                return vy_try_finally(try_part, &t, n->b != NULL);
            }
            ErrCtx ctx;
            ctx_init(&ctx);
            vy_err_top = &ctx;
            if (setjmp(ctx.jb) == 0) {
                Sig s = exec_scoped(n->a, env);
                vy_err_top = ctx.prev;
                return s;
            }
            ctx_unwind(&ctx);
            Env *ce = env_new(env);
            if (n->name) env_define(ce, n->name, v_str(vy_strdup(vy_err_msg)));
            Sig s = exec_block(n->b, ce);
            env_release(ce);
            return s;
        }
        case N_USE:
            env_define(env, n->name, load_module(n->name, n->line));
            return SIG_NONE;
        default:
            rt_error(n->line, "internal error: cannot execute node kind %d", n->kind);
    }
}

/* the tree-walker's three blocks */
static Sig try_part(void *u, int which) {
    TryNode *t = u;
    Node *n = t->n;
    if (which == 0) return exec_scoped(n->a, t->env);
    if (which == 2) return exec_scoped(n->c, t->env);
    Env *ce = env_new(t->env);
    if (n->name) env_define(ce, n->name, v_str(vy_strdup(vy_err_msg)));
    Sig s = exec_block(n->b, ce);
    env_release(ce);
    return s;
}

/* Runs try [catch] finally. An error that nothing caught is remembered while finally runs and raised again
 * afterwards, with its own file and line. A give/stop/skip inside finally takes over (and drops the error). */
Sig vy_try_finally(Sig (*part)(void *u, int which), void *u, bool has_catch) {
    ErrCtx ctx;
    volatile Sig sig = SIG_NONE;
    volatile int stage = 0;                  /* 0: try block, 1: catch block */
    char *volatile message = NULL;
    const char *volatile file = NULL;
    volatile int line = 0;
    ctx_init(&ctx);
    vy_err_top = &ctx;
    if (setjmp(ctx.jb) == 0) {
        sig = part(u, 0);
        vy_err_top = ctx.prev;
    } else {
        const char *where = vy_current_file;
        ctx_unwind(&ctx);
        if (stage == 0 && has_catch) {
            stage = 1;
            ctx_init(&ctx);
            vy_err_top = &ctx;
            if (setjmp(ctx.jb) == 0) {
                sig = part(u, 1);
                vy_err_top = ctx.prev;
            } else {                          /* the catch block failed too */
                where = vy_current_file;
                ctx_unwind(&ctx);
                message = vy_strdup(vy_err_msg); line = vy_err_line; file = where;
            }
        } else {
            message = vy_strdup(vy_err_msg); line = vy_err_line; file = where;
        }
    }
    /* finally may call functions, which would overwrite a value that `give` is carrying out */
    Value kept = ret_val;
    int mark = root_top();
    root_push(kept);
    Sig over = part(u, 2);
    root_restore(mark);
    if (over != SIG_NONE) { free(message); return over; }
    ret_val = kept;
    if (message) {
        char text[sizeof vy_err_msg];
        snprintf(text, sizeof text, "%s", message);
        free(message);
        vy_current_file = file;
        vy_runtime_error(line, "%s", text);
    }
    return sig;
}

typedef struct { Sig (*part[3])(Env *); Env *env; } CParts;
static Sig c_part(void *u, int which) { CParts *p = u; return p->part[which](p->env); }
Sig vyc_try_finally(Sig (*body)(Env *), Sig (*handler)(Env *), Sig (*fin)(Env *), Env *env) {
    CParts p = { { body, handler, fin }, env };
    return vy_try_finally(c_part, &p, handler != NULL);
}

/* --------------------------------------------------------------- API */
void interp_init(const char *script_path) {
    root_env = env_new(NULL);
    rt_define_builtins(root_env);
    main_env = env_new(root_env);
    main_env->captured = true;
    ret_val = v_null();
    gc_add_root_callback(mark_interp_roots);
    const char *slash = strrchr(script_path, '/');
    script_dir = slash ? vy_strndup(script_path, (size_t)(slash - script_path)) : vy_strdup(".");
}

Env *vy_main_env(void) { return main_env; }
Env *vy_root_env(void) { return root_env; }
bool vy_use_ast_engine = false;       /* set by `caelix dev_ops -tree_walk_int`: use the AST tree-walking backend */

int interp_run(Node *program) {
    exec_block(program, main_env);
    fflush(stdout);
    return 0;
}

/* ---------------------------------------------------------------- REPL */
/* Does the source typed so far need more lines?  A statement that opens a block (if, while, function, ...)
 * continues until an empty line is entered; an unclosed ( [ { continues too. */
static bool repl_needs_more(const char *buf, bool last_line_blank) {
    ErrCtx ctx;
    ctx_init(&ctx);
    vy_err_top = &ctx;
    if (setjmp(ctx.jb) != 0) { ctx_unwind(&ctx); return false; }   /* a lexer error: let the parser report it */
    TokenList tl = lex_source(buf, "<repl>", 1, true);
    vy_err_top = ctx.prev;
    int brackets = 0;
    for (int i = 0; i < tl.count; i++) {
        switch (tl.toks[i].type) {
            case T_LPAREN: case T_LBRACKET: case T_LBRACE: brackets++; break;
            case T_RPAREN: case T_RBRACKET: case T_RBRACE: brackets--; break;
            default: break;
        }
    }
    if (brackets > 0) return true;
    switch (tl.toks[0].type) {
        case T_IF: case T_WHILE: case T_FOR: case T_REPEAT: case T_FOREVER:
        case T_FUNCTION: case T_CLASS: case T_TRY:
            return !last_line_blank;
        default:
            return false;
    }
}

/* Indentation to pre-fill on the next line of a block: the previous line's, plus 2 if it opened a block. */
static void repl_next_indent(const char *buf, char *out, size_t cap) {
    const char *last = buf, *p = buf;
    while (*p) {                                   /* last non-blank line */
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (p[strspn(p, " \t\r")] != '\0' && strspn(p, " \t\r") < len) last = p;
        p = eol ? eol + 1 : p + len;
    }
    size_t n = strspn(last, " ");
    const char *w = last + n;
    static const char *openers[] = {"if", "elif", "else", "while", "for", "repeat", "forever", "function", "class", "try", "catch", "finally", NULL};
    size_t wl = 0;
    while (isalpha((unsigned char)w[wl]) || w[wl] == '_') wl++;
    for (int i = 0; openers[i]; i++)
        if (strlen(openers[i]) == wl && !strncmp(openers[i], w, wl)) { n += CAELIX_INDENT_WIDTH; break; }
    if (n + 1 > cap) n = cap - 1;
    memset(out, ' ', n);
    out[n] = 0;
}

static bool is_blank(const char *s) { return s[strspn(s, " \t\r\n")] == '\0'; }

static bool repl_editor = false;
/* the value of an expression statement, printed like a Python session does (null prints nothing) */
static void repl_echo(Value v) {
    if (v.t == V_NULL) return;
    char *r = value_to_string(v, true);
    if (repl_editor) { char *h = hl_line(r); puts(h); free(h); }
    else puts(r);
    free(r);
}

void interp_repl(bool interactive) {
    bool use_editor = interactive && edit_available();
    repl_editor = use_editor;
    vy_echo_hook = repl_echo;
    if (interactive || vy_show_prompts) printf("Caelix %s REPL. A block ends with an empty line. Type exit() or press Ctrl-D to quit.\n", CAELIX_VERSION);
    char *buf = vy_strdup("");
    size_t blen = 0;
    int serial = 0;
    for (;;) {
        char *text;
        if (use_editor) {
            char initial[256] = "";
            if (blen) repl_next_indent(buf, initial, sizeof initial);
            text = edit_line(blen ? "... " : ">>> ", initial);
            if (!text) break;
            if (text[0] == '\x03') { free(text); blen = 0; buf[0] = 0; continue; }   /* Ctrl-C drops the pending block */
        } else {
            if (interactive || vy_show_prompts) { fputs(blen ? "... " : ">>> ", stdout); fflush(stdout); }
            Value line = read_line(NULL);
            if (line.t == V_NULL) { if (interactive) putchar('\n'); break; }
            text = vy_strdup(line.as.s);
        }
        if (!blen) {   /* bare `exit` / `quit` leave the REPL like exit() does */
            const char *t = text + strspn(text, " \t");
            size_t tl = strlen(t);
            while (tl && (t[tl - 1] == ' ' || t[tl - 1] == '\t')) tl--;
            if ((tl == 4 && !strncmp(t, "exit", 4)) || (tl == 4 && !strncmp(t, "quit", 4))) { free(text); break; }
        }
        bool blank_line = is_blank(text);
        size_t ll = strlen(text);
        buf = vy_realloc(buf, blen + ll + 2);
        memcpy(buf + blen, text, ll);
        free(text);
        blen += ll;
        buf[blen++] = '\n';
        buf[blen] = 0;
        if (is_blank(buf)) { blen = 0; buf[0] = 0; continue; }
        if (repl_needs_more(buf, blank_line)) continue;

        char *name = vy_format("<repl:%d>", ++serial);
        char *src = buf;               /* kept alive for error snippets */
        buf = vy_strdup("");
        blen = 0;
        vy_register_source(name, src);
        vy_current_file = name;

        ErrCtx ctx;
        ctx_init(&ctx);
        vy_err_top = &ctx;
        if (setjmp(ctx.jb) == 0) {
            Node *prog = parse_source(src, name, 1);
            if (vy_use_ast_engine) {                          /* tree-walking backend: execute the AST statement by statement */
                for (int i = 0; i < prog->count; i++) {
                    Node *s = prog->items[i];
                    if (s->kind == N_EXPR) { Value v = eval(s->a, main_env); repl_echo(v); }
                    else exec(s, main_env);
                }
            } else vm_repl_exec(prog, name, src);             /* IR backend: lower, run in the persistent top-level scope */
            vy_err_top = ctx.prev;
        } else {
            ctx_unwind(&ctx);
            fflush(stdout);
            if (vy_err_line) fprintf(stderr, "Runtime error [line %d]: %s\n", vy_err_line, vy_err_msg);
            else fprintf(stderr, "Error: %s\n", vy_err_msg);
        }
        fflush(stdout);
    }
}

/* ======================================================================================================
 * Runtime for compiled programs (`caelix build`). The C emitted by compiler.c calls these functions; each
 * one is the same code the interpreter runs for the matching AST node, so behavior is identical.
 * ==================================================================================================== */
void vyc_buf_init(VycBuf *b) { b->cap = 64; b->len = 0; b->p = vy_malloc(b->cap); b->p[0] = 0; }

static void buf_append(VycBuf *b, const char *s, size_t n) {
    while (b->len + n + 1 > b->cap) { b->cap *= 2; b->p = vy_realloc(b->p, b->cap); }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}
void vyc_buf_lit(VycBuf *b, const char *s) { buf_append(b, s, strlen(s)); }
void vyc_buf_val(VycBuf *b, Value v) {
    char *piece = value_to_string(v, false);
    buf_append(b, piece, strlen(piece));
    free(piece);
}
Value vyc_buf_done(VycBuf *b) { return v_str(b->p); }

Value vyc_ident(Env *env, const char *name, int line) { return lookup_ident(env, name, line); }
Value vyc_ident_slow(Env *env, const char *name, int line) { return lookup_ident(env, name, line); }   /* builds the error with suggestions */
Value vyc_cur_slow(Env *env, const char *name, int line) { return vyc_cur(env, name, line); }

Value vyc_cur(Env *env, const char *name, int line) {
    Value cur;
    if (!env_get(env, name, &cur)) rt_error(line, "undefined variable '%s'", name);
    return cur;
}
Value vyc_load_dyn(Env *cur, const char *name, unsigned hash, int line, int cur_mode) {
    Value v;
    if (env_get_h(cur, name, hash, &v)) return v;
    return cur_mode ? vyc_cur(cur, name, line) : lookup_ident(cur, name, line);
}
Value vyc_apply_type(const char *type, Value v, const char *var, int line) { return apply_type(type, v, var, line); }
Value vyc_member(Value obj, const char *name, int line) { return get_member(obj, name, line); }
Value vyc_super_member(Env *env, const char *name, int line) { return super_member(env, name, line); }
void vyc_set_member(Value obj, const char *name, Value v, int line) { set_member(obj, name, v, line); }
Value vyc_call(Value callee, int argc, Value *args, int line) { return call_value(callee, argc, args, line); }
Value vyc_ask(const Value *prompt, const char *type, int line) { return do_ask(prompt, type, line); }
void vyc_display(char **parts, int n, const Value *sep, int line) { do_display(parts, n, sep, line, false); }
void vyc_set_ret(Value v) { ret_val = v; }

Node *vyc_decl_func(const char *name, const char *file, int line, int nparams, const char **params, VycBody body, const VycFrame *frame) {
    Node *d = node_new(N_FUNC, line);
    d->name = vy_strdup(name);
    d->file = file;
    for (int i = 0; i < nparams; i++) node_add_name(d, vy_strdup(params[i]));
    d->cfn = (void (*)(void))body;
    d->cframe = frame;
    return d;
}

Node *vyc_decl_field(const char *name, const char *type, int line, VycField init) {
    Node *f = node_new(N_ASSIGN, line);
    f->a = node_new(N_IDENT, line);
    f->a->name = vy_strdup(name);
    f->tname = type ? vy_strdup(type) : NULL;
    f->op = T_ASSIGN;
    f->cfn = (void (*)(void))init;
    return f;
}

Node *vyc_decl_class(const char *name, int line, int nitems, Node **items) {
    Node *c = node_new(N_CLASS, line);
    c->name = vy_strdup(name);
    for (int i = 0; i < nitems; i++) node_add(c, items[i]);
    return c;
}

void vyc_define_func(Env *cur, Env *where, int slot, Node *decl) { where->vals[slot] = make_func(decl, cur, false, v_null(), NULL); }
void vyc_define_class(Env *cur, Env *where, int slot, Node *decl, const char *parent, int line) {
    Class *c = gc_new(GC_CLASS, sizeof(Class));
    c->name = decl->name; c->decl = decl; c->env = cur;
    if (parent) {
        Value pv;
        if (!env_get(cur, parent, &pv)) rt_error(line, "undefined parent class '%s'", parent);
        if (pv.t != V_CLASS) rt_error(line, "'%s' is not a class and cannot be extended", parent);
        c->parent = pv.as.cls;
    }
    env_mark_captured(cur);
    Value v = {V_CLASS, {0}};
    v.as.cls = c;
    where->vals[slot] = v;
}
void vyc_ctx_init(ErrCtx *c) { ctx_init(c); }
void vyc_ctx_unwind(ErrCtx *c) { ctx_unwind(c); }

void vy_register_ir_module(const char *name, const char *path, const char *src, const void *irfn, const VycFrame *frame);
/* a module bundled in a native executable: its body is an IR function (src/native.c) */
void vy_register_ir_module(const char *name, const char *path, const char *src, const void *irfn, const VycFrame *frame) {
    if (ncmods >= MAX_MODS) return;
    vyc_register_module(name, path, src, NULL, frame);
    cmods[ncmods - 1].irfn = irfn;
}

void vyc_register_module(const char *name, const char *path, const char *src, VycBody body, const VycFrame *frame) {
    if (ncmods >= MAX_MODS) return;
    vy_register_source(path, src);
    cmods[ncmods].name = vy_strdup(name);
    cmods[ncmods].path = vy_strdup(path);
    cmods[ncmods].body = body;
    cmods[ncmods].irfn = NULL;
    cmods[ncmods].frame = frame;
    ncmods++;
}
Value vyc_load_module(const char *name, int line) { return load_module(name, line); }

/* main() of every compiled program. */
typedef struct { int argc; char **argv; const char *file, *src; void (*setup)(void); VycBody main_body; const VycFrame *frame; } RunJob;
static int run_job(void *p) {
    RunJob *j = p;
    int argc = j->argc; char **argv = j->argv; const char *file = j->file, *src = j->src;
    void (*setup)(void) = j->setup; VycBody main_body = j->main_body;
    vy_exe_dir = vy_find_exe_dir(argv[0]);
    vy_script_argc = argc - 1;
    vy_script_argv = argv + 1;
    vy_current_file = file;
    vy_register_source(file, src);
    interp_init(file);
    setup();
    Env *fe = vyc_frame_new(main_env, j->frame);
    fe->captured = true;
    main_body(fe);
    fflush(stdout);
    return 0;
}
int vyc_run(int argc, char **argv, const char *file, const char *src, void (*setup)(void), VycBody main_body, const VycFrame *main_frame) {
    RunJob j = { argc, argv, file, src, setup, main_body, main_frame };
    return vy_run_big_stack(run_job, &j);
}
