/*
 * vm.c: the IR virtual machine. `caelix prog.clx` parses, lowers the AST to the IR (lower.c) and interprets the
 * IR right here; `caelix build` hands the very same IR to the C backend (cgen.c). Both sides call the same runtime
 * functions (vyc_*, rt_*, and the shared inline operations in caelix.h), so they cannot drift apart.
 *
 * The machine is deliberately plain: a register file per call, a switch over the opcodes. Registers are not scanned
 * by the garbage collector: as in compiled code, the IR itself roots every value that is live across a call.
 */
#include "ir.h"
#include <stddef.h>
#include <alloca.h>

void (*vy_echo_hook)(Value v) = NULL;

/* ------------------------------------------------------------------ preparation */
static void vm_attach_steps(IrFunc *F);
static void vm_prepare(IrFunc *F) {
    F->labelpc = vy_malloc((size_t)(F->nlabels ? F->nlabels : 1) * sizeof(int));
    for (int i = 0; i < F->nlabels; i++) F->labelpc[i] = -1;
    for (int i = 0; i < F->ncode; i++) {
        IrInst *in = &F->code[i];
        if (in->op == IR_LABEL) F->labelpc[in->i] = i;
        if (in->op == IR_CALL && in->nargs > F->maxargs) F->maxargs = in->nargs;
        if ((in->op == IR_LOAD || in->op == IR_LOADDYN) && in->s) in->tok = (int)vy_name_hash(in->s);   /* the name's hash, computed once */
    }
}

void vm_load_program(IrProgram *P) {
    for (int k = 0; k < P->nfns; k++)
        if (P->fns[k]->native) vm_attach_steps(P->fns[k]);
    P->vd = vy_calloc((size_t)(P->ndecls ? P->ndecls : 1), sizeof(Node *));
    for (int k = 0; k < P->ndecls; k++) {
        const IrDecl *d = &P->decls[k];
        if (d->kind == IRD_FUNC) {
            P->vd[k] = vyc_decl_func(d->name, d->file, d->line, d->nparams, (const char **)d->params, NULL, &P->fns[d->fn]->frame->rtf);
            P->vd[k]->irfn = P->fns[d->fn];
        } else if (d->kind == IRD_FIELD) {
            P->vd[k] = vyc_decl_field(d->name, d->type, d->line, NULL);
            P->vd[k]->irfn = P->fns[d->fn];
        } else {
            Node **items = vy_malloc((size_t)(d->nitems ? d->nitems : 1) * sizeof(Node *));
            for (int i = 0; i < d->nitems; i++) items[i] = P->vd[d->items[i]];
            P->vd[k] = vyc_decl_class(d->name, d->line, d->nitems, items);
            free(items);
        }
    }
}

/* ------------------------------------------------------------------ execution */
static Sig vm_exec(IrFunc *F, Env *env, Value *retv);

/* try/catch: kept in its own function so that setjmp/longjmp never touch the interpreter loop's locals */
static __attribute__((noinline)) Sig vm_try(IrFunc *body, IrFunc *handler, Env *env) {
    ErrCtx ctx;
    Sig s;
    vyc_ctx_init(&ctx);
    vy_err_top = &ctx;
    if (setjmp(ctx.jb) == 0) {
        s = vm_exec(body, env, NULL);
        vy_err_top = ctx.prev;
    } else {
        vyc_ctx_unwind(&ctx);
        s = vm_exec(handler, env, NULL);
    }
    return s;
}

typedef struct { IrFunc *part[3]; Env *env; } VmParts;
static Sig vm_part(void *u, int which) { VmParts *p = u; return vm_exec(p->part[which], p->env, NULL); }
static __attribute__((noinline)) Sig vm_finally(IrFunc **fns, const IrInst *in, Env *env) {
    VmParts p = { { fns[in->a], in->b ? fns[in->b] : NULL, fns[in->c] }, env };
    return vy_try_finally(vm_part, &p, in->b != 0);
}

static inline Env *env_up(Env *e, int depth) { while (depth-- > 0) e = e->parent; return e; }

