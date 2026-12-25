/* cicfw-app: the process of one isolated app (include/cicfw/app.h). Started by the supervisor in
 * runtime.so with a pipe on 0 and another on 3; 1 and 2 are the log of the app.
 *   cicfw-app <app dir> <id> <name>
 *   cicfw-app --guard <pid> <ready fd>   restores the BMW screen if that process dies */
#include "app/wire.h"
#include "app/pcm.h"
#include "runtime/logfile.h"
#include "cicfw/app.h"
#include "cicfw/diagc.h"
#include "cicfw/gfx.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __QNXNTO__
#include <spawn.h>
#endif

#ifndef CF_APP_DATA_ROOT
#define CF_APP_DATA_ROOT "/mnt/hbdebug/cicfw/data"
#endif
#ifndef CF_APP_USB_ROOTS
#define CF_APP_USB_ROOTS "/fs/usb0", "/fs/usb1"
#endif
#ifndef CF_APP_GFX_LIBRARY
#define CF_APP_GFX_LIBRARY CICFW_GFX_LIBRARY
#endif
#define FRAME_MS 20u
#define HIDDEN_MS 100u
#define BEAT_MS 1000u
#define JOBS 16u
#define REST_MS 300u /* longest rest after a slow frame */

typedef char same_values[CF_APP_SILENCE_MS == CFW_APP_HANG_MS && CF_APP_BACKGROUND == CFW_APP_BACKGROUND &&
                         CF_APP_LIST == CFW_HMI_LIST && CF_APP_SHOWN == CFW_HMI_SHOWN &&
                         CF_APP_HIDDEN == CFW_HMI_HIDDEN && CFW_CAR_NO_SERVICE == CICFW_DIAGC_NO_SERVICE &&
                         CFW_CAR_MOST == CICFW_DIAGC_MOST && CFW_CAR_LOST == CICFW_DIAGC_LOST &&
                         CFW_CAR_OPEN == CICFW_DIAGC_OPEN && CFW_CAR_IDENT_MAX == CICFW_DIAGC_ALL_MAX &&
                         CFW_CAR_IDENT_BYTES == CICFW_DIAGC_ALL_BYTES &&
                         sizeof(CfwCarIdent) == sizeof(CicFwDiagIdent) ? 1 : -1];

static CfwApp app;
static const char *app_dir, *app_id, *app_name, *self_path;
static volatile sig_atomic_t stopped;
static int leaving; /* 1 the user closed the screen, 2 cfw_exit() */

static void on_stop(int s) { (void)s; stopped = 1; }

/* ---- time and log ---- */

uint32_t cfw_time_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)t.tv_sec * 1000u + (uint32_t)(t.tv_nsec / 1000000L);
}

uint32_t cfw_unix_time(void) { return (uint32_t)time(0); }
const char *cfw_app_id(void) { return app_id; }
void cfw_exit(void) { leaving = 2; }

/* The supervisor starts this process with 1 and 2 on the log file of the app (or on /dev/null).
 * From then on this side follows the Logging setting and the size limit. */
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static int log_file; /* 1 and 2 are the file at log_path() */
static unsigned log_bytes;

static void log_path(char *out, size_t cap, const char *name)
{ snprintf(out, cap, "%s/%s%s", CF_LOG_ROOT, app_id, name); }

static void log_to(int on)
{
    char path[256];
    int fd = -1;
    if (on) {
        mkdir(CF_LOG_ROOT, 0755);
        log_path(path, sizeof path, "");
        mkdir(path, 0755);
        log_path(path, sizeof path, "/plugin.log");
        cf_log_trim(path);
        fd = open(path, O_WRONLY | O_APPEND | O_CREAT, 0644);
    }
    log_file = fd >= 0;
    if (fd < 0) fd = open("/dev/null", O_WRONLY);
    if (fd < 0) return;
    dup2(fd, 1);
    dup2(fd, 2);
    if (fd > 2) close(fd);
}

/* 1 = descriptor 2 is the file at log_path(). */
static int log_same(struct stat *mine)
{
    char path[256];
    struct stat st;
    log_path(path, sizeof path, "/plugin.log");
    return !fstat(2, mine) && !stat(path, &st) && st.st_ino == mine->st_ino && st.st_dev == mine->st_dev;
}

static void log_start(void)
{
    struct stat st;
    log_file = log_same(&st);
}

/* A full file, or one that the runtime has just renamed. log_lock held. */
static void log_check(void)
{
    struct stat st;
    log_bytes = 0;
    if (log_file && (!log_same(&st) || (long)st.st_size >= CF_LOG_MAX)) log_to(1);
}

