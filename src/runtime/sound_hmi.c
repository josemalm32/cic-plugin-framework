/* HmiMain side of the sound connections: its proxy of the connection master (FBlock 03). The addresses follow
 * the rules of hmi_thread.c and the code behind them is compared before anything is called. */
#include "runtime/sound.h"
#include "runtime/hmi_thread.h"
#include "runtime/log.h"
#include <stdio.h>
#include <time.h>

/* CF_BUILD_* rows */
static const struct {
    unsigned long master;     /* CPxyConnectionMaster of this thread */
    unsigned long role;       /* half of the handle of a request */
    unsigned long build, remove;
    unsigned build_sum, remove_sum;
    unsigned long build_vptr, remove_vptr, table_vptr;
} builds[CF_BUILDS] = {
    {0x08b9d1b0UL, 0x08d6ebbcUL, 0x08b9d308UL, 0x08b9d460UL, 0x30511590u, 0xaa399e90u,
     0x0920cbbcUL, 0x0920cb78UL, 0x0920caf0UL},
    {0x08b9c320UL, 0x08d6dbd8UL, 0x08b9c478UL, 0x08b9c5d0UL, 0xae2a92a0u, 0x1666c820u,
     0x0920ba50UL, 0x0920ba0cUL, 0x0920b984UL},
    {0x08b9d5b8UL, 0x08d6efc4UL, 0x08b9d710UL, 0x08b9d868UL, 0x8f15580cu, 0x39bea7ccu,
     0x0920d398UL, 0x0920d354UL, 0x0920d2ccUL}
};
/* The same code in the three builds. */
#define MASTER_SUM 0x4c2dfb81u
#define ROLE_SUM   0x59ba7a44u
/* Members of CPxyConnectionMaster and of its table */
#define BUILD       0x6c8u
#define REMOVE      0x760u
#define TABLE       0x890u
#define TABLE_VALID 100u
#define TABLE_COUNT 116u
#define TABLE_ROWS  132u /* 8 bytes each: 16-bit connection, state */

static int build = -1;
static char *master;          /* HMI thread, during a job */
static volatile int queued, stopping;
static CfHmiJob job;

static unsigned sum(unsigned long at, unsigned words)
{
    const unsigned *w = (const unsigned *)at;
    unsigned h = 0x811c9dc5u;
    while (words--) h = (h ^ *w++) * 0x01000193u;
    return h;
}

static unsigned long word(const char *at) { return *(const unsigned long *)at; }

int cf_sound_arm(int row)
{
    if (build >= 0) return 0;
    if (row < 0) return -1;
    if (sum(builds[row].master, 15u) != MASTER_SUM || sum(builds[row].role, 20u) != ROLE_SUM ||
        sum(builds[row].build, 48u) != builds[row].build_sum ||
        sum(builds[row].remove, 48u) != builds[row].remove_sum) {
        cf_log(0, "sound", "off: other code in HmiMain");
        return -1;
    }
    build = row;
    cf_log(0, "sound", "ready");
    return 0;
}

static int listed(unsigned conn)
{
    const char *table = master + TABLE;
    const unsigned char *rows;
    unsigned i, n;
    if (word(table) != builds[build].table_vptr || !word(table + TABLE_VALID)) return -1;
    n = *(const unsigned char *)(table + TABLE_COUNT);
    rows = (const unsigned char *)word(table + TABLE_ROWS);
    if (n && (!rows || ((unsigned long)rows & 3u))) return -1;
    for (i = 0; i < n; ++i)
        if (*(const unsigned short *)(rows + 8u * i) == conn) return 1;
    return 0;
}

static int call(int ask, unsigned conn)
{
    static unsigned sequence;
    unsigned handle = ((((unsigned)((unsigned short (*)(void))builds[build].role)() << 4) | 0xf000u) +
                       (sequence++ & 15u)) & 0xffffu; /* as HmiMain makes its own */
    return ((int (*)(void *, unsigned short, unsigned short))(ask ? builds[build].build : builds[build].remove))(
        master + (ask ? BUILD : REMOVE), (unsigned short)handle, (unsigned short)conn);
}

static void note(const char *text, unsigned conn)
{
    char line[64];
    sprintf(line, "%.40s 0x%02x", text, conn & 0xffffu);
    cf_log(0, "sound", line);
}

static const CfSoundOps ops = {listed, call, note};

static void work(void)
{
    struct timespec t;
    if (!cf_hmi_thread_here()) return;
    master = ((char *(*)(unsigned))builds[build].master)(0);
    if (!master || word(master + BUILD) != builds[build].build_vptr ||
        word(master + REMOVE) != builds[build].remove_vptr) {
        cf_log(0, "sound", "off: no connection master");
        build = -1;
        return;
    }
    clock_gettime(CLOCK_MONOTONIC, &t);
    if (stopping) cf_sound_stop(&ops);
    else cf_sound_step((long)t.tv_sec * 1000L + t.tv_nsec / 1000000L, &ops);
}

static void on_hmi(void *object, int id, void *run)
{
    (void)object; (void)id;
    if (run == (void *)job.runnable && build >= 0) work();
    queued = 0;
}

void cf_sound_poll(long now, int front)
{
    if (build < 0 || queued || !cf_sound_due(now, front)) return;
    stopping = 0;
    queued = 1;
    if (cf_hmi_thread_post(&job, on_hmi)) queued = 0;
}

void cf_sound_shutdown(void)
{
    if (build < 0) return;
    stopping = 1; /* a job already queued does it */
    if (queued) return;
    if (cf_hmi_thread_here()) work();
    else {
        queued = 1;
        if (cf_hmi_thread_post(&job, on_hmi)) queued = 0;
    }
}
