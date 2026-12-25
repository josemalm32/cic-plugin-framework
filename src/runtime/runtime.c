/*
 * Runtime CFW v1 (docs/develop/plugins.md): catálogo de plugins en HDD, menú en la lista
 * nativa, lanzamiento de plugins exec e instalación/desinstalación desde USB
 * delegada a pkg.sh (proceso aparte: el hilo HMI nunca copia ni borra).
 * Se instala en /mnt/hbdebug/cicfw/runtime.so.
 */
#include "cicfw/runtime.h"
#include "cicfw/gfx.h"
#include "bootstrap/reserved.h"
#include "runtime/cic_hmi.h"
#include "runtime/modules.h"
#include "runtime/requests.h"
#include "runtime/log.h"
#include "runtime/language.h"
#include "runtime/autoguard.h"
#include "runtime/camguard.h"
#include "runtime/focus.h"
#include "runtime/hmi_thread.h"
#include "runtime/notice.h"
#include "runtime/sound.h"
#include "app/supervisor.h"

#include <dlfcn.h>
#include <sys/sysmgr.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int spawnl(int mode, const char *path, const char *arg0, ...);
#define CF_P_NOWAITO 3 /* QNX process.h: sin espera y sin zombie */

#define CF_ROOT   "/mnt/hbdebug/cicfw"
#define CF_APPS   CF_ROOT "/apps"
#define CF_APP_HOST CF_ROOT "/cicfw-app"
#define CF_PKG    CF_ROOT "/pkg.sh"
#define CF_STATUS CF_ROOT "/pkg.status"
#define CF_LOCK   CF_ROOT "/pkg.lock"
#define CF_AUTO_FAIL CF_ROOT "/autostart.fail" /* arranques con autostart sin llegar a estable */
#define CF_AUTO_MAX       2u      /* tantos seguidos -> autostart desactivado */
#define CF_AUTO_STABLE_MS 120000u /* 2 min sin reinicio = arranque estable */
#define CF_FRAMEWORK_ABI 8u /* 4: shared plugin logging and child capture; 5: type=app; 6: shared diagnosis for native apps;
                              * 7: type=app identifies every ECU and follows its BMW page; 8: sound connections */
#define CF_VERSION_TEXT "CFW 0.13.0"

static const char *const kUsbRoots[] = { "/fs/usb0/plugins", "/fs/usb1/plugins" };
/* Archivo vacío en la raíz del USB: no arrancar módulos native al encender. */
static const char *const kNoAuto[] = { "/fs/usb0/cicfw-noautostart", "/fs/usb1/cicfw-noautostart" };
#define CF_AUTO_BLOCKED_TEXT "Autoarranque desactivado tras fallos: actualiza o reinstala la app"
static int g_auto_blocked;

static CfEntry g_inst[CF_MAX_ENTRIES];
static CfEntry g_usb[CF_MAX_ENTRIES];
static char g_usb_root[CF_PATH_MAX];
static CfMenu g_menu;
static unsigned language;
#ifdef CF_ROUTES
#include "bootstrap/routes.h"
void cf_hmi_bind(void *);
static CfRoute *active_route;
static unsigned route_count;
/* Pre-0.8.6 bootstrap still in flash (e.g. installer stopped after the HDD step):
 * its context is not a CfRoute. Use a plain list without reading it. */
static CfRoute legacy_route = {CF_ROUTE_MAGIC, 0, "", 0};
static CfRoute *route_of(void *context)
{
    CfRoute *r = (CfRoute *)context;
    return r && r->magic == CF_ROUTE_MAGIC ? r : &legacy_route;
}

/* Installer slots (R00..R15) name a line "R01=plugin-id" in routes.ini. Read once it is there (the HDD
 * may not be mounted yet when HmiMain creates the BMW instance) and again after every change. */
static int g_routes_stale;
static int pkg_alive(void);
static const char *route_target(const char *slot)
{
    static char id[CF_ID_MAX];
    static char buf[512];
    size_t n = strlen(slot);
    int fd, len;
    char *line;
    if (slot[0] != 'R' || n < 2 || n > 4) return slot;
    if (!buf[0] || g_routes_stale) {
        fd = open(CF_ROOT "/routes.ini", O_RDONLY);
        if (fd < 0) return slot;
        len = (int)read(fd, buf, sizeof buf - 1);
        close(fd);
        if (len < 0) return slot;
        buf[len] = 0;
        if (!pkg_alive()) g_routes_stale = 0;
    }
    for (line = buf; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : 0) {
        size_t k = 0;
        if (strncmp(line, slot, n) || line[n] != '=') continue;
        line += n + 1;
        while (line[k] && line[k] != '\n' && line[k] != '\r' && k < sizeof id - 1) {
            id[k] = line[k];
            ++k;
        }
        id[k] = 0;
        return k ? id : slot;
    }
    return slot;
}
#endif

static char g_rows[CF_ROWS_MAX][CF_ROW_MAX];
static char g_msg[96];

#define CF_MAX_RUNNING 8
static struct { char id[CF_ID_MAX]; int pid; } g_run[CF_MAX_RUNNING];

/* Acciones (hilo HMI) y sondeo (post: puede ser otro hilo) comparten el estado. */
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_owner;     /* hilo que tiene g_mx (válido si g_locked) */
static int g_locked;
static unsigned g_poll_left;

/* Módulo native en pantalla (página o terminalUI) y dueño de la pantalla completa. */
static int g_cur = -1;
static int g_full = -1;
static int g_native_page;      /* BMW state shown by the module: 0, 30 page or 50 screen */
static int g_page_callback;
static uint32_t g_caps;        /* bootstrap capabilities of the active route */
static int g_popup;            /* 1 popup shown, 2 closing after an answer */
/* Showing a BMW state or the popup of the plugin focuses the Apps state once, before or after
 * its visible event (IDEmu: state 50 visible, then Apps focus). That open is not the user's return. */
static int g_native_skip;
#define CF_NATIVE_SKIP_MS 5000u
static unsigned g_popup_back;  /* event that returns to the state under the popup */
static unsigned g_pending_event; /* triggerEvent diferido hasta soltar g_mx */
/* Entrar en terminalUI hace que HmiMain llame a rt_open (foco de Apps) antes de
 * mostrar la terminalUI. Ese open no es una vuelta del usuario: se ignora una vez
 * (coche 2026-12-08: "enter pending" -> "focus return" -> pantalla negra). */
static int g_entering;
static unsigned long g_enter_ms;

static void rt_lock(void)
{
    pthread_mutex_lock(&g_mx);
    g_owner = pthread_self();
    g_locked = 1;
}

static void rt_unlock(void)
{
    unsigned ev = g_pending_event;
    g_pending_event = 0;
    g_locked = 0;
    pthread_mutex_unlock(&g_mx);
    /* triggerEvent puede reentrar (foco de Apps -> rt_open) en este mismo hilo. */
    if (ev)
        cf_hmi_trigger(ev);
}

