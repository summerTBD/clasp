/*
 * claspc —— clasp 语言的真编译器
 *
 * 前端自写(词法/语法/类型/语义),后端输出 LLVM IR 文本,由 clang 负责
 * IR -> 目标文件 -> 链接。全程不产生 .c 文件。
 *
 * M1 支持:
 *   - 类型:int( i32 )、void、指针、class( 结构体 = 字段 )
 *   - extern 声明( 含 ... 变参, 用于 printf )
 *   - 函数定义 / 调用
 *   - class:字段、方法声明、方法定义( this 为显式第一参数 )、点/箭头访问
 *   - 语句:块、声明、赋值、if/else、while、return
 *   - 表达式:整数、字符串、变量、调用、成员、+ - * / %、比较、一元 -
 *
 * 刻意不做(留给下一阶段):浮点、数组、结构体按值传递、析构/cleanup、
 * 接口/vtable、宏/预处理器。libc 通过 extern 声明使用。
 */
#include <ctype.h>
#ifdef _MSC_VER
#include "compat_dirent.h"      /* MSVC 没有 dirent.h,用 Win32 垫片 */
#else
#include <dirent.h>
#include <unistd.h>
#endif
#if defined(_MSC_VER)
#include <direct.h>
#define getcwd _getcwd
#endif
#include <sys/stat.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <vector>
#include <filesystem>
#include <system_error>
#include <string>
#include <algorithm>
#include <stdlib.h>
#include <string.h>

/* ================================================================== */
/* 工具                                                                */
/* ================================================================== */

/* 分配器返回一个能隐式转成任意 T* 的句柄:
 * C++ 不允许 void* 隐式转换,但这条转换函数让所有老调用点原样可用。 */
struct AllocPtr {
    void *p;
    template <class T> operator T *() const { return (T *)p; }
};

static AllocPtr xrealloc(void *old, size_t n)
{
    void *p = realloc(old, n ? n : 1);
    if (!p) { fprintf(stderr, "clasp: out of memory\n");  exit(2); }
    return AllocPtr{p};
}

static AllocPtr xmalloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) {
        fprintf(stderr, "out of memory\n");
        exit(2);
    }
    return AllocPtr{p};
}

static char *xstrndup(const char *s, size_t n)
{
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = 0;
    return AllocPtr{p};
}

static char *vfmt(const char *f, va_list ap)
{
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, f, ap2);
    va_end(ap2);
    char *b = xmalloc((size_t)n + 1);
    vsnprintf(b, (size_t)n + 1, f, ap);
    return b;
}

static char *fmt(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    char *s = vfmt(f, ap);
    va_end(ap);
    return s;
}

static int         g_cur_line = 1;
static const char *g_file     = "?";
/* 仅在 CIR verifier 检查一条指令期间设置；die() 会把 CIR 锚点一起打印。 */
static const char *g_diag_cir_file = nullptr;
static int         g_diag_cir_line = 0;
static int         g_diag_cir_id   = 0;

/* 诊断上下文:泛型实例化时报错要说清楚"是在实例化谁的时候出错的" */
struct DiagCtx {
    char       *what;
    const char *file;
    int         line;
};
static std::vector<DiagCtx> g_diag_ctx;

static void diag_ctx_push(const char *what, const char *file, int line)
{
    g_diag_ctx.push_back(DiagCtx{(char *)what, file, line});
}

static void diag_ctx_pop(void)
{
    if (!g_diag_ctx.empty()) g_diag_ctx.pop_back();
}

static void diag_ctx_print(void)
{
    for (size_t i = g_diag_ctx.size(); i > 0; i--)
        fprintf(stderr, "  in instantiation of %s, from %s:%d\n",
                g_diag_ctx[i - 1].what, g_diag_ctx[i - 1].file, g_diag_ctx[i - 1].line);
}

static void die(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    fprintf(stderr, "%s:%d: error: ", g_file, g_cur_line);
    vfprintf(stderr, f, ap);
    fputc('\n', stderr);
    if (g_diag_cir_id != 0)
        fprintf(stderr, "  in CIR instruction #%d at %s:%d\n",
                g_diag_cir_id, g_diag_cir_file ? g_diag_cir_file : "?", g_diag_cir_line);
    va_end(ap);
    diag_ctx_print();
    exit(1);
}

/* ================================================================== */
/* 词法                                                                */
/* ================================================================== */
