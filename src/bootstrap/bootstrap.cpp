/*
 * Bootstrap CIC en flash (Tarea 1).
 *
 * factory: construye la app nativa y registra handlers para TODOS los IDs reservados
 *   (Abrir + trampolines). El runtime nunca llama a addHandler. Sin HDD ni
 *   updateModel (el adaptador aún no está iniciado).
 * foco:    entrar en el hmiState Apps (evento de foco) hace lo mismo que Abrir.
 * fondo:   un hilo creado en factory espera CF_BG_FIRST_MS y pide con PluginApp::post
 *   (resuelto con dlsym; opcional) una carga sin open en el hilo HMI, para que el
 *   runtime arranque los módulos native con autostart (p.ej. autoconexión de AA).
 *   Reintenta cada CF_BG_RETRY_MS mientras falte el HDD, hasta CF_BG_TRIES veces.
 * Abrir:   loader carga/valida/attach el runtime de HDD y llama open explícito.
 *   Si falla, muestra un texto fijo de fallback en la propia pantalla.
 * trampolín: reenvía (tipo, id, Parcel prestado) al runtime solo si está ATTACHED.
 * destroy: shutdown del runtime (si hubo attach) y destructor nativo.
 *
 * Sin constructores estáticos: el cargador de HmiMain no los ejecuta
 * (todo global aquí es POD inicializado a cero o constante).
 */
#include "cic/cic_plugin_abi.h"
#include "bootstrap/loader.h"
#include "bootstrap/reserved.h"
#include "runtime/input.h"
#include "bootstrap/input_map.h"
#include "bootstrap/input_parcel.h"

#include <pthread.h>
#include <sys/stat.h>
#include <time.h>

extern "C" {
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
int access(const char *, int);
}

/* Deferred descriptor (slot entries only). The installer points the manifest DescFile of an
 * entry other than CF_SETTINGS_NAME at CF_ENTRY_XML_DIR/<name>.xml on the HDD, so flash holds
 * only the manifest. HmiMain calls PluginApp::start() (vtable slot 2, reads DescFile) about 10 s
 * into boot, possibly before the HDD; activate() (slot 4) follows on the HMI thread once the
 * HMI is up. As in the CarPlay plugin (bmw-cic-mmi milestone, CPPlugin.cpp): start() reports
 * success without reading when the file is missing, and the real start()+activate() run on the
 * HMI thread once it exists. The file is watched from then on: apps installed or removed later
 * change the BMW menus without a restart. CFW itself keeps its XML in flash: settings stay reachable without
 * HDD. */
#if defined(CF_ROUTES) && !defined(CF_TARGET)
#define CF_DEFER_XML 1
#ifndef CF_ENTRY_XML_DIR
#define CF_ENTRY_XML_DIR "/mnt/hbdebug/cicfw/entries/"
#endif
#define CF_XML_POLL_MS   1000u
#define CF_VT_WORDS        34u /* offset-to-top, typeinfo, up to 32 primary slots */
#endif

#ifdef CF_ROUTES
#include "bootstrap/routes.h"
#endif
#ifndef CF_RUNTIME_PATH
#define CF_RUNTIME_PATH "/mnt/hbdebug/cicfw/runtime.so"
#endif

static void *op_load(void *, const char *path) { return dlopen(path, 2 /* RTLD_NOW */); }
static void *op_sym(void *, void *lib, const char *name) { return dlsym(lib, name); }

static const CicFwLoaderOps g_ops = { &op_load, &op_sym, 0 };

/* ---- Per-instance state ----
 * Several manifests may name the same .so: HmiMain maps it once and calls cf_create once per
 * manifest (IDEmu 2026-12-21: two manifests, one .so, two PluginApp objects). Every entry
 * therefore owns its loader, route, trampolines and background runnable here. Allocated with
 * the native operator new and never freed: the runtime keeps the context pointer and ELF
 * images are never unloaded. */
