/* Precise mark-and-sweep garbage collector.
 *
 * Collected objects: strings, lists, maps, functions, classes, instances.
 * Roots: every live Env (see env registry in runtime.c), the temp-root stack
 * (root_push / root_restore), and an interpreter callback (return value,
 * module cache).
 * Collection only happens at statement boundaries (gc_safepoint) or when
 * system.gc() is called, so natives never see an object vanish mid-call.
 * Any Value the interpreter holds in a C local across a nested eval/call must
 * be pushed on the temp-root stack.
 */
#include "caelix.h"
#include <stddef.h>

typedef struct StrObj { GcHdr gc; char s[]; } StrObj;

static GcHdr *objects = NULL;
size_t vy_gc_since = 0;                /* bytes allocated since last collection (read by the inline safepoint check) */
size_t vy_gc_threshold = 1u << 20;
bool vy_gc_stress = false;
#define since vy_gc_since
#define threshold vy_gc_threshold
#define stress vy_gc_stress
static bool inited = false, stats = false;
static unsigned long n_collections = 0, n_freed = 0;

static Value *roots = NULL;
static int nroots = 0, caproots = 0;
#define MAX_ROOT_CBS 8
static void (*extra_roots[MAX_ROOT_CBS])(void);
static int n_extra_roots = 0;

static GcHdr **work = NULL;
static size_t nwork = 0, capwork = 0;

static void print_stats(void) {
    fprintf(stderr, "[gc] collections=%lu freed=%lu\n", n_collections, n_freed);
}

static void gc_init(void) {
    inited = true;
    const char *s = getenv("CAELIX_GC_STRESS");
    stress = s && *s && *s != '0';
    if (getenv("CAELIX_GC_STATS")) { stats = true; atexit(print_stats); }
}

void gc_add_root_callback(void (*cb)(void)) {
    if (n_extra_roots < MAX_ROOT_CBS) extra_roots[n_extra_roots++] = cb;
}

void *gc_new(GcKind kind, size_t size) {
    if (!inited) gc_init();
    GcHdr *h = vy_calloc(1, size);
    h->kind = kind;
    h->next = objects;
    objects = h;
    since += size;
    return h;
}

void gc_account(long delta) { if (delta > 0) since += (size_t)delta; }

Value v_str(char *owned) {
    if (!inited) gc_init();
    size_t n = strlen(owned);
    StrObj *o = vy_malloc(sizeof(StrObj) + n + 1);
    o->gc.kind = GC_STR;
    o->gc.mark = 0;
    o->gc.next = objects;
    objects = &o->gc;
    memcpy(o->s, owned, n + 1);
    free(owned);
    since += sizeof(StrObj) + n + 1;
    Value v = {V_STR, {0}};
    v.as.s = o->s;
    return v;
}

void root_push(Value v) {
    if (nroots == caproots) {
        caproots = caproots ? caproots * 2 : 256;
        roots = vy_realloc(roots, (size_t)caproots * sizeof(Value));
    }
    roots[nroots++] = v;
}
int root_top(void) { return nroots; }
void root_restore(int top) { nroots = top; }

static GcHdr *hdr_of(Value v) {
    switch (v.t) {
        case V_STR: return (GcHdr *)(v.as.s - offsetof(StrObj, s));
        case V_LIST: return &v.as.list->gc;
        case V_MAP: return &v.as.map->gc;
        case V_FUNC: return &v.as.fn->gc;
        case V_CLASS: return &v.as.cls->gc;
        case V_INST: return &v.as.inst->gc;
        default: return NULL;
    }
}

static void mark_hdr(GcHdr *h) {
    if (!h || h->mark) return;
    h->mark = 1;
    if (h->kind == GC_STR) return;
    if (nwork == capwork) {
        capwork = capwork ? capwork * 2 : 256;
        work = vy_realloc(work, capwork * sizeof(GcHdr *));
    }
    work[nwork++] = h;
}

void gc_mark_value(Value v) { mark_hdr(hdr_of(v)); }

static void drain(void) {
    while (nwork) {
        GcHdr *h = work[--nwork];
        switch (h->kind) {
            case GC_LIST: {
                List *l = (List *)h;
                for (int i = 0; i < l->count; i++) gc_mark_value(l->items[i]);
                break;
            }
            case GC_MAP: {
                Map *m = (Map *)h;
                for (int i = 0; i < m->count; i++) gc_mark_value(m->vals[i]);
                break;
            }
            case GC_FUNC: {
                Func *f = (Func *)h;
                if (f->bound) gc_mark_value(f->self);
                if (f->owner) mark_hdr(&f->owner->gc);
                break;
            }
            case GC_CLASS: {
                Class *c = (Class *)h;
                if (c->parent) mark_hdr(&c->parent->gc);
                break;
            }
            case GC_INST: {
                Instance *in = (Instance *)h;
                mark_hdr(&in->cls->gc);
                mark_hdr(&in->fields->gc);
                break;
            }
            default: break;
        }
    }
}

static size_t obj_size(GcHdr *h) {
    switch (h->kind) {
        case GC_STR: return sizeof(StrObj) + strlen(((StrObj *)h)->s) + 1;
        case GC_LIST: return sizeof(List) + (size_t)((List *)h)->cap * sizeof(Value);
        case GC_MAP: return sizeof(Map) + (size_t)((Map *)h)->cap * (sizeof(char *) + sizeof(Value));
        case GC_FUNC: return sizeof(Func);
        case GC_CLASS: return sizeof(Class);
        default: return sizeof(Instance);
    }
}

static void free_obj(GcHdr *h) {
    switch (h->kind) {
        case GC_LIST: free(((List *)h)->items); break;
        case GC_MAP: {
            Map *m = (Map *)h;
            for (int i = 0; i < m->count; i++) free(m->keys[i]);
            free(m->keys);
            free(m->vals);
            free(m->idx);
            break;
        }
        default: break;
    }
    free(h);
}

size_t gc_collect(void) {
    if (!inited) gc_init();
    for (Env *e = vy_env_head; e; e = e->next)
        for (int i = 0; i < e->count; i++) gc_mark_value(e->vals[i]);
    for (int i = 0; i < nroots; i++) gc_mark_value(roots[i]);
    for (int i = 0; i < n_extra_roots; i++) extra_roots[i]();
    drain();

    size_t live = 0, live_bytes = 0;
    GcHdr **pp = &objects;
    while (*pp) {
        GcHdr *h = *pp;
        if (h->mark) {
            h->mark = 0;
            live++;
            live_bytes += obj_size(h);
            pp = &h->next;
        } else {
            *pp = h->next;
            free_obj(h);
            n_freed++;
        }
    }
    n_collections++;
    since = 0;
    threshold = live_bytes > (1u << 20) ? live_bytes : (1u << 20);
    return live;
}

void gc_safepoint(void) {
    if (!inited) gc_init();
    if (stress || since > threshold) gc_collect();
}
