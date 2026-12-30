/* MOIP diagnosis transport. Protocol derived from MOIP-IOC-USB 1.6, which got
 * JBE replies in the car (CICD16.TXT, 2026-12-20). See include/cicfw/diag.h. */
#include "cicfw/diag.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
typedef SOCKET Sock;
#define CLOSESOCK closesocket
#define BADSOCK INVALID_SOCKET
cicfw_u32 cicfw_clock_ms(void) { return (cicfw_u32)GetTickCount(); }
static int set_nonblock(Sock s) { u_long one = 1; return ioctlsocket(s, FIONBIO, &one); }
static int in_progress(void) { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
static int retry(void) { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINTR; }
#else
#include <unistd.h>
#include <time.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
typedef int Sock;
#define CLOSESOCK close
#define BADSOCK (-1)
cicfw_u32 cicfw_clock_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (cicfw_u32)t.tv_sec * 1000u + (cicfw_u32)(t.tv_nsec / 1000000L);
}
static int set_nonblock(Sock s) { int f = fcntl(s, F_GETFL, 0); return f < 0 ? -1 : fcntl(s, F_SETFL, f | O_NONBLOCK); }
static int in_progress(void) { return errno == EINPROGRESS || errno == EAGAIN; }
static int retry(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
#endif

typedef unsigned char Byte;

static long left_ms(cicfw_u32 deadline)
{
    return (long)(int)(deadline - cicfw_clock_ms());
}

/* ---- allowlist ---------------------------------------------------------- */

int cicfw_diag_allowed(const unsigned char *r, unsigned n)
{
    if (!r || !n || n > 128u) return 0;
    switch (r[0]) {
    case 0x1a: return n == 2;                 /* KWP readEcuIdentification */
    case 0x21: return n == 2;                 /* KWP readDataByLocalId */
    case 0x22: return n >= 3 && (n & 1u);     /* one or more 2-byte DIDs */
    case 0x17: return n >= 1 && n <= 3;       /* KWP readStatusOfDTC */
    case 0x18: return n >= 2 && n <= 4;       /* KWP readDTCByStatus */
    case 0x19:                                /* UDS readDTCInformation */
        return n >= 2 && (r[1] == 0x01 || r[1] == 0x02 || r[1] == 0x04 ||
                          r[1] == 0x06 || r[1] == 0x0a);
    case 0x3e: return n == 2 && (r[1] == 0x00 || r[1] == 0x80 || r[1] == 0x01 || r[1] == 0x02);
    case 0x2c:
        /* KWP DDE live values: 2C 10 <id16>... -> 6C 10 <data> (read only). */
        if (n >= 4 && r[1] == 0x10) return (n - 2u) % 2u == 0 && n <= 2u + 2u * 16u;
        /* KWP block F0 in ECU RAM, read with 21 F0: 04 clears it, {02 position size id16 01}... defines it. */
        if (n >= 3 && r[1] == 0xf0) {
            unsigned i, at = 1;
            if (n == 3) return r[2] == 0x04;
            if ((n - 2u) % 6u) return 0;
            for (i = 2; i < n; at += r[i + 2], i += 6)
                if (r[i] != 2 || r[i + 1] != at || (r[i + 2] != 1 && r[i + 2] != 2 && r[i + 2] != 4) || r[i + 5] != 1) return 0;
            return 1;
        }
        /* UDS dynamic DID, ECU RAM only. */
        if (n < 4 || (r[2] != 0xf2 && r[2] != 0xf3)) return 0;
        if (r[1] == 0x03) return n == 4;      /* clear */
        if (r[1] == 0x01) return n >= 8 && (n - 4u) % 4u == 0; /* define by DID */
        return 0;
    default: return 0;
    }
}

int cicfw_diag_clear_allowed(const unsigned char *r, unsigned n)
{
    if (!r || r[0] != 0x14) return 0;
    if (n == 3) return r[1] == 0xff && (r[2] == 0x00 || r[2] == 0xff);
    if (n == 4) return r[1] == 0xff && r[2] == 0xff && r[3] == 0xff;
    return 0;
}

static int request_ok(const unsigned char *r, unsigned n)
{
    return cicfw_diag_allowed(r, n) || cicfw_diag_clear_allowed(r, n);
}

/* ---- framing ------------------------------------------------------------ */

/* Request: len16 type 02 sub DB 0000 FB 06 inst <tester> FktID 0050 OpType 00 00,
 * then payload tester target service... */
int cicfw_moip_build_request(unsigned char *o, unsigned cap, unsigned tester, unsigned target,
                             const unsigned char *req, unsigned n)
{
    unsigned k = 14u + n;
    if (!o || !req || !n || target > 0xffu || tester > 0xffu || target == tester || k > cap || k > 0xffffu)
        return -1;
    o[0] = (Byte)(k >> 8); o[1] = (Byte)k; o[2] = 2; o[3] = 0xdb; o[4] = 0; o[5] = 0;
    o[6] = 6; o[7] = (Byte)tester; o[8] = 0; o[9] = 0x50; o[10] = 0; o[11] = 0;
    o[12] = (Byte)tester; o[13] = (Byte)target;
    memcpy(o + 14, req, n);
    return (int)k;
}

int cicfw_moip_parse(const unsigned char *b, unsigned len, unsigned tester, CicFwMoipEvent *ev)
{
    unsigned i;
    memset(ev, 0, sizeof *ev);
    if (len < 4u || (unsigned)(b[0] << 8 | b[1]) != len) return -1;
    if (b[2] == 6) {
        if (len != 8u) return -1;
        ev->type = CICFW_MOIP_EV_VERSION;
        ev->a = b[4] << 8 | b[5]; ev->b = b[6] << 8 | b[7];
        return 0;
    }
    if (b[2] == 3 && len == 4u) {
        ev->type = CICFW_MOIP_EV_STATUS;
        ev->a = (b[3] == 4) ? 1 : (b[3] == 5 || b[3] == 2) ? 0 : -1;
        return 0;
    }
    if (b[2] != 2 || b[3] != 0xdb || len < 12u) return 0;
    /* Registry: FB 02 / FktID 0A00|0A01 / op 0C. */
    if (!b[4] && !b[5] && b[6] == 2 && b[8] == 10 && b[9] <= 1 && b[10] == 12 && !b[11]) {
        int change = b[9] ? 4 : (len > 12u ? b[12] : -1);
        i = b[9] ? 12u : 13u;
        /* An unusual registry notice says nothing about our requests: skip it. */
        if (change < 0 || change > 4 || (len - i) % 4u) return 0;
        if (change < 2 && i != len) return 0;
        ev->type = CICFW_MOIP_EV_REGISTRY; ev->a = change; ev->b = 0;
        for (; i < len; i += 4u)
            if (b[i + 2] == 6 && b[i + 3] == tester) ev->b = change >= 3;
        return 0;
    }
    /* Diagnosis channel 06/<tester> FktID 0050. */
    if (b[6] == 6 && b[7] == tester && !b[8] && b[9] == 0x50) {
        switch (b[10]) {
        case 0x0c: case 0x0d:
            if (len < 15u) return 0;
            ev->type = CICFW_MOIP_EV_DIAG;
            ev->frame.source = b[12]; ev->frame.target = b[13];
            ev->frame.size = len - 14u > CICFW_DIAG_MAX ? CICFW_DIAG_MAX : len - 14u; /* long reply: truncated */
            memcpy(ev->frame.bytes, b + 14, ev->frame.size);
            return 0;
        case 0x0a: case 0x0b:
            ev->type = CICFW_MOIP_EV_PROCESSING; return 0;
        case 0x0f:
            ev->type = CICFW_MOIP_EV_ERROR;
            ev->a = len > 12u ? b[12] : 0; ev->b = len > 13u ? b[13] : 0; return 0;
        case 0x09:
            ev->type = CICFW_MOIP_EV_ERROR;
            ev->a = len > 14u ? b[14] : 0; ev->b = len > 15u ? b[15] : 0; return 0;
        default: return 0;
        }
    }
    return 0;
}

/* ---- socket ------------------------------------------------------------- */

static int wait_sock(Sock s, int wr, cicfw_u32 deadline)
{
    for (;;) {
        fd_set f; struct timeval t; int r; long left = left_ms(deadline);
        if (left <= 0) return 0;
        FD_ZERO(&f); FD_SET(s, &f);
        t.tv_sec = left / 1000; t.tv_usec = (left % 1000) * 1000;
        r = select((int)s + 1, wr ? NULL : &f, wr ? &f : NULL, NULL, &t);
        if (r >= 0) return r > 0;
        if (!retry()) return -1;
    }
}

static int xfer(Sock s, Byte *b, unsigned n, int wr, cicfw_u32 deadline)
{
    while (n) {
        int r = wait_sock(s, wr, deadline);
        if (r <= 0) return r;
        r = wr ? send(s, (char *)b, (int)n, 0) : recv(s, (char *)b, (int)n, 0);
        if (r == 0) return -1;
        if (r < 0) { if (retry()) continue; return -1; }
        b += r; n -= (unsigned)r;
    }
    return 1;
}

/* Registry frame already validated by cicfw_moip_parse: keep the 06/xx instances. */
static void track_models(CicFwMoip *m, unsigned len, int change)
{
    unsigned i = m->rx[9] ? 12u : 13u;
    if (change == 4) memset(m->models, 0, sizeof m->models);
    for (; i + 3u < len; i += 4u) {
        unsigned inst = m->rx[i + 3];
        if (m->rx[i + 2] != 6) continue;
        if (change >= 3) m->models[inst >> 3] |= (Byte)(1u << (inst & 7u));
        else m->models[inst >> 3] &= (Byte)~(1u << (inst & 7u));
    }
}

/* 1 event, 0 timeout, -1 I/O or malformed. */
static int next_event(CicFwMoip *m, CicFwMoipEvent *ev, cicfw_u32 deadline)
{
    Sock s = (Sock)m->sock;
    unsigned len;
    int r = xfer(s, m->rx, 4, 0, deadline);
    if (r <= 0) return r;
    len = (unsigned)m->rx[0] << 8 | m->rx[1];
    if (len < 4u) return -1;
    if (len > sizeof m->rx) {                   /* larger than any frame we use: read past it */
        cicfw_u32 limit = cicfw_clock_ms() + 2000u;
        for (len -= 4u; len; len -= (unsigned)r) {
            r = len > sizeof m->rx ? (int)sizeof m->rx : (int)len;
            if (xfer(s, m->rx, (unsigned)r, 0, limit) != 1) return -1;
        }
        memset(ev, 0, sizeof *ev);
        return 1;
    }
    /* A frame header was read: finish it even past the caller's deadline. */
    if (len > 4u && xfer(s, m->rx + 4, len - 4u, 0, cicfw_clock_ms() + 1000u) != 1) return -1;
    if (cicfw_moip_parse(m->rx, len, m->tester, ev)) return -1;
    switch (ev->type) {
    case CICFW_MOIP_EV_VERSION: if (ev->a != 1) return -1; break;
    case CICFW_MOIP_EV_STATUS: if (ev->a >= 0) m->network = ev->a; break;
    case CICFW_MOIP_EV_REGISTRY:
        if (ev->a == 4) m->snapshot = 1;
        track_models(m, len, ev->a);
        if (ev->a == 4 || ev->a < 2 || ev->b) m->gateway = ev->b;
        break;
    case CICFW_MOIP_EV_ERROR: m->most_error = (unsigned)ev->a; m->most_info = (unsigned)ev->b; break;
    default: break;
    }
    return 1;
}

void cicfw_moip_close(void *ctx)
{
    CicFwMoip *m = (CicFwMoip *)ctx;
    if (!m) return;
    if (m->sock >= 0) {
        CLOSESOCK((Sock)m->sock);
#ifdef _WIN32
        WSACleanup();
#endif
    }
    m->sock = -1; m->registered = 0;
}

int cicfw_moip_open(CicFwMoip *m, unsigned port, cicfw_u32 deadline)
{
    return cicfw_moip_open_as(m, port, CICFW_DIAG_TESTER, deadline);
}

static int open_session(CicFwMoip *m, unsigned port, unsigned tester, int need_listed, cicfw_u32 deadline);

int cicfw_moip_open_as(CicFwMoip *m, unsigned port, unsigned tester, cicfw_u32 deadline)
{
    return open_session(m, port, tester, tester == CICFW_DIAG_TESTER, deadline);
}

static int open_session(CicFwMoip *m, unsigned port, unsigned tester, int need_listed, cicfw_u32 deadline)
{
    static const Byte hello[] = {0, 8, 6, 0xdb, 0, 1, 0, 2};   /* version offer 1.2 */
    static const Byte regready[] = {0, 4, 1, 9};
    Byte model[] = {0, 8, 1, 0, 5, 6, 0, 0};
    struct sockaddr_in a; Sock s; int e = 0; CicFwMoipEvent ev;
    cicfw_u32 settle;
#ifdef _WIN32
    int el = sizeof e; WSADATA ws;
    if (WSAStartup(MAKEWORD(2, 2), &ws)) return -1;
#else
    socklen_t el = sizeof e;
#endif
    memset(m, 0, sizeof *m);
    m->sock = -1; m->network = -1;
    if (!tester || tester > 0xfeu) goto fail_noclose;
    m->tester = tester; model[6] = (Byte)tester;
    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BADSOCK) goto fail_noclose;
    m->sock = (long)s;
#ifndef _WIN32
    if (s >= FD_SETSIZE) goto fail;
#endif
    if (set_nonblock(s)) goto fail;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((unsigned short)(port ? port : CICFW_MOIP_PORT));
    a.sin_addr.s_addr = htonl(0x7f000001UL);
    if (connect(s, (struct sockaddr *)&a, sizeof a)) {
        if (!in_progress() || wait_sock(s, 1, deadline) <= 0 ||
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&e, &el) || e) goto fail;
    }
    if (xfer(s, (Byte *)hello, sizeof hello, 1, deadline) != 1) goto fail;
    if (xfer(s, (Byte *)regready, sizeof regready, 1, deadline) != 1) goto fail;
    /* Wait for the registry with 06/<tester> and network on (status 04). In
     * 1.7 the run that registered while network was still unknown (01) lost
     * its socket on TX; the run that saw 04 first could send. */
    while (!(m->snapshot && m->network == 1 && (m->gateway || !need_listed))) {
        int r = next_event(m, &ev, deadline);
        if (r < 0) goto fail;
        if (r == 0) { cicfw_moip_close(m); return m->network == 0 ? -2 : -3; }
    }
    m->listed = m->gateway;
    if (xfer(s, model, sizeof model, 1, deadline) != 1) goto fail;
    m->registered = 1;
    /* 1.6 observed 2 s before TX; replies came back. Keep that settle. */
    settle = cicfw_clock_ms() + 2000u;
    for (;;) {
        int r = next_event(m, &ev, settle);
        if (r < 0) goto fail;
        if (r == 0) break;
        if (m->network == 0) { cicfw_moip_close(m); return -2; }
        /* Losing 06/<tester> here can be the farewell of our own previous session. */
    }
    return 0;
