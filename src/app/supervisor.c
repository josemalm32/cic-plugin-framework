#include "app/supervisor.h"
#include "app/wire.h"
#include "runtime/language.h"
#include "runtime/modules.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef CF_APP_START_MS
#define CF_APP_START_MS  20000u /* spawn to READY: the HDD is slow while the CIC boots */
#endif
#ifndef CF_APP_HANG_MS
#define CF_APP_HANG_MS   CF_APP_SILENCE_MS
#endif
#ifndef CF_APP_STABLE_MS
#define CF_APP_STABLE_MS 60000u /* this long without a failure forgets the earlier ones */
#endif
#ifndef CF_APP_RETRY_MS
#define CF_APP_RETRY_MS  2000u  /* doubles after every failure */
#endif
#define CF_APP_RETRIES   3u
#define CF_APP_STOP_MS   3000u
#define CF_APP_SETTLE_MS 1000u  /* HmiMain may report hidden while it changes to a page just opened */
#define QUEUE 64u
#define HMI_QUEUE 8u

typedef struct { uint32_t kind, a, b, c; } Item;

typedef struct {
    unsigned n, form, back;      /* form: rows with a control (hmi_form); back: with their own way back */
    char text[CICFW_ROWS_MAX][CICFW_ROW_MAX];
    unsigned char kind[CICFW_ROWS_MAX], checked[CICFW_ROWS_MAX];
} Rows;

typedef struct {
    const CicFwHostV1 *host;  /* valid while !stop */
    pthread_mutex_t lock;
    int slot, autostart;
    char id[CF_ID_MAX], name[CF_NAME_MAX], dir[CF_PATH_MAX];
    int stop, launch, want_full; /* requests of the HMI thread */
    int visible, ready;
    int page, page_shown;        /* a BMW page or screen of the app is open; it is in front */
    unsigned page_ms;
    unsigned flags;
    unsigned language, language_sent;
    int log_sent;
    unsigned features_sent;
    int fixed;                   /* the fixed notice is of this app */
    unsigned sound, sound_request, sound_sent; /* CICFW_SOUND_* it needs; last answer, ~0 = none yet */
    Item queue[QUEUE];
    unsigned head, count;
    CfAppMsg hmi[HMI_QUEUE];     /* applied in the next turn */
    unsigned hmi_count;
    struct { unsigned size; unsigned char bytes[64]; } data[14];
    unsigned data_new;
    Rows rows, list;             /* list: rows before a page or screen opened; n 0 = none open */
    char status[CICFW_ROW_MAX];
    /* worker only */
    int pid, in, out;
    unsigned started, beat, retry_at, failures;
    int retry;
    Rows staged;
    CfAppMsg rx;
    unsigned rx_size;
} State;

static CfAppEnv g_app;
/* A descriptor per slot: data_mask belongs to the app that runs in it. */
static CicFwDataModuleV1 g_desc[CF_MOD_MAX];
static struct { char id[CF_ID_MAX], name[CF_NAME_MAX]; int slot, autostart; } g_next;

void cf_app_set_env(const CfAppEnv *env) { g_app = *env; }

static unsigned now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned)t.tv_sec * 1000u + (unsigned)(t.tv_nsec / 1000000L);
}

/* ---- called with the lock held ---- */

static void push(State *s, unsigned kind, unsigned a, unsigned b, unsigned c)
{
    Item *i;
    if (!s->ready) return;
    /* Keys never take the last places: focus changes must always get in. */
    if (s->count >= QUEUE - (kind == CF_APP_VISIBLE ? 0u : 16u)) {
        if (kind != CF_APP_VISIBLE && !(kind == CF_APP_KEY && a == CICFW_KEY_BACK)) return;
        s->head = s->count = 0;
    }
    i = &s->queue[(s->head + s->count++) % QUEUE];
    i->kind = kind; i->a = a; i->b = b; i->c = c;
}

