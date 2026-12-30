/* cfwdiagd: the shared diagnosis service (include/cicfw/diagc.h).
 *
 * One thread per client, one worker. The worker owns the MOIP session (a second one on cars where no tester
 * reaches every ECU) and runs one
 * request sequence at a time, with a pause between them. Requests of the app on the screen go
 * first, but one in background never waits longer than AGED_MS for its turn. Clients wait for
 * their job; equal jobs are merged and answers are kept for later clients. The process is started by the first client and ends
 * by itself after a minute without clients.
 *   cfwdiagd [-p moip-port] [-l listen-port] */
#include "diag/net.h"
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#ifdef __QNXNTO__
#include <sys/stat.h>
#endif

#define MAX_CLIENTS 12
#define MAX_JOBS    MAX_CLIENTS /* a client has one request at a time */
#define MAX_CACHE   64
#define KEY_MAX     (2u + CICFW_DIAGC_STEPS * (1u + CICFW_DIAGC_STEP_MAX))
#define SILENT_MS   2000u  /* an ECU that did not answer is not asked the same again so soon */
#define REOPEN_MS   3000u  /* wait after the MOIP service refused a session */
#define RELEASE_MS  15000u /* idle time before the MOIP session is given back */
#define EXIT_MS     60000u
#define PENDING_MS  5000u
#ifndef STALL_MS
#define STALL_MS 30000u /* an ECU that keeps asking for time does not hold the others longer */
#endif
/* Pace, counted from the end of the previous request. */
#define GAP_MS      10u    /* always: leaves room for the CIC's own messages */
#define BACK_GAP_MS 100u   /* between two in background */
#define QUIET_MS    50u    /* background waits this long for the next request of the screen */
#define AGED_MS     300u   /* background waiting this long goes next */
#define NAP_MS      5u
/* No ECU answered yet and the route is not proven (ignition off): look for it again. */
#define ROUTE_SILENCES 4u
#define ROUTE_AGAIN_MS 30000u
/* A session that did answer and now only gives errors or silence is opened again; no answer after that either: new search. */
#define DEAF_REQUESTS 6u
#ifndef DEAF_MS
#define DEAF_MS 5000u
#endif
/* F7 is what apps with their own session use; FA reaches the same ECUs. */
#define SERVICE_TESTER 0xfau
/* Build51 recovery test: only explicit engine-data read failures; successful identification
 * and unrelated ECU responses must not hide a broken telemetry path. */
#define ENGINE_DATA_FAILURES 2u
#define ENGINE_DATA_MIN_MS  2500u
#define ENGINE_DATA_WINDOW  30000u
#define ENGINE_ERROR_BURST  3u
#define ENGINE_REOPEN_GAP   12000u
#define ENGINE_ROUTE_GAP    30000u

typedef struct {
    int result;
    unsigned nrc, size;
    cicfw_u32 stamp;
    unsigned char bytes[CICFW_DIAG_MAX];
} Answer;

enum { FREE, WAITING, RUNNING, DONE };
typedef struct {
    int state, shared;
    unsigned waiters, timeout, size, background;
    unsigned long order, client;
    unsigned all;               /* identify every ECU: idle_ms */
    cicfw_u32 since;
    unsigned char key[KEY_MAX]; /* target, steps, {size, bytes}... */
    Answer a;
} Job;
typedef struct {
    unsigned size;              /* 0 = unused */
    unsigned char key[KEY_MAX];
    Answer a;
} Stored;

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work = PTHREAD_COND_INITIALIZER, done = PTHREAD_COND_INITIALIZER;
#ifndef _WIN32
static clockid_t work_clock = CLOCK_REALTIME;
#endif
static Job jobs[MAX_JOBS];
static Stored cache[MAX_CACHE];
static unsigned long next_order, next_client;
static unsigned clients;
static cicfw_u32 last_use;
static unsigned moip_port;
/* Replies to "identify all": one such job at a time, held by its client. */
static pthread_mutex_t all_mx = PTHREAD_MUTEX_INITIALIZER;
static CicFwDiagIdent idents[CICFW_DIAGC_ALL_MAX];

/* ---- what may be shared ------------------------------------------------- */

static int defines(const unsigned char *r) { return r[0] == 0x2c && r[1] != 0x10; }
/* An ECU without a block may refuse to clear it: the definition that follows is still valid. */
static int clears_block(const unsigned char *r, unsigned n)
{
    return r[0] == 0x2c && ((r[1] == 0xf0 && n == 3u) || (r[1] == 0x03 && n == 4u));
}
static int block_read(const unsigned char *r, unsigned n)
{
    return (r[0] == 0x21 && n == 2u && r[1] >= 0xf0) || (r[0] == 0x22 && n >= 3u && (r[1] == 0xf2 || r[1] == 0xf3));
}