struct Inst;

/* Delegate object of each trampoline: never null (Delegate::empty). */
struct Tramp {
    uint32_t kind;
    uint32_t id;
    Inst *inst;
};

/* Fake bmw::Runnable (same as runtime/cic_hmi.c): {vptr}; owner follows the vptr. */
struct Runnable {
    void *vptr;
    Inst *owner;
};

struct Inst {
    bmw::PluginApp *app;
#ifdef CF_DEFER_XML
    unsigned long vt[CF_VT_WORDS]; /* copy of the native vtable with slots 2/4 wrapped */
    unsigned long *native_vt;
    char xml[64];                  /* CF_ENTRY_XML_DIR<name>.xml */
    volatile int hmi_ready;        /* activate() reached */
    volatile int shown;            /* the entry can be opened from the BMW menus */
    volatile int started;          /* real start() done: DescFile was read */
    volatile int menu_posted;
    Runnable menu_rn;
#endif
    CicFwLoader loader;
#ifdef CF_ROUTES
    CfRoute route;
    char slot[16];
#endif
    Tramp tramps[CF_ACTION_COUNT + CF_DATA_COUNT];
    Runnable runnable;
    unsigned bg_tries;
};

#define CF_MAX_INST 32u
static Inst *g_insts[CF_MAX_INST]; /* app -> instance for cf_destroy */
static uint32_t g_input_caps;      /* same symbols for every instance */

static Inst *inst_of(void *app)
{
    unsigned i;
    for (i = 0; i < CF_MAX_INST; ++i)
        if (g_insts[i] && g_insts[i]->app == app)
            return g_insts[i];
    return 0;
}

static void input_capabilities(Inst *in)
{
    unsigned caps = g_input_caps;
#ifdef CF_ROUTES
    if (in->route.hmi)
        caps |= CF_CAP_HMI_THREAD;
#endif
    cicfw_loader_dispatch(&in->loader, CICFW_EV_CAPABILITIES, caps, 0);
}

#ifdef CF_ROUTES
/* HmiMain creates plugins on its HMI thread; later calls arrive on another one. Its
 * CHmiProcUnit is only found from that thread, so it is taken here, on known builds. */
static void *hmi_thread()
{
    static const unsigned long known[][2] = { /* vtable of CHmiApplicationManager + 8, getter */
        {0x091e1320UL, 0x08d5c528UL}, {0x091e01b4UL, 0x08d5b544UL}, {0x091e1afcUL, 0x08d5c930UL}
    };
    unsigned long vt = (unsigned long)dlsym(dlopen(0, 2), "_ZTV22CHmiApplicationManager") + 8UL;
    for (unsigned i = 0; i < 3u; ++i)
        if (known[i][0] == vt)
            return ((void *(*)())known[i][1])();
    return 0;
}
#endif

static const char *fallback_text(CicFwStatus rc)
{
    switch (rc) {
    case CICFW_UNAVAILABLE:  return "Runtime unavailable on HDD";
    case CICFW_INCOMPATIBLE: return "Incompatible runtime: restart after updating";
    case CICFW_INVALID:      return "Invalid runtime: restart after updating";
    default:                 return "Runtime startup failed";
    }
}

typedef void (*ActivateData)(bmw::PluginApp *, unsigned, bool);
static ActivateData activate_data;
static bool on_open(void *obj, const bmw::Parcel &)
{
    Inst *in = static_cast<Inst *>(obj);
    CicFwStatus rc = cicfw_loader_open(&in->loader, CF_RUNTIME_PATH);
    if (rc == CICFW_OK) {
        input_capabilities(in);
        if (activate_data) activate_data(in->app, 238u, true);
    }
#ifdef CF_ROUTES
    if (rc != CICFW_OK)
        in->app->updateModel(CF_MODEL_STATUS, fallback_text(rc));
#else
    if (rc == CICFW_OK)
        in->app->updateModel(CF_MODEL_STATUS, "Runtime cargado");
    else if (in->loader.state != CICFW_LOADER_ATTACHED)
        in->app->updateModel(CF_MODEL_STATUS, fallback_text(rc));
#endif
    return true;
}