static void set_visible(State *s, int on)
{
    if (s->visible == on) return;
    s->visible = on;
    if (!on) s->head = s->count = 0; /* keys of an old focus must not run later */
    push(s, CF_APP_VISIBLE, (unsigned)on, 0, 0);
}

/* The focus of a BMW page or screen. It must never raise the full screen over it. */
static void page_visible(State *s, int on)
{
    if (s->page_shown == on || (!on && now_ms() - s->page_ms < CF_APP_SETTLE_MS)) return;
    s->page_shown = on;
    push(s, CF_APP_HMI, on ? CF_APP_SHOWN : CF_APP_HIDDEN, 0, 0);
}

static void say(State *s, const char *format) /* one %s: the name */
{
    snprintf(s->status, sizeof s->status, format, s->name);
}

/* The BMW list is back: with its own rows at once, without waiting for the app. */
static void listed(State *s)
{
    if (s->list.n) s->rows = s->list;
    s->list.n = 0;
    s->page = s->page_shown = 0;
    push(s, CF_APP_HMI, CF_APP_LIST, 0, 0);
}

/* Its values are no longer updated: do not leave them in the line. */
static void clear_fixed(State *s)
{
    CicFwNoticeV1 n;
    if (!s->fixed) return;
    s->fixed = 0;
    n.struct_size = sizeof n;
    n.text = ""; n.ms = CICFW_NOTICE_FIXED; n.style = 0;
    s->host->hmi_notice(s->host->ctx, &n);
}

/* ---- worker ---- */

static void note(State *s, const char *text)
{
    pthread_mutex_lock(&s->lock);
    if (!s->stop) s->host->log(s->host->ctx, text);
    pthread_mutex_unlock(&s->lock);
}

static int pipe_pair(int p[2])
{
    int i;
    if (pipe(p)) return -1;
    for (i = 0; i < 2; ++i) {
        /* Never 0..3: the child map would overwrite one with another. */
        if (p[i] <= CF_APP_FD_OUT) {
            int n = fcntl(p[i], F_DUPFD, CF_APP_FD_OUT + 1);
            close(p[i]);
            p[i] = n;
        }
        if (p[i] >= 0) fcntl(p[i], F_SETFD, FD_CLOEXEC);
    }
    if (p[0] >= 0 && p[1] >= 0) return 0;
    if (p[0] >= 0) close(p[0]);
    if (p[1] >= 0) close(p[1]);
    return -1;
}

static unsigned features_of(State *s)
{
    unsigned v;
    pthread_mutex_lock(&s->lock);
    v = s->stop ? s->features_sent : s->host->capabilities;
    pthread_mutex_unlock(&s->lock);
    return v;
}

/* down[0] stays open here on purpose: with a reader left, a write after the death of the child
 * can never raise SIGPIPE inside HmiMain. */
typedef struct { int down[2], up[2]; } Pipes;

static int start(State *s, Pipes *p)
{
    char *argv[6], features[12];
    argv[0] = (char *)g_app.host_path;
    argv[1] = s->dir;
    argv[2] = s->id;
    argv[3] = s->name;
    s->features_sent = features_of(s);
    snprintf(features, sizeof features, "%u", s->features_sent);
    argv[4] = features;
    argv[5] = 0;
    if (pipe_pair(p->down)) return -1;
    if (pipe_pair(p->up)) {
        close(p->down[0]); close(p->down[1]);
        return -1;
    }
    s->log_sent = g_app.logging();
    s->pid = g_app.spawn(s->id, g_app.host_path, argv, p->down[0], p->up[1]);
    close(p->up[1]);
    if (s->pid <= 0) {
        close(p->down[0]); close(p->down[1]); close(p->up[0]);
        s->pid = -1;
        return -1;
    }
    fcntl(p->down[1], F_SETFL, O_NONBLOCK);
    fcntl(p->up[0], F_SETFL, O_NONBLOCK);
    s->out = p->down[1];
    s->in = p->up[0];
    s->rx_size = 0;
    s->started = s->beat = now_ms();
    return 0;
}

