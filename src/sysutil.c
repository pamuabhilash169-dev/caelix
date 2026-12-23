/* realpath() is POSIX.1-2008 but glibc only declares it under _XOPEN_SOURCE >= 500 / _DEFAULT_SOURCE, not for
 * _POSIX_C_SOURCE alone. (Android's bionic declares it unconditionally, and Ubuntu's gcc at -O2 hides the problem through
 * its fortify headers, so it only broke on other Linux toolchains.) _XOPEN_SOURCE 700 implies POSIX.1-2008. */
#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L
#include "caelix.h"
#include <unistd.h>
#include <limits.h>
#include <stdint.h>
#include <pthread.h>
#include <sys/resource.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

char *vy_exe_dir = NULL;
bool vy_show_prompts = false;

/* Directory holding the running binary, so an installed copy finds its stdlib wherever it was installed
 * (a pip/venv install, a custom PREFIX, ...). */
char *vy_find_exe_dir(const char *argv0) {
    char buf[PATH_MAX + 1];
    char real[PATH_MAX + 1];
    ssize_t n = -1;
#if defined(__linux__)
    n = readlink("/proc/self/exe", buf, PATH_MAX);
#elif defined(__APPLE__)
    uint32_t sz = (uint32_t)PATH_MAX;
    if (_NSGetExecutablePath(buf, &sz) == 0) n = (ssize_t)strlen(buf);
#endif
    if (n > 0) {
        buf[n] = 0;
    } else if (argv0 && strchr(argv0, '/')) {
        if (!realpath(argv0, buf)) return NULL;
    } else {
        return NULL;
    }
    if (realpath(buf, real)) snprintf(buf, sizeof buf, "%s", real);
    char *slash = strrchr(buf, '/');
    if (!slash) return NULL;
    if (slash == buf) return vy_strdup("/");
    *slash = 0;
    return vy_strdup(buf);
}

/* Runs fn(arg) on a thread with a large stack so the recursion limit can be raised (system.set_depth).
 * Falls back to the normal stack when the system refuses (then the limit stays at 2000). */
char *vy_stack_base = NULL;
size_t vy_stack_limit = 0, vy_stack_total = 0;
#define STACK_MARGIN ((size_t)512 * 1024)       /* left free for natives (printing deep values, sorting ...) */
typedef struct { int (*fn)(void *); void *arg; int ret; size_t size; } BigStackJob;
static void *big_stack_main(void *p) {
    BigStackJob *j = p;
    char top;
    vy_stack_base = &top;
    vy_stack_limit = j->size - STACK_MARGIN;
    vy_stack_total = j->size;
    j->ret = j->fn(j->arg);
    return NULL;
}
int vy_run_big_stack(int (*fn)(void *), void *arg) {
    static const size_t sizes[] = { (size_t)1 << 30, (size_t)1 << 28, (size_t)1 << 26 };
    static const int ceilings[] = { 1000000, 250000, 60000 };     /* depth the stack can carry (about 1 KB per call, measured with margin) */
    for (int i = 0; i < 3; i++) {
        pthread_attr_t at;
        pthread_t th;
        BigStackJob job = { fn, arg, 0, sizes[i] };
        if (pthread_attr_init(&at) != 0) break;
        if (pthread_attr_setstacksize(&at, sizes[i]) != 0) { pthread_attr_destroy(&at); continue; }
        vy_depth_ceiling = ceilings[i];
        if (pthread_create(&th, &at, big_stack_main, &job) != 0) { pthread_attr_destroy(&at); continue; }
        pthread_attr_destroy(&at);
        pthread_join(th, NULL);
        return job.ret;
    }
    vy_depth_ceiling = 2000;
    char top;
    struct rlimit rl;
    size_t have = (size_t)8 << 20;
    if (getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur > 0) have = (size_t)rl.rlim_cur;
    vy_stack_base = &top;
    vy_stack_limit = have > 2 * STACK_MARGIN ? have - STACK_MARGIN : have / 2;
    vy_stack_total = have;
    return fn(arg);
}