fail:
    cicfw_moip_close(m);
    return -1;
fail_noclose:
#ifdef _WIN32
    WSACleanup();
#endif
    return -1;
}

int cicfw_moip_send(void *ctx, unsigned target, unsigned tester,
                    const unsigned char *req, unsigned n, cicfw_u32 deadline)
{
    CicFwMoip *m = (CicFwMoip *)ctx;
    Byte buf[14 + 128];
    int k;
    if (!m || m->sock < 0 || !m->registered || tester != m->tester) return -1;
    if (!request_ok(req, n)) return -1;
    k = cicfw_moip_build_request(buf, sizeof buf, m->tester, target, req, n);
    if (k < 0) return -1;
    m->most_error = 0; m->most_info = 0;
    return xfer((Sock)m->sock, buf, (unsigned)k, 1, deadline) == 1 ? 0 : -1;
}

int cicfw_moip_receive(void *ctx, CicFwDiagFrame *frame, cicfw_u32 deadline)
{
    CicFwMoip *m = (CicFwMoip *)ctx;
    CicFwMoipEvent ev;
    if (!m || m->sock < 0) return -1;
    for (;;) {
        int r = next_event(m, &ev, deadline);
        if (r <= 0) return r;
        if (m->network == 0) return -1;
        /* 04/0C: a reply (OpType 0C) that came back to the gateway. A request goes out as OpType 0, so this says
         * nothing about ours: its reply may still come, or be the one before. Without a reply it stays in most_error. */
        if (ev.type == CICFW_MOIP_EV_ERROR && ev.a == 4 && ev.b == 0x0c) continue;
        if (ev.type == CICFW_MOIP_EV_ERROR) return -1;
        if (ev.type == CICFW_MOIP_EV_DIAG) { *frame = ev.frame; return 1; }
    }
}