static int reap(State *s, int *status)
{
    int r = (int)waitpid(s->pid, status, WNOHANG);
    if (r == 0 || (r < 0 && errno == EINTR)) return 0;
    if (r < 0) *status = 0; /* somebody else collected it */
    return 1;
}

static void received(State *s, CfAppMsg *m)
{
    int ask = 0;
    unsigned i;
    m->text[sizeof m->text - 1] = 0;
    pthread_mutex_lock(&s->lock);
    if (s->stop) { pthread_mutex_unlock(&s->lock); return; }
    switch (m->kind) {
    case CF_APP_READY:
        s->flags = m->a;
        s->ready = 1;
        s->language_sent = 0;
        s->status[0] = 0;
        g_desc[s->slot].data_mask = m->b & CICFW_DATA_ALL;
        for (i = 0; i < 14u; ++i) /* a restarted app gets the last known values */
            if (s->data[i].size) s->data_new |= 1u << i;
        if (s->visible) push(s, CF_APP_VISIBLE, 1, 0, 0);
        if (s->want_full && (s->flags & CF_APP_HAS_SCREEN) && s->hmi_count < HMI_QUEUE)
            s->hmi[s->hmi_count++].kind = CF_APP_ENTER;
        s->want_full = 0;
        ask = 1; /* also subscribes to the data of the car */
        break;
    case CF_APP_ROW:
        m->text[CICFW_ROW_MAX - 1] = 0;
        if (m->a >= CICFW_ROWS_MAX) break;
        memcpy(s->staged.text[m->a], m->text, CICFW_ROW_MAX);
        s->staged.kind[m->a] = (unsigned char)m->b;
        s->staged.checked[m->a] = m->c != 0;
        break;
    case CF_APP_ROWS:
        s->staged.n = m->a < CICFW_ROWS_MAX ? m->a : CICFW_ROWS_MAX;
        s->staged.form = m->b;
        s->staged.back = m->c;
        s->rows = s->staged;
        ask = 1;
        break;
    case CF_APP_LEAVE:
        if (s->host->request_leave_fullscreen) s->host->request_leave_fullscreen(s->host->ctx);
        break;
    case CF_APP_NOTICE:
        if (s->host->hmi_notice) {
            CicFwNoticeV1 n;
            if (m->a == CICFW_NOTICE_FIXED) s->fixed = m->text[0] != 0;
            n.struct_size = sizeof n;
            n.text = m->text; n.ms = m->a; n.style = m->b;
            s->host->hmi_notice(s->host->ctx, &n);
        }
        break;
    case CF_APP_SOUND:
        s->sound = m->a;
        s->sound_request = m->b;
        s->sound_sent = ~0u;
        break;
    case CF_APP_ENTER: case CF_APP_PAGE: case CF_APP_SCREEN: case CF_APP_OPTIONS: case CF_APP_POPUP:
        if ((m->kind == CF_APP_PAGE || m->kind == CF_APP_SCREEN) && !m->c && !s->list.n)
            s->list = s->rows;
        if (s->hmi_count < HMI_QUEUE) s->hmi[s->hmi_count++] = *m;
        ask = 1;
        break;
    default:
        break; /* CF_APP_BEAT, or a newer app host */
    }
    if (ask) g_app.turn(s->slot);
    pthread_mutex_unlock(&s->lock);
}

static void receive(State *s)
{
    int n, budget = 128;
    while (budget-- && (n = (int)read(s->in, (char *)&s->rx + s->rx_size, sizeof s->rx - s->rx_size)) > 0) {
        s->beat = now_ms(); /* any message shows that the app is alive */
        s->rx_size += (unsigned)n;
        if (s->rx_size == sizeof s->rx) {
            s->rx_size = 0;
            received(s, &s->rx);
        }
    }
}

