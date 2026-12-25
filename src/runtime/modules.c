#include "runtime/modules.h"

#include <string.h>

typedef struct CfMod {
    int used;                    /* hueco ocupado (id cargado al menos una vez) */
    int live;                    /* init OK y sin shutdown */
    char id[CF_ID_MAX];
    char dir[CF_PATH_MAX];
    char data_dir[CF_PATH_MAX];
    char path[CF_PATH_MAX + CF_CMD_MAX + 2]; /* .so mapeado */
    const CicFwModuleV1 *m;
    void *self;
    CicFwHostV1 host;
    int nrows;                   /* filas del módulo en el último cf_mod_rows */
} CfMod;

static CfMod g_mod[CF_MOD_MAX];
static CfModEnv g_env;
static int g_startup_pending;

void cf_mod_set_env(const CfModEnv *env)
{
    g_env = *env;
    g_startup_pending=1;
}

#ifdef CF_ROUTES
void cf_mod_bind_app(void *app)
{
    int i;
    g_env.native_app = app;
    for (i = 0; i < CF_MOD_MAX; ++i)
        g_mod[i].host.native_app = app;
}
#endif

void cf_mod_set_capabilities(uint32_t capabilities)
{
    int i;
    g_env.capabilities=capabilities;
    for (i=0;i<CF_MOD_MAX;++i)
        g_mod[i].host.capabilities=capabilities;
    if (g_startup_pending) {
        g_startup_pending=0;
        if (g_env.startup) g_env.startup();
    }
}

static int slot_of(void *ctx)
{
    return (int)((CfMod *)ctx - g_mod);
}

static void h_refresh(void *ctx)
{
    if (g_env.refresh)
        g_env.refresh(slot_of(ctx));
}

static int h_page(void *ctx, const CicFwHmiPageV1 *page)
{
    return g_env.hmi_page(slot_of(ctx), page);
}

static int h_screen(void *ctx, const CicFwHmiScreenV1 *screen)
{
    return g_env.hmi_screen(slot_of(ctx), screen);
}

static int h_options(void *ctx, const CicFwHmiOptionsV1 *options)
{
    return g_env.hmi_options(slot_of(ctx), options);
}

static int h_popup(void *ctx, const CicFwHmiPopupV1 *popup)
{
    return g_env.hmi_popup(slot_of(ctx), popup);
}

static int h_notice(void *ctx, const CicFwNoticeV1 *notice)
{
    return g_env.hmi_notice(slot_of(ctx), notice);
}

static int h_form(void *ctx, const CicFwHmiRowV1 *rows, uint32_t count)
{
    return g_env.hmi_form(slot_of(ctx), rows, count);
}

static uint32_t h_sound(void *ctx, uint32_t want)
{
    return ((CfMod *)ctx)->live ? g_env.sound(slot_of(ctx), want) : CICFW_SOUND_NONE;
}

static void h_enter(void *ctx)
{
    if (g_env.enter_fullscreen)
        g_env.enter_fullscreen(slot_of(ctx));
}

static void h_leave(void *ctx)
{
    if (g_env.leave_fullscreen)
        g_env.leave_fullscreen(slot_of(ctx));
}

static void h_msg(void *ctx, const char *s)
{
    if (g_env.set_message)
        g_env.set_message(slot_of(ctx), s);
}

static void h_log(void *ctx, const char *s)
{
    if (g_env.log)
        g_env.log(((CfMod *)ctx)->id, s);
}

static int h_spawn_logged(void *ctx, const char *path, char *const argv[])
{
    return g_env.spawn_logged(((CfMod *)ctx)->id, path, argv);
}

/* Opaque callback token, never a retained HMI Parcel. Only the decoded
 * language is needed for modules opened after the initial model update. */
static unsigned char language_bytes[6] = {0, 1, 0, 0, 0, 0};

void cf_mod_language(int slot, unsigned language)
{
    if (!language || language > 255u) return;
    language_bytes[5] = (unsigned char)language;
    cf_mod_event(slot, CICFW_MOD_EV_DATA_UPDATE, 238u, language_bytes);
}

static int h_parcel(void *ctx, const void *parcel, unsigned char *buf, unsigned cap)
{
    (void)ctx;
    if (parcel == language_bytes) {
        if (cap && !buf) return -1;
        if (cap) memcpy(buf, language_bytes, cap < sizeof language_bytes ? cap : sizeof language_bytes);
        return (int)sizeof language_bytes;
    }
    return g_env.parcel_bytes ? g_env.parcel_bytes(parcel, buf, cap) : -1;
}

