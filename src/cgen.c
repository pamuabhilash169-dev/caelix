/*
 * cgen.c: the C backend. It turns an IrProgram (ir.h) into one C file that is compiled and linked with libcaelix.a.
 * It never looks at the AST: everything it needs (frames, slots, labels, roots, environments) is in the IR.
 */
#include "ir.h"
#include <math.h>

static void cstr(FILE *o, const char *s) {
    fputc('"', o);
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { fputc('\\', o); fputc(c, o); }
        else if (c == '\n') fputs("\\n", o);
        else if (c == '\r') fputs("\\r", o);
        else if (c == '\t') fputs("\\t", o);
        else if (c < 32 || c >= 127) fprintf(o, "\\%03o", c);
        else if (c == '?') fputs("\\?", o);        /* no trigraphs */
        else fputc(c, o);
    }
    fputc('"', o);
}

static const char *tokc(int op) {
    switch (op) {
        case T_PLUS: return "T_PLUS"; case T_MINUS: return "T_MINUS"; case T_STAR: return "T_STAR";
        case T_SLASH: return "T_SLASH"; case T_PERCENT: return "T_PERCENT"; case T_DOLLAR: return "T_DOLLAR";
        case T_POW: return "T_POW"; case T_EQ: return "T_EQ"; case T_NE: return "T_NE";
        case T_GT: return "T_GT"; case T_LT: return "T_LT"; case T_GE: return "T_GE"; case T_LE: return "T_LE";
        case T_AMP: return "T_AMP"; case T_PIPE: return "T_PIPE"; case T_CARET: return "T_CARET";
        case T_SHL: return "T_SHL"; case T_SHR: return "T_SHR";
        case T_IN: return "T_IN"; case T_NOT: return "T_NOT";
        default: return NULL;
    }
}
static const char *fast_binop(int op) {
    switch (op) {
        case T_PLUS: return "vyc_add"; case T_MINUS: return "vyc_sub"; case T_STAR: return "vyc_mul";
        case T_LT: return "vyc_lt"; case T_GT: return "vyc_gt"; case T_LE: return "vyc_le"; case T_GE: return "vyc_ge";
        case T_EQ: return "vyc_eq"; case T_NE: return "vyc_ne"; case T_PERCENT: return "vyc_mod";
        default: return NULL;
    }
}

/* C expression for the environment `depth` frames above the innermost one at an instruction */
static const char *envx(int ev, int depth, char *buf, size_t n) {
    int len = ev < 0 ? snprintf(buf, n, "env") : snprintf(buf, n, "e%d", ev);
    for (int i = 0; i < depth && (size_t)len + 10 < n; i++) len += snprintf(buf + len, n - (size_t)len, "->parent");
    return buf;
}
#define ENVX(ev, depth) envx((ev), (depth), (char[256]){0}, 256)