/* 1 = written. The pipe may be full: the caller tries again later. */
static int put(State *s, const CfAppMsg *m)
{
    return write(s->out, m, sizeof *m) == (int)sizeof *m;
}

static void transmit(State *s)
{
    CfAppMsg m;
    unsigned i;
    memset(&m, 0, sizeof m);
    pthread_mutex_lock(&s->lock);
    if (s->ready && s->language && s->language != s->language_sent) {
        m.kind = CF_APP_LANGUAGE; m.a = s->language;
        if (put(s, &m)) s->language_sent = s->language;
    }
    if (s->ready && g_app.logging() != s->log_sent) {
        m.kind = CF_APP_LOG; m.a = (unsigned)!s->log_sent;
        if (put(s, &m)) s->log_sent = !s->log_sent;
    }
    if (s->ready && !s->stop && s->host->capabilities != s->features_sent) {
        m.kind = CF_APP_FEATURES; m.a = s->host->capabilities;
        if (put(s, &m)) s->features_sent = m.a;
    }
    if (s->ready && !s->stop && s->host->sound && (s->sound || s->sound_sent)) {
        m.kind = CF_APP_SOUND_HAS; m.a = s->host->sound(s->host->ctx, s->sound); m.b = s->sound_request;
        if (m.a != s->sound_sent && put(s, &m)) s->sound_sent = m.a;
        m.b = 0;
    }
    while (s->ready && s->count) {
        const Item *q = &s->queue[s->head];
        m.kind = q->kind; m.a = q->a; m.b = q->b; m.c = q->c;
        if (!put(s, &m)) break;
        s->head = (s->head + 1) % QUEUE;
        --s->count;
    }
    for (i = 0; s->ready && s->data_new && i < 14u; ++i) {
        if (!(s->data_new & (1u << i))) continue;
        m.kind = CF_APP_DATA; m.a = 230u + i; m.b = s->data[i].size; m.c = 0;
        memcpy(m.text, s->data[i].bytes, sizeof s->data[i].bytes);
        if (!put(s, &m)) break;
        s->data_new &= ~(1u << i);
    }
    pthread_mutex_unlock(&s->lock);
}

static void ended(State *s, Pipes *p, int failed, const char *why)
{
    unsigned now = now_ms();
    int wanted;
    close(p->down[0]); close(p->down[1]); close(p->up[0]);
    s->pid = -1;
    note(s, why);
    pthread_mutex_lock(&s->lock);
    wanted = s->autostart || (s->flags & CF_APP_BACKGROUND);
    s->ready = s->want_full = s->page = s->page_shown = 0;
    s->head = s->count = s->hmi_count = s->rows.n = s->list.n = s->data_new = 0;
    s->retry = 0;
    s->sound = s->sound_sent = 0;
    if (!s->stop && s->host->sound) s->host->sound(s->host->ctx, CICFW_SOUND_NONE);
    if (failed) {
        if (now - s->started >= CF_APP_STABLE_MS) s->failures = 0;
        if (wanted && s->failures < CF_APP_RETRIES) {
            s->retry = 1;
            s->retry_at = now + (CF_APP_RETRY_MS << s->failures);
        }
        ++s->failures;
        say(s, s->language == 4 ? "%s ha fallado: pulsa para abrir" : "%s failed: press to open");
    } else
        s->failures = 0;
    if (!s->stop) {
        if (s->visible && s->host->request_leave_fullscreen)
            s->host->request_leave_fullscreen(s->host->ctx);
        clear_fixed(s);
        memset(&s->hmi[0], 0, sizeof s->hmi[0]); /* its BMW page or screen closes too */
        s->hmi[0].kind = CF_APP_PAGE;
        s->hmi[0].c = 1;
        s->hmi_count = 1;
        g_app.turn(s->slot);
    }
    pthread_mutex_unlock(&s->lock);
}