static void add_note(char *note, unsigned size, const char *format, ...)
{
    va_list args;
    unsigned used;
    if (!note || !size) return;
    used = (unsigned)strlen(note);
    if (used + 1u >= size) return;
    va_start(args, format);
    vsnprintf(note + used, size - used, format, args);
    va_end(args);
    note[size - 1u] = 0;
}

/* First target that answers anything to an identification request, or -1.
 * Silence keeps the session open; an I/O or MOST error ends the probe. */
static int probe_route(CicFwMoip *m, int engine_only)
{
    static const struct { Byte target, size, req[3]; } probe[] = {
        {0x12, 2, {0x1a, 0x80, 0}}, {0x12, 3, {0x22, 0xf1, 0x50}},
        {0x40, 2, {0x1a, 0x80, 0}}, {0x40, 3, {0x22, 0xf1, 0x50}},
        {0x10, 3, {0x22, 0xf1, 0x50}}};
    static CicFwDiagFrame f;                       /* 0.5 KiB: keep it off small stacks */
    unsigned i, guard;
    for (i = 0; i < (engine_only ? 2u : sizeof probe / sizeof probe[0]); i++) {
        cicfw_u32 deadline;
        if (cicfw_moip_send(m, probe[i].target, m->tester, probe[i].req, probe[i].size,
                            cicfw_clock_ms() + 1000u)) return -1;
        deadline = cicfw_clock_ms() + 500u;
        for (guard = 0; guard < 64u; guard++) {
            int r = cicfw_moip_receive(m, &f, deadline);
            if (r < 0) return -1;
            if (!r) break;
            if (f.target == m->tester && f.size &&
                (f.source == 0x12 || f.source == 0x40 || f.source == 0x10)) return (int)f.source;
        }
    }
    return -1;
}

