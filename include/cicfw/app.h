/* Isolated CFW apps (plugin.ini type=app), API V1. Guide: docs/apps.md of the SDK.
 *
 * An app is one library, app.so, built with a free GCC: no QNX headers, libraries or compiler.
 * CFW loads it in a process of its own (cicfw-app). A crash or a hang ends that process only;
 * HmiMain never runs app code and never waits for it.
 *
 * Every callback runs on the app thread, one at a time. A callback that takes longer than
 * CFW_APP_HANG_MS ends the app: slow work belongs in a job.
 * The structures only grow at the end; struct_size tells which fields exist. */
#ifndef CICFW_APP_H
#define CICFW_APP_H
#include "cicfw/module.h" /* keys, HMI ids, data ids and page structures */
#include "cicfw/ui.h"     /* CFW components and LVGL */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CFW_APP_ABI 1u
#define CFW_APP_QUERY_SYMBOL "cfw_app_query"
#define CFW_APP_HANG_MS 8000u

/* flags */
#define CFW_APP_BACKGROUND 1u /* keeps running after its screen closes; restarted if it fails */
#define CFW_APP_OWN_UI     2u /* open() receives ui = NULL and draws on lv_scr_act() */

/* hmi(): the BMW list is the one on screen. The page, screen or full screen closed, also with BACK,
 * or the page or screen asked for could not be shown. */
#define CFW_HMI_LIST 1u

typedef struct CfwApp {
    uint32_t abi, struct_size;
    uint32_t flags;
    uint32_t data_mask;     /* CICFW_DATA_*: values of the car sent to data() */
    const char *contract;   /* CICFW_UI_CONTRACT; needed when open is set */
    int (*start)(void);     /* once, before anything else. 0 = running */
    void (*stop)(void);     /* once, before the process ends normally */
    /* Full screen. open: once, the first time it is shown; 0 = drawn. NULL = no full screen. */
    int (*open)(CicFwUi *ui, int width, int height);
    void (*visible)(int on);
    int (*key)(const CicFwKeyEventV1 *key); /* 1 = used; 0 = default navigation of the ui */
    void (*action)(int action);             /* CICFW_UI_* after the default navigation */
    void (*tick)(uint32_t elapsed_ms);      /* about every 20 ms on screen, 100 ms otherwise */
    /* BMW list of the app. */
    void (*select)(int row);
    void (*hmi)(uint32_t id);               /* CICFW_HMI_*: buttons of page, options and popup; CFW_HMI_LIST */
    void (*language)(uint32_t bmw_language);
    void (*data)(uint32_t id, const uint8_t *bytes, unsigned size); /* id 230..243, raw Parcel */
} CfwApp;

typedef const CfwApp *(*CfwAppQueryFn)(void);
const CfwApp *cfw_app_query(void); /* the only symbol an app exports */

/* ---- Services. Any thread unless noted. 0 = done or queued, -1 = refused. ---- */

void cfw_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
uint32_t cfw_time_ms(void);      /* monotonic; wraps */
uint32_t cfw_unix_time(void);    /* clock of the CIC, seconds */
const char *cfw_app_id(void);
void cfw_exit(void);             /* leaves the screen and ends the app after this callback */

/* One background thread per app; jobs run in order. done (optional) runs on the app thread. */
typedef void (*CfwJobFn)(void *arg);
int cfw_job(CfwJobFn work, CfwJobFn done, void *arg);
int cfw_job_cancelled(void);     /* 1 when the app is closing: return soon */
void cfw_sleep_ms(uint32_t ms);  /* jobs only */

/* Files. name: 1..63 characters [A-Za-z0-9._-], no path. */
#define CFW_DATA  0 /* kept on update */
#define CFW_ASSET 1 /* installed with the app, read only */
#define CFW_USB   2 /* CFW_DATA/<app id> on the USB drive */
long cfw_file_size(int where, const char *name);                /* -1 = missing */
long cfw_file_read(int where, const char *name, uint32_t offset, void *buffer, uint32_t size);
int cfw_file_write(int where, const char *name, const void *bytes, uint32_t size); /* replaces it whole */
int cfw_file_append(int where, const char *name, const void *bytes, uint32_t size);
int cfw_file_remove(int where, const char *name);

/* ECU diagnosis through the shared CFW service. Jobs only: it blocks.
 * Reading values, identification and fault memory, and clearing it; every other service is refused.
 * Steps run in order; the reply is the one of the last step.
 * 0 positive, 1 negative (nrc), 2 no answer, -1 refused, cancelled or service missing.
 * max_age_ms: accept a stored answer that recent (0 = always ask the car). */
#define CFW_CAR_REPLY_MAX 512u
#define CFW_CAR_STEPS_MAX 3u
typedef struct CfwCarStep { const uint8_t *bytes; uint32_t size; } CfwCarStep;
typedef struct CfwCarReply {
    uint32_t size, nrc, cached, age_ms;
    uint8_t bytes[CFW_CAR_REPLY_MAX];
} CfwCarReply;
int cfw_car_query(unsigned ecu, const CfwCarStep *steps, unsigned count,
                  uint32_t max_age_ms, uint32_t timeout_ms, CfwCarReply *reply);

/* HMI. Texts are UTF-8 and copied. Pages, options and popup are applied shortly after the call
 * and only while the app is the one on the BMW screen; otherwise they are dropped. */
int cfw_hmi_rows(const char *const *rows, unsigned count);  /* up to CICFW_ROWS_MAX */
/* The same rows with the check marks of BMW (CICFW_ROW_*). Pressing one calls select() as usual; the app
 * sends the new state. An HmiMain without them shows a text mark instead. */
int cfw_hmi_form(const CicFwHmiRowV1 *rows, unsigned count);
int cfw_hmi_fullscreen(int on);
int cfw_hmi_page(const CicFwHmiPageV1 *page);       /* NULL returns to the list */
int cfw_hmi_screen(const CicFwHmiScreenV1 *screen); /* NULL returns to the list */
int cfw_hmi_options(const CicFwHmiOptionsV1 *options);
int cfw_hmi_popup(const CicFwHmiPopupV1 *popup);    /* NULL closes it */
/* Also in background. ms = CICFW_NOTICE_FIXED keeps the text until "" or the end of the app. */
int cfw_hmi_notice(const char *text, uint32_t ms, uint32_t style);
uint32_t cfw_hmi_features(void); /* CICFW_HOST_CAP_HMI_*: what this CIC can show */

#ifdef __cplusplus
}
#endif
#endif