static int held_by_me(void)
{
    return g_locked && pthread_equal(g_owner, pthread_self());
}
#define CF_POLL_MS    1000u
#define CF_POLL_LIMIT 600u /* 10 min */
#define CF_CAM_TICK_MS 250u

static void rlog(const char *a, const char *b)
{
    cf_log(NULL, a, b);
}

/* Camera / PDC guard: while a module owns the screen, the active application is polled; a
 * parking or camera view hides the overlay and gives it back afterwards (camguard.h). */
static CfCam g_cam;
static CfFocus g_focus;   /* what the screen owner was told; lets a key bring the overlay back */
static int g_cam_state;   /* 0 not tried, 1 armed, -1 off (no row for this HmiMain build) */
static int g_cam_polling;
static int g_cam_rehide;  /* hidden during the module's first second, which it may ignore: tell it again */
#define CF_MOD_START_MS 1250L

static long mono_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec * 1000L + (long)(t.tv_nsec / 1000000L);
}

static unsigned long cam_read(unsigned long address)
{
    return *(const volatile unsigned long *)address;
}

static void cam_arm(void)
{
    void *self;
    const CfCamBuild *b = 0;
    if (g_cam_state)
        return;
    g_cam_state = -1;
    self = dlopen(0, RTLD_NOW);
    if (self) {
        void *sym = dlsym(self, "_ZTV22CHmiApplicationManager");
        if (sym)
            b = cf_cam_match((unsigned long)sym, cam_read);
    }
    if (!b) {
        rlog("camera guard", "off: no row for this HmiMain build");
        return;
    }
    cf_cam_init(&g_cam, b);
    g_cam_state = 1;
    rlog("camera guard", b->profile);
}

static void cam_poll(void)
{
    long now = mono_ms();
    int app, act;
    static int last_app = -2;
    rt_lock();
    if (g_full < 0 || g_cam_state != 1) {
        g_cam_polling = 0;
        if (g_cam_state == 1)
            cf_cam_init(&g_cam, g_cam.build);
        rt_unlock();
        return;
    }
    app = cf_cam_app(&g_cam, cam_read);
    if (app != last_app) {
        char b[] = "app=??";
        last_app = app;
        b[4] = app >= 0 && app < 100 ? (char)('0' + app / 10) : '+';
        b[5] = app >= 0 && app < 100 ? (char)('0' + app % 10) : '+';
        rlog("camera guard", b);
    }
    act = cf_cam_step(&g_cam, app, now);
    if (act == CF_CAM_HIDE) {
        rlog("camera guard", "view on screen: overlay hidden");
        if (g_cam.vis != 0)
            cf_mod_event(g_full, CICFW_MOD_EV_VISIBILITY, 0, 0);
        cf_cam_hidden(&g_cam);
        g_cam_rehide = now - (long)g_enter_ms < CF_MOD_START_MS;
        cf_focus_set(&g_focus, 0);
    } else if (act == CF_CAM_SHOW) {
        g_entering = g_cam_rehide = 0;
        if (g_cam.reopen && !g_native_page) {
            /* The page lost the focus to the view: open it again, or its keys never come back. */
            rlog("camera guard", "view gone: overlay back, page opened again");
            g_enter_ms = (unsigned long)now;
            g_entering = 1;
            g_menu.page = CF_PAGE_MODULE;
            g_pending_event = CF_EVENT_TO_TERMINAL;
        } else
            rlog("camera guard", "view gone: overlay back");
        cf_mod_event(g_full, CICFW_MOD_EV_VISIBILITY, 1, 0);
        cf_cam_visibility(&g_cam, 1, now);
        cf_focus_set(&g_focus, 1);
    } else if (g_cam_rehide && now - (long)g_enter_ms >= CF_MOD_START_MS) {
        g_cam_rehide = 0;
        if (g_cam.vis == 0) {
            rlog("camera guard", "overlay hidden again after its start");
            cf_mod_event(g_full, CICFW_MOD_EV_VISIBILITY, 0, 0);
        }
    }
    rt_unlock();
    if (cf_hmi_post(cam_poll, CF_CAM_TICK_MS) != 0) {
        rt_lock();
        g_cam_polling = 0;
        rt_unlock();
    }
}

static void cam_start(void)
{
    cam_arm();
    if (g_cam_state == 1 && !g_cam_polling && cf_hmi_post(cam_poll, CF_CAM_TICK_MS) == 0)
        g_cam_polling = 1;
}

static void msg(const char *a, const char *b)
{
    g_msg[0] = 0;
    strncat(g_msg, a, sizeof g_msg - 1);
    if (b)
        strncat(g_msg, b, sizeof g_msg - 1 - strlen(g_msg));
}

static int exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static char pending_id[CF_ID_MAX], pending_ver[CF_VERSION_MAX];

static void read_status(void)
{
    char b[128], expected[96];
    int f, n, i;
    if (g_menu.busy) return;
    f = open(CF_STATUS, O_RDONLY);
    n = f < 0 ? -1 : read(f, b, sizeof b - 1);
    if (f >= 0) close(f);
    b[n > 0 ? n : 0] = 0;
    b[strcspn(b, "\r\n")] = 0;
    if (!strncmp(b, "error ", 6)) {
        msg("Error: ", b + 6);
        if (pending_id[0]) rlog("pkg", b);
    } else if (pending_id[0]) {
        strcpy(expected, pending_ver[0] ? "ok install " : "ok remove ");
        strcat(expected, pending_id);
        if (pending_ver[0]) {
            strcat(expected, " ");
            strcat(expected, pending_ver);
        }
        for (i = 0; i < g_menu.ninstalled; ++i)
            if (!strcmp(g_inst[i].p.id, pending_id)) break;
        if (strcmp(b, expected) ||
            (pending_ver[0] ? (i == g_menu.ninstalled || strcmp(g_inst[i].p.version, pending_ver))
                            : i < g_menu.ninstalled)) {
            msg(language == 4 ? "Error: no se pudo confirmar " : "Could not confirm ", pending_id);
            rlog("pkg unconfirmed", pending_id);
        } else {
            msg(pending_ver[0] ? (language == 4 ? "Instalación completada: " : "Installed: ")
                               : (language == 4 ? "Desinstalación completada: " : "Removed: "), pending_id);
            rlog("pkg confirmed", b);
        }
    }
    pending_id[0] = 0;
}

/* HmiMain never unloads a library: an app whose old code is mapped waits for a restart. */
static int native_changed(void)
{
    char path[CF_PATH_MAX + CF_CMD_MAX + 2];
    int i;
    for (i = 0; i < g_menu.ninstalled; ++i) {
        const CfEntry *e = &g_inst[i];
        if (e->p.type != CF_TYPE_NATIVE) /* type=app is replaced live */
            continue;
        snprintf(path, sizeof path, "%s/%s", e->dir, e->p.entry);
        if (cf_mod_stale(e->p.id, path))
            return 1;
    }
    return 0;
}

