#define _POSIX_C_SOURCE 200809L
#include "caelix.h"
#include <math.h>
#include <errno.h>
#include <ctype.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/wait.h>

/* ------------------------------------------------------------ values */
Value v_null(void) { Value v = {V_NULL, {0}}; return v; }
Value v_bool(bool b) { Value v = {V_BOOL, {0}}; v.as.b = b; return v; }
Value v_int(long long i) { Value v = {V_INT, {0}}; v.as.i = i; return v; }
Value v_float(double f) { Value v = {V_FLOAT, {0}}; v.as.f = f; return v; }
Value v_list(List *l) { Value v = {V_LIST, {0}}; v.as.list = l; return v; }
Value v_map(Map *m) { Value v = {V_MAP, {0}}; v.as.map = m; return v; }

const char *type_name(Value v) {
    switch (v.t) {
        case V_UNSET: return "?";
        case V_NULL: return "Null";
        case V_BOOL: return "Bool";
        case V_INT: return "Int";
        case V_FLOAT: return "Float";
        case V_STR: return "String";
        case V_LIST: return "List";
        case V_MAP: return "Map";
        case V_FUNC: case V_NATIVE: return "Function";
        case V_CLASS: return "Class";
        case V_INST: return v.as.inst->cls->name;
    }
    return "?";
}

/* ------------------------------------------------------ string buffer */
typedef struct { char *s; size_t len, cap; } SB;
static void sb_init(SB *b) { b->cap = 32; b->len = 0; b->s = vy_malloc(b->cap); b->s[0] = 0; }
static void sb_add(SB *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        while (b->len + n + 1 > b->cap) b->cap *= 2;
        b->s = vy_realloc(b->s, b->cap);
    }
    memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}
static void sb_adds(SB *b, const char *s) { sb_add(b, s, strlen(s)); }

static void fmt_float(double f, char *buf, size_t n) {
    if (isnan(f)) { snprintf(buf, n, "nan"); return; }
    if (isinf(f)) { snprintf(buf, n, "%s", f < 0 ? "-inf" : "inf"); return; }
    snprintf(buf, n, "%.15g", f);
    if (!strpbrk(buf, ".eE")) strncat(buf, ".0", n - strlen(buf) - 1);
}

static void repr(Value v, bool quoted, SB *b) {
    char tmp[64];
    switch (v.t) {
        case V_UNSET: sb_adds(b, "?"); break;
        case V_NULL: sb_adds(b, "null"); break;
        case V_BOOL: sb_adds(b, v.as.b ? "true" : "false"); break;
        case V_INT: snprintf(tmp, sizeof tmp, "%lld", v.as.i); sb_adds(b, tmp); break;
        case V_FLOAT: fmt_float(v.as.f, tmp, sizeof tmp); sb_adds(b, tmp); break;
        case V_STR:
            if (quoted) { sb_adds(b, "\""); sb_adds(b, v.as.s); sb_adds(b, "\""); }
            else sb_adds(b, v.as.s);
            break;
        case V_LIST:
            sb_adds(b, "[");
            for (int i = 0; i < v.as.list->count; i++) {
                if (i) sb_adds(b, ", ");
                repr(v.as.list->items[i], true, b);
            }
            sb_adds(b, "]");
            break;
        case V_MAP:
            sb_adds(b, "{");
            for (int i = 0; i < v.as.map->count; i++) {
                if (i) sb_adds(b, ", ");
                sb_adds(b, v.as.map->keys[i]);
                sb_adds(b, ": ");
                repr(v.as.map->vals[i], true, b);
            }
            sb_adds(b, "}");
            break;
        case V_FUNC: sb_adds(b, "<function "); sb_adds(b, v.as.fn->decl->name); sb_adds(b, ">"); break;
        case V_NATIVE: sb_adds(b, "<builtin "); sb_adds(b, v.as.native->name); sb_adds(b, ">"); break;
        case V_CLASS: sb_adds(b, "<class "); sb_adds(b, v.as.cls->name); sb_adds(b, ">"); break;
        case V_INST: sb_adds(b, "<"); sb_adds(b, v.as.inst->cls->name); sb_adds(b, " object>"); break;
    }
}

char *value_to_string(Value v, bool quoted) {
    SB b;
    sb_init(&b);
    repr(v, quoted, &b);
    return b.s;
}

bool value_truthy(Value v) {
    switch (v.t) {
        case V_NULL: return false;
        case V_BOOL: return v.as.b;
        case V_INT: return v.as.i != 0;
        case V_FLOAT: return v.as.f != 0.0;
        case V_STR: return v.as.s[0] != 0;
        case V_LIST: return v.as.list->count > 0;
        case V_MAP: return v.as.map->count > 0;
        default: return true;
    }
}

static bool is_num(Value v) { return v.t == V_INT || v.t == V_FLOAT; }
static double as_dbl(Value v) { return v.t == V_INT ? (double)v.as.i : v.as.f; }

bool value_equals(Value a, Value b) {
    if (is_num(a) && is_num(b)) {
        if (a.t == V_INT && b.t == V_INT) return a.as.i == b.as.i;
        return as_dbl(a) == as_dbl(b);
    }
    if (a.t != b.t) return false;
    switch (a.t) {
        case V_NULL: return true;
        case V_BOOL: return a.as.b == b.as.b;
        case V_STR: return strcmp(a.as.s, b.as.s) == 0;
        case V_LIST:
            if (a.as.list == b.as.list) return true;
            if (a.as.list->count != b.as.list->count) return false;
            for (int i = 0; i < a.as.list->count; i++)
                if (!value_equals(a.as.list->items[i], b.as.list->items[i])) return false;
            return true;
        case V_MAP:
            if (a.as.map == b.as.map) return true;
            if (a.as.map->count != b.as.map->count) return false;
            for (int i = 0; i < a.as.map->count; i++) {
                int j = map_find(b.as.map, a.as.map->keys[i]);
                if (j < 0 || !value_equals(a.as.map->vals[i], b.as.map->vals[j])) return false;
            }
            return true;
        case V_FUNC: return a.as.fn == b.as.fn;
        case V_CLASS: return a.as.cls == b.as.cls;
        case V_INST: return a.as.inst == b.as.inst;
        case V_NATIVE: return a.as.native == b.as.native;
        default: return false;
    }
}

/* ------------------------------------------------------ list and map */
List *list_new(void) { return gc_new(GC_LIST, sizeof(List)); }

void list_push(List *l, Value v) {
    if (l->count == l->cap) {
        int oc = l->cap;
        l->cap = l->cap ? l->cap * 2 : 4;
        gc_account((long)(l->cap - oc) * (long)sizeof(Value));
        l->items = vy_realloc(l->items, (size_t)l->cap * sizeof(Value));
    }
    l->items[l->count++] = v;
}

Map *map_new(void) { return gc_new(GC_MAP, sizeof(Map)); }

