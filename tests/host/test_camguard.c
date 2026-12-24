#include "runtime/camguard.h"
#include <assert.h>
#include <stdio.h>

/* Fake HmiMain memory: object at the E9x row's address. */
static unsigned long g_vptr, g_app;
static unsigned long rd(unsigned long a)
{
    if (a == 0x092e1100UL) return g_vptr;
    if (a == 0x092e1100UL + 60UL) return g_app;
    return 0xdeadUL;
}
static unsigned long rd_other(unsigned long a) { (void)a; return 0UL; }

static int run(CfCam *c, int app, long *t)
{
    *t += 250L;
    return cf_cam_step(c, app, *t);
}

int main(void)
{
    CfCam c;
    const CfCamBuild *b;
    long t = 1000L;
    unsigned i;
    /* rows are unique per (appmgr, vptr) pair that the symbol check can tell apart */
    assert(cf_cam_row_count() >= 21 && cf_cam_row(0) && !cf_cam_row(cf_cam_row_count()));
    g_vptr = 0x091e1320UL; g_app = 5;
    b = cf_cam_match(0x091e1320UL - 8UL, rd);
    assert(b && b->appmgr == 0x092e1100UL);
    assert(cf_cam_match(0x091e1320UL - 8UL, rd_other) == 0);      /* object not the manager */
    assert(cf_cam_match(0x1234UL, rd) == 0 && cf_cam_match(0, rd) == 0);
    assert(cf_cam_match(0x091e1320UL - 8UL, 0) == 0);
    for (i = 0; i < cf_cam_row_count(); ++i) assert(cf_cam_row(i)->appmgr && cf_cam_row(i)->app_vptr);

    cf_cam_init(&c, b);
    assert(cf_cam_app(&c, rd) == 5);
    g_app = 14; assert(cf_cam_app(&c, rd) == 14);
    g_vptr = 7; assert(cf_cam_app(&c, rd) == -1);                  /* object changed: guard blind */
    g_vptr = 0x091e1320UL;
    cf_cam_init(&c, 0); assert(cf_cam_app(&c, rd) == -1);

    /* Overlay visible, reverse gear: hide, then back after two ticks without the view. */
    cf_cam_init(&c, b);
    cf_cam_visibility(&c, 1, t);
    assert(run(&c, 5, &t) == CF_CAM_NONE);
    assert(run(&c, 12, &t) == CF_CAM_HIDE && c.took == 1);
    assert(cf_cam_hold(&c, t));
    assert(run(&c, 12, &t) == CF_CAM_NONE);
    assert(run(&c, 5, &t) == CF_CAM_NONE && cf_cam_hold(&c, t));
    assert(run(&c, 5, &t) == CF_CAM_SHOW && !c.view);
    assert(cf_cam_hold(&c, t) && !cf_cam_hold(&c, t + 2000L));     /* 2 s grace for stray focus events */
    assert(run(&c, 5, &t) == CF_CAM_NONE);                         /* once only */

    /* Focus loss ~1.3 s before the view counts as the camera's. */
    cf_cam_init(&c, b);
    cf_cam_visibility(&c, 1, t);
    run(&c, 5, &t);
    cf_cam_visibility(&c, 0, t);
    t += 1300L;
    assert(cf_cam_step(&c, 11, t) == CF_CAM_HIDE && c.took == 1);
    run(&c, 5, &t);
    assert(run(&c, 5, &t) == CF_CAM_SHOW);

    /* The user had left long before: the view must not bring the overlay back. */
    cf_cam_init(&c, b);
    cf_cam_visibility(&c, 1, t);
    cf_cam_visibility(&c, 0, t);
    t += 10000L;
    assert(cf_cam_step(&c, 13, t) == CF_CAM_HIDE && c.took == 0);
    run(&c, 5, &t);
    assert(run(&c, 5, &t) == CF_CAM_NONE);

    /* Another application in front after the view: stay hidden. */
    cf_cam_init(&c, b);
    cf_cam_visibility(&c, 1, t);
    run(&c, 5, &t);
    assert(run(&c, 12, &t) == CF_CAM_HIDE && c.took == 1);
    run(&c, 9, &t);
    assert(run(&c, 9, &t) == CF_CAM_NONE && c.took == 0);

    /* Unknown application (-1) never starts or ends a view by itself. */
    cf_cam_init(&c, b);
    cf_cam_visibility(&c, 1, t);
    assert(run(&c, -1, &t) == CF_CAM_NONE && !c.view);
    run(&c, 12, &t);
    assert(run(&c, -1, &t) == CF_CAM_NONE);
    assert(run(&c, 12, &t) == CF_CAM_NONE && c.view && c.off == 0);

    /* PDC on the E9x: the focus loss puts the main menu (15) in front before the view. */
    #define PDC_START() do { cf_cam_init(&c, b); cf_cam_visibility(&c, 1, t); cf_cam_page(&c, 1); run(&c, 9, &t); \
        cf_cam_visibility(&c, 0, t); cf_cam_page(&c, 0); run(&c, 15, &t); \
        assert(run(&c, 11, &t) == CF_CAM_HIDE && c.took == 1 && cf_cam_keeps(&c)); } while (0)
    PDC_START();                                                   /* back on the plugin's application */
    run(&c, 9, &t);
    assert(run(&c, 9, &t) == CF_CAM_SHOW && c.reopen == 1 && !cf_cam_keeps(&c));
    PDC_START();                                                   /* left on the menu by the view */
    run(&c, 15, &t);
    assert(run(&c, 15, &t) == CF_CAM_SHOW && c.reopen == 1);
    cf_cam_visibility(&c, 1, t);                                   /* the view comes right back: MENU was the user's */
    assert(run(&c, 11, &t) == CF_CAM_HIDE && c.bounced == 1);
    run(&c, 15, &t);
    assert(run(&c, 15, &t) == CF_CAM_NONE && !c.took && c.waiting);
    for (i = 0; i < 11; ++i) assert(run(&c, 15, &t) == CF_CAM_NONE);
    assert(run(&c, 15, &t) == CF_CAM_SHOW && !c.waiting);          /* quiet for 3 s: one more try */
    cf_cam_visibility(&c, 1, t);
    assert(run(&c, 11, &t) == CF_CAM_HIDE && c.bounced == 1);      /* bounced again: it is the MENU key */
    cf_cam_hidden(&c);
    for (i = 0; i < 40; ++i) assert(run(&c, 15, &t) == CF_CAM_NONE);
    assert(run(&c, 11, &t) == CF_CAM_HIDE && c.took == 0);         /* and a later view changes nothing */

    /* Parking: reverse in and out many times, any pause, always ends with the overlay back. */
    {
        int rest, gap, n, k, up;
        for (rest = 9; rest <= 15; rest += 6)
            for (gap = 1; gap <= 40; ++gap) {
                PDC_START();
                cf_cam_hidden(&c); up = 0;
                #define TICK(app) do { int a_ = run(&c, app, &t); \
                    if (a_ == CF_CAM_HIDE) { cf_cam_hidden(&c); up = 0; } \
                    if (a_ == CF_CAM_SHOW) { cf_cam_visibility(&c, 1, t); up = 1; } } while (0)
                for (n = 0; n < 8; ++n) {
                    for (k = 0; k < 12; ++k) TICK(11);
                    assert(!up);
                    for (k = 0; k < gap; ++k) TICK(rest);
                }
                for (k = 0; k < 16; ++k) TICK(rest);
                if (!up) printf("lost: rest=%d gap=%d\n", rest, gap);
                assert(up);
            }
    }
    PDC_START();                                                   /* the user leaves while it waits */
    run(&c, 15, &t); assert(run(&c, 15, &t) == CF_CAM_SHOW);
    cf_cam_visibility(&c, 1, t); assert(run(&c, 11, &t) == CF_CAM_HIDE); cf_cam_hidden(&c);
    run(&c, 15, &t); run(&c, 15, &t); assert(c.waiting);
    run(&c, 6, &t); assert(!c.waiting);
    for (i = 0; i < 20; ++i) assert(run(&c, 15, &t) == CF_CAM_NONE);
    PDC_START();                                                   /* the menu for one tick, then home */
    run(&c, 15, &t);
    assert(run(&c, 9, &t) == CF_CAM_SHOW);
    PDC_START();                                                   /* radio chosen during the view */
    run(&c, 6, &t);
    assert(run(&c, 6, &t) == CF_CAM_NONE && !c.took);
    PDC_START();                                                   /* the page got its focus back by itself */
    cf_cam_page(&c, 1);
    run(&c, 9, &t);
    assert(run(&c, 9, &t) == CF_CAM_SHOW && c.reopen == 0);

    /* Opened with the view already on screen: its page again after it, whatever is in front. */
    cf_cam_init(&c, b);
    cf_cam_page(&c, 1);
    assert(run(&c, 11, &t) == CF_CAM_HIDE && c.took == 1);
    run(&c, 15, &t);
    assert(run(&c, 15, &t) == CF_CAM_SHOW && c.reopen == 1);

    puts("test_camguard OK");
    return 0;
}
