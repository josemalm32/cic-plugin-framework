/*
 * CIC framework: contrato runtime -> módulo native, V1 (docs/develop/plugins.md, "native").
 *
 * Un plugin `type=native` es un .so que el runtime carga dentro de HmiMain con
 * dlopen y exporta cicfw_module_query. El módulo:
 *   - publica las filas de su página en la lista Apps (en acceso directo se sale con BACK del iDrive);
 *   - recibe la fila elegida;
 *   - puede entrar/salir de la pantalla completa reservada (terminalUI 20) y recibe
 *     las teclas del iDrive (raAction 112) y demás eventos reservados mientras tanto;
 *   - puede repintar su página desde cualquier hilo (host->refresh).
 *
 * Un módulo native se carga una vez y no se descarga hasta reiniciar HmiMain: un
 * fallo en él puede reiniciar el CIC. Solo plugins de confianza.
 * C89 compatible (ntosh-gcc 3.3.5). Sin tipos BMW, STL ni excepciones.
 * Estado: borrador V1, solo tests de host.
 */
#ifndef CICFW_MODULE_H
#define CICFW_MODULE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CICFW_MODULE_ABI_MAJOR    1u
#define CICFW_MODULE_QUERY_SYMBOL "cicfw_module_query"

/* Una fila: UTF-8 con terminador. Igual a CF_ROW_MAX del runtime. */
#define CICFW_ROW_MAX  64
/* Filas que el runtime pide como máximo (sin contar "« Volver"). */
#define CICFW_ROWS_MAX 32

/* Resultado de select. */
#define CICFW_SEL_STAY 0 /* seguir en la página del módulo (se repinta) */
#define CICFW_SEL_BACK 1 /* volver a la página Apps del runtime */

/* Tipos de evento (iguales a CICFW_EV_* de runtime.h). */
#define CICFW_MOD_EV_ACTION      1u /* raAction reservada; 112 = teclas del terminalUI */
#define CICFW_MOD_EV_DATA_UPDATE 2u /* raDataRequestModel reservado (230..243) */
#define CICFW_MOD_EV_FOCUS       3u /* id 1: la página del módulo vuelve a mostrarse */
#define CICFW_MOD_EV_KEY         4u /* id=key; parcel=CicFwKeyEventV1 prestado */
/* CFW 0.8.10+. Consultado tras rows() si hay filas y CFW va a añadir Volver.
 * id = número de filas del módulo, parcel = NULL. Devolver CICFW_BACK_PROVIDED
 * solo si ya hay una fila Atrás/Cancelar. Un 1 genérico conserva Volver.
 * Desde 0.8.11 la entrada directa omite la consulta y la fila adicional. */
#define CICFW_MOD_EV_BACK_POLICY 6u
#define CICFW_BACK_PROVIDED 0x4241434b
#define CICFW_MOD_EV_VISIBILITY  5u /* id=0 oculto, 1 visible; parcel=NULL */
#define CICFW_HOST_CAP_HMI_PAGE 4u
#define CICFW_HOST_CAP_KEY        1u
#define CICFW_HOST_CAP_VISIBILITY 2u
#define CICFW_KEY_BACK  2u
#define CICFW_KEY_PUSH  8u
#define CICFW_KEY_UP    9u
#define CICFW_KEY_DOWN 10u
#define CICFW_KEY_LEFT 11u
#define CICFW_KEY_RIGHT 12u
#define CICFW_KEY_CW   13u
#define CICFW_KEY_CCW  14u
typedef struct CicFwKeyEventV1 {
    uint32_t struct_size;
    uint32_t key;
    uint32_t steps;
    uint32_t pressed;
} CicFwKeyEventV1;

