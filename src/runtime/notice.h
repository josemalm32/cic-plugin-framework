#ifndef CF_RUNTIME_NOTICE_H
#define CF_RUNTIME_NOTICE_H
/*
 * Notices in the line where BMW shows its Check Control messages. notice.c decides (host
 * tested); notice_hmi.c calls HmiMain on its own HMI thread, only on known builds.
 *
 * CMainMenuL6Controller keeps "message on screen" in one word. CFW writes CF_NOTICE_OURS there
 * after showing a notice: any message of the car overwrites it, so a notice never replaces a
 * message of the car and never hides one.
 */
#include "cicfw/module.h"

#define CF_NOTICE_TEXT 64u
#define CF_NOTICE_QUEUE 4u
#define CF_NOTICE_OURS 2

typedef struct CfNotice {
    unsigned short text[CF_NOTICE_TEXT]; /* UTF-16 */
    unsigned length, ms, style;
} CfNotice;

enum { CF_NOTICE_NONE, CF_NOTICE_SHOW, CF_NOTICE_HIDE };

/* Any thread. 0 queued, -1 invalid or queue full. Text already waiting is not added twice. */
int cf_notice_push(const CicFwNoticeV1 *notice);
/* 1 when cf_notice_step has something to look at now. */
int cf_notice_due(long now);
/* HMI thread. shown: the controller's word. SHOW fills *out. */
int cf_notice_step(long now, int shown, CfNotice *out);

/* notice_hmi.c. pu: CHmiProcUnit of the HMI thread, captured by the bootstrap. 0 = usable. */
int cf_notice_arm(void *pu);
int cf_notice_send(int slot, const CicFwNoticeV1 *notice);
void cf_notice_poll(long now);
#endif
