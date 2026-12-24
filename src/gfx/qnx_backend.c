/* Private CIC SH4 declarations, not the later QNX/ARM surface layout.
 * Offsets verified in local libgf.so.1 gf_surface_get_info @0x12d40.
 * Source hash/provenance and unverified assumptions: docs/develop/lvgl-standalone.md. */
#include "qnx_backend.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#ifndef CICFW_GFX_HOST_TEST
#include <sys/mman.h>
#endif

/* The staging image is read by GF's blitter, not by the CPU: SH4 data cache is
 * write-back, so cached CPU writes may never reach RAM before the blit (car
 * 0.8.3: white overlay with faint text; the emulator has no cache). Use
 * physically contiguous, uncached memory, as QNX does for DMA buffers. */
static unsigned char *staging_alloc(size_t bytes)
{
#if defined(PROT_NOCACHE) && defined(MAP_PHYS)
    void *p = mmap(0, bytes, PROT_READ | PROT_WRITE | PROT_NOCACHE,
                   MAP_PHYS | MAP_ANON, NOFD, 0);
    if (p == MAP_FAILED) { fprintf(stderr, "staging mmap nocache failed: %d\n", errno); return 0; }
    memset(p, 0, bytes);
    fprintf(stderr, "staging %lu B uncached contiguous\n", (unsigned long)bytes);
    return p;
#else
    return calloc(1, bytes);
#endif
}
static void staging_free(unsigned char *p, int w, int h)
{
    if (!p) return;
#if defined(PROT_NOCACHE) && defined(MAP_PHYS)
    munmap(p, (size_t)w * (unsigned)h * 4u);
#else
    (void)w; (void)h; free(p);
#endif
}

#pragma pack(1)
typedef struct {
    unsigned ndisplays, flags;
    const char *description;
    unsigned vendor, device;
    int index;
    long reserved[3];
} CfGfDeviceInfo;
typedef struct {
    unsigned nlayers, main_layer;
    unsigned short width, height;
    unsigned format;
    int refresh;
    long reserved[6];
} CfGfDisplayInfo;
typedef struct {
    unsigned sid;
    int width, height;
    unsigned format, stride;
    unsigned char *vaddr;
    unsigned long long paddr;
    int ncolors;
    void *colors;
    unsigned flags;
    long reserved[6];
} CfGfSurfaceInfo;
#pragma pack()
#ifndef CICFW_GFX_HOST_TEST
typedef char cf_gf_sh4_pointer[(sizeof(void *) == 4) ? 1 : -1];
typedef char cf_gf_vaddr_offset[(offsetof(CfGfSurfaceInfo, vaddr) == 20) ? 1 : -1];
typedef char cf_gf_flags_offset[(offsetof(CfGfSurfaceInfo, flags) == 40) ? 1 : -1];
#endif

extern int gf_dev_attach(void **, const char *, CfGfDeviceInfo *);
extern void gf_dev_detach(void *);
extern int gf_display_attach(void **, void *, unsigned, CfGfDisplayInfo *);
extern void gf_display_detach(void *);
extern int gf_surface_attach_by_sid(void **, void *, unsigned);
extern CfGfSurfaceInfo *gf_surface_get_info(void *, CfGfSurfaceInfo *);
extern void gf_surface_free(void *);
extern int gf_surface_attach(void **, void *, int, int, int, unsigned,
                             const void *, unsigned char *, unsigned);
extern int gf_context_create(void **);
extern void gf_context_free(void *);
extern int gf_context_set_surface(void *, void *);
extern int gf_draw_begin(void *);
extern void gf_draw_end(void *);
extern int gf_draw_flush(void *);
extern int gf_draw_blit2(void *, void *, void *, int, int, int, int, int, int);
#include <time.h>
extern int lmgrComponentConnect(void);
extern int lmgrComponentDisconnect(void);
extern int lmgrRegisterDisplayable(int, int, int, int);
extern int lmgrUnregisterDisplayable(int);
extern int lmgrGetVfb(int, int[3]);
extern int lmgrUpdateVfb(int);
extern int lmgrShowDisplayables(int *, int, int);

