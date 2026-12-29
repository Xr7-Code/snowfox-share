#ifndef SHARE_H
#define SHARE_H

#include <signal.h>
#include <stddef.h>
#include <sys/types.h>
#include <netinet/in.h>

#define VERSION      "1.0.0"
#define DEFAULT_PORT 8765
#define TOKEN_LEN    8

typedef struct {
    int    fd;              /* opened once; shared by all transfers */
    off_t  size;
    time_t mtime;
    ino_t  inode;
    char   name[256];       /* base name of the file */
    char   token[TOKEN_LEN + 1];
} Share;

typedef struct {
    char ifname[32];
    struct in_addr addr;
    int prefix;             /* netmask length */
} NetInfo;

extern volatile sig_atomic_t g_stop;

/* net.c */
int net_pick(const char *ifname, NetInfo *out);
int net_listen(const NetInfo *net, int port, int strict, int *port_out);

/* server.c */
void server_run(int listen_fd, const Share *share);
void url_encode(const char *in, char *out, size_t outsz);

/* qr.c */
int qr_print(const char *text);

/* firewall.c */
int  firewall_open(const NetInfo *net, int port);
void firewall_close(void);

#endif
