/* network module: TCP client/server sockets, handled as small Int handles.
 * Text only: received data containing NUL bytes is truncated at the NUL. */
#define _POSIX_C_SOURCE 200809L
#include "caelix.h"
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <errno.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define MAX_HANDLES 256
static int slots[MAX_HANDLES];   /* fd + 1, or 0 when unused */

static long long new_handle(int fd, int line) {
    for (int i = 1; i < MAX_HANDLES; i++)
        if (!slots[i]) { slots[i] = fd + 1; return i; }
    close(fd);
    rt_error(line, "network: too many open sockets (limit %d); close some with network.close", MAX_HANDLES - 1);
}

static int get_fd(Value h, int line) {
    if (h.t != V_INT || h.as.i < 1 || h.as.i >= MAX_HANDLES || !slots[h.as.i])
        rt_error(line, "network: invalid or closed socket handle");
    return slots[h.as.i] - 1;
}

static const char *str_arg(Value v, const char *what, int line) {
    if (v.t != V_STR) rt_error(line, "network: %s must be a String but got %s", what, type_name(v));
    return v.as.s;
}

static int port_arg(Value v, int line) {
    if (v.t != V_INT || v.as.i < 0 || v.as.i > 65535) rt_error(line, "network: port must be an Int from 0 to 65535");
    return (int)v.as.i;
}

static void set_timeout(int fd, double secs) {
    struct timeval tv;
    tv.tv_sec = (time_t)secs;
    tv.tv_usec = (suseconds_t)((secs - (double)(time_t)secs) * 1e6);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

static double secs_arg(Value v, const char *fn, int line) {
    double s = v.t == V_INT ? (double)v.as.i : v.t == V_FLOAT ? v.as.f : -1;
    if (s < 0) rt_error(line, "network.%s: timeout must be a non-negative number of seconds", fn);
    return s;
}

static Value n_connect(Value *a, int n, int line) {
    const char *host = str_arg(a[0], "host", line);
    int port = port_arg(a[1], line);
    double timeout = n > 2 ? secs_arg(a[2], "connect", line) : 15.0;
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    int gai = getaddrinfo(host, ps, &hints, &res);
    if (gai) rt_error(line, "network: cannot resolve '%s': %s", host, gai_strerror(gai));
    int fd = -1, err = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) { err = errno; continue; }
        set_timeout(fd, timeout);
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        err = errno;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) rt_error(line, "network: cannot connect to %s:%d: %s", host, port, strerror(err));
    return v_int(new_handle(fd, line));
}

static Value n_listen(Value *a, int n, int line) {
    int port = port_arg(a[0], line);
    const char *host = n > 1 ? str_arg(a[1], "host", line) : "0.0.0.0";
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    int gai = getaddrinfo(host, ps, &hints, &res);
    if (gai) rt_error(line, "network: cannot resolve '%s': %s", host, gai_strerror(gai));
    int fd = -1, err = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) { err = errno; continue; }
        int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        if (bind(fd, ai->ai_addr, ai->ai_addrlen) == 0 && listen(fd, 16) == 0) break;
        err = errno;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) rt_error(line, "network: cannot listen on %s:%d: %s", host, port, strerror(err));
    return v_int(new_handle(fd, line));
}

static Value n_accept(Value *a, int n, int line) {
    (void)n;
    int fd = get_fd(a[0], line);
    int c;
    fflush(stdout);                 /* show what was printed before waiting, also into a pipe or file */
    for (;;) {
        c = accept(fd, NULL, NULL);
        if (c >= 0) break;
        if (errno == EINTR) continue;
        rt_error(line, "network.accept: %s", (errno == EAGAIN || errno == EWOULDBLOCK) ? "timed out" : strerror(errno));
    }
    return v_int(new_handle(c, line));
}

static Value n_port(Value *a, int n, int line) {
    (void)n;
    int fd = get_fd(a[0], line);
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    if (getsockname(fd, (struct sockaddr *)&ss, &sl) != 0) rt_error(line, "network.port: %s", strerror(errno));
    if (ss.ss_family == AF_INET) return v_int(ntohs(((struct sockaddr_in *)&ss)->sin_port));
    if (ss.ss_family == AF_INET6) return v_int(ntohs(((struct sockaddr_in6 *)&ss)->sin6_port));
    rt_error(line, "network.port: unsupported socket type");
}