static int connect_(void *u) { (void)u; return lmgrComponentConnect(); }
static void disconnect_(void *u) { (void)u; lmgrComponentDisconnect(); }
static int owner_write(CfQnxGfx *q, int registered, int create)
{
    FILE *f;
    int fd, rc;
    if (!q->owner_path) return 0;
    fd = open(q->owner_path, O_WRONLY | (create ? O_CREAT | O_EXCL : O_TRUNC), 0600);
    if (fd < 0) return -1;
    f = fdopen(fd, "w");
    if (!f) { close(fd); return -1; }
    rc = fprintf(f, "CFW_GFX_OWNER_V1 %ld %d\n", (long)getpid(), registered) < 0 ? -1 : 0;
    if (fclose(f) != 0) rc = -1;
    return rc;
}
static int register_(void *u, int c, int w, int h)
{
    CfQnxGfx *q = u;
    int rc = lmgrRegisterDisplayable(c, w, h, 0);
    if (rc != 0) return rc;
    if (owner_write(q, 1, 1) != 0) {
        lmgrUnregisterDisplayable(c);
        fprintf(stderr, "could not record displayable ownership\n");
        return -1;
    }
    return 0;
}
static void unregister_(void *u, int c)
{
    CfQnxGfx *q = u;
    int rc = lmgrUnregisterDisplayable(c);
    if (rc != 0) fprintf(stderr, "unregister %d failed: %d; ownership retained for rescue\n", c, rc);
    else if (q->owner_path) {
        if (q->restore_failed) owner_write(q, 0, 0);
        else unlink(q->owner_path);
    }
}
/* Diagnostic: log the first GetVfb answers (they change on every frame) and describe words 1/2 (the AA
 * splash calls word 2 "alpha sid"). Read-only: attach, get_info, free. */
static void vfb_describe(CfQnxGfx *q, int k, int sid)
{
    void *h = 0;
    CfGfSurfaceInfo info;
    int rc;
    if (sid < 0) return;
    rc = gf_surface_attach_by_sid(&h, q->dev, (unsigned)sid);
    if (rc != 0) { fprintf(stderr, "VFBDIAG word%d sid=%d attach rc=%d\n", k, sid, rc); return; }
    memset(&info, 0, sizeof info);
    if (gf_surface_get_info(h, &info))
        fprintf(stderr, "VFBDIAG word%d sid=%d %dx%d format=%x stride=%u flags=%x\n",
                k, sid, info.width, info.height, info.format, info.stride, info.flags);
    else fprintf(stderr, "VFBDIAG word%d sid=%d get_info failed\n", k, sid);
    gf_surface_free(h);
}
static int get_(void *u, int c, int v[3])
{
    static int last[3] = {-2, -2, -2}, told;
    CfQnxGfx *q = u;
    int rc = lmgrGetVfb(c, v);
    if (rc == 0 && told < 4 && (v[0] != last[0] || v[1] != last[1] || v[2] != last[2])) {
        int k;
        ++told;
        fprintf(stderr, "VFBDIAG cid=%d words={%d,%d,%d}\n", c, v[0], v[1], v[2]);
        for (k = 1; k < 3; ++k) if (v[k] != last[k]) vfb_describe(q, k, v[k]);
        last[0] = v[0]; last[1] = v[1]; last[2] = v[2];
    } else if (rc != 0) fprintf(stderr, "VFBDIAG cid=%d GetVfb rc=%d\n", c, rc);
    if (rc == 0) {
        /* The VFB just written must be in front now. If it is still the hidden one, the
         * swap is late or there is a single VFB: keep every known VFB up to date. */
        if (q->written && v[0] == q->written && !q->all) {
            q->all = 1;
            fprintf(stderr, "overlay buffers: sid %d did not swap, writing all of them\n", v[0]);
        }
        else if (q->written && v[0] != q->written && !q->swaps && !q->all) {
            q->swaps = 1;
            fprintf(stderr, "overlay buffers: they swap, writing only the hidden one\n");
        }
        q->hidden = v[0];
    }
    return rc;
}

