/*
 * httpd.c - single-threaded HTTP server. Every request is short (the long
 * work happens on the ripper thread), so one connection at a time is fine.
 */
#include "httpd.h"
#include "config.h"
#include "notify.h"
#include "payloads.h"
#include "ripper.h"
#include "dumps.h"
#include "storage.h"
#include "titles.h"
#include "ui_html.h" /* generated from ui/index.html by tools/embed.sh */
#include "util.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define REQ_MAX (32 * 1024)

static volatile int g_quit;
static char g_pin[16];                /* access PIN every POST must carry */
static int g_pin_fails;               /* consecutive wrong PINs */
static uint64_t g_pin_locked_until;   /* now_ms() until which POSTs are refused */
static char g_run_path[SR_PATH_MAX]; /* payload to launch after we stop */

/* ---- request parsing ----------------------------------------------------- */

typedef struct {
    char method[8];
    char path[256];
    char query[128];
    char *body;
    size_t body_len;
    char token[32];      /* X-ShadowRipper header value (the access PIN) */
} req_t;

/* Case-insensitive header lookup inside the raw header block. */
static const char *find_header(const char *hdrs, const char *name)
{
    size_t nl = strlen(name);
    for (const char *p = hdrs; p && *p; ) {
        const char *eol = strstr(p, "\r\n");
        if (!eol)
            break;
        if ((size_t)(eol - p) > nl && strncasecmp(p, name, nl) == 0 && p[nl] == ':') {
            const char *v = p + nl + 1;
            while (*v == ' ')
                v++;
            return v;
        }
        p = eol + 2;
    }
    return NULL;
}

/* Reads one request into buf. Returns 0 ok, -1 on error / too large. */
static int read_request(int fd, char *buf, size_t cap, req_t *rq)
{
    size_t len = 0;
    char *hdr_end = NULL;
    while (!hdr_end) {
        if (len + 1 >= cap)
            return -1;
        ssize_t r = recv(fd, buf + len, cap - 1 - len, 0);
        if (r <= 0)
            return -1;
        len += (size_t)r;
        buf[len] = 0;
        hdr_end = strstr(buf, "\r\n\r\n");
    }

    memset(rq, 0, sizeof(*rq));
    if (sscanf(buf, "%7s %255s", rq->method, rq->path) != 2)
        return -1;
    if (strlen(rq->path) >= sizeof(rq->path) - 1)
        return -2; /* path longer than we keep: refuse instead of cutting it */
    char *q = strchr(rq->path, '?');
    if (q && strlen(q + 1) >= sizeof(rq->query))
        return -2;
    if (q) {
        snprintf(rq->query, sizeof(rq->query), "%s", q + 1);
        *q = 0;
    }

    /* Terminate headers so find_header can't wander into the body. */
    hdr_end[2] = 0;
    const char *cl = find_header(buf, "Content-Length");
    size_t want = cl ? (size_t)strtoul(cl, NULL, 10) : 0;
    const char *xh = find_header(buf, "X-ShadowRipper");
    if (xh) {
        size_t k = 0;
        while (xh[k] && xh[k] != '\r' && k + 1 < sizeof(rq->token)) {
            rq->token[k] = xh[k];
            k++;
        }
        rq->token[k] = 0;
    }

    char *body = hdr_end + 4;
    size_t have = len - (size_t)(body - buf);
    if (want > cap - 1 - (size_t)(body - buf))
        return -1;
    while (have < want) {
        ssize_t r = recv(fd, body + have, want - have, 0);
        if (r <= 0)
            return -1;
        have += (size_t)r;
    }
    body[want] = 0;
    rq->body = body;
    rq->body_len = want;
    return 0;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Gets a urlencoded form field. Returns 1 if present. */
static int form_get(const char *body, const char *key, char *out, size_t outsz)
{
    size_t kl = strlen(key);
    const char *p = body;
    while (p && *p) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
            p += kl + 1;
            size_t o = 0;
            while (*p && *p != '&' && o + 1 < outsz) {
                if (*p == '+') {
                    out[o++] = ' ';
                    p++;
                } else if (*p == '%' && hexval(p[1]) >= 0 && hexval(p[2]) >= 0) {
                    out[o++] = (char)(hexval(p[1]) * 16 + hexval(p[2]));
                    p += 3;
                } else {
                    out[o++] = *p++;
                }
            }
            out[o] = 0;
            return 1;
        }
        p = strchr(p, '&');
        if (p)
            p++;
    }
    return 0;
}

