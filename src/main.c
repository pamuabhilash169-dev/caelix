#define _POSIX_C_SOURCE 200809L
#include "ir.h"
#include <unistd.h>

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096, len = 0, r;
    char *buf = vy_malloc(cap);
    while ((r = fread(buf + len, 1, cap - len - 1, f)) > 0) {
        len += r;
        if (len + 1 >= cap) { cap *= 2; buf = vy_realloc(buf, cap); }
    }
    fclose(f);
    buf[len] = 0;
    return buf;
}

static void usage(FILE *out) {
    fputs("Caelix " CAELIX_VERSION "\n"
          "usage: caelix <file.clx>     run a script\n"
          "       caelix                start the REPL (or read a script from a pipe)\n"
          "       caelix -i             force the REPL\n"
          "options (before the file name):\n"
          "       -u, --unbuffered     flush output immediately (for programs that drive caelix through pipes)\n"
          "       -p, --prompts        print the >>> and ... prompts even when input is not a terminal\n"
          "       caelix dev_ops -tree_walk_int <file.clx>   run on the AST tree-walking backend (kept as an independent engine)\n"
          "       caelix build <file.clx> [-o program]   compile to a native executable (C backend if there is a compiler, else --native)\n"
          "       caelix --tokens <file.clx>   print the token stream;  caelix --ast <file.clx>   print the syntax tree (stable formats, see docs/SELFHOST.md)\n"
          "       caelix --highlight <file.clx>   print the file with syntax colors (NO_COLOR=1 disables)\n"
          "       caelix --version | --help\n", out);
}

static int caelix_main(int argc, char **argv) {
    vy_exe_dir = vy_find_exe_dir(argv[0]);
    int bundled = vy_native_run(argc, argv);     /* a program built with `caelix build --native`? */
    if (bundled >= 0) return bundled;
    /* leading options, accepted in any order */
    while (argc > 1 && argv[1][0] == '-') {
        if (!strcmp(argv[1], "-u") || !strcmp(argv[1], "--unbuffered")) setvbuf(stdout, NULL, _IONBF, 0);
        else if (!strcmp(argv[1], "-p") || !strcmp(argv[1], "--prompts")) vy_show_prompts = true;
        else break;
        argv[1] = argv[0];           /* drop the option: shift the program name up */
        argv++;
        argc--;
    }
    if (argc < 2 || !strcmp(argv[1], "-i") || !strcmp(argv[1], "--repl")) {
        interp_init(".");
        interp_repl(isatty(0) != 0);
        return 0;
    }
    if (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) { usage(stdout); return 0; }
    if (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-v")) { puts("Caelix " CAELIX_VERSION); return 0; }

    if (!strcmp(argv[1], "build")) return vy_build_main(argc - 1, argv + 1);

    /* caelix dev_ops -tree_walk_int file.clx [args]: the AST tree-walking backend, kept as an independent engine.
     * Also with no file: an interactive session on that backend. The default (`caelix file.clx`) runs the IR VM. */
    bool tree_walk = false;
    if (!strcmp(argv[1], "dev_ops")) {
        if (argc < 3 || strcmp(argv[2], "-tree_walk_int")) {
            fprintf(stderr, "usage: caelix dev_ops -tree_walk_int [file.clx] [args...]\n  runs a program (or an interactive session) on the AST tree-walking backend\n");
            return 64;
        }
        tree_walk = true;
        vy_use_ast_engine = true;
        argv += 2; argc -= 2;                      /* from here on: as if invoked as `caelix file.clx` */
        if (argc < 2) { interp_init("."); interp_repl(isatty(0) != 0); return 0; }
    }

    if (!strcmp(argv[1], "--tokens") || !strcmp(argv[1], "--ast")) {      /* stable dumps for checking a Caelix-written front end */
        if (argc < 3) { fprintf(stderr, "usage: caelix %s <file.clx>\n", argv[1]); return 64; }
        char *dsrc = read_file(argv[2]);
        if (!dsrc) { fprintf(stderr, "caelix: cannot open '%s'\n", argv[2]); return 66; }
        vy_register_source(argv[2], dsrc);
        if (!strcmp(argv[1], "--tokens")) vy_dump_tokens(dsrc, argv[2], stdout);
        else vy_dump_ast(parse_source(dsrc, argv[2], 1), stdout);
        return 0;
    }

    if (!strcmp(argv[1], "--highlight")) {
        if (argc < 3) { fputs("usage: caelix --highlight <file.clx>\n", stderr); return 64; }
        char *hs = read_file(argv[2]);
        if (!hs) { fprintf(stderr, "caelix: cannot open '%s'\n", argv[2]); return 66; }
        hl_print_source(hs, stdout);
        return 0;
    }

    char *src = read_file(argv[1]);
    if (!src) {
        fprintf(stderr, "caelix: cannot open '%s'\n", argv[1]);
        return 66;
    }
    vy_script_argc = argc - 2;
    vy_script_argv = argv + 2;
    vy_current_file = argv[1];
    vy_register_source(argv[1], src);
    Node *prog = parse_source(src, argv[1], 1);
    interp_init(argv[1]);
    if (tree_walk) return interp_run(prog);                      /* AST tree-walking backend */
    return vm_run_main(prog, argv[1], src);                      /* default: lower to IR, run on the IR VM */
}

typedef struct { int argc; char **argv; } MainArgs;
static int main_thunk(void *p) { MainArgs *m = p; return caelix_main(m->argc, m->argv); }

int main(int argc, char **argv) {
    MainArgs m = { argc, argv };
    return vy_run_big_stack(main_thunk, &m);       /* a large stack lets system.set_depth raise the recursion limit */
}