/* A lone read of a dynamic block depends on who defined it: only a sequence that also
 * defines it has a fixed meaning. Tester present and clear are never shared. */
static int shareable(const unsigned char *key, unsigned size)
{
    unsigned at = 2, defined = 0;
    while (at < size) {
        const unsigned char *r = key + at + 1;
        unsigned n = key[at];
        if (r[0] == 0x14 || r[0] == 0x3e) return 0;
        if (defines(r)) defined = 1;
        if (!defined && block_read(r, n)) return 0;
        at += 1u + n;
    }
    return size > 2u;
}

static int clears(const unsigned char *key, unsigned size)
{
    unsigned at;
    for (at = 2; at < size; at += 1u + key[at])
        if (key[at + 1] == 0x14) return 1;
    return 0;
}

static Stored *stored(const unsigned char *key, unsigned size)
{
    unsigned i;
    for (i = 0; i < MAX_CACHE; ++i)
        if (cache[i].size == size && !memcmp(cache[i].key, key, size)) return &cache[i];
    return 0;
}

static void keep(const Job *j)
{
    Stored *s = stored(j->key, j->size);
    cicfw_u32 now = cicfw_clock_ms();
    unsigned i;
    if (!s) {
        s = &cache[0];
        for (i = 0; i < MAX_CACHE; ++i) {
            if (!cache[i].size) { s = &cache[i]; break; }
            if (now - cache[i].a.stamp > now - s->a.stamp) s = &cache[i];
        }
    }
    s->size = j->size;
    memcpy(s->key, j->key, j->size);
    s->a = j->a;
}

/* ---- worker: the only one that talks to the car -------------------------- */

/* What is known of each ECU. Worker only. */
static unsigned char late[256];     /* a reply was missed in this session and may still come */
static unsigned char protocol[256]; /* identification it answers, as cf_ident() */
static unsigned long owner[256];    /* client that defined its dynamic block */
static CicFwMoipRoutes routes;
static unsigned silences;
static unsigned deaf;               /* requests of the main session without an answer since the last one */
static cicfw_u32 deaf_since;
static int renewed;                 /* it was opened again for that and nothing has answered yet */
static int heard;                   /* something answered in this session */
static int engine_silent;           /* the engine was asked and its route is not known */
static CicFwMoip second;            /* session of routes.other */
static unsigned char via[256];      /* session that reaches each ECU: 0 not known, 1 main, 2 second */

static int is_engine(unsigned target) { return target == 0x12u || target == 0x13u; }

typedef struct { unsigned count, burst, pending; cicfw_u32 since, last; } EngineFailures;
static EngineFailures engine_fail[2];
static unsigned engine_attempts;
static unsigned engine_prefer = SERVICE_TESTER;
static cicfw_u32 engine_last_reopen;
static int engine_reopened;

/* Bounded diagnostics, in the existing USB log export layout. Only worker writes. */
static void recovery_log(const char *format, ...)
{
    va_list args;
#ifdef __QNXNTO__
    const char *dir = "/mnt/hbdebug/cicfw/logs/cfwdiagd";
    const char *path = "/mnt/hbdebug/cicfw/logs/cfwdiagd/plugin.log";
    const char *old = "/mnt/hbdebug/cicfw/logs/cfwdiagd/plugin.log.1";
    struct stat st;
    FILE *f;
    (void)mkdir(dir, 0775);
    if (!stat(path, &st) && st.st_size >= 65536) {
        if (rename(path, old)) return;
    }
    f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "%lu ", (unsigned long)time(0));
    va_start(args, format);
    vfprintf(f, format, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
#else
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
#endif
}

static int engine_data_read(unsigned target, const unsigned char *req, unsigned n)
{
    return is_engine(target) && !cf_ident(req, n) &&
        ((n == 2u && req[0] == 0x21u) ||
         (n >= 3u && req[0] == 0x22u) ||
         (n >= 4u && req[0] == 0x2cu && req[1] == 0x10u));
}