/* one activation. `step` comes first: machine code made by compiler/native.clx calls it through the frame pointer. */
struct VmFrame {
    const VmStep *steps;           /* one per instruction */
    IrFunc *F; Env *env; Value *retv; Sig sig;
    Value *regs, *av; Env **evs; int *marks; VycBuf *bufs; char ***dparts;
};

#if defined(__x86_64__) || defined(__aarch64__) || (defined(__arm__) && __ARM_ARCH >= 7)
/* compiler/native.clx reads these fields directly */
_Static_assert(offsetof(VmFrame, env) == 2 * sizeof(void *) && offsetof(VmFrame, regs) == 5 * sizeof(void *) &&
               offsetof(VmFrame, evs) == 7 * sizeof(void *), "native.clx expects this VmFrame layout");
#endif

#define CUR(in) ((in)->ev < 0 ? f->env : f->evs[(in)->ev])
#define R(x) f->regs[x]

/* Runs one instruction. Returns 0 to go on with the next one; otherwise which way to branch (1, 2, 3):
 * br true/false, brsig give/stop/skip, rngstep and iternext "done", return/retv "leave the function". */
static inline __attribute__((always_inline)) int vm_one(VmFrame *f, IrInst *in, const int op) {
    const int line = in->line;
    switch (op) {
        case IR_NOP: case IR_LABEL: break;
        case IR_DSPBEGIN: f->dparts[in->i] = vy_malloc((size_t)(in->c > 0 ? in->c : 1) * sizeof(char *)); break;
        case IR_CINT: R(in->d) = vyc_mkint(in->i); break;
        case IR_CFLT: R(in->d) = v_float(in->f); break;
        case IR_CSTR: R(in->d) = v_str(vy_strdup(in->s)); break;
        case IR_CBOOL: R(in->d) = vyc_mkbool(in->i != 0); break;
        case IR_CNULL: R(in->d) = v_null(); break;
        case IR_MOV: R(in->d) = R(in->a); break;

        case IR_LOAD: {
            Env *cur = CUR(in);
            Value v;
            int k;
            for (k = 0; k < in->ncands; k++) {
                v = env_up(cur, in->cands[k].depth)->vals[in->cands[k].slot];
                if (v.t != V_UNSET) break;
            }
            if (k == in->ncands) {                                   /* none of the candidates is assigned */
                if (in->flags & IRF_DYN) v = vyc_load_dyn(cur, in->s, (unsigned)in->tok, line, (in->flags & IRF_CUR) ? 1 : 0);
                else v = env_up(cur, in->cands[in->ncands - 1].depth)->vals[in->cands[in->ncands - 1].slot];
            }
            R(in->d) = v;
            break;
        }
        case IR_LOADDYN: R(in->d) = vyc_ident_h(CUR(in), in->s, (unsigned)in->tok, line); break;
        case IR_STORE: {
            if (in->ncands == 0) rt_error(line, "cannot assign to the built-in name '%s' with an operator assignment", in->s);
            Env *cur = CUR(in);
            int target = 0;
            if (in->ncands > 1) {                                    /* the first candidate that holds a variable; else the first one */
                target = -1;
                for (int k = 0; k < in->ncands; k++)
                    if (env_up(cur, in->cands[k].depth)->vals[in->cands[k].slot].t != V_UNSET) { target = k; break; }
                if (target < 0) { env_up(cur, in->cands[0].depth)->vals[in->cands[0].slot] = R(in->a); break; }
            }
            Env *e = env_up(cur, in->cands[target].depth);
            int slot = in->cands[target].slot;
            if (in->cands[target].ro && e->ro && e->ro[slot]) vyc_immutable(line, in->s);
            e->vals[slot] = R(in->a);
            break;
        }
        case IR_SET: {
            Env *e = env_up(CUR(in), in->ref.depth);
            e->vals[in->ref.slot] = R(in->a);
            if (in->flags & IRF_LET) vyc_set_ro(e, in->ref.slot);
            break;
        }
        case IR_UNSET: env_up(CUR(in), in->ref.depth)->vals[in->ref.slot].t = V_UNSET; break;
        case IR_TYPED: R(in->d) = vyc_apply_type(in->s, R(in->a), in->s2, line); break;

        case IR_BIN: R(in->d) = vyc_binop(in->tok, R(in->a), R(in->b), line); break;
        case IR_UN:
            if (in->tok == T_NOT) R(in->d) = vyc_mkbool(!vyc_truthy(R(in->a)));
            else if (in->tok == T_TILDE) R(in->d) = rt_bitnot(R(in->a), line);
            else R(in->d) = rt_negate(R(in->a), line);
            break;
        case IR_TRUTHY: R(in->d) = vyc_mkbool(vyc_truthy(R(in->a))); break;
        case IR_STROP: R(in->d) = rt_string_op(in->s, R(in->a), line); break;

        case IR_LIST: R(in->d) = v_list(list_new()); root_push(R(in->d)); break;
        case IR_LISTADD: list_push(R(in->d).as.list, R(in->a)); break;
        case IR_MAP: R(in->d) = v_map(map_new()); root_push(R(in->d)); break;
        case IR_MAPSET: map_set(R(in->d).as.map, in->s, R(in->a)); break;
        case IR_INDEX: R(in->d) = rt_index_get(R(in->a), R(in->b), line); break;
        case IR_SETINDEX: rt_index_set(R(in->a), R(in->b), R(in->c), line); break;
        case IR_MEMBER: R(in->d) = vyc_member(R(in->a), in->s, line); break;
        case IR_SETMEMBER: vyc_set_member(R(in->a), in->s, R(in->b), line); break;
        case IR_SUPER: R(in->d) = vyc_super_member(CUR(in), in->s, line); break;

        case IR_BUFBEGIN: vyc_buf_init(&f->bufs[in->i]); break;
        case IR_BUFLIT: vyc_buf_lit(&f->bufs[in->i], in->s); break;
        case IR_BUFVAL: vyc_buf_val(&f->bufs[in->i], R(in->a)); break;
        case IR_BUFEND: R(in->d) = vyc_buf_done(&f->bufs[in->i]); break;
        case IR_ASK: R(in->d) = vyc_ask(in->a >= 0 ? &R(in->a) : NULL, in->s, line); break;
        case IR_ERRMSG: R(in->d) = v_str(vy_strdup(vy_err_msg)); break;
        case IR_ECHO: if (vy_echo_hook) vy_echo_hook(R(in->a)); break;

        case IR_CALL: {
            Value *av = f->av;
            for (int k = 0; k < in->nargs; k++) av[k] = R(in->args[k].reg);
            R(in->d) = vyc_call(R(in->a), in->nargs, av, line);
            break;
        }
        case IR_DSPPART: f->dparts[in->i][in->b] = value_to_string(R(in->a), false); break;
        case IR_DSPEND: {
            char **parts = f->dparts[in->i];                          /* allocated by DSPBEGIN, owned here until printed */
            vyc_display(parts, in->c, in->a >= 0 ? &R(in->a) : NULL, line);
            free(parts);
            break;
        }

        case IR_DEFFUNC: vyc_define_func(CUR(in), env_up(CUR(in), in->ref.depth), in->ref.slot, f->F->prog->vd[in->i]); break;
        case IR_DEFCLASS: vyc_define_class(CUR(in), env_up(CUR(in), in->ref.depth), in->ref.slot, f->F->prog->vd[in->i], in->s, line); break;
        case IR_USE: env_up(CUR(in), in->ref.depth)->vals[in->ref.slot] = vyc_load_module(in->s, line); break;

        case IR_JMP: return 1;
        case IR_BR: return vyc_truthy(R(in->a)) ? 1 : 2;
        case IR_SETRET: vyc_set_ret(in->a >= 0 ? R(in->a) : v_null()); break;
        case IR_RETURN: f->sig = (Sig)in->i; return 1;
        case IR_TRY:
            R(in->d) = vyc_mkint((long long)(in->c > 0 ? vm_finally(f->F->prog->fns, in, CUR(in))
                                                       : vm_try(f->F->prog->fns[in->a], f->F->prog->fns[in->b], CUR(in))));
            break;
        case IR_BRSIG:
            switch ((int)R(in->d).as.i) {
                case SIG_GIVE: return 1;
                case SIG_STOP: return 2;
                case SIG_SKIP: return 3;
                default: break;
            }
            break;

        case IR_RNGCHK: vyc_rngchk(R(in->a), R(in->b), R(in->c), (int)in->i, line); break;
        case IR_RNGTEST: R(in->d) = vyc_rngtest(R(in->a), R(in->b), R(in->c)); break;
        case IR_RNGSTEP: if (!vyc_rngstep(&R(in->a), R(in->c))) return 1; break;
        case IR_ITERCHK: R(in->d) = vyc_iterchk(R(in->a), line); break;
        case IR_ITERNEXT: if (!vyc_iternext(&R(in->d), R(in->a), &R(in->b), R(in->c))) return 1; break;
        case IR_REPCHK: vyc_repchk(R(in->a), line); break;

        case IR_ENVPUSH: f->evs[in->i] = vyc_frame_new(CUR(in), &in->frame->rtf); break;
        case IR_ENVPOP: env_release(f->evs[in->i]); break;
        case IR_ROOTMARK: f->marks[in->i] = root_top(); break;
        case IR_ROOTPUSH: root_push(R(in->a)); break;
        case IR_ROOTRESTORE: root_restore(f->marks[in->i]); break;
        case IR_SAFEPOINT: vyc_safepoint(); break;
        case IR_RETV: if (f->retv) *f->retv = R(in->a); f->sig = SIG_NONE; return 1;
    }
    return 0;
}
#undef CUR
#undef R

