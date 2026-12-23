#include "runtime/requests.h"
#include <pthread.h>
static pthread_mutex_t mx=PTHREAD_MUTEX_INITIALIZER;
static unsigned leaves, turns;
static int live;
void cf_requests_start(void)
{ pthread_mutex_lock(&mx); leaves=turns=0; live=1; pthread_mutex_unlock(&mx); }
void cf_requests_stop(void)
{ pthread_mutex_lock(&mx); leaves=turns=0; live=0; pthread_mutex_unlock(&mx); }
void cf_request_leave(int slot)
{
    pthread_mutex_lock(&mx);
    if (live && slot>=0 && slot<8) leaves|=1u<<(unsigned)slot;
    pthread_mutex_unlock(&mx);
}
unsigned cf_requests_take(void)
{
    unsigned mask;
    pthread_mutex_lock(&mx); mask=leaves; leaves=0; pthread_mutex_unlock(&mx);
    return mask;
}
void cf_request_turn(int slot)
{
    pthread_mutex_lock(&mx);
    if (live && slot>=0 && slot<8) turns|=1u<<(unsigned)slot;
    pthread_mutex_unlock(&mx);
}
unsigned cf_turns_take(void)
{
    unsigned mask;
    pthread_mutex_lock(&mx); mask=turns; turns=0; pthread_mutex_unlock(&mx);
    return mask;
}
int cf_requests_active(void)
{
    int result;
    pthread_mutex_lock(&mx); result=live; pthread_mutex_unlock(&mx); return result;
}