static void engine_data_result(unsigned target, const unsigned char *req, unsigned n, const Answer *a)
{
    EngineFailures *e;
    cicfw_u32 now;
    if (!engine_data_read(target, req, n)) return;
    e = &engine_fail[target - 0x12u];
    if (!a->result) {
        if (e->count || e->pending || engine_attempts)
            recovery_log("engine read resumed ecu=%02X service=%02X after %u failure(s), recoveries=%u", target, req[0], e->count, engine_attempts);
        memset(e, 0, sizeof *e);
        /* Recovery state belongs to the engine path, not a successful identification or body reply. */
        if (!engine_fail[0].pending && !engine_fail[1].pending) engine_attempts = 0;
        return;
    }
    if (a->result != 2 && !(a->result == -1 && a->nrc == CICFW_DIAGC_MOST)) return;
    now = cicfw_clock_ms();
    if (!e->count || now - e->last > ENGINE_DATA_WINDOW) {
        e->since = now;
        e->count = e->burst = 0;
    }
    e->last = now;
    if (e->count < 100u) ++e->count;
    if (a->result == -1 && a->nrc == CICFW_DIAGC_MOST &&
        strstr((const char *)a->bytes, "MOST error 04/0C")) {
        if (e->burst < 100u) ++e->burst;
    } else e->burst = 0;
    recovery_log("engine read failure ecu=%02X service=%02X rc=%d reason=%02X count=%u burst=%u detail=%.*s",
                 target, req[0], a->result, a->nrc, e->count, e->burst,
                 a->result == -1 ? (int)a->size : 0, (const char *)a->bytes);
    /* A rapid burst of 04/0C is meaningful even if the client stops asking immediately.
     * Keep the request pending during the cooldown or an idle gap; only a real data
     * response or a recovery clears it. This avoids requiring a further failed poll. */
    if (!e->pending && (e->burst >= ENGINE_ERROR_BURST ||
        (e->count >= ENGINE_DATA_FAILURES && now - e->since >= ENGINE_DATA_MIN_MS))) {
        e->pending = 1;
        recovery_log("engine recovery queued ecu=%02X attempts=%u", target, engine_attempts);
    }
}

/* At a job boundary only. No ECU reset, extra writes, or replay of failed requests.
 * First reopen the known route; if engine data never comes back, discard the cached
 * routes and let the original read-only route discovery prefer the other FA/F7 tester.
 * If neither works, retry slowly; a genuine data reply ends the escalation. */
static void engine_recover(CicFwMoip *m)
{
    unsigned old, gap;
    cicfw_u32 now;
    if (!engine_fail[0].pending && !engine_fail[1].pending) return;
    now = cicfw_clock_ms();
    gap = engine_attempts >= 2u ? ENGINE_ROUTE_GAP : ENGINE_REOPEN_GAP;
    if (engine_reopened && now - engine_last_reopen < gap) return;
    old = routes.main ? routes.main : m->tester;
    if (engine_attempts) {
        engine_prefer = old == 0xfau ? CICFW_DIAG_TESTER : SERVICE_TESTER;
        memset(&routes, 0, sizeof routes);
        memset(via, 0, sizeof via);
        memset(late, 0, sizeof late);
        memset(protocol, 0, sizeof protocol);
        memset(owner, 0, sizeof owner);
        recovery_log("RECOVERY TEST 2 rediscover MOIP old=%02X prefer=%02X attempt=%u", old, engine_prefer, engine_attempts + 1u);
    } else {
        recovery_log("RECOVERY TEST 2 reopening MOIP tester=%02X attempt=1", old);
    }
    cicfw_moip_close(m);
    cicfw_moip_close(&second);
    if (engine_attempts < 100u) ++engine_attempts;
    engine_last_reopen = now;
    engine_reopened = 1;
    memset(engine_fail, 0, sizeof engine_fail);
}

static void failed(Answer *a, unsigned reason, const char *format, ...)
{
    va_list args;
    a->result = -1;
    a->nrc = reason;
    va_start(args, format);
    vsnprintf((char *)a->bytes, sizeof a->bytes, format, args);
    va_end(args);
    a->bytes[sizeof a->bytes - 1u] = 0;
    a->size = (unsigned)strlen((char *)a->bytes);
}

