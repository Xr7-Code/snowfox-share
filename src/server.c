/* minimal HTTP/1.1 server: one thread per connection, zero-copy via sendfile */
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/sendfile.h>
#include <sys/socket.h>

#include "share.h"

#define MAX_CLIENTS    32
#define CHUNK          (1 << 20)
#define HEADER_TIMEOUT 15      /* seconds to deliver the whole request */
#define SEND_TIMEOUT   300     /* seconds a stalled download may block */

typedef struct {
    atomic_int   used;
    atomic_int   sending;
    atomic_llong done, total;  /* bytes of the current response */
    int          fd;
    char         ip[INET_ADDRSTRLEN];
    const Share *share;
} Client;

static Client clients[MAX_CLIENTS];
static pthread_mutex_t out_lock = PTHREAD_MUTEX_INITIALIZER;

static void log_line(const char *ip, const char *msg) {
    char when[16];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(when, sizeof when, "%H:%M:%S", &tm);
    pthread_mutex_lock(&out_lock);
    printf("\r\033[K  %s  %-15s  %s\n", when, ip, msg);
    fflush(stdout);
    pthread_mutex_unlock(&out_lock);
}

/* percent-encodes everything outside the unreserved set */
void url_encode(const char *in, char *out, size_t outsz) {
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && n + 4 < outsz; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
            (*p >= '0' && *p <= '9') || strchr("-._~", *p)) {
            out[n++] = (char)*p;
        } else {
            out[n++] = '%';
            out[n++] = hex[*p >> 4];
            out[n++] = hex[*p & 15];
        }
    }
    out[n] = '\0';
}

