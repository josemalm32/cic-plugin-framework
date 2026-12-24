#include "runtime/cic_hmi.h"

void *dlopen(const char *, int);
void *dlsym(void *, const char *);

typedef void *(*FnNew)(unsigned);
typedef void *(*FnMapCtor)(void *, int);
typedef void **(*FnMapIdx)(void *, const unsigned *);
typedef void (*FnMapClear)(void *);
typedef void *(*FnWStrCtor)(void *, const unsigned short *);
typedef void (*FnWStrDtor)(void *);
typedef void *(*FnTableCtor)(void *, void *, unsigned);
typedef void (*FnUpdTable)(void *, unsigned, const void *);
typedef void (*FnUpdWStr)(void *, unsigned, const void *);
typedef void (*FnTrigger)(void *, unsigned);
typedef void (*FnPost)(void *, void *, unsigned);
typedef unsigned (*FnParcelSize)(const void *);
typedef unsigned char *(*FnParcelAt)(void *, unsigned);

static struct {
    void *app;
    int ready;
    void (*activate)(void *, unsigned, unsigned char);
    unsigned subscribed;
    FnNew nw;
    FnMapCtor map_ctor;
    FnMapIdx map_idx;
    FnMapClear map_clear;
    FnWStrCtor wstr;
    FnWStrDtor wstr_dtor;
    FnTableCtor table_ctor;
    FnUpdTable upd_table;
    FnUpdWStr upd_wstr;
    void (*upd_bool)(void *, unsigned, unsigned char);
    FnTrigger trigger;
    FnPost post;
    FnParcelSize psize;
    FnParcelAt pat;
    int (*u32)(const void *, unsigned *);
    char *vt_wstr;
    char *vt_image;
    void *(*image)(void *, unsigned); /* bmw::PreinstImageID */
    void *(*parcel_bool)(void *, unsigned char);
    void (*parcel_dtor)(void *);
    void (*set_prop)(void *, unsigned, unsigned, const void *);
} H;

/*
 * Doble búfer: no se sabe si HmiMain copia la tabla en updateModel. Se conserva
 * intacta la última enviada y se vacía la anterior antes de reutilizarla.
 */
static unsigned g_map[2][2][6]; /* per column a Map<unsigned,Variant> by row, 24 B, contiguous */
static unsigned g_table[2][4]; /* DataTableBase: 8 B */
static int g_map_ready[2];
static int g_cur;

unsigned cf_utf8_to_utf16(const char *s, unsigned short *out, unsigned cap)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned n = 0;
    while (*p && n + 1 < cap) {
        unsigned c = *p++;
        if (c >= 0x80) {
            if ((c & 0xe0) == 0xc0 && (p[0] & 0xc0) == 0x80) {
                c = ((c & 0x1f) << 6) | (p[0] & 0x3f);
                p += 1;
            } else if ((c & 0xf0) == 0xe0 && (p[0] & 0xc0) == 0x80 && (p[1] & 0xc0) == 0x80) {
                c = ((c & 0x0f) << 12) | ((p[0] & 0x3fu) << 6) | (p[1] & 0x3f);
                p += 2;
            } else {
                c = '?';
            }
        }
        out[n++] = (unsigned short)c;
    }
    out[n] = 0;
    return n;
}

#ifdef CF_ROUTES
void cf_hmi_bind(void *app)
{
    if (H.app != app) H.subscribed = 0;
    H.app = app;
    H.ready = app != 0;
}
#endif