/* 1 = open. a->bytes: how the route was found, or why there is none. */
static int ready(CicFwMoip *m, Answer *a)
{
    static cicfw_u32 refused, searched;
    static int was_refused, rc;
    static char note[400];
    if (m->sock >= 0 && cicfw_clock_ms() - searched >= ROUTE_AGAIN_MS &&
        ((!routes.main && !heard && silences >= ROUTE_SILENCES) || (engine_silent && !routes.engine))) {
        cicfw_moip_close(m);
        routes.main = 0;            /* the ignition may be on now */
    } else if (m->sock >= 0 && deaf >= DEAF_REQUESTS && cicfw_clock_ms() - deaf_since >= DEAF_MS &&
               (!renewed || cicfw_clock_ms() - searched >= ROUTE_AGAIN_MS)) {
        cicfw_moip_close(m);
        if (renewed) routes.main = 0;
        renewed = 1;
    }
    if (m->sock < 0 && (!was_refused || cicfw_clock_ms() - refused >= REOPEN_MS)) {
        cicfw_moip_close(&second);
        if (!routes.main) memset(via, 0, sizeof via);
        note[0] = 0;
        rc = cicfw_moip_open_routes(m, moip_port, engine_prefer, &routes, 8000u, note, sizeof note);
        if (rc == -1) { /* a broken connection is worth a second try */
            note[0] = 0;
            rc = cicfw_moip_open_routes(m, moip_port, engine_prefer, &routes, 8000u, note, sizeof note);
        }
        was_refused = rc != 0;
        if (engine_attempts) recovery_log("recovery route open rc=%d tester=%02X main=%02X other=%02X detail=%s", rc, m->tester, routes.main, routes.other, note);
        refused = searched = cicfw_clock_ms();
        silences = deaf = 0;
        heard = engine_silent = 0;
        memset(late, 0, sizeof late);
    }
    failed(a, was_refused ? CICFW_DIAGC_OPEN + (unsigned)-rc : 0u, "%s", note);
    return !was_refused;
}

/* The session for the ECUs that the one of the engine does not reach. 0 = there is none. */
static CicFwMoip *body_session(void)
{
    static cicfw_u32 refused;
    static int was_refused;
    if (!routes.other) return 0;
    if (second.sock >= 0) return &second;
    if (was_refused && cicfw_clock_ms() - refused < REOPEN_MS) return 0;
    was_refused = cicfw_moip_open_as(&second, moip_port, routes.other, cicfw_clock_ms() + 8000u) != 0;
    refused = cicfw_clock_ms();
    return was_refused ? 0 : &second;
}

/* A positive reply repeats part of the request: it tells one read from another of the same service. */
static int echoes(const unsigned char *req, const CicFwDiagFrame *f)
{
    if (f->bytes[0] != (unsigned char)(req[0] + 0x40)) return 0;
    switch (req[0]) {
    case 0x22: return f->size > 2u && f->bytes[1] == req[1] && f->bytes[2] == req[2];
    case 0x19: case 0x1a: case 0x21: case 0x2c: return f->size > 1u && f->bytes[1] == req[1];
    default: return 1;
    }
}

static void unanswered(const CicFwMoip *m)
{
    if (m != &second && !deaf++) deaf_since = cicfw_clock_ms();
}

/* One request. A missed reply or a MOST error keeps the session: opening another takes over 2 s. */
static int exchange(CicFwMoip *m, unsigned target, const unsigned char *req, unsigned n, unsigned timeout,
                    Answer *a, CicFwDiagFrame *f)
{
    int ident = cf_ident(req, n);
    cicfw_u32 deadline, sent;
    unsigned guard;
    a->nrc = 0;
    if (cicfw_moip_send(m, target, m->tester, req, n, cicfw_clock_ms() + 1000u)) goto lost;
    sent = cicfw_clock_ms();
    deadline = sent + timeout;
    for (guard = 0; guard < 256u; ++guard) {
        int r = cicfw_moip_receive(m, f, deadline);
        if (!r) break;
        if (r < 0 && m->most_error) {
            late[target] = 1;
            unanswered(m);
            failed(a, CICFW_DIAGC_MOST, "ecu=%02X service=%02X MOST error %02X/%02X", target, req[0], m->most_error, m->most_info);
            return -1;
        }
        if (r < 0) goto lost;
        if (f->source != target || f->target != m->tester || !f->size) continue;
        if (f->size == 3u && f->bytes[0] == 0x7f && f->bytes[1] == req[0]) {
            if (f->bytes[2] == 0x78) {
                if (cicfw_clock_ms() - sent >= STALL_MS) break;
                deadline = cicfw_clock_ms() + PENDING_MS;
                continue;
            }
            a->nrc = f->bytes[2];
        } else if (!echoes(req, f)) continue;
        heard = 1;
        if (m != &second) deaf = renewed = 0;
        if (!routes.main) routes.main = m->tester;
        if (is_engine(target)) { routes.engine = 1; engine_silent = 0; }
        if (ident) {
            late[target] = 0;       /* it answers in order: nothing older is left */
            if (!a->nrc) protocol[target] = (unsigned char)ident;
        }
        return a->nrc ? 1 : 0;
    }
    late[target] = 1;
    ++silences;
    unanswered(m);
    if (is_engine(target)) engine_silent = 1;
    return 2;
lost:
    failed(a, CICFW_DIAGC_LOST, "ecu=%02X service=%02X connection lost net=%d", target, req[0], m->network);
    cicfw_moip_close(m);
    return -1;
}