static void gen_inst(FILE *o, const IrProgram *P, const IrFunc *F, const IrInst *in) {
    char b1[256], b2[256];
    int ev = in->ev, line = in->line;
    switch (in->op) {
        case IR_NOP: break;
        case IR_CINT: fprintf(o, "  r%d = vyc_mkint(%lldLL);\n", in->d, in->i); break;
        case IR_CFLT:
            if (isinf(in->f)) fprintf(o, "  r%d = v_float(%s__builtin_inf());\n", in->d, in->f < 0 ? "-" : "");
            else if (isnan(in->f)) fprintf(o, "  r%d = v_float(__builtin_nan(\"\"));\n", in->d);
            else fprintf(o, "  r%d = v_float(%a);\n", in->d, in->f);
            break;
        case IR_CSTR: fprintf(o, "  r%d = v_str(vy_strdup(", in->d); cstr(o, in->s); fputs("));\n", o); break;
        case IR_CBOOL: fprintf(o, "  r%d = vyc_mkbool(%s);\n", in->d, in->i ? "true" : "false"); break;
        case IR_CNULL: fprintf(o, "  r%d = v_null();\n", in->d); break;
        case IR_MOV: fprintf(o, "  r%d = r%d;\n", in->d, in->a); break;
        case IR_LOAD: {
            /* nested checks: the first assigned candidate wins; the last one is read unconditionally unless a lookup by name follows */
            bool dyn = (in->flags & IRF_DYN) != 0;
            if (in->ncands == 1 && !dyn) {
                fprintf(o, "  r%d = %s->vals[%d];\n", in->d, ENVX(ev, in->cands[0].depth), in->cands[0].slot);
                break;
            }
            fputs("  {\n", o);
            for (int k = 0; k < in->ncands; k++) {
                bool last = k == in->ncands - 1;
                if (last && !dyn) { fprintf(o, "    r%d = %s->vals[%d];\n", in->d, ENVX(ev, in->cands[k].depth), in->cands[k].slot); break; }
                fprintf(o, "    r%d = %s->vals[%d];\n    if (r%d.t == V_UNSET) {\n", in->d, ENVX(ev, in->cands[k].depth), in->cands[k].slot, in->d);
            }
            if (dyn) {
                fprintf(o, "    r%d = vyc_load_dyn(%s, ", in->d, ENVX(ev, 0)); cstr(o, in->s);
                fprintf(o, ", %uu, %d, %d);\n", vy_name_hash(in->s), line, (in->flags & IRF_CUR) ? 1 : 0);
            }
            for (int k = 0; k < in->ncands - (dyn ? 0 : 1); k++) fputs("    }\n", o);
            fputs("  }\n", o);
            break;
        }
        case IR_LOADDYN:
            fprintf(o, "  r%d = vyc_ident_h(%s, ", in->d, ENVX(ev, 0)); cstr(o, in->s);
            fprintf(o, ", %uu, %d);\n", vy_name_hash(in->s), line);
            break;
        case IR_STORE:
            if (in->ncands == 0) {
                fprintf(o, "  rt_error(%d, \"cannot assign to the built-in name '%%s' with an operator assignment\", ", line); cstr(o, in->s); fputs(");\n", o);
            } else if (in->ncands == 1) {
                if (in->cands[0].ro) {
                    fprintf(o, "  if (%s->ro && %s->ro[%d]) vyc_immutable(%d, ", ENVX(ev, in->cands[0].depth), envx(ev, in->cands[0].depth, b2, sizeof b2), in->cands[0].slot, line);
                    cstr(o, in->s); fputs(");\n", o);
                }
                fprintf(o, "  %s->vals[%d] = r%d;\n", ENVX(ev, in->cands[0].depth), in->cands[0].slot, in->a);
            } else {
                /* the Caelix assignment rule: the first candidate that holds a variable receives the value;
                 * when none does, the variable is created in the first candidate (the innermost scope) */
                fputs("  ", o);
                for (int k = 0; k < in->ncands; k++) {
                    const char *x = envx(ev, in->cands[k].depth, b1, sizeof b1);
                    fprintf(o, "if (%s->vals[%d].t != V_UNSET) { ", x, in->cands[k].slot);
                    if (in->cands[k].ro) { fprintf(o, "if (%s->ro && %s->ro[%d]) vyc_immutable(%d, ", x, x, in->cands[k].slot, line); cstr(o, in->s); fputs("); ", o); }
                    fprintf(o, "%s->vals[%d] = r%d; } else ", x, in->cands[k].slot, in->a);
                }
                fprintf(o, "%s->vals[%d] = r%d;\n", envx(ev, in->cands[0].depth, b2, sizeof b2), in->cands[0].slot, in->a);
            }
            break;
        case IR_SET:
            fprintf(o, "  %s->vals[%d] = r%d;\n", ENVX(ev, in->ref.depth), in->ref.slot, in->a);
            if (in->flags & IRF_LET) fprintf(o, "  vyc_set_ro(%s, %d);\n", envx(ev, in->ref.depth, b2, sizeof b2), in->ref.slot);
            break;
        case IR_UNSET: fprintf(o, "  %s->vals[%d].t = V_UNSET;\n", ENVX(ev, in->ref.depth), in->ref.slot); break;
        case IR_TYPED:
            fprintf(o, "  r%d = vyc_apply_type(", in->d); cstr(o, in->s); fprintf(o, ", r%d, ", in->a); cstr(o, in->s2); fprintf(o, ", %d);\n", line);
            break;
        case IR_BIN: {
            const char *fast = fast_binop(in->tok);
            if (fast) fprintf(o, "  r%d = %s(r%d, r%d, %d);\n", in->d, fast, in->a, in->b, line);
            else {
                const char *t = tokc(in->tok);
                if (t) fprintf(o, "  r%d = rt_binary(%s, r%d, r%d, %d);\n", in->d, t, in->a, in->b, line);
                else fprintf(o, "  r%d = rt_binary(%d, r%d, r%d, %d);\n", in->d, in->tok, in->a, in->b, line);
            }
            break;
        }
        case IR_UN:
            if (in->tok == T_NOT) fprintf(o, "  r%d = vyc_mkbool(!vyc_truthy(r%d));\n", in->d, in->a);
            else if (in->tok == T_TILDE) fprintf(o, "  r%d = rt_bitnot(r%d, %d);\n", in->d, in->a, line);
            else fprintf(o, "  r%d = rt_negate(r%d, %d);\n", in->d, in->a, line);
            break;
        case IR_TRUTHY: fprintf(o, "  r%d = vyc_mkbool(vyc_truthy(r%d));\n", in->d, in->a); break;
        case IR_STROP: fprintf(o, "  r%d = rt_string_op(", in->d); cstr(o, in->s); fprintf(o, ", r%d, %d);\n", in->a, line); break;
        case IR_LIST: fprintf(o, "  r%d = v_list(list_new()); root_push(r%d);\n", in->d, in->d); break;
        case IR_LISTADD: fprintf(o, "  list_push(r%d.as.list, r%d);\n", in->d, in->a); break;
        case IR_MAP: fprintf(o, "  r%d = v_map(map_new()); root_push(r%d);\n", in->d, in->d); break;
        case IR_MAPSET: fprintf(o, "  map_set(r%d.as.map, ", in->d); cstr(o, in->s); fprintf(o, ", r%d);\n", in->a); break;
        case IR_INDEX: fprintf(o, "  r%d = rt_index_get(r%d, r%d, %d);\n", in->d, in->a, in->b, line); break;
        case IR_SETINDEX: fprintf(o, "  rt_index_set(r%d, r%d, r%d, %d);\n", in->a, in->b, in->c, line); break;
        case IR_MEMBER: fprintf(o, "  r%d = vyc_member(r%d, ", in->d, in->a); cstr(o, in->s); fprintf(o, ", %d);\n", line); break;
        case IR_SETMEMBER: fprintf(o, "  vyc_set_member(r%d, ", in->a); cstr(o, in->s); fprintf(o, ", r%d, %d);\n", in->b, line); break;
        case IR_SUPER: fprintf(o, "  r%d = vyc_super_member(%s, ", in->d, ENVX(ev, 0)); cstr(o, in->s); fprintf(o, ", %d);\n", line); break;
        case IR_BUFBEGIN: fprintf(o, "  vyc_buf_init(&b%lld);\n", in->i); break;
        case IR_BUFLIT: fprintf(o, "  vyc_buf_lit(&b%lld, ", in->i); cstr(o, in->s); fputs(");\n", o); break;
        case IR_BUFVAL: fprintf(o, "  vyc_buf_val(&b%lld, r%d);\n", in->i, in->a); break;
        case IR_BUFEND: fprintf(o, "  r%d = vyc_buf_done(&b%lld);\n", in->d, in->i); break;
        case IR_ASK:
            fprintf(o, "  r%d = vyc_ask(", in->d);
            if (in->a >= 0) fprintf(o, "&r%d, ", in->a); else fputs("NULL, ", o);
            if (in->s) cstr(o, in->s); else fputs("NULL", o);
            fprintf(o, ", %d);\n", line);
            break;
        case IR_ERRMSG: fprintf(o, "  r%d = v_str(vy_strdup(vy_err_msg));\n", in->d); break;
        case IR_ECHO: fprintf(o, "  if (vy_echo_hook) vy_echo_hook(r%d);\n", in->a); break;
        case IR_CALL:
            fprintf(o, "  { Value av[%d]", in->nargs ? in->nargs : 1);
            if (in->nargs) { fputs(" = {", o); for (int k = 0; k < in->nargs; k++) fprintf(o, "%sr%d", k ? ", " : "", in->args[k].reg); fputc('}', o); }
            fprintf(o, "; r%d = vyc_call(r%d, %d, av, %d); }\n", in->d, in->a, in->nargs, line);
            break;
        case IR_DSPBEGIN: break;
        case IR_DSPPART: fprintf(o, "  dp%lld[%d] = value_to_string(r%d, false);\n", in->i, in->b, in->a); break;
        case IR_DSPEND:
            fprintf(o, "  vyc_display(dp%lld, %d, ", in->i, in->c);
            if (in->a >= 0) fprintf(o, "&r%d", in->a); else fputs("NULL", o);
            fprintf(o, ", %d);\n", line);
            break;
        case IR_DEFFUNC: fprintf(o, "  vyc_define_func(%s, %s, %d, vd[%lld]);\n", ENVX(ev, 0), envx(ev, in->ref.depth, b2, sizeof b2), in->ref.slot, in->i); break;
        case IR_DEFCLASS:
            fprintf(o, "  vyc_define_class(%s, %s, %d, vd[%lld], ", ENVX(ev, 0), envx(ev, in->ref.depth, b2, sizeof b2), in->ref.slot, in->i);
            if (in->s) cstr(o, in->s); else fputs("NULL", o);
            fprintf(o, ", %d);\n", line);
            break;
        case IR_USE:
            fprintf(o, "  %s->vals[%d] = vyc_load_module(", ENVX(ev, in->ref.depth), in->ref.slot); cstr(o, in->s); fprintf(o, ", %d);\n", line);
            break;
        case IR_LABEL: fprintf(o, " L%lld:;\n", in->i); break;
        case IR_JMP: fprintf(o, "  goto L%lld;\n", in->i); break;
        case IR_BR: fprintf(o, "  if (vyc_truthy(r%d)) goto L%lld; else goto L%d;\n", in->a, in->i, in->b); break;
        case IR_SETRET:
            if (in->a >= 0) fprintf(o, "  vyc_set_ret(r%d);\n", in->a); else fputs("  vyc_set_ret(v_null());\n", o);
            break;
        case IR_RETURN: fprintf(o, "  return %s;\n", in->i == SIG_GIVE ? "SIG_GIVE" : in->i == SIG_STOP ? "SIG_STOP" : in->i == SIG_SKIP ? "SIG_SKIP" : "SIG_NONE"); break;
        case IR_TRY:
            if (in->c > 0) {
                char handler[32] = "NULL";
                if (in->b) snprintf(handler, sizeof handler, "vyf_%d", in->b);
                fprintf(o, "  r%d = vyc_mkint((long long)vyc_try_finally(vyf_%d, %s, vyf_%d, %s));\n", in->d, in->a, handler, in->c, ENVX(ev, 0));
                break;
            }
            fprintf(o, "  { ErrCtx ctx; Sig s_; vyc_ctx_init(&ctx); vy_err_top = &ctx;\n"
                       "    if (setjmp(ctx.jb) == 0) { s_ = vyf_%d(%s); vy_err_top = ctx.prev; }\n"
                       "    else { vyc_ctx_unwind(&ctx); s_ = vyf_%d(%s); }\n"
                       "    r%d = vyc_mkint((long long)s_); }\n", in->a, ENVX(ev, 0), in->b, ENVX(ev, 0), in->d);
            break;
        case IR_BRSIG:
            fprintf(o, "  switch ((int)r%d.as.i) { case SIG_GIVE: goto L%d; case SIG_STOP: goto L%d; case SIG_SKIP: goto L%d; default: break; }\n", in->d, in->a, in->b, in->c);
            break;
        case IR_RNGCHK: fprintf(o, "  vyc_rngchk(r%d, r%d, r%d, %lld, %d);\n", in->a, in->b, in->c, in->i, line); break;
        case IR_RNGTEST: fprintf(o, "  r%d = vyc_rngtest(r%d, r%d, r%d);\n", in->d, in->a, in->b, in->c); break;
        case IR_RNGSTEP: fprintf(o, "  if (!vyc_rngstep(&r%d, r%d)) goto L%lld;\n", in->a, in->c, in->i); break;
        case IR_ITERCHK: fprintf(o, "  r%d = vyc_iterchk(r%d, %d);\n", in->d, in->a, line); break;
        case IR_ITERNEXT: fprintf(o, "  if (!vyc_iternext(&r%d, r%d, &r%d, r%d)) goto L%lld;\n", in->d, in->a, in->b, in->c, in->i); break;
        case IR_REPCHK: fprintf(o, "  vyc_repchk(r%d, %d);\n", in->a, line); break;
        case IR_ENVPUSH: fprintf(o, "  e%lld = vyc_frame_new(%s, &fr_%d);\n", in->i, ENVX(ev, 0), in->frame->id); break;
        case IR_ENVPOP: fprintf(o, "  env_release(e%lld);\n", in->i); break;
        case IR_ROOTMARK: fprintf(o, "  m%lld = root_top();\n", in->i); break;
        case IR_ROOTPUSH: fprintf(o, "  root_push(r%d);\n", in->a); break;
        case IR_ROOTRESTORE: fprintf(o, "  root_restore(m%lld);\n", in->i); break;
        case IR_SAFEPOINT: fprintf(o, "  vyc_safepoint();   /* line %d */\n", line); break;
        case IR_RETV: fprintf(o, "  return r%d;\n", in->a); break;
    }
    (void)P; (void)F;
}