/* ---- responses ----------------------------------------------------------- */

static void send_all(int fd, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t w = send(fd, p, n, 0);
        if (w <= 0) {
            if (w < 0 && errno == EINTR)
                continue;
            return;
        }
        p += w;
        n -= (size_t)w;
    }
}

static void respond(int fd, int code, const char *ctype, const char *body, size_t len)
{
    const char *reason = code == 200 ? "OK" : code == 429 ? "Too Many Requests" : code == 400 ? "Bad Request"
                       : code == 403 ? "Forbidden" : code == 404 ? "Not Found"
                       : code == 409 ? "Conflict" : code == 414 ? "URI Too Long" : "Error";
    char hdr[512];
    int hl = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 %d %s\r\n"
                      "Content-Type: %s\r\n"
                      "Content-Length: %zu\r\n"
                      "Cache-Control: no-store\r\n"
                      "X-Content-Type-Options: nosniff\r\n"
                      "Connection: close\r\n\r\n",
                      code, reason, ctype, len);
    send_all(fd, hdr, (size_t)hl);
    send_all(fd, body, len);
}

static void respond_json(int fd, int code, sb_t *sb)
{
    respond(fd, code, "application/json; charset=utf-8", sb->p ? sb->p : "{}", sb->len);
}

static void respond_msg(int fd, int code, int ok, const char *msg)
{
    sb_t sb;
    sb_init(&sb);
    sb_printf(&sb, "{\"ok\":%s,\"message\":", ok ? "true" : "false");
    sb_json_str(&sb, msg);
    sb_putc(&sb, '}');
    respond_json(fd, code, &sb);
    sb_free(&sb);
}

/* ---- API handlers -------------------------------------------------------- */

static void api_titles(int fd)
{
    sb_t sb;
    sb_init(&sb);
    sb_putc(&sb, '[');
    int n = titles_count();
    for (int i = 0; i < n; i++) {
        title_t t;
        if (titles_get(i, &t) != 0)
            break;
        if (i)
            sb_putc(&sb, ',');
        sb_printf(&sb, "{\"idx\":%d,\"id\":", i);
        sb_json_str(&sb, t.id);
        sb_puts(&sb, ",\"name\":");
        sb_json_str(&sb, t.name);
        sb_puts(&sb, ",\"version\":");
        sb_json_str(&sb, t.version);
        sb_puts(&sb, ",\"content_id\":");
        sb_json_str(&sb, t.content_id);
        sb_puts(&sb, ",\"kind\":");
        sb_json_str(&sb, title_kind_str(t.kind));
        sb_puts(&sb, ",\"src\":");
        sb_json_str(&sb, t.src);
        sb_puts(&sb, ",\"note\":");
        sb_json_str(&sb, t.note);
        sb_puts(&sb, ",\"pkg_magic\":");
        sb_json_str(&sb, t.pkg_magic);
        sb_printf(&sb, ",\"has_icon\":%s", t.icon[0] ? "true" : "false");
        sb_printf(&sb, ",\"ready\":%s,\"bytes\":%llu,\"files\":%llu}",
                  t.ready ? "true" : "false", (unsigned long long)t.bytes,
                  (unsigned long long)t.files);
    }
    sb_putc(&sb, ']');
    respond_json(fd, 200, &sb);
    sb_free(&sb);
}

/* GET /api/disc - cheap, no tree walk. The UI polls this to notice inserts. */
static void api_disc(int fd)
{
    char id[32] = {0};
    int present = titles_disc_probe(id, sizeof(id));
    sb_t sb;
    sb_init(&sb);
    sb_printf(&sb, "{\"present\":%s,\"id\":", present ? "true" : "false");
    sb_json_str(&sb, id);
    sb_putc(&sb, '}');
    respond_json(fd, 200, &sb);
    sb_free(&sb);
}

/* GET /api/icon?idx=N - cover art (icon0.png) of a scanned title. */
static void api_icon(int fd, const req_t *rq)
{
    char v[16];
    title_t t;
    if (!form_get(rq->query, "idx", v, sizeof(v)) || titles_get(atoi(v), &t) != 0 || !t.icon[0]) {
        respond_msg(fd, 404, 0, "No cover art");
        return;
    }
    size_t len = 0;
    char *png = read_small_file(t.icon, 3 * 1024 * 1024, &len);
    if (!png || len < 8) {
        free(png);
        respond_msg(fd, 404, 0, "No cover art");
        return;
    }
    respond(fd, 200, "image/png", png, len);
    free(png);
}

