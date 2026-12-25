/* Client of the shared diagnosis service. See include/cicfw/diagc.h. */
#include "diag/net.h"
#include <stdlib.h>
#include <string.h>

#ifdef __QNXNTO__
#include <fcntl.h>
#include <spawn.h>
static void start_service(const char *path)
{
    struct inheritance how;
    char *argv[2];
    int map[3], fd = open("/dev/null", O_WRONLY);
    if (fd < 0) return;
    memset(&how, 0, sizeof how);
    how.flags = SPAWN_NOZOMBIE;
    argv[0] = (char *)path;
    argv[1] = 0;
    map[0] = SPAWN_FDCLOSED;
    map[1] = map[2] = fd;
    (void)spawn(path, 3, map, &how, argv, 0);
    close(fd);
}
#else
static void start_service(const char *path) { (void)path; }
#endif

/* The service answers in the end, even while it searches for the route to the ECUs. */
#define REPLY_LIMIT_MS 90000u

void cicfw_diagc_init(CicFwDiagClient *c)
{
    memset(c, 0, sizeof *c);
    c->sock = -1;
    c->path = CICFW_DIAGC_PATH;
}

void cicfw_diagc_close(CicFwDiagClient *c)
{
    if (c->sock >= 0) cf_sock_close((CfSock)c->sock);
    c->sock = -1;
}

static int cancelled(const CicFwDiagClient *c) { return c->cancel && *c->cancel; }

static int connect_service(CicFwDiagClient *c)
{
    struct sockaddr_in a;
    unsigned tries;
#ifdef _WIN32
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2, 2), &ws)) return -1;
#endif
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)(c->port ? c->port : CICFW_DIAGC_PORT));
    a.sin_addr.s_addr = htonl(0x7f000001UL);
    for (tries = 0; tries < 20u && !cancelled(c); ++tries) {
        CfSock s = socket(AF_INET, SOCK_STREAM, 0);
        if (s == CF_BADSOCK) return -1;
        if (!connect(s, (struct sockaddr *)&a, sizeof a)) {
            c->sock = (long)s;
            return 0;
        }
        cf_sock_close(s);
        if (!c->path) return -1;
        if (tries % 10u == 0) start_service(c->path); /* a second copy ends by itself */
        cf_nap(100u);
    }
    return -1;
}

static int build(unsigned char *b, unsigned target, const CicFwDiagStep *steps, unsigned count,
                 unsigned max_age, unsigned timeout, int background)
{
    unsigned i, n = CF_WIRE_REQ_HEAD;
    if ((!steps && count) || count > CICFW_DIAGC_STEPS || target > 0xffu) return -1;
    for (i = 0; i < count; ++i) {
        const unsigned char *r = steps[i].bytes;
        unsigned size = steps[i].size;
        if (!r || !size || size > CICFW_DIAGC_STEP_MAX ||
            !(cicfw_diag_allowed(r, size) || cicfw_diag_clear_allowed(r, size))) return -1;
        b[n++] = (unsigned char)size;
        memcpy(b + n, r, size);
        n += size;
    }
    cf_put16(b, n);
    b[2] = 'C'; b[3] = 'Q'; b[4] = 1;
    b[5] = (unsigned char)target;
    b[6] = (unsigned char)count;
    cf_put32(b + 7, max_age);
    cf_put16(b + 11, (timeout > 0x7fffu ? 0x7fffu : timeout) | (background ? CF_WIRE_BACKGROUND : 0u));
    return (int)n;
}

