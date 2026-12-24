#ifndef CF_RUNTIME_CAMGUARD_H
#define CF_RUNTIME_CAMGUARD_H
/*
 * Camera / PDC guard. HmiMain gives no focus event for the reverse camera or the PDC view, and
 * the focus loss that does come arrives about 1.3 s before the view. The only reliable sign is
 * the active application of CHmiApplicationManager (word 15): 11..13 are the parking / rear /
 * side / night-vision views. The addresses are per HmiMain build; a row is used only when the
 * manager's vtable symbol and the object in memory agree with it, otherwise the guard stays off.
 * The rows are the AA plugin's camera guard, taken from the CarPlay port (cpl_hmi.cpp).
 *
 * Pure logic: memory is read through a callback so host tests need no HmiMain.
 */

typedef struct CfCamBuild {
    const char *profile;
    unsigned long appmgr;    /* address of the CHmiApplicationManager object (its first word is the vtable pointer) */
    unsigned long app_vptr;  /* vtable pointer expected at appmgr (symbol _ZTV22CHmiApplicationManager + 8) */
} CfCamBuild;

enum { CF_CAM_NONE = 0, CF_CAM_HIDE = 1, CF_CAM_SHOW = 2 };

typedef struct CfCam {
    const CfCamBuild *build;
    int view, off, took;
    int home;             /* application while the overlay is on screen, -1 not seen yet */
    int app_before;       /* application just before the view: the focus loss may have changed it already */
    int page;             /* the plugin's page has the focus: only from HmiMain's events */
    int reopen;           /* with SHOW: the page must be opened again, or no key reaches the module */
    int bounced;          /* this view came right after a reopening */
    int waiting;          /* bounced: the overlay is due once no view has come for a while */
    int retried;          /* that second chance was used */
    int vis;              /* last overlay visibility seen: -1 unknown, 0 hidden, 1 visible */
    long lost_ms, gone_ms, reopen_ms;
} CfCam;

typedef unsigned long (*CfCamRead)(unsigned long address);

/* Row whose vtable matches the symbol's address and the object's first word; NULL if none. */
const CfCamBuild *cf_cam_match(unsigned long vtable_symbol, CfCamRead read);
unsigned cf_cam_row_count(void);
const CfCamBuild *cf_cam_row(unsigned index);

void cf_cam_init(CfCam *cam, const CfCamBuild *build);
/* Active application, -1 when the guard is off or the object is not the manager any more. */
int cf_cam_app(const CfCam *cam, CfCamRead read);
/* Record the overlay visibility the module was told about. */
void cf_cam_visibility(CfCam *cam, unsigned visible, long now);
/* The guard hid the overlay itself: not a focus loss. */
void cf_cam_hidden(CfCam *cam);
/* Record a focus event of the plugin's page, also one that is held back. */
void cf_cam_page(CfCam *cam, unsigned focused);
/* One poll tick (about 250 ms). HIDE: a view came up. SHOW: it is gone and AA-style resume applies. */
int cf_cam_step(CfCam *cam, int app, long now);
/* 1 when the plugin's menu page coming to the front is the view's doing, not the user leaving the overlay. */
int cf_cam_keeps(const CfCam *cam);
/* 1 while "visible" events must be held back: view on screen or 2 s after it. */
int cf_cam_hold(const CfCam *cam, long now);

#endif