/* ---- Background load ---- */
#define CF_BG_FIRST_MS 10000u
#define CF_BG_RETRY_MS  5000u
#define CF_BG_TRIES       36u /* 10 s + 36 x 5 s = 3 min at most */

typedef void (*PostFn)(bmw::PluginApp *, void *runnable, unsigned ms);
static const char kPost[] = "_ZN3bmw9PluginApp4postEPNS_8RunnableEj";
static PostFn g_post;
/* vtable {0, 0, D1, D0, run}, empty destructors; filled at run time (no static ctors). */
static void *g_rn_vtable[5];

static void bg_dtor(void *) {}
static void bg_run(void *self)
{
    Inst *in = static_cast<Runnable *>(self)->owner;
    CicFwStatus rc = cicfw_loader_attach(&in->loader, CF_RUNTIME_PATH);
    if (rc == CICFW_OK) input_capabilities(in);
    if (rc == CICFW_UNAVAILABLE && in->loader.state == CICFW_LOADER_EMPTY &&
        in->bg_tries < CF_BG_TRIES) {
        ++in->bg_tries;
        g_post(in->app, &in->runnable, CF_BG_RETRY_MS); /* already on the HMI thread */
    }
}

static void *bg_thread(void *arg)
{
    Inst *in = static_cast<Inst *>(arg);
    struct timespec t;
    t.tv_sec = CF_BG_FIRST_MS / 1000u;
    t.tv_nsec = 0;
    nanosleep(&t, 0); /* the HMI adapter is started by now */
    if (in->loader.state == CICFW_LOADER_EMPTY)
        g_post(in->app, &in->runnable, 0);
    return 0;
}

static void start_background(Inst *in)
{
    void *self = dlopen(0, 2);
    void *sym = self ? dlsym(self, kPost) : 0;
    pthread_t tid;
    if (!sym)
        return; /* no post: load only when the entry opens */
    __builtin_memcpy(&g_post, &sym, sizeof g_post);
    g_rn_vtable[2] = (void *)&bg_dtor;
    g_rn_vtable[3] = (void *)&bg_dtor;
    g_rn_vtable[4] = (void *)&bg_run;
    in->runnable.vptr = &g_rn_vtable[2];
    in->runnable.owner = in;
    if (pthread_create(&tid, 0, &bg_thread, in) == 0)
        pthread_detach(tid);
}

static bool on_tramp(void *obj, const bmw::Parcel &p)
{
    const Tramp *t = static_cast<const Tramp *>(obj);
    return cicfw_loader_dispatch(&t->inst->loader, t->kind, t->id, &p) != 0;
}

/* Private native Map ABI: non-mutating lookup, node+12 holds Variant pointer.
 * Types 16/19 and data+4 are verified in the CIC factory TerminalUI consumer.
 * Resolve optionally: B0909, B1003 and B1009 (C13) libraries do not export addHandlerWithMap;
 * there the same events come through the Parcel handlers (register_parcel_input). */
typedef bool (*MapStub)(void *,const void *);
struct MapHandler { void *object; MapStub stub; };
typedef void (*AddMap)(void *,unsigned,const MapHandler &);
typedef void (*AddMapEvent)(void *,unsigned,unsigned,const MapHandler &);
static CfInputMapOps g_input_ops;
static bool on_key_map(void *obj,const void *map)
{
    Inst *in = static_cast<Inst *>(obj);
    CicFwKeyEventV1 event;
    if (!cf_input_map_key(&g_input_ops,map,&event)) return false;
    return cicfw_loader_dispatch(&in->loader,CICFW_EV_KEY,event.key,&event)!=0;
}
static bool on_focus_map(void *obj,const void *map)
{
    Inst *in = static_cast<Inst *>(obj);
    unsigned visible;
    if (!cf_input_map_focus(&g_input_ops,map,&visible)) return false;
    return cicfw_loader_dispatch(&in->loader,CICFW_EV_VISIBILITY,visible,0)!=0;
}
/* Page visibility (event 11, field 23). Only "visible" is forwarded: it recovers the overlay
 * when the focus event never comes back (phone call, B1107), while a hidden notice may
 * precede the real focus loss and must not close the overlay by itself. */
