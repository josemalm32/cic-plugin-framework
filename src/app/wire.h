/* Messages between the supervisor (runtime.so, in HmiMain) and cicfw-app. Private: both sides
 * are built and installed together. Two pipes with records of one size, below PIPE_BUF, so each
 * read and write is whole. */
#ifndef CF_APP_WIRE_H
#define CF_APP_WIRE_H
#include <stdint.h>
#include <string.h>

#define CF_APP_FD_IN  0
#define CF_APP_FD_OUT 3
#define CF_APP_TEXT   496

enum {
    /* supervisor -> app */
    CF_APP_KEY = 1,   /* a key, b steps, c pressed */
    CF_APP_VISIBLE,   /* a */
    CF_APP_SELECT,    /* a row */
    CF_APP_HMI,       /* a id */
    CF_APP_LANGUAGE,  /* a */
    CF_APP_DATA,      /* a id, b size, text bytes */
    CF_APP_LOG,       /* a 1 = write to the log file */
    CF_APP_FEATURES,  /* a CICFW_HOST_CAP_*; the first ones are in argv */
    CF_APP_SOUND_HAS, /* a CICFW_SOUND_*, b number of the request it answers */
    /* app -> supervisor */
    CF_APP_READY = 32, /* a flags, b data mask */
    CF_APP_BEAT,
    CF_APP_ROW,       /* a index, text; of a form: b CICFW_ROW_*, c checked */
    CF_APP_ROWS,      /* a count: use the rows sent before; b 1 = they are a form; c 1 = with their own Back */
    CF_APP_ENTER,
    CF_APP_LEAVE,
    CF_APP_NOTICE,    /* a ms, b style, text */
    CF_APP_SOUND,     /* a CICFW_SOUND_* needed, b number of the request */
    CF_APP_PAGE,      /* from here: a checked, b strings present, c = 1 for NULL, packed text */
    CF_APP_SCREEN,
    CF_APP_OPTIONS,
    CF_APP_POPUP
};
/* Same values as in cicfw/app.h, which HmiMain code cannot include (LVGL); host.c compares them. */
#define CF_APP_SILENCE_MS 8000u
#define CF_APP_BACKGROUND 1u
#define CF_APP_LIST 1u /* HMI ids */
#define CF_APP_SHOWN 2u
#define CF_APP_HIDDEN 3u
/* READY flags: those of CfwApp plus this one. */
#define CF_APP_HAS_SCREEN 0x100u

typedef struct CfAppMsg {
    uint32_t kind, a, b, c;
    char text[CF_APP_TEXT];
} CfAppMsg;

/* Strings in a row, each with its terminator; bit i of the mask = string i present.
 * Returns -1 when they do not fit. */
static __attribute__((unused)) int cf_app_pack(CfAppMsg *m, const char *const *s, unsigned n)
{
    unsigned i, at = 0;
    m->b = 0;
    for (i = 0; i < n; ++i) {
        size_t len;
        if (!s[i]) continue;
        len = strlen(s[i]) + 1;
        if (len > sizeof m->text - at) return -1;
        memcpy(m->text + at, s[i], len);
        at += (unsigned)len;
        m->b |= 1u << i;
    }
    return 0;
}

static __attribute__((unused)) void cf_app_unpack(CfAppMsg *m, const char **s, unsigned n)
{
    unsigned i, at = 0;
    m->text[sizeof m->text - 1] = 0;
    for (i = 0; i < n; ++i) {
        s[i] = 0;
        if (!(m->b & (1u << i)) || at >= sizeof m->text) continue;
        s[i] = m->text + at;
        at += (unsigned)strlen(s[i]) + 1;
    }
}
#endif
