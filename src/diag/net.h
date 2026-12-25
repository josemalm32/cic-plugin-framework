/* Loopback sockets for the diagnosis service and its client (QNX, Linux and host tests on Windows). */
#ifndef CICFW_DIAG_NET_H
#define CICFW_DIAG_NET_H
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
typedef SOCKET CfSock;
#define CF_BADSOCK INVALID_SOCKET
#define cf_sock_close closesocket
#define cf_nap(ms) Sleep(ms)
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
typedef int CfSock;
#define CF_BADSOCK (-1)
#define cf_sock_close close
#define cf_nap(ms) usleep((ms) * 1000u)
#endif
#include "cicfw/diagc.h"

/* Wire format, big-endian, every frame preceded by its u16 length (length included).
 * Request: "CQ" 1, target, steps, u32 max_age_ms, u16 timeout_ms, then {u8 size, bytes} per step.
 *          The top bit of timeout_ms marks a background request; an older service only sees a long timeout.
 *          Without steps: open the connection to the car, the reply has a text.
 * Reply:   "CR" 1, result (0 1 2, FF = error), nrc, cached, u32 age_ms, reply bytes.
 *          FF: nrc is the reason (CICFW_DIAGC_*) and the bytes are a text.
 * Identify all: "CA" 1 with one step, max_age_ms = idle_ms; its reply is "CA" 1, result (0, FF), count, 0, u32 0,
 *          then {source, size, bytes} per ECU. */
#define CF_WIRE_REQ_HEAD 13u
#define CF_WIRE_REP_HEAD 12u
#define CF_WIRE_BACKGROUND 0x8000u
#define CF_WIRE_REQ_MAX (CF_WIRE_REQ_HEAD + CICFW_DIAGC_STEPS * (1u + CICFW_DIAGC_STEP_MAX))
#define CF_WIRE_ALL_MAX (CF_WIRE_REP_HEAD + CICFW_DIAGC_ALL_MAX * (2u + CICFW_DIAGC_ALL_BYTES))
#define CF_WIRE_REP_MAX (CF_WIRE_REP_HEAD + CICFW_DIAG_MAX)

static void cf_put16(unsigned char *b, unsigned v) { b[0] = (unsigned char)(v >> 8); b[1] = (unsigned char)v; }
static void cf_put32(unsigned char *b, unsigned v) { cf_put16(b, v >> 16); cf_put16(b + 2, v & 0xffffu); }
static unsigned cf_get16(const unsigned char *b) { return (unsigned)b[0] << 8 | b[1]; }
static unsigned cf_get32(const unsigned char *b) { return cf_get16(b) << 16 | cf_get16(b + 2); }

/* Identification of an ECU: 1 KWP, 2 UDS, 0 any other request. */
static int cf_ident(const unsigned char *r, unsigned n)
{
    if (n == 2u && r[0] == 0x1a && r[1] == 0x80) return 1;
    return n == 3u && r[0] == 0x22 && r[1] == 0xf1 && r[2] == 0x50 ? 2 : 0;
}

/* 1 readable, 0 timeout, -1 error. */
static int cf_readable(CfSock s, unsigned ms)
{
    fd_set f;
    struct timeval t;
    int r;
    FD_ZERO(&f);
    FD_SET(s, &f);
    t.tv_sec = (long)(ms / 1000u);
    t.tv_usec = (long)(ms % 1000u) * 1000L;
    r = select((int)s + 1, &f, 0, 0, &t);
#ifndef _WIN32
    if (r < 0 && errno == EINTR) return 0;
#endif
    return r;
}

static int cf_send_all(CfSock s, const unsigned char *b, unsigned n)
{
    while (n) {
        int r = (int)send(s, (const char *)b, n, 0);
#ifndef _WIN32
        if (r < 0 && errno == EINTR) continue;
#endif
        if (r <= 0) return -1;
        b += r;
        n -= (unsigned)r;
    }
    return 0;
}

/* One frame. Gives up after limit_ms (0 = wait for ever) or when *stop is set.
 * Returns its length, 0 on timeout before the first byte, -1 otherwise. */
static int cf_recv_frame(CfSock s, unsigned char *b, unsigned cap, unsigned limit_ms, const volatile int *stop)
{
    unsigned have = 0, want = 2;
    cicfw_u32 start = cicfw_clock_ms();
    while (have < want) {
        int r = cf_readable(s, 100u);
        if (r < 0 || (stop && *stop)) return -1;
        if (!r) {
            if (limit_ms && cicfw_clock_ms() - start >= limit_ms) return have ? -1 : 0;
            continue;
        }
        r = (int)recv(s, (char *)b + have, want - have, 0);
#ifndef _WIN32
        if (r < 0 && errno == EINTR) continue;
#endif
        if (r <= 0) return -1;
        have += (unsigned)r;
        if (have == 2u && want == 2u) {
            want = cf_get16(b);
            if (want < 5u || want > cap) return -1;
        }
    }
    return (int)have;
}
#endif