static bool on_visible_map(void *obj,const void *map)
{
    Inst *in = static_cast<Inst *>(obj);
    unsigned visible;
    if (!cf_input_map_visible(&g_input_ops,map,&visible) || !visible) return false;
    return cicfw_loader_dispatch(&in->loader,CICFW_EV_VISIBILITY,1,0)!=0;
}
/* The flash XML carries the page, list screen, options and popup states. */
#define CF_INPUT_CAPS (CICFW_HOST_CAP_KEY|CICFW_HOST_CAP_VISIBILITY|CICFW_HOST_CAP_HMI_PAGE|\
    CICFW_HOST_CAP_HMI_SCREEN|CICFW_HOST_CAP_HMI_OPTIONS|CICFW_HOST_CAP_HMI_POPUP)

/* Parcel::size / getRawData: the shared read cursor is not moved. */
typedef unsigned (*ParcelSize)(const bmw::Parcel *);
typedef const unsigned char *(*ParcelRaw)(const bmw::Parcel *);
static ParcelSize g_parcel_size;
static ParcelRaw g_parcel_raw;
static int g_parcel_input;         /* CF_ACTION_TERMINAL belongs to on_key_parcel */
static bool on_key_parcel(void *obj,const bmw::Parcel &p)
{
    Inst *in = static_cast<Inst *>(obj);
    CicFwKeyEventV1 event;
    int32_t r;
    int kind = cf_input_parcel_key(g_parcel_raw(&p),g_parcel_size(&p),CF_ACTION_TERMINAL,&event);
    if (kind==CF_PARCEL_NONE) return false;
    r=cicfw_loader_dispatch(&in->loader,CICFW_EV_KEY,event.key,&event);
    if (kind==CF_PARCEL_PRESS) {
        event.pressed=0;
        r|=cicfw_loader_dispatch(&in->loader,CICFW_EV_KEY,event.key,&event);
    }
    return r!=0;
}
static bool on_focus_parcel(void *obj,const bmw::Parcel &p)
{
    Inst *in = static_cast<Inst *>(obj);
    unsigned visible;
    if (!cf_input_parcel_flag(g_parcel_raw(&p),g_parcel_size(&p),CF_EVENT_FOCUS,&visible)) return false;
    return cicfw_loader_dispatch(&in->loader,CICFW_EV_VISIBILITY,visible,0)!=0;
}
static bool on_visible_parcel(void *obj,const bmw::Parcel &p) /* only "visible", as on_visible_map */
{
    Inst *in = static_cast<Inst *>(obj);
    unsigned visible;
    if (!cf_input_parcel_flag(g_parcel_raw(&p),g_parcel_size(&p),CF_EVENT_VISIBLE,&visible) || !visible)
        return false;
    return cicfw_loader_dispatch(&in->loader,CICFW_EV_VISIBILITY,1,0)!=0;
}
static void register_parcel_input(Inst *in,void *self)
{
    static const unsigned states[]={CF_STATE_TERMINAL,CF_STATE_NATIVE,CF_STATE_SCREEN};
    void *lib=self,*s=0,*d=0;
    unsigned i;
    CicHandler h;
    for (i=0;i<2 && !(s && d);++i) {
        if (i) lib=dlopen("libCoreFramework.A.so",2);
        if (!lib) return;
        s=dlsym(lib,"_ZNK3bmw6Parcel4sizeEv");
        d=dlsym(lib,"_ZNK3bmw6Parcel10getRawDataEv");
    }
    if (!s || !d) return;
    __builtin_memcpy(&g_parcel_size,&s,sizeof g_parcel_size);
    __builtin_memcpy(&g_parcel_raw,&d,sizeof g_parcel_raw);
    h.object=in; h.stub=&on_key_parcel; in->app->addHandler(CF_ACTION_TERMINAL,h);
    for (i=0;i<sizeof states/sizeof states[0];++i) {
        h.stub=&on_focus_parcel; in->app->addHandler(states[i],CF_EVENT_FOCUS,h);
        h.stub=&on_visible_parcel; in->app->addHandler(states[i],CF_EVENT_VISIBLE,h);
    }
    g_parcel_input=1;
    g_input_caps=CF_INPUT_CAPS;
}
static void register_input(Inst *in)
{
    void *self=dlopen(0,2),*a,*b,*l,*t;
    AddMap add;
    AddMapEvent focus;
    MapHandler h;
    if (!self) return;
    a=dlsym(self,"_ZN3bmw9PluginApp17addHandlerWithMapEjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE");
    b=dlsym(self,"_ZN3bmw9PluginApp17addHandlerWithMapEjjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE");
    l=dlsym(self,"_ZNK3bmw3MapIjNS_7VariantEE10getAssocAtERKjRj");
    t=dlsym(self,"_ZNK3bmw7Variant4typeEv");
    if (!a || !b) { register_parcel_input(in,self); return; }
    if (!l || !t) return;
    __builtin_memcpy(&add,&a,sizeof add); __builtin_memcpy(&focus,&b,sizeof focus);
    __builtin_memcpy(&g_input_ops.lookup,&l,sizeof g_input_ops.lookup);
    __builtin_memcpy(&g_input_ops.type,&t,sizeof g_input_ops.type);
    h.object=in; h.stub=on_key_map; add(in->app,CF_ACTION_TERMINAL,h);
    h.stub=on_focus_map; focus(in->app,CF_STATE_TERMINAL,CF_EVENT_FOCUS,h);
    focus(in->app,CF_STATE_NATIVE,CF_EVENT_FOCUS,h);
    focus(in->app,CF_STATE_SCREEN,CF_EVENT_FOCUS,h);
    h.stub=on_visible_map; focus(in->app,CF_STATE_TERMINAL,CF_EVENT_VISIBLE,h);
    focus(in->app,CF_STATE_NATIVE,CF_EVENT_VISIBLE,h);
    focus(in->app,CF_STATE_SCREEN,CF_EVENT_VISIBLE,h);
    g_input_caps=CF_INPUT_CAPS;
}