static void h_request_leave(void *ctx)
{
    if (g_env.request_leave_fullscreen)
        g_env.request_leave_fullscreen(slot_of(ctx));
}

int cf_mod_find(const char *id)
{
    int i;
    for (i = 0; i < CF_MOD_MAX; ++i)
        if (g_mod[i].used && strcmp(g_mod[i].id, id) == 0)
            return i;
    return -1;
}

static int valid_live(int s)
{
    return s >= 0 && s < CF_MOD_MAX && g_mod[s].live;
}

static int free_slot(const char *id)
{
    int i, s = cf_mod_find(id);
    for (i = 0; i < CF_MOD_MAX && s < 0; ++i)
        if (!g_mod[i].used)
            s = i;
    return s;
}

static int start(CfMod *d, const char *id, const char *dir)
{
    d->used = 1;
    strncpy(d->id, id, sizeof d->id - 1);
    d->id[sizeof d->id - 1] = 0;
    strncpy(d->dir, dir, sizeof d->dir - 1);
    d->dir[sizeof d->dir - 1] = 0;
    strcpy(d->data_dir,"/mnt/hbdebug/cicfw/data/");
    strncat(d->data_dir,id,sizeof d->data_dir-strlen(d->data_dir)-1);
    if (d->m->abi_major != CICFW_MODULE_ABI_MAJOR ||
        d->m->struct_size < sizeof(CicFwModuleV1) ||
        !d->m->init || !d->m->rows || !d->m->select)
        return CF_MOD_ERR_ABI;
    memset(&d->host, 0, sizeof d->host);
    d->host.abi_major = CICFW_MODULE_ABI_MAJOR;
    d->host.struct_size = sizeof d->host;
    d->host.ctx = d;
    d->host.hmi_page = g_env.hmi_page ? h_page : 0;
    d->host.hmi_screen = g_env.hmi_screen ? h_screen : 0;
    d->host.hmi_options = g_env.hmi_options ? h_options : 0;
    d->host.hmi_popup = g_env.hmi_popup ? h_popup : 0;
    d->host.hmi_notice = g_env.hmi_notice ? h_notice : 0;
    d->host.hmi_form = g_env.hmi_form ? h_form : 0;
    d->host.sound = g_env.sound ? h_sound : 0;
    d->host.refresh = h_refresh;
    d->host.enter_fullscreen = h_enter;
    d->host.leave_fullscreen = h_leave;
    d->host.set_message = h_msg;
    d->host.log = h_log;
    d->host.parcel_bytes = h_parcel;
    d->host.dir = d->dir;
    d->host.native_app = g_env.native_app;
    d->host.capabilities = g_env.capabilities;
    d->host.gfx_library = g_env.gfx_library;
    d->host.request_leave_fullscreen = g_env.request_leave_fullscreen ? h_request_leave : 0;
    d->host.data_dir = d->data_dir;
    d->host.spawn_logged = g_env.spawn_logged ? h_spawn_logged : 0;
    d->self = 0;
    d->nrows = 0;
    if (d->m->init(&d->host, &d->self) != 0)
        return CF_MOD_ERR_INIT;
    d->live = 1;
    return slot_of(d);
}

int cf_mod_open(const char *id, const char *dir, const char *lib)
{
    char path[CF_PATH_MAX + CF_CMD_MAX + 2];
    CfMod *d;
    int s = free_slot(id);
    if (s < 0)
        return CF_MOD_ERR_FULL;
    d = &g_mod[s];
    if (d->live)
        return s;
    if (strlen(dir) + strlen(lib) + 2 > sizeof path)
        return CF_MOD_ERR_LOAD;
    strcpy(path, dir);
    strcat(path, "/");
    strcat(path, lib);
    if (d->m && strcmp(d->path, path) != 0)
        return CF_MOD_ERR_RESTART; /* sin dlclose en HmiMain: la vieja sigue mapeada */
    if (!d->m) {
        if (!g_env.load)
            return CF_MOD_ERR_LOAD;
        d->m = g_env.load(path);
        if (!d->m)
            return CF_MOD_ERR_LOAD;
        strcpy(d->path, path);
    }
    return start(d, id, dir);
}

