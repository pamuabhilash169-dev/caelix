/*
 * ir.h: the Caelix intermediate representation (IR).
 *
 * Pipeline of `caelix build`:      source -> AST -> resolver + lowering (lower.c) -> IR -> backend (cgen.c: C)
 *
 * The IR is the contract between the front end and the backends. A backend sees no AST and no names of
 * variables: every variable use is already a reference (hops, slot) into a frame, every control transfer is an
 * explicit label, every environment push/pop and every GC root is explicit. See docs/IR.md for the full reference.
 *
 * Shape: a program is a list of functions. A function is a linear list of instructions over virtual registers
 * (each holds one Value) and labels. Registers are mutable (not SSA). Every instruction carries its source line,
 * which is what runtime error messages report.
 */
#ifndef CAELIX_IR_H
#define CAELIX_IR_H
#include "caelix.h"

typedef enum {
    IR_NOP,
    /* constants and copies */
    IR_CINT, IR_CFLT, IR_CSTR, IR_CBOOL, IR_CNULL, IR_MOV,
    /* variables: all go through frames (see IrRef) */
    IR_LOAD,        /* d = variable: first assigned candidate in `cands`, else (if IRF_DYN) a lookup by name */
    IR_LOADDYN,     /* d = lookup of variable `s` by name through the whole environment chain (class field initializers) */
    IR_STORE,       /* assign a: store into the first assigned candidate (Caelix assignment rule); see IRF_* */
    IR_SET,         /* define: frame slot `ref` = a (parameters, loop variables, typed variables, function names); +let: read-only */
    IR_UNSET,       /* frame slot `ref` becomes unassigned (not emitted yet: reserved for slot sharing) */
    IR_TYPED,       /* d = a converted/checked against type `s` for variable `s2` */
    /* operators */
    IR_BIN,         /* d = a <tok> b */
    IR_UN,          /* d = <tok> a: T_MINUS, T_NOT, T_TILDE */
    IR_TRUTHY,      /* d = Bool(truthy(a)) */
    IR_STROP,       /* d = string operation `s` applied to a */
    /* data */
    IR_LIST,        /* d = new list, left rooted until the next IR_ROOTRESTORE: followed by IR_LISTADD */
    IR_LISTADD,     /* list d gets item a */
    IR_MAP,         /* d = new map (rooted like IR_LIST) */
    IR_MAPSET,      /* map d gets key `s` = a */
    IR_INDEX,       /* d = a[b] */
    IR_SETINDEX,    /* a[b] = c */
    IR_MEMBER,      /* d = a.s */
    IR_SETMEMBER,   /* a.s = b */
    IR_SUPER,       /* d = super.s (bound to the current object) */
    IR_BUFBEGIN,    /* string interpolation buffer #i */
    IR_BUFLIT,      /* buffer #i += literal s */
    IR_BUFVAL,      /* buffer #i += text of a */
    IR_BUFEND,      /* d = buffer #i as a String */
    IR_ASK,         /* d = ask [a] with result type `s` (a == -1: no prompt) */
    IR_ERRMSG,      /* d = the message of the error being handled */
    IR_ECHO,        /* interactive session: print the value of register a unless it is null */
    /* effects */
    IR_CALL,        /* d = call a with arguments args[0..nargs) */
    IR_DSPBEGIN,    /* display statement #i with `c` parts */
    IR_DSPPART,     /* part #b of display #i = text of a */
    IR_DSPEND,      /* print display #i of `c` parts; a = separator register or -1 */
    /* definitions */
    IR_DEFFUNC,     /* ref = function from declaration `i`, closing over the current frame */
    IR_DEFCLASS,    /* ref = class from declaration `i`, parent named `s` (NULL: none) */
    IR_USE,         /* ref = module named `s` */
    /* control flow */
    IR_LABEL,       /* label `i` */
    IR_JMP,         /* goto label i */
    IR_BR,          /* if truthy(a) goto label i else goto label b */
    IR_SETRET,      /* the value returned by `give` is a (a == -1: null) */
    IR_RETURN,      /* leave the function with signal `i` (SIG_NONE/STOP/SKIP/GIVE) */
    IR_TRY,         /* d = signal of: run function `a` (try body) in the current frame; on error run function `b` (catch) */
    IR_BRSIG,       /* d is a signal: GIVE -> label a, STOP -> label b, SKIP -> label c, NONE -> fall through */
    /* loops */
    IR_RNGCHK,      /* check the three range-loop values a, b, c (c == -1: no step given); `i` = 1 when a step was given */
    IR_RNGTEST,     /* d = (step c > 0 ? a <= b : a >= b) for Int registers a (counter), b (limit), c (step) */
    IR_RNGSTEP,     /* a += c; on integer overflow goto label i (the loop is over) */
    IR_ITERCHK,     /* check that a can be looped over; d = its length when it is a String */
    IR_ITERNEXT,    /* d = next item of a using counter b (Int register) and length c; at the end goto label i */
    IR_REPCHK,      /* check that a is an Int (the count of a `repeat`) */
    /* environments, GC roots */
    IR_ENVPUSH,     /* new frame (type `frame`) as child of the current one; it becomes environment variable i */
    IR_ENVPOP,      /* release environment variable i */
    IR_ROOTMARK,    /* root-stack mark #i := current top */
    IR_ROOTPUSH,    /* make register a visible to the garbage collector */
    IR_ROOTRESTORE, /* drop roots back to mark #i */
    IR_SAFEPOINT,   /* statement boundary: the only place a collection may start */
    IR_RETV         /* field initializer functions: return register a as the value */
} IrOp;