/* addDataUpdateHandler is not in every profile: optional through dlsym. */
typedef void (*AddDataUpdateHandler)(bmw::PluginApp *, unsigned, const CicHandler &);
static const char kAddDataUpdate[] =
    "_ZN3bmw9PluginApp20addDataUpdateHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE";

static void register_trampolines(Inst *in)
{
    CicHandler h;
    unsigned i;
    h.stub = &on_tramp;
    for (i = 0; i < CF_ACTION_COUNT; ++i) {
        if (g_parcel_input && CF_ACTION_FIRST + i == CF_ACTION_TERMINAL)
            continue; /* keys: on_key_parcel */
        in->tramps[i].kind = CICFW_EV_ACTION;
        in->tramps[i].id = CF_ACTION_FIRST + i;
        in->tramps[i].inst = in;
        h.object = &in->tramps[i];
        in->app->addHandler(CF_ACTION_FIRST + i, h);
    }
    void *self = dlopen(0, 2);
    void *sym = self ? dlsym(self, kAddDataUpdate) : 0;
    if (!sym)
        return;
    void *activate = dlsym(self, "_ZN3bmw9PluginApp18activateDataUpdateEjb");
    __builtin_memcpy(&activate_data, &activate, sizeof activate_data);
    AddDataUpdateHandler add;
    __builtin_memcpy(&add, &sym, sizeof add); /* gcc 3.3 forbids the direct cast */
    for (i = 0; i < CF_DATA_COUNT; ++i) {
        Tramp *t = &in->tramps[CF_ACTION_COUNT + i];
        t->kind = CICFW_EV_DATA_UPDATE;
        t->id = CF_DATA_FIRST + i;
        t->inst = in;
        h.object = t;
        add(in->app, CF_DATA_FIRST + i, h);
    }
}