/* A late reply to an earlier read could pass for the answer to the next one. The ECU answers in order, so
 * once it identifies itself every older reply has gone by. */
static int settle(CicFwMoip *m, unsigned target, const unsigned char *req, unsigned n, unsigned timeout,
                  Answer *a, CicFwDiagFrame *f)
{
    static const unsigned char ask[2][3] = {{0x1a, 0x80, 0}, {0x22, 0xf1, 0x50}};
    int kind = protocol[target], r;
    if (!late[target] || cf_ident(req, n)) return 0;
    if (!kind) kind = req[0] == 0x17 || req[0] == 0x18 || req[0] == 0x1a || req[0] == 0x21 || (req[0] == 0x14 && n == 3u) ||
                      (req[0] == 0x2c && (r = req[1], r == 0x10 || r == 0xf0)) ? 1 : 2;
    r = exchange(m, target, ask[kind - 1], kind == 1 ? 2u : 3u, timeout, a, f);
    return r == 1 ? 0 : r;
}

static void run_all(CicFwMoip *m, const Job *j, Answer *a)
{
    static CicFwDiagFrame frames[CICFW_DIAGC_ALL_MAX];
    const unsigned char *req = j->key + 3;
    CicFwMoip *body;
    int i, k, more, n = cicfw_diag_collect(m, j->key[0], req, j->key[2], frames, CICFW_DIAGC_ALL_MAX, j->timeout, j->all);
    if (n < 0) {
        failed(a, CICFW_DIAGC_LOST, "ecu=%02X identification lost net=%d", j->key[0], m->network);
        return;
    }
    for (i = 0; i < n; ++i) if (frames[i].source < 256u) via[frames[i].source] = 1;
    body = n < (int)CICFW_DIAGC_ALL_MAX ? body_session() : 0;
    if (body) {                 /* the ECUs that only the other tester reaches */
        more = cicfw_diag_collect(body, j->key[0], req, j->key[2], frames + n, CICFW_DIAGC_ALL_MAX - (unsigned)n, j->timeout, j->all);
        for (k = i = n; i < n + more; ++i) {
            unsigned source = frames[i].source;
            if (source >= 256u || via[source] == 1u) continue;
            via[source] = 2;
            if (k != i) frames[k] = frames[i];
            ++k;
        }
        if (more > 0) n = k;
    }
    for (i = 0; i < n; ++i) {
        const CicFwDiagFrame *f = &frames[i];
        idents[i].source = (unsigned char)f->source;
        idents[i].size = (unsigned char)(f->size < CICFW_DIAGC_ALL_BYTES ? f->size : CICFW_DIAGC_ALL_BYTES);
        memcpy(idents[i].bytes, f->bytes, idents[i].size);
        if (f->source < 256u && f->bytes[0] != 0x7f) protocol[f->source] = (unsigned char)cf_ident(req, j->key[2]);
        if (is_engine(f->source)) { routes.engine = 1; engine_silent = 0; }
    }
    if (n) { heard = 1; deaf = renewed = 0; }
    if (n && !routes.main) routes.main = m->tester;
    a->result = 0;
    a->nrc = (unsigned)n;
}

