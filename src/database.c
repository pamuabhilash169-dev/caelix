/* database module: a small embedded table store persisted as one JSON file.
 *
 * Layout: { tableName: { next_id: Int, rows: [ {id: Int, ...fields}, ... ] } }
 * Open databases are held in a table of slots; their data is a GC root.
 * Writes change memory only; call database.save(db) or database.close(db) to persist.
 * Rows handed back to scripts are shallow copies (nested lists/maps are shared). */
#define _POSIX_C_SOURCE 200809L
#include "caelix.h"
#include <errno.h>

#define MAX_DBS 32
typedef struct { bool used, dirty; char *path; Value data; } Db;
static Db dbs[MAX_DBS];
static bool roots_registered = false;

static void db_roots(void) {
    for (int i = 0; i < MAX_DBS; i++) if (dbs[i].used) gc_mark_value(dbs[i].data);
}

static Db *get_db(Value h, int line) {
    if (h.t != V_INT || h.as.i < 1 || h.as.i > MAX_DBS || !dbs[h.as.i - 1].used)
        rt_error(line, "database: invalid or closed database handle");
    return &dbs[h.as.i - 1];
}

static const char *str_arg(Value v, const char *what, int line) {
    if (v.t != V_STR) rt_error(line, "database: %s must be a String but got %s", what, type_name(v));
    return v.as.s;
}

static Map *table_of(Db *db, Value name, int line) {
    const char *n = str_arg(name, "table name", line);
    int i = map_find(db->data.as.map, n);
    if (i < 0) rt_error(line, "database: no such table '%s' (create it with database.create_table)", n);
    return db->data.as.map->vals[i].as.map;
}

static List *rows_of(Map *table) { return table->vals[map_find(table, "rows")].as.list; }

static Map *row_map(Value row, int line) {
    if (row.t != V_MAP) rt_error(line, "database: a row must be a Map but got %s", type_name(row));
    return row.as.map;
}

static Value copy_row(Map *src) {
    Map *c = map_new();
    Value v = v_map(c);
    for (int i = 0; i < src->count; i++) map_set(c, src->keys[i], src->vals[i]);
    return v;
}

static bool matches(Map *row, Map *where) {
    for (int i = 0; i < where->count; i++) {
        int j = map_find(row, where->keys[i]);
        if (j < 0 || !value_equals(row->vals[j], where->vals[i])) return false;
    }
    return true;
}

static Map *find_row(Map *table, long long id) {
    List *rows = rows_of(table);
    for (int i = 0; i < rows->count; i++) {
        Map *r = rows->items[i].as.map;
        int j = map_find(r, "id");
        if (j >= 0 && r->vals[j].t == V_INT && r->vals[j].as.i == id) return r;
    }
    return NULL;
}

static void check_encodable(Value v, int line) {
    char *s = rt_json_stringify(v, line);   /* raises for functions etc. */
    free(s);
}

static bool valid_data(Value v) {
    if (v.t != V_MAP) return false;
    Map *m = v.as.map;
    for (int i = 0; i < m->count; i++) {
        if (m->vals[i].t != V_MAP) return false;
        Map *t = m->vals[i].as.map;
        int ni = map_find(t, "next_id"), ri = map_find(t, "rows");
        if (ni < 0 || ri < 0 || t->vals[ni].t != V_INT || t->vals[ri].t != V_LIST) return false;
        List *rows = t->vals[ri].as.list;
        for (int k = 0; k < rows->count; k++) {
            if (rows->items[k].t != V_MAP) return false;
            int id = map_find(rows->items[k].as.map, "id");
            if (id < 0 || rows->items[k].as.map->vals[id].t != V_INT) return false;
        }
    }
    return true;
}

