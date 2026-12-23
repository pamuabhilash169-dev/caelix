/* http module: HTTP/1.0 client over POSIX sockets, with HTTPS when built with OpenSSL (make detects it).
 * HTTPS verifies the server certificate and host name (TLS 1.2 or newer, SNI). No redirects, no cookies.
 * Response bodies are C strings, so a body containing NUL bytes is truncated. */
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
#include <ctype.h>

#ifdef CAELIX_TLS
#include <dirent.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define MAX_RESPONSE (64u * 1024u * 1024u)
#define TIMEOUT_SECS 15

typedef struct {
    int fd;
    bool tls;
#ifdef CAELIX_TLS
    SSL_CTX *ctx;
    SSL *ssl;
#endif
} Conn;

static char tls_msg[256];   /* last TLS problem, for error messages */

static void conn_close(Conn *c) {
#ifdef CAELIX_TLS
    if (c->ssl) { SSL_shutdown(c->ssl); SSL_free(c->ssl); c->ssl = NULL; }
    if (c->ctx) { SSL_CTX_free(c->ctx); c->ctx = NULL; }
#endif
    if (c->fd >= 0) { close(c->fd); c->fd = -1; }
}

#ifdef CAELIX_TLS
/* A bundled (static) OpenSSL does not know where this system keeps its certificates, so look in the usual places
 * too. Skipped when the user chose with SSL_CERT_FILE / SSL_CERT_DIR. */
static void load_system_certificates(SSL_CTX *ctx) {
    if (getenv("SSL_CERT_FILE") || getenv("SSL_CERT_DIR")) return;
    const char *files[] = { "/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/cert.pem" };
    for (size_t i = 0; i < sizeof files / sizeof *files; i++)
        if (SSL_CTX_load_verify_locations(ctx, files[i], NULL) == 1) return;
    const char *prefix = getenv("PREFIX");                                   /* Termux */
    char path[4096];
    if (prefix) {
        snprintf(path, sizeof path, "%s/etc/tls/cert.pem", prefix);
        if (SSL_CTX_load_verify_locations(ctx, path, NULL) == 1) return;
    }
    /* Android's own store: one certificate per file, named in a way newer OpenSSL does not search by itself */
    DIR *d = opendir("/system/etc/security/cacerts");
    if (!d) return;
    for (struct dirent *e; (e = readdir(d)) != NULL; ) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "/system/etc/security/cacerts/%s", e->d_name);
        SSL_CTX_load_verify_locations(ctx, path, NULL);
    }
    closedir(d);
    ERR_clear_error();
}
#endif

#ifdef CAELIX_TLS
static void tls_handshake(Conn *c, const char *host, int line) {
    ERR_clear_error();
    c->ctx = SSL_CTX_new(TLS_client_method());
    if (!c->ctx) { conn_close(c); rt_error(line, "http: cannot create a TLS context"); }
    SSL_CTX_set_min_proto_version(c->ctx, TLS1_2_VERSION);
    SSL_CTX_set_default_verify_paths(c->ctx);          /* honors SSL_CERT_FILE / SSL_CERT_DIR */
    load_system_certificates(c->ctx);
    SSL_CTX_set_verify(c->ctx, SSL_VERIFY_PEER, NULL);
#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF
    SSL_CTX_set_options(c->ctx, SSL_OP_IGNORE_UNEXPECTED_EOF);
#endif
    c->ssl = SSL_new(c->ctx);
    if (!c->ssl) { conn_close(c); rt_error(line, "http: cannot create a TLS session"); }
    SSL_set_fd(c->ssl, c->fd);

    unsigned char addr[sizeof(struct in6_addr)];
    bool is_ip = inet_pton(AF_INET, host, addr) == 1 || inet_pton(AF_INET6, host, addr) == 1;
    if (is_ip) {
        X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(c->ssl), host);
    } else {
        SSL_set_tlsext_host_name(c->ssl, host);        /* SNI */
        SSL_set1_host(c->ssl, host);                   /* certificate must match this name */
    }

    if (SSL_connect(c->ssl) != 1) {
        long vr = SSL_get_verify_result(c->ssl);
        unsigned long e = ERR_get_error();
        char detail[200] = "";
        if (e) ERR_error_string_n(e, detail, sizeof detail);
        bool timed_out = (errno == EAGAIN || errno == EWOULDBLOCK) && !e;
        conn_close(c);
        if (vr != 0)
            rt_error(line, "http: the TLS certificate for '%s' was rejected: %s "
                           "(to trust a private certificate authority, set SSL_CERT_FILE to its PEM file)",
                     host, X509_verify_cert_error_string(vr));
        if (timed_out) rt_error(line, "http: TLS handshake with '%s' timed out", host);
        rt_error(line, "http: TLS handshake with '%s' failed%s%s", host, *detail ? ": " : "", detail);
    }
}
#endif