static int ask(CicFwDiagClient *c, unsigned target, const CicFwDiagStep *steps, unsigned count,
               unsigned max_age_ms, unsigned timeout_ms, CicFwDiagReply *out)
{
    unsigned char b[CF_WIRE_REP_MAX > CF_WIRE_REQ_MAX ? CF_WIRE_REP_MAX : CF_WIRE_REQ_MAX];
    int req_len = build(b, target, steps, count, max_age_ms, timeout_ms, c->background != 0), attempt;
    memset(out, 0, sizeof *out);
    if (req_len < 0) return -1;
    for (attempt = 0; attempt < 2; ++attempt) {
        int fresh = c->sock < 0, n;
        if (fresh && connect_service(c)) return -1;
        if (cf_send_all((CfSock)c->sock, b, (unsigned)req_len)) {
            cicfw_diagc_close(c);
            if (!fresh && !cancelled(c)) continue;
            return -1;
        }
        n = cf_recv_frame((CfSock)c->sock, b, sizeof b, c->limit_ms ? c->limit_ms : REPLY_LIMIT_MS, c->cancel);
        if (n < (int)CF_WIRE_REP_HEAD || b[2] != 'C' || b[3] != 'R' || b[4] != 1) {
            cicfw_diagc_close(c);
            /* Retry once only on a dropped stale connection (n < 0), never after a full timeout (n == 0)
             * or a malformed reply frame (n > 0). */
            if (n < 0 && !fresh && !cancelled(c)) {
                req_len = build(b, target, steps, count, max_age_ms, timeout_ms, c->background != 0);
                if (req_len >= 0) continue;
            }
            return -1;
        }
        out->nrc = b[6];
        out->cached = b[7];
        out->age_ms = cf_get32(b + 8);
        out->size = (unsigned)n - CF_WIRE_REP_HEAD;
        memcpy(out->bytes, b + CF_WIRE_REP_HEAD, out->size);
        return b[5] == 0xffu ? -1 : (int)b[5];
    }
    return -1;
}

int cicfw_diagc_query(CicFwDiagClient *c, unsigned target, const CicFwDiagStep *steps, unsigned count,
                      unsigned max_age_ms, unsigned timeout_ms, CicFwDiagReply *out)
{
    if (count) return ask(c, target, steps, count, max_age_ms, timeout_ms, out);
    memset(out, 0, sizeof *out);
    return -1;
}

int cicfw_diagc_ready(CicFwDiagClient *c, CicFwDiagReply *out) { return ask(c, 0, 0, 0, 0, 1000u, out); }

int cicfw_diagc_identify_all(CicFwDiagClient *c, unsigned target, const unsigned char *req, unsigned size,
                             CicFwDiagIdent *out, unsigned max, unsigned response_ms, unsigned idle_ms)
{
    CicFwDiagStep step;
    unsigned char *b;
    unsigned at = CF_WIRE_REP_HEAD, i, count = 0;
    int req_len, n = -1, rc = -1, attempt;
    if (!req || !cf_ident(req, size) || !(b = (unsigned char *)malloc(CF_WIRE_ALL_MAX))) return -1;
    step.bytes = req;
    step.size = size;
    req_len = build(b, target, &step, 1, idle_ms, response_ms, c->background != 0);
    if (req_len < 0) goto end;
    for (attempt = 0; attempt < 2; ++attempt) {
        int fresh = c->sock < 0;
        if (fresh && connect_service(c)) goto end;
        b[3] = 'A';
        if (cf_send_all((CfSock)c->sock, b, (unsigned)req_len)) {
            cicfw_diagc_close(c);
            if (!fresh && !cancelled(c)) continue;
            goto end;
        }
        n = cf_recv_frame((CfSock)c->sock, b, CF_WIRE_ALL_MAX, c->limit_ms ? c->limit_ms : REPLY_LIMIT_MS, c->cancel);
        if (n >= (int)CF_WIRE_REP_HEAD && b[2] == 'C' && b[3] == 'A' && b[4] == 1) break;
        cicfw_diagc_close(c);
        if (n < 0 && !fresh && !cancelled(c)) {
            req_len = build(b, target, &step, 1, idle_ms, response_ms, c->background != 0);
            if (req_len >= 0) continue;
        }
        goto end;
    }
    if (attempt == 2) goto end;
    if (b[5]) goto end;
    for (i = 0; i < b[6] && count < max; ++i, ++count) {
        if (at + 2u > (unsigned)n || b[at + 1] > CICFW_DIAGC_ALL_BYTES || at + 2u + b[at + 1] > (unsigned)n) goto lost;
        out[count].source = b[at];
        out[count].size = b[at + 1];
        memcpy(out[count].bytes, b + at + 2, b[at + 1]);
        at += 2u + b[at + 1];
    }
    rc = (int)count;
    goto end;
lost:
    cicfw_diagc_close(c);
end:
    free(b);
    return rc;
}