/* Small maps are scanned; from 9 entries on, a hash index (open addressing, positions into keys[]) is used. */
#define MAP_LINEAR_MAX 8
static unsigned map_hash(const char *s) {
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}
static void map_index_build(Map *m) {
    int cap = 32;
    while (cap < m->count * 2 + 2) cap *= 2;
    free(m->idx);
    m->idx = vy_malloc((size_t)cap * sizeof(int));
    m->idxcap = cap;
    for (int i = 0; i < cap; i++) m->idx[i] = -1;
    for (int i = 0; i < m->count; i++) {
        unsigned h = map_hash(m->keys[i]) & (unsigned)(cap - 1);
        while (m->idx[h] >= 0) h = (h + 1) & (unsigned)(cap - 1);
        m->idx[h] = i;
    }
    gc_account((long)cap * (long)sizeof(int));
}
int map_find(Map *m, const char *key) {
    if (m->count <= MAP_LINEAR_MAX) {
        for (int i = 0; i < m->count; i++) if (!strcmp(m->keys[i], key)) return i;
        return -1;
    }
    if (!m->idx) map_index_build(m);
    unsigned h = map_hash(key) & (unsigned)(m->idxcap - 1);
    while (m->idx[h] >= 0) {
        if (!strcmp(m->keys[m->idx[h]], key)) return m->idx[h];
        h = (h + 1) & (unsigned)(m->idxcap - 1);
    }
    return -1;
}
void map_remove_at(Map *m, int i) {
    free(m->keys[i]);
    memmove(&m->keys[i], &m->keys[i + 1], (size_t)(m->count - i - 1) * sizeof(char *));
    memmove(&m->vals[i], &m->vals[i + 1], (size_t)(m->count - i - 1) * sizeof(Value));
    m->count--;
    free(m->idx);                       /* positions shifted: rebuilt on the next lookup */
    m->idx = NULL; m->idxcap = 0;
}

void map_set(Map *m, const char *key, Value v) {
    int i = map_find(m, key);
    if (i >= 0) { m->vals[i] = v; return; }
    if (m->count == m->cap) {
        int oc = m->cap;
        m->cap = m->cap ? m->cap * 2 : 4;
        gc_account((long)(m->cap - oc) * (long)(sizeof(char *) + sizeof(Value)));
        m->keys = vy_realloc(m->keys, (size_t)m->cap * sizeof(char *));
        m->vals = vy_realloc(m->vals, (size_t)m->cap * sizeof(Value));
    }
    m->keys[m->count] = vy_strdup(key);
    m->vals[m->count++] = v;
    if (m->idx) {                       /* keep the index in step (rebuild when it gets crowded) */
        if (m->count * 2 > m->idxcap) map_index_build(m);
        else {
            unsigned h = map_hash(key) & (unsigned)(m->idxcap - 1);
            while (m->idx[h] >= 0) h = (h + 1) & (unsigned)(m->idxcap - 1);
            m->idx[h] = m->count - 1;
        }
    }
}

/* ------------------------------------------------------ environments */
Env *vy_env_head = NULL;
unsigned long vy_env_serial = 0;

