/*
 * iropt.c: clean-up passes over the IR (ir.h). They run on every program before it is executed or compiled, so the
 * VM and the C backend both get smaller, simpler code. Every pass preserves behaviour exactly: nothing that can
 * raise an error, allocate observably, or touch a frame is ever removed or reordered.
 *
 *   1. unreachable code      instructions after an unconditional transfer (jmp, br, return) up to the next label
 *   2. jumps to the next     `jmp L` immediately followed by `L:`
 *   3. unused labels         labels nothing jumps to
 *   4. dead definitions      constants, copies and truthiness tests whose result register is never read
 *   5. repeated safepoints   two statement boundaries with nothing in between
 *
 * The passes feed each other (removing a dead copy can make its source dead), so they run to a fixed point.
 */
#include "ir.h"

int ir_opt_enabled = 1;

/* ------------------------------------------------------------------ which registers an instruction reads */
static void each_read(const IrInst *in, void (*f)(void *, int), void *ud) {
#define RD(x) do { if ((x) >= 0) f(ud, (x)); } while (0)
    switch (in->op) {
        case IR_MOV: case IR_STORE: case IR_SET: case IR_TYPED: case IR_UN: case IR_TRUTHY: case IR_STROP: case IR_MEMBER:
        case IR_BUFVAL: case IR_ASK: case IR_DSPPART: case IR_DSPEND: case IR_BR: case IR_SETRET: case IR_ITERCHK:
        case IR_REPCHK: case IR_ROOTPUSH: case IR_RETV: case IR_ECHO: RD(in->a); break;
        case IR_BIN: case IR_INDEX: case IR_SETMEMBER: RD(in->a); RD(in->b); break;
        case IR_LISTADD: case IR_MAPSET: RD(in->d); RD(in->a); break;
        case IR_SETINDEX: case IR_RNGCHK: case IR_RNGTEST: RD(in->a); RD(in->b); RD(in->c); break;
        case IR_ITERNEXT: RD(in->a); RD(in->b); RD(in->c); break;
        case IR_RNGSTEP: RD(in->a); RD(in->c); break;
        case IR_CALL: RD(in->a); for (int i = 0; i < in->nargs; i++) RD(in->args[i].reg); break;
        case IR_BRSIG: RD(in->d); break;
        default: break;
    }
#undef RD
}
static void count_read(void *ud, int r) { ((int *)ud)[r]++; }

static bool is_pure_def(IrOp op) {
    switch (op) { case IR_CINT: case IR_CFLT: case IR_CSTR: case IR_CBOOL: case IR_CNULL: case IR_MOV: case IR_TRUTHY: return true; default: return false; }
}

/* ------------------------------------------------------------------ passes */
static bool ends_block(IrOp op) { return op == IR_JMP || op == IR_BR || op == IR_RETURN || op == IR_RETV; }

static bool drop_unreachable(IrFunc *F) {
    bool changed = false, dead = false;
    int out = 0;
    for (int i = 0; i < F->ncode; i++) {
        IrInst *in = &F->code[i];
        if (in->op == IR_LABEL) dead = false;
        if (dead) { changed = true; continue; }
        F->code[out++] = *in;
        if (ends_block(in->op)) dead = true;
    }
    F->ncode = out;
    return changed;
}

static bool drop_jump_to_next(IrFunc *F) {
    bool changed = false;
    int out = 0;
    for (int i = 0; i < F->ncode; i++) {
        IrInst *in = &F->code[i];
        if (in->op == IR_JMP) {
            bool next = false;
            for (int k = i + 1; k < F->ncode && F->code[k].op == IR_LABEL; k++)
                if (F->code[k].i == in->i) { next = true; break; }
            if (next) { changed = true; continue; }
        }
        F->code[out++] = *in;
    }
    F->ncode = out;
    return changed;
}

static void mark_label(char *used, int l) { if (l >= 0) used[l] = 1; }
static bool drop_unused_labels(IrFunc *F) {
    char *used = vy_calloc((size_t)(F->nlabels ? F->nlabels : 1), 1);
    for (int i = 0; i < F->ncode; i++) {
        const IrInst *in = &F->code[i];
        switch (in->op) {
            case IR_JMP: case IR_RNGSTEP: case IR_ITERNEXT: mark_label(used, (int)in->i); break;
            case IR_BR: mark_label(used, (int)in->i); mark_label(used, in->b); break;
            case IR_BRSIG: mark_label(used, in->a); mark_label(used, in->b); mark_label(used, in->c); break;
            default: break;
        }
    }
    bool changed = false;
    int out = 0;
    for (int i = 0; i < F->ncode; i++) {
        if (F->code[i].op == IR_LABEL && !used[F->code[i].i]) { changed = true; continue; }
        F->code[out++] = F->code[i];
    }
    F->ncode = out;
    free(used);
    return changed;
}

static bool drop_dead_defs(IrFunc *F) {
    int *reads = vy_calloc((size_t)(F->nregs ? F->nregs : 1), sizeof(int));
    for (int i = 0; i < F->ncode; i++) each_read(&F->code[i], count_read, reads);
    bool changed = false;
    int out = 0;
    for (int i = 0; i < F->ncode; i++) {
        const IrInst *in = &F->code[i];
        if (is_pure_def(in->op) && in->d >= 0 && reads[in->d] == 0) { changed = true; continue; }
        F->code[out++] = F->code[i];
    }
    F->ncode = out;
    free(reads);
    return changed;
}

static bool drop_repeated_safepoints(IrFunc *F) {
    bool changed = false;
    int out = 0;
    for (int i = 0; i < F->ncode; i++) {
        if (F->code[i].op == IR_SAFEPOINT && out > 0 && F->code[out - 1].op == IR_SAFEPOINT) { changed = true; continue; }
        F->code[out++] = F->code[i];
    }
    F->ncode = out;
    return changed;
}

void ir_optimize(IrProgram *P) {
    if (!ir_opt_enabled) return;
    for (int k = 0; k < P->nfns; k++) {
        IrFunc *F = P->fns[k];
        for (int round = 0; round < 8; round++) {
            bool c = false;
            c |= drop_unreachable(F);
            c |= drop_jump_to_next(F);
            c |= drop_unused_labels(F);
            c |= drop_dead_defs(F);
            c |= drop_repeated_safepoints(F);
            if (!c) break;
        }
    }
}

/* every lowering ends here: clean up, then check the result is well formed */
void ir_finish(IrProgram *P) {
    if (getenv("CAELIX_NO_OPT")) ir_opt_enabled = 0;
    ir_optimize(P);
    char err[512];
    if (ir_verify(P, err, sizeof err)) {
        fprintf(stderr, "caelix: internal error: the generated IR is malformed\n  %s\n", err);
        exit(70);
    }
}