static void api_volumes(int fd)
{
    volume_t v[SR_MAX_VOLUMES];
    int n = storage_list(v, SR_MAX_VOLUMES);
    sb_t sb;
    sb_init(&sb);
    sb_putc(&sb, '[');
    for (int i = 0; i < n; i++) {
        if (i)
            sb_putc(&sb, ',');
        sb_puts(&sb, "{\"path\":");
        sb_json_str(&sb, v[i].path);
        sb_puts(&sb, ",\"fstype\":");
        sb_json_str(&sb, v[i].fstype);
        sb_printf(&sb, ",\"total\":%llu,\"avail\":%llu,\"exfat\":%s,\"readonly\":%s}",
                  (unsigned long long)v[i].total, (unsigned long long)v[i].avail,
                  v[i].exfat ? "true" : "false", v[i].readonly ? "true" : "false");
    }
    sb_putc(&sb, ']');
    respond_json(fd, 200, &sb);
    sb_free(&sb);
}

static void api_start(int fd, const req_t *rq)
{
    char idxs[2048] = {0}, volume[256] = {0}, verify[8] = "1";
    if (!form_get(rq->body, "idx", idxs, sizeof(idxs)) ||
        !form_get(rq->body, "volume", volume, sizeof(volume))) {
        respond_msg(fd, 400, 0, "Missing idx or volume");
        return;
    }
    form_get(rq->body, "verify", verify, sizeof(verify));

    int idx[RIP_MAX_JOB];
    int n = 0;
    char *save = NULL;
    for (char *t = strtok_r(idxs, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
        if (n >= RIP_MAX_JOB) {
            respond_msg(fd, 400, 0, "Too many titles selected");
            return;
        }
        char *end;
        long v = strtol(t, &end, 10);
        if (*end || v < 0) {
            respond_msg(fd, 400, 0, "Bad title index");
            return;
        }
        idx[n++] = (int)v;
    }

    char err[256];
    if (dumps_verify_busy()) {
        respond_msg(fd, 409, 0, "Wait for the running dump check to finish");
        return;
    }
    if (ripper_start(idx, n, volume, verify[0] == '1', err, sizeof(err)) != 0) {
        respond_msg(fd, 409, 0, err);
        return;
    }
    respond_msg(fd, 200, 1, "Started");
}

/* Only accept clients on private / loopback / link-local IPv4 ranges. */
static int client_allowed(const struct sockaddr_in *sa)
{
    uint32_t a = ntohl(sa->sin_addr.s_addr);
    return (a >> 24) == 127 || (a >> 24) == 10 ||
           (a >> 20) == ((172u << 4) | 1) /* 172.16/12 */ ||
           (a >> 16) == ((192u << 8) | 168) || (a >> 16) == ((169u << 8) | 254);
}

static void api_dumps(int fd, const req_t *rq)
{
    char volume[256] = {0};
    if (!form_get(rq->query, "volume", volume, sizeof(volume))) {
        respond_msg(fd, 400, 0, "Missing volume");
        return;
    }
    sb_t sb;
    sb_init(&sb);
    if (dumps_list_json(volume, &sb) != 0) {
        sb_free(&sb);
        respond_msg(fd, 404, 0, "Drive not connected");
        return;
    }
    respond_json(fd, 200, &sb);
    sb_free(&sb);
}

static void api_delete(int fd, const req_t *rq)
{
    char volume[256] = {0}, kind[16] = {0}, name[256] = {0}, err[256] = {0};
    if (!form_get(rq->body, "volume", volume, sizeof(volume)) ||
        !form_get(rq->body, "kind", kind, sizeof(kind)) ||
        !form_get(rq->body, "name", name, sizeof(name))) {
        respond_msg(fd, 400, 0, "Missing volume, kind or name");
        return;
    }
    if (ripper_busy()) {
        respond_msg(fd, 409, 0, "Wait for the running dump to finish");
        return;
    }
    if (dumps_delete(volume, kind, name, err, sizeof(err)) != 0) {
        respond_msg(fd, 400, 0, err);
        return;
    }
    respond_msg(fd, 200, 1, "Deleted");
}

/* Constant-time compare so the PIN cannot be guessed digit by digit. */
static int pin_ok(const char *tok)
{
    size_t n = strlen(g_pin);
    unsigned diff = (unsigned)(strlen(tok) ^ n);
    for (size_t i = 0; i < n; i++)
        diff |= (unsigned)((unsigned char)tok[i] ^ (unsigned char)g_pin[i]);
    return diff == 0;
}

static void make_pin(void)
{
    const char *env = cfg_str("SR_PIN", NULL);
    if (env && *env) {
        snprintf(g_pin, sizeof(g_pin), "%.15s", env);
        return;
    }
    unsigned char r[4] = {0};
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0 || read(fd, r, sizeof(r)) != (ssize_t)sizeof(r)) {
        uint64_t t = now_ms();
        memcpy(r, &t, sizeof(r));
    }
    if (fd >= 0)
        close(fd);
    unsigned v = ((unsigned)r[0] << 24 | (unsigned)r[1] << 16 | (unsigned)r[2] << 8 | r[3]) % 1000000u;
    snprintf(g_pin, sizeof(g_pin), "%06u", v);
}