int cicfw_moip_open_auto(CicFwMoip *m, unsigned port, unsigned *route, unsigned each_ms,
                         char *note, unsigned note_size)
{
    return cicfw_moip_open_prefer(m, port, CICFW_DIAG_TESTER, route, each_ms, note, note_size);
}

int cicfw_moip_open_prefer(CicFwMoip *m, unsigned port, unsigned prefer, unsigned *route,
                           unsigned each_ms, char *note, unsigned note_size)
{
    CicFwMoipRoutes r;
    int rc;
    memset(&r, 0, sizeof r);
    r.main = *route;
    rc = cicfw_moip_open_routes(m, port, prefer, &r, each_ms, note, note_size);
    *route = r.main;
    return rc;
}

/* A body ECU answered but not the engine: F2 goes next, and the twin of F7 or FA, which reaches the
 * same ECUs, is left out. Returns the new number of candidates. */
static unsigned engine_next(Byte *candidate, unsigned n, unsigned at)
{
    unsigned i, twin = candidate[at] == 0xfau ? CICFW_DIAG_TESTER : candidate[at] == CICFW_DIAG_TESTER ? 0xfau : 0u;
    for (i = at + 1u; twin && i < n; i++)
        if (candidate[i] == twin) { memmove(candidate + i, candidate + i + 1, n - i - 1u); n--; break; }
    for (i = at + 1u; i < n; i++)
        if (candidate[i] == 0xf2u) {
            memmove(candidate + at + 2, candidate + at + 1, i - at - 1u);
            candidate[at + 1u] = 0xf2u;
            break;
        }
    return n;
}