static Env *env_pool = NULL;                    /* freed scopes, reused: scopes are created for every call and loop turn */
unsigned vy_name_hash(const char *s) {
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

Env *env_new(Env *parent) {
    Env *e = env_pool;
    if (e) env_pool = e->parent;
    else e = vy_malloc(sizeof(Env));
    e->parent = parent;
    e->prev = NULL;
    e->serial = ++vy_env_serial;
    e->next = vy_env_head;
    e->names = e->inl_names;
    e->vals = e->inl_vals;
    e->hashes = e->inl_hashes;
    e->count = 0;
    e->cap = ENV_INLINE;
    e->captured = false;
    e->builtin = false;
    e->slots = false;
    e->ro = NULL;
    if (vy_env_head) vy_env_head->prev = e;
    vy_env_head = e;
    return e;
}

static void env_free(Env *e) {
    if (e->prev) e->prev->next = e->next; else vy_env_head = e->next;
    if (e->next) e->next->prev = e->prev;
    free(e->ro);
    e->ro = NULL;
    if (e->slots) { if (e->vals != e->inl_vals) free(e->vals); }
    else if (e->names != e->inl_names) { free(e->names); free(e->vals); free(e->hashes); }
    e->parent = env_pool;
    env_pool = e;
}

void env_unwind(unsigned long serial) {
    Env *e = vy_env_head;
    while (e && e->serial > serial) {
        Env *nx = e->next;
        if (!e->captured) env_free(e);
        e = nx;
    }
}

static inline int env_find(const Env *e, const char *name, unsigned h) {
    for (int i = e->count - 1; i >= 0; i--)
        if (e->hashes[i] == h && e->vals[i].t != V_UNSET && !strcmp(e->names[i], name)) return i;
    return -1;
}

/* A frame for compiled code: every variable of the scope has a fixed slot; a slot is V_UNSET until it is assigned. */
Env *vyc_frame_new(Env *parent, const VycFrame *fr) {
    Env *e = env_new(parent);
    e->slots = true;
    e->names = (const char **)fr->names;
    e->hashes = (unsigned *)fr->hashes;
    e->count = e->cap = fr->n;
    e->vals = fr->n <= ENV_INLINE ? e->inl_vals : vy_malloc((size_t)fr->n * sizeof(Value));
    for (int i = 0; i < fr->n; i++) { e->vals[i].t = V_UNSET; e->vals[i].as.i = 0; }
    return e;
}

bool env_get(Env *e, const char *name, Value *out) {
    unsigned h = vy_name_hash(name);
    for (; e; e = e->parent) {
        int i = env_find(e, name, h);
        if (i >= 0) { *out = e->vals[i]; return true; }
    }
    return false;
}

static void env_add(Env *e, const char *name, unsigned h, Value v) {
    if (e->slots) { fprintf(stderr, "internal error: a compiled frame cannot gain the variable '%s' at run time\n", name); exit(70); }
    if (e->count == e->cap) {
        int nc = e->cap * 2;
        if (e->names == e->inl_names) {
            const char **nn = vy_malloc((size_t)nc * sizeof(char *));
            Value *nv = vy_malloc((size_t)nc * sizeof(Value));
            unsigned *nh = vy_malloc((size_t)nc * sizeof(unsigned));
            memcpy(nn, e->names, (size_t)e->count * sizeof(char *));
            memcpy(nv, e->vals, (size_t)e->count * sizeof(Value));
            memcpy(nh, e->hashes, (size_t)e->count * sizeof(unsigned));
            e->names = nn; e->vals = nv; e->hashes = nh;
        } else {
            e->names = vy_realloc(e->names, (size_t)nc * sizeof(char *));
            e->vals = vy_realloc(e->vals, (size_t)nc * sizeof(Value));
            e->hashes = vy_realloc(e->hashes, (size_t)nc * sizeof(unsigned));
        }
        if (e->ro) { e->ro = vy_realloc(e->ro, (size_t)nc); memset(e->ro + e->cap, 0, (size_t)(nc - e->cap)); }
        e->cap = nc;
    }
    e->names[e->count] = name;
    e->hashes[e->count] = h;
    e->vals[e->count++] = v;
}

bool env_get_h(Env *e, const char *name, unsigned h, Value *out) {
    for (; e; e = e->parent) {
        int i = env_find(e, name, h);
        if (i >= 0) { *out = e->vals[i]; return true; }
    }
    return false;
}

void env_define_h(Env *e, const char *name, unsigned h, Value v) {
    int i = env_find(e, name, h);
    if (i >= 0) { e->vals[i] = v; return; }
    env_add(e, name, h, v);
}

void env_define(Env *e, const char *name, Value v) { env_define_h(e, name, vy_name_hash(name), v); }

int env_assign_h(Env *e, const char *name, unsigned h, Value v) {
    for (Env *x = e; x && !x->builtin; x = x->parent) {
        int i = env_find(x, name, h);
        if (i >= 0) {
            if (x->ro && x->ro[i]) return 1;                 /* declared with `let` */
            x->vals[i] = v;
            return 0;
        }
    }
    int j = env_find(e, name, h);          /* only reached for the root scope (the loop skips built-ins) or a new name */
    if (j < 0) env_add(e, name, h, v);
    else e->vals[j] = v;
    return 0;
}

int env_assign(Env *e, const char *name, Value v) { return env_assign_h(e, name, vy_name_hash(name), v); }

static void env_set_ro(Env *e, int i) {
    if (!e->ro) e->ro = vy_calloc((size_t)(e->cap ? e->cap : 1), 1);
    e->ro[i] = 1;
}
void env_define_let(Env *e, const char *name, Value v) {
    unsigned h = vy_name_hash(name);
    int i = env_find(e, name, h);
    if (i >= 0) e->vals[i] = v;
    else { env_add(e, name, h, v); i = e->count - 1; }
    env_set_ro(e, i);
}
void vyc_set_ro(Env *e, int slot) { env_set_ro(e, slot); }
void vyc_env_extend(Env *e, const char *name, unsigned hash) { Value u = {V_UNSET, {0}}; env_add(e, name, hash, u); }
void vyc_immutable(int line, const char *name) {
    rt_error(line, "cannot change '%s': it was declared with 'let', so it is read-only (use a plain assignment or 'mut' for a variable you want to change)", name);
}

void env_mark_captured(Env *e) {
    while (e && !e->captured) { e->captured = true; e = e->parent; }
}

void env_release(Env *e) {
    if (e->captured) return;
    env_free(e);
}

/* -------------------------------------------------------- arithmetic */
static Value type_err(const char *what, Value l, Value r, int line) {
    rt_error(line, "cannot %s %s and %s", what, type_name(l), type_name(r));
}

static Value int_pow(long long b, long long e, int line) {
    long long r = 1;
    while (e > 0) {
        if (e & 1) { if (__builtin_mul_overflow(r, b, &r)) rt_error(line, "integer overflow in '**'"); }
        e >>= 1;
        if (e && __builtin_mul_overflow(b, b, &b)) rt_error(line, "integer overflow in '**'");
    }
    return v_int(r);
}

Value rt_binary(int op, Value l, Value r, int line) {
    long long res;
    switch (op) {
        case T_EQ: return v_bool(value_equals(l, r));
        case T_NE: return v_bool(!value_equals(l, r));
        case T_LT: case T_GT: case T_LE: case T_GE: {
            int c;
            if (l.t == V_INT && r.t == V_INT) c = (l.as.i > r.as.i) - (l.as.i < r.as.i);
            else if (is_num(l) && is_num(r)) { double a = as_dbl(l), b = as_dbl(r); c = (a > b) - (a < b); }
            else if (l.t == V_STR && r.t == V_STR) { c = strcmp(l.as.s, r.as.s); c = (c > 0) - (c < 0); }
            else return type_err("compare", l, r, line);
            return v_bool(op == T_LT ? c < 0 : op == T_GT ? c > 0 : op == T_LE ? c <= 0 : c >= 0);
        }
        case T_IN:
            if (r.t == V_LIST) {
                for (int i = 0; i < r.as.list->count; i++) if (value_equals(l, r.as.list->items[i])) return v_bool(true);
                return v_bool(false);
            }
            if (r.t == V_STR) {
                if (l.t != V_STR) rt_error(line, "'in' with a String on the right needs a String on the left, not %s", type_name(l));
                return v_bool(strstr(r.as.s, l.as.s) != NULL);
            }
            if (r.t == V_MAP) {
                if (l.t != V_STR) rt_error(line, "'in' with a Map on the right needs a String key on the left, not %s", type_name(l));
                return v_bool(map_find(r.as.map, l.as.s) >= 0);
            }
            rt_error(line, "cannot use 'in' with a value of type %s on the right", type_name(r));
        case T_PLUS:
            if (l.t == V_INT && r.t == V_INT) {
                if (__builtin_add_overflow(l.as.i, r.as.i, &res)) rt_error(line, "integer overflow in '+'");
                return v_int(res);
            }
            if (is_num(l) && is_num(r)) return v_float(as_dbl(l) + as_dbl(r));
            if (l.t == V_STR || r.t == V_STR) {
                char *a = value_to_string(l, false), *b = value_to_string(r, false);
                size_t la = strlen(a), lb = strlen(b);
                char *s = vy_malloc(la + lb + 1);
                memcpy(s, a, la); memcpy(s + la, b, lb + 1);
                free(a); free(b);
                return v_str(s);
            }
            if (l.t == V_LIST && r.t == V_LIST) {
                List *n = list_new();
                for (int i = 0; i < l.as.list->count; i++) list_push(n, l.as.list->items[i]);
                for (int i = 0; i < r.as.list->count; i++) list_push(n, r.as.list->items[i]);
                return v_list(n);
            }
            return type_err("add", l, r, line);
        case T_MINUS:
            if (l.t == V_INT && r.t == V_INT) {
                if (__builtin_sub_overflow(l.as.i, r.as.i, &res)) rt_error(line, "integer overflow in '-'");
                return v_int(res);
            }
            if (is_num(l) && is_num(r)) return v_float(as_dbl(l) - as_dbl(r));
            return type_err("subtract", l, r, line);
        case T_STAR:
            if (l.t == V_INT && r.t == V_INT) {
                if (__builtin_mul_overflow(l.as.i, r.as.i, &res)) rt_error(line, "integer overflow in '*'");
                return v_int(res);
            }
            if (is_num(l) && is_num(r)) return v_float(as_dbl(l) * as_dbl(r));
            if ((l.t == V_STR && r.t == V_INT) || (l.t == V_INT && r.t == V_STR)) {
                const char *s = l.t == V_STR ? l.as.s : r.as.s;
                long long n = l.t == V_INT ? l.as.i : r.as.i;
                if (n < 0) rt_error(line, "cannot repeat a string a negative number of times");
                size_t sl = strlen(s);
                if (sl && (unsigned long long)n > (1ULL << 30) / sl) rt_error(line, "string repeat result too large");
                char *o = vy_malloc(sl * (size_t)n + 1);
                for (long long k = 0; k < n; k++) memcpy(o + sl * (size_t)k, s, sl);
                o[sl * (size_t)n] = 0;
                return v_str(o);
            }
            return type_err("multiply", l, r, line);
        case T_SLASH:
            if (is_num(l) && is_num(r)) {
                if (as_dbl(r) == 0.0) rt_error(line, "division by zero");
                return v_float(as_dbl(l) / as_dbl(r));
            }
            return type_err("divide", l, r, line);
        case T_DOLLAR:                                       /* floor division: rounds toward negative infinity, ints stay ints */
            if (l.t == V_INT && r.t == V_INT) {
                if (r.as.i == 0) rt_error(line, "floor division by zero");
                if (l.as.i == (-9223372036854775807LL - 1) && r.as.i == -1) rt_error(line, "integer overflow in '$'");
                long long q = l.as.i / r.as.i;
                if (l.as.i % r.as.i != 0 && ((l.as.i < 0) != (r.as.i < 0))) q--;
                return v_int(q);
            }
            if (is_num(l) && is_num(r)) {
                if (as_dbl(r) == 0.0) rt_error(line, "floor division by zero");
                return v_float(floor(as_dbl(l) / as_dbl(r)));
            }
            return type_err("floor-divide", l, r, line);
        case T_PERCENT:
            if (l.t == V_INT && r.t == V_INT) {
                if (r.as.i == 0) rt_error(line, "modulo by zero");
                if (r.as.i == -1) return v_int(0);
                long long m = l.as.i % r.as.i;
                if (m != 0 && ((m < 0) != (r.as.i < 0))) m += r.as.i;
                return v_int(m);
            }
            if (is_num(l) && is_num(r)) {
                if (as_dbl(r) == 0.0) rt_error(line, "modulo by zero");
                double m = fmod(as_dbl(l), as_dbl(r));
                if (m != 0 && ((m < 0) != (as_dbl(r) < 0))) m += as_dbl(r);
                return v_float(m);
            }
            return type_err("take modulo of", l, r, line);
        case T_AMP: case T_PIPE: case T_CARET: case T_SHL: case T_SHR: {
            if (l.t != V_INT || r.t != V_INT) {
                const char *w = op == T_AMP ? "apply '&' to" : op == T_PIPE ? "apply '|' to" : op == T_CARET ? "apply '^' to"
                              : op == T_SHL ? "apply '<<' to" : "apply '>>' to";
                return type_err(w, l, r, line);
            }
            unsigned long long a = (unsigned long long)l.as.i;
            switch (op) {
                case T_AMP: return v_int((long long)(a & (unsigned long long)r.as.i));
                case T_PIPE: return v_int((long long)(a | (unsigned long long)r.as.i));
                case T_CARET: return v_int((long long)(a ^ (unsigned long long)r.as.i));
                default:
                    if (r.as.i < 0 || r.as.i > 63) rt_error(line, "shift count must be between 0 and 63, got %lld", r.as.i);
                    if (op == T_SHL) return v_int((long long)(a << r.as.i));        /* bits shifted out are dropped (no overflow error) */
                    return v_int(l.as.i >> r.as.i);                                 /* arithmetic shift */
            }
        }
        case T_POW:
            if (l.t == V_INT && r.t == V_INT && r.as.i >= 0) return int_pow(l.as.i, r.as.i, line);
            if (is_num(l) && is_num(r)) return v_float(pow(as_dbl(l), as_dbl(r)));
            return type_err("raise", l, r, line);
    }
    rt_error(line, "internal error: unknown operator");
}

Value rt_bitnot(Value v, int line) {
    if (v.t != V_INT) rt_error(line, "cannot apply '~' to a value of type %s", type_name(v));
    return v_int(~v.as.i);
}

Value rt_negate(Value v, int line) {
    if (v.t == V_INT) {
        if (v.as.i == (-9223372036854775807LL - 1)) rt_error(line, "integer overflow in unary '-'");
        return v_int(-v.as.i);
    }
    if (v.t == V_FLOAT) return v_float(-v.as.f);
    rt_error(line, "cannot negate a value of type %s", type_name(v));
}

/* ------------------------------------------------------------ ask casts */
static char *shown(const char *t) {          /* the offending text, shortened for error messages */
    size_t n = strlen(t);
    return n > 40 ? vy_format("%.40s...", t) : vy_strdup(t);
}

Value rt_convert_input(Value raw, const char *type, int line) {
    if (raw.t == V_NULL) rt_error(line, "ask (%s): no input available (end of input reached)", type);
    const char *s = raw.as.s;
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) n--;
    char *t = vy_strndup(s, n);
    char *show = shown(t);

    if (!strcmp(type, "int")) {
        char *end;
        errno = 0;
        long long v = n ? strtoll(t, &end, 10) : 0;
        bool syntax_ok = n && *end == '\0';
        if (syntax_ok && errno == ERANGE) rt_error(line, "ask (int): \"%s\" is too large for an Int", show);
        if (!syntax_ok) rt_error(line, "ask (int): \"%s\" is not a whole number (for example 42 or -7)", show);
        free(t); free(show);
        return v_int(v);
    }
    if (!strcmp(type, "float")) {
        /* plain decimal syntax only: [+-]digits[.digits][e[+-]digits]  (no nan, inf or hex) */
        const char *p = t;
        bool ok = false;
        if (*p == '+' || *p == '-') p++;
        size_t digits = 0;
        while (isdigit((unsigned char)*p)) { p++; digits++; }
        if (*p == '.') { p++; while (isdigit((unsigned char)*p)) { p++; digits++; } }
        if (digits && (*p == 'e' || *p == 'E')) {
            const char *q = p + 1;
            if (*q == '+' || *q == '-') q++;
            if (isdigit((unsigned char)*q)) { while (isdigit((unsigned char)*q)) q++; p = q; }
        }
        ok = digits && *p == '\0';
        if (!ok) rt_error(line, "ask (float): \"%s\" is not a number (for example 3.14, -2 or 1e3)", show);
        double d = strtod(t, NULL);
        if (isinf(d)) rt_error(line, "ask (float): \"%s\" is too large for a Float", show);
        free(t); free(show);
        return v_float(d);
    }
    if (!strcmp(type, "bool")) {
        for (char *c = t; *c; c++) *c = (char)tolower((unsigned char)*c);
        static const char *yes[] = {"true", "yes", "y", "1", "on", NULL};
        static const char *no[] = {"false", "no", "n", "0", "off", NULL};
        for (int i = 0; yes[i]; i++) if (!strcmp(t, yes[i])) { free(t); free(show); return v_bool(true); }
        for (int i = 0; no[i]; i++) if (!strcmp(t, no[i])) { free(t); free(show); return v_bool(false); }
        rt_error(line, "ask (bool): \"%s\" is not a valid yes/no answer (accepted: true, false, yes, no, y, n, 1, 0, on, off)", show);
    }
    rt_error(line, "internal error: unknown ask type '%s'", type);
}

