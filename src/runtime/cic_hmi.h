/*
 * Adaptador HMI del runtime: única parte que toca clases BMW, todas resueltas con
 * dlsym en HmiMain (docs/research/cic-sh4-abi.md, "Foco de estado y listas nativas").
 * Llamar solo desde el hilo HMI (attach/open/dispatch).
 */
#ifndef CICFW_CIC_HMI_H
#define CICFW_CIC_HMI_H

#include "runtime/menu.h"

/* 0 si están todos los símbolos; si no, el resto de llamadas no hacen nada. */
int cf_hmi_init(void *native_app);

/* Publica filas UTF-8 en una raListModel (1 columna, 2 con marks). 0 si se envió. */
int cf_hmi_set_rows(unsigned model, char rows[][CF_ROW_MAX], const unsigned char *marks, int n);

/* marks: one per row, drawn in a column of its own before the text (NULL = no column). */
enum { CF_MARK_NONE, CF_MARK_BOX, CF_MARK_TICKED, CF_MARK_CHOSEN };
int cf_hmi_has_marks(void);

/* Texto UTF-8 en un raDataModel. */
int cf_hmi_set_bool(unsigned model, int value);
void cf_hmi_set_text(unsigned model, const char *utf8);

/* Muestra u oculta un componente (setProperty 3). -1 si faltan los símbolos. */
int cf_hmi_set_visible(unsigned component, int visible);

/* Dispara un <event> del XML (actionEvent). */
void cf_hmi_trigger(unsigned event_id);

/* Fila elegida en una <list>: Parcel = u16 acción + u32 fila (big-endian). -1 si no. */
int cf_hmi_parcel_row(const void *parcel);

/* Parcel::readUInt32 (el mismo lector que usa AAPlugin para mmi.language). 1 si lo lee. */
int cf_hmi_parcel_u32(const void *parcel, unsigned *v);

/* Copia hasta cap bytes del Parcel; devuelve su tamaño o -1. */
int cf_hmi_subscribe(unsigned mask);
int cf_hmi_parcel_bytes(const void *parcel, unsigned char *buf, unsigned cap);

/*
 * Ejecuta fn una vez tras ms milisegundos mediante PluginApp::post(Runnable*, ms).
 * Hasta 4 temporizadores; -1 si fn ya está pendiente, no hay hueco o falta el símbolo.
 * Puede ejecutarse en otro hilo del framework: el llamante debe sincronizar.
 */
int cf_hmi_post(void (*fn)(void), unsigned ms);

/* UTF-8 -> UTF-16 (BMP; inválidos -> '?'). Devuelve unidades escritas, sin el 0. */
unsigned cf_utf8_to_utf16(const char *s, unsigned short *out, unsigned cap);

#endif
