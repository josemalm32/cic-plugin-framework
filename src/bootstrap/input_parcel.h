#ifndef CICFW_INPUT_PARCEL_H
#define CICFW_INPUT_PARCEL_H
#include "runtime/input.h"
#ifdef __cplusplus
extern "C" {
#endif
/* TerminalUI events as HmiMain serialises them for a Parcel handler (frameworks without
 * addHandlerWithMap: B0909, B1003, B1009). Integers are big-endian, a bool is one byte (0 / 255).
 *   key:            [u16 action]             [u8 longpress, u8 released]  u32 key
 *   focus, visible: [u16 component, u16 event]  u8 value
 * HmiMain walks its Map by hash bucket ((id ror 4) % 17), so field 13 comes first, then 12, then 11.
 * The ids are there when the event reached the app as a message. B1009 sends the two flags;
 * B0909 and B1003 send the key alone, once per press. */
#define CF_PARCEL_NONE    0
#define CF_PARCEL_EVENT   1
#define CF_PARCEL_PRESS   2 /* no release will follow: the caller adds it */
int cf_input_parcel_key(const unsigned char *data,unsigned size,unsigned action,CicFwKeyEventV1 *out);
int cf_input_parcel_flag(const unsigned char *data,unsigned size,unsigned event,unsigned *value);
#ifdef __cplusplus
}
#endif
#endif