/* Runs of equal pixels shorter than this are sent with their neighbours. */
#define RUN_GAP 8
#define PROBE_ROWS 128
static unsigned clock_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)t.tv_sec * 1000u + (unsigned)(t.tv_nsec / 1000000);
}
static unsigned *vfb_pixel(const CfQnxGfx *q, int i, int x, int y)
{
    return (unsigned *)(q->dvaddr[i] + (size_t)y * q->dstride[i] + (size_t)x * 4u);
}
/* What VFB i holds, in cached memory. */
static unsigned *image_pixel(const CfQnxGfx *q, int i, int x, int y)
{
    return (unsigned *)q->image[i] + (size_t)y * (unsigned)q->master_w + x;
}
static unsigned to_vfb(const CfQnxGfx *q, unsigned v)
{
    unsigned k, out = 0;
    for (k = 0; k < 4; ++k)
        out |= (q->order[k] < 4 ? (v >> (q->order[k] * 8u)) & 255u : q->fixed[k]) << (k * 8u);
    return out;
}
static void cpu_rect(CfQnxGfx *q, int i, int x, int y, int w, int h)
{
    int row, n;
    int same = !memcmp(q->order, "\0\1\2\3", 4), turned = !memcmp(q->order, "\3\0\1\2", 4);
    for (row = y; row < y + h; ++row) {
        volatile unsigned *d = vfb_pixel(q, i, x, row);
        const unsigned *s = image_pixel(q, i, x, row);
        if (turned) {
            for (n = w; n--; ++s) *d++ = *s << 8 | *s >> 24;
            continue;
        }
        if (!same) {
            unsigned last = *s, out = to_vfb(q, last);
            for (n = w; n--; ++s) { if (*s != last) { last = *s; out = to_vfb(q, last); } *d++ = out; }
            continue;
        }
        for (n = w; n >= 4; n -= 4, d += 4, s += 4) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3]; }
        while (n--) *d++ = *s++;
    }
}
static int gf_rect(CfQnxGfx *q, int i, int x, int y, int w, int h)
{
    int rc;
    if (gf_draw_begin(q->contexts[i]) != 0) return -1;
    rc = gf_draw_blit2(q->contexts[i], q->sources[i], 0, x, y, x + w - 1, y + h - 1, x, y);
    if (rc == 0) rc = gf_draw_flush(q->contexts[i]);
    gf_draw_end(q->contexts[i]);
    if (rc != 0) { fprintf(stderr, "GF blit/flush failed: %d\n", rc); return -1; }
    return 0;
}
static void to_master(CfQnxGfx *q, int i, int x, int y, int w, int h)
{
    int row;
    for (row = y; row < y + h; ++row)
        memcpy(q->master + ((size_t)row * (unsigned)q->master_w + (unsigned)x) * 4u,
               image_pixel(q, i, x, row), (size_t)w * 4u);
}
/* The VFB may keep its bytes in another order than the format GF reports: written raw, a
 * black background came out red in the car (2026-12-22). Let GF draw two known pixels
 * and read what it stored. 0 learned, 1 not a byte order (GF only), -1 error. */
