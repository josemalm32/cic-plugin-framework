/* HmiMain side of the notices. The addresses follow the rules of hmi_thread.c. */
#include "runtime/notice.h"
#include "runtime/hmi_thread.h"
#include "runtime/log.h"
#include <string.h>
#include <time.h>

/* CF_BUILD_* rows */
static const struct {
    unsigned long lookup;     /* controller by class name */
    unsigned long show, hide; /* CMainMenuL6Controller::updateCCMessage and "message closed" */
} builds[CF_BUILDS] = {
    {0x0895d6c8UL, 0x08227898UL, 0x08635714UL},
    {0x0895c928UL, 0x08227778UL, 0x08634b90UL},
    {0x0895dac4UL, 0x08227938UL, 0x086358f8UL}
};
#define SHOWN_WORD 0x1f4u
/* Icons of the car's own messages; the HMI accepts no others here. */
static const unsigned icons[CICFW_NOTICE_STYLE_MAX + 1u] = {0x1000deceU, 0x1000ded1U, 0x1000ded5U};

static int build = -1;
static volatile int queued;
static CfHmiJob job;
static char controller_name[] = "CMainMenuL6Controller";

int cf_notice_arm(int row)
{
    if (build >= 0) return 0;
    if (row < 0) {
        cf_log(0, "notice", "off: no row for this HmiMain build");
        return -1;
    }
    build = row;
    cf_log(0, "notice", "ready");
    return 0;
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
    if (run == (void *)job.runnable && cf_hmi_thread_here() &&
        (controller = ((char *(*)(const char *))builds[build].lookup)(controller_name)) != 0) {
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
            ((void (*)(void *, int, const unsigned *, const unsigned short **))builds[build].show)(controller, 1, &icon, &text);
            *shown = CF_NOTICE_OURS;
            if (n.ms != CICFW_NOTICE_FIXED) cf_log(0, "notice", "shown");
        } else if (act == CF_NOTICE_HIDE)
            ((void (*)(void))builds[build].hide)();
    }
    queued = 0;
}

int cf_notice_send(int slot, const CicFwNoticeV1 *notice)
{
    (void)slot;
    return build >= 0 ? cf_notice_push(notice) : -1;
}

void cf_notice_poll(long now)
{
    if (build < 0 || queued || !cf_notice_due(now)) return;
    queued = 1;
    if (cf_hmi_thread_post(&job, on_hmi)) queued = 0;
}