static void save_db(Db *db, int line) {
    if (!db->path) { db->dirty = false; return; }
    char *text = rt_json_stringify(db->data, line);
    char *tmp = vy_format("%s.tmp", db->path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { free(text); rt_error(line, "database: cannot write '%s': %s", tmp, strerror(errno)); }
    size_t len = strlen(text);
    bool ok = fwrite(text, 1, len, f) == len;
    ok = (fclose(f) == 0) && ok;
    free(text);
    if (!ok || rename(tmp, db->path) != 0) {
        int e = errno;
        remove(tmp);
        rt_error(line, "database: cannot save '%s': %s", db->path, strerror(e));
    }
    free(tmp);
    db->dirty = false;
}

static Value d_open(Value *a, int n, int line) {
    (void)n;
    const char *path = str_arg(a[0], "path", line);
    if (!roots_registered) { gc_add_root_callback(db_roots); roots_registered = true; }
    int slot = -1;
    for (int i = 0; i < MAX_DBS; i++) if (!dbs[i].used) { slot = i; break; }
    if (slot < 0) rt_error(line, "database: too many open databases (limit %d)", MAX_DBS);
    Value data = v_map(map_new());
    bool memory = !strcmp(path, ":memory:");
    if (!memory) {
        FILE *f = fopen(path, "rb");
        if (f) {
            size_t cap = 4096, len = 0, r;
            char *buf = vy_malloc(cap);
            while ((r = fread(buf + len, 1, cap - len - 1, f)) > 0) {
                len += r;
                if (len + 1 >= cap) { cap *= 2; buf = vy_realloc(buf, cap); }
            }
            fclose(f);
            buf[len] = 0;
            if (len) {
                data = rt_json_parse(buf, line);
                free(buf);
                if (!valid_data(data)) rt_error(line, "database: '%s' is not a valid Caelix database file", path);
            } else free(buf);
        } else if (errno != ENOENT) {
            rt_error(line, "database: cannot open '%s': %s", path, strerror(errno));
        }
    }
    dbs[slot].used = true;
    dbs[slot].dirty = false;
    dbs[slot].path = memory ? NULL : vy_strdup(path);
    dbs[slot].data = data;
    return v_int(slot + 1);
}

static Value d_save(Value *a, int n, int line) { (void)n; save_db(get_db(a[0], line), line); return v_null(); }

static Value d_close(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    if (db->dirty) save_db(db, line);
    free(db->path);
    db->path = NULL;
    db->used = false;
    db->data = v_null();
    return v_null();
}

static Value d_create_table(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    const char *name = str_arg(a[1], "table name", line);
    if (!*name) rt_error(line, "database: table name cannot be empty");
    if (map_find(db->data.as.map, name) >= 0) return v_bool(false);
    Map *t = map_new();
    Value tv = v_map(t);
    map_set(db->data.as.map, name, tv);       /* reachable before more allocation */
    map_set(t, "next_id", v_int(1));
    map_set(t, "rows", v_list(list_new()));
    db->dirty = true;
    return v_bool(true);
}

static Value d_drop_table(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    const char *name = str_arg(a[1], "table name", line);
    Map *m = db->data.as.map;
    int i = map_find(m, name);
    if (i < 0) return v_bool(false);
    map_remove_at(m, i);
    db->dirty = true;
    return v_bool(true);
}

static Value d_tables(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    List *l = list_new();
    Value res = v_list(l);
    for (int i = 0; i < db->data.as.map->count; i++) list_push(l, v_str(vy_strdup(db->data.as.map->keys[i])));
    return res;
}

static Value d_insert(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    Map *table = table_of(db, a[1], line);
    Map *src = row_map(a[2], line);
    if (map_find(src, "id") >= 0) rt_error(line, "database.insert: rows get their 'id' automatically; remove the 'id' key");
    check_encodable(a[2], line);
    int ni = map_find(table, "next_id");
    long long id = table->vals[ni].as.i;
    Map *row = map_new();
    Value rv = v_map(row);
    map_set(row, "id", v_int(id));
    for (int i = 0; i < src->count; i++) map_set(row, src->keys[i], src->vals[i]);
    list_push(rows_of(table), rv);
    table->vals[ni] = v_int(id + 1);
    db->dirty = true;
    return v_int(id);
}

static Value d_get(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    Map *table = table_of(db, a[1], line);
    if (a[2].t != V_INT) rt_error(line, "database.get: id must be an Int");
    Map *r = find_row(table, a[2].as.i);
    return r ? copy_row(r) : v_null();
}

static Value d_all(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    List *rows = rows_of(table_of(db, a[1], line));
    List *out = list_new();
    Value res = v_list(out);
    for (int i = 0; i < rows->count; i++) list_push(out, copy_row(rows->items[i].as.map));
    return res;
}

static Value d_find(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    List *rows = rows_of(table_of(db, a[1], line));
    Map *where = row_map(a[2], line);
    List *out = list_new();
    Value res = v_list(out);
    for (int i = 0; i < rows->count; i++)
        if (matches(rows->items[i].as.map, where)) list_push(out, copy_row(rows->items[i].as.map));
    return res;
}

static Value d_count(Value *a, int n, int line) {
    Db *db = get_db(a[0], line);
    List *rows = rows_of(table_of(db, a[1], line));
    if (n < 3) return v_int(rows->count);
    Map *where = row_map(a[2], line);
    long long c = 0;
    for (int i = 0; i < rows->count; i++) if (matches(rows->items[i].as.map, where)) c++;
    return v_int(c);
}

static Value d_update(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    Map *table = table_of(db, a[1], line);
    if (a[2].t != V_INT) rt_error(line, "database.update: id must be an Int");
    Map *changes = row_map(a[3], line);
    if (map_find(changes, "id") >= 0) rt_error(line, "database.update: the 'id' of a row cannot be changed");
    check_encodable(a[3], line);
    Map *r = find_row(table, a[2].as.i);
    if (!r) return v_bool(false);
    for (int i = 0; i < changes->count; i++) map_set(r, changes->keys[i], changes->vals[i]);
    db->dirty = true;
    return v_bool(true);
}

static Value d_delete(Value *a, int n, int line) {
    (void)n;
    Db *db = get_db(a[0], line);
    Map *table = table_of(db, a[1], line);
    if (a[2].t != V_INT) rt_error(line, "database.delete: id must be an Int");
    List *rows = rows_of(table);
    for (int i = 0; i < rows->count; i++) {
        Map *r = rows->items[i].as.map;
        if (r->vals[map_find(r, "id")].as.i == a[2].as.i) {
            memmove(&rows->items[i], &rows->items[i + 1], (size_t)(rows->count - i - 1) * sizeof(Value));
            rows->count--;
            db->dirty = true;
            return v_bool(true);
        }
    }
    return v_bool(false);
}

static const Native db_fns[] = {
    {"open", 1, 1, d_open}, {"close", 1, 1, d_close}, {"save", 1, 1, d_save},
    {"create_table", 2, 2, d_create_table}, {"drop_table", 2, 2, d_drop_table}, {"tables", 1, 1, d_tables},
    {"insert", 3, 3, d_insert}, {"get", 3, 3, d_get}, {"all", 2, 2, d_all}, {"find", 3, 3, d_find},
    {"count", 2, 3, d_count}, {"update", 4, 4, d_update}, {"delete", 3, 3, d_delete},
};

Value database_module(void) {
    Map *m = map_new();
    Value res = v_map(m);
    for (size_t i = 0; i < sizeof db_fns / sizeof db_fns[0]; i++) {
        Value v = {V_NATIVE, {0}};
        v.as.native = &db_fns[i];
        map_set(m, db_fns[i].name, v);
    }
    return res;
}