int cicfw_moip_open_routes(CicFwMoip *m, unsigned port, unsigned prefer, CicFwMoipRoutes *routes,
                           unsigned each_ms, char *note, unsigned note_size)
{
    Byte candidate[12] = {CICFW_DIAG_TESTER, 0xfa, 0xf4};
    unsigned n = 3, i, j, best = 0, usable = 0, listed = 0;
    int first = 0, swapped = 0;
    if (note && note_size) note[0] = 0;
    if (prefer == 0xfau) { candidate[0] = 0xfa; candidate[1] = CICFW_DIAG_TESTER; }
    if (routes->main) {
        int rc = open_session(m, port, routes->main, 0, cicfw_clock_ms() + each_ms);
        if (rc) add_note(note, note_size, "tester %02X open=%d net=%d", routes->main, rc, m->network);
        return rc;
    }
    routes->other = 0;
    routes->engine = 0;
    for (i = 0; i < n; i++) {
        int rc = open_session(m, port, candidate[i], 0, cicfw_clock_ms() + each_ms), reply = -1;
        if (m->snapshot && !listed) {
            listed = 1;
            add_note(note, note_size, "registry 06:");
            for (j = 0; j < 256u; j++) {
                unsigned k;
                if (!(m->models[j >> 3] & (1u << (j & 7u)))) continue;
                add_note(note, note_size, " %02X", j);
                for (k = 0; k < n && candidate[k] != j; k++) {}
                if (k == n && j >= 0xe0u && j < 0xffu && n < sizeof candidate) candidate[n++] = (Byte)j;
            }
        }
        if (rc) {
            add_note(note, note_size, "; %02X open=%d net=%d", candidate[i], rc, m->network);
            if (!first) first = rc;
            if (!m->snapshot || m->network != 1) {              /* service problem, not a route one */
                if (!best) return first;
                break;
            }
            continue;
        }
        if (!i && !swapped && !m->listed && (m->models[candidate[1] >> 3] & (1u << (candidate[1] & 7u)))) {
            Byte other = candidate[0];              /* only the other one is offered: start with it */
            candidate[0] = candidate[1];
            candidate[1] = other;
            swapped = 1;
            cicfw_moip_close(m);
            i--;                                    /* wraps to 0 with the i++ of the loop */
            continue;
        }
        if (!usable) usable = candidate[i];
        reply = probe_route(m, best != 0);
        if (reply < 0) add_note(note, note_size, "; %02X silent err=%02X", candidate[i], m->most_error);
        else add_note(note, note_size, "; %02X reply=%02X", candidate[i], (unsigned)reply);
        if (reply == 0x12) {
            routes->main = candidate[i];
            routes->other = best;
            routes->engine = 1;
            return 0;
        }
        if (reply >= 0 && !best) {
            best = candidate[i];
            n = engine_next(candidate, n, i);
        }
        cicfw_moip_close(m);
    }
    if (best) routes->main = best;
    else if (!(best = usable)) return first ? first : -1;
    return open_session(m, port, best, 0, cicfw_clock_ms() + each_ms);
}