static void *worker(void *arg)
{
    State *s = (State *)arg;
    Pipes p;
    int status, i;
    for (;;) {
        int stop, launch;
        unsigned now;
        pthread_mutex_lock(&s->lock);
        stop = s->stop;
        launch = s->launch;
        s->launch = 0;
        pthread_mutex_unlock(&s->lock);
        if (stop) break;
        now = now_ms();
        if (s->pid <= 0) {
            if (launch) s->failures = 0;
            if (launch || (s->retry && (int)(now - s->retry_at) >= 0)) {
                s->retry = 0;
                if (start(s, &p)) {
                    pthread_mutex_lock(&s->lock);
                    s->want_full = 0;
                    say(s, s->language == 4 ? "No se pudo abrir %s" : "Could not open %s");
                    if (!s->stop) g_app.turn(s->slot);
                    pthread_mutex_unlock(&s->lock);
                    note(s, "app: could not start cicfw-app");
                }
            }
            usleep(s->pid > 0 ? 10000 : 50000);
            continue;
        }
        receive(s);
        transmit(s);
        if (reap(s, &status)) {
            char why[80];
            int failed = !WIFEXITED(status) || WEXITSTATUS(status) != 0;
            receive(s); /* what it wrote before ending */
            if (WIFSIGNALED(status)) snprintf(why, sizeof why, "app: ended by signal %d", WTERMSIG(status));
            else snprintf(why, sizeof why, "app: ended with code %d", WEXITSTATUS(status));
            ended(s, &p, failed, why);
            continue;
        }
        now = now_ms();
        if (s->ready ? now - s->beat > CF_APP_HANG_MS : now - s->started > CF_APP_START_MS) {
            const char *why = s->ready ? "app: no answer, closed" : "app: did not start in time, closed";
            kill(s->pid, SIGKILL);
            while (waitpid(s->pid, &status, 0) < 0 && errno == EINTR) {}
            ended(s, &p, 1, why);
            continue;
        }
        usleep(10000);
    }
    if (s->pid > 0) {
        kill(s->pid, SIGTERM);
        for (i = 0; i < (int)(CF_APP_STOP_MS / 20u) && !reap(s, &status); ++i) {
            receive(s); /* it may be blocked writing */
            usleep(20000);
        }
        if (i == (int)(CF_APP_STOP_MS / 20u)) {
            kill(s->pid, SIGKILL);
            while (waitpid(s->pid, &status, 0) < 0 && errno == EINTR) {}
        }
        close(p.down[0]); close(p.down[1]); close(p.up[0]);
    }
    pthread_mutex_destroy(&s->lock);
    free(s);
    return 0;
}

/* ---- module callbacks: HMI thread ---- */

static int m_init(const CicFwHostV1 *host, void **self)
{
    State *s = (State *)calloc(1, sizeof *s);
    pthread_t thread;
    if (!s) return -1;
    s->host = host;
    s->slot = g_next.slot;
    s->autostart = g_next.autostart;
    s->pid = -1;
    s->launch = 1;
    strcpy(s->id, g_next.id);
    strcpy(s->name, g_next.name);
    snprintf(s->dir, sizeof s->dir, "%s", host->dir);
    if (pthread_mutex_init(&s->lock, 0)) { free(s); return -1; }
    if (pthread_create(&thread, 0, worker, s)) {
        pthread_mutex_destroy(&s->lock);
        free(s);
        return -1;
    }
    pthread_detach(thread);
    *self = s;
    return 0;
}

/* The worker owns the storage and ends the process; the HMI does not wait. */
static void m_shutdown(void *self)
{
    State *s = (State *)self;
    pthread_mutex_lock(&s->lock);
    s->stop = 1;
    clear_fixed(s);
    s->host = 0;
    pthread_mutex_unlock(&s->lock);
}