/* a variable: `depth` frames up from the innermost environment at the instruction, then slot `slot` */
typedef struct { int depth, slot, ro; } IrRef;     /* ro: the variable may have been declared with `let`, so a store must check */

enum {
    IRF_DYN = 1,    /* IR_LOAD: when no candidate is assigned, fall back to a lookup by name (built-ins) */
    IRF_CUR = 2,    /* IR_LOAD: reading the current value for `x += 1` (error message without suggestions) */
    IRF_LET = 4     /* IR_SET: the variable becomes read-only (`let`) */
};

typedef struct { int reg; const char *lit; } IrArg;

typedef struct IrFrame {
    int id, n;                    /* number of slots */
    const char **names;
    unsigned *hashes;
    int nparams, *pslots;         /* parameter i lives in slot pslots[i] */
    int self_slot, cls_slot;      /* methods: slots of `self` and `__class__`, else -1 */
    VycFrame rtf;                 /* the same layout in the form the runtime uses to create frames */
} IrFrame;

typedef struct IrInst {
    IrOp op;
    int line;
    int d, a, b, c;               /* registers, or small integers: see the table of opcodes */
    long long i;
    double f;
    const char *s, *s2;
    int tok;                      /* operator token for IR_BIN / IR_UN */
    int ev;                       /* innermost environment at this instruction: -1 = the function's entry environment, else a variable made by IR_ENVPUSH */
    IrRef ref;                    /* IR_SET / IR_DEFFUNC / IR_DEFCLASS / IR_USE target */
    IrRef *cands; int ncands;     /* IR_LOAD / IR_STORE candidates, innermost first */
    int flags;
    IrArg *args; int nargs;       /* IR_CALL */
    IrFrame *frame;               /* IR_ENVPUSH */
} IrInst;

typedef enum { IRF_MAIN, IRF_MODULE, IRF_FUNC, IRF_TRYBODY, IRF_CATCH, IRF_FIELD } IrFnKind;

struct IrProgram;
typedef struct VmFrame VmFrame;
typedef int (*VmStep)(VmFrame *, unsigned);
typedef struct IrFunc {
    struct IrProgram *prog;       /* the program this function belongs to */
    int id;
    IrFnKind kind;
    const char *name;
    IrFrame *frame;               /* the entry frame created by whoever runs the function (MAIN, MODULE, FUNC) */
    IrInst *code; int ncode, cap;
    int nregs, nlabels, nenvs, nmarks, nbufs, ndisp;
    int maxargs;                  /* most arguments of any call in it */
    const VmStep *steps;          /* with native: the runtime function for each instruction */
    void (*native)(VmFrame *);    /* machine code for this function, or NULL: interpret */
    int *labelpc;                 /* label -> index of its instruction; built on first execution by the VM */
} IrFunc;

/* declarations that become Node objects when the program starts (functions, fields, classes) */
typedef enum { IRD_FUNC, IRD_FIELD, IRD_CLASS } IrDeclKind;
typedef struct IrDecl {
    IrDeclKind kind;
    const char *name, *type, *file;
    int line, fn;                 /* fn: the IrFunc holding the body / initializer */
    char **params; int nparams;
    int *items; int nitems;       /* IRD_CLASS: member declarations, in order */
} IrDecl;

typedef struct IrModule { const char *name, *path, *src; int fn; } IrModule;

typedef struct IrProgram {
    const char *file, *src;
    IrFunc **fns; int nfns, fncap;
    IrDecl *decls; int ndecls, declcap;
    IrFrame **frames; int nframes, framecap;
    Node **vd;                    /* the declaration objects, created when the program is loaded (vm.c) */
    IrModule *mods; int nmods;
    int main_fn;
} IrProgram;

/* ir.c */
IrProgram *ir_program_new(const char *file, const char *src);
IrFunc *ir_func_new(IrProgram *p, IrFnKind kind, const char *name);
IrFrame *ir_frame_new(IrProgram *p, int n, const char **names, int nparams, int *pslots, int self_slot, int cls_slot);
int ir_decl_new(IrProgram *p, IrDecl d);
IrInst *ir_emit(IrFunc *f, IrOp op, int line);
int ir_reg(IrFunc *f);
int ir_label(IrFunc *f);
const char *ir_op_name(IrOp op);
void ir_dump(const IrProgram *p, FILE *out);              /* the textual form: `caelix build --emit-ir` */
int ir_verify(const IrProgram *p, char *err, size_t errn); /* 0 = well formed */
extern int ir_opt_enabled;                                /* 0 with --no-opt or CAELIX_NO_OPT=1 */
void ir_optimize(IrProgram *p);                           /* iropt.c: behaviour-preserving clean-up passes */
void ir_finish(IrProgram *p);                             /* optimize, then verify: every lowering ends here */

/* lower.c */
IrProgram *ir_lower_repl(Node *chunk, const char *file, const char *src);   /* one REPL input; scopes persist between calls */
IrProgram *ir_lower(Node *main_prog, const char *file, const char *src, int nmods, Node **mod_progs, const char **mod_names,
                    const char **mod_paths, const char **mod_srcs);

/* vm.c, native.c */
void vm_load_program(IrProgram *p);
void vm_run_ir(IrProgram *p);
int vy_native_run(int argc, char **argv);     /* -1: this executable carries no program */

/* cgen.c */
void cgen_c(const IrProgram *p, FILE *out);               /* the C backend */

#endif