#define PENDING_MAX_MS 30000u /* an ECU that keeps asking for time (7F xx 78) is left after this */

int cicfw_diag_query(CicFwMoip *m, unsigned target, const unsigned char *req, unsigned n,
                     CicFwDiagFrame *reply, unsigned *nrc,
                     unsigned response_ms, unsigned pending_ms)
{
    cicfw_u32 deadline, sent;
    unsigned guard;
    if (nrc) *nrc = 0;
    if (!request_ok(req, n)) return -1;
    if (m->sock < 0 && cicfw_moip_open_as(m, 0, m->tester ? m->tester : CICFW_DIAG_TESTER,
                                          cicfw_clock_ms() + 8000u)) return -1;
    if (cicfw_moip_send(m, target, m->tester, req, n, cicfw_clock_ms() + 1000u)) goto fail;
    sent = cicfw_clock_ms();
    deadline = sent + response_ms;
    for (guard = 0; guard < 256u; guard++) {
        int r = cicfw_moip_receive(m, reply, deadline);
        if (r == 0) { cicfw_moip_close(m); return 2; }
        if (r < 0) goto fail;
        if (reply->source != target || reply->target != m->tester) continue;
        if (reply->size == 3 && reply->bytes[0] == 0x7f && reply->bytes[1] == req[0]) {
            if (reply->bytes[2] == 0x78) {
                if (cicfw_clock_ms() - sent >= PENDING_MAX_MS) { cicfw_moip_close(m); return 2; }
                deadline = cicfw_clock_ms() + pending_ms;
                continue;
            }
            if (nrc) *nrc = reply->bytes[2];
            return 1;
        }
        if (reply->size >= 1 && reply->bytes[0] == (unsigned char)(req[0] + 0x40)) return 0;
    }
fail:
    cicfw_moip_close(m);
    return -1;
}

