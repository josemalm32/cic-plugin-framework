/* Two VFBs that swap on every UpdateVfb, as the car's layer manager does: only the hidden
 * one may be written, and the one in front must always show the newest frame. */
#define CICFW_GFX_HOST_TEST
#include <sys/types.h>
#include <errno.h>
int kill(pid_t p, int signal) { (void)p; (void)signal; errno = ESRCH; return -1; }
#include "gfx/qnx_backend.c"
#include <assert.h>
#include <math.h>
#include <time.h>
#define W 640
#define H 240
typedef struct { unsigned px[W * H]; } Vfb;
static Vfb vfb[2], before;
static int front, swaps, stuck, dev_, source_, context_[2], bound[2];
static unsigned char *staging;
int gf_dev_attach(void **p, const char *n, CfGfDeviceInfo *i) { (void)n; (void)i; *p = &dev_; return 0; }
void gf_dev_detach(void *p) { (void)p; }
int gf_display_attach(void **p, void *d, unsigned n, CfGfDisplayInfo *i)
{ (void)d; (void)n; *p = &dev_; i->width = W; i->height = H; return 0; }
void gf_display_detach(void *p) { (void)p; }
int gf_surface_attach_by_sid(void **p, void *d, unsigned sid)
{ (void)d; if (sid != 278 && sid != 279) return -1; *p = &vfb[sid - 278]; return 0; }
CfGfSurfaceInfo *gf_surface_get_info(void *p, CfGfSurfaceInfo *i)
{ i->sid = p == &vfb[1] ? 279 : 278; i->width = W; i->height = H; i->stride = W * 4; i->format = 0x1420;
  i->flags = 0; i->vaddr = p; return i; }
void gf_surface_free(void *p) { (void)p; }
int gf_surface_attach(void **p, void *d, int w, int h, int stride, unsigned f, const void *c, unsigned char *px, unsigned fl)
{ (void)d; (void)w; (void)h; (void)stride; (void)f; (void)c; (void)fl; staging = px; *p = &source_; return 0; }
int gf_context_create(void **p) { static int n; *p = &context_[n++ & 1]; return 0; }
void gf_context_free(void *p) { (void)p; }
int gf_context_set_surface(void *p, void *s) { bound[(int *)p - context_] = s == &vfb[1]; return 0; }
int gf_draw_begin(void *p) { (void)p; return 0; }
void gf_draw_end(void *p) { (void)p; }
int gf_draw_flush(void *p) { (void)p; return 0; }
int gf_draw_blit2(void *p, void *s, void *d, int x1, int y1, int x2, int y2, int dx, int dy)
{ int y; (void)s; (void)d; assert(x1 == dx && y1 == dy);
  for (y = y1; y <= y2; ++y)
      memcpy(&vfb[bound[(int *)p - context_]].px[y * W + x1], staging + (y * W + x1) * 4, (size_t)(x2 - x1 + 1) * 4);
  return 0; }
int lmgrComponentConnect(void) { return 0; }
int lmgrComponentDisconnect(void) { return 0; }
int lmgrRegisterDisplayable(int c, int w, int h, int f) { (void)c; (void)w; (void)h; assert(!f); return 0; }
int lmgrUnregisterDisplayable(int c) { (void)c; return 0; }
int lmgrGetVfb(int c, int v[3]) { (void)c; v[0] = 278 + !front; v[1] = -1; v[2] = 10; return 0; }
int lmgrUpdateVfb(int c) { (void)c; if (!stuck) front = !front; ++swaps; return 0; }
int lmgrShowDisplayables(int *c, int n, int d) { (void)c; (void)n; (void)d; return 0; }