int cf_hmi_init(void *native_app)
{
    void *self = dlopen(0, 2);
    H.app = native_app;
    H.ready = 0;
    if (!self || !native_app)
        return -1;
    H.subscribed = 0;
    H.activate = (void (*)(void *, unsigned, unsigned char))dlsym(self, "_ZN3bmw9PluginApp18activateDataUpdateEjb");
    H.nw = (FnNew)dlsym(self, "_Znwj");
    H.map_ctor = (FnMapCtor)dlsym(self, "_ZN3bmw3MapIjNS_7VariantEEC1Ei");
    H.map_idx = (FnMapIdx)dlsym(self, "_ZN3bmw3MapIjNS_7VariantEEixERKj");
    H.map_clear = (FnMapClear)dlsym(self, "_ZN3bmw3MapIjNS_7VariantEE9removeAllEv");
    H.wstr = (FnWStrCtor)dlsym(self, "_ZN3bmw11BasicStringItEC1EPKt");
    H.wstr_dtor = (FnWStrDtor)dlsym(self, "_ZN3bmw11BasicStringItED1Ev");
    H.table_ctor = (FnTableCtor)dlsym(self, "_ZN3bmw13DataTableBaseC1EPNS_3MapIjNS_7VariantEEEj");
    if (!H.table_ctor)
        H.table_ctor = (FnTableCtor)dlsym(self, "_ZN3bmw13DataTableBaseC2EPNS_3MapIjNS_7VariantEEEj");
    H.upd_table = (FnUpdTable)dlsym(self, "_ZN3bmw9PluginApp11updateModelEjRKNS_13DataTableBaseE");
    H.upd_bool = (void (*)(void *, unsigned, unsigned char))dlsym(self, "_ZN3bmw9PluginApp11updateModelEjb");
    H.upd_wstr = (FnUpdWStr)dlsym(self, "_ZN3bmw9PluginApp11updateModelEjRKNS_11BasicStringItEE");
    H.trigger = (FnTrigger)dlsym(self, "_ZN3bmw9PluginApp12triggerEventEj");
    H.post = (FnPost)dlsym(self, "_ZN3bmw9PluginApp4postEPNS_8RunnableEj"); /* opcional */
    H.psize = (FnParcelSize)dlsym(self, "_ZNK3bmw6Parcel4sizeEv");
    H.pat = (FnParcelAt)dlsym(self, "_ZN3bmw6ParcelixEj");
    H.u32 = (int (*)(const void *, unsigned *))dlsym(self, "_ZNK3bmw6Parcel10readUInt32ERj"); /* opcional */
    /* Opcionales: ocultar componentes (propiedad RHMI 3, probado en coche por AAPlugin). */
    H.parcel_bool = (void *(*)(void *, unsigned char))dlsym(self, "_ZN3bmw6ParcelC1Eb");
    H.parcel_dtor = (void (*)(void *))dlsym(self, "_ZN3bmw6ParcelD1Ev");
    H.set_prop = (void (*)(void *, unsigned, unsigned, const void *))dlsym(self,
        "_ZN3bmw9PluginApp11setPropertyEjjRKNS_6ParcelE");
    H.vt_wstr = (char *)dlsym(self, "_ZTVN3bmw7Variant15ObjectContainerINS_11BasicStringItEEEE");
    /* Optional: images in list cells. */
    H.vt_image = (char *)dlsym(self, "_ZTVN3bmw7Variant15ObjectContainerINS_14PreinstImageIDEEE");
    H.image = (void *(*)(void *, unsigned))dlsym(self, "_ZN3bmw14PreinstImageIDC1Ej");
    if (!H.nw || !H.map_ctor || !H.map_idx || !H.map_clear || !H.wstr || !H.wstr_dtor ||
        !H.table_ctor || !H.upd_table || !H.upd_wstr || !H.trigger || !H.psize ||
        !H.pat || !H.vt_wstr)
        return -1;
    H.ready = 1;
    return 0;
}

int cf_hmi_has_marks(void)
{
    return H.ready && H.vt_image && H.image;
}

/* A Variant is a pointer to its container; cells are new after map_clear. */
static int put_cell(unsigned *map, unsigned row, void **cont)
{
    void **cell;
    if (!cont) return -1;
    cell = H.map_idx(map, &row);
    *cell = cont;
    return 0;
}

static int put_text(unsigned *map, unsigned row, const char *text)
{
    unsigned short w[CF_ROW_MAX];
    void **cont = (void **)H.nw(8); /* SH4: vptr en +0, BasicString en +4 */
    if (!cont) return -1;
    cf_utf8_to_utf16(text, w, CF_ROW_MAX);
    cont[0] = H.vt_wstr + 8;
    H.wstr(&cont[1], w);
    return put_cell(map, row, cont);
}

int cf_hmi_set_rows(unsigned model, char rows[][CF_ROW_MAX], const unsigned char *marks, int n)
{
    static const unsigned image[] = {0, 57032u, 57033u, 57031u}; /* CF_MARK_*: docs/research/iconos.csv */
    unsigned columns = marks && cf_hmi_has_marks() ? 2u : 1u;
    int b, r;
    if (!H.ready || n <= 0)
        return -1;
    b = g_cur ^ 1;
    if (!g_map_ready[b]) {
        H.map_ctor(g_map[b][0], 10);
        H.map_ctor(g_map[b][1], 10);
        g_map_ready[b] = 1;
    } else {
        H.map_clear(g_map[b][0]); /* borra Variants: delete del contenedor y su texto */
        H.map_clear(g_map[b][1]);
    }
    for (r = 0; r < n; ++r) {
        if (columns == 2u) {
            if (marks[r]) {
                void **cont = (void **)H.nw(12); /* vptr, id, kind: as clone() of the firmware */
                if (!cont) return -1;
                cont[0] = H.vt_image + 8;
                H.image(&cont[1], image[marks[r]]);
                if (put_cell(g_map[b][0], (unsigned)r, cont)) return -1;
            } else if (put_text(g_map[b][0], (unsigned)r, "")) return -1;
        }
        if (put_text(g_map[b][columns - 1u], (unsigned)r, rows[r])) return -1;
    }
    H.table_ctor(g_table[b], g_map[b][0], columns);
    H.upd_table(H.app, model, g_table[b]);
    g_cur = b;
    return 0;
}

