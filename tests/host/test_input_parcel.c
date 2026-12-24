#include "bootstrap/input_parcel.h"
#include <assert.h>
#include <stdio.h>
static CicFwKeyEventV1 k;
static int key(unsigned n,const char *s) { return cf_input_parcel_key((const unsigned char *)s,n,112,&k); }
static int val(unsigned n,const char *s,unsigned ev,unsigned *v) { return cf_input_parcel_flag((const unsigned char *)s,n,ev,v); }
int main(void)
{
    unsigned v=7;
    /* B1009: id, longpress, released, key */
    assert(key(8,"\0\160\0\0\0\0\0\10")==CF_PARCEL_EVENT && k.key==8 && k.pressed==1 && k.steps==1);
    assert(key(8,"\0\160\0\377\0\0\0\10")==CF_PARCEL_EVENT && k.key==8 && !k.pressed);
    assert(key(8,"\0\160\377\0\0\0\0\10")==CF_PARCEL_EVENT && k.pressed==1); /* held */
    assert(key(8,"\0\160\377\377\0\0\0\10")==CF_PARCEL_NONE); /* long release, as with the Map */
    assert(key(8,"\0\160\0\0\0\3\0\15")==CF_PARCEL_EVENT && k.key==13 && k.steps==3 && k.pressed==1);
    assert(key(8,"\0\160\0\0\0\0\0\16")==CF_PARCEL_EVENT && k.key==14 && k.steps==1);
    assert(key(8,"\0\161\0\0\0\0\0\10")==CF_PARCEL_NONE); /* another action */
    assert(key(8,"\0\160\0\5\0\0\0\10")==CF_PARCEL_NONE);
    /* the same without the id */
    assert(key(6,"\0\377\0\0\0\2")==CF_PARCEL_EVENT && k.key==2 && !k.pressed);
    assert(key(6,"\0\0\0\2\0\16")==CF_PARCEL_EVENT && k.key==14 && k.steps==2);
    /* B1003 / B0909: the key alone */
    assert(key(6,"\0\160\0\0\0\10")==CF_PARCEL_PRESS && k.key==8 && k.pressed==1);
    assert(key(6,"\0\160\0\0\0\15")==CF_PARCEL_EVENT && k.key==13 && k.steps==1);
    assert(key(4,"\0\0\0\2")==CF_PARCEL_PRESS && k.key==2);
    assert(key(4,"\0\0\0\16")==CF_PARCEL_EVENT && k.key==14);
    assert(key(4,"\0\0\0\107")==CF_PARCEL_NONE); /* skip key 71 */
    assert(key(5,"\0\0\0\2\0")==CF_PARCEL_NONE && key(0,"")==CF_PARCEL_NONE);
    assert(cf_input_parcel_key(0,8,112,&k)==CF_PARCEL_NONE);
    /* focus (event 1) and visibility (event 11) */
    assert(val(5,"\0\24\0\1\377",1,&v) && v==1);
    assert(val(5,"\0\24\0\1\0",1,&v) && v==0);
    assert(val(5,"\0\24\0\13\1",11,&v) && v==1);
    assert(!val(5,"\0\24\0\13\1",1,&v));
    assert(val(1,"\377",1,&v) && v==1);
    assert(!val(1,"\7",1,&v) && !val(4,"\0\0\0\1",1,&v) && !cf_input_parcel_flag(0,1,1,&v));
    puts("test_input_parcel OK"); return 0;
}