/* ---- Autoarranque de módulos native (plugin.ini autostart=1) ---- */

static void autostart_stable(void) /* thread of autoguard.c */
{
    rt_lock();
    rlog("autostart", "stable");
    rt_unlock();
}

/* Hilo HMI, tras negociar capacidades. el catálogo se lee en attach. */
/* Run outside rt_lock: activation may deliver an immediate callback. */
static void sync_data(void)
{
    unsigned mask;
    rt_lock();
    mask = cf_mod_data_mask();
    rt_unlock();
    if (cf_hmi_subscribe(mask) && mask) rlog("data subscriptions unavailable", 0);
}

static int open_module(const CfEntry *e)
{
    if (e->p.type == CF_TYPE_APP)
        return cf_mod_open_app(e->p.id, e->dir, e->p.name, e->p.autostart, cf_app_module);
    return cf_mod_open(e->p.id, e->dir, e->p.entry);
}

/* Isolated apps run in their own process, with their own limit of restarts: neither do they
 * count as a failed boot nor are they blocked by one. */
static void autostart(void)
{
    unsigned i, native = 0, want = 0;
    for (i = 0; i < (unsigned)g_menu.ninstalled; ++i)
        if (g_inst[i].p.type != CF_TYPE_EXEC && g_inst[i].p.autostart) {
            ++want;
            if (g_inst[i].p.type != CF_TYPE_APP) ++native;
        }
    if (!native) unlink(CF_AUTO_FAIL);
    if (!want)
        return;
    for (i = 0; i < sizeof kNoAuto / sizeof kNoAuto[0]; ++i)
        if (exists(kNoAuto[i])) {
            rlog("autostart", "skipped: cicfw-noautostart on USB");
            return;
        }
    if (native) {
        if (cf_autoguard_blocked(CF_AUTO_FAIL, CF_AUTO_MAX)) {
            g_auto_blocked = 1;
            rlog("autostart", "native modules blocked after failed boots");
        } else
            cf_autoguard_begin(CF_AUTO_FAIL, CF_AUTO_STABLE_MS, autostart_stable);
    }
    for (i = 0; i < (unsigned)g_menu.ninstalled; ++i) {
        const CfEntry *e = &g_inst[i];
        if (e->p.type != CF_TYPE_EXEC && e->p.autostart &&
            !(g_auto_blocked && e->p.type != CF_TYPE_APP) &&
            e->p.min_framework <= CF_FRAMEWORK_ABI) {
            int s = open_module(e);
            if (s >= 0) cf_mod_language(s, language);
            rlog(s >= 0 ? "autostart ok" : "autostart error", e->p.id);
        }
    }
    if (cf_mod_data_mask()) cf_hmi_post(sync_data, 0);
}

/* Como el instalador de AA (dspload sysreboot): sync + reinicio limpio del CIC. */
static void restart_cic(void)
{
    rlog("restart", "sysmgr_reboot");
    sync();
    sync();
    sysmgr_reboot();
}

/* pkg.sh lanzado por este HmiMain (0 = ninguno). Solo él puede tener pkg.lock
 * legítimo: pkg.sh no se lanza desde ningún otro sitio. */
static int g_pkg_pid;

static int pkg_alive(void)
{
    if (g_pkg_pid > 0 && (kill(g_pkg_pid, 0) == 0 || errno == EPERM))
        return 1;
    g_pkg_pid = 0;
    return 0;
}

static void scan(void)
{
    unsigned i;
    /* The worker can be alive both before lock creation and after unlink. */
    if (pkg_alive()) {
        g_menu.busy = 1;
        g_menu.restart = 0;
        return;
    }
    g_menu.ninstalled = cf_scan_installed(CF_APPS, g_inst, CF_MAX_ENTRIES);
    g_menu.nusb = -1;
    g_usb_root[0] = 0;
    for (i = 0; i < sizeof kUsbRoots / sizeof kUsbRoots[0]; ++i) {
        int n = cf_scan_usb(kUsbRoots[i], g_usb, CF_MAX_ENTRIES);
        if (n >= 0) {
            g_menu.nusb = n;
            strcpy(g_usb_root, kUsbRoots[i]);
            break;
        }
    }
    g_menu.busy = exists(CF_LOCK);
    /* Lock sin pkg.sh vivo = operación cortada (reinicio/apagado a mitad, car
     * 2026-12-13: lock de 3 días y menú "en curso" para siempre). Se limpia y se
     * avisa; la operación se puede repetir. */
    if (g_menu.busy) {
        pending_id[0] = 0;
        if (unlink(CF_LOCK) == 0 || !exists(CF_LOCK)) {
            rlog("pkg", "stale lock removed");
            msg("Operaci\xc3\xb3n anterior interrumpida: vuelve a intentarlo", 0);
            g_menu.busy = 0;
        } else {
            rlog("pkg", "stale lock remove failed");
        }
    }
    g_menu.restart = native_changed() || exists("/tmp/cfw_menu_restart");
    cf_menu_fix(&g_menu);
    if (pending_id[0]) read_status();
}

static void english_status(char *label,unsigned cap)
{
    static const char *const pairs[][2]={
        {"Sin USB de aplicaciones","No app USB detected"},
        {"USB de aplicaciones detectado","App USB detected"},
        {"reinicio pendiente: ","Restart required: "},
        {"requiere actualizar la app: ","App update required: "},
        {"no se pudo cargar: ","Could not load: "},
        {"ya en marcha: ","Already running: "},
        {"no se pudo lanzar: ","Could not launch: "},
        {"Lanzamiento solicitado: ","Launch requested: "},
        {"requiere actualizar CFW: ","CFW update required: "},
        {"no se pudo lanzar pkg.sh","Could not start pkg.sh"},
        {"Operación anterior interrumpida: vuelve a intentarlo","Previous operation interrupted. Try again."},
        {"Instalación de CFW incompleta: vuelve a insertar el USB","Incomplete CFW installation. Reinsert USB."},
        {CF_AUTO_BLOCKED_TEXT,"Autostart disabled after failures. Update or reinstall the app."}
    };
    unsigned i;
    for(i=0;i<sizeof pairs/sizeof pairs[0];++i){
        unsigned n=strlen(pairs[i][0]), len=strlen(pairs[i][1]);
        if(!strncmp(label,pairs[i][0],n)){
            unsigned tail=strlen(label+n);
            if(tail>=cap-len)tail=cap-len-1;
            memmove(label+len,label+n,tail);
            memcpy(label,pairs[i][1],len);
            label[len+tail]=0;
            break;
        }
    }
}

static unsigned char g_marks[CF_ROWS_MAX]; /* of the page being drawn: valid during render() */
static unsigned g_marked;