/*
 * Servicios del runtime. Prestados desde init hasta shutdown. `ctx` es opaco y se
 * pasa como primer argumento a cada función.
 *
 * refresh:          vuelve a pedir rows y repinta si la página del módulo está a la
 *                   vista. Seguro desde cualquier hilo y desde dentro de callbacks.
 * enter_fullscreen: muestra el terminalUI reservado; el módulo recibe sus teclas.
 * leave_fullscreen: vuelve a la lista Apps (página del módulo).
 * set_message:      texto de la etiqueta (solo errores; NULL o "" la vacía).
 * log:              encola una línea en logs/<id>/plugin.log (CFW 4).
 * dir:              carpeta del plugin instalado (sin barra final).
 * parcel_bytes:     copia hasta cap bytes de un bmw::Parcel prestado; devuelve su
 *                   tamaño total o -1. Acción de lista/tecla: u16 acción + u32 valor
 *                   (big-endian), ver docs/research/cic-sh4-abi.md.
 * native_app:       bmw::PluginApp* del bootstrap, para módulos que hablan con el
 *                   framework BMW directamente (p.ej. AA). Solo hilo HMI.
 */
/* Shared BMW toolbar page. Borrowed UTF-8 strings, NULL clears a field.
 * Rows and selection use the ordinary rows/select callbacks. */
#define CICFW_HMI_BUTTON 113u
#define CICFW_HMI_RADIO 114u
#define CICFW_HMI_TOOL1 115u
#define CICFW_HMI_TOOL2 116u
#define CICFW_HMI_TOOL3 117u
typedef struct CicFwHmiPageV1 {
    const char *title, *label, *button, *radio;
    const char *tooltip[3];
    uint32_t checked;
} CicFwHmiPageV1;

/* CFW 0.9.1 templates (docs/develop/bmw-page.md). Each one has its own capability
 * bit and host pointer; set struct_size to sizeof the struct. Same calling rules as
 * hmi_page: HMI select/action callbacks only, borrowed UTF-8, 0 sent, -1 unavailable. */
#define CICFW_HOST_CAP_HMI_SCREEN  8u
#define CICFW_HOST_CAP_HMI_OPTIONS 16u
#define CICFW_HOST_CAP_HMI_POPUP   32u
#define CICFW_HMI_OPTION1   118u
#define CICFW_HMI_OPTION2   119u
#define CICFW_HMI_OPTION3   120u
#define CICFW_HMI_CHECK     121u
#define CICFW_HMI_POPUP_YES 122u
#define CICFW_HMI_POPUP_NO  123u /* also sent when the popup is dismissed with BACK */

/* Full-width BMW list screen: title, optional label (NULL hides it) and the
 * module's rows from rows()/select(). NULL returns to the module list. */
typedef struct CicFwHmiScreenV1 {
    uint32_t struct_size;
    const char *title, *label;
} CicFwHmiScreenV1;

/* Options menu of the list screen (OPTION key). NULL entries are hidden. The module
 * keeps `checked` itself, like the page radio option. */
typedef struct CicFwHmiOptionsV1 {
    uint32_t struct_size;
    const char *entry[3];
    const char *check;
    uint32_t checked;
} CicFwHmiOptionsV1;

/* Confirmation popup over the module list, page or screen. `no` NULL hides the second
 * button. The runtime closes it after an answer; NULL closes it without one. */
typedef struct CicFwHmiPopupV1 {
    uint32_t struct_size;
    const char *title, *text, *yes, *no;
} CicFwHmiPopupV1;

/* CFW 0.10.0. Rows with the check marks of BMW, in the module list, hmi_page and hmi_screen. Called from
 * rows(), which then returns the same number of rows with their text. The marks last for that paint.
 * Pressing a row calls select() as usual; the module changes `checked`. */
#define CICFW_HOST_CAP_HMI_FORM 256u
#define CICFW_ROW_BUTTON 0u /* no mark, aligned with the others */
#define CICFW_ROW_CHECK  1u /* box, empty or ticked */
#define CICFW_ROW_RADIO  2u /* tick on the chosen one */
typedef struct CicFwHmiRowV1 {
    uint32_t kind;    /* CICFW_ROW_* */
    uint32_t checked;
    const char *text; /* UTF-8, up to CICFW_ROW_MAX with the terminator; unused by the host call */
} CicFwHmiRowV1;