/* ------------------------------------------------------ string operations */
static bool is_utf8_cont(unsigned char c) { return (c & 0xC0) == 0x80; }

Value rt_string_op(const char *op, Value v, int line) {
    if (!strcmp(op, "length")) {
        switch (v.t) {
            case V_STR: return v_int((long long)strlen(v.as.s));
            case V_LIST: return v_int(v.as.list->count);
            case V_MAP: return v_int(v.as.map->count);
            default: rt_error(line, "length expects a String, List or Map but got %s", type_name(v));
        }
    }
    if (v.t != V_STR) rt_error(line, "%s expects a String but got %s", op, type_name(v));
    const char *s = v.as.s;
    size_t n = strlen(s);

    if (!strcmp(op, "shred")) {
        while (*s && isspace((unsigned char)*s)) s++;
        n = strlen(s);
        while (n && isspace((unsigned char)s[n - 1])) n--;
        return v_str(vy_strndup(s, n));
    }
    if (!strcmp(op, "reverse")) {                 /* by character, so UTF-8 text stays valid */
        char *r = vy_malloc(n + 1);
        size_t out = 0, end = n;
        while (end > 0) {
            size_t st = end - 1;
            while (st > 0 && is_utf8_cont((unsigned char)s[st])) st--;
            memcpy(r + out, s + st, end - st);
            out += end - st;
            end = st;
        }
        r[n] = 0;
        return v_str(r);
    }
    char *r = vy_strdup(s);
    if (!strcmp(op, "uppercase")) {
        for (size_t i = 0; i < n; i++) r[i] = (char)toupper((unsigned char)r[i]);
    } else if (!strcmp(op, "lowercase")) {
        for (size_t i = 0; i < n; i++) r[i] = (char)tolower((unsigned char)r[i]);
    } else if (!strcmp(op, "capitalize")) {
        if (n) r[0] = (char)toupper((unsigned char)r[0]);
    } else if (!strcmp(op, "ridiculous")) {       /* SiMpLe: only letters take part in the alternation */
        bool upper = true;
        for (size_t i = 0; i < n; i++) {
            unsigned char c = (unsigned char)r[i];
            if (isalpha(c)) { r[i] = (char)(upper ? toupper(c) : tolower(c)); upper = !upper; }
        }
    } else {
        free(r);
        rt_error(line, "internal error: unknown string operation '%s'", op);
    }
    return v_str(r);
}