/* Only while render() asks the module on screen for its rows. */
static int mod_form(int slot, const CicFwHmiRowV1 *rows, uint32_t count)
{
    unsigned i;
    if (!held_by_me() || slot != g_cur || !rows || !count || count > CICFW_ROWS_MAX || !cf_hmi_has_marks())
        return -1;
    for (i = 0; i < count; ++i)
        g_marks[i] = rows[i].kind == CICFW_ROW_CHECK ? (rows[i].checked ? CF_MARK_TICKED : CF_MARK_BOX) :
                     rows[i].kind == CICFW_ROW_RADIO && rows[i].checked ? CF_MARK_CHOSEN : CF_MARK_NONE;
    g_marked = count;
    return 0;
}

/* The list for this page: the one with a column for the marks, or the ordinary one. The entry of CFW
 * itself has only the ordinary one. */
static unsigned page_list(void)
{
    static const unsigned list[] = {CF_COMP_PAGE_LIST, CF_COMP_NATIVE_LIST, CF_COMP_SCREEN_LIST};
    static void *app;
    static int shown;
    unsigned i;
    int marks = g_marked != 0;
#ifdef CF_ROUTES
    if (active_route->target[0] != 'R') return CF_MODEL_APPLIST; /* not an entry of an app */
    if (shown != 1 + marks || app != active_route->app) {
        app = active_route->app;
        shown = 1 + marks;
        for (i = 0; i < 3u; ++i) {
            (void)cf_hmi_set_visible(list[i], !marks);
            (void)cf_hmi_set_visible(CF_COMP_MARKLIST + list[i], marks);
        }
    }
    return marks ? CF_MODEL_MARKLIST : CF_MODEL_APPLIST;
#else
    (void)list; (void)app; (void)shown; (void)i; (void)marks;
    return CF_MODEL_APPLIST;
#endif
}

/* The status label. Empty, it is a row the controller can stop on: hidden. */
static void show_label(const char *text)
{
    static void *app;
    static int shown;
    void *now = 0;
#ifdef CF_ROUTES
    now = active_route->app;
#endif
    cf_hmi_set_text(CF_MODEL_STATUS, text);
    if (shown == 1 + !text[0] && app == now) return;
    app = now;
    shown = 1 + !text[0];
    (void)cf_hmi_set_visible(CF_COMP_PAGE_LABEL, text[0] != 0);
}

static void render(void)
{
    char label[128];
    int n, direct = 0;
#ifdef CF_ROUTES
    direct = g_menu.page == CF_PAGE_MODULE && g_menu.target && *g_menu.target &&
             *g_menu.target != '@' && cf_mod_find(g_menu.target) == g_cur;
#endif
    g_menu.english = language != 4;
    g_marked = 0;
    memset(g_marks, CF_MARK_NONE, sizeof g_marks);
    n = g_menu.page == CF_PAGE_MODULE ? cf_mod_rows_for_route(g_cur, g_rows, CF_ROWS_MAX, direct)
                                          : cf_menu_rows(&g_menu, g_rows, CF_ROWS_MAX);
    if (g_menu.english && g_menu.page == CF_PAGE_MODULE && n && !strcmp(g_rows[n-1],CF_BACK_TEXT))
        strcpy(g_rows[n-1],"« Back");
    /* Etiqueta vacía salvo mensaje de la última acción. */
    label[0] = 0;
    strncat(label, g_msg, sizeof label - 1);
#ifdef CF_ROUTES
    if (!label[0] && g_menu.target && !strcmp(g_menu.target, "@settings"))
        strcpy(label, g_menu.nusb < 0 ? "Sin USB de aplicaciones" : "USB de aplicaciones detectado");
#endif
    if(g_menu.english)english_status(label,sizeof label);
    show_label(label);
    cf_hmi_set_rows(page_list(), g_rows, g_marked ? g_marks : 0, n);
}

static int running_slot(const char *id)
{
    int i;
    for (i = 0; i < CF_MAX_RUNNING; ++i)
        if (g_run[i].pid > 0 && strcmp(g_run[i].id, id) == 0) {
            if (kill(g_run[i].pid, 0) == 0)
                return i;
            g_run[i].pid = 0; /* terminó */
        }
    return -1;
}

static void open_native(const CfEntry *e)
{
    int s = open_module(e);
    if (s == CF_MOD_ERR_RESTART) {
        msg("reinicio pendiente: ", e->p.name);
    } else if (s == CF_MOD_ERR_ABI) {
        msg("requiere actualizar la app: ", e->p.name); /* module.h de otra ABI mayor */
    } else if (s < 0) {
        msg("no se pudo cargar: ", e->p.name);
        rlog("native error", e->p.id);
    } else {
        g_cur = s;
        g_menu.page = CF_PAGE_MODULE;
        cf_mod_language(s, language);
        g_msg[0] = 0;
        if (cf_mod_data_mask()) cf_hmi_post(sync_data, 0);
        rlog("native", e->p.id);
    }
}

/* sh -c "cd '<dir>' && exec ./<entry>": dir e id solo contienen [A-Za-z0-9._/-]. */
static void open_app(const CfEntry *e)
{
    char cmd[CF_PATH_MAX + CF_CMD_MAX + 32];
    char log_dir[CF_PATH_MAX], log_file[CF_PATH_MAX];
    const char *launch =
        "if mkdir -p \"$2\" && ( : >> \"$3\" ); then "
        "exec /bin/sh -c \"$1\" </dev/null >> \"$3\" 2>&1; fi; "
        "exec /bin/sh -c \"$1\" </dev/null >/dev/null 2>&1";
    int pid, i;
    if (e->p.type != CF_TYPE_EXEC) {
        open_native(e);
        return;
    }
    if (running_slot(e->p.id) >= 0) {
        msg("ya en marcha: ", e->p.name);
        return;
    }
    cmd[0] = 0;
    strcat(cmd, "cd '");
    strcat(cmd, e->dir);
    strcat(cmd, "' && exec ./");
    strcat(cmd, e->p.entry);
    if (cf_log_paths(e->p.id, log_dir, sizeof log_dir, log_file, sizeof log_file) != 0)
        return;
    pid = spawnl(CF_P_NOWAITO, "/bin/sh", "sh", "-c", launch, "sh",
                 cmd, log_dir, log_file, (char *)0);
    rlog("open", cmd);
    if (pid <= 0) {
        msg("no se pudo lanzar: ", e->p.name);
        return;
    }
    for (i = 0; i < CF_MAX_RUNNING; ++i)
        if (g_run[i].pid <= 0 || kill(g_run[i].pid, 0) != 0) {
            strcpy(g_run[i].id, e->p.id);
            g_run[i].pid = pid;
            break;
        }
#ifdef CF_ROUTES
    msg("Lanzamiento solicitado: ", e->p.name);
#else
    g_msg[0] = 0;
#endif
}

