#include "bootstrap/input_parcel.h"
static unsigned be16(const unsigned char *b) { return (unsigned)b[0]<<8 | b[1]; }
static int flag(unsigned char b,unsigned *out)
{
    if (b!=0 && b!=1 && b!=255) return 0;
    *out=b!=0; return 1;
}
int cf_input_parcel_key(const unsigned char *data,unsigned size,unsigned action,CicFwKeyEventV1 *out)
{
    unsigned released=0,longpress=0,key;
    uint32_t packed;
    if (!data || !out) return CF_PARCEL_NONE;
    /* 6 bytes are either id + key or key + flags. The high half of a key is its detent
     * count, never as large as an action id. */
    if (size==8u || (size==6u && be16(data)==action)) {
        if (be16(data)!=action) return CF_PARCEL_NONE;
        data+=2; size-=2u;
    }
    if (size!=4u && size!=6u) return CF_PARCEL_NONE;
    if (size==6u && (!flag(data[4],&released) || !flag(data[5],&longpress))) return CF_PARCEL_NONE;
    packed=(uint32_t)be16(data)<<16 | be16(data+2);
    key=be16(data+2);
    if ((key==CICFW_KEY_CW || key==CICFW_KEY_CCW) && !be16(data))
        packed|=(uint32_t)1<<16; /* one event per detent, without a count */
    if (!cf_input_key(packed,released,longpress,out)) return CF_PARCEL_NONE;
    if (size==4u && key!=CICFW_KEY_CW && key!=CICFW_KEY_CCW) return CF_PARCEL_PRESS;
    return CF_PARCEL_EVENT;
}
int cf_input_parcel_flag(const unsigned char *data,unsigned size,unsigned event,unsigned *value)
{
    if (!data || !value) return 0;
    if (size==5u) {
        if (be16(data+2)!=event) return 0;
        data+=4; size=1u;
    }
    return size==1u && flag(data[0],value);
}
