#ifndef CICFW_DIAG_H
#define CICFW_DIAG_H
/* Read-only ECU diagnosis over the CIC's own MOIP service (127.0.0.1:10200).
 *
 * Route (car-proven 2026-12-20, E90 N57):
 *   CIC registers as diagnosis model 06/<tester>, sends FktID 0050 OpType 0 (Start)
 *   with payload [tester, ecu, service...]; the gateway answers OpType 0C with
 *   [ecu, tester, response...]. Tester F7 or FA reaches PT-CAN (DDE 0x12, KWP);
 *   F4 reaches only K-CAN (JBE, CAS, KOMBI). Full reference: docs/develop/moip-api.md.
 *
 * Blocking I/O: never call these from the HMI thread. One session belongs to
 * one thread. Deadlines are absolute cicfw_clock_ms() values (uint32 wrap).
 * The send/receive/close shapes match N57TransportOps, so apps can attach a
 * session to their own UDS/KWP layer through a three-line adapter. */
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CICFW_DIAG_MAX 512u
#define CICFW_DIAG_TESTER 0xf7u  /* F7/FA reach PT-CAN (DDE); F4 only K-CAN (car 2026-12-20) */
#define CICFW_MOIP_PORT 10200u

typedef unsigned int cicfw_u32;

typedef struct {
    unsigned source, target, size;
    unsigned char bytes[CICFW_DIAG_MAX];
} CicFwDiagFrame;

typedef struct {
    long sock;            /* -1 when closed */
    unsigned tester;      /* model instance = tester address (default F7) */
    int listed;           /* 06/<tester> was in the registry at open */
    int network;          /* -1 unknown, 0 off, 1 on */
    int snapshot;         /* full registry seen */
    int gateway;          /* 06/<tester> present in registry */
    int registered;       /* REG_MODEL sent */
    unsigned most_error;  /* last MOST error code (0 = none) */
    unsigned most_info;
    unsigned char models[32]; /* bitmap of the 06/xx instances in the registry */
    unsigned char rx[2048];
} CicFwMoip;

/* Parsed MOIP frame. */
enum {
    CICFW_MOIP_EV_OTHER = 0,
    CICFW_MOIP_EV_VERSION,   /* a = major, b = minor */
    CICFW_MOIP_EV_STATUS,    /* a = network (0/1) or -1 for other status */
    CICFW_MOIP_EV_REGISTRY,  /* a = change, b = 06/<tester> present (1/0) */
    CICFW_MOIP_EV_DIAG,      /* frame filled */
    CICFW_MOIP_EV_PROCESSING,/* 0B/0A: request accepted, still working */
    CICFW_MOIP_EV_ERROR      /* a = MOST error code, b = info */
};
typedef struct {
    int type, a, b;
    CicFwDiagFrame frame;
} CicFwMoipEvent;

cicfw_u32 cicfw_clock_ms(void);

/* Service allowlist (read-only). Returns 1 if the request may be sent:
 * 1A (KWP ident), 21 (KWP local id), 22 (read DID), 17/18 (KWP read DTC),
 * 19 (UDS read DTC), 3E (tester present), 2C 01/03 on F2xx/F3xx (dynamic
 * DID in ECU RAM, used by BMW STATUS_BLOCK jobs), 2C 10 <id16>... (KWP DDE
 * live values, up to 16 ids), 2C F0 (KWP block read with 21 F0, ECU RAM). Everything else, notably
 * 10, 11, 14, 27, 2E, 2F, 30, 31, 34-37, 3B, 85, is refused. */
int cicfw_diag_allowed(const unsigned char *req, unsigned size);

/* Clear-DTC allowlist: KWP 14 FF 00 / 14 FF FF (3 bytes), UDS 14 FF FF FF
 * (4 bytes), i.e. clear all groups. Always accepted by send/query/collect,
 * together with cicfw_diag_allowed(). Specific groups and every other write
 * service are refused. cicfw_diag_allowed() itself stays read-only. */
int cicfw_diag_clear_allowed(const unsigned char *req, unsigned size);

/* Pure helpers (no I/O), exposed for tests and tools. */
int cicfw_moip_build_request(unsigned char *out, unsigned cap, unsigned tester, unsigned target,
                             const unsigned char *req, unsigned size);