static int learn_order(CfQnxGfx *q, int i)
{
    static const unsigned known[2] = {0xff112233u, 0xff445566u};
    volatile unsigned *d = vfb_pixel(q, i, 0, 0);
    unsigned *m = (unsigned *)q->master, got[2], k, c, t0;
    if (q->master_w < 2) return 1;
    d[0] = d[1] = 0x5a5a5a5au;
    m[0] = known[0]; m[1] = known[1];
    if (gf_rect(q, i, 0, 0, 2, 1) != 0) return -1;
    t0 = clock_ms(); /* the flush may return before the blit ends */
    do { got[0] = d[0]; got[1] = d[1]; }
    while ((got[0] == 0x5a5a5a5au || got[1] == 0x5a5a5a5au) && clock_ms() - t0 < 200u);
    for (k = 0; k < 4; ++k) {
        unsigned v = (got[0] >> (k * 8u)) & 255u;
        for (c = 0; c < 4; ++c) if (((known[0] >> (c * 8u)) & 255u) == v) break;
        q->order[k] = (unsigned char)c; q->fixed[k] = (unsigned char)v;
    }
    fprintf(stderr, "overlay pixel: FF112233 stored as %08X, FF445566 as %08X\n", got[0], got[1]);
    for (c = 0; c < 3; ++c) if (!memchr(q->order, (int)c, 4)) return 1;
    return to_vfb(q, known[0]) == got[0] && to_vfb(q, known[1]) == got[1] ? 0 : 1;
}
/* Car 2026-12-22: staging + GF blit takes ~1 s per full frame (GF reads the uncached
 * staging in software). CPU writes to the VFB showed the right colours in the car
 * (2026-12-13). Time both on the first frame, before it is shown, and keep the faster. */
static int choose_path(CfQnxGfx *q, int i)
{
    int rows = q->master_h / 2, y, x, ok = 1;
    unsigned t0, cpu, gf;
    q->direct = -1;
    if (!q->dvaddr[i] || q->dformat[i] != 0x1420u || ((size_t)q->dvaddr[i] & 3u) ||
        (q->dstride[i] & 3u) || q->dstride[i] < (unsigned)q->master_w * 4u || rows < 1) return 0;
    if (rows > PROBE_ROWS) rows = PROBE_ROWS;
    y = learn_order(q, i);
    if (y) return y < 0 ? -1 : 0;
    t0 = clock_ms();
    cpu_rect(q, i, 0, 0, q->master_w, rows);
    for (y = 0; y < rows; y += 16) for (x = 0; x < q->master_w; x += 64)
        if (*(volatile unsigned *)vfb_pixel(q, i, x, y) != to_vfb(q, *image_pixel(q, i, x, y))) ok = 0;
    cpu = clock_ms() - t0;
    t0 = clock_ms();
    to_master(q, i, 0, rows, q->master_w, rows);
    if (gf_rect(q, i, 0, rows, q->master_w, rows) != 0) return -1;
    gf = clock_ms() - t0;
    if (ok && cpu <= gf) q->direct = 1;
    fprintf(stderr, "overlay path: %s (%d rows: cpu=%u ms gf=%u ms readback=%s)\n",
            q->direct == 1 ? "direct" : "GF blit", rows, cpu, gf, ok ? "ok" : "differs");
    return 0;
}
#ifdef CICFW_GFX_HOST_TEST
static unsigned long sent_pixels;
#endif
static int send_rect(CfQnxGfx *q, int i, int x, int y, int w, int h)
{
#ifdef CICFW_GFX_HOST_TEST
    sent_pixels += (unsigned long)w * (unsigned long)h;
#endif
    if (q->direct == 1 && q->dvaddr[i] && q->dformat[i] == 0x1420u) { cpu_rect(q, i, x, y, w, h); return 0; }
    to_master(q, i, x, y, w, h);
    return gf_rect(q, i, x, y, w, h);
}
/* The layer manager keeps two VFBs per displayable: GetVfb names the hidden one and
 * UpdateVfb brings it to the front (car layermanager 0x080508a4 / 0x080508f0). Only the
 * hidden one is written. span[i] keeps, for each row, the first and last column that may
 * differ between VFB i and the newest frame; image[i] tells which pixels really do. */