void cfw_log(const char *format, ...)
{
    char line[512];
    int n, at;
    va_list a;
    at = snprintf(line, sizeof line, "%ld ", (long)time(0));
    va_start(a, format);
    n = vsnprintf(line + at, sizeof line - 1 - (size_t)at, format, a);
    va_end(a);
    if (n < 0) return;
    n += at;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n';
    pthread_mutex_lock(&log_lock); /* jobs may log too */
    if (write(2, line, (size_t)n) == n && (log_bytes += (unsigned)n) >= 32768u) log_check();
    pthread_mutex_unlock(&log_lock);
}

/* ---- messages to the supervisor ---- */

static pthread_mutex_t out_lock = PTHREAD_MUTEX_INITIALIZER;

static int post(const CfAppMsg *m)
{
    const char *p = (const char *)m;
    size_t left = sizeof *m;
    int rc = 0;
    pthread_mutex_lock(&out_lock);
    while (left) {
        int n = (int)write(CF_APP_FD_OUT, p, left);
        if (n < 0 && errno == EINTR && !stopped) continue;
        if (n <= 0) { stopped = 1; rc = -1; break; } /* HmiMain is gone */
        p += n;
        left -= (size_t)n;
    }
    pthread_mutex_unlock(&out_lock);
    return rc;
}

static int signal_up(unsigned kind, unsigned a, unsigned b)
{
    CfAppMsg m;
    memset(&m, 0, sizeof m);
    m.kind = kind; m.a = a; m.b = b;
    return post(&m);
}

static int strings_up(unsigned kind, unsigned a, int none, const char *const *s, unsigned n)
{
    CfAppMsg m;
    memset(&m, 0, sizeof m);
    if (!none && cf_app_pack(&m, s, n)) return -1;
    m.kind = kind; m.a = a; m.c = none != 0;
    return post(&m);
}

static volatile int own_back;

void cfw_hmi_own_back(int on) { own_back = on != 0; }

static int send_rows(const char *const *rows, const CicFwHmiRowV1 *form, unsigned count)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    CfAppMsg m;
    unsigned i;
    int rc = 0;
    memset(&m, 0, sizeof m);
    m.kind = CF_APP_ROW;
    pthread_mutex_lock(&lock);
    for (i = 0; i < count && !rc; ++i) {
        m.a = i;
        const char *text = form ? form[i].text : rows[i];
        if (form) { m.b = form[i].kind; m.c = form[i].checked != 0; }
        snprintf(m.text, CICFW_ROW_MAX, "%s", text ? text : "");
        rc = post(&m);
    }
    if (!rc) {
        memset(&m, 0, sizeof m);
        m.kind = CF_APP_ROWS; m.a = count; m.b = form != 0; m.c = (uint32_t)own_back;
        rc = post(&m);
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int cfw_hmi_rows(const char *const *rows, unsigned count)
{
    if (count > CICFW_ROWS_MAX || (count && !rows)) return -1;
    return send_rows(rows, 0, count);
}

int cfw_hmi_form(const CicFwHmiRowV1 *rows, unsigned count)
{
    unsigned i;
    if (!rows || !count || count > CICFW_ROWS_MAX) return -1;
    for (i = 0; i < count; ++i)
        if (rows[i].kind > CICFW_ROW_RADIO) return -1;
    return send_rows(0, rows, count);
}

int cfw_hmi_fullscreen(int on)
{
    if (!app.open) return -1;
    return signal_up(on ? CF_APP_ENTER : CF_APP_LEAVE, 0, 0);
}

int cfw_hmi_page(const CicFwHmiPageV1 *p)
{
    const char *s[7];
    if (!p) return strings_up(CF_APP_PAGE, 0, 1, 0, 0);
    s[0] = p->title; s[1] = p->label; s[2] = p->button; s[3] = p->radio;
    s[4] = p->tooltip[0]; s[5] = p->tooltip[1]; s[6] = p->tooltip[2];
    return strings_up(CF_APP_PAGE, p->checked, 0, s, 7);
}

int cfw_hmi_screen(const CicFwHmiScreenV1 *p)
{
    const char *s[2];
    if (!p) return strings_up(CF_APP_SCREEN, 0, 1, 0, 0);
    if (p->struct_size < sizeof *p) return -1;
    s[0] = p->title; s[1] = p->label;
    return strings_up(CF_APP_SCREEN, 0, 0, s, 2);
}

int cfw_hmi_options(const CicFwHmiOptionsV1 *p)
{
    const char *s[4];
    if (!p || p->struct_size < sizeof *p) return -1;
    s[0] = p->entry[0]; s[1] = p->entry[1]; s[2] = p->entry[2]; s[3] = p->check;
    return strings_up(CF_APP_OPTIONS, p->checked, 0, s, 4);
}

int cfw_hmi_popup(const CicFwHmiPopupV1 *p)
{
    const char *s[4];
    if (!p) return strings_up(CF_APP_POPUP, 0, 1, 0, 0);
    if (p->struct_size < sizeof *p || !p->yes) return -1;
    s[0] = p->title; s[1] = p->text; s[2] = p->yes; s[3] = p->no;
    return strings_up(CF_APP_POPUP, 0, 0, s, 4);
}

int cfw_hmi_notice(const char *text, uint32_t ms, uint32_t style)
{
    CfAppMsg m;
    memset(&m, 0, sizeof m);
    m.kind = CF_APP_NOTICE; m.a = ms; m.b = style;
    if (text && strlen(text) >= sizeof m.text) return -1;
    if (text) strcpy(m.text, text);
    return post(&m);
}

static volatile uint32_t features;

uint32_t cfw_hmi_features(void) { return features; }

/* ---- jobs ---- */

static struct { CfwJobFn work, done; void *arg; } jobs[JOBS];
static unsigned job_run, job_done, job_end; /* [done,run) finished, [run,end) waiting */
static pthread_mutex_t job_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_ready = PTHREAD_COND_INITIALIZER;
static pthread_t job_thread;
static int job_started;
static volatile int cancelled;

static void *job_main(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&job_lock);
    for (;;) {
        CfwJobFn work;
        void *arg;
        while (job_run == job_end && !cancelled) pthread_cond_wait(&job_ready, &job_lock);
        if (cancelled) break;
        work = jobs[job_run % JOBS].work;
        arg = jobs[job_run % JOBS].arg;
        pthread_mutex_unlock(&job_lock);
        work(arg);
        pthread_mutex_lock(&job_lock);
        ++job_run;
    }
    pthread_mutex_unlock(&job_lock);
    return 0;
}