static void conn_send_all(Conn *c, const char *data, size_t len, int line, const char *host) {
    while (len) {
        ssize_t n;
#ifdef CAELIX_TLS
        if (c->tls) {
            n = SSL_write(c->ssl, data, len > (1u << 30) ? (int)(1u << 30) : (int)len);
            if (n <= 0) {
                int err = SSL_get_error(c->ssl, (int)n);
                bool timed_out = (err == SSL_ERROR_SYSCALL) && (errno == EAGAIN || errno == EWOULDBLOCK);
                conn_close(c);
                rt_error(line, "http: failed to send request to %s over TLS%s", host, timed_out ? ": timed out" : "");
            }
        } else
#endif
        {
            n = send(c->fd, data, len, MSG_NOSIGNAL);
            if (n < 0) {
                if (errno == EINTR) continue;
                int e = errno;
                conn_close(c);
                rt_error(line, "http: failed to send request to %s: %s", host, strerror(e));
            }
        }
        data += n;
        len -= (size_t)n;
    }
}

/* returns bytes read, 0 at end of data, -1 on error (errno == EAGAIN means timeout; tls_msg may explain) */
static ssize_t conn_recv(Conn *c, char *buf, size_t n) {
#ifdef CAELIX_TLS
    if (c->tls) {
        int want = n > (1u << 30) ? (int)(1u << 30) : (int)n;
        ERR_clear_error();
        int r = SSL_read(c->ssl, buf, want);
        if (r > 0) return r;
        int err = SSL_get_error(c->ssl, r);
        if (err == SSL_ERROR_ZERO_RETURN) return 0;
        if (err == SSL_ERROR_SYSCALL) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return -1;
            if (ERR_peek_error() == 0) return 0;          /* peer closed without close_notify */
        }
        unsigned long e = ERR_get_error();
        if (e) ERR_error_string_n(e, tls_msg, sizeof tls_msg); else snprintf(tls_msg, sizeof tls_msg, "TLS read error");
        errno = EPROTO;
        return -1;
    }
#endif
    for (;;) {
        ssize_t r = recv(c->fd, buf, n, 0);
        if (r < 0 && errno == EINTR) continue;
        return r;
    }
}

static char *decode_chunked(const char *s, size_t len, size_t *out_len) {
    char *out = vy_malloc(len + 1);
    size_t o = 0, i = 0;
    while (i < len) {
        char *end;
        unsigned long sz = strtoul(s + i, &end, 16);
        if (end == s + i) break;
        while (end < s + len && *end != '\n') end++;
        if (end >= s + len) break;
        i = (size_t)(end - s) + 1;
        if (sz == 0) break;
        if (sz > len - i) sz = len - i;
        memcpy(out + o, s + i, sz);
        o += sz;
        i += sz;
        while (i < len && (s[i] == '\r' || s[i] == '\n')) { if (s[i] == '\n') { i++; break; } i++; }
    }
    out[o] = 0;
    *out_len = o;
    return out;
}

