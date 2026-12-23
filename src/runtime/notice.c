#include "runtime/notice.h"
#include "runtime/cic_hmi.h"
#include <pthread.h>
#include <string.h>

#define RETRY_MS 500L
#define MIN_MS   2000u
#define MAX_MS   20000u

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static CfNotice queue[CF_NOTICE_QUEUE];
static unsigned count;
static int showing;
static long next;

int cf_notice_push(const CicFwNoticeV1 *p)
{
    CfNotice n;
    unsigned i;
    int rc = 0;
    if (!p || p->struct_size < sizeof *p || !p->text || !*p->text || p->style > CICFW_NOTICE_STYLE_MAX)
        return -1;
    memset(&n, 0, sizeof n);
    n.length = cf_utf8_to_utf16(p->text, n.text, CF_NOTICE_TEXT);
    n.ms = p->ms < MIN_MS ? MIN_MS : p->ms > MAX_MS ? MAX_MS : p->ms;
    n.style = p->style;
    pthread_mutex_lock(&mx);
    for (i = 0; i < count; ++i)
        if (!memcmp(queue[i].text, n.text, sizeof n.text)) break;
    if (i == count) {
        if (count < CF_NOTICE_QUEUE) queue[count++] = n;
        else rc = -1;
    }
    pthread_mutex_unlock(&mx);
    return rc;
}

int cf_notice_due(long now)
{
    int due;
    pthread_mutex_lock(&mx);
    due = (showing || count) && now - next >= 0;
    pthread_mutex_unlock(&mx);
    return due;
}

int cf_notice_step(long now, int shown, CfNotice *out)
{
    int act = CF_NOTICE_NONE;
    pthread_mutex_lock(&mx);
    if (showing && shown != CF_NOTICE_OURS)
        showing = 0;                    /* the car took the line, or cleared it */
    if (showing) {
        if (now - next >= 0) {
            showing = 0;
            next = now + RETRY_MS;      /* a short gap before the following notice */
            act = CF_NOTICE_HIDE;
        }
    } else if (count && !shown) {
        *out = queue[0];
        memmove(queue, queue + 1, --count * sizeof queue[0]);
        showing = 1;
        next = now + (long)out->ms;
        act = CF_NOTICE_SHOW;
    } else
        next = now + RETRY_MS;          /* the car's message stays: wait for it to go */
    pthread_mutex_unlock(&mx);
    return act;
}