/* One function per opcode for machine code: `op` is a constant in each, so the switch compiles away. */
static int step_NOP(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_NOP); }
static int step_CINT(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_CINT); }
static int step_CFLT(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_CFLT); }
static int step_CSTR(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_CSTR); }
static int step_CBOOL(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_CBOOL); }
static int step_CNULL(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_CNULL); }
static int step_MOV(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_MOV); }
static int step_LOAD(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_LOAD); }
static int step_LOADDYN(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_LOADDYN); }
static int step_STORE(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_STORE); }
static int step_SET(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_SET); }
static int step_UNSET(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_UNSET); }
static int step_TYPED(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_TYPED); }
static int step_BIN(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_BIN); }
static int step_UN(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_UN); }
static int step_TRUTHY(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_TRUTHY); }
static int step_STROP(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_STROP); }
static int step_LIST(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_LIST); }
static int step_LISTADD(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_LISTADD); }
static int step_MAP(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_MAP); }
static int step_MAPSET(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_MAPSET); }
static int step_INDEX(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_INDEX); }
static int step_SETINDEX(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_SETINDEX); }
static int step_MEMBER(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_MEMBER); }
static int step_SETMEMBER(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_SETMEMBER); }
static int step_SUPER(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_SUPER); }
static int step_BUFBEGIN(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_BUFBEGIN); }
static int step_BUFLIT(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_BUFLIT); }
static int step_BUFVAL(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_BUFVAL); }
static int step_BUFEND(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_BUFEND); }
static int step_ASK(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ASK); }
static int step_ERRMSG(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ERRMSG); }
static int step_ECHO(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ECHO); }
static int step_CALL(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_CALL); }
static int step_DSPBEGIN(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_DSPBEGIN); }
static int step_DSPPART(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_DSPPART); }
static int step_DSPEND(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_DSPEND); }
static int step_DEFFUNC(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_DEFFUNC); }
static int step_DEFCLASS(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_DEFCLASS); }
static int step_USE(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_USE); }
static int step_LABEL(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_LABEL); }
static int step_JMP(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_JMP); }
static int step_BR(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_BR); }
static int step_SETRET(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_SETRET); }
static int step_RETURN(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_RETURN); }
static int step_TRY(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_TRY); }
static int step_BRSIG(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_BRSIG); }
static int step_RNGCHK(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_RNGCHK); }
static int step_RNGTEST(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_RNGTEST); }
static int step_RNGSTEP(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_RNGSTEP); }
static int step_ITERCHK(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ITERCHK); }
static int step_ITERNEXT(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ITERNEXT); }
static int step_REPCHK(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_REPCHK); }
static int step_ENVPUSH(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ENVPUSH); }
static int step_ENVPOP(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ENVPOP); }
static int step_ROOTMARK(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ROOTMARK); }
static int step_ROOTPUSH(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ROOTPUSH); }
static int step_ROOTRESTORE(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_ROOTRESTORE); }
static int step_SAFEPOINT(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_SAFEPOINT); }
static int step_RETV(VmFrame *f, unsigned i) { return vm_one(f, &f->F->code[i], IR_RETV); }
static const VmStep step_of[] = {
    [IR_NOP] = step_NOP,
    [IR_CINT] = step_CINT,
    [IR_CFLT] = step_CFLT,
    [IR_CSTR] = step_CSTR,
    [IR_CBOOL] = step_CBOOL,
    [IR_CNULL] = step_CNULL,
    [IR_MOV] = step_MOV,
    [IR_LOAD] = step_LOAD,
    [IR_LOADDYN] = step_LOADDYN,
    [IR_STORE] = step_STORE,
    [IR_SET] = step_SET,
    [IR_UNSET] = step_UNSET,
    [IR_TYPED] = step_TYPED,
    [IR_BIN] = step_BIN,
    [IR_UN] = step_UN,
    [IR_TRUTHY] = step_TRUTHY,
    [IR_STROP] = step_STROP,
    [IR_LIST] = step_LIST,
    [IR_LISTADD] = step_LISTADD,
    [IR_MAP] = step_MAP,
    [IR_MAPSET] = step_MAPSET,
    [IR_INDEX] = step_INDEX,
    [IR_SETINDEX] = step_SETINDEX,
    [IR_MEMBER] = step_MEMBER,
    [IR_SETMEMBER] = step_SETMEMBER,
    [IR_SUPER] = step_SUPER,
    [IR_BUFBEGIN] = step_BUFBEGIN,
    [IR_BUFLIT] = step_BUFLIT,
    [IR_BUFVAL] = step_BUFVAL,
    [IR_BUFEND] = step_BUFEND,
    [IR_ASK] = step_ASK,
    [IR_ERRMSG] = step_ERRMSG,
    [IR_ECHO] = step_ECHO,
    [IR_CALL] = step_CALL,
    [IR_DSPBEGIN] = step_DSPBEGIN,
    [IR_DSPPART] = step_DSPPART,
    [IR_DSPEND] = step_DSPEND,
    [IR_DEFFUNC] = step_DEFFUNC,
    [IR_DEFCLASS] = step_DEFCLASS,
    [IR_USE] = step_USE,
    [IR_LABEL] = step_LABEL,
    [IR_JMP] = step_JMP,
    [IR_BR] = step_BR,
    [IR_SETRET] = step_SETRET,
    [IR_RETURN] = step_RETURN,
    [IR_TRY] = step_TRY,
    [IR_BRSIG] = step_BRSIG,
    [IR_RNGCHK] = step_RNGCHK,
    [IR_RNGTEST] = step_RNGTEST,
    [IR_RNGSTEP] = step_RNGSTEP,
    [IR_ITERCHK] = step_ITERCHK,
    [IR_ITERNEXT] = step_ITERNEXT,
    [IR_REPCHK] = step_REPCHK,
    [IR_ENVPUSH] = step_ENVPUSH,
    [IR_ENVPOP] = step_ENVPOP,
    [IR_ROOTMARK] = step_ROOTMARK,
    [IR_ROOTPUSH] = step_ROOTPUSH,
    [IR_ROOTRESTORE] = step_ROOTRESTORE,
    [IR_SAFEPOINT] = step_SAFEPOINT,
    [IR_RETV] = step_RETV,
};