int cicfw_diag_collect(CicFwMoip *m, unsigned target, const unsigned char *req, unsigned n,
                       CicFwDiagFrame *frames, unsigned max,
                       unsigned response_ms, unsigned idle_ms)
{
    cicfw_u32 deadline, sent;
    unsigned count = 0, guard;
    if (!m || !frames || !max || !request_ok(req, n)) return -1;
    if (m->sock < 0) {
        if (cicfw_moip_open_as(m, 0, m->tester ? m->tester : CICFW_DIAG_TESTER,
                               cicfw_clock_ms() + 8000u)) return -1;
    }
    if (cicfw_moip_send(m, target, m->tester, req, n, cicfw_clock_ms() + 1000u)) goto fail;
    sent = cicfw_clock_ms();
    deadline = sent + response_ms;
    for (guard = 0; guard < 1024u && count < max; guard++) {
        CicFwDiagFrame f;
        int r = cicfw_moip_receive(m, &f, deadline);
        if (r == 0) break;
        if (r < 0 && m->most_error) { m->most_error = 0; continue; } /* one ECU's error, others still answer */
        if (r < 0) goto fail;
        if (f.target != m->tester || !f.size) continue;
        if (f.size == 3 && f.bytes[0] == 0x7f && f.bytes[1] == req[0]) {
            if (f.bytes[2] == 0x78) {
                if (cicfw_clock_ms() - sent >= PENDING_MAX_MS) break;
                deadline = cicfw_clock_ms() + 5000u;
                continue;
            }
        } else if (f.bytes[0] != (unsigned char)(req[0] + 0x40)) {
            continue;
        }
        frames[count++] = f;
        deadline = cicfw_clock_ms() + idle_ms;
    }
    return (int)count;
fail:
    cicfw_moip_close(m);
    return -1;
}
