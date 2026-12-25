#define _POSIX_C_SOURCE 200809L
/*
 * compiler.c: `caelix build prog.clx -o prog` turns a Caelix program into a native executable.
 *
 *   source --parse--> AST --lower.c (resolver)--> IR --cgen.c--> C --system C compiler + libcaelix.a--> executable
 *
 * This file is the driver: it finds the modules the program uses (so they are bundled into the executable),
 * runs the pipeline, and invokes the C compiler. The IR (include/ir.h, docs/IR.md) is the interface between the
 * front end and the backends; `caelix build --emit-ir` prints it.
 *
 * A compiled program behaves exactly like the interpreted one: same evaluation order, scoping, GC rooting,
 * error messages and line numbers (tests/compile_test.sh runs every test program both ways).
 */
#include "ir.h"
#include <stdarg.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

typedef struct { char *p; size_t len, cap; } Buf;

static void bput(Buf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        b->cap = b->cap ? b->cap : 1024;
        while (b->len + n + 1 > b->cap) b->cap *= 2;
        b->p = vy_realloc(b->p, b->cap);
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}
static void bs(Buf *b, const char *s) { bput(b, s, strlen(s)); }
static char *read_whole(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    size_t cap = 4096, len = 0, r;
    char *buf = vy_malloc(cap);
    while ((r = fread(buf + len, 1, cap - len - 1, fp)) > 0) {
        len += r;
        if (len + 1 >= cap) { cap *= 2; buf = vy_realloc(buf, cap); }
    }
    fclose(fp);
    buf[len] = 0;
    return buf;
}

/* ------------------------------------------------------------------ modules used by the program */
typedef struct { char *name, *path, *src; Node *prog; } Mod;
static Mod mods[64];
static int nmods = 0;
static char *seen_native[64];
static int nseen_native = 0;

static void request_module(const char *name) {
    for (int i = 0; i < nmods; i++) if (!strcmp(mods[i].name, name)) return;
    for (int i = 0; i < nseen_native; i++) if (!strcmp(seen_native[i], name)) return;
    if (nmods >= 64 || nseen_native >= 64) return;
    ErrCtx ctx;
    ctx.prev = vy_err_top; ctx.call_depth = 0; ctx.file = vy_current_file; ctx.root_top = root_top(); ctx.env_serial = vy_env_serial;
    vy_err_top = &ctx;
    if (setjmp(ctx.jb) != 0) { vy_err_top = ctx.prev; return; }        /* leave odd cases to run time */
    Value nm = rt_native_module(name, 0);
    if (nm.t != V_NULL) { seen_native[nseen_native++] = vy_strdup(name); vy_err_top = ctx.prev; return; }
    char *path = vy_find_module_file(name);
    if (!path) { vy_err_top = ctx.prev; return; }
    char *src = read_whole(path);
    if (!src) { vy_err_top = ctx.prev; return; }
    Node *prog = parse_source(src, path, 1);     /* a syntax error longjmps to the handler above: not bundled */
    vy_err_top = ctx.prev;
    mods[nmods].name = vy_strdup(name);
    mods[nmods].path = path;
    mods[nmods].src = src;
    mods[nmods].prog = prog;
    nmods++;
}

static void collect_uses(const Node *n) {
    if (!n) return;
    if (n->kind == N_USE && n->name) request_module(n->name);
    collect_uses(n->a); collect_uses(n->b); collect_uses(n->c); collect_uses(n->d);
    for (int i = 0; i < n->count; i++) collect_uses(n->items[i]);
}

/* the whole front end: find modules, resolve, lower */
static IrProgram *build_ir(Node *prog, const char *file, const char *src) {
    collect_uses(prog);
    for (int i = 0; i < nmods; i++) collect_uses(mods[i].prog);       /* modules found while scanning are appended */
    Node *progs[64]; const char *names[64], *paths[64], *srcs[64];
    for (int i = 0; i < nmods; i++) { progs[i] = mods[i].prog; names[i] = mods[i].name; paths[i] = mods[i].path; srcs[i] = mods[i].src; }
    return ir_lower(prog, file, src, nmods, progs, names, paths, srcs);      /* optimized and verified inside */
}

/* ------------------------------------------------------------------ the `caelix build` command */
static bool file_ok(const char *p) { return access(p, R_OK) == 0; }