const char *httpd_pin(void)
{
    if (!g_pin[0])
        make_pin();
    return g_pin;
}

static void api_payloads(int fd)
{
    sb_t sb;
    sb_init(&sb);
    payloads_list_json(&sb);
    respond_json(fd, 200, &sb);
    sb_free(&sb);
}

/* POST /api/runpayload - stops ShadowRipper, then sends the ELF to the loader. */
static void api_runpayload(int fd, const req_t *rq)
{
    char path[SR_PATH_MAX] = {0};
    if (!form_get(rq->body, "path", path, sizeof(path))) {
        respond_msg(fd, 400, 0, "Missing path");
        return;
    }
    if (ripper_busy()) {
        respond_msg(fd, 409, 0, "Cancel the running dump first");
        return;
    }
    if (!payloads_allowed(path)) {
        respond_msg(fd, 400, 0, "Not a payload found on the console or drive");
        return;
    }
    char lerr[256];
    if (payloads_loader_ok(lerr, sizeof(lerr)) != 0) {
        respond_msg(fd, 409, 0, lerr); /* nothing was stopped */
        return;
    }
    snprintf(g_run_path, sizeof(g_run_path), "%s", path);
    respond_msg(fd, 200, 1, "Stopping and launching");
    g_quit = 1;
}

