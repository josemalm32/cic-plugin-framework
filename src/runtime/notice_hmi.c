/* HmiMain side of the notices. Every address was read from the build named in its row; the
 * row is chosen by the vtable symbol of that build and nothing is called on any other. */
#include "runtime/notice.h"
#include "runtime/log.h"
#include <string.h>
#include <time.h>

void *dlopen(const char *, int);
void *dlsym(void *, const char *);

typedef struct {
    unsigned long app_vptr;   /* _ZTV22CHmiApplicationManager + 8 */
    unsigned long lookup;     /* controller by class name */
    unsigned long show, hide; /* CMainMenuL6Controller::updateCCMessage and "message closed" */
    unsigned long current;    /* CHmiProcUnit of the calling thread */
    unsigned long execute;    /* run a callback on the thread of a CHmiProcUnit */
    unsigned long exec_vptr, exec_loop;
} Build;

static const Build builds[] = {
    /* 9283417A (E9x) */
    {0x091e1320UL, 0x0895d6c8UL, 0x08227898UL, 0x08635714UL, 0x08d5c528UL, 0x08d5f9a4UL, 0x0922d2b8UL, 0x08d5fce4UL},
    /* B1107-501-1121A (E60 LCI) */
    {0x091e01b4UL, 0x0895c928UL, 0x08227778UL, 0x08634b90UL, 0x08d5b544UL, 0x08d5e9c0UL, 0x0922c14cUL, 0x08d5ed00UL},
    /* B1107-501-1123S (F30 Rev 76617) */
    {0x091e1afcUL, 0x0895dac4UL, 0x08227938UL, 0x086358f8UL, 0x08d5c930UL, 0x08d5fdacUL, 0x0922da94UL, 0x08d600ecUL}
};
#define EXECUTOR   0x3c8u
#define SHOWN_WORD 0x1f4u
/* Icons of the car's own messages; the HMI accepts no others here. */
static const unsigned icons[CICFW_NOTICE_STYLE_MAX + 1u] = {0x1000deceU, 0x1000ded1U, 0x1000ded5U};

static const Build *build;
static void *hmi;
static volatile int queued;
static unsigned long runnable[16], runnable_vt[12];
static char controller_name[] = "CMainMenuL6Controller";

static void nothing(void *self) { (void)self; }

int cf_notice_arm(void *pu)
{
    void *self, *sym;
    unsigned long *vt;
    unsigned i;
    if (hmi) return 0;
    if (!pu || !(self = dlopen(0, 2)) || !(sym = dlsym(self, "_ZTV22CHmiApplicationManager"))) return -1;
    for (i = 0; i < sizeof builds / sizeof builds[0]; ++i) {
        if ((unsigned long)sym + 8UL != builds[i].app_vptr) continue;
        vt = *(unsigned long **)((char *)pu + EXECUTOR);
        if ((unsigned long)vt != builds[i].exec_vptr || vt[5] != builds[i].exec_loop) break;
        build = &builds[i];
        hmi = pu;
        cf_log(0, "notice", "ready");
        return 0;
    }
    cf_log(0, "notice", "off: no row for this HmiMain build");
    return -1;
}

/* Runs on the HMI thread. */
static void on_hmi(void *object, int id, void *run)
{
    /* HmiMain's 16-bit string: a pointer to the text, behind {references, length, capacity}.
     * References below zero mean "copy, do not share", so this memory stays ours. */
    static struct { int references, length, capacity; unsigned short text[CF_NOTICE_TEXT]; } message;
    static CfNotice n;
    const unsigned short *text = message.text;
    char *controller;
    (void)object; (void)id;
    if (run == (void *)runnable && ((void *(*)(void))build->current)() == hmi &&
        (controller = ((char *(*)(const char *))build->lookup)(controller_name)) != 0) {
        volatile int *shown = (volatile int *)(controller + SHOWN_WORD);
        struct timespec t;
        int act;
        clock_gettime(CLOCK_MONOTONIC, &t);
        act = cf_notice_step((long)t.tv_sec * 1000L + t.tv_nsec / 1000000L, *shown, &n);
        if (act == CF_NOTICE_SHOW) {
            unsigned icon = icons[n.style];
            message.references = -1;
            message.length = message.capacity = (int)n.length;
            memcpy(message.text, n.text, sizeof message.text);
            ((void (*)(void *, int, const unsigned *, const unsigned short **))build->show)(controller, 1, &icon, &text);
            *shown = CF_NOTICE_OURS;
            if (n.ms != CICFW_NOTICE_FIXED) cf_log(0, "notice", "shown");
        } else if (act == CF_NOTICE_HIDE)
            ((void (*)(void))build->hide)();
    }
    queued = 0;
}

int cf_notice_send(int slot, const CicFwNoticeV1 *notice)
{
    (void)slot;
    return hmi ? cf_notice_push(notice) : -1;
}

void cf_notice_poll(long now)
{
    unsigned i;
    if (!hmi || queued || !cf_notice_due(now)) return;
    memset(runnable, 0, sizeof runnable);
    for (i = 0; i < 12u; ++i) runnable_vt[i] = (unsigned long)nothing;
    runnable[0] = (unsigned long)runnable_vt;
    queued = 1;
    if (((int (*)(void *, void *, void *, int, void *))build->execute)(
            (char *)hmi + EXECUTOR, controller_name, (void *)on_hmi, 0, runnable) == -1)
        queued = 0;
}