static void pkg(const char *op, const char *a, const char *b, const char *c)
{
    int pid;
    g_msg[0] = 0;
    if (unlink(CF_STATUS) != 0 && errno != ENOENT) {
        msg("Error: pkg.status", 0);
        return;
    }
    rlog(op, c ? b : a); /* install: id; remove: id */
    if (c)
        pid = spawnl(CF_P_NOWAITO, "/bin/sh", "sh", CF_PKG, op, a, b, c, (char *)0);
    else
        pid = spawnl(CF_P_NOWAITO, "/bin/sh", "sh", CF_PKG, op, a, (char *)0);
    g_pkg_pid = pid > 0 ? pid : 0;
#ifdef CF_ROUTES
    g_routes_stale = 1;
#endif
    if (pid <= 0) {
        msg("no se pudo lanzar pkg.sh", 0);
        rlog("pkg", "spawn failed");
    } else {
        strcpy(pending_id, c ? b : a);
        strcpy(pending_ver, c ? c : "");
    }
}

static void run_cmd(CfCmd c)
{
    if (c.kind == CF_CMD_OPEN) {
        open_app(&g_inst[c.index]);
    } else if (c.kind == CF_CMD_NEEDS_FW) {
        msg("requiere actualizar CFW: ", g_inst[c.index].p.name);
    } else if (c.kind == CF_CMD_INSTALL) {
        const CfEntry *u = &g_usb[c.index];
        pkg("install", u->dir, u->p.id, u->p.version);
    } else if (c.kind == CF_CMD_LOGGING) {
        if (cf_log_set(!g_menu.logging) == 0) {
            g_menu.logging = !g_menu.logging;
            g_msg[0] = 0;
            rlog("settings", "logging enabled");
        } else {
            msg(g_menu.english ? "Could not save logging setting" : "No se pudo guardar el ajuste de registros", 0);
        }
    } else if (c.kind == CF_CMD_RESTART) {
        restart_cic();
    } else if (c.kind == CF_CMD_REMOVE) {
        const CfEntry *e = &g_inst[c.index];
        int s = running_slot(e->p.id);
        if (s >= 0) {
            kill(g_run[s].pid, SIGTERM);
            g_run[s].pid = 0;
        }
        int m = cf_mod_find(e->p.id);
        if (m >= 0) {
            if (g_full == m) {
                g_full = -1;
                g_native_page = g_entering = g_popup = 0;
            }
            if (g_cur == m)
                g_cur = -1;
            cf_mod_shutdown(e->p.id);
            cf_hmi_post(sync_data, 0);
        }
        pkg("remove", e->p.id, 0, 0);
    }
}

#ifdef CF_ROUTES
static void open_direct_route(void)
{
    CfCmd cmd = cf_menu_direct(&g_menu);
    if (cmd.kind != CF_CMD_NONE) run_cmd(cmd);
}
#endif

static void render(void);
static void scan(void);

/* Follow the worker through its final sync, even after pkg.lock disappears. */
static void poll_pkg(void)
{
    rt_lock();
    if (pkg_alive()) {
        if (g_poll_left && !--g_poll_left)
            rlog("pkg", "still running after 10 min");
        cf_hmi_post(poll_pkg, CF_POLL_MS);
    } else {
        rlog("poll", "worker exited");
        if (g_auto_blocked && !exists(CF_AUTO_FAIL))
            g_auto_blocked = 0; /* pkg.sh lo borra tras instalar/borrar */
        scan();
#ifdef CF_ROUTES
        g_routes_stale = 1;
        if (active_route) g_menu.target = route_target(active_route->target);
        if (!g_menu.busy && active_route) open_direct_route();
#endif
        render();
    }
    rt_unlock();
}

static void start_poll(void)
{
    g_poll_left = CF_POLL_LIMIT;
    if (cf_hmi_post(poll_pkg, CF_POLL_MS) != 0)
        rlog("poll", "post unavailable");
}

/* --- Servicios para módulos native (modules.h) --- */

static const CicFwModuleV1 *mod_load(const char *path)
{
    void *h = dlopen(path, RTLD_NOW);
    CicFwModuleQueryFn q;
    if (!h) {
        rlog("dlopen", dlerror());
        return 0;
    }
    q = (CicFwModuleQueryFn)dlsym(h, CICFW_MODULE_QUERY_SYMBOL);
    if (!q) {
        rlog("dlsym", path);
        return 0; /* sin dlclose: nunca se descarga nada dentro de HmiMain */
    }
    return q();
}

/* Cualquier hilo. Dentro de un callback (g_mx ya es nuestro) el llamante repinta. */
static void mod_refresh(int slot)
{
    if (held_by_me())
        return;
    rt_lock();
    if (g_menu.page == CF_PAGE_MODULE && g_cur == slot)
        render();
    rt_unlock();
}

/* Solo hilo HMI (callbacks del módulo). */
static void mod_enter(int slot)
{
    if (g_native_page)
        return;
    g_full = slot;
    g_cur = slot;
    g_menu.page = CF_PAGE_MODULE;
    g_enter_ms = (unsigned long)mono_ms();
    g_entering = 1;
    g_cam_rehide = 0;
    cf_focus_reset(&g_focus);
    cam_start();
    rlog("enter", held_by_me() ? "pending" : "trigger");
    if (held_by_me())
        g_pending_event = CF_EVENT_TO_TERMINAL;
    else
        cf_hmi_trigger(CF_EVENT_TO_TERMINAL);
}

static void mod_leave(int slot)
{
    if (g_full != slot)
        return;
    g_entering = 0;
    cf_focus_leave(&g_focus);
    /* g_full sigue puesto: el foco de Apps (rt_open) vuelve a la página del módulo. */
    if (held_by_me())
        g_pending_event = CF_EVENT_TO_APPS;
    else
        cf_hmi_trigger(CF_EVENT_TO_APPS);
}

/* BMW templates: only from a select/action callback of the module on screen. */
static int native_ok(int slot, uint32_t cap)
{
    return held_by_me() && g_page_callback && (g_caps & cap) && g_menu.page == CF_PAGE_MODULE &&
        slot == g_cur && (g_full < 0 || (g_native_page && g_full == slot));
}

static int native_close(int slot)
{
    if (!g_native_page)
        return -1;
    mod_leave(slot);
    return 0;
}

/* First call reserves the screen; later calls only navigate if the state changes. */
static void native_show(int slot, int state, unsigned event)
{
    if (g_native_page == state)
        return;
    if (!g_native_page) {
        g_full = slot;
        g_entering = 1;
        cf_focus_reset(&g_focus);
        cam_start();
    }
    g_native_page = state;
    g_pending_event = event;
    g_native_skip = 1;
    g_enter_ms = (unsigned long)mono_ms();
    rlog("native page", state == CF_STATE_SCREEN ? "screen pending" : "enter pending");
}

static void text_or_empty(unsigned model, const char *utf8)
{
    cf_hmi_set_text(model, utf8 ? utf8 : "");
}

