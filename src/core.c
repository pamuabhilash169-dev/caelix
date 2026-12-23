/* core module: text and list utilities (split, join, sort, pop, ...). */
#include "caelix.h"
#include <ctype.h>

static const char *S(Value v, const char *fn, int line) {
    if (v.t != V_STR) rt_error(line, "core.%s expects a String but got %s", fn, type_name(v));
    return v.as.s;
}
static List *L(Value v, const char *fn, int line) {
    if (v.t != V_LIST) rt_error(line, "core.%s expects a List but got %s", fn, type_name(v));
    return v.as.list;
}
static long long I(Value v, const char *fn, int line) {
    if (v.t != V_INT) rt_error(line, "core.%s expects an Int but got %s", fn, type_name(v));
    return v.as.i;
}

/* ---------------------------------------------------------------- strings */
static Value c_upper(Value *a, int n, int line) {
    (void)n;
    char *r = vy_strdup(S(a[0], "upper", line));
    for (char *p = r; *p; p++) *p = (char)toupper((unsigned char)*p);
    return v_str(r);
}
static Value c_lower(Value *a, int n, int line) {
    (void)n;
    char *r = vy_strdup(S(a[0], "lower", line));
    for (char *p = r; *p; p++) *p = (char)tolower((unsigned char)*p);
    return v_str(r);
}
static Value c_trim(Value *a, int n, int line) {
    (void)n;
    const char *s = S(a[0], "trim", line);
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len && isspace((unsigned char)s[len - 1])) len--;
    return v_str(vy_strndup(s, len));
}
static Value c_split(Value *a, int n, int line) {
    (void)n;
    const char *s = S(a[0], "split", line), *sep = S(a[1], "split", line);
    List *out = list_new();
    Value res = v_list(out);
    if (!*sep) {
        for (const char *p = s; *p; p++) list_push(out, v_str(vy_strndup(p, 1)));
        return res;
    }
    size_t sl = strlen(sep);
    const char *p = s, *hit;
    while ((hit = strstr(p, sep))) {
        list_push(out, v_str(vy_strndup(p, (size_t)(hit - p))));
        p = hit + sl;
    }
    list_push(out, v_str(vy_strdup(p)));
    return res;
}
static Value c_join(Value *a, int n, int line) {
    (void)n;
    List *l = L(a[0], "join", line);
    const char *sep = S(a[1], "join", line);
    size_t sl = strlen(sep), cap = 64, len = 0;
    char *out = vy_malloc(cap);
    out[0] = 0;
    for (int i = 0; i < l->count; i++) {
        char *piece = value_to_string(l->items[i], false);
        size_t pl = strlen(piece);
        while (len + pl + sl + 1 > cap) { cap *= 2; out = vy_realloc(out, cap); }
        if (i) { memcpy(out + len, sep, sl); len += sl; }
        memcpy(out + len, piece, pl);
        len += pl;
        free(piece);
    }
    out[len] = 0;
    return v_str(out);
}
static Value c_replace(Value *a, int n, int line) {
    (void)n;
    const char *s = S(a[0], "replace", line), *from = S(a[1], "replace", line), *to = S(a[2], "replace", line);
    if (!*from) rt_error(line, "core.replace: the text to replace cannot be empty");
    size_t fl = strlen(from), tl = strlen(to), cap = strlen(s) + 16, len = 0;
    char *out = vy_malloc(cap);
    const char *p = s, *hit;
    while ((hit = strstr(p, from))) {
        size_t chunk = (size_t)(hit - p);
        while (len + chunk + tl + 1 > cap) { cap *= 2; out = vy_realloc(out, cap); }
        memcpy(out + len, p, chunk); len += chunk;
        memcpy(out + len, to, tl); len += tl;
        p = hit + fl;
    }
    size_t rest = strlen(p);
    while (len + rest + 1 > cap) { cap *= 2; out = vy_realloc(out, cap); }
    memcpy(out + len, p, rest + 1);
    return v_str(out);
}
static Value c_starts_with(Value *a, int n, int line) {
    (void)n;
    const char *s = S(a[0], "starts_with", line), *p = S(a[1], "starts_with", line);
    return v_bool(strncmp(s, p, strlen(p)) == 0);
}
static Value c_ends_with(Value *a, int n, int line) {
    (void)n;
    const char *s = S(a[0], "ends_with", line), *p = S(a[1], "ends_with", line);
    size_t sl = strlen(s), pl = strlen(p);
    return v_bool(pl <= sl && strcmp(s + sl - pl, p) == 0);
}
static Value c_index_of(Value *a, int n, int line) {
    (void)n;
    if (a[0].t == V_STR) {
        const char *hit = strstr(a[0].as.s, S(a[1], "index_of", line));
        return v_int(hit ? (long long)(hit - a[0].as.s) : -1);
    }
    List *l = L(a[0], "index_of", line);
    for (int i = 0; i < l->count; i++) if (value_equals(l->items[i], a[1])) return v_int(i);
    return v_int(-1);
}
static long long clampi(long long i, long long len) {
    if (i < 0) i += len;
    return i < 0 ? 0 : i > len ? len : i;
}
static Value c_slice(Value *a, int n, int line) {
    long long len;
    if (a[0].t == V_STR) len = (long long)strlen(a[0].as.s);
    else if (a[0].t == V_LIST) len = a[0].as.list->count;
    else rt_error(line, "core.slice expects a String or List but got %s", type_name(a[0]));
    long long s = clampi(I(a[1], "slice", line), len);
    long long e = n > 2 ? clampi(I(a[2], "slice", line), len) : len;
    if (e < s) e = s;
    if (a[0].t == V_STR) return v_str(vy_strndup(a[0].as.s + s, (size_t)(e - s)));
    List *out = list_new();
    Value res = v_list(out);
    for (long long i = s; i < e; i++) list_push(out, a[0].as.list->items[i]);
    return res;
}
static Value c_chars(Value *a, int n, int line) {
    (void)n;
    const char *s = S(a[0], "chars", line);
    List *out = list_new();
    Value res = v_list(out);
    for (; *s; s++) list_push(out, v_str(vy_strndup(s, 1)));
    return res;
}
static Value c_ord(Value *a, int n, int line) {
    (void)n;
    const char *s = S(a[0], "ord", line);
    if (strlen(s) != 1) rt_error(line, "core.ord expects a single-character String");
    return v_int((unsigned char)s[0]);
}
static Value c_chr(Value *a, int n, int line) {
    (void)n;
    long long c = I(a[0], "chr", line);
    if (c < 1 || c > 127) rt_error(line, "core.chr expects an ASCII code from 1 to 127");
    char b[2] = { (char)c, 0 };
    return v_str(vy_strdup(b));
}
static Value pad(Value *a, int n, int line, bool left) {
    const char *name = left ? "pad_left" : "pad_right";
    const char *s = S(a[0], name, line);
    long long w = I(a[1], name, line);
    const char *fill = n > 2 ? S(a[2], name, line) : " ";
    if (strlen(fill) != 1) rt_error(line, "core.%s fill must be a single character", name);
    long long len = (long long)strlen(s);
    if (w > 10000000) rt_error(line, "core.%s: width too large", name);
    if (w <= len) return v_str(vy_strdup(s));
    char *out = vy_malloc((size_t)w + 1);
    size_t padn = (size_t)(w - len);
    if (left) { memset(out, fill[0], padn); memcpy(out + padn, s, (size_t)len); }
    else { memcpy(out, s, (size_t)len); memset(out + len, fill[0], padn); }
    out[w] = 0;
    return v_str(out);
}
static Value c_pad_left(Value *a, int n, int line) { return pad(a, n, line, true); }
static Value c_pad_right(Value *a, int n, int line) { return pad(a, n, line, false); }

