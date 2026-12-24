#ifndef CICFW_DIAGC_H
#define CICFW_DIAGC_H
/* Shared ECU diagnosis: client of cfwdiagd, the CFW process that owns the only MOIP
 * session. Several apps may ask at the same time: requests are queued and paced, equal ones that
 * are waiting share one answer, and an answer younger than max_age_ms is returned
 * without asking the car. Full reference: docs/develop/moip-api.md.
 *
 * Blocking I/O: never call from the HMI thread. One client belongs to one thread.
 * Only requests accepted by cicfw_diag_allowed() or cicfw_diag_clear_allowed() are sent. */
#include "cicfw/diag.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CICFW_DIAGC_PORT 10210u
#define CICFW_DIAGC_PATH "/mnt/hbdebug/cicfw/cfwdiagd"
#define CICFW_DIAGC_STEPS 3u
#define CICFW_DIAGC_STEP_MAX 128u

typedef struct {
    long sock;                  /* -1 when closed */
    unsigned port;              /* 0 = CICFW_DIAGC_PORT */
    const char *path;           /* service to start when nobody listens; NULL = do not start it */
    const volatile int *cancel; /* optional: a nonzero value ends the call in progress */
    /* CFW 0.10.1. 1 = nobody is waiting for the value on the screen: the request leaves the car to the
     * others first. May change between calls. */
    unsigned background;
} CicFwDiagClient;

/* Steps run in order with nothing in between, e.g. define a dynamic block and read it. */
typedef struct {
    const unsigned char *bytes;
    unsigned size;
} CicFwDiagStep;

typedef struct {
    unsigned size, nrc;
    unsigned cached;            /* 1 = stored answer, no traffic to the car */
    unsigned age_ms;
    unsigned char bytes[CICFW_DIAG_MAX];
} CicFwDiagReply;

void cicfw_diagc_init(CicFwDiagClient *c);
void cicfw_diagc_close(CicFwDiagClient *c);

/* Answer to the last step: 0 positive, 1 negative (nrc set), 2 the ECU did not answer,
 * -1 refused, cancelled or no diagnosis service. A step that fails ends the sequence.
 * max_age_ms = 0 always asks the car. timeout_ms: wait for each step. */
int cicfw_diagc_query(CicFwDiagClient *c, unsigned target, const CicFwDiagStep *steps, unsigned count,
                      unsigned max_age_ms, unsigned timeout_ms, CicFwDiagReply *out);

#ifdef __cplusplus
}
#endif
#endif
