/* Tests de host de modules.c con el módulo de ejemplo enlazado estáticamente. */
#include "runtime/modules.h"

#include <stdio.h>
#include <string.h>

const CicFwModuleV1 *cicfw_module_query(void);

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static char g_loaded[256];
static int g_loads, g_enter, g_leave, g_refresh;
static int g_bad_abi;
static int policy, data_calls, language_calls;
static unsigned last_language;
static const CicFwHostV1 *g_host;
static int32_t probe_event(void *self, uint32_t kind, uint32_t id, const void *parcel)
{
    if (kind == CICFW_MOD_EV_DATA_UPDATE) {
        if (id == 238u) {
            unsigned char b[6], small[3] = {0, 0, 42};
            CHECK(g_host->parcel_bytes(g_host->ctx, parcel, small, 2) == 6);
            CHECK(small[2] == 42);
            CHECK(g_host->parcel_bytes(g_host->ctx, parcel, b, sizeof b) == 6);
            CHECK(!b[2] && !b[3] && !b[4]);
            last_language = b[5];
            ++language_calls;
            return 1;
        }
        CHECK(id==231 && parcel!=NULL);
        ++data_calls;
        return 1;
    }
    if (kind == CICFW_MOD_EV_BACK_POLICY) {
        CHECK(id > 0 && parcel == NULL);
        return policy;
    }
    return cicfw_module_query()->event(self, kind, id, parcel);
}
static int g_probe, g_requests;
static int g_startups;

static CicFwDataModuleV1 extended;
#define g_probe_module extended.base
static int probe_init(const CicFwHostV1 *host,void **self)
{ g_host=host; return cicfw_module_query()->init(host,self); }

static CicFwModuleV1 g_bad;

static int g_describes, g_describe_auto;
static const CicFwModuleV1 *describe(int slot, const char *id, const char *name, int autostart)
{
    static CicFwModuleV1 m;
    CHECK(slot >= 0 && strcmp(id, "iso") == 0 && strcmp(name, "Isolated") == 0);
    ++g_describes;
    g_describe_auto = autostart;
    m = *cicfw_module_query();
    return &m;
}

static const CicFwModuleV1 *fake_load(const char *path)
{
    strcpy(g_loaded, path);
    ++g_loads;
    if (g_probe) {
        g_probe_module=*cicfw_module_query();
        g_probe_module.struct_size=sizeof extended;
        extended.data_mask=CICFW_DATA_SPEED;
        g_probe_module.init=probe_init;
        g_probe_module.event=probe_event;
        return &g_probe_module;
    }
    if (g_bad_abi) {
        g_bad = *cicfw_module_query();
        g_bad.abi_major = 99;
        return &g_bad;
    }
    return strstr(path, "missing") ? 0 : cicfw_module_query();
}

static unsigned pages;
static int f_page(int s, const CicFwHmiPageV1 *p)
{
    CHECK(s >= 0 && p != NULL);
    CHECK(strcmp(p->label, pages ? "Pista 2" : "Pista 1") == 0);
    CHECK(strcmp(p->button, pages >= 2 ? "Pausa" : "Reproducir") == 0);
    CHECK(p->checked == (pages == 3));
    ++pages;
    return 0;
}
static unsigned screens, options, popups, last_checked, last_option1_hidden;
static int f_screen(int s, const CicFwHmiScreenV1 *p)
{
    CHECK(s >= 0 && p && p->struct_size == sizeof *p && strcmp(p->title, "Lista BMW") == 0);
    ++screens;
    return 0;
}
static int f_options(int s, const CicFwHmiOptionsV1 *p)
{
    CHECK(s >= 0 && p && p->struct_size == sizeof *p && p->check);
    last_checked = p->checked;
    last_option1_hidden = p->entry[1] == NULL;
    ++options;
    return 0;
}
static int f_popup(int s, const CicFwHmiPopupV1 *p)
{
    CHECK(s >= 0 && p && p->struct_size == sizeof *p && p->yes && p->no);
    ++popups;
    return 0;
}
static void f_enter(int s) { (void)s; ++g_enter; }
static void f_leave(int s) { (void)s; ++g_leave; }
static void f_refresh(int s) { (void)s; ++g_refresh; }
static void f_request(int s) { CHECK(s>=0); ++g_requests; }
static void f_startup(void)
{
    int s;
    ++g_startups;
    s=cf_mod_open("startup-probe","/apps/startup-probe/1","probe.so");
    CHECK(s>=0 && g_host->capabilities==3u);
}
static void f_log(const char *a, const char *b) { (void)a; (void)b; }
static int f_spawn_logged(const char *id, const char *path, char *const argv[])
{
    CHECK(strcmp(id, "probe") == 0);
    CHECK(strcmp(path, "/apps/probe/1/child") == 0);
    CHECK(strcmp(argv[0], path) == 0 && !argv[1]);
    return 42;
}
static int f_parcel(const void *p, unsigned char *b, unsigned cap)
{
    (void)p;
    if (cap)
        b[0] = 0;
    return 6;
}