static int mod_page(int slot, const CicFwHmiPageV1 *p)
{
    const char *fields[CF_MODEL_NATIVE_COUNT];
    unsigned i;
    if (!native_ok(slot, CICFW_HOST_CAP_HMI_PAGE))
        return -1;
    if (!p)
        return native_close(slot);
    if (cf_hmi_set_bool(CF_MODEL_RADIO, p->checked != 0) != 0)
        return -1;
    fields[0] = p->title;
    fields[1] = p->label;
    fields[2] = p->button;
    fields[3] = p->radio;
    for (i = 0; i < 3; ++i)
        fields[4+i] = p->tooltip[i];
    for (i = 0; i < CF_MODEL_NATIVE_COUNT; ++i)
        text_or_empty(CF_MODEL_NATIVE_FIRST+i, fields[i]);
    native_show(slot, CF_STATE_NATIVE, CF_EVENT_TO_NATIVE);
    return 0;
}

static int mod_screen(int slot, const CicFwHmiScreenV1 *p)
{
    if (!native_ok(slot, CICFW_HOST_CAP_HMI_SCREEN))
        return -1;
    if (!p)
        return native_close(slot);
    if (p->struct_size < sizeof *p)
        return -1;
    text_or_empty(CF_MODEL_SCREEN_FIRST, p->title);
    text_or_empty(CF_MODEL_SCREEN_FIRST+1, p->label);
    (void)cf_hmi_set_visible(CF_COMP_SCREEN_LABEL, p->label != 0);
    native_show(slot, CF_STATE_SCREEN, CF_EVENT_TO_SCREEN);
    return 0;
}

static int mod_options(int slot, const CicFwHmiOptionsV1 *p)
{
    unsigned i;
    if (!native_ok(slot, CICFW_HOST_CAP_HMI_OPTIONS) || !p || p->struct_size < sizeof *p ||
        cf_hmi_set_bool(CF_MODEL_CHECK, p->checked != 0) != 0)
        return -1;
    for (i = 0; i < 3; ++i) {
        text_or_empty(CF_MODEL_SCREEN_FIRST+2+i, p->entry[i]);
        (void)cf_hmi_set_visible(CF_COMP_OPTION_FIRST+i, p->entry[i] != 0);
    }
    text_or_empty(CF_MODEL_SCREEN_FIRST+5, p->check);
    (void)cf_hmi_set_visible(CF_COMP_OPTION_FIRST+3, p->check != 0);
    return 0;
}

static void skip_next_open(void)
{
    g_native_skip = 1;
    g_enter_ms = (unsigned long)mono_ms();
}

static void popup_close(void)
{
    g_popup = 2;
    g_pending_event = g_popup_back;
    if (g_popup_back != CF_EVENT_TO_APPS)
        skip_next_open(); /* back to the page or screen: not a return to the module list */
}

/* The popup went away without an answer (BACK): the module receives "No". */
static void popup_gone(void)
{
    int answered = g_popup == 2;
    g_popup = 0;
    rlog("popup", answered ? "closed" : "dismissed");
    if (!answered) {
        g_page_callback = 1;
        (void)cf_mod_event(g_full >= 0 ? g_full : g_cur, CICFW_MOD_EV_ACTION, CICFW_HMI_POPUP_NO, 0);
        g_page_callback = 0;
    }
}

static int mod_popup(int slot, const CicFwHmiPopupV1 *p)
{
    if (!native_ok(slot, CICFW_HOST_CAP_HMI_POPUP))
        return -1;
    if (!p) {
        if (g_popup != 1)
            return -1;
        popup_close();
        return 0;
    }
    if (p->struct_size < sizeof *p || !p->yes)
        return -1;
    text_or_empty(CF_MODEL_SCREEN_FIRST+6, p->title);
    text_or_empty(CF_MODEL_SCREEN_FIRST+7, p->text);
    text_or_empty(CF_MODEL_SCREEN_FIRST+8, p->yes);
    text_or_empty(CF_MODEL_SCREEN_FIRST+9, p->no);
    (void)cf_hmi_set_visible(CF_COMP_POPUP_NO, p->no != 0);
    if (g_popup != 1) {
        g_popup_back = g_native_page == CF_STATE_SCREEN ? CF_EVENT_TO_SCREEN :
            g_native_page ? CF_EVENT_TO_NATIVE : CF_EVENT_TO_APPS;
        g_popup = 1;
        g_pending_event = CF_EVENT_TO_POPUP;
        skip_next_open();
        rlog("popup", "open pending");
    }
    return 0;
}

static void mod_message(int slot, const char *utf8)
{
    (void)slot;
    if (utf8)
        msg(utf8, 0);
    else
        g_msg[0] = 0;
}

static void mod_log(const char *a, const char *b)
{
    cf_log(a, "module:", b);
}

/* Producer only enqueues under a separate mutex; never takes g_mx or calls HMI.
 * Consumer runs via the same framework Runnable mechanism as menu polling. */
static void requests_poll(void)
{
    unsigned mask=cf_requests_take(), turns=cf_turns_take(), slot, synced;
    if (mask) {
        rt_lock();
        if (g_full>=0 && (mask&(1u<<(unsigned)g_full))) mod_leave(g_full);
        rt_unlock();
    }
    synced = turns != 0;
    for (slot = 0; turns; ++slot, turns >>= 1) {
        int shown;
        if (!(turns & 1u)) continue;
        rt_lock();
        shown = g_menu.page == CF_PAGE_MODULE && g_cur == (int)slot;
        g_page_callback = 1; /* BMW templates allowed, as in a select */
        cf_mod_event((int)slot, CF_MOD_EV_TURN, shown, 0);
        g_page_callback = 0;
        if (shown)
            render();
        rt_unlock();
    }
    if (synced) { /* an app says which values of the car it uses once it has started */
        static unsigned last;
        unsigned now_mask;
        rt_lock();
        now_mask = cf_mod_data_mask();
        rt_unlock();
        if (now_mask != last) {
            last = now_mask;
            sync_data();
        }
    }
    cf_notice_poll(mono_ms());
    rt_lock();
    slot = g_full >= 0 && g_focus.vis == 1 ? (unsigned)g_full : CF_MOD_MAX;
    rt_unlock();
    cf_sound_poll(mono_ms(), slot < CF_MOD_MAX ? (int)slot : -1);
    if (cf_requests_active()) cf_hmi_post(requests_poll,100u);
}

