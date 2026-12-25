/* Every address was read from the build named in its row; the row is chosen by the vtable symbol of that
 * build and nothing is called on any other. */
#include "runtime/hmi_thread.h"
#include <string.h>

void *dlopen(const char *, int);
void *dlsym(void *, const char *);

static const struct {
    unsigned long app_vptr;   /* _ZTV22CHmiApplicationManager + 8 */
    unsigned long current;    /* CHmiProcUnit of the calling thread */
    unsigned long execute;    /* run a callback on the thread of a CHmiProcUnit */
    unsigned long exec_vptr, exec_loop;
} builds[CF_BUILDS] = {
    /* 9283417A (E9x) */
    {0x091e1320UL, 0x08d5c528UL, 0x08d5f9a4UL, 0x0922d2b8UL, 0x08d5fce4UL},
    /* B1107-501-1121A (E60 LCI) */
    {0x091e01b4UL, 0x08d5b544UL, 0x08d5e9c0UL, 0x0922c14cUL, 0x08d5ed00UL},
    /* B1107-501-1123S (F30 Rev 76617) */
    {0x091e1afcUL, 0x08d5c930UL, 0x08d5fdacUL, 0x0922da94UL, 0x08d600ecUL}
};
#define EXECUTOR 0x3c8u

static void *hmi;
static int build = -1;

static void nothing(void *self) { (void)self; }

int cf_hmi_thread_arm(void *pu)
{
    void *self, *sym;
    unsigned long *vt;
    int i;
    if (hmi) return build;
    if (!pu || !(self = dlopen(0, 2)) || !(sym = dlsym(self, "_ZTV22CHmiApplicationManager"))) return -1;
    for (i = 0; i < CF_BUILDS; ++i) {
        if ((unsigned long)sym + 8UL != builds[i].app_vptr) continue;
        vt = *(unsigned long **)((char *)pu + EXECUTOR);
        if ((unsigned long)vt != builds[i].exec_vptr || vt[5] != builds[i].exec_loop) break;
        build = i;
        hmi = pu;
        return i;
    }
    return -1;
}

int cf_hmi_thread_here(void)
{
    return hmi && ((void *(*)(void))builds[build].current)() == hmi;
}

int cf_hmi_thread_post(CfHmiJob *job, CfHmiFn fn)
{
    unsigned i;
    if (!hmi) return -1;
    memset(job->runnable, 0, sizeof job->runnable);
    for (i = 0; i < 12u; ++i) job->vtable[i] = (unsigned long)nothing;
    job->runnable[0] = (unsigned long)job->vtable;
    /* The object only has to be other than zero. */
    return ((int (*)(void *, void *, void *, int, void *))builds[build].execute)(
               (char *)hmi + EXECUTOR, job, (void *)fn, 0, job->runnable) == -1 ? -1 : 0;
}