/* CFW 0.9.7. Short message in the line of BMW's Check Control messages. The text is copied.
 * A message of the car always has priority: the notice waits for it and never hides it.
 * ms: 2000 to 20000. style: 0 to CICFW_NOTICE_STYLE_MAX, one of the car's three icons. */
#define CICFW_HOST_CAP_HMI_NOTICE 64u
#define CICFW_NOTICE_STYLE_MAX 2u
/* CFW 0.9.8. ms = CICFW_NOTICE_FIXED: the text stays until the next fixed text, which replaces it
 * in place, or until an empty one removes it. There is one fixed text for all modules. Normal
 * notices and messages of the car go over it and it comes back afterwards. */
#define CICFW_HOST_CAP_HMI_NOTICE_FIXED 128u
#define CICFW_NOTICE_FIXED 0xffffffffu
typedef struct CicFwNoticeV1 {
    uint32_t struct_size;
    const char *text; /* UTF-8, up to 63 characters */
    uint32_t ms, style;
} CicFwNoticeV1;

/* CFW 0.13.0. Sound connections: the car routes the navigation voice and the microphone only while it has
 * granted one, and only HmiMain can ask. host->sound says what the module needs from now on and returns
 * what it has: the same value, or CICFW_SOUND_NONE while the car has not answered, or has taken it back.
 * Call it again about every 50 ms while sound is needed. Any thread; never blocks.
 * The module opens the sound device and may write to it only while it has the connection: stop
 * writing before asking for something else, and at once when it returns CICFW_SOUND_NONE.
 * One connection at a time. The module on screen goes first; the microphone is only for it, the voice
 * is also served in background. CFW gives it back when the module ends. */
#define CICFW_HOST_CAP_SOUND 512u
#define CICFW_SOUND_NONE  0u
#define CICFW_SOUND_VOICE 1u /* navigation voice of the car: 0x58, io-audio FABNavi */
#define CICFW_SOUND_MIC   2u /* microphone of the car: 0x2E, io-audio FACBMIC */

typedef struct CicFwHostV1 {
    uint32_t abi_major;
    uint32_t struct_size;
    void *ctx;
    void (*refresh)(void *ctx);
    void (*enter_fullscreen)(void *ctx);
    void (*leave_fullscreen)(void *ctx);
    void (*set_message)(void *ctx, const char *utf8);
    void (*log)(void *ctx, const char *text);
    int (*parcel_bytes)(void *ctx, const void *parcel, unsigned char *buf, unsigned cap);
    const char *dir;
    void *native_app;
    /* CFW ABI 3: check struct_size before reading these additive fields. */
    uint32_t capabilities;
    const char *gfx_library; /* absolute path owned by runtime; renderers only */
    /* Queues a leave request only; no HMI call or runtime mutex on caller thread.
     * Optional (NULL without framework post); safe from a module worker while
     * its host lease is valid. The worker must revoke calls before shutdown ends. */
    void (*request_leave_fullscreen)(void *ctx);
    /* Stable per-plugin storage, NOT versioned with dir. Caller creates it off
     * the HMI thread. Retained on update/removal; no user data in binary dir. */
    const char *data_dir;
    /* CFW 4, additive: use only if struct_size covers this member.
     * Launches a child with stdout/stderr appended to the same plugin log.
     * Call from a worker. Returns a waitable PID, or -1 and sets errno.
     * argv contains argv[0] and ends with NULL. The function and ctx may be
     * retained by the worker through final child cleanup after shutdown. */
    int (*spawn_logged)(void *ctx, const char *path, char *const argv[]);
    /* 0.8.5 experimental, check struct_size and pointer. HMI select/action
     * only. Show/update, or NULL to return. 0 submitted, -1 unavailable. */
    int (*hmi_page)(void *ctx, const CicFwHmiPageV1 *page);
    /* 0.9.1, additive: check struct_size, pointer and the matching capability. */
    int (*hmi_screen)(void *ctx, const CicFwHmiScreenV1 *screen);
    int (*hmi_options)(void *ctx, const CicFwHmiOptionsV1 *options);
    int (*hmi_popup)(void *ctx, const CicFwHmiPopupV1 *popup);
    /* 0.9.7, additive, capability CICFW_HOST_CAP_HMI_NOTICE. Any thread, also with the
     * module off screen. 0 queued, -1 unavailable, invalid or queue full. */
    int (*hmi_notice)(void *ctx, const CicFwNoticeV1 *notice);
    /* 0.10.0, additive, capability CICFW_HOST_CAP_HMI_FORM. Only from rows(). */
    int (*hmi_form)(void *ctx, const CicFwHmiRowV1 *rows, uint32_t count);
    /* 0.13.0, additive, capability CICFW_HOST_CAP_SOUND. */
    uint32_t (*sound)(void *ctx, uint32_t want);
} CicFwHostV1;