/* ------------------------------------------------------------ indexing */
static long long norm_index(long long i, int count, int line) {
    long long o = i;
    if (i < 0) i += count;
    if (i < 0 || i >= count) rt_error(line, "index %lld out of range (length %d)", o, count);
    return i;
}

Value rt_index_get(Value obj, Value idx, int line) {
    switch (obj.t) {
        case V_LIST:
            if (idx.t != V_INT) rt_error(line, "list index must be Int, got %s", type_name(idx));
            return obj.as.list->items[norm_index(idx.as.i, obj.as.list->count, line)];
        case V_STR: {
            if (idx.t != V_INT) rt_error(line, "string index must be Int, got %s", type_name(idx));
            long long i = norm_index(idx.as.i, (int)strlen(obj.as.s), line);
            return v_str(vy_strndup(obj.as.s + i, 1));
        }
        case V_MAP: {
            if (idx.t != V_STR) rt_error(line, "map key must be String, got %s", type_name(idx));
            int i = map_find(obj.as.map, idx.as.s);
            if (i < 0) {
                for (int k = 0; k < obj.as.map->count; k++)
                    if (vy_near(idx.as.s, obj.as.map->keys[k]))
                        rt_error(line, "map has no key '%s' (did you mean '%s'?)", idx.as.s, obj.as.map->keys[k]);
                rt_error(line, "map has no key '%s'", idx.as.s);
            }
            return obj.as.map->vals[i];
        }
        default:
            rt_error(line, "cannot index a value of type %s", type_name(obj));
    }
}

void rt_index_set(Value obj, Value idx, Value val, int line) {
    switch (obj.t) {
        case V_LIST:
            if (idx.t != V_INT) rt_error(line, "list index must be Int, got %s", type_name(idx));
            obj.as.list->items[norm_index(idx.as.i, obj.as.list->count, line)] = val;
            return;
        case V_MAP:
            if (idx.t != V_STR) rt_error(line, "map key must be String, got %s", type_name(idx));
            map_set(obj.as.map, idx.as.s, val);
            return;
        case V_STR:
            rt_error(line, "strings are immutable; cannot assign to an index");
        default:
            rt_error(line, "cannot assign by index into a value of type %s", type_name(obj));
    }
}

/* ------------------------------------------------------------ builtins */
static double num_arg(Value v, const char *fn, int line) {
    if (!is_num(v)) rt_error(line, "%s expects a number but got %s", fn, type_name(v));
    return as_dbl(v);
}

static Value b_length(Value *a, int n, int line) {
    (void)n;
    switch (a[0].t) {
        case V_STR: return v_int((long long)strlen(a[0].as.s));
        case V_LIST: return v_int(a[0].as.list->count);
        case V_MAP: return v_int(a[0].as.map->count);
        default: rt_error(line, "length() expects a String, List or Map but got %s", type_name(a[0]));
    }
}

static Value b_type(Value *a, int n, int line) { (void)n; (void)line; return v_str(vy_strdup(type_name(a[0]))); }

static Value b_string(Value *a, int n, int line) { (void)n; (void)line; return v_str(value_to_string(a[0], false)); }

static Value b_number(Value *a, int n, int line) {
    (void)n;
    switch (a[0].t) {
        case V_INT: case V_FLOAT: return a[0];
        case V_BOOL: return v_int(a[0].as.b ? 1 : 0);
        case V_STR: {
            const char *s = a[0].as.s;
            while (isspace((unsigned char)*s)) s++;
            char *end;
            errno = 0;
            long long i = strtoll(s, &end, 10);
            if (end != s && errno == 0) {
                while (isspace((unsigned char)*end)) end++;
                if (!*end) return v_int(i);
            }
            errno = 0;
            double d = strtod(s, &end);
            if (end != s && errno == 0) {
                while (isspace((unsigned char)*end)) end++;
                if (!*end) return v_float(d);
            }
            rt_error(line, "cannot convert \"%s\" to a number", a[0].as.s);
        }
        default: rt_error(line, "cannot convert %s to a number", type_name(a[0]));
    }
}

static Value b_add(Value *a, int n, int line) {
    if (a[0].t == V_LIST && n == 2) { list_push(a[0].as.list, a[1]); return v_null(); }
    if (a[0].t == V_MAP && n == 3) {
        if (a[1].t != V_STR) rt_error(line, "map key must be String, got %s", type_name(a[1]));
        map_set(a[0].as.map, a[1].as.s, a[2]);
        return v_null();
    }
    if (a[0].t == V_LIST) rt_error(line, "add(list, value) takes exactly 2 arguments");
    if (a[0].t == V_MAP) rt_error(line, "add(map, key, value) takes exactly 3 arguments");
    rt_error(line, "add() expects a List or Map but got %s", type_name(a[0]));
}

static Value b_remove(Value *a, int n, int line) {
    (void)n;
    if (a[0].t == V_LIST) {
        List *l = a[0].as.list;
        for (int i = 0; i < l->count; i++)
            if (value_equals(l->items[i], a[1])) {
                memmove(&l->items[i], &l->items[i + 1], (size_t)(l->count - i - 1) * sizeof(Value));
                l->count--;
                return v_null();
            }
        rt_error(line, "remove(): value not found in list");
    }
    if (a[0].t == V_MAP) {
        Map *m = a[0].as.map;
        if (a[1].t != V_STR) rt_error(line, "map key must be String, got %s", type_name(a[1]));
        int i = map_find(m, a[1].as.s);
        if (i < 0) rt_error(line, "remove(): map has no key '%s'", a[1].as.s);
        map_remove_at(m, i);
        return v_null();
    }
    rt_error(line, "remove() expects a List or Map but got %s", type_name(a[0]));
}

static Value b_keys(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_MAP) rt_error(line, "keys() expects a Map but got %s", type_name(a[0]));
    List *l = list_new();
    for (int i = 0; i < a[0].as.map->count; i++) list_push(l, v_str(vy_strdup(a[0].as.map->keys[i])));
    return v_list(l);
}

static Value b_has(Value *a, int n, int line) {
    (void)n;
    if (a[0].t == V_MAP) {
        if (a[1].t != V_STR) return v_bool(false);
        return v_bool(map_find(a[0].as.map, a[1].as.s) >= 0);
    }
    if (a[0].t == V_LIST) {
        for (int i = 0; i < a[0].as.list->count; i++)
            if (value_equals(a[0].as.list->items[i], a[1])) return v_bool(true);
        return v_bool(false);
    }
    if (a[0].t == V_STR && a[1].t == V_STR) return v_bool(strstr(a[0].as.s, a[1].as.s) != NULL);
    rt_error(line, "has() expects a Map, List or String but got %s", type_name(a[0]));
}

static char *slurp(const char *path, int line) {
    FILE *f = fopen(path, "rb");
    if (!f) rt_error(line, "cannot open '%s': %s", path, strerror(errno));
    size_t cap = 4096, len = 0;
    char *buf = vy_malloc(cap);
    size_t r;
    while ((r = fread(buf + len, 1, cap - len - 1, f)) > 0) {
        len += r;
        if (len + 1 >= cap) { cap *= 2; buf = vy_realloc(buf, cap); }
    }
    fclose(f);
    buf[len] = 0;
    return buf;
}

static Value b_read(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_STR) rt_error(line, "read() expects a file path String but got %s", type_name(a[0]));
    return v_str(slurp(a[0].as.s, line));
}