int cfw_job(CfwJobFn work, CfwJobFn done, void *arg)
{
    int rc = -1;
    if (!work) return -1;
    pthread_mutex_lock(&job_lock);
    if (!cancelled && job_end - job_done < JOBS) {
        if (!job_started) job_started = pthread_create(&job_thread, 0, job_main, 0) == 0;
        if (job_started) {
            jobs[job_end % JOBS].work = work;
            jobs[job_end % JOBS].done = done;
            jobs[job_end % JOBS].arg = arg;
            ++job_end;
            pthread_cond_signal(&job_ready);
            rc = 0;
        }
    }
    pthread_mutex_unlock(&job_lock);
    return rc;
}

int cfw_job_cancelled(void) { return cancelled || stopped; }

static int in_job(void)
{
    return job_started && pthread_equal(pthread_self(), job_thread);
}

static pthread_mutex_t app_lock = PTHREAD_MUTEX_INITIALIZER;

void cfw_lock(void) { pthread_mutex_lock(&app_lock); }
void cfw_unlock(void) { pthread_mutex_unlock(&app_lock); }

void cfw_sleep_ms(uint32_t ms)
{
    uint32_t begun = cfw_time_ms();
    if (!in_job()) return;
    while (!cfw_job_cancelled() && cfw_time_ms() - begun < ms) {
        uint32_t left = ms - (cfw_time_ms() - begun);
        usleep((left < 50u ? left : 50u) * 1000u);
    }
}

static void finish_jobs(void)
{
    for (;;) {
        CfwJobFn done;
        void *arg;
        pthread_mutex_lock(&job_lock);
        if (job_done == job_run) { pthread_mutex_unlock(&job_lock); return; }
        done = jobs[job_done % JOBS].done;
        arg = jobs[job_done % JOBS].arg;
        ++job_done;
        pthread_mutex_unlock(&job_lock);
        if (done) done(arg);
    }
}

/* ---- sound ---- */

static pthread_mutex_t sound_lock = PTHREAD_MUTEX_INITIALIZER, pcm_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile uint32_t sound_want, sound_has;
static uint32_t sound_request;
static uint32_t pcm_for; /* CICFW_SOUND_* the open device is for; pcm_lock */

static int may(uint32_t what) { return sound_want == what && sound_has == what && !cfw_job_cancelled(); }
static int may_play(void) { return may(CICFW_SOUND_VOICE); }
static int may_record(void) { return may(CICFW_SOUND_MIC); }

/* The device is closed before its connection goes. A job in it leaves within 100 ms. */
static void sound_close(void)
{
    pthread_mutex_lock(&pcm_lock);
    if (pcm_for && !may(pcm_for)) { cf_pcm_close(); pcm_for = 0; }
    pthread_mutex_unlock(&pcm_lock);
}

int cfw_sound_want(uint32_t what)
{
    int rc = 0;
    if (what > CICFW_SOUND_MIC || (what && !(features & CICFW_HOST_CAP_SOUND))) return -1;
    pthread_mutex_lock(&sound_lock);
    if (what != sound_want) {
        sound_has = CICFW_SOUND_NONE;
        sound_want = what;
        sound_close();
        rc = signal_up(CF_APP_SOUND, what, ++sound_request);
    }
    pthread_mutex_unlock(&sound_lock);
    return rc;
}