static void widen(CfQnxGfx *q, int i, int row, int first, int last)
{
    short *c = q->span[i] + row * 2;
    if (c[0] > first) c[0] = (short)first;
    if (c[1] < last) c[1] = (short)last;
}
/* Bring VFB i to the newest frame: src inside the rectangle, the last written VFB outside. */
static int write_buffer(CfQnxGfx *q, int i, const unsigned char *src, unsigned stride, int x, int y, int w, int h)
{
    int row, top = 0, left = 0, right = 0, rows = 0;
    for (row = 0; row < q->master_h; ++row) {
        short *c = q->span[i] + row * 2;
        unsigned *d = image_pixel(q, i, 0, row);
        const unsigned *o = image_pixel(q, q->newest, 0, row);
        const unsigned *s = row >= y && row < y + h ? (const unsigned *)(src + (size_t)(row - y) * stride) : 0;
        int first = -1, last = -1, at;
        for (at = c[0]; at <= c[1]; ++at) {
            unsigned v = s && at >= x && at < x + w ? s[at - x] : o[at];
            if (v == d[at]) continue;
            d[at] = v;
            if (q->fresh[i]) continue;
            if (q->direct == 1 && first >= 0 && at - last > RUN_GAP) {
                if (send_rect(q, i, first, row, last - first + 1, 1) != 0) return -1;
                first = -1;
            }
            if (first < 0) first = at;
            last = at;
        }
        c[0] = (short)q->master_w; c[1] = -1;
        if (q->direct == 1) {
            if (first >= 0 && send_rect(q, i, first, row, last - first + 1, 1) != 0) return -1;
            continue;
        }
        /* Each GF call has a fixed cost: join the changed rows into bands. */
        if (first >= 0) {
            if (!rows) { top = row; left = first; right = last; }
            if (first < left) left = first;
            if (last > right) right = last;
            rows = row - top + 1;
        }
        if (rows && (row == q->master_h - 1 || row - (top + rows) >= RUN_GAP)) {
            if (send_rect(q, i, left, top, right - left + 1, rows) != 0) return -1;
            rows = 0;
        }
    }
    if (q->fresh[i]) {
        if (!q->direct && choose_path(q, i) != 0) return -1;
        if (send_rect(q, i, 0, 0, q->master_w, q->master_h) != 0) return -1;
        q->fresh[i] = 0;
    }
    return 0;
}
/* Page changes and moving gauges repaint large areas that mostly keep their pixels:
 * send only the runs that differ. */
static int push_(void *u, const unsigned char *src, unsigned stride, int x, int y, int w, int h)
{
    CfQnxGfx *q = u;
    int row, i, target = -1, sent = 0, whole;
    if (!q->master || ((size_t)src & 3u) || (stride & 3u) || x < 0 || y < 0 || w < 1 || h < 1 ||
        x + w > q->master_w || y + h > q->master_h) return -1;
    whole = w == q->master_w && h == q->master_h;
    for (i = 0; i <= CF_GFX_MAX_BUFFERS; ++i) if (q->handles[i]) {
        if (q->sid[i] == q->hidden) target = i;
        if (q->fresh[i]) {
            sent = 1;
            for (row = 0; row < q->master_h; ++row) widen(q, i, row, 0, q->master_w - 1);
        }
    }
    if (target < 0) q->all = 1;
    if (q->newest < 0) {
        if (!whole) return -1; /* nothing to complete a partial frame with */
        for (i = 0; !q->handles[i]; ++i) ;
        q->newest = i;
    } else for (row = 0; row < h; ++row) {
        const unsigned *s = (const unsigned *)(src + (size_t)row * stride);
        const unsigned *d = image_pixel(q, q->newest, x, y + row);
        int first = 0, last = w - 1;
        if (!memcmp(s, d, (size_t)w * 4u)) continue;
        while (s[first] == d[first]) ++first;
        while (s[last] == d[last]) --last;
        sent = 1;
        for (i = 0; i <= CF_GFX_MAX_BUFFERS; ++i)
            if (q->handles[i]) widen(q, i, y + row, x + first, x + last);
    }
    if (q->all) for (i = 0; !sent && i <= CF_GFX_MAX_BUFFERS; ++i) if (q->handles[i])
        for (row = 0; row < q->master_h; ++row) if (q->span[i][row * 2 + 1] >= 0) { sent = 1; break; }
    if (!sent) return 0;
    for (i = 0; i <= CF_GFX_MAX_BUFFERS; ++i)
        if (q->handles[i] && (q->all || i == target)) {
            if (write_buffer(q, i, src, stride, x, y, w, h) != 0) return -1;
            if (!q->all) q->newest = i;
        }
    if (q->all) for (i = 0; i <= CF_GFX_MAX_BUFFERS; ++i) if (q->handles[i]) q->newest = i;
    q->written = q->hidden;
    return 1;
}
static int update_(void *u, int c) { (void)u; return lmgrUpdateVfb(c); }
static int show_(void *u, int c)
{
    CfQnxGfx *q = u;
    int rc = lmgrShowDisplayables(&c, 1, 0);
    if (c == 256) q->restore_failed = rc != 0;
    return rc;
}