static CicFwStatus rt_attach(void *context, void *native_app)
{
    (void)context;
#ifdef CF_ROUTES
    if (route_count) {
        ++route_count;
        return CICFW_OK;
    }
#endif
#ifdef CF_ROUTES
    /* Keep the mapping of the BMW labels loaded at startup until reboot. */
    (void)route_target("R00");
#endif
    memset(&g_menu, 0, sizeof g_menu);
    g_menu.logging = cf_log_start();
    g_menu.installed = g_inst;
    g_menu.usb = g_usb;
    g_menu.framework_abi = CF_FRAMEWORK_ABI;
    if (cf_hmi_init(native_app) != 0) {
        rlog("attach", "HMI symbols missing");
        return CICFW_INCOMPATIBLE;
    }
    {
        CfModEnv env;
        memset(&env, 0, sizeof env);
        env.load = mod_load;
        env.refresh = mod_refresh;
        env.enter_fullscreen = mod_enter;
        env.leave_fullscreen = mod_leave;
        env.set_message = mod_message;
        env.log = mod_log;
        env.hmi_page = mod_page;
        env.hmi_screen = mod_screen;
        env.hmi_options = mod_options;
        env.hmi_popup = mod_popup;
        env.hmi_notice = cf_notice_send;
        env.hmi_form = mod_form;
        env.sound = cf_sound_set;
        env.spawn_logged = cf_log_spawn;
        env.parcel_bytes = cf_hmi_parcel_bytes;
        env.native_app = native_app;
        env.gfx_library = CICFW_GFX_LIBRARY;
        env.startup = autostart;
        cf_requests_start();
        if (cf_hmi_post(requests_poll,100u)==0)
            env.request_leave_fullscreen=cf_request_leave;
        else
            cf_requests_stop();
        cf_mod_set_env(&env);
    }
    {
        CfAppEnv apps;
        apps.host_path = CF_APP_HOST;
        apps.spawn = cf_log_spawn_app;
        apps.turn = cf_request_turn;
        apps.logging = cf_log_enabled;
        cf_app_set_env(&apps);
    }
#ifdef CF_ROUTES
    route_count = 1;
    active_route = route_of(context);
    if (active_route == &legacy_route) {
        legacy_route.app = native_app;
        rlog("attach", "old bootstrap: reinstall CFW from USB");
    }
#endif
    g_menu.ninstalled = cf_scan_installed(CF_APPS, g_inst, CF_MAX_ENTRIES); /* for autostart() */
    rlog("attach", CF_VERSION_TEXT);
    return CICFW_OK;
}

static CicFwStatus rt_open(void *context)
{
    (void)context;
    rt_lock();
#ifdef CF_ROUTES
    if (active_route != route_of(context)) {
        if (g_full >= 0) {
            cf_mod_event(g_full, CICFW_MOD_EV_VISIBILITY, 0, 0);
            if (g_native_page) /* its page is gone: the next opening starts at its list */
                cf_mod_event(g_full, CICFW_MOD_EV_FOCUS, 1, 0);
            g_full = -1;
            g_entering = g_native_page = 0;
        }
        g_popup = 0;
        active_route = route_of(context);
        cf_hmi_bind(active_route->app);
        if (cf_mod_data_mask()) cf_hmi_post(sync_data, 0);
        cf_mod_bind_app(active_route->app);
        g_caps = active_route->caps;
        cf_mod_set_capabilities(active_route->caps);
    }
    g_menu.target = route_target(active_route->target);
    rlog("route focus", *g_menu.target ? g_menu.target : "Apps");
#endif
    if (g_native_skip && (unsigned long)mono_ms() - g_enter_ms < CF_NATIVE_SKIP_MS &&
        (g_popup == 1 || (g_full >= 0 && g_native_page))) {
        g_native_skip = g_entering = 0;
        rlog("open", g_popup == 1 ? "ignored: opening popup" : "ignored: entering BMW state");
        rt_unlock();
        return CICFW_OK;
    }
    g_native_skip = 0;
    if (g_popup && g_menu.page == CF_PAGE_MODULE && g_cur >= 0 &&
        (g_full < 0 || g_native_page)) {
        /* The popup closed (answer or BACK): stay on the module list, page or screen. */
        popup_gone();
        if (g_full < 0)
            render();
        rt_unlock();
        return CICFW_OK;
    }
    g_popup = 0;
    if (g_full >= 0 && g_entering && (g_native_page ||
        cf_focus_startup_open(&g_focus, (unsigned long)mono_ms() - g_enter_ms))) {
        g_entering = 0;
        rlog("open", "ignored: entering module screen");
        rt_unlock();
        return CICFW_OK;
    }
    if (g_full >= 0 && !g_native_page && g_cam_state == 1 && cf_cam_keeps(&g_cam)) {
        /* The view left HmiMain on our menu page: cam_poll brings the overlay back after it. */
        cf_cam_page(&g_cam, 0);
        rlog("open", "ignored: camera view");
        rt_unlock();
        return CICFW_OK;
    }
    g_msg[0] = 0;
    if (g_full >= 0) {
        /* Vuelta desde la pantalla completa: seguir en la página del módulo. */
        int s = g_full;
        cf_mod_event(s, CICFW_MOD_EV_VISIBILITY, 0, 0);
        g_full = -1;
        g_native_page = 0;
        g_cur = s;
        g_menu.page = CF_PAGE_MODULE;
        cf_mod_event(s, CICFW_MOD_EV_FOCUS, 1, 0);
        rlog("focus", "return from module page");
    } else {
        g_menu.page = CF_PAGE_APPS;
        g_cur = -1;
    }
    if (!pending_id[0]) read_status();
    if (g_auto_blocked && !g_msg[0])
        msg(CF_AUTO_BLOCKED_TEXT, 0);
#ifdef CF_ROUTES
    if (active_route == &legacy_route && !g_msg[0])
        msg("Instalaci\xc3\xb3n de CFW incompleta: vuelve a insertar el USB", 0);
#endif
    scan();
#ifdef CF_ROUTES
    open_direct_route();
#endif
    render();
    rt_unlock();
    return CICFW_OK;
}

static void rt_shutdown(void *context)
{
    (void)context;
#ifdef CF_ROUTES
    if (active_route == route_of(context)) {
        active_route = 0;
        g_menu.target = 0;
        cf_hmi_bind(0);
        cf_mod_bind_app(0);
    }
    if (--route_count) return;
#endif
    cf_requests_stop();
    cf_mod_shutdown_all();
    cf_sound_shutdown();
    rlog("shutdown", 0);
}