static void vm_attach_steps(IrFunc *F) {
    VmStep *t = vy_malloc((size_t)(F->ncode ? F->ncode : 1) * sizeof *t);
    for (int i = 0; i < F->ncode; i++) t[i] = step_of[F->code[i].op];
    F->steps = t;
}

static Sig vm_exec(IrFunc *F, Env *env, Value *retv) {
    if (!F->labelpc) vm_prepare(F);
    VmFrame f = { F->steps, F, env, retv, SIG_NONE, 0, 0, 0, 0, 0, 0 };
    f.regs = alloca((size_t)(F->nregs ? F->nregs : 1) * sizeof(Value));
    f.av = alloca((size_t)(F->maxargs ? F->maxargs : 1) * sizeof(Value));
    f.evs = alloca((size_t)(F->nenvs ? F->nenvs : 1) * sizeof(Env *));
    f.marks = alloca((size_t)(F->nmarks ? F->nmarks : 1) * sizeof(int));
    f.bufs = alloca((size_t)(F->nbufs ? F->nbufs : 1) * sizeof(VycBuf));
    f.dparts = alloca((size_t)(F->ndisp ? F->ndisp : 1) * sizeof(char **));
    if (F->native) { VmFrame g = f; F->native(&g); return g.sig; }   /* a copy: `f` stays private to the loop below */
    for (int pc = 0; pc < F->ncode; pc++) {
        IrInst *in = &F->code[pc];
        int way = vm_one(&f, in, (int)in->op);
        if (!way) continue;
        switch (in->op) {
            case IR_RETURN: case IR_RETV: return f.sig;
            case IR_BR: pc = F->labelpc[way == 1 ? in->i : in->b]; break;
            case IR_BRSIG: pc = F->labelpc[way == 1 ? in->a : way == 2 ? in->b : in->c]; break;
            default: pc = F->labelpc[in->i]; break;          /* jmp, rngstep, iternext */
        }
    }
    return SIG_NONE;
}