static void run(CicFwMoip *m, const Job *j, Answer *a)
{
    static CicFwDiagFrame f;
    CicFwMoip *use;
    unsigned at, target = j->key[0];
    a->result = -1;
    a->nrc = a->size = 0;
    engine_recover(m);
    if (j->all) {
        if (ready(m, a)) run_all(m, j, a);
        return;
    }
    if (j->size == 2u) {        /* no request: only whether there is a connection */
        if (ready(m, a)) a->result = 0;
        return;
    }
    for (at = 2; at < j->size; at += 1u + j->key[at]) {
        const unsigned char *req = j->key + at + 1;
        if (block_read(req, j->key[at]) && owner[target] != j->client) {
            f.bytes[0] = 0x7f;
            f.bytes[1] = req[0];
            f.bytes[2] = 0x31;
            f.size = 3;
            a->nrc = 0x31;
            a->result = 1;
            break;
        }
        if (!ready(m, a)) { a->result = -1; return; }
        use = m;
        if (via[target] == 2u && !(use = body_session())) {
            failed(a, CICFW_DIAGC_LOST, "ecu=%02X no session for tester %02X", target, routes.other);
            return;
        }
        a->result = settle(use, target, req, j->key[at], j->timeout, a, &f);
        if (a->result) { engine_data_result(target, req, j->key[at], a); break; }
        if (defines(req)) owner[target] = 0;
        a->result = exchange(use, target, req, j->key[at], j->timeout, a, &f);
        /* Never heard through the tester of the engine: ask through the other one. A clear is sent once. */
        if (a->result == 2 && use == m && !via[target] && !is_engine(target) && req[0] != 0x14 && (use = body_session()) != 0) {
            late[target] = 0;
            a->result = exchange(use, target, req, j->key[at], j->timeout, a, &f);
            if (a->result == 0 || a->result == 1) via[target] = 2;
        } else if (use == m && (a->result == 0 || a->result == 1)) via[target] = 1;
        engine_data_result(target, req, j->key[at], a);
        /* Refused or only cleared: what the block has may be from somebody else. */
        if (defines(req) && !a->result && !clears_block(req, j->key[at])) owner[target] = j->client;
        if (a->result == 1 && clears_block(req, j->key[at]) && at + 1u + j->key[at] < j->size) continue;
        if (a->result) break;
    }
    if (a->result == 0 || a->result == 1) {
        a->size = f.size;
        memcpy(a->bytes, f.bytes, f.size);
    }
}

static void wait_ms(pthread_cond_t *c, unsigned ms)
{
    struct timespec t;
#ifdef _WIN32
    struct timeval now;
    gettimeofday(&now, 0);
    t.tv_sec = now.tv_sec;
    t.tv_nsec = now.tv_usec * 1000L;
#else
    clock_gettime(work_clock, &t);
#endif
    t.tv_sec += (long)(ms / 1000u);
    t.tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_nsec -= 1000000000L; ++t.tv_sec; }
    pthread_cond_timedwait(c, &mx, &t);
}

/* End of the last request: any, of the screen, in background. */
static struct { cicfw_u32 any, front, back; } ended;

/* The job whose turn it is. 0 with *waiting = 1: there is work, but its pause is not over. */
static Job *next_job(int *waiting)
{
    cicfw_u32 now = cicfw_clock_ms();
    Job *best = 0;
    unsigned i, best_rank = 0;
    *waiting = 0;
    for (i = 0; i < MAX_JOBS; ++i) {
        Job *j = &jobs[i];
        int aged;
        unsigned rank;
        if (j->state != WAITING) continue;
        *waiting = 1;
        aged = now - j->since >= AGED_MS;
        if (j->background && (now - ended.back < BACK_GAP_MS || (!aged && now - ended.front < QUIET_MS))) continue;
        rank = !j->background ? 2u : aged ? 3u : 1u;
        if (!best || rank > best_rank || (rank == best_rank && (long)(j->order - best->order) < 0)) {
            best = j;
            best_rank = rank;
        }
    }
    return now - ended.any < GAP_MS ? 0 : best;
}

static void *worker(void *arg)
{
    static CicFwMoip m;
    static Answer a;
    cicfw_u32 used = cicfw_clock_ms();
    (void)arg;
    memset(&m, 0, sizeof m);
    m.sock = second.sock = -1;
    recovery_log("CFW 0.12.4 Build51 Recovery Test 2 started");
    ended.any = ended.front = ended.back = used - 1000u;
    pthread_mutex_lock(&mx);
    for (;;) {
        int waiting;
        Job *j = next_job(&waiting);
        if (!j && waiting) {
            /* Not a timed wait: that one may follow the date, which the CIC changes. */
            pthread_mutex_unlock(&mx);
            cf_nap(NAP_MS);
            pthread_mutex_lock(&mx);
            continue;
        }
        if (!j) {
            if (cicfw_clock_ms() - used >= RELEASE_MS) {
                if (m.sock >= 0) cicfw_moip_close(&m);
                if (second.sock >= 0) cicfw_moip_close(&second);
            }
            wait_ms(&work, 1000u);
            continue;
        }
        j->state = RUNNING;
        pthread_mutex_unlock(&mx);
        run(&m, j, &a);         /* key, size and timeout do not change while RUNNING */
        pthread_mutex_lock(&mx);
        a.stamp = used = ended.any = cicfw_clock_ms();
        if (j->background) ended.back = used;
        else ended.front = used;
        j->a = a;
        j->state = DONE;
        if (clears(j->key, j->size)) memset(cache, 0, sizeof cache);
        else if (j->shared && a.result >= 0) keep(j);
        pthread_cond_broadcast(&done);
    }
    return 0;
}