/* Finds the directory holding libcaelix.a and include/caelix.h. */
static bool find_sdk(char *inc, size_t incn, char *lib, size_t libn) {
    char cands[6][4096];
    int n = 0;
    const char *env = getenv("CAELIX_SDK");
    if (env) snprintf(cands[n++], sizeof cands[0], "%s", env);
    if (vy_exe_dir) {
        snprintf(cands[n++], sizeof cands[0], "%s/../share/caelix", vy_exe_dir);
        snprintf(cands[n++], sizeof cands[0], "%s", vy_exe_dir);
    }
#ifdef CAELIX_SDK_DIR
    snprintf(cands[n++], sizeof cands[0], "%s", CAELIX_SDK_DIR);
#endif
    for (int i = 0; i < n; i++) {
        char h[4200], l1[4200], l2[4200];
        snprintf(h, sizeof h, "%.4000s/include/caelix.h", cands[i]);
        snprintf(l1, sizeof l1, "%.4000s/lib/libcaelix.a", cands[i]);
        snprintf(l2, sizeof l2, "%.4000s/libcaelix.a", cands[i]);
        if (!file_ok(h)) continue;
        if (file_ok(l1)) { snprintf(inc, incn, "%.4000s/include", cands[i]); snprintf(lib, libn, "%s", l1); return true; }
        if (file_ok(l2)) { snprintf(inc, incn, "%.4000s/include", cands[i]); snprintf(lib, libn, "%s", l2); return true; }
    }
    return false;
}

static void shq(Buf *b, const char *s) {           /* single-quote for /bin/sh */
    bs(b, "'");
    for (; *s; s++) { if (*s == '\'') bs(b, "'\\''"); else bput(b, s, 1); }
    bs(b, "'");
}

/* `caelix build --native`: the compiler written in Caelix (compiler/main.clx) runs on this VM and writes the
 * machine code itself; no C compiler is involved. */
#if defined(__x86_64__) && !defined(__CYGWIN__)     /* Windows passes arguments differently */
#define NATIVE_ARCH "x86_64"
#elif defined(__aarch64__)
#define NATIVE_ARCH "aarch64"
#elif defined(__arm__) && __ARM_ARCH >= 7
#define NATIVE_ARCH "arm"
#else
#define NATIVE_ARCH ""
#endif
static int build_native(int argc, char **argv) {
    char self[4200], script[4300];
    if (!vy_exe_dir) { fputs("caelix build: cannot locate the caelix executable\n", stderr); return 70; }
    snprintf(self, sizeof self, "%.4000s/caelix", vy_exe_dir);
    snprintf(script, sizeof script, "%.4000s/../share/caelix/compiler/main.clx", vy_exe_dir);
    if (!file_ok(script)) snprintf(script, sizeof script, "%.4000s/compiler/main.clx", vy_exe_dir);
    if (!file_ok(script)) { fputs("caelix build: cannot find compiler/main.clx\n", stderr); return 70; }
    if (!*NATIVE_ARCH) {
        fputs("caelix build: the native backend supports x86-64, ARM64 and ARMv7 only, and this caelix is built for\n"
              "another processor. Install a C compiler (Termux: pkg install clang) and build without --native.\n", stderr);
        return 69;
    }
    setenv("CAELIX_RUNTIME", self, 1);
    setenv("CAELIX_ARCH", NATIVE_ARCH, 1);      /* what this binary is, which `uname -m` (the kernel) may not be */
    char **av = vy_calloc((size_t)argc + 4, sizeof *av);
    av[0] = self; av[1] = script;
    for (int i = 0; i < argc; i++) av[i + 2] = argv[i];          /* "build", file, options */
    av[argc + 2] = "--native";                                   /* also when chosen for lack of a C compiler */
    execv(self, av);
    perror("caelix build");
    return 70;
}

/* is there a C compiler ($CC, else cc)? */
static bool have_cc(void) {
    return system("command -v ${CC:-cc} >/dev/null 2>&1") == 0;
}

