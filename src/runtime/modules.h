/*
 * Módulos native cargados por el runtime (include/cicfw/module.h).
 * Sin HMI ni dlopen directos: el entorno (CfModEnv) los da, así los tests de host
 * cargan un módulo enlazado estáticamente.
 */
#ifndef CICFW_MODULES_H
#define CICFW_MODULES_H

#include "cicfw/module.h"
#include "runtime/menu.h"

#define CF_MOD_MAX 8

/* Errores de cf_mod_open. */
#define CF_MOD_ERR_FULL  -1 /* sin hueco */
#define CF_MOD_ERR_LOAD  -2 /* dlopen/dlsym falló */
#define CF_MOD_ERR_ABI   -3 /* abi_major o struct_size no compatibles */
#define CF_MOD_ERR_INIT  -4 /* init devolvió != 0 */
#define CF_MOD_ERR_RESTART -5 /* otra versión ya mapeada: reiniciar HmiMain */

typedef struct CfModEnv {
    /* Carga path y devuelve el descriptor (o NULL). */
    const CicFwModuleV1 *(*load)(const char *path);
    /* Servicios hacia el runtime; slot = índice del módulo. */
    void (*refresh)(int slot);
    void (*enter_fullscreen)(int slot);
    void (*leave_fullscreen)(int slot);
    void (*set_message)(int slot, const char *utf8);
    void (*log)(const char *a, const char *b);
    int (*parcel_bytes)(const void *parcel, unsigned char *buf, unsigned cap);
    void *native_app;
    uint32_t capabilities;
    const char *gfx_library;
    void (*request_leave_fullscreen)(int slot);
    /* Once, after bootstrap supplies capabilities (including zero). */
    void (*startup)(void);
    int (*spawn_logged)(const char *id, const char *path, char *const argv[]);
    int (*hmi_page)(int slot, const CicFwHmiPageV1 *page);
    int (*hmi_screen)(int slot, const CicFwHmiScreenV1 *screen);
    int (*hmi_options)(int slot, const CicFwHmiOptionsV1 *options);
    int (*hmi_popup)(int slot, const CicFwHmiPopupV1 *popup);
    int (*hmi_notice)(int slot, const CicFwNoticeV1 *notice);
    int (*hmi_form)(int slot, const CicFwHmiRowV1 *rows, uint32_t count);
    uint32_t (*sound)(int slot, uint32_t want);
} CfModEnv;

void cf_mod_set_env(const CfModEnv *env);
#ifdef CF_ROUTES
void cf_mod_bind_app(void *app);
#endif
void cf_mod_set_capabilities(uint32_t capabilities);

/* Índice del módulo cargado con ese id, o -1. */
int cf_mod_find(const char *id);

/* Carga (si hace falta) e inicia el módulo id desde dir/lib. Índice o CF_MOD_ERR_*. */
int cf_mod_open(const char *id, const char *dir, const char *lib);

/* Same for a built-in module of the runtime (type=app). describe gives its descriptor. Nothing of
 * the app is mapped here, so another dir (an update) replaces the running one at once. */
/* 1 = HmiMain has another library of this app mapped than the one at path. */
int cf_mod_stale(const char *id, const char *path);

typedef const CicFwModuleV1 *(*CfDescribe)(int slot, const char *id, const char *name, int autostart);
int cf_mod_open_app(const char *id, const char *dir, const char *name, int autostart, CfDescribe describe);

/* Acceso directo sin salida adicional. Las listas vacías conservan una salida. */
int cf_mod_rows_for_route(int s, char rows[][CF_ROW_MAX], int max, int direct);
int cf_mod_rows(int slot, char rows[][CF_ROW_MAX], int max);

/* Fila elegida. CICFW_SEL_STAY o CICFW_SEL_BACK ("« Volver" o el módulo lo pide). */
int cf_mod_select(int slot, int row);

/* Reenvía un evento. 0 si no lo atiende. */
void cf_mod_language(int slot, unsigned language);
unsigned cf_mod_data_mask(void);
int32_t cf_mod_data(int foreground, uint32_t id, const void *parcel);
int32_t cf_mod_event(int slot, uint32_t kind, uint32_t id, const void *parcel);

/* Apaga el módulo id (borrado). Sigue mapeado; ya no recibe llamadas. */
void cf_mod_shutdown(const char *id);

/* Apaga todos (shutdown del runtime). */
void cf_mod_shutdown_all(void);

#endif
