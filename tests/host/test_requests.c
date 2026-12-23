#include "runtime/requests.h"
#include <assert.h>
#include <stdio.h>
#include <pthread.h>
static void *producer(void *arg)
{
    unsigned i; int slot=*(int *)arg;
    for(i=0;i<10000;++i) cf_request_leave(slot);
    return 0;
}
int main(void)
{
    cf_requests_start();
    cf_request_leave(2); cf_request_leave(2); cf_request_leave(7);
    assert(cf_requests_take()==((1u<<2)|(1u<<7)));
    assert(cf_requests_take()==0);
    cf_request_leave(-1); cf_request_leave(8);
    assert(cf_requests_take()==0);
    cf_requests_stop(); cf_request_leave(1);
    assert(cf_requests_take()==0 && !cf_requests_active());
    cf_requests_start(); assert(cf_requests_active());
    assert(cf_requests_take()==0);
    cf_request_turn(3); cf_request_turn(3); cf_request_turn(8); cf_request_leave(1);
    assert(cf_turns_take()==(1u<<3) && cf_turns_take()==0);
    assert(cf_requests_take()==(1u<<1)); /* turns and leaves are independent */
    cf_request_turn(3); cf_requests_stop(); cf_requests_start();
    assert(cf_turns_take()==0);
    { pthread_t t[4]; int slots[4]={0,1,2,3},i;
      for(i=0;i<4;++i) assert(pthread_create(&t[i],0,producer,&slots[i])==0);
      for(i=0;i<4;++i) assert(pthread_join(t[i],0)==0);
      assert(cf_requests_take()==15u); }
    puts("test_requests OK"); return 0;
}
