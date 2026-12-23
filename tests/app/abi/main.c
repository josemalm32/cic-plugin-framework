#include <stdio.h>
#include "abi.h"
const Api *q_api(void);const Api *f_api(void);u32 q_check(const Api*);u32 f_check(const Api*);
int main(void){int k;const Api*q=q_api(),*f=f_api();
 printf("qnx->free %05x  free->qnx %05x  qnx->qnx %05x free->free %05x\n",q_check(f),f_check(q),q_check(q),f_check(f));
 for(k=0;k<19;k++)printf("layout %d qnx %u free %u%s\n",k,q->layout(k),f->layout(k),q->layout(k)==f->layout(k)?"":"  DIFFERENT");
 printf("fpscr qnx %x free %x\n",q->fpstate(),f->fpstate());return 0;}
