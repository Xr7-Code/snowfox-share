/* pick the LAN address and open the listening socket */
#include <errno.h>
#include <ifaddrs.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <sys/socket.h>

#include "share.h"

static int is_virtual(const char *n) {
    const char *prefix[] = { "docker", "veth", "br-", "virbr", "vmnet", "vboxnet",
                             "tun", "tap", "wg", "tailscale", "zt" };
    for (size_t i = 0; i < sizeof prefix / sizeof *prefix; i++)
        if (strncmp(n, prefix[i], strlen(prefix[i])) == 0)
            return 1;
    return 0;
}

static int has_default_route(const char *ifname) {
    FILE *f = fopen("/proc/net/route", "r");
    if (!f) return 0;
    char line[256], name[32];
    unsigned long dest;
    int found = 0;
    while (!found && fgets(line, sizeof line, f))
        if (sscanf(line, "%31s %lx", name, &dest) == 2 && dest == 0 && strcmp(name, ifname) == 0)
            found = 1;
    fclose(f);
    return found;
}

static int is_private(uint32_t a) {   /* host byte order */
    return (a >> 24) == 10 || (a >> 20) == 0xAC1 || (a >> 16) == 0xC0A8;
}

int net_pick(const char *ifname, NetInfo *out) {
    struct ifaddrs *list, *it;
    int best = -1;
    if (getifaddrs(&list) != 0)
        return -1;

    for (it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET)
            continue;
        if (!(it->ifa_flags & IFF_UP))
            continue;

        struct in_addr addr = ((struct sockaddr_in *)(void *)it->ifa_addr)->sin_addr;
        uint32_t mask = ntohl(((struct sockaddr_in *)(void *)it->ifa_netmask)->sin_addr.s_addr);
        int score;

        if (ifname) {
            if (strcmp(it->ifa_name, ifname) != 0) continue;
            score = 0;
        } else {
            if ((it->ifa_flags & IFF_LOOPBACK) || is_virtual(it->ifa_name)) continue;
            /* public addresses only on request (-i): don't expose files by accident */
            if (!is_private(ntohl(addr.s_addr))) continue;
            score = has_default_route(it->ifa_name);
        }

        if (score > best) {
            best = score;
            out->addr = addr;
            out->prefix = __builtin_popcount(mask);
            snprintf(out->ifname, sizeof out->ifname, "%s", it->ifa_name);
        }
    }
    freeifaddrs(list);
    return best < 0 ? -1 : 0;
}

/* binds only to the chosen address; falls back to a free port unless strict */
int net_listen(const NetInfo *net, int port, int strict, int *port_out) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_addr = net->addr,
                              .sin_port = htons((uint16_t)port) };
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa) != 0) {
        if (strict || errno != EADDRINUSE) goto fail;
        sa.sin_port = 0;
        if (bind(fd, (struct sockaddr *)&sa, sizeof sa) != 0) goto fail;
    }
    if (listen(fd, 16) != 0) goto fail;

    socklen_t len = sizeof sa;
    if (getsockname(fd, (struct sockaddr *)&sa, &len) != 0) goto fail;
    *port_out = ntohs(sa.sin_port);
    return fd;

fail:;
    int err = errno;
    close(fd);
    errno = err;
    return -1;
}