static Value b_fail(Value *a, int n, int line) {
    (void)n;
    char *m = value_to_string(a[0], false);
    rt_error(line, "%s", m);
}

static Value b_is_a(Value *a, int n, int line) {
    (void)n;
    if (a[1].t != V_CLASS) rt_error(line, "is_a() expects a class as its second argument but got %s", type_name(a[1]));
    if (a[0].t != V_INST) return v_bool(false);
    for (Class *c = a[0].as.inst->cls; c; c = c->parent) if (c == a[1].as.cls) return v_bool(true);
    return v_bool(false);
}

static Value b_exit(Value *a, int n, int line) {
    int code = 0;
    if (n == 1) { if (a[0].t != V_INT) rt_error(line, "exit() expects an Int exit code but got %s", type_name(a[0])); code = (int)a[0].as.i; }
    fflush(stdout);
    exit(code);
}

static const Native builtins[] = {
    {"exit", 0, 1, b_exit}, {"quit", 0, 1, b_exit}, {"is_a", 2, 2, b_is_a},
    {"length", 1, 1, b_length}, {"type", 1, 1, b_type}, {"number", 1, 1, b_number},
    {"string", 1, 1, b_string}, {"add", 2, 3, b_add}, {"remove", 2, 2, b_remove},
    {"keys", 1, 1, b_keys}, {"has", 2, 2, b_has}, {"read", 1, 1, b_read},
    {"fail", 1, 1, b_fail},
};

void rt_define_builtins(Env *root) {
    root->builtin = true;
    for (size_t i = 0; i < sizeof builtins / sizeof builtins[0]; i++) {
        Value v = {V_NATIVE, {0}};
        v.as.native = &builtins[i];
        env_define(root, builtins[i].name, v);
    }
}

/* ------------------------------------------------------- native modules */
#define MATH1(NAME, EXPR) \
    static Value m_##NAME(Value *a, int n, int line) { (void)n; double x = num_arg(a[0], "math." #NAME, line); return v_float(EXPR); }
MATH1(sin, sin(x))
MATH1(cos, cos(x))
MATH1(tan, tan(x))
MATH1(exp, exp(x))

static Value m_sqrt(Value *a, int n, int line) {
    (void)n;
    double x = num_arg(a[0], "math.sqrt", line);
    if (x < 0) rt_error(line, "math.sqrt of a negative number");
    return v_float(sqrt(x));
}
static Value m_log(Value *a, int n, int line) {
    (void)n;
    double x = num_arg(a[0], "math.log", line);
    if (x <= 0) rt_error(line, "math.log of a non-positive number");
    return v_float(log(x));
}
static Value to_int_checked(double d, int line) {
    if (isnan(d) || d >= 9.2e18 || d <= -9.2e18) rt_error(line, "value out of Int range");
    return v_int((long long)d);
}
static Value m_floor(Value *a, int n, int line) { (void)n; if (a[0].t == V_INT) return a[0]; return to_int_checked(floor(num_arg(a[0], "math.floor", line)), line); }
static Value m_ceil(Value *a, int n, int line) { (void)n; if (a[0].t == V_INT) return a[0]; return to_int_checked(ceil(num_arg(a[0], "math.ceil", line)), line); }
static Value m_round(Value *a, int n, int line) { (void)n; if (a[0].t == V_INT) return a[0]; return to_int_checked(round(num_arg(a[0], "math.round", line)), line); }
static Value m_abs(Value *a, int n, int line) {
    (void)n;
    if (a[0].t == V_INT) return a[0].as.i < 0 ? rt_negate(a[0], line) : a[0];
    return v_float(fabs(num_arg(a[0], "math.abs", line)));
}
static Value m_pow(Value *a, int n, int line) { (void)n; return rt_binary(T_POW, a[0], a[1], line); }
static Value m_min(Value *a, int n, int line) { (void)n; return value_truthy(rt_binary(T_LT, a[1], a[0], line)) ? a[1] : a[0]; }
static Value m_max(Value *a, int n, int line) { (void)n; return value_truthy(rt_binary(T_GT, a[1], a[0], line)) ? a[1] : a[0]; }

static bool seeded = false;
static void seed_once(void) { if (!seeded) { srand((unsigned)time(NULL)); seeded = true; } }
static Value m_random(Value *a, int n, int line) { (void)a; (void)n; (void)line; seed_once(); return v_float(rand() / ((double)RAND_MAX + 1.0)); }
static Value m_randint(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_INT || a[1].t != V_INT) rt_error(line, "math.randint expects two Int values");
    if (a[1].as.i < a[0].as.i) rt_error(line, "math.randint: max is smaller than min");
    seed_once();
    long long span = a[1].as.i - a[0].as.i + 1;
    return v_int(a[0].as.i + (long long)(rand() / ((double)RAND_MAX + 1.0) * (double)span));
}

static const Native math_fns[] = {
    {"sqrt", 1, 1, m_sqrt}, {"pow", 2, 2, m_pow}, {"abs", 1, 1, m_abs}, {"floor", 1, 1, m_floor},
    {"ceil", 1, 1, m_ceil}, {"round", 1, 1, m_round}, {"min", 2, 2, m_min}, {"max", 2, 2, m_max},
    {"sin", 1, 1, m_sin}, {"cos", 1, 1, m_cos}, {"tan", 1, 1, m_tan}, {"exp", 1, 1, m_exp},
    {"log", 1, 1, m_log}, {"random", 0, 0, m_random}, {"randint", 2, 2, m_randint},
};

static Value f_read(Value *a, int n, int line) { return b_read(a, n, line); }
static Value f_write_mode(Value *a, int line, const char *mode, const char *fn) {
    if (a[0].t != V_STR) rt_error(line, "%s expects a file path String", fn);
    FILE *f = fopen(a[0].as.s, mode);
    if (!f) rt_error(line, "cannot open '%s': %s", a[0].as.s, strerror(errno));
    char *s = value_to_string(a[1], false);
    fputs(s, f);
    free(s);
    fclose(f);
    return v_null();
}
static Value f_write(Value *a, int n, int line) { (void)n; return f_write_mode(a, line, "wb", "files.write"); }
static Value f_append(Value *a, int n, int line) { (void)n; return f_write_mode(a, line, "ab", "files.append"); }
static Value f_exists(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_STR) rt_error(line, "files.exists expects a file path String");
    FILE *f = fopen(a[0].as.s, "rb");
    if (f) fclose(f);
    return v_bool(f != NULL);
}
/* Bytes are a List of Ints from 0 to 255. */
static Value f_read_bytes(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_STR) rt_error(line, "files.read_bytes expects a file path String");
    FILE *f = fopen(a[0].as.s, "rb");
    if (!f) rt_error(line, "cannot open '%s': %s", a[0].as.s, strerror(errno));
    List *l = list_new();
    Value res = v_list(l);
    int c;
    while ((c = fgetc(f)) != EOF) list_push(l, v_int(c));
    fclose(f);
    return res;
}
static Value f_write_bytes(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_STR) rt_error(line, "files.write_bytes expects a file path String");
    if (a[1].t != V_LIST) rt_error(line, "files.write_bytes expects a List of byte values (0 to 255) but got %s", type_name(a[1]));
    List *l = a[1].as.list;
    for (int i = 0; i < l->count; i++)
        if (l->items[i].t != V_INT || l->items[i].as.i < 0 || l->items[i].as.i > 255)
            rt_error(line, "files.write_bytes: item %d is not a byte (an Int from 0 to 255)", i);
    FILE *f = fopen(a[0].as.s, "wb");
    if (!f) rt_error(line, "cannot open '%s': %s", a[0].as.s, strerror(errno));
    for (int i = 0; i < l->count; i++) fputc((int)l->items[i].as.i, f);
    if (fclose(f) != 0) rt_error(line, "cannot write '%s': %s", a[0].as.s, strerror(errno));
    return v_null();
}
static Value f_chmod(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_STR) rt_error(line, "files.chmod expects a file path String");
    if (a[1].t != V_INT || a[1].as.i < 0 || a[1].as.i > 07777) rt_error(line, "files.chmod expects a mode Int such as 493 (0o755)");
    if (chmod(a[0].as.s, (mode_t)a[1].as.i) != 0) rt_error(line, "cannot change mode of '%s': %s", a[0].as.s, strerror(errno));
    return v_null();
}
static const Native files_fns[] = {
    {"read", 1, 1, f_read}, {"write", 2, 2, f_write}, {"append", 2, 2, f_append}, {"exists", 1, 1, f_exists},
    {"read_bytes", 1, 1, f_read_bytes}, {"write_bytes", 2, 2, f_write_bytes}, {"chmod", 2, 2, f_chmod},
};

