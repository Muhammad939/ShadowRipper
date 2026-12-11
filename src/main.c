/*
 * ShadowRipper - PS5 payload that dumps installed games, extracted game
 * folders and raw PKG files (retail or fake) to an exFAT USB drive, with
 * SHA-256 verification of every file.
 *
 * Runs as an ELF payload under an ELF loader (e.g. ps5-payload-elfldr on
 * port 9021). The loader provides the jailbreak (root credentials, sandbox
 * escape), so the payload itself only uses ordinary POSIX calls - which is
 * what keeps it independent of the exact firmware version.
 *
 * UI: on load it shows a notification with the console's IP. Open
 * http://<ps5-ip>:8085 in any browser on the same network (phone, PC).
 */
#include "config.h"
#include "httpd.h"
#include "notify.h"
#include "titles.h"
#include "util.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* First non-loopback IPv4 address, for the "open this URL" notification. */
static void local_ip(char *out, size_t outsz)
{
    snprintf(out, outsz, "<ps5-ip>");
    struct ifaddrs *ifs = NULL;
    if (getifaddrs(&ifs) != 0)
        return;
    for (struct ifaddrs *i = ifs; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET)
            continue;
        if (i->ifa_flags & IFF_LOOPBACK)
            continue;
        struct sockaddr_in *sa = (struct sockaddr_in *)i->ifa_addr;
        inet_ntop(AF_INET, &sa->sin_addr, out, (socklen_t)outsz);
        break;
    }
    freeifaddrs(ifs);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN); /* a browser closing early must not kill us */
    setvbuf(stdout, NULL, _IONBF, 0);

    printf("%s %s starting\n", SR_NAME, SR_VERSION);

    int port = SR_HTTP_PORT;
    const char *p = cfg_str("SR_PORT", NULL);
    if (p)
        port = atoi(p);

    int n = titles_scan();

    char ip[64];
    local_ip(ip, sizeof(ip));
    notify("%s %s\n%d title(s) found\nOpen http://%s:%d\nPIN: %s", SR_NAME, SR_VERSION, n, ip,
           port, httpd_pin());

    if (httpd_run(port) != 0) {
        notify("%s: cannot open port %d (already running?)", SR_NAME, port);
        return 1;
    }
    notify("%s stopped", SR_NAME);
    return 0;
}
