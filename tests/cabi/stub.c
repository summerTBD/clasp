/* C 侧的桩:模拟 raylib / libc 这种"结构体按值传参"的外部库。
 *   4 字节 Color  -> uint32(走寄存器)
 *   8 字节 Pair   -> int64
 *   16 字节 Rect  -> 指针(MS x64:只有 1/2/4/8 字节进寄存器)
 *   20 字节 Big   -> 指针;返回值走 sret */
#include <stdint.h>

typedef struct { unsigned char r, g, b, a; } Color;
typedef struct { int x, y; } Pair;
typedef struct { int x, y, w, h; } Rect;
typedef struct { int a, b, c, d, e; } Big;

uint32_t pack_color(Color c)
{
    return (uint32_t)c.r | ((uint32_t)c.g << 8) | ((uint32_t)c.b << 16) | ((uint32_t)c.a << 24);
}

Color make_color(uint32_t v)
{
    Color c;
    c.r = (unsigned char)(v & 255);
    c.g = (unsigned char)((v >> 8) & 255);
    c.b = (unsigned char)((v >> 16) & 255);
    c.a = (unsigned char)((v >> 24) & 255);
    return c;
}

int64_t pack_pair(Pair p)
{
    return ((int64_t)p.x << 32) | (uint32_t)p.y;
}

Pair make_pair(int64_t v)
{
    Pair p;
    p.x = (int)(v >> 32);
    p.y = (int)v;
    return p;
}

int rect_area(Rect r)
{
    return r.w * r.h;
}

Rect make_rect(int x, int y, int w, int h)
{
    Rect r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    return r;
}

int sum_big(Big b)
{
    return b.a + b.b + b.c + b.d + b.e;
}

Big make_big(int n)
{
    Big b;
    b.a = n;
    b.b = n * 2;
    b.c = n * 3;
    b.d = n * 4;
    b.e = n * 5;
    return b;
}

/* ---- 反过来:C 调用 clasp 里定义的 extern "C" 函数 ---- */
extern uint32_t clasp_pack(Color c);
extern Color    clasp_make(uint32_t v);
extern int      clasp_sum_big(Big b);
extern Big      clasp_make_big(int n);

uint32_t call_clasp_pack(Color c)    { return clasp_pack(c); }
Color    call_clasp_make(uint32_t v) { return clasp_make(v); }
int      call_clasp_sum_big(Big b)   { return clasp_sum_big(b); }
Big      call_clasp_make_big(int n)  { return clasp_make_big(n); }

typedef struct { int v[4]; } Arr4;

int sum_arr4(Arr4 a)
{
    return a.v[0] + a.v[1] + a.v[2] + a.v[3];
}

Arr4 make_arr4(int n)
{
    Arr4 a = {{ n, n * 2, n * 3, n * 4 }};
    return a;
}

int sum_ptr4(const int *a)
{
    return a[0] + a[1] + a[2] + a[3];
}