/* With the marks of BMW, or a text one where it has none. */
static int form_rows(State *s, char rows[][CICFW_ROW_MAX], int n)
{
    CicFwHmiRowV1 f[CICFW_ROWS_MAX] = {{0, 0, 0}};
    int i;
    for (i = 0; i < n; ++i) {
        f[i].kind = s->rows.kind[i];
        f[i].checked = s->rows.checked[i];
        f[i].text = s->rows.text[i];
    }
    i = s->host->hmi_form && !s->host->hmi_form(s->host->ctx, f, (uint32_t)n);
    if (i) memcpy(rows, s->rows.text, (size_t)n * CICFW_ROW_MAX);
    for (i = i ? n : 0; i < n; ++i)
        snprintf(rows[i], CICFW_ROW_MAX, "%s%s", f[i].kind == CICFW_ROW_BUTTON ? "" :
                 f[i].checked ? "[x] " : "[  ] ", f[i].text);
    return n;
}

static int m_rows(void *self, char rows[][CICFW_ROW_MAX], int max)
{
    State *s = (State *)self;
    int n = 1;
    if (max < 1) return 0;
    pthread_mutex_lock(&s->lock);
    if (s->status[0]) memcpy(rows[0], s->status, CICFW_ROW_MAX);
    else if (s->ready && s->rows.n) {
        n = (int)s->rows.n < max ? (int)s->rows.n : max;
        if (s->rows.form) n = form_rows(s, rows, n);
        else memcpy(rows, s->rows.text, (size_t)n * CICFW_ROW_MAX);
    } else snprintf(rows[0], CICFW_ROW_MAX, s->language == 4 ? "Abrir %s" : "Open %s", s->name);
    pthread_mutex_unlock(&s->lock);
    return n;
}

static int m_select(void *self, int row)
{
    State *s = (State *)self;
    int enter = 0;
    pthread_mutex_lock(&s->lock);
    if (!s->ready) {
        /* Full screen only once the app answers: no empty screen if it does not. */
        s->launch = s->want_full = 1;
        s->status[0] = 0;
    } else if (s->rows.n) push(s, CF_APP_SELECT, (unsigned)row, 0, 0);
    else enter = (s->flags & CF_APP_HAS_SCREEN) != 0;
    pthread_mutex_unlock(&s->lock);
    if (enter) s->host->enter_fullscreen(s->host->ctx);
    return CICFW_SEL_STAY;
}

/* Runs under the runtime lock, like every callback; the worker never takes that lock. */
static void apply(State *s, CfAppMsg *m, int shown)
{
    int rc = -1;
    const CicFwHostV1 *h = s->host;
    const char *t[8];
    memset(t, 0, sizeof t);
    if (!shown) {
        if ((m->kind == CF_APP_PAGE || m->kind == CF_APP_SCREEN) && !m->c) listed(s);
        return;
    }
    if (m->kind == CF_APP_ENTER) {
        if ((s->flags & CF_APP_HAS_SCREEN) && !s->page) h->enter_fullscreen(h->ctx);
        return;
    }
    cf_app_unpack(m, t, 8);
    if (m->kind == CF_APP_PAGE && h->hmi_page) {
        CicFwHmiPageV1 p;
        p.title = t[0]; p.label = t[1]; p.button = t[2]; p.radio = t[3];
        p.tooltip[0] = t[4]; p.tooltip[1] = t[5]; p.tooltip[2] = t[6];
        p.checked = m->a;
        rc = h->hmi_page(h->ctx, m->c ? 0 : &p);
    } else if (m->kind == CF_APP_SCREEN && h->hmi_screen) {
        CicFwHmiScreenV1 p;
        p.struct_size = sizeof p; p.title = t[0]; p.label = t[1];
        rc = h->hmi_screen(h->ctx, m->c ? 0 : &p);
    } else if (m->kind == CF_APP_OPTIONS && h->hmi_options) {
        CicFwHmiOptionsV1 p;
        p.struct_size = sizeof p;
        p.entry[0] = t[0]; p.entry[1] = t[1]; p.entry[2] = t[2];
        p.check = t[3]; p.checked = m->a;
        h->hmi_options(h->ctx, &p);
    } else if (m->kind == CF_APP_POPUP && h->hmi_popup) {
        CicFwHmiPopupV1 p;
        p.struct_size = sizeof p;
        p.title = t[0]; p.text = t[1]; p.yes = t[2]; p.no = t[3];
        h->hmi_popup(h->ctx, m->c ? 0 : &p);
    }
    if ((m->kind == CF_APP_PAGE || m->kind == CF_APP_SCREEN) && !m->c) {
        if (rc) listed(s);
        else if (!s->page) {
            s->page = 1;
            s->page_ms = now_ms();
            page_visible(s, 1);
        }
    }
}

