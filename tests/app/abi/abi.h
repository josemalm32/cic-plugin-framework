#ifndef ABI_H
#define ABI_H
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32;
typedef long long i64; typedef unsigned long long u64;
typedef struct { u8 a; u16 b; u8 c; u32 d; float f; double g; u8 h; i64 i; void *p; char t[5]; } Mixed;
typedef struct { short x, y; } Small;
typedef struct { float x, y; } PairF;
typedef struct { u32 a:3, b:13, c:16; u8 d; } Bits;
typedef enum { E0, E1, E300 = 300 } En;
typedef struct Api {
    u32 size;
    int    (*ints)(int, int, int, int, int, int);
    float  (*floats)(float, float, float, float, float, float, float, float, float);
    double (*doubles)(double, double, double, double, double);
    double (*mix)(int, float, double, u8, i64, float, double, short);
    i64    (*ll)(int, i64, u64, int, i64);
    Mixed  (*mixed)(Mixed, const Mixed *);
    Small  (*small)(Small, int);
    PairF  (*pairf)(PairF, float);
    Bits   (*bits)(Bits);
    En     (*en)(En);
    signed char (*sc)(signed char, short);
    int    (*va)(int, ...);
    int    (*cb)(int (*)(void *, double, int), void *);
    u32    (*layout)(int);
    int    (*fpstate)(void);
} Api;
#endif
