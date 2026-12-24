#include "runtime/camguard.h"
#include <stddef.h>

#define VIEW_LOW  11
#define VIEW_HIGH 13
#define LOSS_WINDOW_MS 3000L
#define HOLD_MS        2000L
#define BOUNCE_MS      1200L   /* car: the view came back 0.3-0.9 s after the page was opened over it */
#define QUIET_MS       3000L   /* time without a view before the overlay is tried again after a bounce */
#define GONE_TICKS     2
#define APP_MAIN_MENU  15

/* profile, application manager, vtable pointer. Same table as the AA plugin's camera guard. */
static const CfCamBuild kBuilds[] = {
    {"B1107-501-1121A (E60 LCI)", 0x092dff88UL, 0x091e01b4UL},
    {"B1009-500-1019C (US E9x, Build 91)", 0x08ffc438UL, 0x08f1a65cUL},
    {"9283417A (E9x)", 0x092e1100UL, 0x091e1320UL},
    {"B1107-501-1123S (F30 Rev 76617)", 0x092e1918UL, 0x091e1afcUL},
    {"B1203-490-1135A (9278067A, China)", 0x092f2634UL, 0x091f1e0cUL},
    {"B1203-490-1143A (E89 China)", 0x092f3f84UL, 0x091f3750UL},
    {"B1107-501-1123C (F-series Japan)", 0x092e0668UL, 0x091e0894UL},
    {"B1203-490-1215A (F-series China)", 0x092f5b34UL, 0x091f4ffcUL},
    {"L5 B1107-501-1121A (Rolls-Royce)", 0x092ddbc8UL, 0x091ddee0UL},
    {"L5 B1203-490-1207A (Rolls-Royce China)", 0x092f28e4UL, 0x091f2164UL},
    {"B1103-500-1048A (E9x LCI, C16A)", 0x0929c044UL, 0x091a1790UL},
    {"B1009-500-1023BJ (Build 106)", 0x08ffc020UL, 0x08f1a244UL},
    {"B1009-500-1023C (Build 107)", 0x08ffb2b0UL, 0x08f19574UL},
    {"B1103-500-1049A (Build 44)", 0x0929c104UL, 0x091a1850UL},
    {"B1009-500-1023AJ (Build 100)", 0x08ffc040UL, 0x08f1a264UL},
    {"B1009-500-1023B (Build 103)", 0x08ffb2b0UL, 0x08f19574UL},
    {"B1107-501-1123I (Build 23)", 0x092e0850UL, 0x091e0a78UL},
    {"B1107-501-1123O (Build 38)", 0x092e14ecUL, 0x091e170cUL},
    {"B1107-501-1123B (F10 1107)", 0x092defa8UL, 0x091df1d4UL},
    {"B1107-501-1123Q (F10 Rev 71363)", 0x092e18f8UL, 0x091e1adcUL},
    {"B1003-500-0947B (Build 51)", 0x08dc6f08UL, 0x08d005bcUL}
};

unsigned cf_cam_row_count(void)
{
    return (unsigned)(sizeof kBuilds / sizeof kBuilds[0]);
}

const CfCamBuild *cf_cam_row(unsigned index)
{
    return index < cf_cam_row_count() ? &kBuilds[index] : NULL;
}

const CfCamBuild *cf_cam_match(unsigned long vtable_symbol, CfCamRead read)
{
    unsigned i;
    if (!read || !vtable_symbol)
        return NULL;
    for (i = 0; i < cf_cam_row_count(); ++i)
        if (vtable_symbol + 8UL == kBuilds[i].app_vptr && read(kBuilds[i].appmgr) == kBuilds[i].app_vptr)
            return &kBuilds[i];
    return NULL;
}

void cf_cam_init(CfCam *cam, const CfCamBuild *build)
{
    cam->build = build;
    cam->view = cam->off = cam->took = 0;
    cam->page = cam->reopen = cam->bounced = cam->waiting = cam->retried = 0;
    cam->home = cam->app_before = -1;
    cam->vis = -1;
    cam->lost_ms = cam->gone_ms = cam->reopen_ms = 0;
}