int cf_hmi_set_bool(unsigned model, int value)
{
    if (!H.ready || !H.upd_bool)
        return -1;
    H.upd_bool(H.app, model, value != 0);
    return 0;
}

int cf_hmi_set_visible(unsigned component, int visible)
{
    unsigned parcel[16]; /* bmw::Parcel ~20 B */
    if (!H.ready || !H.parcel_bool || !H.parcel_dtor || !H.set_prop)
        return -1;
    H.parcel_bool(parcel, visible != 0);
    H.set_prop(H.app, component, 3u, parcel);
    H.parcel_dtor(parcel);
    return 0;
}

void cf_hmi_set_text(unsigned model, const char *utf8)
{
    unsigned short w[96];
    unsigned s[4];
    if (!H.ready)
        return;
    cf_utf8_to_utf16(utf8, w, 96);
    H.wstr(s, w);
    H.upd_wstr(H.app, model, s);
    H.wstr_dtor(s);
}

/*
 * bmw::Runnable = {vptr}; vtable {offset, typeinfo, D1, D0, run} (libAppFramework
 * 0x10764, 20 B; ctor 0xd9e8 solo escribe el vptr). Objeto estático con
 * destructores vacíos: si el framework lo destruye tras run() no libera memoria.
 */
static void rn_dtor(void *self) { (void)self; }

/* Varios temporizadores a la vez: un Runnable falso por hueco. run() recibe el
 * objeto, así se sabe qué hueco se dispara. */
#define CF_POST_SLOTS 4
static void (*g_post_fn[CF_POST_SLOTS])(void);
static void *g_rn_object[CF_POST_SLOTS][1];
static void *g_rn_vtable[5];

static void rn_run(void *self)
{
    int i;
    for (i = 0; i < CF_POST_SLOTS; ++i)
        if (self == (void *)g_rn_object[i]) {
            void (*fn)(void) = g_post_fn[i];
            g_post_fn[i] = 0;
            if (fn)
                fn();
            return;
        }
}

int cf_hmi_post(void (*fn)(void), unsigned ms)
{
    int i;
    if (!H.ready || !H.post || !fn)
        return -1;
    for (i = 0; i < CF_POST_SLOTS; ++i)
        if (g_post_fn[i] == fn)
            return -1; /* ya pendiente */
    for (i = 0; i < CF_POST_SLOTS; ++i)
        if (!g_post_fn[i])
            break;
    if (i == CF_POST_SLOTS)
        return -1;
    g_rn_vtable[2] = (void *)rn_dtor;
    g_rn_vtable[3] = (void *)rn_dtor;
    g_rn_vtable[4] = (void *)rn_run;
    g_rn_object[i][0] = &g_rn_vtable[2];
    g_post_fn[i] = fn;
    H.post(H.app, g_rn_object[i], ms);
    return 0;
}

void cf_hmi_trigger(unsigned event_id)
{
    if (H.ready)
        H.trigger(H.app, event_id);
}

int cf_hmi_parcel_row(const void *parcel)
{
    unsigned char *b[6];
    unsigned i;
    if (!H.ready || !parcel || H.psize(parcel) != 6)
        return -1;
    for (i = 0; i < 6; ++i)
        b[i] = H.pat((void *)parcel, i);
    return (int)(((unsigned)*b[2] << 24) | ((unsigned)*b[3] << 16) |
                 ((unsigned)*b[4] << 8) | (unsigned)*b[5]);
}

int cf_hmi_parcel_u32(const void *parcel, unsigned *v)
{
    return H.u32 && parcel && v && H.u32(parcel, v) ? 1 : 0;
}

int cf_hmi_subscribe(unsigned mask)
{
    unsigned i, changed;
    if (!H.ready || !H.app || !H.activate) return -1;
    changed = H.subscribed ^ mask;
    H.subscribed = mask;
    for (i=0; i<14; ++i)
        if ((changed & (1u<<i)) && (i!=8 || (mask & (1u<<i))))
            H.activate(H.app,230u+i,(mask>>i)&1u);
    return 0;
}

int cf_hmi_parcel_bytes(const void *parcel, unsigned char *buf, unsigned cap)
{
    unsigned n, i;
    if (!H.ready || !parcel)
        return -1;
    n = H.psize(parcel);
    for (i = 0; i < n && i < cap; ++i)
        buf[i] = *H.pat((void *)parcel, i);
    return (int)n;
}
