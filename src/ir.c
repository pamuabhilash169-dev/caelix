/* ir.c: builders, the textual dump (`caelix build --emit-ir`) and the verifier for the IR described in ir.h. */
#include "ir.h"
#include <stdarg.h>

IrProgram *ir_program_new(const char *file, const char *src) {
    IrProgram *p = vy_calloc(1, sizeof *p);
    p->file = file; p->src = src;
    p->main_fn = -1;
    return p;
}

IrFunc *ir_func_new(IrProgram *p, IrFnKind kind, const char *name) {
    if (p->nfns == p->fncap) { p->fncap = p->fncap ? p->fncap * 2 : 16; p->fns = vy_realloc(p->fns, (size_t)p->fncap * sizeof *p->fns); }
    IrFunc *f = vy_calloc(1, sizeof *f);
    f->id = p->nfns;
    f->prog = p;
    f->kind = kind;
    f->name = name ? vy_strdup(name) : NULL;
    p->fns[p->nfns++] = f;
    return f;
}

IrFrame *ir_frame_new(IrProgram *p, int n, const char **names, int nparams, int *pslots, int self_slot, int cls_slot) {
    if (p->nframes == p->framecap) { p->framecap = p->framecap ? p->framecap * 2 : 16; p->frames = vy_realloc(p->frames, (size_t)p->framecap * sizeof *p->frames); }
    IrFrame *fr = vy_calloc(1, sizeof *fr);
    fr->id = p->nframes;
    fr->n = n;
    fr->names = vy_calloc((size_t)(n ? n : 1), sizeof(char *));
    fr->hashes = vy_calloc((size_t)(n ? n : 1), sizeof(unsigned));
    for (int i = 0; i < n; i++) { fr->names[i] = vy_strdup(names[i]); fr->hashes[i] = vy_name_hash(names[i]); }
    fr->nparams = nparams;
    fr->pslots = vy_calloc((size_t)(nparams ? nparams : 1), sizeof(int));
    for (int i = 0; i < nparams; i++) fr->pslots[i] = pslots[i];
    fr->self_slot = self_slot; fr->cls_slot = cls_slot;
    fr->rtf.n = n; fr->rtf.names = (const char *const *)fr->names; fr->rtf.hashes = fr->hashes; fr->rtf.nparams = nparams;
    fr->rtf.pslots = fr->pslots; fr->rtf.self_slot = self_slot; fr->rtf.cls_slot = cls_slot;
    p->frames[p->nframes++] = fr;
    return fr;
}

int ir_decl_new(IrProgram *p, IrDecl d) {
    if (p->ndecls == p->declcap) { p->declcap = p->declcap ? p->declcap * 2 : 32; p->decls = vy_realloc(p->decls, (size_t)p->declcap * sizeof *p->decls); }
    p->decls[p->ndecls] = d;
    return p->ndecls++;
}

IrInst *ir_emit(IrFunc *f, IrOp op, int line) {
    if (f->ncode == f->cap) { f->cap = f->cap ? f->cap * 2 : 64; f->code = vy_realloc(f->code, (size_t)f->cap * sizeof *f->code); }
    IrInst *in = &f->code[f->ncode++];
    memset(in, 0, sizeof *in);
    in->op = op; in->line = line;
    in->d = in->a = in->b = in->c = -1;
    in->ev = -1;
    return in;
}
int ir_reg(IrFunc *f) { return f->nregs++; }
int ir_label(IrFunc *f) { return f->nlabels++; }

static const char *const op_names[] = {
    "nop", "cint", "cflt", "cstr", "cbool", "cnull", "mov",
    "load", "loaddyn", "store", "set", "unset", "typed",
    "bin", "un", "truthy", "strop",
    "list", "listadd", "map", "mapset", "index", "setindex", "member", "setmember", "super",
    "bufbegin", "buflit", "bufval", "bufend", "ask", "errmsg", "echo",
    "call", "dspbegin", "dsppart", "dspend",
    "deffunc", "defclass", "use",
    "label", "jmp", "br", "setret", "return", "try", "brsig",
    "rngchk", "rngtest", "rngstep", "iterchk", "iternext", "repchk",
    "envpush", "envpop", "rootmark", "rootpush", "rootrestore", "safepoint", "retv",
};
const char *ir_op_name(IrOp op) { return (unsigned)op < sizeof op_names / sizeof *op_names ? op_names[op] : "?"; }