/*
 * Descriptor del módulo, propiedad del módulo; vive hasta fin de proceso.
 * Todas las llamadas llegan en el hilo HMI y nunca a la vez.
 *
 * init:     una vez, al abrirlo por primera vez. Devuelve 0 si arranca; *self es su
 *           estado. Si falla, el runtime no vuelve a llamar nada salvo un nuevo init
 *           en el siguiente intento de abrir.
 * shutdown: al borrar el plugin o al cerrar el runtime. No hay más llamadas después.
 * rows:     escribe hasta max filas; devuelve cuántas (0..max).
 * select:   fila elegida (0..n-1 del último rows). CICFW_SEL_STAY o CICFW_SEL_BACK.
 * event:    eventos reservados (ver CICFW_MOD_EV_*). parcel es un bmw::Parcel
 *           prestado durante la llamada (NULL en FOCUS y BACK_POLICY). Devuelve 1 si lo atiende,
 *           salvo BACK_POLICY que usa el valor específico indicado arriba.
 *           Puede ser NULL.
 */
typedef struct CicFwModuleV1 {
    uint32_t abi_major;
    uint32_t struct_size;
    int (*init)(const CicFwHostV1 *host, void **self);
    void (*shutdown)(void *self);
    int (*rows)(void *self, char rows[][CICFW_ROW_MAX], int max);
    int (*select)(void *self, int row);
    int32_t (*event)(void *self, uint32_t kind, uint32_t id, const void *parcel);
} CicFwModuleV1;

/* Optional descriptor extension. Return &descriptor.base, with struct_size
 * set to sizeof(CicFwDataModuleV1). Events use the existing borrowed Parcel.
 * Only request data used by the module. No replay or guaranteed cadence. */
#define CICFW_DATA_LOCATION      (1u << 0)
#define CICFW_DATA_SPEED         (1u << 1)
#define CICFW_DATA_PARKINGBRAKE  (1u << 2)
#define CICFW_DATA_SPEEDLOCK     (1u << 3)
#define CICFW_DATA_ACCELERATION  (1u << 4)
#define CICFW_DATA_MILEAGE_KM    (1u << 5)
#define CICFW_DATA_TANKRANGE     (1u << 6)
#define CICFW_DATA_VIN           (1u << 7)
#define CICFW_DATA_LANGUAGE      (1u << 8)
#define CICFW_DATA_UNITS         (1u << 9)
#define CICFW_DATA_TIMEZONE      (1u << 10)
#define CICFW_DATA_DATETIME      (1u << 11)
#define CICFW_DATA_MESSAGESCOUNT (1u << 12)
#define CICFW_DATA_TTS           (1u << 13)
#define CICFW_DATA_ALL           0x3fffu
typedef struct CicFwDataModuleV1 {
    CicFwModuleV1 base;
    uint32_t data_mask;
} CicFwDataModuleV1;

typedef const CicFwModuleV1 *(*CicFwModuleQueryFn)(void);

#ifdef __cplusplus
}
#endif

#endif