static Value do_request(const char *method, const char *url, const char *body, const char *ctype, int line) {
    bool https = !strncmp(url, "https://", 8);
    if (!https && strncmp(url, "http://", 7))
        rt_error(line, "http: URL must start with http:// or https:// (got \"%s\")", url);
#ifndef CAELIX_TLS
    if (https)
        rt_error(line, "http: https:// needs TLS support, but this build of Caelix has none "
                       "(install OpenSSL, e.g. Termux: pkg install openssl, then: make clean && make)");
#endif

    const char *p = url + (https ? 8 : 7);
    char *host;
    const char *after;
    if (*p == '[') {
        const char *close_br = strchr(p, ']');
        if (!close_br) rt_error(line, "http: malformed IPv6 host in URL");
        host = vy_strndup(p + 1, (size_t)(close_br - p - 1));
        after = close_br + 1;
    } else {
        size_t hl = strcspn(p, ":/?");
        host = vy_strndup(p, hl);
        after = p + hl;
    }
    if (!*host) rt_error(line, "http: URL has no host");
    const char *default_port = https ? "443" : "80";
    char port[16];
    snprintf(port, sizeof port, "%s", default_port);
    if (*after == ':') {
        size_t pl = strcspn(after + 1, "/?");
        if (pl == 0 || pl >= sizeof port) rt_error(line, "http: invalid port in URL");
        memcpy(port, after + 1, pl);
        port[pl] = 0;
        after += 1 + pl;
    }
    char *path = (*after == '/') ? vy_strdup(after) : vy_format("/%s", after);

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    int gai = getaddrinfo(host, port, &hints, &res);
    if (gai != 0) rt_error(line, "http: cannot resolve host '%s': %s", host, gai_strerror(gai));

    Conn conn;
    memset(&conn, 0, sizeof conn);
    conn.fd = -1;
    int last_errno = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) { last_errno = errno; continue; }
        struct timeval tv = { TIMEOUT_SECS, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) { conn.fd = fd; break; }
        last_errno = errno;
        close(fd);
    }
    freeaddrinfo(res);
    if (conn.fd < 0) rt_error(line, "http: cannot connect to %s:%s: %s", host, port, strerror(last_errno));
    conn.tls = https;
#ifdef CAELIX_TLS
    if (https) tls_handshake(&conn, host, line);