uint32_t cfw_sound_have(void) { return sound_has; }

/* App thread. An answer to an earlier request says nothing about this one. */
static void sound_answer(uint32_t has, uint32_t request)
{
    pthread_mutex_lock(&sound_lock);
    if (request == sound_request && (!has || has == sound_want)) sound_has = has;
    pthread_mutex_unlock(&sound_lock);
    if (!has) sound_close();
}

/* pcm_lock held. */
static int sound_device(uint32_t what)
{
    if (!may(what)) return -1;
    if (pcm_for == what) return 0;
    if (cf_pcm_open(what == CICFW_SOUND_MIC)) { cfw_log("cfw: sound device %u unavailable", (unsigned)what); return -1; }
    pcm_for = what;
    return 0;
}

int cfw_sound_play(const int16_t *samples, uint32_t count)
{
    int rc;
    if (!in_job() || (count && !samples)) return -1;
    pthread_mutex_lock(&pcm_lock);
    rc = sound_device(CICFW_SOUND_VOICE);
    if (!rc) rc = count ? cf_pcm_play(samples, count, may_play) : cf_pcm_finish(may_play);
    pthread_mutex_unlock(&pcm_lock);
    return rc;
}

int cfw_sound_record(int16_t *samples, uint32_t count)
{
    int rc;
    if (!in_job() || !samples) return -1;
    pthread_mutex_lock(&pcm_lock);
    rc = sound_device(CICFW_SOUND_MIC);
    if (!rc) rc = cf_pcm_record(samples, count, may_record);
    pthread_mutex_unlock(&pcm_lock);
    return rc;
}

/* ---- car ---- */

#define IN_USE_MS 30000u /* after a press on its BMW list or page the app counts as in use */
static volatile int on_screen, on_page, pressed; /* full screen; BMW page or screen in front */
static volatile uint32_t pressed_at;

static void touched(void) { pressed_at = cfw_time_ms(); pressed = 1; }

/* NULL outside a job: the connection belongs to that thread. */
static CicFwDiagClient *car(void)
{
    static CicFwDiagClient client;
    static int ready;
    if (!in_job()) return 0;
    if (!ready) {
        cicfw_diagc_init(&client);
        client.cancel = &cancelled;
        ready = 1;
    }
    client.background = !on_screen && !on_page && !(pressed && cfw_time_ms() - pressed_at < IN_USE_MS);
    return &client;
}

static int answer(int rc, const CicFwDiagReply *r, CfwCarReply *reply)
{
    reply->size = r->size; reply->nrc = r->nrc; reply->cached = r->cached; reply->age_ms = r->age_ms;
    memcpy(reply->bytes, r->bytes, r->size < sizeof reply->bytes ? r->size : sizeof reply->bytes);
    return rc;
}

int cfw_car_query(unsigned ecu, const CfwCarStep *steps, unsigned count,
                  uint32_t max_age_ms, uint32_t timeout_ms, CfwCarReply *reply)
{
    CicFwDiagClient *client = car();
    CicFwDiagStep s[CICFW_DIAGC_STEPS];
    CicFwDiagReply r;
    unsigned i;
    if (!reply) return -1;
    memset(reply, 0, sizeof *reply);
    if (!client || !steps || !count || count > CICFW_DIAGC_STEPS) return -1;
    for (i = 0; i < count; ++i) { s[i].bytes = steps[i].bytes; s[i].size = steps[i].size; }
    return answer(cicfw_diagc_query(client, ecu, s, count, max_age_ms, timeout_ms, &r), &r, reply);
}

int cfw_car_ready(CfwCarReply *reply)
{
    CicFwDiagClient *client = car();
    CicFwDiagReply r;
    if (!reply) return -1;
    memset(reply, 0, sizeof *reply);
    return client ? answer(cicfw_diagc_ready(client, &r), &r, reply) : -1;
}

int cfw_car_identify_all(unsigned target, const CfwCarStep *request, CfwCarIdent *out, unsigned max,
                         uint32_t response_ms, uint32_t idle_ms)
{
    CicFwDiagClient *client = car();
    if (!client || !request || !out || !max) return -1;
    return cicfw_diagc_identify_all(client, target, request->bytes, request->size, (CicFwDiagIdent *)out, max,
                                    response_ms, idle_ms);
}

/* ---- files ---- */

