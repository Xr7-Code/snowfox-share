/* snowfox-share — share one file in the local network via QR code */
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/random.h>
#include <sys/stat.h>

#include "share.h"

volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void usage(FILE *out) {
    fprintf(out,
        "snowfox-share %s — share a file in your local network\n\n"
        "usage: snowfox share [options] <file>\n\n"
        "  -p <port>    port (default %d)\n"
        "  -i <iface>   network interface, e.g. wlan0\n"
        "  -n           do not touch the firewall (ufw)\n"
        "  -h           help\n"
        "  -v           version\n\n"
        "Stop sharing with Ctrl+C.\n", VERSION, DEFAULT_PORT);
}

/* 32 characters without look-alikes (no 0/o, 1/l), so the link is easy to type */
static int make_token(char *out) {
    static const char abc[] = "abcdefghijkmnpqrstuvwxyz23456789";
    unsigned char rnd[TOKEN_LEN];
    if (getrandom(rnd, sizeof rnd, 0) != (ssize_t)sizeof rnd)
        return -1;
    for (int i = 0; i < TOKEN_LEN; i++)
        out[i] = abc[rnd[i] & 31];
    out[TOKEN_LEN] = '\0';
    return 0;
}

static void human_size(off_t n, char *out, size_t sz) {
    const char *unit[] = { "B", "KB", "MB", "GB", "TB", "PB" };
    double v = (double)n;
    int i = 0;
    while (v >= 1024 && i < 5) { v /= 1024; i++; }
    snprintf(out, sz, i ? "%.1f %s" : "%.0f %s", v, unit[i]);
}

static int open_share(const char *path, Share *s) {
    struct stat st;
    /* O_NONBLOCK: opening a FIFO must not hang */
    s->fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (s->fd < 0 || fstat(s->fd, &st) != 0) {
        perror(path);
        return -1;
    }
    if (S_ISDIR(st.st_mode)) {
        fprintf(stderr, "%s is a folder. Pack it first:\n  tar -czf folder.tar.gz <folder>\n", path);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        fprintf(stderr, "%s is not a regular file\n", path);
        return -1;
    }
    s->size  = st.st_size;
    s->mtime = st.st_mtime;
    s->inode = st.st_ino;

    const char *slash = strrchr(path, '/');
    snprintf(s->name, sizeof s->name, "%s", slash ? slash + 1 : path);
    return 0;
}

int main(int argc, char **argv) {
    int port = DEFAULT_PORT, strict_port = 0, use_fw = 1, opt;
    const char *ifname = NULL;

    if (argc > 1 && strcmp(argv[1], "--help") == 0) { usage(stdout); return 0; }

    while ((opt = getopt(argc, argv, "p:i:nhv")) != -1) {
        switch (opt) {
        case 'p': {
            char *end;
            long v = strtol(optarg, &end, 10);
            if (*end || v < 1024 || v > 65535) {
                fprintf(stderr, "port must be between 1024 and 65535\n");
                return 1;
            }
            port = (int)v;
            strict_port = 1;
            break;
        }
        case 'i': ifname = optarg; break;
        case 'n': use_fw = 0; break;
        case 'h': usage(stdout); return 0;
        case 'v': puts("snowfox-share " VERSION); return 0;
        default:  usage(stderr); return 1;
        }
    }
    if (argc - optind != 1) { usage(stderr); return 1; }

    Share share = { .fd = -1 };
    if (open_share(argv[optind], &share) != 0)
        return 1;
    if (make_token(share.token) != 0) {
        perror("getrandom");
        return 1;
    }

    NetInfo net;
    if (net_pick(ifname, &net) != 0) {
        fprintf(stderr, "no usable network found — are you connected to Wi-Fi or LAN?\n");
        return 1;
    }
    int listen_fd = net_listen(&net, port, strict_port, &port);
    if (listen_fd < 0) {
        perror("cannot start server");
        return 1;
    }

    /* no SA_RESTART: poll() and read() return on Ctrl+C */
    struct sigaction sa = { .sa_handler = on_signal };
    sigaction(SIGINT,  &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP,  &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    if (use_fw && firewall_open(&net, port) != 0)
        fprintf(stderr, "Firewall was not opened; other devices may not reach you.\n");

    if (!g_stop) {
        char ip[INET_ADDRSTRLEN], url[128], size[32], shown[256];
        inet_ntop(AF_INET, &net.addr, ip, sizeof ip);
        snprintf(url, sizeof url, "http://%s:%d/%s", ip, port, share.token);
        human_size(share.size, size, sizeof size);

        /* never print control characters from a file name to the terminal */
        snprintf(shown, sizeof shown, "%s", share.name);
        for (char *p = shown; *p; p++)
            if (iscntrl((unsigned char)*p)) *p = '?';

        printf("\n  snowfox share — %s (%s)\n\n", shown, size);
        if (qr_print(url) != 0)
            fprintf(stderr, "  (could not create the QR code)\n");
        printf("\n  Link:  %s\n\n", url);
        printf("  Same network required (%s). Unencrypted HTTP.\n", net.ifname);
        printf("  Stop with Ctrl+C.\n\n");
        fflush(stdout);

        server_run(listen_fd, &share);
    }

    close(listen_fd);
    printf("\n  Sharing stopped.\n");
    fflush(stdout);
    firewall_close();
    return 0;   /* process exit ends all running transfers */
}
