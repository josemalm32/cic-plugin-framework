/* cfwdiagd: the shared diagnosis service (include/cicfw/diagc.h).
 *
 * One thread per client, one worker. The worker owns the only MOIP session and runs one
 * request sequence at a time. Clients wait for their job; equal jobs are merged and
 * answers are kept for later clients. The process is started by the first client and ends
 * by itself after a minute without clients.
 *   cfwdiagd [-p moip-port] [-l listen-port] */
#include "diag/net.h"
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#define MAX_CLIENTS 12
#define MAX_JOBS    MAX_CLIENTS /* a client has one request at a time */
#define MAX_CACHE   64
#define KEY_MAX     (2u + CICFW_DIAGC_STEPS * (1u + CICFW_DIAGC_STEP_MAX))
#define SILENT_MS   2000u  /* an ECU that did not answer is not asked the same again so soon */
#define REOPEN_MS   3000u  /* wait after the MOIP service refused a session */
#define RELEASE_MS  15000u /* idle time before the MOIP session is given back */
#define EXIT_MS     60000u
#define PENDING_MS  5000u
/* F7 is what apps with their own session use; FA reaches the same ECUs. */
#define SERVICE_TESTER 0xfau

typedef struct {
    int result;
    unsigned nrc, size;
    cicfw_u32 stamp;
    unsigned char bytes[CICFW_DIAG_MAX];
} Answer;

enum { FREE, WAITING, RUNNING, DONE };
typedef struct {
    int state, shared;
    unsigned waiters, timeout, size;
    unsigned long order;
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
static Job jobs[MAX_JOBS];
static Stored cache[MAX_CACHE];
static unsigned long next_order;
static unsigned clients;
static cicfw_u32 last_use;
static unsigned moip_port;

/* ---- what may be shared ------------------------------------------------- */

/* A lone read of a dynamic block depends on who defined it: only a sequence that also
 * defines it has a fixed meaning. Tester present and clear are never shared. */
static int shareable(const unsigned char *key, unsigned size)
{
    unsigned at = 2, defines = 0;
    while (at < size) {
        const unsigned char *r = key + at + 1;
        unsigned n = key[at];
        if (r[0] == 0x14 || r[0] == 0x3e) return 0;
        if (r[0] == 0x2c && r[1] != 0x10) defines = 1;
        if (!defines && ((r[0] == 0x21 && n == 2u && r[1] >= 0xf0) ||
                         (r[0] == 0x22 && n >= 3u && (r[1] == 0xf2 || r[1] == 0xf3)))) return 0;
        at += 1u + n;
    }
    return 1;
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

static void run(CicFwMoip *m, const Job *j, Answer *a)
{
    static unsigned route;
    static cicfw_u32 refused;
    static int was_refused;
    static CicFwDiagFrame f;
    unsigned at;
    a->result = -1;
    a->nrc = a->size = 0;
    if (m->sock < 0) {
        char note[400];
        if (was_refused && cicfw_clock_ms() - refused < REOPEN_MS) return;
        was_refused = cicfw_moip_open_prefer(m, moip_port, SERVICE_TESTER, &route, 8000u, note, sizeof note) != 0;
        refused = cicfw_clock_ms();
        if (was_refused) return;
    }
    for (at = 2; at < j->size; at += 1u + j->key[at]) {
        a->result = cicfw_diag_query(m, j->key[0], j->key + at + 1, j->key[at], &f, &a->nrc,
                                     j->timeout, PENDING_MS);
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
    struct timeval now;
    gettimeofday(&now, 0);
    t.tv_sec = now.tv_sec + (long)(ms / 1000u);
    t.tv_nsec = now.tv_usec * 1000L + (long)(ms % 1000u) * 1000000L;
    if (t.tv_nsec >= 1000000000L) { t.tv_nsec -= 1000000000L; ++t.tv_sec; }
    pthread_cond_timedwait(c, &mx, &t);
}

static void *worker(void *arg)
{
    static CicFwMoip m;
    static Answer a;
    cicfw_u32 used = cicfw_clock_ms();
    (void)arg;
    memset(&m, 0, sizeof m);
    m.sock = -1;
    pthread_mutex_lock(&mx);
    for (;;) {
        Job *j = 0;
        unsigned i;
        for (i = 0; i < MAX_JOBS; ++i)
            if (jobs[i].state == WAITING && (!j || jobs[i].order < j->order)) j = &jobs[i];
        if (!j) {
            if (m.sock >= 0 && cicfw_clock_ms() - used >= RELEASE_MS) cicfw_moip_close(&m);
            wait_ms(&work, 1000u);
            continue;
        }
        j->state = RUNNING;
        pthread_mutex_unlock(&mx);
        run(&m, j, &a);         /* key, size and timeout do not change while RUNNING */
        pthread_mutex_lock(&mx);
        a.stamp = used = cicfw_clock_ms();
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
static unsigned parse(const unsigned char *b, unsigned n, unsigned char *key, unsigned *age, unsigned *timeout)
{
    unsigned at = CF_WIRE_REQ_HEAD, i;
    if (n <= CF_WIRE_REQ_HEAD || b[2] != 'C' || b[3] != 'Q' || b[4] != 1 || !b[6] || b[6] > CICFW_DIAGC_STEPS)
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
    key[0] = b[5];
    key[1] = b[6];
    memcpy(key + 2, b + CF_WIRE_REQ_HEAD, n - CF_WIRE_REQ_HEAD);
    *age = cf_get32(b + 7);
    *timeout = cf_get16(b + 11);
    if (*timeout < 100u) *timeout = 100u;
    if (*timeout > 10000u) *timeout = 10000u;
    return n - CF_WIRE_REQ_HEAD + 2u;
}

/* Returns 1 when the answer was a stored one. */
static int answer(const unsigned char *key, unsigned size, unsigned max_age, unsigned timeout, Answer *out)
{
    int shared = shareable(key, size), hit = 0;
    Stored *s;
    Job *j = 0;
    unsigned i;
    pthread_mutex_lock(&mx);
    s = shared ? stored(key, size) : 0;
    if (s) {
        unsigned age = cicfw_clock_ms() - s->a.stamp;
        /* Silence is remembered briefly whatever the client asks; it never replaces a value. */
        if (s->a.result == 2 ? age < SILENT_MS : max_age && age <= max_age) {
            *out = s->a;
            hit = 1;
            goto end;
        }
    }
    for (i = 0; shared && i < MAX_JOBS; ++i)
        if ((jobs[i].state == WAITING || jobs[i].state == RUNNING) && jobs[i].size == size &&
            !memcmp(jobs[i].key, key, size)) j = &jobs[i];
    for (i = 0; !j && i < MAX_JOBS; ++i)
        if (jobs[i].state == FREE) {
            j = &jobs[i];
            j->waiters = 0;
            j->shared = shared;
            j->timeout = timeout;
            j->order = next_order++;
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

static void *client(void *arg)
{
    CfSock s = (CfSock)(size_t)arg;
    unsigned char b[CF_WIRE_REP_MAX > CF_WIRE_REQ_MAX ? CF_WIRE_REP_MAX : CF_WIRE_REQ_MAX], key[KEY_MAX];
    Answer a;
    int n;
    while ((n = cf_recv_frame(s, b, sizeof b, 0, 0)) > 0) {
        unsigned age, timeout, size = parse(b, (unsigned)n, key, &age, &timeout);
        int hit;
        if (!size) break; /* not our protocol, or a request that must not reach the car */
        hit = answer(key, size, age, timeout, &a);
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
