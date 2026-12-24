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
    unsigned limit_ms;          /* longest wait for one call, 0 = 90 s. The search for the route takes several seconds */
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

/* Open the connection to the car now: 0 = open, -1 = no (reason below). The bytes tell for the log how the
 * route was found. Not needed before a query, which opens it too. */
int cicfw_diagc_ready(CicFwDiagClient *c, CicFwDiagReply *out);

/* Why a call returned -1, in nrc. bytes/size hold a short text for the log, without terminator. */
#define CICFW_DIAGC_NO_SERVICE 0u   /* refused, cancelled, or the service cannot be reached */
#define CICFW_DIAGC_MOST       0x10u /* MOST error: this request only */
#define CICFW_DIAGC_LOST       0x11u /* the connection to the car ended during the request */
#define CICFW_DIAGC_OPEN       0x80u /* no connection to the car: OPEN + 1, 2 or 3 as in cicfw_moip_open() */

/* A dynamic block (21 F0, 22 F2xx/F3xx) belongs to the client that defined it last in that ECU. For any
 * other client its read is answered 7F xx 31 without asking the car: define it again. Send clear, define
 * and first read in one call; a refused clear (2C 03 F3xx, 2C F0 04) does not end the sequence.
 *
 * Answer to the last step: 0 positive, 1 negative (nrc set), 2 the ECU did not answer,
 * -1 refused, cancelled or no diagnosis service. A step that fails ends the sequence.
 * max_age_ms = 0 always asks the car. timeout_ms: wait for each step. */
int cicfw_diagc_query(CicFwDiagClient *c, unsigned target, const CicFwDiagStep *steps, unsigned count,
                      unsigned max_age_ms, unsigned timeout_ms, CicFwDiagReply *out);

/* Identification (1A 80 or 22 F1 50) of every ECU at once: target is a functional address, EF (KWP) or DF
 * (UDS). Ends when idle_ms pass without another reply, or response_ms without any.
 * Returns the number of replies, 0 = silence, -1 as above (without the reason). */
#define CICFW_DIAGC_ALL_BYTES 24u
#define CICFW_DIAGC_ALL_MAX   128u
typedef struct {
    unsigned char source, size;                 /* longer replies are cut */
    unsigned char bytes[CICFW_DIAGC_ALL_BYTES];
} CicFwDiagIdent;
int cicfw_diagc_identify_all(CicFwDiagClient *c, unsigned target, const unsigned char *req, unsigned size,
                             CicFwDiagIdent *out, unsigned max, unsigned response_ms, unsigned idle_ms);

#ifdef __cplusplus
}
#endif
#endif
