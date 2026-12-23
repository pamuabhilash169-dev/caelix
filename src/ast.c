#include "caelix.h"

Node *node_new(NodeKind kind, int line) {
    Node *n = vy_calloc(1, sizeof(Node));
    n->kind = kind;
    n->line = line;
    n->file = vy_parse_file;
    return n;
}

void node_add(Node *p, Node *c) {
    if (p->count == p->cap) {
        p->cap = p->cap ? p->cap * 2 : 4;
        p->items = vy_realloc(p->items, (size_t)p->cap * sizeof(Node *));
    }
    p->items[p->count++] = c;
}

void node_add_name(Node *n, char *name) {
    if (n->nnames == n->ncap) {
        n->ncap = n->ncap ? n->ncap * 2 : 4;
        n->names = vy_realloc(n->names, (size_t)n->ncap * sizeof(char *));
    }
    n->names[n->nnames++] = name;
}
