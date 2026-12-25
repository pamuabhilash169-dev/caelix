/*
 * native.c: loads the programs made by `caelix build --native` (compiler/native.clx).
 * Such an executable is a copy of `caelix` followed by a payload: the sources, the machine code of every IR
 * function, then a trailer (payload length as u32, "CLXNAT2\n"). At start the sources are lowered to the same IR
 * the compiler saw (parse + lower_c are deterministic), the machine code is mapped executable and attached to the
 * functions, and the program runs. The code calls one runtime step per instruction (vm.c).
 */
#define _DEFAULT_SOURCE
#include "ir.h"
#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>

#if defined(__x86_64__) && !defined(__CYGWIN__)     /* Windows passes arguments differently */
#define ARCH_ID 1u
#elif defined(__aarch64__)
#define ARCH_ID 2u
#elif defined(__arm__) && __ARM_ARCH >= 7
#define ARCH_ID 3u
#else
#define ARCH_ID 0u
#endif

/* compiler/native.clx reads and writes these directly in its inline code */
#if ARCH_ID
_Static_assert(sizeof(Value) == 16 && offsetof(Value, as) == 8, "native.clx expects 16-byte Values");
_Static_assert(V_BOOL == 1 && V_INT == 2 && V_UNSET == 11, "native.clx expects these type tags");
_Static_assert(offsetof(Env, parent) == 0 && offsetof(Env, vals) == 5 * sizeof(void *), "native.clx expects this Env layout");
#endif

void vy_register_ir_module(const char *name, const char *path, const char *src, const void *irfn, const VycFrame *frame);

typedef struct { const unsigned char *p, *end; } Rd;
static void bad(void) { fputs("caelix: this native program is damaged or does not match its runtime\n", stderr); exit(70); }
static uint32_t u32(Rd *r) {
    if (r->end - r->p < 4) bad();
    uint32_t v = (uint32_t)r->p[0] | (uint32_t)r->p[1] << 8 | (uint32_t)r->p[2] << 16 | (uint32_t)r->p[3] << 24;
    r->p += 4;
    return v;
}
static char *str(Rd *r) {
    uint32_t n = u32(r);
    if ((size_t)(r->end - r->p) < n) bad();
    char *s = vy_strndup((const char *)r->p, n);
    r->p += n;
    return s;
}

/* the payload appended to this executable, or NULL */
static unsigned char *read_payload(size_t *len) {
    FILE *f = fopen("/proc/self/exe", "rb");
    if (!f) return NULL;
    unsigned char t[12], *buf = NULL;
    if (!fseek(f, -12L, SEEK_END) && fread(t, 1, 12, f) == 12 && !memcmp(t + 4, "CLXNAT2\n", 8)) {
        size_t n = (size_t)t[0] | (size_t)t[1] << 8 | (size_t)t[2] << 16 | (size_t)t[3] << 24;
        buf = vy_malloc(n ? n : 1);
        if (fseek(f, -(long)(n + 12), SEEK_END) || fread(buf, 1, n, f) != n) { free(buf); buf = NULL; }
        *len = n;
    }
    fclose(f);
    return buf;
}

typedef struct { Rd r; int argc; char **argv; } Job;

static int run_payload(void *p) {
    Job *j = p;
    Rd *r = &j->r;
    if (u32(r) != ARCH_ID || !ARCH_ID) { fputs("caelix: this native program was built for another processor\n", stderr); return 70; }
    char *file = str(r), *src = str(r);
    int nmods = (int)u32(r);
    if (nmods < 0 || nmods > 64) bad();
    const char *names[64], *paths[64], *srcs[64];
    Node *progs[64];
    for (int i = 0; i < nmods; i++) { names[i] = str(r); paths[i] = str(r); srcs[i] = str(r); }

    vy_script_argc = j->argc - 1;
    vy_script_argv = j->argv + 1;
    vy_current_file = file;
    vy_register_source(file, src);
    Node *prog = parse_source(src, file, 1);
    for (int i = 0; i < nmods; i++) progs[i] = parse_source(srcs[i], paths[i], 1);
    interp_init(file);
    IrProgram *P = ir_lower(prog, file, src, nmods, progs, names, paths, srcs);

    int nfns = (int)u32(r);
    if (nfns != P->nfns) bad();
    uint32_t *offs = vy_malloc((size_t)(nfns ? nfns : 1) * sizeof *offs);
    for (int i = 0; i < nfns; i++) {
        if ((int)u32(r) != P->fns[i]->ncode) bad();
        offs[i] = u32(r);
    }
    uint32_t size = u32(r);
    if (!size || (size_t)(r->end - r->p) < size) bad();
    char *code = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code == MAP_FAILED) { perror("caelix: mmap"); return 70; }
    memcpy(code, r->p, size);
    if (mprotect(code, size, PROT_READ | PROT_EXEC)) { perror("caelix: cannot make the program executable"); return 70; }
    __builtin___clear_cache(code, code + size);
    for (int i = 0; i < nfns; i++) {
        if (offs[i] >= size) bad();
        P->fns[i]->native = (void (*)(VmFrame *))(uintptr_t)(code + offs[i]);
    }

    vm_load_program(P);
    for (int i = 0; i < nmods; i++) {
        IrFunc *fn = P->fns[P->mods[i].fn];
        vy_register_ir_module(names[i], paths[i], srcs[i], fn, &fn->frame->rtf);
    }
    vm_run_ir(P);
    return 0;
}

int vy_native_run(int argc, char **argv) {
    size_t n = 0;
    unsigned char *buf = read_payload(&n);
    if (!buf) return -1;
    Job j = { { buf, buf + n }, argc, argv };
    return run_payload(&j);             /* already on the big stack made by main() */
}