/* ------------------------------------------------------------------ entry points */
Sig vm_call_body(const void *irfn, Env *frame) { return vm_exec((IrFunc *)irfn, frame, NULL); }

Value vm_call_field(const void *irfn, Env *instance_env) {
    Value v = v_null();
    vm_exec((IrFunc *)irfn, instance_env, &v);
    return v;
}

int vm_run_main(Node *prog, const char *file, const char *src) {
    IrProgram *P = ir_lower(prog, file, src, 0, NULL, NULL, NULL, NULL);
    vm_load_program(P);
    IrFunc *main_fn = P->fns[P->main_fn];
    Env *fe = vyc_frame_new(vy_main_env(), &main_fn->frame->rtf);
    fe->captured = true;
    vm_exec(main_fn, fe, NULL);
    fflush(stdout);
    return 0;
}

Env *vm_run_module(Node *prog, const char *path, const char *src) {
    IrProgram *P = ir_lower(prog, path, src, 0, NULL, NULL, NULL, NULL);
    vm_load_program(P);
    IrFunc *fn = P->fns[P->main_fn];
    Env *me = vyc_frame_new(vy_root_env(), &fn->frame->rtf);
    me->captured = true;
    vm_exec(fn, me, NULL);
    return me;
}

void vm_repl_exec(Node *chunk, const char *name, const char *src) {
    IrProgram *P = ir_lower_repl(chunk, name, src);
    vm_load_program(P);
    IrFunc *fn = P->fns[P->main_fn];
    Env *top = vy_main_env();
    const IrFrame *fr = fn->frame;
    for (int i = top->count; i < fr->n; i++) vyc_env_extend(top, fr->names[i], fr->hashes[i]);   /* the top-level scope grew */
    vm_exec(fn, top, NULL);
}

/* runs a lowered program whose functions may carry machine code (src/native.c) */
void vm_run_ir(IrProgram *P) {
    IrFunc *fn = P->fns[P->main_fn];
    Env *fe = vyc_frame_new(vy_main_env(), &fn->frame->rtf);
    fe->captured = true;
    vm_exec(fn, fe, NULL);
    fflush(stdout);
}
