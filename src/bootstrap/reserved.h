/*
 * IDs reservados de packaging/flash/CFW.xml (provisionales hasta Tarea 2).
 * build.py (check_xml) verifica que el XML coincide con este archivo, incluida la
 * tabla CF_DATA_TYPES (id -> modelType de raDataRequestModel).
 */
#ifndef CICFW_BOOTSTRAP_RESERVED_H
#define CICFW_BOOTSTRAP_RESERVED_H

#define CF_ACTION_OPEN       101u /* botón Abrir: lo atiende el bootstrap */
#define CF_MODEL_STATUS      102u /* texto de estado/fallback */
#define CF_MODEL_APPLIST     103u /* raListModel: filas que rellena el runtime */
#define CF_COMP_PAGE_LABEL    12u /* etiqueta de CF_MODEL_STATUS en el estado 10 */
/* Entries of the apps only (packaging/hdd/slot.xml, made by build.py): next to each list, a hidden
 * one with a narrow first column for the marks. The runtime shows one of the two. */
#define CF_MODEL_MARKLIST    104u
#define CF_COMP_PAGE_LIST     14u /* states 10, 30 and 50 */
#define CF_COMP_NATIVE_LIST   37u
#define CF_COMP_SCREEN_LIST   54u
#define CF_COMP_MARKLIST     100u /* + id of the ordinary list */
#define CF_EVENT_VISIBLE      11u /* tipo de evento de componente: página visible (onContainerVisible) */
#define CF_PARAM_VISIBLE      23u /* campo del Map de CF_EVENT_VISIBLE: bool visible */
#define CF_STATE_APPS         10u /* hmiState Apps: su foco abre el runtime */
#define CF_EVENT_FOCUS         1u /* tipo de evento de componente: foco */
#define CF_ACTION_LIST       111u /* acción de la lista (1ª reservada tras Prueba) */
#define CF_STATE_TERMINAL     20u /* terminalUI reservado (módulos native, p.ej. AA) */
#define CF_ACTION_TERMINAL   112u /* raAction de entrada del terminalUI */
#define CF_EVENT_TO_TERMINAL  23u /* actionEvent -> hmiAction 21 -> estado 20 */
#define CF_EVENT_TO_APPS      24u /* actionEvent -> hmiAction 22 -> estado 10 */
#define CF_STATE_NATIVE        30u
#define CF_EVENT_TO_NATIVE     32u
#define CF_MODEL_NATIVE_FIRST 150u
#define CF_MODEL_NATIVE_COUNT   7u
#define CF_MODEL_RADIO        157u
/* Plantillas 0.9.1: pantalla de lista (hmiState 5001) con menú Opciones y ventana
 * emergente. Modelos de texto 161..170: 161 título, 162 etiqueta, 163..165 opciones,
 * 166 texto de la casilla, 167 título y 168 texto del popup, 169 Sí, 170 No. */
#define CF_STATE_SCREEN        50u
#define CF_EVENT_TO_SCREEN     52u
#define CF_STATE_POPUP         60u
#define CF_EVENT_TO_POPUP      62u /* popupEvent: the HMI manages it as a popup */
#define CF_MODEL_SCREEN_FIRST 161u
#define CF_MODEL_SCREEN_COUNT  10u
#define CF_MODEL_CHECK        171u
#define CF_COMP_SCREEN_LABEL   53u /* componentes que se ocultan con texto NULL */
#define CF_COMP_OPTION_FIRST   55u /* 55..57 opciones, 58 casilla */
#define CF_COMP_POPUP_NO       65u
#define CF_ACTION_FIRST      110u /* raAction reservadas para el runtime */
#define CF_ACTION_COUNT      14u /* 110..123 */
#define CF_DATA_FIRST        230u /* raDataRequestModel: addDataUpdateHandler opcional */
#define CF_DATA_COUNT        14u

/*
 * CF_DATA_TYPES: id modelType [fuente]
 *   xml = usado en XML BMW extraído (PIM/TerminalUIApp/AAP); bin = solo string en HmiMain
 *   230 vehicle.location       xml
 *   231 vehicle.speed          xml
 *   232 vehicle.parkingbrake   xml
 *   233 vehicle.speedlock      xml
 *   234 vehicle.acceleration   bin
 *   235 vehicle.mileage_in_km  bin
 *   236 vehicle.tankrange      bin
 *   237 vehicle.vin            bin
 *   238 mmi.language           xml
 *   239 mmi.units              xml
 *   240 mmi.timezone           xml
 *   241 DateTime               xml
 *   242 office.messagescount   xml
 *   243 office.tts             xml
 */

#endif