/* ---- clients -------------------------------------------------------------- */

/* Validate a request frame and turn it into a key. Returns the key size or 0. */
static unsigned parse(const unsigned char *b, unsigned n, unsigned char *key, unsigned *age, unsigned *timeout,
                      unsigned *background)
{
    unsigned at = CF_WIRE_REQ_HEAD, i;
    if (n < CF_WIRE_REQ_HEAD || b[2] != 'C' || (b[3] != 'Q' && b[3] != 'A') || b[4] != 1 || b[6] > CICFW_DIAGC_STEPS)
        return 0;
    for (i = 0; i < b[6]; ++i) {
        unsigned size;
        if (at >= n) return 0;
        size = b[at++];
        if (!size || size > CICFW_DIAGC_STEP_MAX || size > n - at ||
            !(cicfw_diag_allowed(b + at, size) || cicfw_diag_clear_allowed(b + at, size))) return 0;
        at += size;
    }
    if (at != n) return 0;
    if (b[3] == 'A' && (b[6] != 1 || !cf_ident(b + CF_WIRE_REQ_HEAD + 1, b[CF_WIRE_REQ_HEAD]))) return 0;
    key[0] = b[5];
    key[1] = b[6];
    memcpy(key + 2, b + CF_WIRE_REQ_HEAD, n - CF_WIRE_REQ_HEAD);
    *age = cf_get32(b + 7);
    *timeout = cf_get16(b + 11);
    *background = (*timeout & CF_WIRE_BACKGROUND) != 0;
    *timeout &= ~CF_WIRE_BACKGROUND;
    if (*timeout < 100u) *timeout = 100u;
    if (*timeout > 10000u) *timeout = 10000u;
    return n - CF_WIRE_REQ_HEAD + 2u;
}

/* Returns 1 when the answer was a stored one. */
static int answer(unsigned long id, const unsigned char *key, unsigned size, unsigned max_age, unsigned timeout,
                  unsigned background, unsigned all, Answer *out)
{
    int shared = !all && shareable(key, size), hit = 0;
    Stored *s;
    Job *j = 0;
    unsigned i;
    pthread_mutex_lock(&mx);
    s = shared ? stored(key, size) : 0;
    if (s) {
        unsigned age = cicfw_clock_ms() - s->a.stamp;
        /* Silence is remembered briefly, except for a screen that asks for a fresh value. It never replaces a value. */
        if (s->a.result == 2 ? (background || max_age) && age < SILENT_MS : max_age && age <= max_age) {
            *out = s->a;
            hit = 1;
            goto end;
        }
    }
    for (i = 0; shared && i < MAX_JOBS; ++i)
        if ((jobs[i].state == WAITING || jobs[i].state == RUNNING) && jobs[i].size == size &&
            !memcmp(jobs[i].key, key, size)) j = &jobs[i];
    if (j && !background) j->background = 0; /* now somebody waits for it on the screen */
    for (i = 0; !j && i < MAX_JOBS; ++i)
        if (jobs[i].state == FREE) {
            j = &jobs[i];
            j->waiters = 0;
            j->shared = shared;
            j->timeout = timeout;
            j->background = background;
            j->since = cicfw_clock_ms();
            j->order = next_order++;
            j->client = id;
            j->all = all;
            j->size = size;
            memcpy(j->key, key, size);
            j->state = WAITING;
            pthread_cond_signal(&work);
        }
    if (!j) {
        memset(out, 0, sizeof *out);
        out->result = -1;
        goto end;
    }
    ++j->waiters;
    while (j->state != DONE) pthread_cond_wait(&done, &mx);
    *out = j->a;
    if (!--j->waiters) j->state = FREE;
end:
    last_use = cicfw_clock_ms();
    pthread_mutex_unlock(&mx);
    return hit;
}

/* The replies of "identify all" as one frame. */
static int send_all_idents(CfSock s, const Answer *a)
{
    static unsigned char b[CF_WIRE_ALL_MAX]; /* under all_mx */
    unsigned i, n = CF_WIRE_REP_HEAD;
    memset(b, 0, CF_WIRE_REP_HEAD);
    b[2] = 'C'; b[3] = 'A'; b[4] = 1;
    b[5] = (unsigned char)a->result;
    for (i = 0; !a->result && i < a->nrc; ++i) {
        b[n] = idents[i].source;
        b[n + 1] = idents[i].size;
        memcpy(b + n + 2, idents[i].bytes, idents[i].size);
        n += 2u + idents[i].size;
    }
    b[6] = (unsigned char)i;
    cf_put16(b, n);
    return cf_send_all(s, b, n);
}