static void image_free(CfQnxGfx *q, int i)
{
    free(q->image[i]); q->image[i] = 0;
    free(q->span[i]); q->span[i] = 0;
}
static int map_(void *user, int sid, CfGfxSurface *s)
{
    CfQnxGfx *q = user;
    CfGfSurfaceInfo info;
    void *handle = 0, *source = 0, *context = 0;
    unsigned char *pixels = 0;
    size_t bytes;
    int i, row;
    if (gf_surface_attach_by_sid(&handle, q->dev, (unsigned)sid) != 0) return 1;
    memset(&info, 0, sizeof info);
    if (!gf_surface_get_info(handle, &info)) { gf_surface_free(handle); return -1; }
    fprintf(stderr, "VFB sid=%d %dx%d format=%x stride=%u flags=%x vaddr=%p\n",
            sid, info.width, info.height, info.format, info.stride, info.flags, info.vaddr);
    /* Our own BGRA8888 staging memory and a GF drawing context, as the AA splash
     * does. push_ writes to the destination vaddr instead when that is faster. */
    if (info.format == 0x1420u || info.format == 0x1310u) s->format = CF_GFX_BGRA8888;
    else { gf_surface_free(handle); return 1; }
    if (info.sid != (unsigned)sid ||
        info.width < 1 || info.width > CF_GFX_MAX_WIDTH ||
        info.height < 1 || info.height > CF_GFX_MAX_HEIGHT || info.stride > 1048576u) {
        gf_surface_free(handle); return -1;
    }
    for (i = 0; i <= CF_GFX_MAX_BUFFERS; ++i) if (!q->handles[i]) break;
    if (i > CF_GFX_MAX_BUFFERS) { gf_surface_free(handle); return -1; }
    bytes = (size_t)info.width * (unsigned)info.height * 4u;
    if (!q->master) {
        q->master = staging_alloc(bytes);
        q->master_w = info.width; q->master_h = info.height; q->newest = -1;
    }
    q->image[i] = malloc(bytes);
    q->span[i] = malloc((unsigned)info.height * 2u * sizeof(short));
    if (!q->image[i] || !q->span[i] || !q->master || q->master_w != info.width || q->master_h != info.height) {
        image_free(q, i);
        gf_surface_free(handle); return -1;
    }
    memset(q->image[i], 0, bytes);
    for (row = 0; row < info.height; ++row) { q->span[i][row * 2] = (short)info.width; q->span[i][row * 2 + 1] = -1; }
    pixels = q->master;
    if (gf_surface_attach(&source, q->dev, info.width, info.height,
            info.width * 4, 0x1420u, 0, pixels, 0) != 0 ||
        gf_context_create(&context) != 0 || gf_context_set_surface(context, handle) != 0) {
        if (context) gf_context_free(context);
        if (source) gf_surface_free(source);
        image_free(q, i);
        gf_surface_free(handle); return -1;
    }
    q->handles[i] = handle; q->sid[i] = sid;
    q->dvaddr[i] = info.vaddr; q->dstride[i] = info.stride;
    q->dformat[i] = info.format; q->fresh[i] = 1;
    q->sources[i] = source; q->contexts[i] = context; q->pixels[i] = pixels;
    q->widths[i] = info.width; q->heights[i] = info.height;
    s->pixels = pixels; s->width = info.width; s->height = info.height;
    s->stride = (unsigned)info.width * 4u; s->capacity = bytes;
    return 0;
}
static void unmap_(void *user, int sid)
{
    CfQnxGfx *q = user;
    int i;
    for (i = 0; i <= CF_GFX_MAX_BUFFERS; ++i) if (q->handles[i] && q->sid[i] == sid) {
        gf_context_free(q->contexts[i]); q->contexts[i] = 0;
        gf_surface_free(q->sources[i]); q->sources[i] = 0;
        gf_surface_free(q->handles[i]); q->handles[i] = 0;
        q->pixels[i] = 0;
        image_free(q, i);
        if (q->newest == i) q->newest = -1;
        for (i = 0; i <= CF_GFX_MAX_BUFFERS; ++i) if (q->handles[i]) return;
        staging_free(q->master, q->master_w, q->master_h); q->master = 0;
        q->direct = 0;
        q->hidden = q->written = q->all = q->swaps = 0; return;
    }
}
const CfLmgrOps cf_qnx_lmgr_ops = {
    connect_, disconnect_, register_, unregister_, get_, map_, unmap_, update_, show_,
    push_
};
int cf_qnx_gfx_init(CfQnxGfx *q, int *w, int *h)
{
    CfGfDeviceInfo dev;
    CfGfDisplayInfo disp;
    memset(q, 0, sizeof *q); memset(&dev, 0, sizeof dev); memset(&disp, 0, sizeof disp);
    if (gf_dev_attach(&q->dev, (const char *)0, &dev) != 0) return -1;
    if (gf_display_attach(&q->display, q->dev, 0, &disp) != 0) {
        cf_qnx_gfx_finish(q); return -1;
    }
    *w = disp.width; *h = disp.height;
    fprintf(stderr, "CIC display %dx%d format=%x; cid=%d\n", *w, *h, disp.format, CF_GFX_CID);
    if (*w < 1 || *h < 1 || *w > CF_GFX_MAX_WIDTH || *h > CF_GFX_MAX_HEIGHT) {
        cf_qnx_gfx_finish(q); return -1;
    }
    return 0;
}
void cf_qnx_gfx_finish(CfQnxGfx *q)
{
    int i;
    for (i = 0; i <= CF_GFX_MAX_BUFFERS; ++i) if (q->handles[i]) {
        unmap_(q, q->sid[i]);
    }
    staging_free(q->master, q->master_w, q->master_h); q->master = 0;
    if (q->display) { gf_display_detach(q->display); q->display = 0; }
    if (q->dev) { gf_dev_detach(q->dev); q->dev = 0; }
}
int cf_qnx_gfx_restore(const char *owner_path)
{
    int cid = 256, rc, registered;
    long pid;
    char magic[32];
    FILE *f;
    if (!owner_path || !(f = fopen(owner_path, "r"))) return -1;
    rc = fscanf(f, "%31s %ld %d", magic, &pid, &registered);
    fclose(f);
    if (rc != 3 || strcmp(magic, "CFW_GFX_OWNER_V1") || pid <= 1 ||
        (registered != 0 && registered != 1)) return -1;
    /* Never revoke a living renderer's displayable or a different invocation. */
    if (kill((pid_t)pid, 0) == 0 || errno != ESRCH) return -1;
    if (lmgrComponentConnect() != 0) return -1;
    rc = lmgrShowDisplayables(&cid, 1, 0);
    if (rc == 0 && registered) rc = lmgrUnregisterDisplayable(CF_GFX_CID);
    lmgrComponentDisconnect();
    if (rc == 0) unlink(owner_path);
    return rc;
}