int vy_build_main(int argc, char **argv) {
    /* argv[0] == "build" */
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--native")) return build_native(argc, argv);
    bool wants_c = false;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--emit-c") || !strcmp(argv[i], "-S") || !strcmp(argv[i], "--emit-ir") || !strcmp(argv[i], "--keep-c")) wants_c = true;
    if (argc > 1 && !wants_c && !have_cc()) return build_native(argc, argv);     /* no C compiler: write machine code */
    const char *input = NULL, *output = NULL;
    bool emit_c = false, emit_ir = false, keep_c = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) output = argv[++i];
        else if (!strcmp(argv[i], "--emit-c") || !strcmp(argv[i], "-S")) emit_c = true;
        else if (!strcmp(argv[i], "--emit-ir")) emit_ir = true;
        else if (!strcmp(argv[i], "--no-opt")) ir_opt_enabled = 0;
        else if (!strcmp(argv[i], "--keep-c")) keep_c = true;
        else if (argv[i][0] == '-') { fprintf(stderr, "caelix build: unknown option '%s'\n", argv[i]); return 64; }
        else if (!input) input = argv[i];
        else { fprintf(stderr, "caelix build: only one source file is accepted\n"); return 64; }
    }
    if (!input) {
        fputs("usage: caelix build <file.clx> [-o program] [--emit-c] [--emit-ir] [--no-opt] [--keep-c] [--native]\n"
              "  --native   write machine code directly (the default when there is no C compiler)\n"
              "  compiles a Caelix program to a native executable (needs a C compiler)\n"
              "  --emit-c   print the generated C instead of building\n"
              "  --emit-ir  print the intermediate representation instead of building\n", stderr);
        return 64;
    }
    char *src = read_whole(input);
    if (!src) { fprintf(stderr, "caelix: cannot open '%s'\n", input); return 66; }
    vy_current_file = input;
    vy_register_source(input, src);
    Node *prog = parse_source(src, input, 1);          /* syntax errors are reported exactly as when running */
    interp_init(input);

    IrProgram *ir = build_ir(prog, input, src);
    if (emit_ir) { ir_dump(ir, stdout); return 0; }
    if (emit_c) { cgen_c(ir, stdout); return 0; }

    char inc[4200], lib[4200];
    if (!find_sdk(inc, sizeof inc, lib, sizeof lib)) {
        fputs("caelix build: cannot find the Caelix runtime library (libcaelix.a).\n"
              "  Reinstall Caelix (make install, or pip install --force-reinstall caelix-lang) or set CAELIX_SDK to a folder\n"
              "  that contains include/caelix.h and lib/libcaelix.a.\n", stderr);
        return 70;
    }
    char outname[4096];
    if (output) snprintf(outname, sizeof outname, "%s", output);
    else {
        snprintf(outname, sizeof outname, "%s", input);
        char *dot = strrchr(outname, '.');
        char *slash = strrchr(outname, '/');
        if (dot && (!slash || dot > slash)) *dot = 0;
        else strncat(outname, ".out", sizeof outname - strlen(outname) - 1);
    }

    const char *tmpdir = getenv("TMPDIR");
    char dir[4200], alt[4200];
    if (!tmpdir || !*tmpdir) {
        const char *prefix = getenv("PREFIX");                       /* Termux has no /tmp: its temporary folder is $PREFIX/tmp */
        snprintf(alt, sizeof alt, "%s/tmp", prefix ? prefix : "");
        tmpdir = access("/tmp", W_OK) == 0 ? "/tmp" : (prefix && access(alt, W_OK) == 0 ? alt : ".");
    }
    snprintf(dir, sizeof dir, "%.4000s/caelix-build-XXXXXX", tmpdir);
    if (!mkdtemp(dir)) { perror("caelix build: cannot create a temporary directory"); return 70; }
    char cpath[4300];
    snprintf(cpath, sizeof cpath, "%s/program.c", dir);
    FILE *cf = fopen(cpath, "wb");
    if (!cf) { perror("caelix build: cannot write the generated C file"); return 70; }
    cgen_c(ir, cf);
    fclose(cf);

    const char *cc = getenv("CC");
    if (!cc || !*cc) cc = "cc";
    const char *extra = getenv("CAELIX_CFLAGS");
    Buf cmd = {0};
    bs(&cmd, cc);
    bs(&cmd, " -std=c11 -O2 -w ");
    if (extra) { bs(&cmd, extra); bs(&cmd, " "); }
    bs(&cmd, "-I"); shq(&cmd, inc);
    bs(&cmd, " "); shq(&cmd, cpath);
    bs(&cmd, " "); shq(&cmd, lib);
#ifdef CAELIX_LINK_LIBS
    bs(&cmd, " " CAELIX_LINK_LIBS);
#else
    bs(&cmd, " -lm");
#endif
    bs(&cmd, " -o "); shq(&cmd, outname);
    int rc = system(cmd.p);
    if (keep_c) {
        fprintf(stderr, "caelix build: generated C kept in %s\n", cpath);
    } else {
        unlink(cpath);
        rmdir(dir);
    }
    if (rc != 0) {
        fprintf(stderr, "caelix build: the C compiler failed (command: %s)\n", cmd.p);
        return 70;
    }
    return 0;
}