static int send_all(int fd, const char *buf, size_t len) {
    while (len) {
        ssize_t n = send(fd, buf, len, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

static void reply_empty(int fd, const char *status, const char *extra) {
    char h[1536];
    int n = snprintf(h, sizeof h,
        "HTTP/1.1 %s\r\n%sContent-Length: 0\r\nConnection: close\r\n\r\n", status, extra);
    send_all(fd, h, (size_t)n);
}

static int read_request(int fd, char *buf, size_t sz) {
    size_t n = 0;
    time_t deadline = time(NULL) + HEADER_TIMEOUT;
    while (n + 1 < sz && time(NULL) < deadline) {
        ssize_t r = recv(fd, buf + n, sz - 1 - n, 0);
        if (r <= 0) return -1;
        n += (size_t)r;
        buf[n] = '\0';
        if (strstr(buf, "\r\n\r\n")) return 0;
    }
    return -1;
}

static const char *header_value(const char *req, const char *name) {
    size_t len = strlen(name);
    for (const char *p = strstr(req, "\r\n"); p; p = strstr(p, "\r\n")) {
        p += 2;
        if (strncasecmp(p, name, len) == 0 && p[len] == ':') {
            p += len + 1;
            while (*p == ' ') p++;
            return p;
        }
    }
    return NULL;
}

/* single ranges only: 1 = partial, 0 = whole file, -1 = not satisfiable */
static int parse_range(const char *v, off_t size, off_t *from, off_t *to) {
    if (!v || strncmp(v, "bytes=", 6) != 0) return 0;
    v += 6;
    char *end;
    if (*v == '-') {                              /* last N bytes */
        if (v[1] < '0' || v[1] > '9') return 0;
        long long n = strtoll(v + 1, &end, 10);
        if (*end != '\r') return 0;
        if (n <= 0 || size == 0) return -1;
        *from = n >= size ? 0 : size - n;
        *to = size - 1;
        return 1;
    }
    if (*v < '0' || *v > '9') return 0;
    long long a = strtoll(v, &end, 10), b = size - 1;
    if (*end != '-') return 0;
    v = end + 1;
    if (*v >= '0' && *v <= '9') {
        b = strtoll(v, &end, 10);
        if (*end != '\r' || b < a) return 0;
    } else if (*v != '\r') {
        return 0;
    }
    if (a >= size) return -1;
    *from = a;
    *to = b >= size ? size - 1 : b;
    return 1;
}

static void send_file(Client *c, const char *req, int head_only) {
    const Share *s = c->share;
    char etag[64], h[2048], enc[800], plain[256], msg[128];
    off_t from = 0, to = s->size - 1;

    snprintf(etag, sizeof etag, "\"%llx-%llx-%llx\"", (unsigned long long)s->inode,
             (unsigned long long)s->size, (unsigned long long)s->mtime);

    int partial = parse_range(header_value(req, "Range"), s->size, &from, &to);
    const char *if_range = header_value(req, "If-Range");
    if (if_range && strncmp(if_range, etag, strlen(etag)) != 0) {
        partial = 0;
        from = 0;
        to = s->size - 1;
    }
    if (partial < 0) {
        snprintf(h, sizeof h, "Content-Range: bytes */%lld\r\n", (long long)s->size);
        reply_empty(c->fd, "416 Range Not Satisfiable", h);
        return;
    }
    off_t len = s->size ? to - from + 1 : 0;

    /* ASCII fallback for old clients, exact UTF-8 name in filename* */
    size_t i;
    for (i = 0; s->name[i] && i + 1 < sizeof plain; i++) {
        unsigned char ch = (unsigned char)s->name[i];
        plain[i] = (ch < 32 || ch > 126 || ch == '"' || ch == '\\') ? '_' : (char)ch;
    }
    plain[i] = '\0';
    url_encode(s->name, enc, sizeof enc);

    int n = snprintf(h, sizeof h,
        "HTTP/1.1 %s\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Disposition: attachment; filename=\"%s\"; filename*=UTF-8''%s\r\n"
        "Content-Length: %lld\r\n"
        "Accept-Ranges: bytes\r\n"
        "ETag: %s\r\n"
        "Cache-Control: no-store\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "Connection: close\r\n",
        partial ? "206 Partial Content" : "200 OK", plain, enc, (long long)len, etag);
    if (partial)
        n += snprintf(h + n, sizeof h - (size_t)n, "Content-Range: bytes %lld-%lld/%lld\r\n",
                      (long long)from, (long long)to, (long long)s->size);
    n += snprintf(h + n, sizeof h - (size_t)n, "\r\n");

    if (send_all(c->fd, h, (size_t)n) != 0 || head_only)
        return;

    atomic_store(&c->done, 0);
    atomic_store(&c->total, len);
    atomic_store(&c->sending, 1);
    log_line(c->ip, partial ? "download resumed / partial" : "download started");

    off_t off = from, left = len;
    while (left > 0) {
        /* explicit offset: all threads can share one file descriptor */
        ssize_t w = sendfile(c->fd, s->fd, &off, left > CHUNK ? CHUNK : (size_t)left);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;        /* client gone, stalled, or file truncated */
        left -= w;
        atomic_fetch_add(&c->done, w);
    }
    atomic_store(&c->sending, 0);

    if (left == 0) {
        log_line(c->ip, "download complete");
    } else {
        snprintf(msg, sizeof msg, "download interrupted at %.0f%%",
                 100.0 * (double)(len - left) / (double)len);
        log_line(c->ip, msg);
    }
}

static void handle(Client *c) {
    char req[8192], method[8], path[1024], want[900], enc[800];

    if (read_request(c->fd, req, sizeof req) != 0 ||
        sscanf(req, "%7s %1023s", method, path) != 2)
        return;

    int head = strcmp(method, "HEAD") == 0;
    if (!head && strcmp(method, "GET") != 0) {
        reply_empty(c->fd, "405 Method Not Allowed", "Allow: GET, HEAD\r\n");
        return;
    }

    /* /token redirects to /token/<name>, so wget saves the right file name.
       The path is only compared, never used to open anything. */
    url_encode(c->share->name, enc, sizeof enc);
    snprintf(want, sizeof want, "/%s", c->share->token);
    if (strcmp(path, want) == 0 || (strncmp(path, want, strlen(want)) == 0 &&
                                    strcmp(path + strlen(want), "/") == 0)) {
        char loc[1024];
        snprintf(loc, sizeof loc, "Location: /%s/%s\r\n", c->share->token, enc);
        reply_empty(c->fd, "302 Found", loc);
        return;
    }
    size_t tl = strlen(want);
    if (strncmp(path, want, tl) == 0 && path[tl] == '/') {
        send_file(c, req, head);
        return;
    }
    reply_empty(c->fd, "404 Not Found", "");
}

static void *client_thread(void *arg) {
    Client *c = arg;
    handle(c);
    shutdown(c->fd, SHUT_WR);
    close(c->fd);
    atomic_store(&c->used, 0);
    return NULL;
}

static void show_progress(void) {
    static int shown = 0;
    long long done = 0, total = 0;
    int active = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!atomic_load(&clients[i].sending)) continue;
        active++;
        done  += atomic_load(&clients[i].done);
        total += atomic_load(&clients[i].total);
    }
    if (!isatty(STDOUT_FILENO)) return;
    pthread_mutex_lock(&out_lock);
    if (active && total > 0)
        printf("\r\033[K  %d active · %.1f%% (%.1f of %.1f MB)", active,
               100.0 * (double)done / (double)total, (double)done / 1048576.0,
               (double)total / 1048576.0);
    else if (shown)
        printf("\r\033[K");
    shown = active > 0;
    fflush(stdout);
    pthread_mutex_unlock(&out_lock);
}

void server_run(int listen_fd, const Share *share) {
    /* signals must reach the main thread only */
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGHUP);

    time_t last = 0;
    while (!g_stop) {
        struct pollfd p = { .fd = listen_fd, .events = POLLIN };
        int ready = poll(&p, 1, 500);

        if (time(NULL) != last) { last = time(NULL); show_progress(); }
        if (ready <= 0) continue;

        struct sockaddr_in peer;
        socklen_t len = sizeof peer;
        int fd = accept4(listen_fd, (struct sockaddr *)&peer, &len, SOCK_CLOEXEC);
        if (fd < 0) continue;

        Client *c = NULL;
        for (int i = 0; i < MAX_CLIENTS && !c; i++)
            if (!atomic_load(&clients[i].used)) c = &clients[i];
        if (!c) { close(fd); continue; }

        struct timeval rcv = { .tv_sec = HEADER_TIMEOUT }, snd = { .tv_sec = SEND_TIMEOUT };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcv, sizeof rcv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &snd, sizeof snd);

        c->fd = fd;
        c->share = share;
        inet_ntop(AF_INET, &peer.sin_addr, c->ip, sizeof c->ip);
        atomic_store(&c->sending, 0);
        atomic_store(&c->used, 1);

        pthread_t t;
        pthread_sigmask(SIG_BLOCK, &block, &old);
        int rc = pthread_create(&t, NULL, client_thread, c);
        pthread_sigmask(SIG_SETMASK, &old, NULL);
        if (rc == 0) {
            pthread_detach(t);
        } else {
            close(fd);
            atomic_store(&c->used, 0);
        }
    }
}
