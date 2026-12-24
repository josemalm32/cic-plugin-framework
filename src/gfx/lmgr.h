#ifndef CF_GFX_LMGR_H
#define CF_GFX_LMGR_H
#include "pixels.h"
#define CF_GFX_CID 301
#define CF_GFX_MAX_BUFFERS 4
/* Private process-local interface; never crosses the public module ABI. */
typedef struct {
    int (*connect)(void *);
    void (*disconnect)(void *);
    int (*register_view)(void *, int, int, int);
    void (*unregister_view)(void *, int);
    int (*get_vfb)(void *, int, int[3]);
    /* 0 mapped, 1 not a supported color surface, -1 fatal. */
    int (*map)(void *, int, CfGfxSurface *);
    void (*unmap)(void *, int);
    int (*update)(void *, int);
    int (*show)(void *, int);
    /* Optional: bring rectangle x,y,w,h (source rows stride apart) to the buffer that the
     * next update shows, with everything that buffer missed since it was last shown.
     * 1 something sent, 0 nothing changed, -1 error. NULL = cf_gfx_blit_rect. */
    int (*push)(void *, const unsigned char *, unsigned, int, int, int, int);
} CfLmgrOps;
typedef struct {
    const CfLmgrOps *ops;
    void *user;
    int connected, registered, show_attempted, width, height, count;
    int sid[CF_GFX_MAX_BUFFERS];
    CfGfxSurface surface[CF_GFX_MAX_BUFFERS];
} CfLmgr;
int cf_lmgr_open(CfLmgr *, const CfLmgrOps *, void *, int, int);
int cf_lmgr_present(CfLmgr *, const unsigned char *, size_t);
/* Rectangle update; src = top-left pixel of the rectangle, rows stride apart. */
int cf_lmgr_present_rect(CfLmgr *, const unsigned char *, unsigned, int, int, int, int);
int cf_lmgr_close(CfLmgr *);
#endif