int cf_cam_app(const CfCam *cam, CfCamRead read)
{
    if (!cam->build || !read || read(cam->build->appmgr) != cam->build->app_vptr)
        return -1;
    return (int)read(cam->build->appmgr + 15UL * 4UL);
}

void cf_cam_visibility(CfCam *cam, unsigned visible, long now)
{
    cam->vis = visible ? 1 : 0;
    if (visible)
        cam->waiting = 0;
    else
        cam->lost_ms = now ? now : 1L;
}

void cf_cam_hidden(CfCam *cam)
{
    cam->vis = 0;
    cam->lost_ms = 0;
}

void cf_cam_page(CfCam *cam, unsigned focused)
{
    cam->page = focused != 0;
}

int cf_cam_keeps(const CfCam *cam)
{
    return cam->view && cam->took;
}

static int show(CfCam *cam, long now)
{
    cam->took = cam->waiting = 0;
    /* A page opened under the view never comes to the front by itself (car, AA 2026-12-22). */
    cam->reopen = !cam->page || cam->home < 0;
    if (cam->reopen)
        cam->reopen_ms = now ? now : 1L;
    return CF_CAM_SHOW;
}

/* The view is gone and the overlay was its: is the user still where the overlay belongs? */
static int back_home(const CfCam *cam, int app)
{
    if (app < 0 || cam->home < 0 || app == cam->home)
        return 1;
    /* The view's focus loss had already moved HmiMain here, so this is no sign of the user leaving. */
    return app == cam->app_before;
}

int cf_cam_step(CfCam *cam, int app, long now)
{
    int view = app >= VIEW_LOW && app <= VIEW_HIGH;
    if (view) {
        cam->off = 0;
        if (cam->view)
            return CF_CAM_NONE;
        cam->view = 1;
        cam->gone_ms = 0;
        cam->bounced = cam->reopen_ms && now - cam->reopen_ms < BOUNCE_MS;
        if (!cam->bounced && !cam->waiting)
            cam->retried = 0;
        cam->reopen_ms = 0;
        /* The overlay was up or just starting, or its focus loss came just before (reverse gear: ~1.3 s). */
        cam->took = cam->waiting || cam->vis != 0 || (cam->lost_ms && now - cam->lost_ms < LOSS_WINDOW_MS);
        return CF_CAM_HIDE;
    }
    if (!cam->view) {
        if (cam->waiting && app >= 0) {
            if (!back_home(cam, app))
                cam->waiting = 0;   /* the user went somewhere else */
            else if (app == cam->home || now - cam->gone_ms >= QUIET_MS) {
                cam->retried = 1;
                return show(cam, now);
            }
            return CF_CAM_NONE;
        }
        if (app >= 0) {
            cam->app_before = app;
            if (cam->home < 0 && cam->vis == 1)
                cam->home = app;
        }
        return CF_CAM_NONE;
    }
    if (++cam->off < GONE_TICKS)
        return CF_CAM_NONE;
    cam->view = cam->off = 0;
    cam->gone_ms = now ? now : 1L;
    /* Another application in front after the view: the user left, the overlay stays hidden. */
    if (cam->took && back_home(cam, app)) {
        if (!cam->bounced || app != APP_MAIN_MENU)
            return show(cam, now);
        /* The view came right back and left the main menu: reverse gear again, or the MENU key. Opening the
         * page at once would loop, so wait for a quiet moment, once. A second bounce is the MENU key. */
        cam->waiting = !cam->retried;
    } else
        cam->waiting = 0;
    cam->took = 0;
    return CF_CAM_NONE;
}

int cf_cam_hold(const CfCam *cam, long now)
{
    return cam->view || (cam->gone_ms && now - cam->gone_ms < HOLD_MS);
}