static void *client(void *arg)
{
    CfSock s = (CfSock)(size_t)arg;
    unsigned char b[CF_WIRE_REP_MAX > CF_WIRE_REQ_MAX ? CF_WIRE_REP_MAX : CF_WIRE_REQ_MAX], key[KEY_MAX];
    Answer a;
    unsigned long id;
    int n;
    pthread_mutex_lock(&mx);
    id = ++next_client;
    pthread_mutex_unlock(&mx);
    while ((n = cf_recv_frame(s, b, sizeof b, 0, 0)) > 0) {
        unsigned age, timeout, background, size = parse(b, (unsigned)n, key, &age, &timeout, &background);
        int hit;
        if (!size) break; /* not our protocol, or a request that must not reach the car */
        if (b[3] == 'A') {
            pthread_mutex_lock(&all_mx);
            (void)answer(id, key, size, 0, timeout, background, age && age < 5000u ? age : 400u, &a);
            n = send_all_idents(s, &a);
            pthread_mutex_unlock(&all_mx);
            if (n) break;
            continue;
        }
        hit = answer(id, key, size, age, timeout, background, 0, &a);
        cf_put16(b, CF_WIRE_REP_HEAD + a.size);
        b[2] = 'C'; b[3] = 'R'; b[4] = 1;
        b[5] = (unsigned char)a.result;
        b[6] = (unsigned char)a.nrc;
        b[7] = (unsigned char)hit;
        cf_put32(b + 8, hit ? cicfw_clock_ms() - a.stamp : 0);
        memcpy(b + CF_WIRE_REP_HEAD, a.bytes, a.size);
        if (cf_send_all(s, b, CF_WIRE_REP_HEAD + a.size)) break;
    }
    cf_sock_close(s);
    pthread_mutex_lock(&mx);
    --clients;
    last_use = cicfw_clock_ms();
    pthread_mutex_unlock(&mx);
    return 0;
}

int main(int argc, char **argv)
{
    unsigned port = CICFW_DIAGC_PORT;
    struct sockaddr_in a;
    pthread_attr_t detached;
    pthread_t t;
    CfSock l;
    int i, idle = 0;
#ifdef _WIN32
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2, 2), &ws)) return 1;
#else
    int one = 1;
    pthread_condattr_t steady;
    /* The date may go back an hour, and the car would stay taken for as long. */
    if (!pthread_condattr_init(&steady)) {
        if (!pthread_condattr_setclock(&steady, CLOCK_MONOTONIC) && !pthread_cond_init(&work, &steady))
            work_clock = CLOCK_MONOTONIC;
        pthread_condattr_destroy(&steady);
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
#endif
    for (i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "-p")) moip_port = (unsigned)atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-l")) port = (unsigned)atoi(argv[i + 1]);
    }
    l = socket(AF_INET, SOCK_STREAM, 0);
    if (l == CF_BADSOCK) return 1;
#ifndef _WIN32
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, (char *)&one, sizeof one);
#endif
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(0x7f000001UL); /* this machine only */
    if (bind(l, (struct sockaddr *)&a, sizeof a) || listen(l, 8)) return 2; /* already running */
    last_use = cicfw_clock_ms();
    pthread_attr_init(&detached);
    pthread_attr_setdetachstate(&detached, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &detached, worker, 0)) return 1;
    while (!idle) {
        CfSock s;
        if (cf_readable(l, 1000u) > 0 && (s = accept(l, 0, 0)) != CF_BADSOCK) {
            int ok;
            pthread_mutex_lock(&mx);
            ok = clients < MAX_CLIENTS;
            if (ok) ++clients;
            pthread_mutex_unlock(&mx);
            if (ok && pthread_create(&t, &detached, client, (void *)(size_t)s)) {
                pthread_mutex_lock(&mx);
                --clients;
                pthread_mutex_unlock(&mx);
                ok = 0;
            }
            if (!ok) cf_sock_close(s);
        }
        pthread_mutex_lock(&mx);
        idle = !clients && cicfw_clock_ms() - last_use >= EXIT_MS;
        pthread_mutex_unlock(&mx);
    }
    return 0;
}