static const char *tok_name(int t) {
    switch (t) {
        case T_PLUS: return "+"; case T_MINUS: return "-"; case T_STAR: return "*"; case T_SLASH: return "/";
        case T_PERCENT: return "%"; case T_DOLLAR: return "$"; case T_POW: return "**"; case T_EQ: return "=="; case T_NE: return "!=";
        case T_GT: return ">"; case T_LT: return "<"; case T_GE: return ">="; case T_LE: return "<=";
        case T_AMP: return "&"; case T_PIPE: return "|"; case T_CARET: return "^"; case T_SHL: return "<<"; case T_SHR: return ">>";
        case T_IN: return "in"; case T_NOT: return "not"; case T_TILDE: return "~"; case T_ASSIGN: return "=";
        default: return "?";
    }
}

static void put_str(FILE *o, const char *s) {
    fputc('"', o);
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { fputc('\\', o); fputc(c, o); }
        else if (c == '\n') fputs("\\n", o);
        else if (c == '\t') fputs("\\t", o);
        else if (c < 32 || c >= 127) fprintf(o, "\\x%02x", c);
        else fputc(c, o);
    }
    fputc('"', o);
}
static void put_ref(FILE *o, IrRef r) { fprintf(o, "^%d.%d%s", r.depth, r.slot, r.ro ? "!" : ""); }