static void handle(int fd, const struct sockaddr_in *peer)
{
    static char buf[REQ_MAX];
    req_t rq;

    struct timeval tv = {5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

    if (!client_allowed(peer)) {
        respond_msg(fd, 403, 0, "Only LAN clients are allowed");
        return;
    }
    int rr = read_request(fd, buf, sizeof(buf), &rq);
    if (rr != 0) {
        respond_msg(fd, rr == -2 ? 414 : 400, 0, rr == -2 ? "URL too long" : "Bad request");
        return;
    }

    int is_get = !strcmp(rq.method, "GET");
    int is_post = !strcmp(rq.method, "POST");

    if (is_post) {
        if (now_ms() < g_pin_locked_until) {
            respond_msg(fd, 429, 0, "Too many wrong PINs - wait 30 seconds");
            return;
        }
        if (!pin_ok(rq.token)) {
            if (++g_pin_fails >= 5) {
                g_pin_fails = 0;
                g_pin_locked_until = now_ms() + 30000;
            }
            respond_msg(fd, 403, 0, rq.token[0] ? "Wrong PIN" : "PIN required");
            return;
        }
        g_pin_fails = 0;
    }

    if (is_get && (!strcmp(rq.path, "/") || !strcmp(rq.path, "/index.html"))) {
        respond(fd, 200, "text/html; charset=utf-8", (const char *)ui_index_html,
                ui_index_html_len);
    } else if (is_get && !strcmp(rq.path, "/api/info")) {
        sb_t sb;
        sb_init(&sb);
        sb_puts(&sb, "{\"name\":");
        sb_json_str(&sb, SR_NAME);
        sb_puts(&sb, ",\"version\":");
        sb_json_str(&sb, SR_VERSION);
        sb_putc(&sb, '}');
        respond_json(fd, 200, &sb);
        sb_free(&sb);
    } else if (is_get && !strcmp(rq.path, "/api/titles")) {
        api_titles(fd);
    } else if (is_get && !strcmp(rq.path, "/api/disc")) {
        api_disc(fd);
    } else if (is_get && !strcmp(rq.path, "/api/icon")) {
        api_icon(fd, &rq);
    } else if (is_get && !strcmp(rq.path, "/api/dumps")) {
        api_dumps(fd, &rq);
    } else if (is_post && !strcmp(rq.path, "/api/delete")) {
        api_delete(fd, &rq);
    } else if (is_get && !strcmp(rq.path, "/api/volumes")) {
        api_volumes(fd);
    } else if (is_get && !strcmp(rq.path, "/api/status")) {
        sb_t sb;
        sb_init(&sb);
        ripper_status_json(&sb);
        respond_json(fd, 200, &sb);
        sb_free(&sb);
    } else if (is_post && !strcmp(rq.path, "/api/rescan")) {
        if (ripper_busy()) {
            respond_msg(fd, 409, 0, "Cannot rescan while a dump is running");
        } else {
            int rc = titles_scan_async();
            if (rc < 0)
                respond_msg(fd, 500, 0, "Could not start the scan");
            else
                respond_msg(fd, 200, 1, rc ? "A scan is already running" : "Scanning");
        }
    } else if (is_post && !strcmp(rq.path, "/api/start")) {
        api_start(fd, &rq);
    } else if (is_post && !strcmp(rq.path, "/api/cancel")) {
        ripper_cancel();
        respond_msg(fd, 200, 1, "Cancelling");
    } else if (is_get && !strcmp(rq.path, "/api/verifydump")) {
        sb_t sb;
        sb_init(&sb);
        dumps_verify_json(&sb);
        respond_json(fd, 200, &sb);
        sb_free(&sb);
    } else if (is_post && !strcmp(rq.path, "/api/verifydump")) {
        char volume[256] = {0}, kind[16] = {0}, name[256] = {0}, err[256] = {0};
        if (!form_get(rq.body, "volume", volume, sizeof(volume)) ||
            !form_get(rq.body, "kind", kind, sizeof(kind)) ||
            !form_get(rq.body, "name", name, sizeof(name)))
            respond_msg(fd, 400, 0, "Missing volume, kind or name");
        else if (dumps_verify_start(volume, kind, name, err, sizeof(err)) != 0)
            respond_msg(fd, 409, 0, err);
        else
            respond_msg(fd, 200, 1, "Checking");
    } else if (is_get && !strcmp(rq.path, "/api/helpers")) {
        /* Other well-known payloads, detected only by an open local port. */
        int p5u = atoi(cfg_str("SR_PS5UPLOAD_PORT", "9120"));
        char m[96];
        snprintf(m, sizeof(m), "{\"ps5upload\":%s,\"ps5upload_port\":%d}",
                 payloads_port_open(p5u) ? "true" : "false", p5u);
        respond(fd, 200, "application/json; charset=utf-8", m, strlen(m));
    } else if (is_get && !strcmp(rq.path, "/api/scan")) {
        char m[64];
        snprintf(m, sizeof(m), "{\"scanning\":%s,\"count\":%d}",
                 titles_scanning() ? "true" : "false", titles_count());
        respond(fd, 200, "application/json; charset=utf-8", m, strlen(m));
    } else if (is_get && !strcmp(rq.path, "/api/payloads")) {
        api_payloads(fd);
    } else if (is_post && !strcmp(rq.path, "/api/runpayload")) {
        api_runpayload(fd, &rq);
    } else if (is_post && !strcmp(rq.path, "/api/quit")) {
        if (ripper_busy()) {
            respond_msg(fd, 409, 0, "Cancel the running dump first");
        } else {
            respond_msg(fd, 200, 1, "Bye");
            g_quit = 1;
        }
    } else {
        respond_msg(fd, 404, 0, "Not found");
    }
}

int httpd_run(int port)
{
    httpd_pin();
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        perror("socket");
        return -1;
    }
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        perror("bind");
        close(s);
        return -1;
    }
    if (listen(s, 8) != 0) {
        perror("listen");
        close(s);
        return -1;
    }
    printf("[httpd] listening on port %d\n", port);

    while (!g_quit) {
        struct sockaddr_in peer;
        socklen_t pl = sizeof(peer);
        int c = accept(s, (struct sockaddr *)&peer, &pl);
        if (c < 0) {
            if (errno == EINTR)
                continue;
            perror("accept");
            break;
        }
        handle(c, &peer);
        shutdown(c, SHUT_WR);
        close(c);
    }
    close(s);

    if (g_run_path[0]) {
        /* The port is free now, so the new payload may use it. */
        char err[256];
        printf("[httpd] launching %s\n", g_run_path);
        if (payloads_launch(g_run_path, err, sizeof(err)) != 0)
            notify("%s: could not launch %s\n%s", SR_NAME, g_run_path, err);
    }
    return 0;
}