int cicfw_moip_parse(const unsigned char *b, unsigned len, unsigned tester, CicFwMoipEvent *ev);

/* Session. open: 0 ok, -1 I/O or protocol, -2 network off, -3 no 06/<tester> in
 * registry before deadline. The 2 s settle after REG_MODEL is included. */
int cicfw_moip_open(CicFwMoip *m, unsigned port, cicfw_u32 deadline);
/* Experimental: register as diagnosis model 06/<tester> instead of the default.
 * Car results: F7 and FA reach PT-CAN, F4 only K-CAN, EF/EE/EC/DF nothing.
 * An instance missing from the registry is still tried (result -3 is
 * reserved for the default tester). */
int cicfw_moip_open_as(CicFwMoip *m, unsigned port, unsigned tester, cicfw_u32 deadline);
/* Find the tester that reaches the ECUs of this car, without assuming F7. Opens
 * F7, FA, F4 and then every other 06/E0..06/FE instance of the registry, and
 * sends read-only identification to 12, 40 and 10. F7 or FA is taken on any
 * reply (negative ones count), another tester preferably when 12 answers.
 * *route: 0 = search; set to the tester found. A nonzero value is opened
 * directly, so keep it between calls. When nothing answers the first tester
 * that opened stays in use and *route remains 0. each_ms limits each open.
 * note (optional): registry and result per tester, for the app log.
 * Result as cicfw_moip_open(); -3 = network or registry not ready. */
int cicfw_moip_open_auto(CicFwMoip *m, unsigned port, unsigned *route, unsigned each_ms,
                         char *note, unsigned note_size);
/* The same search with FA or F7 (prefer) tried first. Two sessions on one tester instance
 * disturb each other, so the shared service (diagc.h) uses FA and leaves F7 to the apps. */
int cicfw_moip_open_prefer(CicFwMoip *m, unsigned port, unsigned prefer, unsigned *route,
                           unsigned each_ms, char *note, unsigned note_size);
/* send: 0 sent, -1 refused/I/O. tester must equal the session tester. */
int cicfw_moip_send(void *ctx, unsigned target, unsigned tester,
                    const unsigned char *req, unsigned size, cicfw_u32 deadline);
/* receive: 1 frame, 0 timeout, -1 I/O, network off or MOST error. With
 * most_error set only this request failed and the session is still usable.
 * Replies over CICFW_DIAG_MAX are truncated. Processing notifications are
 * consumed silently, and so is a registry notice that drops 06/<tester>. */
int cicfw_moip_receive(void *ctx, CicFwDiagFrame *frame, cicfw_u32 deadline);
void cicfw_moip_close(void *ctx);

/* Convenience: open (if closed), send, wait for the reply from target.
 * Handles 7F xx 78 (response pending) up to pending_ms. Result:
 * 0 positive, 1 negative (*nrc set), 2 timeout, -1 refused/I/O/MOST error.
 * Any result other than 0/1 closes the session. */
int cicfw_diag_query(CicFwMoip *m, unsigned target, const unsigned char *req, unsigned size,
                     CicFwDiagFrame *reply, unsigned *nrc,
                     unsigned response_ms, unsigned pending_ms);

/* Collective query: send req to target (physical or functional, e.g. 0xDF)
 * and gather replies from ANY source addressed to the tester, unlike
 * cicfw_diag_query() which keeps only target->tester frames. Pending
 * (7F xx 78) frames extend the wait but are not stored. Collection ends when
 * `max` frames are held, or `idle_ms` pass without a new reply after the
 * first one, or `response_ms` pass with none. Positive (req[0]+0x40) and
 * negative (7F req[0] nrc) replies are stored in order of arrival.
 * MOST errors are skipped. Returns the number of stored frames (0 = silence),
 * -1 on refusal or I/O error (session closed). */
int cicfw_diag_collect(CicFwMoip *m, unsigned target, const unsigned char *req, unsigned size,
                       CicFwDiagFrame *frames, unsigned max,
                       unsigned response_ms, unsigned idle_ms);

#ifdef __cplusplus
}
#endif
#endif