static Value t_now(Value *a, int n, int line) {
    (void)a; (void)n; (void)line;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return v_float((double)ts.tv_sec + ts.tv_nsec / 1e9);
}
static Value t_sleep(Value *a, int n, int line) {
    (void)n;
    double s = num_arg(a[0], "time.sleep", line);
    if (s < 0) rt_error(line, "time.sleep: negative duration");
    fflush(stdout);
    struct timespec ts = { (time_t)s, (long)((s - (double)(time_t)s) * 1e9) };
    nanosleep(&ts, NULL);
    return v_null();
}
static const Native time_fns[] = { {"now", 0, 0, t_now}, {"sleep", 1, 1, t_sleep} };

static Value s_exit(Value *a, int n, int line) {
    int code = 0;
    if (n == 1) { if (a[0].t != V_INT) rt_error(line, "system.exit expects an Int"); code = (int)a[0].as.i; }
    fflush(stdout);
    exit(code);
}
static Value s_getenv(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_STR) rt_error(line, "system.getenv expects a String");
    const char *v = getenv(a[0].as.s);
    return v ? v_str(vy_strdup(v)) : v_null();
}
static Value s_gc(Value *a, int n, int line) {
    (void)a; (void)n; (void)line;
    return v_int((long long)gc_collect());
}
int vy_script_argc = 0;
char **vy_script_argv = NULL;
static Value s_args(Value *a, int n, int line) {
    (void)a; (void)n; (void)line;
    List *l = list_new();
    for (int i = 0; i < vy_script_argc; i++) list_push(l, v_str(vy_strdup(vy_script_argv[i])));
    return v_list(l);
}
/* system.run("cmd"): runs a shell command; returns {"code": exit status, "output": what it printed to stdout} */
static Value s_run(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_STR) rt_error(line, "system.run expects a command String");
    fflush(stdout);
    FILE *p = popen(a[0].as.s, "r");
    if (!p) rt_error(line, "system.run: cannot start the command: %s", strerror(errno));
    size_t cap = 256, len = 0;
    char *buf = vy_malloc(cap);
    size_t got;
    while ((got = fread(buf + len, 1, cap - len - 1, p)) > 0) {
        len += got;
        if (len + 1 >= cap) { cap *= 2; buf = vy_realloc(buf, cap); }
    }
    buf[len] = 0;
    int st = pclose(p);
    int code = WIFEXITED(st) ? WEXITSTATUS(st) : (WIFSIGNALED(st) ? 128 + WTERMSIG(st) : -1);
    Map *m = map_new();
    Value res = v_map(m);
    map_set(m, "code", v_int(code));
    map_set(m, "output", v_str(buf));
    return res;
}
/* system.set_depth(n): the recursion limit (default 2000) */
static Value s_set_depth(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_INT) rt_error(line, "system.set_depth expects an Int");
    if (a[0].as.i < 100 || a[0].as.i > vy_depth_ceiling)
        rt_error(line, "system.set_depth: the limit must be between 100 and %d on this system", vy_depth_ceiling);
    vy_max_depth = (int)a[0].as.i;
    return v_null();
}
static const Native system_fns[] = { {"exit", 0, 1, s_exit}, {"getenv", 1, 1, s_getenv}, {"gc", 0, 0, s_gc}, {"args", 0, 0, s_args},
                                     {"run", 1, 1, s_run}, {"set_depth", 1, 1, s_set_depth} };


/* ---------------------------------------------------------------- json */
static void json_str(SB *b, const char *s) {
    sb_adds(b, "\"");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
            case '"': sb_adds(b, "\\\""); break;
            case '\\': sb_adds(b, "\\\\"); break;
            case '\n': sb_adds(b, "\\n"); break;
            case '\r': sb_adds(b, "\\r"); break;
            case '\t': sb_adds(b, "\\t"); break;
            default:
                if (c < 0x20) { char t[8]; snprintf(t, sizeof t, "\\u%04x", c); sb_adds(b, t); }
                else sb_add(b, (const char *)&c, 1);
        }
    }
    sb_adds(b, "\"");
}

static void json_out(Value v, SB *b, int depth, int line) {
    if (depth > 200) rt_error(line, "json.stringify: nesting too deep (cyclic value?)");
    char tmp[64];
    switch (v.t) {
        case V_NULL: sb_adds(b, "null"); break;
        case V_BOOL: sb_adds(b, v.as.b ? "true" : "false"); break;
        case V_INT: snprintf(tmp, sizeof tmp, "%lld", v.as.i); sb_adds(b, tmp); break;
        case V_FLOAT:
            if (isnan(v.as.f) || isinf(v.as.f)) rt_error(line, "json.stringify: cannot encode nan/inf");
            fmt_float(v.as.f, tmp, sizeof tmp);
            sb_adds(b, tmp);
            break;
        case V_STR: json_str(b, v.as.s); break;
        case V_LIST:
            sb_adds(b, "[");
            for (int i = 0; i < v.as.list->count; i++) {
                if (i) sb_adds(b, ",");
                json_out(v.as.list->items[i], b, depth + 1, line);
            }
            sb_adds(b, "]");
            break;
        case V_MAP:
            sb_adds(b, "{");
            for (int i = 0; i < v.as.map->count; i++) {
                if (i) sb_adds(b, ",");
                json_str(b, v.as.map->keys[i]);
                sb_adds(b, ":");
                json_out(v.as.map->vals[i], b, depth + 1, line);
            }
            sb_adds(b, "}");
            break;
        case V_INST:
            sb_adds(b, "{");
            for (int i = 0; i < v.as.inst->fields->count; i++) {
                if (i) sb_adds(b, ",");
                json_str(b, v.as.inst->fields->keys[i]);
                sb_adds(b, ":");
                json_out(v.as.inst->fields->vals[i], b, depth + 1, line);
            }
            sb_adds(b, "}");
            break;
        default: rt_error(line, "json.stringify: cannot encode a value of type %s", type_name(v));
    }
}

static Value j_stringify(Value *a, int n, int line) {
    (void)n;
    SB b;
    sb_init(&b);
    json_out(a[0], &b, 0, line);
    return v_str(b.s);
}

typedef struct { const char *s; size_t i; int line; } JP;

static _Noreturn void jfail(JP *p, const char *msg) {
    rt_error(p->line, "json.parse: %s at position %zu", msg, p->i);
}
static void jws(JP *p) { while (p->s[p->i] == ' ' || p->s[p->i] == '\t' || p->s[p->i] == '\n' || p->s[p->i] == '\r') p->i++; }

