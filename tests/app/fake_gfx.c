#include <cicfw/gfx.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static void put(const char *what)
{ FILE *f = fopen(getenv("CFW_FAKE_GFX_LOG"), "a"); if (f) { fprintf(f, "%s %ld\n", what, (long)getpid()); fclose(f); } }
static int g_open(void **c, int *w, int *h) { *c = (void *)1; *w = 800; *h = 480; put("open"); return 0; }
static int g_present(void *c, const unsigned char *p, unsigned s) { (void)c; (void)p; (void)s; put("full"); return 0; }
static int g_close(void *c) { (void)c; put("close"); return 0; }
static int g_restore(void) { put("restore"); return 0; }
static int g_rect(void *c, const unsigned char *p, unsigned s, int x, int y, int w, int h)
{ (void)c; (void)p; (void)s; if (x < 0 || y < 0 || w < 1 || h < 1 || x + w > 800 || y + h > 480) put("BAD"); return 0; }
static const CicFwGfxV1 gfx = {1, sizeof gfx, g_open, g_present, g_close, g_restore, g_rect};
const CicFwGfxV1 *cicfw_gfx_query(void) { return &gfx; }