static void dump_inst(const IrInst *in, FILE *o) {
    if (in->op == IR_LABEL) { fprintf(o, "  L%lld:\n", in->i); return; }
    fprintf(o, "    %-10s", ir_op_name(in->op));
    switch (in->op) {
        case IR_CINT: fprintf(o, " r%d, %lld", in->d, in->i); break;
        case IR_CFLT: {                                      /* shown the way Caelix displays a float (so a Caelix-written lowering can match it) */
            char *fs = value_to_string(v_float(in->f), false);
            fprintf(o, " r%d, %s", in->d, fs);
            free(fs);
            break;
        }
        case IR_CSTR: fprintf(o, " r%d, ", in->d); put_str(o, in->s); break;
        case IR_CBOOL: fprintf(o, " r%d, %s", in->d, in->i ? "true" : "false"); break;
        case IR_CNULL: fprintf(o, " r%d", in->d); break;
        case IR_MOV: fprintf(o, " r%d, r%d", in->d, in->a); break;
        case IR_LOAD:
            fprintf(o, " r%d, ", in->d); put_str(o, in->s); fputs(" [", o);
            for (int k = 0; k < in->ncands; k++) { if (k) fputc(' ', o); put_ref(o, in->cands[k]); }
            fprintf(o, "]%s%s", (in->flags & IRF_DYN) ? " +dyn" : "", (in->flags & IRF_CUR) ? " +cur" : "");
            break;
        case IR_LOADDYN: fprintf(o, " r%d, ", in->d); put_str(o, in->s); break;
        case IR_STORE:
            fprintf(o, " "); put_str(o, in->s); fprintf(o, ", r%d [", in->a);
            for (int k = 0; k < in->ncands; k++) { if (k) fputc(' ', o); put_ref(o, in->cands[k]); }
            fputc(']', o);
            break;
        case IR_SET: fprintf(o, " "); put_ref(o, in->ref); fprintf(o, ", r%d%s", in->a, (in->flags & IRF_LET) ? " +let" : ""); break;
        case IR_TYPED: fprintf(o, " r%d, r%d as %s for ", in->d, in->a, in->s); put_str(o, in->s2); break;
        case IR_BIN: fprintf(o, " r%d, r%d %s r%d", in->d, in->a, tok_name(in->tok), in->b); break;
        case IR_UN: fprintf(o, " r%d, %s r%d", in->d, tok_name(in->tok), in->a); break;
        case IR_TRUTHY: fprintf(o, " r%d, r%d", in->d, in->a); break;
        case IR_STROP: fprintf(o, " r%d, ", in->d); put_str(o, in->s); fprintf(o, " r%d", in->a); break;
        case IR_LIST: case IR_MAP: fprintf(o, " r%d", in->d); break;
        case IR_LISTADD: fprintf(o, " r%d, r%d", in->d, in->a); break;
        case IR_MAPSET: fprintf(o, " r%d, ", in->d); put_str(o, in->s); fprintf(o, ", r%d", in->a); break;
        case IR_INDEX: fprintf(o, " r%d, r%d[r%d]", in->d, in->a, in->b); break;
        case IR_SETINDEX: fprintf(o, " r%d[r%d], r%d", in->a, in->b, in->c); break;
        case IR_MEMBER: fprintf(o, " r%d, r%d.%s", in->d, in->a, in->s); break;
        case IR_SETMEMBER: fprintf(o, " r%d.%s, r%d", in->a, in->s, in->b); break;
        case IR_SUPER: fprintf(o, " r%d, super.%s", in->d, in->s); break;
        case IR_BUFBEGIN: fprintf(o, " #%lld", in->i); break;
        case IR_BUFLIT: fprintf(o, " #%lld, ", in->i); put_str(o, in->s); break;
        case IR_BUFVAL: fprintf(o, " #%lld, r%d", in->i, in->a); break;
        case IR_BUFEND: fprintf(o, " r%d, #%lld", in->d, in->i); break;
        case IR_ASK: fprintf(o, " r%d, ", in->d); if (in->a >= 0) fprintf(o, "prompt r%d", in->a); else fputs("noprompt", o); if (in->s) fprintf(o, " as %s", in->s); break;
        case IR_ERRMSG: fprintf(o, " r%d", in->d); break;
        case IR_ECHO: fprintf(o, " r%d", in->a); break;
        case IR_CALL:
            fprintf(o, " r%d, r%d(", in->d, in->a);
            for (int k = 0; k < in->nargs; k++) fprintf(o, "%sr%d", k ? ", " : "", in->args[k].reg);
            fputc(')', o);
            break;
        case IR_DSPBEGIN: fprintf(o, " #%lld, %d parts", in->i, in->c); break;
        case IR_DSPPART: fprintf(o, " #%lld[%d], r%d", in->i, in->b, in->a); break;
        case IR_DSPEND: fprintf(o, " #%lld", in->i); if (in->a >= 0) fprintf(o, ", sep r%d", in->a); break;
        case IR_DEFFUNC: fprintf(o, " "); put_ref(o, in->ref); fprintf(o, ", decl %lld", in->i); break;
        case IR_DEFCLASS: fprintf(o, " "); put_ref(o, in->ref); fprintf(o, ", decl %lld", in->i); if (in->s) fprintf(o, " extends %s", in->s); break;
        case IR_USE: fprintf(o, " "); put_ref(o, in->ref); fprintf(o, ", "); put_str(o, in->s); break;
        case IR_JMP: fprintf(o, " L%lld", in->i); break;
        case IR_BR: fprintf(o, " r%d, L%lld, L%d", in->a, in->i, in->b); break;
        case IR_SETRET: if (in->a >= 0) fprintf(o, " r%d", in->a); else fputs(" null", o); break;
        case IR_RETURN: fprintf(o, " %s", in->i == SIG_GIVE ? "give" : in->i == SIG_STOP ? "stop" : in->i == SIG_SKIP ? "skip" : "none"); break;
        case IR_TRY: fprintf(o, " r%d, body f%d, catch f%d", in->d, in->a, in->b); if (in->c > 0) fprintf(o, ", finally f%d", in->c); break;
        case IR_BRSIG: fprintf(o, " r%d, give L%d, stop L%d, skip L%d", in->d, in->a, in->b, in->c); break;
        case IR_RNGCHK: fprintf(o, " r%d, r%d, %s", in->a, in->b, in->c >= 0 ? "step" : "nostep"); if (in->c >= 0) fprintf(o, " r%d", in->c); break;
        case IR_RNGTEST: fprintf(o, " r%d, i=r%d limit=r%d step=r%d", in->d, in->a, in->b, in->c); break;
        case IR_RNGSTEP: fprintf(o, " r%d += r%d, else L%lld", in->a, in->c, in->i); break;
        case IR_ITERCHK: fprintf(o, " r%d, len r%d", in->a, in->d); break;
        case IR_ITERNEXT: fprintf(o, " r%d, r%d at r%d len r%d, end L%lld", in->d, in->a, in->b, in->c, in->i); break;
        case IR_REPCHK: fprintf(o, " r%d", in->a); break;
        case IR_ENVPUSH: fprintf(o, " e%lld = frame %d (%d slots)", in->i, in->frame->id, in->frame->n); break;
        case IR_ENVPOP: fprintf(o, " e%lld", in->i); break;
        case IR_ROOTMARK: case IR_ROOTRESTORE: fprintf(o, " m%lld", in->i); break;
        case IR_ROOTPUSH: fprintf(o, " r%d", in->a); break;
        case IR_RETV: fprintf(o, " r%d", in->a); break;
        default: break;
    }
    if (in->ev >= 0) fprintf(o, "   ; env e%d", in->ev);
    fprintf(o, "   ; line %d\n", in->line);
}