int cf_mod_stale(const char *id, const char *path)
{
    int s = cf_mod_find(id);
    return s >= 0 && g_mod[s].m && g_mod[s].path[0] && strcmp(g_mod[s].path, path) != 0;
}

static void down(CfMod *d);

int cf_mod_open_app(const char *id, const char *dir, const char *name, int autostart, CfDescribe describe)
{
    CfMod *d;
    int s = free_slot(id);
    if (s < 0)
        return CF_MOD_ERR_FULL;
    d = &g_mod[s];
    if (d->live && strcmp(d->dir, dir) == 0)
        return s;
    if (d->m && d->path[0])
        return CF_MOD_ERR_RESTART; /* it was a native module until this update */
    down(d);
    d->m = describe(s, id, name, autostart);
    return start(d, id, dir);
}

int cf_mod_rows(int s, char rows[][CF_ROW_MAX], int max)
{
    return cf_mod_rows_for_route(s, rows, max, 0);
}

int cf_mod_rows_for_route(int s, char rows[][CF_ROW_MAX], int max, int direct)
{
    int n = 0, i;
    if (max < 1)
        return 0;
    if (valid_live(s)) {
        n = g_mod[s].m->rows(g_mod[s].self, rows, max - 1 < CICFW_ROWS_MAX ? max - 1 : CICFW_ROWS_MAX);
        if (n < 0)
            n = 0;
        if (n > max - 1)
            n = max - 1;
        for (i = 0; i < n; ++i)
            rows[i][CF_ROW_MAX - 1] = 0; /* el módulo puede no terminar la cadena */
        g_mod[s].nrows = n;
        if (n > 0 && (direct || cf_mod_event(s, CICFW_MOD_EV_BACK_POLICY, (uint32_t)n, 0) == CICFW_BACK_PROVIDED))
            return n;
    }
    strcpy(rows[n++], CF_BACK_TEXT);
    return n;
}

int cf_mod_select(int s, int row)
{
    if (!valid_live(s) || row < 0 || row >= g_mod[s].nrows)
        return CICFW_SEL_BACK;
    return g_mod[s].m->select(g_mod[s].self, row) == CICFW_SEL_BACK ? CICFW_SEL_BACK
                                                                    : CICFW_SEL_STAY;
}

static unsigned subscriptions(int s)
{
    const CicFwModuleV1 *m;
    if (!valid_live(s)) return 0;
    m = g_mod[s].m;
    if (!m->event || m->struct_size < sizeof(CicFwDataModuleV1)) return 0;
    return ((const CicFwDataModuleV1 *)m)->data_mask & CICFW_DATA_ALL;
}

unsigned cf_mod_data_mask(void)
{
    int i;
    unsigned mask = 0;
    for (i=0; i<CF_MOD_MAX; ++i) mask |= subscriptions(i);
    return mask;
}

int32_t cf_mod_data(int foreground, uint32_t id, const void *parcel)
{
    int i, handled = 0;
    unsigned bit;
    if (id < 230u || id > 243u) return 0;
    bit = 1u << (id-230u);
    for (i=0; i<CF_MOD_MAX; ++i) {
        if (!valid_live(i)) continue;
        if (!(subscriptions(i) & bit) &&
            !(i == foreground && id == 238u)) continue;
        if (cf_mod_event(i, CICFW_MOD_EV_DATA_UPDATE, id, parcel)) handled = 1;
    }
    return handled;
}

int32_t cf_mod_event(int s, uint32_t kind, uint32_t id, const void *parcel)
{
    if (!valid_live(s) || !g_mod[s].m->event)
        return 0;
    return g_mod[s].m->event(g_mod[s].self, kind, id, parcel);
}

static void down(CfMod *d)
{
    if (d->live && d->m->shutdown)
        d->m->shutdown(d->self);
    d->live = 0;
    d->self = 0;
    if (g_env.sound)
        g_env.sound(slot_of(d), CICFW_SOUND_NONE);
}

void cf_mod_shutdown(const char *id)
{
    int s = cf_mod_find(id);
    if (s >= 0)
        down(&g_mod[s]);
}

void cf_mod_shutdown_all(void)
{
    int i;
    for (i = 0; i < CF_MOD_MAX; ++i)
        down(&g_mod[i]);
}