/* ------------------------------------------------------------------ lists */
static int cmp_values(Value a, Value b, const char *fn, int line) {
    if ((a.t == V_INT || a.t == V_FLOAT) && (b.t == V_INT || b.t == V_FLOAT)) {
        if (a.t == V_INT && b.t == V_INT) return (a.as.i > b.as.i) - (a.as.i < b.as.i);
        double x = a.t == V_INT ? (double)a.as.i : a.as.f, y = b.t == V_INT ? (double)b.as.i : b.as.f;
        return (x > y) - (x < y);
    }
    if (a.t == V_STR && b.t == V_STR) { int c = strcmp(a.as.s, b.as.s); return (c > 0) - (c < 0); }
    rt_error(line, "core.%s: cannot compare %s and %s", fn, type_name(a), type_name(b));
}

typedef struct { Value key; Value val; } Pair;

static void msort(Pair *a, Pair *tmp, int n, const char *fn, int line) {
    if (n < 2) return;
    int mid = n / 2;
    msort(a, tmp, mid, fn, line);
    msort(a + mid, tmp, n - mid, fn, line);
    int i = 0, j = mid, k = 0;
    while (i < mid && j < n) tmp[k++] = cmp_values(a[j].key, a[i].key, fn, line) < 0 ? a[j++] : a[i++];
    while (i < mid) tmp[k++] = a[i++];
    while (j < n) tmp[k++] = a[j++];
    memcpy(a, tmp, (size_t)n * sizeof(Pair));
}