void ir_dump(const IrProgram *p, FILE *o) {
    fprintf(o, "; Caelix IR for %s (%d functions, %d frames)\n", p->file, p->nfns, p->nframes);
    for (int k = 0; k < p->nframes; k++) {
        const IrFrame *fr = p->frames[k];
        fprintf(o, "frame %d: %d slots", fr->id, fr->n);
        for (int i = 0; i < fr->n; i++) fprintf(o, "%s%d=%s", i ? ", " : "  [", i, fr->names[i]);
        fputs(fr->n ? "]" : "", o);
        if (fr->nparams) { fputs("  params:", o); for (int i = 0; i < fr->nparams; i++) fprintf(o, " %d", fr->pslots[i]); }
        if (fr->self_slot >= 0) fprintf(o, "  self=%d class=%d", fr->self_slot, fr->cls_slot);
        fputc('\n', o);
    }
    for (int k = 0; k < p->ndecls; k++) {
        const IrDecl *d = &p->decls[k];
        static const char *kn[] = {"func", "field", "class"};
        fprintf(o, "decl %d: %s %s", k, kn[d->kind], d->name ? d->name : "");
        if (d->kind != IRD_CLASS) fprintf(o, " -> f%d", d->fn);
        if (d->kind == IRD_CLASS) { fputs(" {", o); for (int i = 0; i < d->nitems; i++) fprintf(o, "%s%d", i ? ", " : "", d->items[i]); fputc('}', o); }
        fputc('\n', o);
    }
    static const char *kinds[] = {"main", "module", "func", "try-body", "catch", "field"};
    for (int k = 0; k < p->nfns; k++) {
        const IrFunc *f = p->fns[k];
        fprintf(o, "\nfunc f%d %s %s", f->id, kinds[f->kind], f->name ? f->name : "");
        if (f->frame) fprintf(o, " (frame %d)", f->frame->id);
        fprintf(o, "  regs=%d\n", f->nregs);
        for (int i = 0; i < f->ncode; i++) dump_inst(&f->code[i], o);
    }
}

/* ------------------------------------------------------------------------------------------ verifier */
/* which of the operands d, a, b, c of an opcode are registers (bits 1, 2, 4, 8) */
static int regmask(IrOp op) {
    switch (op) {
        case IR_CINT: case IR_CFLT: case IR_CSTR: case IR_CBOOL: case IR_CNULL: case IR_LOAD: case IR_LOADDYN: case IR_LIST: case IR_MAP:
        case IR_BUFEND: case IR_ERRMSG: case IR_SUPER: return 1;
        case IR_MOV: case IR_TYPED: case IR_UN: case IR_TRUTHY: case IR_STROP: case IR_MEMBER: return 1 | 2;
        case IR_BIN: case IR_INDEX: return 1 | 2 | 4;
        case IR_STORE: case IR_SET: case IR_BUFVAL: case IR_ROOTPUSH: case IR_ECHO: case IR_RETV: case IR_REPCHK: case IR_DSPPART: return 2;
        case IR_LISTADD: case IR_MAPSET: return 1 | 2;
        case IR_SETINDEX: return 2 | 4 | 8;
        case IR_SETMEMBER: return 2 | 4;
        case IR_ASK: return 1;
        case IR_CALL: return 1 | 2;
        case IR_TRY: case IR_BRSIG: return 1;
        case IR_RNGCHK: return 2 | 4;
        case IR_RNGTEST: return 1 | 2 | 4 | 8;
        case IR_RNGSTEP: return 2 | 8;
        case IR_ITERCHK: return 1 | 2;
        case IR_ITERNEXT: return 1 | 2 | 4 | 8;
        default: return 0;
    }
}