static int hex4(JP *p) {
    int v = 0;
    for (int k = 0; k < 4; k++) {
        char c = p->s[p->i];
        int d = isdigit((unsigned char)c) ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0) jfail(p, "bad \\u escape");
        v = v * 16 + d;
        p->i++;
    }
    return v;
}

static void utf8_add(SB *b, unsigned cp) {
    char t[4];
    size_t n;
    if (cp < 0x80) { t[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { t[0] = (char)(0xC0 | (cp >> 6)); t[1] = (char)(0x80 | (cp & 0x3F)); n = 2; }
    else if (cp < 0x10000) { t[0] = (char)(0xE0 | (cp >> 12)); t[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); t[2] = (char)(0x80 | (cp & 0x3F)); n = 3; }
    else { t[0] = (char)(0xF0 | (cp >> 18)); t[1] = (char)(0x80 | ((cp >> 12) & 0x3F)); t[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); t[3] = (char)(0x80 | (cp & 0x3F)); n = 4; }
    sb_add(b, t, n);
}

static char *jstring(JP *p) {
    SB b;
    sb_init(&b);
    p->i++;  /* opening quote */
    for (;;) {
        char c = p->s[p->i];
        if (!c) jfail(p, "unterminated string");
        p->i++;
        if (c == '"') break;
        if (c != '\\') { sb_add(&b, &c, 1); continue; }
        char e = p->s[p->i++];
        switch (e) {
            case '"': case '\\': case '/': sb_add(&b, &e, 1); break;
            case 'b': sb_adds(&b, "\b"); break;
            case 'f': sb_adds(&b, "\f"); break;
            case 'n': sb_adds(&b, "\n"); break;
            case 'r': sb_adds(&b, "\r"); break;
            case 't': sb_adds(&b, "\t"); break;
            case 'u': {
                unsigned cp = (unsigned)hex4(p);
                if (cp >= 0xD800 && cp < 0xDC00 && p->s[p->i] == '\\' && p->s[p->i + 1] == 'u') {
                    p->i += 2;
                    unsigned lo = (unsigned)hex4(p);
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8_add(&b, cp);
                break;
            }
            default: jfail(p, "bad escape in string");
        }
    }
    return b.s;
}

static Value jvalue(JP *p, int depth) {
    if (depth > 200) jfail(p, "nesting too deep");
    jws(p);
    char c = p->s[p->i];
    if (c == '{') {
        p->i++;
        Map *m = map_new();
        jws(p);
        if (p->s[p->i] == '}') { p->i++; return v_map(m); }
        for (;;) {
            jws(p);
            if (p->s[p->i] != '"') jfail(p, "expected a string key");
            char *k = jstring(p);
            jws(p);
            if (p->s[p->i] != ':') jfail(p, "expected ':'");
            p->i++;
            map_set(m, k, jvalue(p, depth + 1));
            free(k);
            jws(p);
            if (p->s[p->i] == ',') { p->i++; continue; }
            if (p->s[p->i] == '}') { p->i++; break; }
            jfail(p, "expected ',' or '}'");
        }
        return v_map(m);
    }
    if (c == '[') {
        p->i++;
        List *l = list_new();
        jws(p);
        if (p->s[p->i] == ']') { p->i++; return v_list(l); }
        for (;;) {
            list_push(l, jvalue(p, depth + 1));
            jws(p);
            if (p->s[p->i] == ',') { p->i++; continue; }
            if (p->s[p->i] == ']') { p->i++; break; }
            jfail(p, "expected ',' or ']'");
        }
        return v_list(l);
    }
    if (c == '"') return v_str(jstring(p));
    if (!strncmp(p->s + p->i, "true", 4)) { p->i += 4; return v_bool(true); }
    if (!strncmp(p->s + p->i, "false", 5)) { p->i += 5; return v_bool(false); }
    if (!strncmp(p->s + p->i, "null", 4)) { p->i += 4; return v_null(); }
    if (c == '-' || isdigit((unsigned char)c)) {
        size_t st = p->i;
        bool isf = false;
        if (c == '-') p->i++;
        if (!isdigit((unsigned char)p->s[p->i])) jfail(p, "invalid number");
        while (isdigit((unsigned char)p->s[p->i])) p->i++;
        if (p->s[p->i] == '.') { isf = true; p->i++; if (!isdigit((unsigned char)p->s[p->i])) jfail(p, "invalid number"); while (isdigit((unsigned char)p->s[p->i])) p->i++; }
        if (p->s[p->i] == 'e' || p->s[p->i] == 'E') {
            isf = true; p->i++;
            if (p->s[p->i] == '+' || p->s[p->i] == '-') p->i++;
            if (!isdigit((unsigned char)p->s[p->i])) jfail(p, "invalid number");
            while (isdigit((unsigned char)p->s[p->i])) p->i++;
        }
        char *t = vy_strndup(p->s + st, p->i - st);
        Value v;
        errno = 0;
        if (!isf) { long long x = strtoll(t, NULL, 10); v = errno == ERANGE ? v_float(strtod(t, NULL)) : v_int(x); }
        else v = v_float(strtod(t, NULL));
        free(t);
        return v;
    }
    if (!c) jfail(p, "unexpected end of input");
    jfail(p, "unexpected character");
}

static Value j_parse(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_STR) rt_error(line, "json.parse expects a String but got %s", type_name(a[0]));
    JP p = { a[0].as.s, 0, line };
    Value v = jvalue(&p, 0);
    jws(&p);
    if (p.s[p.i]) jfail(&p, "unexpected trailing data");
    return v;
}

char *rt_json_stringify(Value v, int line) {
    SB b;
    sb_init(&b);
    json_out(v, &b, 0, line);
    return b.s;
}

Value rt_json_parse(const char *text, int line) {
    JP p = { text, 0, line };
    Value v = jvalue(&p, 0);
    jws(&p);
    if (p.s[p.i]) jfail(&p, "unexpected trailing data");
    return v;
}

static const Native json_fns[] = { {"parse", 1, 1, j_parse}, {"stringify", 1, 1, j_stringify} };

static Value build(const Native *fns, size_t n) {
    Map *m = map_new();
    for (size_t i = 0; i < n; i++) {
        Value v = {V_NATIVE, {0}};
        v.as.native = &fns[i];
        map_set(m, fns[i].name, v);
    }
    return v_map(m);
}

Value rt_native_module(const char *name, int line) {
    (void)line;
    if (!strcmp(name, "math")) {
        Value m = build(math_fns, sizeof math_fns / sizeof math_fns[0]);
        map_set(m.as.map, "pi", v_float(3.14159265358979323846));
        map_set(m.as.map, "e", v_float(2.71828182845904523536));
        return m;
    }
    if (!strcmp(name, "files")) return build(files_fns, sizeof files_fns / sizeof files_fns[0]);
    if (!strcmp(name, "time")) return build(time_fns, sizeof time_fns / sizeof time_fns[0]);
    if (!strcmp(name, "http")) return http_module();
    if (!strcmp(name, "core")) return core_module();
    if (!strcmp(name, "date")) return date_module();
    if (!strcmp(name, "network")) return network_module();
    if (!strcmp(name, "database")) return database_module();
    if (!strcmp(name, "json")) return build(json_fns, sizeof json_fns / sizeof json_fns[0]);
    if (!strcmp(name, "system")) return build(system_fns, sizeof system_fns / sizeof system_fns[0]);
    return v_null();
}