static int file_path(char *out, size_t cap, int where, const char *name, int create)
{
    static const char *const usb[] = { CF_APP_USB_ROOTS };
    char dir[256];
    size_t i, n = name ? strlen(name) : 0;
    struct stat st;
    if (!n || n > 63 || name[0] == '.') return -1;
    for (i = 0; i < n; ++i) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-')) return -1;
    }
    if (where == CFW_ASSET) {
        if (create) return -1;
        snprintf(dir, sizeof dir, "%s", app_dir);
    } else if (where == CFW_DATA) {
        if (create) mkdir(CF_APP_DATA_ROOT, 0755);
        snprintf(dir, sizeof dir, "%s/%s", CF_APP_DATA_ROOT, app_id);
        if (create) mkdir(dir, 0755);
    } else if (where == CFW_USB) {
        for (i = 0; i < sizeof usb / sizeof usb[0]; ++i)
            if (!stat(usb[i], &st) && S_ISDIR(st.st_mode)) break;
        if (i == sizeof usb / sizeof usb[0]) return -1;
        snprintf(dir, sizeof dir, "%s/CFW_DATA", usb[i]);
        if (create) mkdir(dir, 0755);
        snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/%s", app_id);
        if (create) mkdir(dir, 0755);
    } else return -1;
    return snprintf(out, cap, "%s/%s", dir, name) < (int)cap ? 0 : -1;
}

long cfw_file_size(int where, const char *name)
{
    char path[384];
    struct stat st;
    if (file_path(path, sizeof path, where, name, 0) || stat(path, &st) || !S_ISREG(st.st_mode)) return -1;
    return (long)st.st_size;
}

long cfw_file_read(int where, const char *name, uint32_t offset, void *buffer, uint32_t size)
{
    char path[384];
    uint32_t at = 0;
    int fd;
    if (!buffer || file_path(path, sizeof path, where, name, 0)) return -1;
    fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    if (lseek(fd, (off_t)offset, SEEK_SET) < 0) { close(fd); return -1; }
    while (at < size) {
        int n = (int)read(fd, (char *)buffer + at, size - at);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { close(fd); return -1; }
        if (!n) break;
        at += (uint32_t)n;
    }
    close(fd);
    return (long)at;
}

static int write_all(int fd, const char *p, uint32_t size)
{
    while (size) {
        int n = (int)write(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        p += n;
        size -= (uint32_t)n;
    }
    return 0;
}

int cfw_file_write(int where, const char *name, const void *bytes, uint32_t size)
{
    char path[384], temp[392];
    int fd, bad;
    if ((size && !bytes) || file_path(path, sizeof path, where, name, 1)) return -1;
    /* '~' is not a valid name character: no app file can clash with it. */
    snprintf(temp, sizeof temp, "%s~", path);
    fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    bad = write_all(fd, (const char *)bytes, size) || fsync(fd);
    if (close(fd) || bad) { unlink(temp); return -1; }
    if (where == CFW_USB) unlink(path); /* the DOS file system does not replace on rename */
    if (rename(temp, path)) { unlink(temp); return -1; }
    return 0;
}

int cfw_file_append(int where, const char *name, const void *bytes, uint32_t size)
{
    char path[384];
    int fd, bad;
    if ((size && !bytes) || file_path(path, sizeof path, where, name, 1)) return -1;
    fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return -1;
    bad = write_all(fd, (const char *)bytes, size);
    return close(fd) || bad ? -1 : 0;
}

int cfw_file_remove(int where, const char *name)
{
    char path[384];
    if (where == CFW_ASSET || file_path(path, sizeof path, where, name, 0)) return -1;
    return unlink(path) ? -1 : 0;
}

/* ---- screen ---- */

static const CicFwGfxV1 *gfx;
static void *overlay;
static int visible, opened, width, height, need_full;
static unsigned char *pixels;
static lv_color_t *draw_pixels;
static CicFwUi *ui;
static int dirty, dx1, dy1, dx2, dy2, drawn;

/* Loaded on demand and kept out of the symbols an app can see. */
static const CicFwGfxV1 *graphics(void)
{
    void *lib = dlopen(CF_APP_GFX_LIBRARY, RTLD_NOW | RTLD_LOCAL);
    CicFwGfxQueryFn query = lib ? (CicFwGfxQueryFn)dlsym(lib, CICFW_GFX_QUERY_SYMBOL) : 0;
    const CicFwGfxV1 *g = query ? query() : 0;
    if (!g || g->abi_major != CICFW_GFX_ABI_MAJOR || g->struct_size < CICFW_GFX_RECT_SIZE) {
        cfw_log("cfw: graphics unavailable: %s", lib ? "version" : dlerror());
        return 0;
    }
    return g;
}

/* An independent process restores the BMW screen when this one dies. */
static int guard_main(long owner, int ready)
{
    const CicFwGfxV1 *g = graphics();
    if (!g || owner <= 1 || write(ready, "R", 1) != 1) return 3;
    close(ready);
    close(CF_APP_FD_IN);
    while (kill((pid_t)owner, 0) == 0 || errno == EPERM) usleep(100000);
    return g->restore() ? 4 : 0;
}

static pid_t guard_start(void)
{
    char owner[16], *argv[5], byte = 0;
    int p[2], status;
    pid_t pid;
    fd_set set;
    struct timeval wait;
    if (pipe(p)) return -1;
    snprintf(owner, sizeof owner, "%ld", (long)getpid());
    argv[0] = (char *)self_path;
    argv[1] = (char *)"--guard";
    argv[2] = owner;
    argv[3] = (char *)"0"; /* its descriptor 0 is the ready pipe */
    argv[4] = 0;
#ifdef __QNXNTO__
    {   /* fork() is not available in a process with threads */
        int map[3];
        map[0] = p[1]; map[1] = 1; map[2] = 2;
        pid = spawn(self_path, 3, map, 0, argv, 0);
    }
#else
    pid = fork();
    if (!pid) {
        dup2(p[1], 0);
        close(p[0]); close(p[1]); close(CF_APP_FD_OUT);
        execv(self_path, argv);
        _exit(127);
    }
#endif
    close(p[1]);
    FD_ZERO(&set);
    FD_SET(p[0], &set);
    wait.tv_sec = 3; wait.tv_usec = 0;
    if (pid > 0 && (select(p[0] + 1, &set, 0, 0, &wait) != 1 || read(p[0], &byte, 1) != 1 || byte != 'R')) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        pid = -1;
    }
    close(p[0]);
    return pid;
}