static int vfail(char *err, size_t n, const IrFunc *f, int at, const char *fmt, ...) {
    va_list ap;
    int len = snprintf(err, n, "ir verify: f%d at #%d (%s): ", f->id, at, ir_op_name(f->code[at].op));
    va_start(ap, fmt);
    if (len > 0 && (size_t)len < n) vsnprintf(err + len, n - (size_t)len, fmt, ap);
    va_end(ap);
    return 1;
}

int ir_verify(const IrProgram *p, char *err, size_t errn) {
    for (int k = 0; k < p->nfns; k++) {
        const IrFunc *f = p->fns[k];
        char *defined = vy_calloc((size_t)(f->nlabels ? f->nlabels : 1), 1);
        for (int i = 0; i < f->ncode; i++)
            if (f->code[i].op == IR_LABEL) {
                long long l = f->code[i].i;
                if (l < 0 || l >= f->nlabels) { free(defined); return vfail(err, errn, f, i, "label %lld out of range", l); }
                if (defined[l]) { free(defined); return vfail(err, errn, f, i, "label L%lld defined twice", l); }
                defined[l] = 1;
            }
        int depth = 0;
        for (int i = 0; i < f->ncode; i++) {
            const IrInst *in = &f->code[i];
#define REG(x) do { if ((x) >= f->nregs) { free(defined); return vfail(err, errn, f, i, "register r%d out of range (%d)", (x), f->nregs); } } while (0)
#define LAB(x) do { if ((x) < 0 || (x) >= f->nlabels || !defined[(x)]) { free(defined); return vfail(err, errn, f, i, "jump to undefined label L%d", (int)(x)); } } while (0)
            { int m = regmask(in->op); if (m & 1) REG(in->d); if (m & 2) REG(in->a); if (m & 4) REG(in->b); if (m & 8) REG(in->c); }
            for (int q = 0; q < in->nargs; q++) if (in->args[q].reg >= 0) REG(in->args[q].reg);
            switch (in->op) {
                case IR_JMP: LAB(in->i); break;
                case IR_BR: LAB(in->i); LAB(in->b); break;
                case IR_RNGSTEP: case IR_ITERNEXT: LAB(in->i); break;
                case IR_BRSIG: LAB(in->a); LAB(in->b); LAB(in->c); break;
                case IR_TRY:
                    if (in->a < 0 || in->a >= p->nfns || in->b < 0 || in->b >= p->nfns || in->c < 0 || in->c >= p->nfns) { free(defined); return vfail(err, errn, f, i, "bad function id"); }
                    break;
                case IR_ENVPUSH: if (!in->frame) { free(defined); return vfail(err, errn, f, i, "no frame"); } depth++; break;
                case IR_ENVPOP: depth--; break;
                case IR_LOAD: case IR_STORE:
                    if (in->ncands == 0 && in->op == IR_LOAD && !(in->flags & IRF_DYN)) { free(defined); return vfail(err, errn, f, i, "no candidates"); }
                    break;
                case IR_DEFFUNC: case IR_DEFCLASS:
                    if (in->i < 0 || in->i >= p->ndecls) { free(defined); return vfail(err, errn, f, i, "bad declaration id"); }
                    break;
                default: break;
            }
            if (in->ev >= f->nenvs) { free(defined); return vfail(err, errn, f, i, "environment e%d out of range", in->ev); }
#undef REG
#undef LAB
        }
        free(defined);
    }
    return 0;
}