static void gen_func(FILE *o, const IrProgram *P, const IrFunc *F) {
    bool field = F->kind == IRF_FIELD;
    fprintf(o, "static %s vyf_%d(Env *env) {\n", field ? "Value" : "Sig", F->id);
    if (F->nregs) { fputs("  Value ", o); for (int i = 0; i < F->nregs; i++) fprintf(o, "%sr%d", i ? ", " : "", i); fputs(";\n", o); }
    if (F->nenvs) { fputs("  Env ", o); for (int i = 0; i < F->nenvs; i++) fprintf(o, "%s*e%d", i ? ", " : "", i); fputs(";\n", o); }
    if (F->nmarks) { fputs("  int ", o); for (int i = 0; i < F->nmarks; i++) fprintf(o, "%sm%d", i ? ", " : "", i); fputs(";\n", o); }
    for (int i = 0; i < F->nbufs; i++) fprintf(o, "  VycBuf b%d;\n", i);
    for (int i = 0; i < F->ncode; i++)
        if (F->code[i].op == IR_DSPBEGIN) fprintf(o, "  char *dp%lld[%d];\n", F->code[i].i, F->code[i].c ? F->code[i].c : 1);
    fputs("  (void)env;\n", o);
    for (int i = 0; i < F->ncode; i++) gen_inst(o, P, F, &F->code[i]);
    if (field) fputs("  return v_null();\n", o);
    else fputs("  return SIG_NONE;\n", o);
    fputs("}\n\n", o);
}

