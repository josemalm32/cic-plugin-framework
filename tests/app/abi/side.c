/* Compiled once by each compiler. SIDE(x) gives each copy its own names. */
#include "abi.h"
#include <stdarg.h>
#include <stddef.h>
#define C2(a,b) a##b
#define C1(a,b) C2(a,b)
#define SIDE(x) C1(PFX,x)
static int ints(int a,int b,int c,int d,int e,int f){return a+2*b+3*c+5*d+7*e+11*f;}
static float floats(float a,float b,float c,float d,float e,float f,float g,float h,float i){return a+2*b+4*c+8*d+16*e+32*f+64*g+128*h+256*i;}
static double doubles(double a,double b,double c,double d,double e){return a/3+b*2+c*4+d*8+e*16;}
static double mix(int a,float b,double c,u8 d,i64 e,float f,double g,short h){return a+b*2+c*3+d*4+(double)e*5+f*6+g*7+h*8;}
static i64 ll(int a,i64 b,u64 c,int d,i64 e){return a+b/3+(i64)(c%1000003u)+d*e;}
static Mixed mixed(Mixed m,const Mixed *q){Mixed r=m;r.a+=q->a;r.b+=q->b;r.c+=q->c;r.d+=q->d;r.f+=q->f;r.g+=q->g;r.h+=q->h;r.i+=q->i;r.p=q->p;r.t[4]=q->t[4];return r;}
static Small small_(Small s,int k){s.x=(short)(s.x*k);s.y=(short)(s.y-k);return s;}
static PairF pairf(PairF p,float k){PairF r;r.x=p.y*k;r.y=p.x-k;return r;}
static Bits bits(Bits b){b.a^=5;b.b+=1;b.c-=1;b.d=(u8)~b.d;return b;}
static En en(En e){return e==E300?E1:E300;}
static signed char sc(signed char a,short b){return (signed char)(a-b);}
static int va(int n,...){va_list v;double s=0;int k;va_start(v,n);for(k=0;k<n;k++){s+=va_arg(v,int);s+=va_arg(v,double);s+=(double)va_arg(v,i64);}va_end(v);return (int)s;}
static int cb(int (*f)(void*,double,int),void *c){return f(c,1.5,7)+f(c,2.25,-3);}
static u32 layout(int k){switch(k){case 0:return sizeof(Mixed);case 1:return offsetof(Mixed,b);case 2:return offsetof(Mixed,d);case 3:return offsetof(Mixed,g);case 4:return offsetof(Mixed,i);case 5:return offsetof(Mixed,p);case 6:return offsetof(Mixed,t);case 7:return sizeof(Small);case 8:return sizeof(Bits);case 9:return sizeof(En);case 10:return sizeof(long double);case 11:return (u32)((char)-1<0);case 12:return sizeof(long);case 13:return __alignof__(double);case 14:return __alignof__(i64);case 15:return sizeof(PairF);case 16:return sizeof(wchar_t);case 17:return sizeof(size_t);case 18:return sizeof(Api);}return 0;}
/* PR, SZ, FR and rounding must be the same on both sides at a call */
#ifdef NOFPSTATE
static int fpstate(void){return 0x80000;}
#else
static int fpstate(void){int v;__asm__ __volatile__("sts fpscr,%0":"=r"(v));return v&0x003c0003;}
#endif
static int onecb(void *c,double d,int k){*(double*)c+=d*k;return k*2;}
static const Api api={sizeof(Api),ints,floats,doubles,mix,ll,mixed,small_,pairf,bits,en,sc,va,cb,layout,fpstate};
const Api *SIDE(_api)(void){return &api;}
#define T(n,e) do{ if(!(e)) bad|=1u<<(n); }while(0)
/* Call the other side, compare with the same call on this side. Volatile: no constant folding. */
u32 SIDE(_check)(const Api *o){
    u32 bad=0;int k;volatile int one=1;volatile double half=0.5;double acc=0,acc2=0;
    volatile i64 big=0x123456789abLL;Mixed m,q,r,s;Small sm,a1,a2;PairF pf,p1,p2;Bits b,b1,b2;
    T(0,o->size==sizeof(Api));
    T(1,o->ints(one,2,3,4,5,6)==ints(1,2,3,4,5,6));
    T(2,o->floats(one,2,3,4,5,6,7,8,(float)half)==floats(1,2,3,4,5,6,7,8,0.5f));
    T(3,o->doubles(half,2,3,4,5.25)==doubles(half,2,3,4,5.25));
    T(4,o->mix(one,1.5f,half,200,-big,2.5f,3.125,-7)==mix(one,1.5f,half,200,-big,2.5f,3.125,-7));
    T(5,o->ll(one,-big,0xfedcba9876543210ULL,-3,big)==ll(one,-big,0xfedcba9876543210ULL,-3,big));
    m.a=1;m.b=2;m.c=3;m.d=4;m.f=1.5f;m.g=half;m.h=9;m.i=big;m.p=&m;for(k=0;k<5;k++)m.t[k]=(char)('a'+k);
    q=m;q.i=-5;q.t[4]='z';q.p=&q;r=o->mixed(m,&q);s=mixed(m,&q);
    T(6,r.a==s.a&&r.b==s.b&&r.c==s.c&&r.d==s.d&&r.f==s.f&&r.g==s.g&&r.h==s.h&&r.i==s.i&&r.p==s.p&&r.t[0]=='a'&&r.t[4]=='z');
    sm.x=7;sm.y=-9;a1=o->small(sm,3);a2=small_(sm,3);T(7,a1.x==a2.x&&a1.y==a2.y);
    pf.x=1.25f;pf.y=-4;p1=o->pairf(pf,2);p2=pairf(pf,2);T(8,p1.x==p2.x&&p1.y==p2.y);
    b.a=6;b.b=5000;b.c=40000;b.d=0x5a;b1=o->bits(b);b2=bits(b);T(9,b1.a==b2.a&&b1.b==b2.b&&b1.c==b2.c&&b1.d==b2.d);
    T(10,o->en(E300)==E1&&o->en(E0)==E300);
    T(11,o->sc(-100,20)==sc(-100,20)&&o->sc(-1,-1)==0);
    T(12,o->va(2,one,1.5,big>>20,4,half,(i64)-9)==va(2,one,1.5,big>>20,4,half,(i64)-9));
    T(13,o->cb(onecb,&acc)==cb(onecb,&acc2)&&acc==acc2);
    for(k=0;k<19;k++)if(o->layout(k)!=layout(k))bad|=1u<<14;
    T(15,o->fpstate()==fpstate());
    T(16,half/3.0==0.5/3.0&&(float)half*3.0f==1.5f); /* FPU still in the right mode after the calls */
    return bad;
}
