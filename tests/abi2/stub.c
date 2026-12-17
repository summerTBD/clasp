/* C ABI 全尺寸矩阵:1/2/3/8/12/16/24 字节结构体,两个方向 + 回调。
 * 按 MS x64:1/2/4/8 字节 → 寄存器;其它大小 → 指针(返回走 sret)。 */
#include <stdint.h>

typedef struct { unsigned char a; } S1;
typedef struct { unsigned short a; } S2;
typedef struct { unsigned char a, b, c; } S3;
typedef struct { int a, b; } S8;
typedef struct { int a, b, c; } S12;
typedef struct { int a, b, c, d; } S16;
typedef struct { int a, b, c, d, e, f; } S24;

int sum_s1(S1 s) { return s.a; }
S1  make_s1(int v) { S1 s; s.a = (unsigned char)v; return s; }

int sum_s2(S2 s) { return s.a; }
S2  make_s2(int v) { S2 s; s.a = (unsigned short)v; return s; }

int sum_s3(S3 s) { return s.a + s.b + s.c; }
S3  make_s3(int v) { S3 s; s.a = (unsigned char)v; s.b = (unsigned char)(v + 1); s.c = (unsigned char)(v + 2); return s; }

int sum_s8(S8 s) { return s.a + s.b; }
S8  make_s8(int v) { S8 s; s.a = v; s.b = v * 2; return s; }

int sum_s12(S12 s) { return s.a + s.b + s.c; }
S12 make_s12(int v) { S12 s; s.a = v; s.b = v + 1; s.c = v + 2; return s; }

int sum_s16(S16 s) { return s.a + s.b + s.c + s.d; }
S16 make_s16(int v) { S16 s; s.a = v; s.b = v + 1; s.c = v + 2; s.d = v + 3; return s; }

int sum_s24(S24 s) { return s.a + s.b + s.c + s.d + s.e + s.f; }
S24 make_s24(int v) { S24 s; s.a = v; s.b = v + 1; s.c = v + 2; s.d = v + 3; s.e = v + 4; s.f = v + 5; return s; }

int mix(S1 a, S8 b, S12 c, S16 d)
{
    return a.a + b.a + b.b + c.a + c.b + c.c + d.a + d.b + d.c + d.d;
}

/* ---- C 调用 clasp ---- */
extern int  clasp_s8(S8 s);
extern int  clasp_s24(S24 s);
extern S24  clasp_make_s24(int v);
extern int  clasp_cb_s8(S8 s);
extern int  clasp_add(int a, int b);

int call_clasp_s8(S8 s) { return clasp_s8(s); }
int call_clasp_s24(S24 s) { return clasp_s24(s); }
S24 call_clasp_make_s24(int v) { return clasp_make_s24(v); }

/* ---- 回调:把 clasp 的函数指针交给 C 调用 ---- */
int apply_s8(int (*f)(S8), S8 s) { return f(s); }
int apply_i(int (*f)(int, int), int a, int b) { return f(a, b); }