static Value n_send(Value *a, int n, int line) {
    (void)n;
    int fd = get_fd(a[0], line);
    const char *data = str_arg(a[1], "data", line);
    size_t len = strlen(data), sent = 0;
    while (sent < len) {
        ssize_t w = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EINTR) continue;
            rt_error(line, "network.send: %s", (errno == EAGAIN || errno == EWOULDBLOCK) ? "timed out" : strerror(errno));
        }
        sent += (size_t)w;
    }
    return v_int((long long)sent);
}

static Value n_recv(Value *a, int n, int line) {
    int fd = get_fd(a[0], line);
    long long max = 4096;
    if (n > 1) {
        if (a[1].t != V_INT || a[1].as.i < 1 || a[1].as.i > 1048576) rt_error(line, "network.recv: max must be an Int from 1 to 1048576");
        max = a[1].as.i;
    }
    char *buf = vy_malloc((size_t)max + 1);
    ssize_t r;
    for (;;) {
        r = recv(fd, buf, (size_t)max, 0);
        if (r >= 0) break;
        if (errno == EINTR) continue;
        free(buf);
        rt_error(line, "network.recv: %s", (errno == EAGAIN || errno == EWOULDBLOCK) ? "timed out" : strerror(errno));
    }
    if (r == 0) { free(buf); return v_null(); }
    buf[r] = 0;
    return v_str(buf);
}

static Value n_recv_line(Value *a, int n, int line) {
    (void)n;
    int fd = get_fd(a[0], line);
    size_t cap = 128, len = 0;
    char *buf = vy_malloc(cap);
    for (;;) {
        char c;
        ssize_t r = recv(fd, &c, 1, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf);
            rt_error(line, "network.recv_line: %s", (errno == EAGAIN || errno == EWOULDBLOCK) ? "timed out" : strerror(errno));
        }
        if (r == 0) {
            if (len == 0) { free(buf); return v_null(); }
            break;
        }
        if (c == '\n') break;
        if (len + 2 > cap) {
            if (cap >= 1048576) { free(buf); rt_error(line, "network.recv_line: line longer than 1 MB"); }
            cap *= 2;
            buf = vy_realloc(buf, cap);
        }
        buf[len++] = c;
    }
    if (len && buf[len - 1] == '\r') len--;
    buf[len] = 0;
    return v_str(buf);
}

static Value n_close(Value *a, int n, int line) {
    (void)n;
    int fd = get_fd(a[0], line);
    slots[a[0].as.i] = 0;
    close(fd);
    return v_null();
}

static Value n_timeout(Value *a, int n, int line) {
    (void)n;
    set_timeout(get_fd(a[0], line), secs_arg(a[1], "timeout", line));
    return v_null();
}

static Value n_resolve(Value *a, int n, int line) {
    (void)n;
    const char *host = str_arg(a[0], "host", line);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    int gai = getaddrinfo(host, NULL, &hints, &res);
    if (gai) rt_error(line, "network: cannot resolve '%s': %s", host, gai_strerror(gai));
    char ip[INET6_ADDRSTRLEN] = "";
    if (res->ai_family == AF_INET) inet_ntop(AF_INET, &((struct sockaddr_in *)res->ai_addr)->sin_addr, ip, sizeof ip);
    else inet_ntop(AF_INET6, &((struct sockaddr_in6 *)res->ai_addr)->sin6_addr, ip, sizeof ip);
    freeaddrinfo(res);
    return v_str(vy_strdup(ip));
}

static Value n_hostname(Value *a, int n, int line) {
    (void)a; (void)n;
    char buf[256];
    if (gethostname(buf, sizeof buf) != 0) rt_error(line, "network.hostname: %s", strerror(errno));
    buf[sizeof buf - 1] = 0;
    return v_str(vy_strdup(buf));
}

static const Native net_fns[] = {
    {"connect", 2, 3, n_connect}, {"listen", 1, 2, n_listen}, {"accept", 1, 1, n_accept},
    {"port", 1, 1, n_port}, {"send", 2, 2, n_send}, {"recv", 1, 2, n_recv},
    {"recv_line", 1, 1, n_recv_line}, {"close", 1, 1, n_close}, {"timeout", 2, 2, n_timeout},
    {"resolve", 1, 1, n_resolve}, {"hostname", 0, 0, n_hostname},
};

Value network_module(void) {
    Map *m = map_new();
    Value res = v_map(m);
    for (size_t i = 0; i < sizeof net_fns / sizeof net_fns[0]; i++) {
        Value v = {V_NATIVE, {0}};
        v.as.native = &net_fns[i];
        map_set(m, net_fns[i].name, v);
    }
    return res;
}