#ifdef CF_DEFER_XML
typedef bool (*AppBoolFn)(bmw::PluginApp *);
static AppBoolFn g_real_start, g_real_activate, g_real_deactivate; /* same class for every entry */
static void *g_menu_vtable[5];
static int g_menu_thread;
#ifdef CF_DEFER_DEBUG
extern "C" int open(const char *, int, ...);
extern "C" int write(int, const void *, unsigned);
extern "C" int close(int);
static void dlog(const char *what, const char *name)
{
    int f = open("/tmp/cfw-defer.log", 0x0001 | 0x0100 | 0x0008 /* WRONLY|CREAT|APPEND */, 0644);
    unsigned n;
    if (f < 0) return;
    for (n = 0; what[n]; ++n) {}
    write(f, what, n);
    write(f, " ", 1);
    for (n = 0; name[n]; ++n) {}
    write(f, name, n);
    write(f, "\n", 1);
    close(f);
}
#else
#define dlog(a, b) ((void)0)
#endif

static int xml_there(const Inst *in)
{
    struct stat st;
    return stat(in->xml, &st) == 0;
}

/* HMI thread. Shows the BMW entry when its XML appears and disables it when the XML goes away.
 * HmiMain keeps the title and the section it read first until it starts again, and stop() would
 * drop the handlers: an app that comes back only needs activate(). */
static void menu_sync(Inst *in)
{
    int there = xml_there(in);
    if (there == in->shown) return;
    in->shown = there;
    if (!there) {
        g_real_deactivate(in->app);
    } else if (in->started || (in->started = g_real_start(in->app))) {
        /* start() true means DescFile was read; some builds return false from activate() even
         * when the menu integrated (CarPlay notes on B0909/B1009), so its result is ignored. */
        g_real_activate(in->app);
    }
    dlog(there ? in->started ? "shown" : "start failed" : "disabled", in->xml);
}

static void menu_run(void *self)
{
    Inst *in = static_cast<Runnable *>(self)->owner;
    in->menu_posted = 0;
    menu_sync(in);
}

static bool wrapped_start(bmw::PluginApp *app)
{
    Inst *in = inst_of(app);
    if (!in) return false;
    in->shown = xml_there(in);
    /* No file yet: lets ManagedPluginApp go on; the real start comes in menu_sync. */
    return in->shown ? (in->started = g_real_start(app)) : true;
}

static bool wrapped_activate(bmw::PluginApp *app)
{
    Inst *in = inst_of(app);
    bool done = true;
    if (!in) return false;
    *reinterpret_cast<unsigned long **>(app) = in->native_vt;
    if (in->shown) done = g_real_activate(app);
    in->hmi_ready = 1;
    return done;
}