static int32_t m_event(void *self, uint32_t kind, uint32_t id, const void *parcel)
{
    State *s = (State *)self;
    int32_t used = 1;
    unsigned i;
    pthread_mutex_lock(&s->lock);
    switch (kind) {
    case CF_MOD_EV_TURN:
        for (i = 0; i < s->hmi_count; ++i) apply(s, &s->hmi[i], id != 0);
        s->hmi_count = 0;
        break;
    case CICFW_MOD_EV_FOCUS:
        listed(s);
        break;
    case CICFW_MOD_EV_VISIBILITY:
        if (s->page) page_visible(s, id != 0);
        else set_visible(s, id != 0);
        break;
    case CICFW_MOD_EV_BACK_POLICY:
        used = s->ready && !s->status[0] && s->rows.n && s->rows.back ? CICFW_BACK_PROVIDED : 0;
        break;
    case CICFW_MOD_EV_KEY: {
        const CicFwKeyEventV1 *k = (const CicFwKeyEventV1 *)parcel;
        if (k && k->struct_size >= sizeof *k && s->visible)
            push(s, CF_APP_KEY, k->key, k->steps > 32u ? 32u : k->steps, k->pressed);
        break;
    }
    case CICFW_MOD_EV_ACTION:
        used = id >= CICFW_HMI_BUTTON && id <= CICFW_HMI_POPUP_NO;
        if (used) push(s, CF_APP_HMI, id, 0, 0);
        break;
    case CICFW_MOD_EV_DATA_UPDATE: {
        unsigned char b[64];
        int n = s->host->parcel_bytes(s->host->ctx, parcel, b, sizeof b);
        used = 0;
        if (n <= 0 || id < 230u || id > 243u) break;
        if (n > (int)sizeof b) n = (int)sizeof b;
        if (id == 238u) {
            unsigned v = cic_language(b, n);
            if (v) s->language = v;
        }
        if (g_desc[s->slot].data_mask & (1u << (id - 230u))) {
            memcpy(s->data[id - 230u].bytes, b, sizeof b);
            s->data[id - 230u].size = (unsigned)n;
            s->data_new |= 1u << (id - 230u);
            used = 1;
        }
        break;
    }
    default:
        used = 0;
    }
    pthread_mutex_unlock(&s->lock);
    return used;
}

const CicFwModuleV1 *cf_app_module(int slot, const char *id, const char *name, int autostart)
{
    CicFwDataModuleV1 *d = &g_desc[slot];
    g_next.slot = slot;
    g_next.autostart = autostart;
    snprintf(g_next.id, sizeof g_next.id, "%s", id);
    snprintf(g_next.name, sizeof g_next.name, "%s", name);
    d->base.abi_major = CICFW_MODULE_ABI_MAJOR;
    d->base.struct_size = sizeof *d;
    d->base.init = m_init;
    d->base.shutdown = m_shutdown;
    d->base.rows = m_rows;
    d->base.select = m_select;
    d->base.event = m_event;
    d->data_mask = 0;
    return &d->base;
}