static Value sort_impl(Value list, const char *keyname, const char *fn, int line) {
    List *l = L(list, fn, line);
    int n = l->count;
    Pair *p = vy_malloc((size_t)(n ? n : 1) * sizeof(Pair));
    Pair *tmp = vy_malloc((size_t)(n ? n : 1) * sizeof(Pair));
    for (int i = 0; i < n; i++) {
        p[i].val = l->items[i];
        if (keyname) {
            Value item = l->items[i];
            Map *m = item.t == V_MAP ? item.as.map : item.t == V_INST ? item.as.inst->fields : NULL;
            if (!m) rt_error(line, "core.%s expects a list of maps but found %s", fn, type_name(item));
            int idx = map_find(m, keyname);
            if (idx < 0) rt_error(line, "core.%s: item %d has no key '%s'", fn, i, keyname);
            p[i].key = m->vals[idx];
        } else p[i].key = l->items[i];
    }
    msort(p, tmp, n, fn, line);
    List *out = list_new();
    Value res = v_list(out);
    for (int i = 0; i < n; i++) list_push(out, p[i].val);
    free(p); free(tmp);
    return res;
}
static Value c_sort(Value *a, int n, int line) { (void)n; return sort_impl(a[0], NULL, "sort", line); }
static Value c_sort_by(Value *a, int n, int line) { (void)n; return sort_impl(a[0], S(a[1], "sort_by", line), "sort_by", line); }

static Value c_reverse(Value *a, int n, int line) {
    (void)n;
    if (a[0].t == V_STR) {
        size_t len = strlen(a[0].as.s);
        char *r = vy_malloc(len + 1);
        for (size_t i = 0; i < len; i++) r[i] = a[0].as.s[len - 1 - i];
        r[len] = 0;
        return v_str(r);
    }
    List *l = L(a[0], "reverse", line);
    List *out = list_new();
    Value res = v_list(out);
    for (int i = l->count - 1; i >= 0; i--) list_push(out, l->items[i]);
    return res;
}
static Value c_pop(Value *a, int n, int line) {
    (void)n;
    List *l = L(a[0], "pop", line);
    if (!l->count) rt_error(line, "core.pop: the list is empty");
    return l->items[--l->count];
}
static Value c_insert(Value *a, int n, int line) {
    (void)n;
    List *l = L(a[0], "insert", line);
    long long idx = I(a[1], "insert", line);
    if (idx < 0) idx += l->count;
    if (idx < 0 || idx > l->count) rt_error(line, "core.insert: index %lld out of range (length %d)", I(a[1], "insert", line), l->count);
    list_push(l, v_null());
    memmove(&l->items[idx + 1], &l->items[idx], (size_t)(l->count - 1 - idx) * sizeof(Value));
    l->items[idx] = a[2];
    return v_null();
}
static Value c_sum(Value *a, int n, int line) {
    (void)n;
    List *l = L(a[0], "sum", line);
    Value total = v_int(0);
    for (int i = 0; i < l->count; i++) total = rt_binary(T_PLUS, total, l->items[i], line);
    return total;
}
static Value c_range(Value *a, int n, int line) {
    long long from = I(a[0], "range", line), to = I(a[1], "range", line);
    long long step = n > 2 ? I(a[2], "range", line) : 1;
    if (step == 0) rt_error(line, "core.range: step cannot be 0");
    List *out = list_new();
    Value res = v_list(out);
    long long count = 0;
    for (long long i = from; step > 0 ? i <= to : i >= to; i += step) {
        if (++count > 10000000) rt_error(line, "core.range: more than 10,000,000 items");
        list_push(out, v_int(i));
        if ((step > 0 && i > to - step) || (step < 0 && i < to - step)) break;
    }
    return res;
}
static Value c_unique(Value *a, int n, int line) {
    (void)n;
    List *l = L(a[0], "unique", line);
    List *out = list_new();
    Value res = v_list(out);
    for (int i = 0; i < l->count; i++) {
        bool seen = false;
        for (int j = 0; j < out->count && !seen; j++) seen = value_equals(out->items[j], l->items[i]);
        if (!seen) list_push(out, l->items[i]);
    }
    return res;
}
static Value extreme(Value *a, int line, int dir, const char *fn) {
    List *l = L(a[0], fn, line);
    if (!l->count) rt_error(line, "core.%s: the list is empty", fn);
    Value best = l->items[0];
    for (int i = 1; i < l->count; i++)
        if (cmp_values(l->items[i], best, fn, line) * dir > 0) best = l->items[i];
    return best;
}
static Value c_min(Value *a, int n, int line) { (void)n; return extreme(a, line, -1, "min"); }
static Value c_max(Value *a, int n, int line) { (void)n; return extreme(a, line, 1, "max"); }
static Value c_copy(Value *a, int n, int line) {
    (void)n;
    if (a[0].t == V_LIST) {
        List *out = list_new();
        Value res = v_list(out);
        for (int i = 0; i < a[0].as.list->count; i++) list_push(out, a[0].as.list->items[i]);
        return res;
    }
    if (a[0].t == V_MAP) {
        Map *out = map_new();
        Value res = v_map(out);
        for (int i = 0; i < a[0].as.map->count; i++) map_set(out, a[0].as.map->keys[i], a[0].as.map->vals[i]);
        return res;
    }
    rt_error(line, "core.copy expects a List or Map but got %s", type_name(a[0]));
}
static Value c_values(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_MAP) rt_error(line, "core.values expects a Map but got %s", type_name(a[0]));
    List *out = list_new();
    Value res = v_list(out);
    for (int i = 0; i < a[0].as.map->count; i++) list_push(out, a[0].as.map->vals[i]);
    return res;
}
static Value c_assert(Value *a, int n, int line) {
    if (value_truthy(a[0])) return v_null();
    if (n > 1) { char *m = value_to_string(a[1], false); rt_error(line, "assertion failed: %s", m); }
    rt_error(line, "assertion failed");
}