#endif

    bool default_p = !strcmp(port, default_port);
    size_t blen = body ? strlen(body) : 0;
    char *req = vy_format("%s %s HTTP/1.0\r\nHost: %s%s%s\r\nUser-Agent: Caelix/%s\r\nAccept: */*\r\nConnection: close\r\n",
                          method, path, host, default_p ? "" : ":", default_p ? "" : port, CAELIX_VERSION);
    conn_send_all(&conn, req, strlen(req), line, host);
    free(req);
    if (body) {
        char *h = vy_format("Content-Type: %s\r\nContent-Length: %zu\r\n", ctype ? ctype : "text/plain", blen);
        conn_send_all(&conn, h, strlen(h), line, host);
        free(h);
    }
    conn_send_all(&conn, "\r\n", 2, line, host);
    if (blen) conn_send_all(&conn, body, blen, line, host);

    size_t cap = 8192, len = 0;
    char *buf = vy_malloc(cap);
    for (;;) {
        if (len + 4096 > cap) {
            if (cap >= MAX_RESPONSE) { conn_close(&conn); rt_error(line, "http: response larger than %u MB", MAX_RESPONSE >> 20); }
            cap *= 2;
            buf = vy_realloc(buf, cap);
        }
        tls_msg[0] = 0;
        ssize_t n = conn_recv(&conn, buf + len, cap - len - 1);
        if (n < 0) {
            bool timed_out = errno == EAGAIN || errno == EWOULDBLOCK;
            int e = errno;
            conn_close(&conn);
            rt_error(line, "http: error reading response from %s: %s", host,
                     timed_out ? "timed out" : *tls_msg ? tls_msg : strerror(e));
        }
        if (n == 0) break;
        len += (size_t)n;
    }
    conn_close(&conn);
    buf[len] = 0;

    char *sep = strstr(buf, "\r\n\r\n");
    size_t head_len, skip;
    if (sep) { head_len = (size_t)(sep - buf); skip = 4; }
    else if ((sep = strstr(buf, "\n\n"))) { head_len = (size_t)(sep - buf); skip = 2; }
    else rt_error(line, "http: malformed response from %s (no header terminator)", host);

    if (strncmp(buf, "HTTP/", 5) != 0) rt_error(line, "http: malformed response from %s (bad status line)", host);
    const char *sp = strchr(buf, ' ');
    if (!sp) rt_error(line, "http: malformed status line from %s", host);
    long status = strtol(sp + 1, NULL, 10);

    Map *headers = map_new();
    Map *result = map_new();
    int rt = root_top();
    root_push(v_map(result));
    root_push(v_map(headers));
    bool chunked = false;
    long long content_length = -1;
    const char *ln = strchr(buf, '\n');
    while (ln && (size_t)(ln - buf) < head_len) {
        ln++;
        const char *eol = strchr(ln, '\n');
        size_t ll = eol ? (size_t)(eol - ln) : strlen(ln);
        if (ln - buf >= (long)head_len + 1) break;
        while (ll && (ln[ll - 1] == '\r')) ll--;
        const char *colon = memchr(ln, ':', ll);
        if (colon) {
            char *k = vy_strndup(ln, (size_t)(colon - ln));
            for (char *c = k; *c; c++) *c = (char)tolower((unsigned char)*c);
            const char *v = colon + 1;
            while (v < ln + ll && (*v == ' ' || *v == '\t')) v++;
            char *val = vy_strndup(v, (size_t)(ln + ll - v));
            if (!strcmp(k, "transfer-encoding") && strstr(val, "chunked")) chunked = true;
            if (!strcmp(k, "content-length")) content_length = strtoll(val, NULL, 10);
            map_set(headers, k, v_str(val));
            free(k);
        }
        ln = eol;
    }

    const char *bstart = buf + head_len + skip;
    size_t bl = len - head_len - skip;
    if (!chunked && content_length >= 0 && strcmp(method, "HEAD") != 0 && (long long)bl < content_length) {
        char *msg = vy_format("http: the response from %s was cut off (got %zu of %lld bytes)", host, bl, content_length);
        root_restore(rt);
        free(buf);
        rt_error(line, "%s", msg);
    }
    char *bodystr;
    if (chunked) { size_t dl; bodystr = decode_chunked(bstart, bl, &dl); }
    else bodystr = vy_strndup(bstart, bl);

    map_set(result, "status", v_int(status));
    map_set(result, "body", v_str(bodystr));
    map_set(result, "headers", v_map(headers));
    root_restore(rt);
    free(buf); free(host); free(path);
    return v_map(result);
}

static const char *str_arg(Value v, const char *what, int line) {
    if (v.t != V_STR) rt_error(line, "http: %s must be a String but got %s", what, type_name(v));
    return v.as.s;
}

static Value h_get(Value *a, int n, int line) {
    (void)n;
    return do_request("GET", str_arg(a[0], "url", line), NULL, NULL, line);
}

static Value h_post(Value *a, int n, int line) {
    const char *ct = n > 2 ? str_arg(a[2], "content type", line) : NULL;
    return do_request("POST", str_arg(a[0], "url", line), str_arg(a[1], "body", line), ct, line);
}

static Value h_request(Value *a, int n, int line) {
    const char *m = str_arg(a[0], "method", line);
    if (!*m) rt_error(line, "http: empty method");
    for (const char *c = m; *c; c++) if (!isupper((unsigned char)*c)) rt_error(line, "http: method must be upper-case letters (e.g. \"GET\")");
    const char *body = n > 2 && a[2].t != V_NULL ? str_arg(a[2], "body", line) : NULL;
    const char *ct = n > 3 ? str_arg(a[3], "content type", line) : NULL;
    return do_request(m, str_arg(a[1], "url", line), body, ct, line);
}

static const Native http_fns[] = {
    {"get", 1, 1, h_get}, {"post", 2, 3, h_post}, {"request", 2, 4, h_request},
};

Value http_module(void) {
    Map *m = map_new();
    Value res = v_map(m);
    for (size_t i = 0; i < sizeof http_fns / sizeof http_fns[0]; i++) {
        Value v = {V_NATIVE, {0}};
        v.as.native = &http_fns[i];
        map_set(m, http_fns[i].name, v);
    }
#ifdef CAELIX_TLS
    map_set(m, "tls", v_bool(true));
#else
    map_set(m, "tls", v_bool(false));
#endif
    return res;
}