static void changed(int x1, int y1, int x2, int y2)
{
    if (!dirty) { dirty = 1; dx1 = x1; dy1 = y1; dx2 = x2; dy2 = y2; return; }
    if (x1 < dx1) dx1 = x1;
    if (y1 < dy1) dy1 = y1;
    if (x2 > dx2) dx2 = x2;
    if (y2 > dy2) dy2 = y2;
}

/* LVGL has already drawn into pixels. It reports the whole screen here: what changed is in its list. */
static void flush_direct(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *colors)
{
    lv_disp_t *d = _lv_refr_get_disp_refreshing();
    unsigned i;
    (void)area; (void)colors;
    if (lv_disp_flush_is_last(drv)) {
        for (i = 0; d && i < d->inv_p; ++i) {
            const lv_area_t *a = &d->inv_areas[i];
            if (!d->inv_area_joined[i])
                changed(a->x1 < 0 ? 0 : a->x1, a->y1 < 0 ? 0 : a->y1,
                        a->x2 >= width ? width - 1 : a->x2, a->y2 >= height ? height - 1 : a->y2);
        }
        if (!drawn) { /* what LVGL has not drawn yet is still transparent */
            uint32_t *p = (uint32_t *)pixels, *end = p + (size_t)width * (size_t)height;
            while (p < end) *p++ |= 0xff000000u;
            drawn = 1;
        }
    }
    lv_disp_flush_ready(drv);
}

static void flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *colors)
{
    int x1 = area->x1 < 0 ? 0 : area->x1, y1 = area->y1 < 0 ? 0 : area->y1;
    int x2 = area->x2 >= width ? width - 1 : area->x2, y2 = area->y2 >= height ? height - 1 : area->y2;
    int span = area->x2 - area->x1 + 1, x, y;
    if (x1 <= x2 && y1 <= y2) {
        const lv_color_t *src = colors + (y1 - area->y1) * span + (x1 - area->x1);
        for (y = y1; y <= y2; ++y, src += span) {
            uint32_t *dst = (uint32_t *)pixels + y * width + x1;
            for (x = 0; x <= x2 - x1; ++x) dst[x] = src[x].full | 0xff000000u;
        }
        changed(x1, y1, x2, y2);
    }
    lv_disp_flush_ready(drv);
}

static int screen_setup(void)
{
    static lv_disp_draw_buf_t buffer;
    static lv_disp_drv_t driver;
    int direct = (app.flags & CFW_APP_OWN_UI) != 0;
    pixels = (unsigned char *)calloc((size_t)width * (size_t)height, 4);
    if (!direct) draw_pixels = (lv_color_t *)calloc((size_t)width * 24u, sizeof *draw_pixels);
    if (!pixels || (!direct && !draw_pixels)) return -1;
    lv_init();
    lv_disp_draw_buf_init(&buffer, direct ? (void *)pixels : (void *)draw_pixels, 0,
                          (uint32_t)width * (direct ? (uint32_t)height : 24u));
    lv_disp_drv_init(&driver);
    driver.hor_res = (lv_coord_t)width;
    driver.ver_res = (lv_coord_t)height;
    driver.draw_buf = &buffer;
    driver.flush_cb = direct ? flush_direct : flush;
    driver.direct_mode = direct;
    if (!lv_disp_drv_register(&driver)) return -1;
    if (!(app.flags & CFW_APP_OWN_UI)) {
        ui = cicfw_ui_create(width, height, app_name);
        if (!ui) return -1;
    }
    if (app.open(ui, width, height)) return -1;
    if (ui) lv_scr_load(cicfw_ui_screen(ui));
    return 0;
}