/* One thread for all the entries, for as long as HmiMain lives: apps come and go at any time. */
static void *menu_thread(void *)
{
    struct timespec t;
    t.tv_sec = CF_XML_POLL_MS / 1000u;
    t.tv_nsec = (CF_XML_POLL_MS % 1000u) * 1000000L;
    for (;;) {
        Inst *poster = 0;
        unsigned i;
        nanosleep(&t, 0);
        /* PluginApp::post of an entry whose real start() has not run is never executed
         * (IDEmu 2026-12-21), so post through CFW, which is always started. */
        for (i = 0; i < CF_MAX_INST; ++i)
            if (g_insts[i] && !g_insts[i]->native_vt) poster = g_insts[i];
        for (i = 0; i < CF_MAX_INST; ++i) {
            Inst *in = g_insts[i];
            if (!in || !in->hmi_ready) continue;
            if (in->menu_posted) {
                if (++in->menu_posted < 15) continue; /* a post that never ran: try again */
                in->menu_posted = 0;
            }
            if (xml_there(in) == in->shown) continue;
            if (g_post && poster) {
                in->menu_posted = 1;
                g_post(poster->app, &in->menu_rn, 0);
            } else if (!in->started) {
                /* As the CarPlay shim does on builds whose integrator marshals the call itself.
                 * An entry already on the menus is only touched from the HMI thread. */
                menu_sync(in);
            }
        }
    }
    return 0;
}

/* Wrap start/activate of this entry; 0 leaves the native vtable untouched. */
static int defer_install(Inst *in, const char *name)
{
    static const char dir[] = CF_ENTRY_XML_DIR;
    unsigned long *orig = *reinterpret_cast<unsigned long **>(in->app);
    unsigned i, n;
    pthread_t tid;
    if (!orig || !orig[2] || !orig[4] || !orig[5]) return 0;
    {   /* entries installed before 0.9 keep their XML in flash next to the manifest */
        static const char ro[] = "/usr/Hmi/data/ro/Plugins/";
        char flash[96];
        for (n = 0; ro[n]; ++n) flash[n] = ro[n];
        for (i = 0; name[i] && n < sizeof flash - 40; ++i) flash[n++] = name[i];
        flash[n++] = '/';
        for (i = 0; name[i] && n < sizeof flash - 6; ++i) flash[n++] = name[i];
        flash[n++] = '.'; flash[n++] = 'x'; flash[n++] = 'm'; flash[n++] = 'l'; flash[n] = 0;
        if (access(flash, 0) == 0) return 0;
    }
    for (n = 0; dir[n] && n < sizeof in->xml - 1; ++n) in->xml[n] = dir[n];
    for (i = 0; name[i] && n < sizeof in->xml - 5; ++i) in->xml[n++] = name[i];
    if (name[i]) return 0; /* name too long for the path: keep the native start */
    in->xml[n++] = '.'; in->xml[n++] = 'x'; in->xml[n++] = 'm'; in->xml[n++] = 'l'; in->xml[n] = 0;
    in->native_vt = orig;
    g_real_start = reinterpret_cast<AppBoolFn>(orig[2]);
    g_real_activate = reinterpret_cast<AppBoolFn>(orig[4]);
    g_real_deactivate = reinterpret_cast<AppBoolFn>(orig[5]);
    in->vt[0] = orig[-2];
    in->vt[1] = orig[-1];
    for (i = 0; i < CF_VT_WORDS - 2; ++i) {
        in->vt[2 + i] = orig[i];
        if (i >= 6 && orig[i] == (unsigned long)(-4L)) break; /* next sub-vtable */
    }
    in->vt[2 + 2] = reinterpret_cast<unsigned long>(&wrapped_start);
    in->vt[2 + 4] = reinterpret_cast<unsigned long>(&wrapped_activate);
    *reinterpret_cast<unsigned long **>(in->app) = &in->vt[2];
    if (!g_post) {
        void *self = dlopen(0, 2);
        void *sym = self ? dlsym(self, kPost) : 0;
        if (sym) __builtin_memcpy(&g_post, &sym, sizeof g_post);
    }
    g_menu_vtable[2] = (void *)&bg_dtor;
    g_menu_vtable[3] = (void *)&bg_dtor;
    g_menu_vtable[4] = (void *)&menu_run;
    in->menu_rn.vptr = &g_menu_vtable[2];
    in->menu_rn.owner = in;
    if (!g_menu_thread && pthread_create(&tid, 0, &menu_thread, 0) == 0) {
        g_menu_thread = 1;
        pthread_detach(tid);
    }
    dlog("defer_install", in->xml);
    return 1;
}
#endif

