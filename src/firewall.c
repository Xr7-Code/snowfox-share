/* open the port in ufw while sharing, remove the rule afterwards */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/wait.h>

#include "share.h"

#define UFW "/usr/sbin/ufw"

static int  rule_added = 0;
static char rule_net[32], rule_port[8];

static int ufw_enabled(void) {        /* ufw.conf is world-readable */
    FILE *f = fopen("/etc/ufw/ufw.conf", "r");
    if (!f) return 0;
    char line[128];
    int on = 0;
    while (fgets(line, sizeof line, f))
        if (strncmp(line, "ENABLED=yes", 11) == 0) on = 1;
    fclose(f);
    return on && access(UFW, X_OK) == 0;
}

/* runs ufw (through sudo if needed) without a shell; captures its output */
static int run_ufw(char *const args[], char *out, size_t outsz) {
    char *argv[16];
    int n = 0, pipefd[2];
    if (geteuid() != 0) argv[n++] = "sudo";
    argv[n++] = UFW;
    for (int i = 0; args[i] && n < 15; i++) argv[n++] = args[i];
    argv[n] = NULL;

    if (pipe(pipefd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pipefd[0]); close(pipefd[1]); return -1; }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);   /* sudo asks on the tty, not here */
        close(pipefd[1]);
        setenv("LC_ALL", "C", 1);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(pipefd[1]);

    size_t len = 0;
    char tmp[256];
    ssize_t r;
    while ((r = read(pipefd[0], tmp, sizeof tmp)) != 0) {
        if (r < 0) { if (errno == EINTR) continue; break; }
        size_t take = (size_t)r;
        if (take > outsz - 1 - len) take = outsz - 1 - len;
        memcpy(out + len, tmp, take);
        len += take;
    }
    out[len] = '\0';
    close(pipefd[0]);

    int status;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return -1;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

int firewall_open(const NetInfo *net, int port) {
    if (!ufw_enabled()) return 0;

    /* allow the local subnet only */
    uint32_t mask = net->prefix ? 0xFFFFFFFFu << (32 - net->prefix) : 0;
    struct in_addr base = { .s_addr = net->addr.s_addr & htonl(mask) };
    char ip[INET_ADDRSTRLEN], out[512];
    inet_ntop(AF_INET, &base, ip, sizeof ip);
    snprintf(rule_net, sizeof rule_net, "%s/%d", ip, net->prefix);
    snprintf(rule_port, sizeof rule_port, "%d", port);

    printf("  Opening port %d in the firewall for %s (sudo may ask for your password)\n",
           port, rule_net);
    fflush(stdout);

    char *args[] = { "allow", "proto", "tcp", "from", rule_net, "to", "any",
                     "port", rule_port, "comment", "snowfox-share", NULL };
    if (run_ufw(args, out, sizeof out) != 0) return -1;

    /* "Skipping adding existing rule": it is the user's rule, keep it */
    rule_added = strstr(out, "Skipping") == NULL;
    return 0;
}

void firewall_close(void) {
    if (!rule_added) return;
    /* a second Ctrl+C must not leave the port open */
    signal(SIGINT, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    signal(SIGHUP, SIG_IGN);

    char out[512];
    char *args[] = { "delete", "allow", "proto", "tcp", "from", rule_net, "to", "any",
                     "port", rule_port, NULL };
    if (run_ufw(args, out, sizeof out) == 0)
        printf("  Firewall port %s closed.\n", rule_port);
    else
        fprintf(stderr, "  WARNING: could not close the port. Run:\n"
                        "  sudo ufw delete allow proto tcp from %s to any port %s\n",
                rule_net, rule_port);
    rule_added = 0;
}