void cgen_c(const IrProgram *P, FILE *o) {
    fprintf(o, "/* Generated by `caelix build` (Caelix %s). Do not edit. */\n#include \"caelix.h\"\n\n", CAELIX_VERSION);
    fputs("static const char vy_source[] =\n", o);
    {   /* the program text, kept for error messages */
        const char *s = P->src;
        while (*s) {
            const char *e = strchr(s, '\n');
            size_t len = e ? (size_t)(e - s) + 1 : strlen(s);
            char *line = vy_strndup(s, len);
            cstr(o, line); fputc('\n', o);
            free(line);
            s += len;
        }
    }
    fputs(";\n\n", o);
    for (int m = 0; m < P->nmods; m++) {
        fprintf(o, "static const char vms_%d[] =\n", m);
        const char *s = P->mods[m].src;
        while (*s) {
            const char *e = strchr(s, '\n');
            size_t len = e ? (size_t)(e - s) + 1 : strlen(s);
            char *line = vy_strndup(s, len);
            cstr(o, line); fputc('\n', o);
            free(line);
            s += len;
        }
        fputs(";\n", o);
    }
    for (int k = 0; k < P->nframes; k++) {
        const IrFrame *fr = P->frames[k];
        fprintf(o, "static const char *const frn_%d[] = {", fr->id);
        for (int i = 0; i < fr->n; i++) { if (i) fputs(", ", o); cstr(o, fr->names[i]); }
        if (!fr->n) fputs("0", o);
        fprintf(o, "};\nstatic const unsigned frh_%d[] = {", fr->id);
        for (int i = 0; i < fr->n; i++) fprintf(o, "%s%uu", i ? ", " : "", fr->hashes[i]);
        if (!fr->n) fputs("0", o);
        fprintf(o, "};\nstatic const int frp_%d[] = {", fr->id);
        for (int i = 0; i < fr->nparams; i++) fprintf(o, "%s%d", i ? ", " : "", fr->pslots[i]);
        if (!fr->nparams) fputs("0", o);
        fprintf(o, "};\nstatic const VycFrame fr_%d = {%d, frn_%d, frh_%d, %d, frp_%d, %d, %d};\n", fr->id, fr->n, fr->id, fr->id, fr->nparams, fr->id, fr->self_slot, fr->cls_slot);
    }
    fprintf(o, "\nstatic Node *vd[%d];\n\n", P->ndecls ? P->ndecls : 1);
    for (int k = 0; k < P->nfns; k++) fprintf(o, "static %s vyf_%d(Env *env);\n", P->fns[k]->kind == IRF_FIELD ? "Value" : "Sig", P->fns[k]->id);
    fputc('\n', o);
    for (int k = 0; k < P->nfns; k++) gen_func(o, P, P->fns[k]);

    fputs("static void vy_setup(void) {\n", o);
    for (int k = 0; k < P->ndecls; k++) {
        const IrDecl *d = &P->decls[k];
        if (d->kind == IRD_FUNC) {
            fprintf(o, "  { static const char *pn[] = {");
            for (int i = 0; i < d->nparams; i++) { if (i) fputs(", ", o); cstr(o, d->params[i]); }
            if (!d->nparams) fputs("0", o);
            fprintf(o, "}; vd[%d] = vyc_decl_func(", k); cstr(o, d->name); fputs(", ", o); cstr(o, d->file);
            fprintf(o, ", %d, %d, pn, vyf_%d, &fr_%d); }\n", d->line, d->nparams, d->fn, P->fns[d->fn]->frame->id);
        } else if (d->kind == IRD_FIELD) {
            fprintf(o, "  vd[%d] = vyc_decl_field(", k); cstr(o, d->name); fputs(", ", o);
            if (d->type) cstr(o, d->type); else fputs("NULL", o);
            fprintf(o, ", %d, vyf_%d);\n", d->line, d->fn);
        } else {
            fprintf(o, "  { Node *it[%d]; ", d->nitems ? d->nitems : 1);
            for (int i = 0; i < d->nitems; i++) fprintf(o, "it[%d] = vd[%d]; ", i, d->items[i]);
            fprintf(o, "vd[%d] = vyc_decl_class(", k); cstr(o, d->name);
            fprintf(o, ", %d, %d, it); }\n", d->line, d->nitems);
        }
    }
    for (int m = 0; m < P->nmods; m++) {
        fprintf(o, "  vyc_register_module(");
        cstr(o, P->mods[m].name); fputs(", ", o); cstr(o, P->mods[m].path);
        fprintf(o, ", vms_%d, vyf_%d, &fr_%d);\n", m, P->mods[m].fn, P->fns[P->mods[m].fn]->frame->id);
    }
    fputs("}\n\n", o);
    fprintf(o, "int main(int argc, char **argv) {\n  return vyc_run(argc, argv, ");
    cstr(o, P->file);
    fprintf(o, ", vy_source, vy_setup, vyf_%d, &fr_%d);\n}\n", P->main_fn, P->fns[P->main_fn]->frame->id);
}