#ifdef CF_ROUTES
/* Route target. CF_TARGET pins one (legacy CFW.so build). Otherwise the manifest name decides,
 * so one binary serves every entry: CF_SETTINGS_NAME is package management (@settings), any
 * other name is a slot that routes.ini on the HDD maps to a plugin ID. */
#ifndef CF_SETTINGS_NAME
#define CF_SETTINGS_NAME "CFW"
#endif
static void route_target(Inst *in, const char *name)
{
    static const char settings[] = "@settings";
    static const char own[] = CF_SETTINGS_NAME;
    unsigned i;
#ifdef CF_TARGET
    (void)name;
    for (i = 0; CF_TARGET[i] && i < sizeof in->slot - 1; ++i)
        in->slot[i] = CF_TARGET[i];
    in->slot[i] = 0;
    return;
#endif
    for (i = 0; own[i] && name[i] == own[i]; ++i) {}
    const char *src = (!own[i] && !name[i]) ? settings : name;
    for (i = 0; src[i] && i < sizeof in->slot - 1; ++i)
        in->slot[i] = src[i];
    in->slot[i] = 0;
}
#endif

extern "C" void *cf_create(bmw::IDispatcher &dispatcher, const char *name,
                           const bmw::Bundle &dependencies, const bmw::Bundle &parameters)
{
    unsigned i;
    if (!name || !*name)
        return 0;
    for (i = 0; i < CF_MAX_INST && g_insts[i]; ++i) {}
    if (i == CF_MAX_INST)
        return 0; /* entry table full: the manifest is ignored, HmiMain keeps running */
    Inst *in = static_cast<Inst *>(::operator new(sizeof(Inst)));
    if (!in)
        return 0;
    __builtin_memset(in, 0, sizeof *in);
    bmw::PluginApp *app = new bmw::PluginApp(dispatcher, bmw::BasicString<char>(name),
                                             dependencies, parameters);
    if (!app)
        return 0; /* in is leaked: allocation already failed, nothing else to undo */
    in->app = app;
    g_insts[i] = in;
#ifdef CF_ROUTES
    route_target(in, name);
    in->route.magic = CF_ROUTE_MAGIC;
    in->route.app = app;
    in->route.target = in->slot;
    in->route.hmi = hmi_thread();
    cicfw_loader_init(&in->loader, &g_ops, &in->route, app, CICFW_CAP_NONE);
#else
    cicfw_loader_init(&in->loader, &g_ops, &in->loader, app, CICFW_CAP_NONE);
#endif
    CicHandler h;
    h.object = in;
    h.stub = &on_open;
    app->addHandler(CF_ACTION_OPEN, h);
    app->addHandler(CF_STATE_APPS, CF_EVENT_FOCUS, h);
    register_input(in); /* first: it may take CF_ACTION_TERMINAL */
    register_trampolines(in);
#ifdef CF_DEFER_XML
    if (in->slot[0] != '@')
        defer_install(in, name);
#endif
#ifdef CF_ROUTES
    if (in->slot[0] == '@')
#endif
    start_background(in);
    return app;
}

extern "C" void cf_destroy(void *app)
{
    unsigned i;
    if (!app)
        return;
    Inst *in = inst_of(app);
    if (in) {
        cicfw_loader_shutdown(&in->loader);
        for (i = 0; i < CF_MAX_INST; ++i)
            if (g_insts[i] == in)
                g_insts[i] = 0;
    }
    typedef void (*DeletingDestructor)(void *);
    DeletingDestructor *vt = *reinterpret_cast<DeletingDestructor **>(app);
    vt[1](app); /* native deleting destructor: framework allocator */
}

extern "C" {
CicPluginAppInfo pluginAppInfo = { { 0, 0, 0 }, &cf_create, &cf_destroy };
}