static unsigned frame[W * H];
static CfQnxGfx q;
static CfLmgr l;
static int present(int x, int y, int w, int h)
{ return cf_lmgr_present_rect(&l, (const unsigned char *)(frame + y * W + x), W * 4, x, y, w, h); }
static void fill(int x, int y, int w, int h, unsigned v)
{ int r, c; for (r = y; r < y + h; ++r) for (c = x; c < x + w; ++c) frame[r * W + c] = v; }
static void start(int gf)
{
    int w, h;
    front = 0; stuck = 0; memset(vfb, 0x33, sizeof vfb);
    fill(0, 0, W, H, 0xff101010u);
    assert(cf_qnx_gfx_init(&q, &w, &h) == 0);
    q.direct = gf ? -1 : 1; /* not timed here: test_gfx_qnx covers the choice */
    memcpy(q.order, "\0\1\2\3", 4);
    assert(cf_lmgr_open(&l, &cf_qnx_lmgr_ops, &q, w, h) == 0 && present(0, 0, W, H) == 0);
    assert(l.count == 2 && !q.all && q.direct == (gf ? -1 : 1));
    assert(!memcmp(vfb[front].px, frame, sizeof frame));
}
static void stop(void) { cf_lmgr_close(&l); cf_qnx_gfx_finish(&q); assert(!q.master && !q.image[0] && !q.image[1]); }
static void needle(double a, unsigned v)
{
    int r, t;
    for (r = 20; r < 110; ++r) for (t = -3; t <= 3; ++t)
        frame[(120 + (int)(r * sin(a) + t * cos(a))) * W + 160 + (int)(r * cos(a) - t * sin(a))] = v;
}
int main(void)
{
    int gf, n, k, x, y, w, h;
    unsigned long page, both, one;
    for (gf = 0; gf < 2; ++gf) {
        start(gf);
        srand(7);
        for (n = 0; n < 400; ++n) {
            /* Changes inside the rectangle, now and then none or a pixel back to its old value. */
            x = rand() % W; y = rand() % H; w = 1 + rand() % (W - x); h = 1 + rand() % (H - y);
            if (n % 5) fill(x + w / 3, y + h / 3, 1 + w / 3, 1 + h / 3, 0xff000000u | (unsigned)(rand() % 4) * 0x404040u);
            before = vfb[front];
            swaps = 0;
            assert(present(x, y, w, h) == 0 && swaps <= 1);
            assert(!memcmp(vfb[front].px, frame, sizeof frame)); /* newest frame, never an old one */
            assert(!memcmp(vfb[swaps ? !front : front].px, before.px, sizeof before.px)); /* the shown one is not touched */
        }
        assert(!q.all);
        stop();
    }
    /* The cost: a page change and a moving needle, against writing both VFBs. */
    start(0);
    sent_pixels = 0; fill(0, 0, W, H, 0xff202020u); present(0, 0, W, H); page = sent_pixels;
    assert(page == W * H);
    needle(0, ~0u); present(0, 0, W, H); /* the other VFB catches up with the page here */
    assert(sent_pixels == 2 * W * H);
    for (k = 0; k < 2; ++k) {
        q.all = k; sent_pixels = 0;
        for (n = 0; n < 100; ++n) {
            needle((n + k * 100) * .03, 0xff202020u); needle((n + k * 100 + 1) * .03, ~0u);
            assert(present(0, 0, W, H) == 0 && !memcmp(vfb[front].px, frame, sizeof frame));
        }
        *(k ? &both : &one) = sent_pixels;
    }
    q.all = 0; q.written = 0;
    printf("overlay swap: page %lu px at once, needle %lu px against %lu in both\n", page, one, both);
    assert(one < both * 3 / 4);
    /* A swap that does not happen: both are written from then on, and the picture is right
     * whichever one ends up in front. */
    stuck = 1; fill(5, 5, 50, 50, 0xff00ff00u); assert(present(0, 0, W, H) == 0 && q.all);
    stuck = 0; fill(60, 5, 50, 50, 0xff0000ffu); assert(present(0, 0, W, H) == 0);
    assert(!memcmp(vfb[0].px, frame, sizeof frame) && !memcmp(vfb[1].px, frame, sizeof frame));
    stop();
    start(0); assert(!q.all); stop(); /* measured again the next time the overlay opens */
    puts("overlay swap: only the hidden buffer written, newest frame in front, late swap tolerated");
    return 0;
}