/* Bytes are a List of Ints from 0 to 255. */
static Value c_bytes(Value *a, int n, int line) {
    (void)n;
    const char *s = S(a[0], "bytes", line);
    List *l = list_new();
    Value res = v_list(l);
    for (; *s; s++) list_push(l, v_int((unsigned char)*s));
    return res;
}
static Value c_from_bytes(Value *a, int n, int line) {
    (void)n;
    if (a[0].t != V_LIST) rt_error(line, "core.from_bytes expects a List of byte values but got %s", type_name(a[0]));
    List *l = a[0].as.list;
    char *s = vy_malloc((size_t)l->count + 1);
    for (int i = 0; i < l->count; i++) {
        Value b = l->items[i];
        if (b.t != V_INT || b.as.i < 1 || b.as.i > 255) {
            free(s);
            rt_error(line, "core.from_bytes: item %d must be a byte from 1 to 255 (a String cannot hold 0)", i);
        }
        s[i] = (char)b.as.i;
    }
    s[l->count] = 0;
    return v_str(s);
}
/* Arithmetic that wraps around at 64 bits instead of raising an overflow error (hashes, checksums). */
static Value c_wadd(Value *a, int n, int line) { (void)n; return v_int((long long)((unsigned long long)I(a[0], "wadd", line) + (unsigned long long)I(a[1], "wadd", line))); }
static Value c_wsub(Value *a, int n, int line) { (void)n; return v_int((long long)((unsigned long long)I(a[0], "wsub", line) - (unsigned long long)I(a[1], "wsub", line))); }
static Value c_wmul(Value *a, int n, int line) { (void)n; return v_int((long long)((unsigned long long)I(a[0], "wmul", line) * (unsigned long long)I(a[1], "wmul", line))); }

static const Native core_fns[] = {
    {"bytes", 1, 1, c_bytes}, {"from_bytes", 1, 1, c_from_bytes},
    {"wadd", 2, 2, c_wadd}, {"wsub", 2, 2, c_wsub}, {"wmul", 2, 2, c_wmul},
    {"upper", 1, 1, c_upper}, {"lower", 1, 1, c_lower}, {"trim", 1, 1, c_trim},
    {"split", 2, 2, c_split}, {"join", 2, 2, c_join}, {"replace", 3, 3, c_replace},
    {"starts_with", 2, 2, c_starts_with}, {"ends_with", 2, 2, c_ends_with},
    {"index_of", 2, 2, c_index_of}, {"slice", 2, 3, c_slice}, {"chars", 1, 1, c_chars},
    {"ord", 1, 1, c_ord}, {"chr", 1, 1, c_chr}, {"pad_left", 2, 3, c_pad_left}, {"pad_right", 2, 3, c_pad_right},
    {"sort", 1, 1, c_sort}, {"sort_by", 2, 2, c_sort_by}, {"reverse", 1, 1, c_reverse},
    {"pop", 1, 1, c_pop}, {"insert", 3, 3, c_insert}, {"sum", 1, 1, c_sum}, {"range", 2, 3, c_range},
    {"unique", 1, 1, c_unique}, {"min", 1, 1, c_min}, {"max", 1, 1, c_max},
    {"copy", 1, 1, c_copy}, {"values", 1, 1, c_values}, {"assert", 1, 2, c_assert},
};

Value core_module(void) {
    Map *m = map_new();
    Value res = v_map(m);
    for (size_t i = 0; i < sizeof core_fns / sizeof core_fns[0]; i++) {
        Value v = {V_NATIVE, {0}};
        v.as.native = &core_fns[i];
        map_set(m, core_fns[i].name, v);
    }
    map_set(m, "version", v_str(vy_strdup(CAELIX_VERSION)));
    return res;
}