static int32_t rt_dispatch(void *context, uint32_t kind, uint32_t id, const void *parcel)
{
    (void)context;
#ifdef CF_ROUTES
    if (kind == CICFW_EV_CAPABILITIES) {
        CfRoute *r = route_of(context);
        /* An older bootstrap has no hmi field and does not set the bit. */
        int build = id & CF_CAP_HMI_THREAD ? cf_hmi_thread_arm(r->hmi) : -1;
        int notice = cf_notice_arm(build) == 0, sound = cf_sound_arm(build) == 0;
        id &= ~CF_CAP_HMI_THREAD;
        if (cf_hmi_has_marks()) id |= CICFW_HOST_CAP_HMI_FORM;
        if (notice)
            id |= CICFW_HOST_CAP_HMI_NOTICE | CICFW_HOST_CAP_HMI_NOTICE_FIXED;
        if (sound) id |= CICFW_HOST_CAP_SOUND;
        r->caps = id;
    }
    if (active_route != route_of(context)) return 0;
#endif
    if (kind == CICFW_EV_CAPABILITIES) {
        rt_lock();
        /* The bootstrap sends them right after the first open of an entry: repaint rows that
         * depend on them (template rows of a module drawn without capabilities). */
        int changed = g_caps != id;
        g_caps = id;
        cf_mod_set_capabilities(id); /* always: the first call also runs autostart */
        if (changed && g_menu.page == CF_PAGE_MODULE && g_full < 0)
            render();
        rt_unlock();
        return 1;
    }
    if (kind == CICFW_EV_KEY || kind == CICFW_EV_VISIBILITY) {
        int32_t r=0;
        if (kind == CICFW_EV_VISIBILITY) {
            char b[] = "id=? full=?";
            b[3] = id <= 9u ? (char)('0' + id) : '+';
            b[10] = g_full < 0 ? '-' : (g_full <= 9 ? (char)('0' + g_full) : '+');
            rlog("visibility", b);
        }
        rt_lock();
        if (kind == CICFW_EV_VISIBILITY && g_popup && g_native_page && g_full >= 0) {
            /* Page/screen under the popup: hidden while it opens, visible once it is gone. */
            if (id)
                popup_gone();
            rt_unlock();
            return 1;
        }
        if (kind == CICFW_EV_VISIBILITY && g_cam_state == 1) {
            long now = mono_ms();
            cf_cam_page(&g_cam, id);
            /* A "visible" inside or right after a camera view is not the user's: cam_poll decides. */
            if (id && cf_cam_hold(&g_cam, now)) {
                rt_unlock();
                rlog("visibility", "held: camera view");
                return 1;
            }
            cf_cam_visibility(&g_cam, id ? 1u : 0u, now);
        }
        if (kind == CICFW_EV_VISIBILITY && g_full >= 0)
            cf_focus_event(&g_focus, id ? 1u : 0u);
        if (kind == CICFW_EV_KEY && g_full >= 0 &&
            cf_focus_key(&g_focus, g_cam_state == 1 && cf_cam_hold(&g_cam, mono_ms()))) {
            /* The terminalUI is in front and sends keys, but its focus event never came back
             * (phone call): the first key brings the overlay back and is not the module's. */
            rlog("key", "overlay resumed: visible event missed");
            g_entering = 0;
            if (g_cam_state == 1)
                cf_cam_visibility(&g_cam, 1, mono_ms());
            r = cf_mod_event(g_full, CICFW_MOD_EV_VISIBILITY, 1, 0);
            rt_unlock();
            return r ? r : 1;
        }
        /* CIC may send visible before the same-route open during terminalUI entry. */
        if (kind == CICFW_EV_KEY || (kind == CICFW_EV_VISIBILITY &&
            (g_native_page ? id != 0 : id == 0)))
            g_entering = 0;
        if (g_full>=0)
            r=cf_mod_event(g_full,kind,id,parcel);
        rt_unlock();
        return r;
    }
    if (kind != CICFW_EV_ACTION || id != CF_ACTION_LIST) {
        /* Teclas del terminalUI (112) y demás IDs reservados: al módulo en pantalla. */
        int32_t r;
        rt_lock();
        if (kind == CICFW_EV_DATA_UPDATE && id == 238u) {
            unsigned char b[16];
            int bn = cf_hmi_parcel_bytes(parcel,b,sizeof b);
            unsigned v = 0;
            if (!cf_hmi_parcel_u32(parcel,&v) || v > 255u)
                v = cic_language(b,bn);
            if (v && v!=language) {
                char code[4];
                code[0]='0'+v/100;
                code[1]='0'+(v/10)%10;
                code[2]='0'+v%10;
                code[3]=0;
                language=v;
                rlog("mmi.language",code);
            } else if(!v) {
                /* Bytes crudos para ver el formato real (n=tamano del Parcel). */
                char hx[48]; int k, o = 0, m = bn < 0 ? 0 : (bn > 14 ? 14 : bn);
                hx[o++] = 'n'; hx[o++] = '0' + (bn < 0 ? 0 : bn % 10); hx[o++] = ':';
                for (k = 0; k < m; ++k) {
                    hx[o++] = "0123456789abcdef"[b[k] >> 4];
                    hx[o++] = "0123456789abcdef"[b[k] & 15];
                }
                hx[o] = 0;
                rlog("mmi.language unreadable",hx);
            }
        }
        g_page_callback = kind == CICFW_EV_ACTION;
        if (kind == CICFW_EV_ACTION && g_popup == 1 &&
            (id == CICFW_HMI_POPUP_YES || id == CICFW_HMI_POPUP_NO))
            popup_close(); /* the module may open another popup from this callback */
        if (kind == CICFW_EV_DATA_UPDATE)
            r = cf_mod_data(g_full >= 0 ? g_full : g_cur, id, parcel);
        else
            r = cf_mod_event(g_full >= 0 ? g_full : g_cur, kind, id, parcel);
        g_page_callback = 0;
        if (kind == CICFW_EV_DATA_UPDATE ? id == 238u : g_menu.page == CF_PAGE_MODULE)
            render();
        rt_unlock();
        return kind == CICFW_EV_DATA_UPDATE && id == 238u ? 1 : r;
    }
    rt_lock();
    if (g_menu.page == CF_PAGE_MODULE) {
        int result;
        g_page_callback = 1;
        result = cf_mod_select(g_cur, cf_hmi_parcel_row(parcel));
        g_page_callback = 0;
        if (result == CICFW_SEL_BACK) {
            if (g_native_page)
                mod_leave(g_cur);
            else {
                g_menu.page = CF_PAGE_APPS;
                g_cur = -1;
                scan();
            }
        }
        render();
        rt_unlock();
        return 1;
    }
    {
        /* Seleccionar contra el estado que se pintó; después volver a leer. */
        CfCmd c = cf_menu_select(&g_menu, cf_hmi_parcel_row(parcel));
#ifdef CF_ROUTES
        if (c.kind == CF_CMD_INSTALL || c.kind == CF_CMD_REMOVE)
            rlog(c.kind == CF_CMD_INSTALL ? "settings install" : "settings remove",
                 c.kind == CF_CMD_INSTALL ? g_usb[c.index].p.id : g_inst[c.index].p.id);
#endif
        run_cmd(c);
        scan();
        if ((c.kind == CF_CMD_INSTALL || c.kind == CF_CMD_REMOVE) && g_pkg_pid > 0) {
            start_poll();
        }
        render();
    }
    rt_unlock();
    return 1;
}

static const CicFwRuntimeV1 g_runtime = {
    CICFW_RUNTIME_ABI_MAJOR, sizeof(CicFwRuntimeV1), CICFW_CAP_NONE,
    rt_attach, rt_open, rt_shutdown, rt_dispatch
};

const CicFwRuntimeV1 *cicfw_runtime_query(void) { return &g_runtime; }