static pid_t guardian = -1;

/* 0 = as asked; otherwise the exit code. */
static int show(int on)
{
    if (!app.open || on == visible) return 0;
    if (on) {
        if (!gfx && !(gfx = graphics())) return 3;
        if (guardian <= 0 && (guardian = guard_start()) <= 0) { cfw_log("cfw: no screen guard"); return 3; }
        {
            int w = 800, h = 480;
            if (gfx->open(&overlay, &w, &h)) { overlay = 0; cfw_log("cfw: overlay unavailable"); return 4; }
            if (opened ? w != width || h != height : w <= 0 || h <= 0 || w > 4096 || h > 2160) return 5;
            width = w;
            height = h;
        }
        if (!opened) {
            if (screen_setup()) { cfw_log("cfw: open failed"); return 5; }
            opened = 1;
        }
        need_full = 1;
        visible = on_screen = 1;
        if (app.visible) app.visible(1);
    } else {
        void *o = overlay;
        visible = on_screen = 0;
        overlay = 0;
        if (app.visible) app.visible(0);
        if (gfx->close(o)) return 4;
    }
    return 0;
}

static int paint(uint32_t elapsed)
{
    int rc = 0;
    lv_tick_inc(elapsed);
    lv_timer_handler();
    if (need_full) rc = gfx->present(overlay, pixels, (unsigned)width * 4u);
    else if (dirty)
        rc = gfx->present_rect(overlay, pixels + ((size_t)dy1 * (size_t)width + (size_t)dx1) * 4u,
                               (unsigned)width * 4u, dx1, dy1, dx2 - dx1 + 1, dy2 - dy1 + 1);
    need_full = dirty = 0;
    return rc ? 4 : 0;
}

/* ---- main loop ---- */

static void key(const CfAppMsg *m)
{
    CicFwKeyEventV1 k;
    int action;
    k.struct_size = sizeof k; k.key = m->a; k.steps = m->b; k.pressed = m->c;
    if (!visible) return;
    /* An app that uses the CFW components cannot trap the user: BACK goes straight to them. */
    if (!(ui && k.key == CICFW_KEY_BACK) && app.key && app.key(&k)) return;
    if (!ui) return;
    action = cicfw_ui_key(ui, &k);
    if (action == CICFW_UI_EXIT && !leaving) leaving = 1;
    if (action && app.action) app.action(action);
}

static int handle(CfAppMsg *m)
{
    switch (m->kind) {
    case CF_APP_KEY: key(m); break;
    case CF_APP_VISIBLE: return show(m->a != 0);
    case CF_APP_SELECT: touched(); if (app.select) app.select((int)m->a); break;
    case CF_APP_HMI:
        if (m->a <= CF_APP_HIDDEN) on_page = m->a == CF_APP_SHOWN;
        else touched();
        if (app.hmi) app.hmi(m->a);
        break;
    case CF_APP_LANGUAGE: if (app.language) app.language(m->a); break;
    case CF_APP_DATA:
        if (app.data) app.data(m->a, (const uint8_t *)m->text, m->b < sizeof m->text ? m->b : (unsigned)sizeof m->text);
        break;
    case CF_APP_FEATURES: features = m->a; break;
    case CF_APP_SOUND_HAS: sound_answer(m->a, m->b); break;
    case CF_APP_LOG:
        pthread_mutex_lock(&log_lock);
        log_to(m->a != 0);
        pthread_mutex_unlock(&log_lock);
        break;
    default: break;
    }
    return 0;
}

/* Waits up to ms for one message. 1 message, 0 none, -1 the supervisor is gone. */
static int receive(CfAppMsg *m, unsigned ms)
{
    static CfAppMsg rx;
    static size_t have;
    fd_set set;
    struct timeval t;
    int n;
    FD_ZERO(&set);
    FD_SET(CF_APP_FD_IN, &set);
    t.tv_sec = 0;
    t.tv_usec = (long)ms * 1000L;
    n = select(CF_APP_FD_IN + 1, &set, 0, 0, &t);
    if (n <= 0) return n < 0 && errno != EINTR ? -1 : 0;
    n = (int)read(CF_APP_FD_IN, (char *)&rx + have, sizeof rx - have);
    if (n < 0) return errno == EINTR || errno == EAGAIN ? 0 : -1;
    if (!n) return -1;
    have += (size_t)n;
    if (have < sizeof rx) return 0;
    have = 0;
    *m = rx;
    return 1;
}