int main(void)
{
    char rows[CF_ROWS_MAX][CF_ROW_MAX];
    CfModEnv env;
    int s, n;

    memset(&env, 0, sizeof env);
    env.load = fake_load;
    env.enter_fullscreen = f_enter;
    env.leave_fullscreen = f_leave;
    env.refresh = f_refresh;
    env.log = f_log;
    env.parcel_bytes = f_parcel;
    cf_mod_set_env(&env);

    /* Carga fallida: no ocupa nada útil. */
    CHECK(cf_mod_open("x", "/apps/x/missing", "a.so") == CF_MOD_ERR_LOAD);

    s = cf_mod_open("native-demo", "/apps/native-demo/1.0.0", "native_demo.so");
    CHECK(s >= 0);
    CHECK(strcmp(g_loaded, "/apps/native-demo/1.0.0/native_demo.so") == 0);
    CHECK(cf_mod_find("native-demo") == s);

    n = cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(n == 7);
    CHECK(strcmp(rows[0], "Contador: 0") == 0);
    CHECK(strcmp(rows[4], "Lista BMW") == 0);
    CHECK(strcmp(rows[6], CF_BACK_TEXT) == 0);

    CHECK(cf_mod_select(s, 1) == CICFW_SEL_STAY);
    cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(strcmp(rows[0], "Contador: 1") == 0);

    /* Pantalla completa y tecla del terminalUI. */
    CHECK(cf_mod_select(s, 2) == CICFW_SEL_STAY);
    CHECK(g_enter == 1);
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, 112, "p") == 1);
    CHECK(g_leave == 1);
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, 113, "p") == 0);
    cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(strcmp(rows[3], "Teclas recibidas: 1") == 0);

    /* "« Volver" y filas fuera de rango vuelven a Apps. */
    CHECK(cf_mod_select(s, 6) == CICFW_SEL_BACK);
    CHECK(cf_mod_select(s, -1) == CICFW_SEL_BACK);

    /* Without template capabilities the list and the question use the module list. */
    CHECK(cf_mod_select(s, 4) == CICFW_SEL_STAY);
    n = cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(n == 7 && strcmp(rows[3], "Invertir orden") == 0 && strcmp(rows[6], "\xc2\xab Atr\xc3\xa1s") == 0);
    CHECK(cf_mod_select(s, 3) == CICFW_SEL_STAY);
    cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(strcmp(rows[0], "Elemento 3") == 0);
    CHECK(cf_mod_select(s, 4) == CICFW_SEL_STAY); /* Borrar todo -> question rows */
    n = cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(n == 2 && strcmp(rows[1], "No") == 0);
    CHECK(cf_mod_select(s, 0) == CICFW_SEL_STAY);
    n = cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(n == 4 && strcmp(rows[0], "Invertir orden") == 0);
    CHECK(cf_mod_select(s, 3) == CICFW_SEL_STAY); /* own back row */
    n = cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(n == 7 && strcmp(rows[0], "Contador: 1") == 0);

    /* Reabrir no recarga ni reinicia el estado. */
    CHECK(cf_mod_open("native-demo", "/apps/native-demo/1.0.0", "native_demo.so") == s);
    CHECK(g_loads == 2);

    /* Borrado: sin llamadas; misma versión se reinicia sin recargar. */
    cf_mod_shutdown("native-demo");
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, 112, "p") == 0);
    n = cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(n == 1 && strcmp(rows[0], CF_BACK_TEXT) == 0);
    CHECK(cf_mod_open("native-demo", "/apps/native-demo/1.0.0", "native_demo.so") == s);
    CHECK(g_loads == 2);
    cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(strcmp(rows[0], "Contador: 0") == 0);

    /* Otra versión con la vieja mapeada: reinicio pendiente. */
    cf_mod_shutdown("native-demo");
    CHECK(cf_mod_open("native-demo", "/apps/native-demo/2.0.0", "native_demo.so") == CF_MOD_ERR_RESTART);

    /* ABI incompatible. */
    g_bad_abi = 1;
    CHECK(cf_mod_open("bad", "/apps/bad/1", "b.so") == CF_MOD_ERR_ABI);
    CHECK(cf_mod_event(cf_mod_find("bad"), CICFW_MOD_EV_ACTION, 112, "p") == 0);

    /* SDK3 fields are additive; mutable host caps and stable unversioned data. */
    g_bad_abi=0; g_probe=1;
    env.capabilities=CICFW_HOST_CAP_KEY|CICFW_HOST_CAP_VISIBILITY;
    env.gfx_library="/mnt/hbdebug/cicfw/libcicfw-gfx.so";
    env.request_leave_fullscreen=f_request;
    env.hmi_page=f_page;
    env.hmi_screen=f_screen;
    env.hmi_options=f_options;
    env.hmi_popup=f_popup;
    env.spawn_logged=f_spawn_logged;
    cf_mod_set_env(&env);
    s=cf_mod_open("probe","/apps/probe/1","probe.so");
    CHECK(s>=0 && g_host->struct_size==sizeof *g_host);
    CHECK(cf_mod_data_mask()==CICFW_DATA_SPEED);
    cf_mod_language(s, 0);
    CHECK(!language_calls);
    cf_mod_language(s, 4);
    CHECK(language_calls == 1 && last_language == 4);
    CHECK(cf_mod_open("probe","/apps/probe/1","probe.so") == s);
    cf_mod_language(s, 2);
    CHECK(language_calls == 2 && last_language == 2);
    CHECK(cf_mod_data(-1,231,"p")==1 && data_calls==1);
    CHECK(cf_mod_data(s,231,"p")==1 && data_calls==2);
    CHECK(!cf_mod_data(-1,230,"p") && !cf_mod_data(-1,244,"p"));
    CHECK(data_calls==2);
    CHECK(g_host->capabilities==3u);
    cf_mod_set_capabilities(3u | CICFW_HOST_CAP_HMI_PAGE);
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 8);
    CHECK(cf_mod_rows_for_route(s, rows, CF_ROWS_MAX, 1) == 7);
    CHECK(cf_mod_rows_for_route(s, rows, CF_ROWS_MAX, 0) == 8);
    policy = CICFW_BACK_PROVIDED;
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 7);
    policy = 1;
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 8);
    policy = 0;
    CHECK(cf_mod_select(s, 4) == CICFW_SEL_STAY);
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 4);
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, CICFW_HMI_TOOL3, 0));
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, CICFW_HMI_BUTTON, 0));
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, CICFW_HMI_RADIO, 0));
    CHECK(pages == 4);
    cf_mod_event(s, CICFW_MOD_EV_FOCUS, 1, 0);
    cf_mod_set_capabilities(3u);
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 7);

    /* 0.9.1 templates: list screen, Options and popup. */
    cf_mod_set_capabilities(3u | CICFW_HOST_CAP_HMI_SCREEN | CICFW_HOST_CAP_HMI_OPTIONS |
                            CICFW_HOST_CAP_HMI_POPUP);
    CHECK(g_host->hmi_screen && g_host->hmi_options && g_host->hmi_popup);
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 7);
    CHECK(cf_mod_select(s, 4) == CICFW_SEL_STAY);
    CHECK(screens == 1 && options == 1);
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 4); /* three items + Volver, Options outside */
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, CICFW_HMI_CHECK, 0));
    CHECK(last_checked == 1 && screens == 2);
    cf_mod_rows(s, rows, CF_ROWS_MAX);
    CHECK(strcmp(rows[0], "Elemento 1 - detalle") == 0);
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, CICFW_HMI_OPTION2, 0));
    CHECK(popups == 1);
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 4); /* popup shown: no question rows */
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, CICFW_HMI_POPUP_YES, 0));
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 1); /* empty list: only Volver */
    CHECK(last_option1_hidden);
    cf_mod_event(s, CICFW_MOD_EV_FOCUS, 1, 0);
    CHECK(cf_mod_rows(s, rows, CF_ROWS_MAX) == 7);
    CHECK(cf_mod_select(s, 5) == CICFW_SEL_STAY); /* Restablecer -> popup */
    CHECK(popups == 2);
    CHECK(cf_mod_event(s, CICFW_MOD_EV_ACTION, CICFW_HMI_POPUP_NO, 0));
    CHECK(!cf_mod_event(s, CICFW_MOD_EV_ACTION, CICFW_HMI_POPUP_NO, 0)); /* no question pending */
    CHECK(strcmp(g_host->data_dir,"/mnt/hbdebug/cicfw/data/probe")==0);
    {
        char path[] = "/apps/probe/1/child";
        char *argv[2];
        argv[0] = path;
        argv[1] = NULL;
        CHECK(g_host->spawn_logged && g_host->spawn_logged(g_host->ctx, path, argv) == 42);
    }
    CHECK(strcmp(g_host->gfx_library,env.gfx_library)==0);
    g_host->request_leave_fullscreen(g_host->ctx);
    CHECK(g_requests==1);
    cf_mod_set_capabilities(0);
    CHECK(g_host->capabilities==0);

    cf_mod_shutdown_all();
    /* Bootstrap attach first, capability negotiation second: init must see
     * the negotiated SDK, and repeated open/capability events must not restart. */
    env.capabilities=0;
    env.startup=f_startup;
    cf_mod_set_env(&env);
    CHECK(g_startups==0);
    cf_mod_set_capabilities(3u);
    CHECK(g_startups==1);
    cf_mod_set_capabilities(0u);
    CHECK(g_startups==1 && g_host->capabilities==0u);
    cf_mod_shutdown_all();
    /* Isolated app: nothing is loaded in HmiMain and an update takes over without a restart. */
    {
        int loads = g_loads, a = cf_mod_open_app("iso", "/apps/iso/1", "Isolated", 1, describe);
        CHECK(a >= 0 && g_describes == 1 && g_describe_auto == 1);
        CHECK(cf_mod_open_app("iso", "/apps/iso/1", "Isolated", 0, describe) == a && g_describes == 1);
        CHECK(cf_mod_open_app("iso", "/apps/iso/2", "Isolated", 0, describe) == a && g_describes == 2);
        CHECK(g_loads == loads);
        cf_mod_shutdown_all();
    }
    if (fails)
        return 1;
    printf("test_modules OK\n");
    return 0;
}