static int load(void)
{
    char path[384];
    void *lib;
    CfwAppQueryFn query;
    const CfwApp *a;
    snprintf(path, sizeof path, "%s/app.so", app_dir);
    lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    query = lib ? (CfwAppQueryFn)dlsym(lib, CFW_APP_QUERY_SYMBOL) : 0;
    if (!query) { cfw_log("cfw: %s: %s", path, dlerror()); return 6; }
    a = query();
    if (!a || a->abi != CFW_APP_ABI || a->struct_size < offsetof(CfwApp, contract) + sizeof a->contract) {
        cfw_log("cfw: app.so needs another CFW version");
        return 6;
    }
    memcpy(&app, a, a->struct_size < sizeof app ? a->struct_size : sizeof app);
    if (app.open && (!app.contract || strcmp(app.contract, CICFW_UI_CONTRACT))) {
        cfw_log("cfw: app.so was built for other CFW graphics; rebuild it");
        return 6;
    }
    return 0;
}

int main(int argc, char **argv)
{
    CfAppMsg m;
    uint32_t last, beat, now, took = 0;
    int code, status;
    self_path = argv[0];
    signal(SIGPIPE, SIG_IGN);
    if (argc == 4 && !strcmp(argv[1], "--guard")) return guard_main(atol(argv[2]), atoi(argv[3]));
    if (argc != 5) return 2;
    features = (uint32_t)strtoul(argv[4], 0, 10);
    app_dir = argv[1]; app_id = argv[2]; app_name = argv[3];
    log_start();
    signal(SIGTERM, on_stop);
    signal(SIGINT, on_stop);
    /* Neither pipe may reach the guard. */
    fcntl(CF_APP_FD_IN, F_SETFD, FD_CLOEXEC);
    fcntl(CF_APP_FD_OUT, F_SETFD, FD_CLOEXEC);
    code = load();
    if (code) return code;
    if (app.start && app.start()) { cfw_log("cfw: start failed"); return 7; }
    signal_up(CF_APP_READY, (app.flags & 0xffu) | (app.open ? CF_APP_HAS_SCREEN : 0u), app.data_mask);
    last = beat = cfw_time_ms();
    while (!stopped && !code) {
        int budget = 32, n;
        uint32_t period;
        now = cfw_time_ms();
        {
            /* Rest as long as the last frame took: the CIC needs its half of the CPU, also to answer the
             * diagnosis. */
            uint32_t frame = took + (took < REST_MS ? took : REST_MS), spent = now - last;
            period = !visible ? HIDDEN_MS : frame > FRAME_MS ? frame : FRAME_MS;
            n = receive(&m, spent < period ? period - spent : 0u);
        }
        while (n > 0 && !code && !leaving) {
            code = handle(&m);
            n = --budget ? receive(&m, 0) : 0;
        }
        if (n < 0) break;
        finish_jobs();
        now = cfw_time_ms();
        if (!code && !leaving && now - last >= (visible ? period : HIDDEN_MS)) {
            uint32_t elapsed = now - last;
            last = now;
            if (app.tick) app.tick(elapsed);
            if (visible && !leaving) code = paint(elapsed);
            took = visible ? cfw_time_ms() - now : 0;
        }
        if (now - beat >= BEAT_MS) {
            beat = now;
            signal_up(CF_APP_BEAT, 0, 0);
            pthread_mutex_lock(&log_lock);
            log_check(); /* the libraries write there too */
            pthread_mutex_unlock(&log_lock);
        }
        if (guardian > 0 && waitpid(guardian, &status, WNOHANG) == guardian) {
            guardian = -1;
            if (visible) { cfw_log("cfw: screen guard ended"); code = 3; }
        }
        if (leaving && !code) {
            int was = visible;
            code = show(0);
            if (was) signal_up(CF_APP_LEAVE, 0, 0);
            if (leaving == 2 || !(app.flags & CFW_APP_BACKGROUND)) break;
            leaving = 0;
        }
    }
    cancelled = 1;
    pthread_mutex_lock(&job_lock);
    pthread_cond_broadcast(&job_ready);
    pthread_mutex_unlock(&job_lock);
    sound_close();
    if (visible) {
        int rc = show(0);
        if (!code) code = rc;
    } else if (overlay && gfx->close(overlay) && !code) code = 4;
    if (app.stop) app.stop();
    /* A failed close leaves the guard to retry once this process is gone. */
    if (guardian > 0 && code != 4) {
        kill(guardian, SIGTERM);
        waitpid(guardian, &status, 0);
    }
    fflush(0);
    _exit(code); /* a job may still be running: no library teardown under it */
}
