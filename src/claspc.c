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
#include <dirent.h>
#include <sys/stat.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ================================================================== */
/* 工具                                                                */
/* ================================================================== */

static void *xmalloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) {
        fprintf(stderr, "out of memory\n");
        exit(2);
    }
    return p;
}

static char *xstrndup(const char *s, size_t n)
{
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = 0;
    return p;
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

static void die(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    fprintf(stderr, "%s:%d: error: ", g_file, g_cur_line);
    vfprintf(stderr, f, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

/* ================================================================== */
/* 词法                                                                */
/* ================================================================== */

typedef enum { TK_EOF, TK_IDENT, TK_NUM, TK_STR, TK_PUNCT } TokKind;

typedef struct {
    TokKind     kind;
    char       *text;
    long long   ival;
    char       *str;
    int         slen;
    int         line;
} Token;

static Token *toks;
static const char **tok_files;
static const char *g_lex_file;
static int ntok, captok;
static int    tok_i;

static void add_tok(Token t)
{
    if (ntok == captok) {
        captok = captok ? captok * 2 : 256;
        toks      = realloc(toks, (size_t)captok * sizeof(Token));
        tok_files = realloc(tok_files, (size_t)captok * sizeof(char *));
        if (!toks || !tok_files) die("out of memory");
    }
    toks[ntok]      = t;
    tok_files[ntok] = g_lex_file;
    ntok++;
}

static void lex(const char *p, const char *fname)
{
    int line = 1;
    g_lex_file = fname;
    while (*p) {
        if (*p == '\n') { line++; p++; continue; }
        /* clang -E 的行标记:  # 12 "file"  */
        if (*p == '#') {
            const char *q = p + 1;
            while (*q == ' ' || *q == '\t') q++;
            if (*q >= '0' && *q <= '9') {
                int n = 0;
                while (*q >= '0' && *q <= '9') n = n * 10 + (*q++ - '0');
                while (*q == ' ' || *q == '\t') q++;
                if (*q == '"') {
                    const char *s = ++q;
                    while (*q && *q != '"') q++;
                    char *fn = xstrndup(s, (size_t)(q - s));
                    char *w  = fn;
                    for (char *r = fn; *r; r++) {
                        if (r[0] == '\\' && r[1] == '\\') r++;
                        *w++ = *r;
                    }
                    *w = 0;
                    g_lex_file = fn;
                }
                while (*p && *p != '\n') p++;
                if (*p == '\n') { p++; line = n; }
                continue;
            }
        }
        if (isspace((unsigned char)*p)) { p++; continue; }
        if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; continue; }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) { if (*p == '\n') line++; p++; }
            if (*p) p += 2;
            continue;
        }
        if (isdigit((unsigned char)*p)) {
            const char *s = p;
            int isf = 0;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
                p += 2;
                while (isxdigit((unsigned char)*p)) p++;
                Token h = {TK_NUM, xstrndup(s, (size_t)(p - s)), 0, NULL, 0, line};
                h.ival = strtoll(h.text, NULL, 0);
                add_tok(h);
                continue;
            }
            while (isdigit((unsigned char)*p)) p++;
            if (*p == '.') {
                isf = 1;
                p++;
                while (isdigit((unsigned char)*p)) p++;
            }
            if (*p == 'e' || *p == 'E') {
                isf = 1;
                p++;
                if (*p == '+' || *p == '-') p++;
                while (isdigit((unsigned char)*p)) p++;
            }
            if (isf && (*p == 'f' || *p == 'F')) p++;
            Token t = {TK_NUM, xstrndup(s, (size_t)(p - s)), 0, NULL, 0, line};
            t.ival = isf ? 0 : strtoll(t.text, NULL, 0);
            add_tok(t);
            continue;
        }
        if (isalpha((unsigned char)*p) || *p == '_') {
            const char *s = p;
            while (isalnum((unsigned char)*p) || *p == '_') p++;
            add_tok((Token){TK_IDENT, xstrndup(s, (size_t)(p - s)), 0, NULL, 0, line});
            continue;
        }
        if (*p == '\'') {
            const char *s0 = p;
            p++;
            int c = 0;
            if (*p == '\\') {
                p++;
                switch (*p) {
                case 'n': c = '\n'; break;
                case 't': c = '\t'; break;
                case 'r': c = '\r'; break;
                case '0': c = 0; break;
                case '\\': c = '\\'; break;
                case '\'': c = '\''; break;
                default: c = *p; break;
                }
                p++;
            } else {
                c = (unsigned char)*p++;
            }
            if (*p == '\'') p++;
            Token t = {TK_NUM, xstrndup(s0, (size_t)(p - s0)), c, NULL, 0, line};
            add_tok(t);
            continue;
        }
        if (*p == '"') {
            p++;
            char *buf = xmalloc(8192);
            int   n = 0;
            while (*p && *p != '"') {
                if (*p == '\\') {
                    p++;
                    switch (*p) {
                    case 'n': buf[n++] = '\n'; break;
                    case 't': buf[n++] = '\t'; break;
                    case 'r': buf[n++] = '\r'; break;
                    case '0': buf[n++] = 0; break;
                    case '\\': buf[n++] = '\\'; break;
                    case '"': buf[n++] = '"'; break;
                    default: buf[n++] = *p; break;
                    }
                    p++;
                } else {
                    if (*p == '\n') line++;
                    buf[n++] = *p++;
                }
            }
            if (*p == '"') p++;
            add_tok((Token){TK_STR, NULL, 0, buf, n, line});
            continue;
        }
        static const char *multi[] = {"<-", ":=", "<<=", ">>=", "->", "==", "!=", "<=", ">=", "&&", "||", "++", "--",
                                  "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>", "::", NULL};
        int matched = 0;
        for (int i = 0; multi[i]; i++) {
            size_t L = strlen(multi[i]);
            if (strncmp(p, multi[i], L) == 0) {
                add_tok((Token){TK_PUNCT, xstrndup(p, L), 0, NULL, 0, line});
                p += L;
                matched = 1;
                break;
            }
        }
        if (matched) continue;
        if (strchr("+-*/%(){}[];,.<>=!&|^~?:@", *p)) {
            add_tok((Token){TK_PUNCT, xstrndup(p, 1), 0, NULL, 0, line});
            p++;
            continue;
        }
        die("unrecognized character '%c'", *p);
    }
    add_tok((Token){TK_EOF, (char *)"", 0, NULL, 0, line});
}

static Token *peek(void) { return &toks[tok_i]; }
static Token *next(void) { g_cur_line = toks[tok_i].line; if (tok_files[tok_i]) g_file = tok_files[tok_i]; return &toks[tok_i++]; }
static bool   is_punct(Token *t, const char *s) { return t->kind == TK_PUNCT && strcmp(t->text, s) == 0; }
static bool   is_ident(Token *t, const char *s) { return t->kind == TK_IDENT && strcmp(t->text, s) == 0; }

static bool accept(const char *s)
{
    Token *t = peek();
    if ((t->kind == TK_PUNCT || t->kind == TK_IDENT) && strcmp(t->text, s) == 0) {
        tok_i++;
        return true;
    }
    return false;
}

static void expect(const char *s)
{
    g_cur_line = peek()->line;
    if (!accept(s)) die("expected '%s', got '%s'", s, peek()->text);
}

static char *expect_ident(void)
{
    g_cur_line = peek()->line;
    if (peek()->kind != TK_IDENT) die("expected an identifier, got '%s'", peek()->text);
    return next()->text;
}

/* ================================================================== */
/* 类型                                                                */
/* ================================================================== */

enum { TY_VOID, TY_I8, TY_I16, TY_I32, TY_I64, TY_PTR, TY_STRUCT, TY_ARRAY, TY_FUNC, TY_F64 };

typedef struct Type  Type;
typedef struct Field Field;

struct Field {
    char *name;
    Type *ty;
    int   offset;
};

struct Type {
    int    kind;
    int    size;
    int    align;
    char  *name;
    Type  *base;
    Field *fields;
    int    nfields;
    int    alen;      /* 数组长度 */
    Type  *ret;       /* TY_FUNC:返回类型 */
    Type **params;    /* TY_FUNC:参数类型 */
    int    nparams;
    int    variadic;
    bool   has_dtor;  /* class 里写了 ~Name();资源类型 */
    bool   is_unsigned;
    bool   is_const;
    bool   is_char;   /* char 是独立类型:不能和整数隐式互转 */
    bool   is_iface;  /* interface:{ void *self; const Vtbl *vt; } */
    struct IfaceMethod *imeths;
    int                 nimeths;
};

typedef struct IfaceMethod IfaceMethod;
struct IfaceMethod {
    char *name;
    Type *ret;
    Type **params; /* 不含 this */
    int    nparams;
};

/* impl 生成物:每个 (Interface, Type) 一张 vtable + 一个 as 函数 */
typedef struct ImplGen {
    char  *iface;
    char  *type;
    char **methods; /* 按 interface 声明顺序排好的函数名 */
    int    n;
    char  *vtbl_name;
    struct ImplGen *next;
} ImplGen;

static ImplGen *g_impls;

static Type ty_void = {.kind = TY_VOID, .size = 0, .align = 1, .name = (char *)"void"};
static Type ty_i8   = {.kind = TY_I8, .size = 1, .align = 1, .name = (char *)"i8"};
static Type ty_i16  = {.kind = TY_I16, .size = 2, .align = 2, .name = (char *)"i16"};
static Type ty_i32  = {.kind = TY_I32, .size = 4, .align = 4, .name = (char *)"i32"};
static Type ty_i64  = {.kind = TY_I64, .size = 8, .align = 8, .name = (char *)"i64"};
static Type ty_f64  = {.kind = TY_F64, .size = 8, .align = 8, .name = (char *)"double"};

static Type *ptr_to(Type *base)
{
    Type *t = xmalloc(sizeof(Type));
    t->kind = TY_PTR;
    t->size = 8;
    t->align = 8;
    t->base = base;
    t->name = "ptr";
    return t;
}

static Type *func_type(Type *ret, Type **params, int nparams)
{
    Type *t = xmalloc(sizeof(Type));
    t->kind    = TY_FUNC;
    t->size    = 8;
    t->align   = 8;
    t->name    = (char *)"fn";
    t->ret     = ret;
    t->params  = params;
    t->nparams = nparams;
    return t;
}

static Type *array_of(Type *base, int n)
{
    Type *t = xmalloc(sizeof(Type));
    t->kind  = TY_ARRAY;
    t->alen  = n;
    t->base  = base;
    t->size  = base->size * n;
    t->align = base->align;
    t->name  = (char *)"array";
    return t;
}

static const char *ir_type(Type *t)
{
    switch (t->kind) {
    case TY_VOID: return "void";
    case TY_I8: return "i8";
    case TY_I16: return "i16";
    case TY_I32: return "i32";
    case TY_I64: return "i64";
    case TY_F64: return "double";
    case TY_PTR: return "ptr";
    case TY_STRUCT: return fmt("%%%s", t->name);
    case TY_ARRAY: return fmt("[%d x %s]", t->alen, ir_type(t->base));
    case TY_FUNC: return "ptr";
    }
    return "i32";
}

static bool is_int(Type *t)
{
    return t->kind == TY_I8 || t->kind == TY_I16 || t->kind == TY_I32 || t->kind == TY_I64;
}

/* ---------------- 类型名与诊断 ---------------- */

static const char *type_name(Type *t)
{
    if (!t) return "<none>";
    switch (t->kind) {
    case TY_VOID: return "void";
    case TY_I8: return t->is_unsigned ? "unsigned char" : "char";
    case TY_I16: return t->is_unsigned ? "unsigned short" : "short";
    case TY_I32: return t->is_unsigned ? "unsigned" : "int";
    case TY_I64: return t->is_unsigned ? "unsigned long" : "long";
    case TY_PTR: return fmt("%s*", type_name(t->base));
    case TY_ARRAY: return fmt("%s[%d]", type_name(t->base), t->alen);
    case TY_FUNC: return fmt("fn(...) -> %s", type_name(t->ret));
    case TY_F64: return (char *)"double";
    case TY_STRUCT: return t->is_iface ? fmt("interface %s", t->name) : fmt("class %s", t->name);
    }
    return "?";
}

static bool type_eq(Type *a, Type *b)
{
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->kind != b->kind) return false;
    if (a->kind >= TY_I8 && a->kind <= TY_I64 && a->is_unsigned != b->is_unsigned) return false;
    if (a->kind == TY_PTR) return type_eq(a->base, b->base);
    if (a->kind == TY_STRUCT) return a == b;
    if (a->kind == TY_FUNC) {
        if (a->nparams != b->nparams) return false;
        return type_eq(a->ret, b->ret);   /* 参数类型不比:和 C 一样宽松 */
    }
    return true;
}


static void type_err(int line, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    fprintf(stderr, "%s:%d: error: ", g_file, line);
    vfprintf(stderr, f, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}


/* ================================================================== */
/* AST                                                                 */
/* ================================================================== */

enum {
    ND_NUM, ND_STR, ND_VAR, ND_ADD, ND_SUB, ND_MUL, ND_DIV, ND_MOD,
    ND_NEG, ND_EQ, ND_NE, ND_LT, ND_LE, ND_GT, ND_GE, ND_ASSIGN,
    ND_CALL, ND_MEMBER, ND_DEREF, ND_ADDR, ND_MOVE, ND_IFACE_CALL, ND_LAND, ND_LOR, ND_BREAK, ND_CONTINUE, ND_INDEX, ND_FOR, ND_AND, ND_OR, ND_XOR, ND_SHL, ND_SHR, ND_BNOT, ND_POSTINC, ND_POSTDEC, ND_COND, ND_CAST, ND_FPTR, ND_ICALL,
    ND_BLOCK, ND_IF, ND_WHILE, ND_RETURN, ND_EXPR, ND_DECL, ND_DOWHILE
};

typedef struct Node     Node;
typedef struct NodeList NodeList;
typedef struct Local    Local;
typedef struct Func     Func;

struct Node {
    int       kind;
    int       line;
    Type     *ty;
    Node     *lhs, *rhs, *cond, *then, *els;
    NodeList *list, *args;
    long long ival;
    char     *str;
    int       slen;
    char     *gname;   /* 字符串全局名 */
    char     *name;    /* 变量名 / 字段名 / 函数名 */
    int       field;   /* 字段下标 */
    Local    *local;   /* ND_VAR / ND_DECL 绑定 */
    Func     *fn;      /* ND_CALL 目标 */
    bool      is_method_call;
};

struct NodeList {
    Node     *node;
    NodeList *next;
};

struct Local {
    char  *name;
    char  *ir;
    Type  *ty;
    bool   is_constexpr;
    long long cval;
    int    depth;
    bool   dead;
    Local *next;
};

struct Func {
    char  *name;
    char  *ir_name;
    Type  *ret;
    Type **params;
    char **param_names;
    int    nparams;
    bool   variadic;
    bool   is_extern;
    bool   defined;
    bool   is_method;
    bool   is_public;   /* 默认 private:不出包 */
    bool   as_wrapper; /* Type_as_Iface 这种手写生成的函数,跳过自动 emit */
    char  *cls;
    Node  *body;
    Local *locals; /* 该函数所有局部变量(含参数) */
    Func  *next;
};

static Func  *g_funcs;
static Type **g_classes; /* 指针数组:Type 本身单独分配,realloc 不会让已有指针失效 */
static int    g_nclasses;
static Type *g_cur_class; /* 正在解析方法体时,裸字段名解析成 this->field */
static Func *g_pfn; /* 当前正在解析的函数,用于 return 检查 */
static Local *g_locals;
static int    g_local_id;
typedef struct {
    char *name;
    char *bytes;
    int   len;
} StrLit;
static StrLit g_strlits[1024];
static int    g_nstrlits;

typedef struct { char *name; Type *ty; } NamedType;

static Type *find_class(const char *name)
{
    for (int i = 0; i < g_nclasses; i++)
        if (strcmp(g_classes[i]->name, name) == 0) return g_classes[i];
    return NULL;
}

static Type *new_class(const char *name)
{
    Type *t = xmalloc(sizeof(Type));
    g_classes = realloc(g_classes, (size_t)(g_nclasses + 1) * sizeof(Type *));
    g_classes[g_nclasses++] = t;
    memset(t, 0, sizeof *t);
    t->kind  = TY_STRUCT;
    t->name  = (char *)name;
    t->align = 1;
    return t;
}

typedef struct {
    char *name;
    Type *ty;
} Alias;

static Alias *g_aliases;
static int    g_nalias;

static Type *find_alias(const char *name)
{
    for (int i = 0; i < g_nalias; i++)
        if (strcmp(g_aliases[i].name, name) == 0) return g_aliases[i].ty;
    return NULL;
}

static void add_alias(char *name, Type *ty)
{
    g_aliases = realloc(g_aliases, sizeof(Alias) * (size_t)(g_nalias + 1));
    g_aliases[g_nalias].name = name;
    g_aliases[g_nalias].ty   = ty;
    g_nalias++;
}

static Func *find_func(const char *name)
{
    for (Func *f = g_funcs; f; f = f->next)
        if (strcmp(f->name, name) == 0) return f;
    return NULL;
}

static Func *add_func(const char *name)
{
    Func *f   = xmalloc(sizeof(Func));
    f->name   = (char *)name;
    f->ir_name = (char *)name;
    f->next   = g_funcs;
    g_funcs   = f;
    return f;
}

static int g_sdepth;

static void scope_enter(void) { g_sdepth++; }

static void scope_leave(void)
{
    for (Local *l = g_locals; l; l = l->next)
        if (l->depth >= g_sdepth) l->dead = true;
    g_sdepth--;
}

static Local *add_local(char *name, Type *ty)
{
    Local *l = xmalloc(sizeof(Local));
    l->depth = g_sdepth;
    l->name  = name;
    l->ty    = ty;
    l->ir    = fmt("%%v%d", g_local_id++);
    l->next  = g_locals;
    g_locals = l;
    return l;
}

static Local *find_local(const char *name)
{
    for (Local *l = g_locals; l; l = l->next)
        if (!l->dead && strcmp(l->name, name) == 0) return l;
    return NULL;
}

/* ================================================================== */
/* 语法分析                                                            */
/* ================================================================== */

static Node *expr(void);
static Node *assign(void);
static Node *stmt(void);
/* 编译期求值:只支持字面量、constexpr 名字、和四则运算 */
static bool eval_const(Node *n, long long *out)
{
    if (!n) return false;
    switch (n->kind) {
    case ND_NUM: *out = n->ival; return true;
    case ND_NEG: {
        long long v;
        if (!eval_const(n->lhs, &v)) return false;
        *out = -v;
        return true;
    }
    case ND_VAR: {
        Local *l = n->local;
        if (l && l->is_constexpr) { *out = l->cval; return true; }
        return false;
    }
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_MOD: {
        long long a, b;
        if (!eval_const(n->lhs, &a) || !eval_const(n->rhs, &b)) return false;
        if ((n->kind == ND_DIV || n->kind == ND_MOD) && b == 0) return false;
        switch (n->kind) {
        case ND_ADD: *out = a + b; break;
        case ND_SUB: *out = a - b; break;
        case ND_MUL: *out = a * b; break;
        case ND_DIV: *out = a / b; break;
        default:    *out = a % b; break;
        }
        return true;
    }
    }
    return false;
}

static Node *decl_core(void);
static Node *bin_int(Node *l, Node *r, int kind, const char *op);

static Node *new_node(int kind, Type *ty)
{
    Node *n = xmalloc(sizeof(Node));
    n->kind = kind;
    n->ty   = ty;
    n->line = peek()->line;
    return n;
}

/* char 与其它整数之间必须显式转换;字面量可以,因为它就是写字的人给的常量 */
static bool is_char_mismatch(Type *to, Type *from, Node *rhs)
{
    if (!to || !from) return false;
    if (to->kind != TY_I8 && from->kind != TY_I8) return false;
    if (to->kind == TY_I8 && from->kind == TY_I8 && to->is_char == from->is_char) return false;
    if (rhs && rhs->kind == ND_NUM) return false;
    return true;
}
static void expect_cond(Node *n, const char *what)
{
    if (!is_int(n->ty)) type_err(n->line, "%s condition must be an integer, got %s", what, type_name(n->ty));
}

static void expect_lvalue(Node *n)
{
    if (n->kind != ND_VAR && n->kind != ND_MEMBER && n->kind != ND_DEREF && n->kind != ND_INDEX)
        type_err(n->line, "expected an assignable location (variable, field, or *pointer)");
}

static NodeList *push(NodeList *l, Node *n)
{
    NodeList *x = xmalloc(sizeof(NodeList));
    x->node = n;
    if (!l) return x;
    NodeList *p = l;
    while (p->next) p = p->next;
    p->next = x;
    return l;
}

static bool is_type_start(Token *t)
{
    if (t->kind != TK_IDENT) return false;
    static const char *kw[] = {"void", "char", "short", "int", "long", "struct", "unsigned", "signed", "auto", "typeof", "ref", "fn", "double", "bool", NULL};
    for (int i = 0; kw[i]; i++)
        if (strcmp(t->text, kw[i]) == 0) return true;
    return find_class(t->text) != NULL || find_alias(t->text) != NULL;
}

static bool type_is_unsigned(Type *t)
{
    return t && t->is_unsigned;
}

/* 把内置整数类型复制一份并打上 unsigned 标记 */
static Type *make_unsigned(Type *t)
{
    if (!is_int(t)) return t;
    Type *u = xmalloc(sizeof(Type));
    *u = *t;
    u->is_unsigned = true;
    return u;
}

static Node *expr(void);

static Type *declspec(void)
{
    Type *ty = NULL;
    bool  uns = false;
    bool  cst = false;
    if (is_ident(peek(), "const") &&
        (is_type_start(&toks[tok_i + 1]) || is_ident(&toks[tok_i + 1], "unsigned") ||
         is_ident(&toks[tok_i + 1], "signed") || is_ident(&toks[tok_i + 1], "struct") ||
         is_ident(&toks[tok_i + 1], "ref") || is_ident(&toks[tok_i + 1], "typeof"))) {
        next();
        cst = true;
    }
    if (is_ident(peek(), "fn") && is_punct(&toks[tok_i + 1], "(")) {
        next();
        next();
        Type *ps[16];
        int   np = 0;
        if (!accept(")")) {
            for (;;) {
                if (is_ident(peek(), "void") && is_punct(&toks[tok_i + 1], ")")) {
                    next();
                    break;
                }
                Type *pt = declspec();
                if (np < 16) ps[np++] = pt;
                if (!accept(",")) break;
            }
            expect(")");
        }
        expect("->");
        Type *rt = declspec();
        Type **copy = xmalloc(sizeof(Type *) * (size_t)(np ? np : 1));
        for (int i = 0; i < np; i++) copy[i] = ps[i];
        Type *ft = func_type(rt, copy, np);
        
        return ft;
    }
    if (is_ident(peek(), "ref")) {
        next();
        return ptr_to(declspec());
    }
    if (is_ident(peek(), "typeof")) {
        next();
        expect("(");
        Node *e = expr();
        expect(")");
        ty = e->ty;
        /* 指针只用 ref 表示;* 只为乘法而生 */
        return ty;
    }
    while (is_ident(peek(), "unsigned") || is_ident(peek(), "signed")) {
        if (is_ident(peek(), "unsigned")) uns = true;
        next();
    }
    if (accept("struct")) {
        char *n = expect_ident();
        ty = find_class(n);
        if (!ty) die("unknown struct %s", n);
    } else if (accept("void")) ty = &ty_void;
    else if (accept("double")) ty = &ty_f64;
    else if (accept("bool")) ty = &ty_i32;
    else if (accept("char")) {
        Type *c = xmalloc(sizeof(Type));
        *c = ty_i8;
        c->is_char = true;
        ty = c;
    }
    else if (accept("short")) ty = &ty_i16;
    else if (accept("int")) ty = &ty_i32;
    else if (accept("long")) ty = &ty_i64;
    else if (uns) ty = &ty_i32;
    else if (peek()->kind == TK_IDENT && find_alias(peek()->text)) ty = find_alias(next()->text); /* unsigned 单独出现 = unsigned int */
    else if (peek()->kind == TK_IDENT && find_class(peek()->text)) ty = find_class(next()->text);
    else die("expected a type, got '%s'", peek()->text);
    /* 指针只用 ref 表示;* 只为乘法而生 */
    if (uns) {
        ty = make_unsigned(ty);
        ty->is_char = false; /* unsigned char 不是 char */
    }
    if (cst) {
        Type *c = xmalloc(sizeof(Type));
        *c = *ty;
        c->is_const = true;
        ty = c;
    }
    return ty;
}

static void check_call_args(Node *call, Func *f)
{
    int na = 0;
    for (NodeList *l = call->args; l; l = l->next) na++;
    if (na < f->nparams)
        type_err(call->line, "%s expects %d arguments, got %d", f->name, f->nparams, na);
    if (!f->variadic && na > f->nparams)
        type_err(call->line, "%s accepts %d arguments, got %d", f->name, f->nparams, na);
    int i = 0;
    for (NodeList *l = call->args; l && i < f->nparams; l = l->next, i++) {
        Type *pt = f->params[i], *at = l->node->ty;
        bool to_void = (pt->kind == TY_PTR && pt->base->kind == TY_VOID);
        bool decay = to_void ? (at->kind == TY_PTR || at->kind == TY_ARRAY)
                             : (pt->kind == TY_PTR && at->kind == TY_ARRAY && type_eq(pt->base, at->base));
        if (!decay && !type_eq(pt, at) && !(is_int(pt) && is_int(at)))
            type_err(l->node->line, "argument %d of %s should be %s, got %s", i + 1, f->name,
                     type_name(pt), type_name(at));
    }
}

static bool always_returns(Node *n)
{
    if (!n) return false;
    if (n->kind == ND_RETURN) return true;
    if (n->kind == ND_BLOCK) {
        Node *last = NULL;
        for (NodeList *l = n->list; l; l = l->next) last = l->node;
        return always_returns(last);
    }
    if (n->kind == ND_IF) return n->els && always_returns(n->then) && always_returns(n->els);
    return false;
}

static void check_body(Func *f)
{
    if (f->ret->kind == TY_VOID || !f->body) return;
    if (!always_returns(f->body))
        type_err(f->body->line, "%s returns %s, but not all paths return a value", f->name,
                 type_name(f->ret));
}
static Node *primary(void)
{
    if (accept("(")) {
        Node *n = expr();
        expect(")");
        return n;
    }
    Token *t = peek();
    if (t->kind == TK_NUM) {
        next();
        Type *lt = &ty_i32;
        if (t->ival > 2147483647LL && t->ival <= 4294967295LL) {
            Type *u = xmalloc(sizeof(Type));
            *u = ty_i32;
            u->is_unsigned = true;
            lt = u;
        } else if (t->ival > 4294967295LL) {
            lt = &ty_i64;
        }
        Node *n = new_node(ND_NUM, lt);
        n->ival = t->ival;
        if ((isdigit((unsigned char)t->text[0]) || t->text[0] == '.') &&
            (strchr(t->text, '.') || strchr(t->text, 'e') || strchr(t->text, 'E'))) {
            n->ty   = &ty_f64;
            n->name = t->text;
        }
        return n;
    }
    if (t->kind == TK_STR) {
        next();
        Node *n = new_node(ND_STR, ptr_to(&ty_i8));
        n->str  = t->str;
        n->slen = t->slen;
        n->gname = fmt("@.str%d", g_nstrlits);
        g_strlits[g_nstrlits].name  = n->gname;
        g_strlits[g_nstrlits].bytes = t->str;
        g_strlits[g_nstrlits].len   = t->slen;
        n->ival = g_nstrlits++;
        return n;
    }
    if (t->kind == TK_IDENT) {
        next();
        char *name = t->text;
        if (strcmp(name, "null") == 0) {
            Node *n = new_node(ND_NUM, ptr_to(&ty_void));
            n->name = (char *)"null";
            return n;
        }
        if (strcmp(name, "true") == 0) {
            Node *n = new_node(ND_NUM, &ty_i32);
            n->ival = 1;
            return n;
        }
        if (strcmp(name, "false") == 0) {
            Node *n = new_node(ND_NUM, &ty_i32);
            n->ival = 0;
            return n;
        }        if (strcmp(name, "ref") == 0 && is_punct(peek(), "(")) {
            next();
            Node *x = expr();
            expect(")");
            expect_lvalue(x);
            Node *n = new_node(ND_ADDR, ptr_to(x->ty));
            n->lhs = x;
            return n;
        }
        if (strcmp(name, "deref") == 0 && is_punct(peek(), "(")) {
            next();
            Node *x = expr();
            expect(")");
            if (x->ty->kind != TY_PTR) die("deref() needs a pointer, got %s", type_name(x->ty));
            Node *n = new_node(ND_DEREF, x->ty->base);
            n->lhs = x;
            return n;
        }        if (strcmp(name, "move") == 0 && is_punct(peek(), "(")) {
            next();
            Node *in = assign();
            expect(")");
            if (in->ty->kind != TY_STRUCT || !in->ty->has_dtor)
                die("move() requires a resource type (a class with ~Name())");
            Node *m = new_node(ND_MOVE, in->ty);
            m->lhs = in;
            return m;
        }
        if (is_punct(peek(), "(")) {
            Local *fl = find_local(name);
            if (fl && fl->ty->kind == TY_FUNC) {
                next();
                Node *call = new_node(ND_ICALL, fl->ty->ret);
                call->local = fl;
                if (!accept(")")) {
                    do {
                        call->args = push(call->args, assign());
                    } while (accept(","));
                    expect(")");
                }
                return call;
            }
            next();
            Node *call = new_node(ND_CALL, NULL);
            call->name = name;
            call->fn   = find_func(name);
            if (!call->fn) die("undeclared function '%s'", name);
            if (!accept(")")) {
                do {
                    call->args = push(call->args, assign());
                } while (accept(","));
                expect(")");
            }
            check_call_args(call, call->fn);
            call->ty = call->fn->ret;
            call->ty = call->fn->ret;
            return call;
        }
        Func *pf = find_func(name);
        if (pf) {
            Node *fp = new_node(ND_FPTR, func_type(pf->ret, pf->params, pf->nparams));
            fp->fn = pf;
            return fp;
        }
        Local *l = find_local(name);
        if (!l && g_cur_class) {
            int idx = -1;
            for (int i = 0; i < g_cur_class->nfields; i++)
                if (strcmp(g_cur_class->fields[i].name, name) == 0) idx = i;
            if (idx >= 0) {
                Local *th = find_local("this");
                if (th) {
                    Node *v = new_node(ND_VAR, th->ty);
                    v->name  = (char *)"this";
                    v->local = th;
                    Node *d = new_node(ND_DEREF, g_cur_class);
                    d->lhs  = v;
                    Node *m = new_node(ND_MEMBER, g_cur_class->fields[idx].ty);
                    m->lhs   = d;
                    m->field = idx;
                    m->name  = name;
                    return m;
                }
            }
        }
        if (!l) die("undeclared variable '%s'", name);
        Node *n = new_node(ND_VAR, l->ty);
        n->name  = name;
        n->local = l;
        return n;
    }
    die("unexpected '%s'", t->text);
    return NULL;
}

static Node *postfix_tail(Node *n)
{
    for (;;) {
        if (is_punct(peek(), "++") || is_punct(peek(), "--")) {
            int  inc = is_punct(peek(), "++");
            next();
            expect_lvalue(n);
            Node *x = new_node(inc ? ND_POSTINC : ND_POSTDEC, n->ty);
            x->lhs = n;
            n = x;
            continue;
        }
        if (is_punct(peek(), "[")) {
            next();
            if (n->ty->kind != TY_ARRAY && n->ty->kind != TY_PTR) die("subscript is only valid on arrays and pointers");
            Node *idx = expr();
            expect("]");
            Node *x = new_node(ND_INDEX, n->ty->base);
            x->lhs = n;
            x->rhs = idx;
            n = x;
            continue;
        }
        bool arrow = false;
        if (is_punct(peek(), ".")) { next(); }
        else if (is_punct(peek(), "->")) { next(); arrow = true; }
        else break;

        char *nm  = expect_ident();
        Type *st  = arrow ? n->ty->base : n->ty;
        if (!st || st->kind != TY_STRUCT) die("'%s' is not a class type", n->name ? n->name : "?");
        int idx = -1;
        for (int i = 0; i < st->nfields; i++)
            if (strcmp(st->fields[i].name, nm) == 0) idx = i;

        if (st->is_iface) {
            if (!is_punct(peek(), "(")) die("interface %s has no accessible fields", st->name);
            int mi = -1;
            for (int i = 0; i < st->nimeths; i++)
                if (strcmp(st->imeths[i].name, nm) == 0) mi = i;
            if (mi < 0) die("interface %s has no method %s", st->name, nm);
            next();
            Node *call = new_node(ND_IFACE_CALL, st->imeths[mi].ret);
            call->lhs            = n;
            call->field          = mi;
            call->name           = nm;
            call->is_method_call = arrow; /* 复用:接收者是不是指针 */
            if (!accept(")")) {
                do {
                    call->args = push(call->args, assign());
                } while (accept(","));
                expect(")");
            }
            n = call;
            continue;
        }
        if (is_punct(peek(), "(")) {
            if (idx >= 0) die("%s is a field, not a method", nm);
            char *irn = fmt("%s_%s", st->name, nm);
            Func *f = find_func(irn);
            if (!f) die("class %s has no method %s", st->name, nm);
            next();
            Node *call = new_node(ND_CALL, f->ret);
            call->fn = f;
            call->is_method_call = true;
            if (!arrow) {
                Node *a = new_node(ND_ADDR, ptr_to(st));
                a->lhs = n;
                call->args = push(call->args, a);
            } else {
                call->args = push(call->args, n);
            }
            if (!accept(")")) {
                do {
                    call->args = push(call->args, assign());
                } while (accept(","));
                expect(")");
            }
            check_call_args(call, f);
            n = call;
            continue;
        }
        if (idx < 0) die("class %s has no field %s", st->name, nm);
        if (idx < 0) die("class %s has no field %s", st->name, nm);
        Node *d = arrow ? ({ Node *x = new_node(ND_DEREF, st); x->lhs = n; x; }) : n;
        Node *m = new_node(ND_MEMBER, st->fields[idx].ty);
        m->lhs  = d;
        m->field = idx;
        m->name = nm;
        n = m;
    }
    return n;
}

static Node *postfix(void)
{
    return postfix_tail(primary());
}

static Node *one_node(void)
{
    Node *o = new_node(ND_NUM, &ty_i32);
    o->ival = 1;
    return o;
}

static Node *unary(void)
{
    if (accept("!")) {
        Node *x = unary();
        Node *z = new_node(ND_NUM, &ty_i32);
        z->ival = 0;
        Node *n = new_node(ND_EQ, &ty_i32);
        n->lhs = x;
        n->rhs = z;
        return n;
    }
    if (is_ident(peek(), "ref") && is_punct(&toks[tok_i + 1], "(")) {
        next();
        next();
        Node *x = expr();
        expect(")");
        expect_lvalue(x);
        Node *n = new_node(ND_ADDR, ptr_to(x->ty));
        n->lhs = x;
        return n;
    }
    if (is_ident(peek(), "deref") && is_punct(&toks[tok_i + 1], "(")) {
        next();
        next();
        Node *x = expr();
        expect(")");
        if (x->ty->kind != TY_PTR) die("deref() needs a pointer, got %s", type_name(x->ty));
        Node *n = new_node(ND_DEREF, x->ty->base);
        n->lhs = x;
        return postfix_tail(n);
    }
    if (is_ident(peek(), "sizeof")) {
        next();
        Type *ty;
        if (is_punct(peek(), "(") && is_type_start(&toks[tok_i + 1])) {
            next();
            ty = declspec();
            expect(")");
        } else {
            ty = unary()->ty;
        }
        Node *n = new_node(ND_NUM, &ty_i64);
        n->ival = ty->size;
        return n;
    }
    if (is_punct(peek(), "(") && is_type_start(&toks[tok_i + 1])) {
        next();
        Type *ty = declspec();
        expect(")");
        Node *e = unary();
        Node *n = new_node(ND_CAST, ty);
        n->lhs = e;
        return n;
    }
    if (accept("++")) {
        Node *x = unary();
        expect_lvalue(x);
        Node *bin = bin_int(x, one_node(), ND_ADD, "++");
        Node *a   = new_node(ND_ASSIGN, x->ty);
        a->lhs = x;
        a->rhs = bin;
        return a;
    }
    if (accept("--")) {
        Node *x = unary();
        expect_lvalue(x);
        Node *bin = bin_int(x, one_node(), ND_SUB, "--");
        Node *a   = new_node(ND_ASSIGN, x->ty);
        a->lhs = x;
        a->rhs = bin;
        return a;
    }
    if (accept("~")) {
        Node *x = unary();
        Node *n = new_node(ND_BNOT, x->ty);
        n->lhs = x;
        return n;
    }
    if (accept("-")) {
        Node *x = unary();
        Node *n = new_node(ND_NEG, x->ty);
        n->lhs = x;
        return n;
    }
    if (accept("&")) {
        Node *x = unary();
        Node *n = new_node(ND_ADDR, ptr_to(x->ty));
        n->lhs = x;
        return n;
    }
    if (accept("*")) {
        Node *x = unary();
        if (x->ty->kind != TY_PTR) die("'*' requires a pointer");
        Node *n = new_node(ND_DEREF, x->ty->base);
        n->lhs = x;
        return n;
    }
    return postfix();
}

static Node *bin_int(Node *l, Node *r, int kind, const char *op)
{
    if (kind == ND_SUB &&
        (l->ty->kind == TY_PTR || l->ty->kind == TY_ARRAY) &&
        (r->ty->kind == TY_PTR || r->ty->kind == TY_ARRAY)) {
        if (kind == ND_SUB) {
            Node *x = new_node(kind, &ty_i64);
            x->lhs = l;
            x->rhs = r;
            return x;
        }
    }
    if ((kind == ND_ADD || kind == ND_SUB) &&
        (((l->ty->kind == TY_PTR || l->ty->kind == TY_ARRAY) && is_int(r->ty)) ||
         (is_int(l->ty) && (r->ty->kind == TY_PTR || r->ty->kind == TY_ARRAY)))) {
        Type *pt = l->ty->kind == TY_ARRAY ? ptr_to(l->ty->base)
                 : r->ty->kind == TY_ARRAY ? ptr_to(r->ty->base)
                 : l->ty->kind == TY_PTR ? l->ty : r->ty;
        Node *x = new_node(kind, pt);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
    if (l->ty->kind == TY_F64 || r->ty->kind == TY_F64) {
        int cmp = (kind >= ND_EQ && kind <= ND_GE);
        Node *x = new_node(kind, cmp ? &ty_i32 : &ty_f64);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
    if (!is_int(l->ty) || !is_int(r->ty))
        type_err(l->line, "'%s' requires integer operands, got %s and %s", op, type_name(l->ty),
                 type_name(r->ty));
    Node *x = new_node(kind, l->ty);
    x->lhs = l;
    x->rhs = r;
    return x;
}

static Node *mul(void)
{
    Node *n = unary();
    for (;;) {
        if (accept("*")) n = bin_int(n, unary(), ND_MUL, "*");
        else if (accept("/")) n = bin_int(n, unary(), ND_DIV, "/");
        else if (accept("%")) n = bin_int(n, unary(), ND_MOD, "%");
        else return n;
    }
}

static Node *add(void)
{
    Node *n = mul();
    for (;;) {
        if (accept("+")) n = bin_int(n, mul(), ND_ADD, "+");
        else if (accept("-")) n = bin_int(n, mul(), ND_SUB, "-");
        else return n;
    }
}

static Node *cmp_int(Node *l, Node *r, int kind, const char *op)
{
    if (l->ty->kind == TY_F64 || r->ty->kind == TY_F64) {
        Node *x = new_node(kind, &ty_i32);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
    bool ok_ptr = (l->ty->kind == TY_PTR && (is_int(r->ty) || r->ty->kind == TY_PTR || r->ty->kind == TY_FUNC)) ||
                  (r->ty->kind == TY_PTR && (is_int(l->ty) || l->ty->kind == TY_FUNC));
    if (!(is_int(l->ty) && is_int(r->ty)) && !ok_ptr)
        type_err(l->line, "'%s' cannot compare %s with %s", op, type_name(l->ty),
                 type_name(r->ty));
    Node *x = new_node(kind, &ty_i32);
    x->lhs = l;
    x->rhs = r;
    x->ty = &ty_i32;
    return x;
}

static Node *shift(void)
{
    Node *n = add();
    for (;;) {
        if (accept("<<")) n = bin_int(n, add(), ND_SHL, "<<");
        else if (accept(">>")) n = bin_int(n, add(), ND_SHR, ">>");
        else return n;
    }
}

static Node *rel(void)
{
    Node *n = shift();
    for (;;) {
        if (accept("<")) n = cmp_int(n, shift(), ND_LT, "<");
        else if (accept("<=")) n = cmp_int(n, shift(), ND_LE, "<=");
        else if (accept(">")) n = cmp_int(n, shift(), ND_GT, ">");
        else if (accept(">=")) n = cmp_int(n, shift(), ND_GE, ">=");
        else return n;
    }
}

static Node *eq(void)
{
    Node *n = rel();
    for (;;) {
        if (accept("==")) n = cmp_int(n, rel(), ND_EQ, "==");
        else if (accept("!=")) n = cmp_int(n, rel(), ND_NE, "!=");
        else return n;
    }
}

static Node *band(void)
{
    Node *n = eq();
    while (accept("&")) n = bin_int(n, eq(), ND_AND, "&");
    return n;
}

static Node *bxor(void)
{
    Node *n = band();
    while (accept("^")) n = bin_int(n, band(), ND_XOR, "^");
    return n;
}

static Node *bor(void)
{
    Node *n = bxor();
    while (accept("|")) n = bin_int(n, bxor(), ND_OR, "|");
    return n;
}

static Node *land(void)
{
    Node *n = bor();
    while (accept("&&")) {
        Node *x = new_node(ND_LAND, &ty_i32);
        x->lhs = n;
        x->rhs = bor();
        n = x;
    }
    return n;
}

static Node *lor(void)
{
    Node *n = land();
    while (accept("||")) {
        Node *x = new_node(ND_LOR, &ty_i32);
        x->lhs = n;
        x->rhs = land();
        n = x;
    }
    return n;
}

static Node *cond_expr(void)
{
    Node *c = lor();
    if (!accept("?")) return c;
    Node *n = new_node(ND_COND, NULL);
    n->cond = c;
    n->then = expr();
    expect(":");
    n->els = cond_expr();
    if (!type_eq(n->then->ty, n->els->ty) && !(is_int(n->then->ty) && is_int(n->els->ty)))
        type_err(n->line, "?: branches have different types: %s and %s",
                 type_name(n->then->ty), type_name(n->els->ty));
    n->ty = n->then->ty;
    return n;
}

static Node *assign(void)
{
    Node *n = cond_expr();
    {
        int op = -1;
        if (is_punct(peek(), "+=")) op = ND_ADD;
        else if (is_punct(peek(), "-=")) op = ND_SUB;
        else if (is_punct(peek(), "*=")) op = ND_MUL;
        else if (is_punct(peek(), "/=")) op = ND_DIV;
        else if (is_punct(peek(), "%=")) op = ND_MOD;
        else if (is_punct(peek(), "&=")) op = ND_AND;
        else if (is_punct(peek(), "|=")) op = ND_OR;
        else if (is_punct(peek(), "^=")) op = ND_XOR;
        else if (is_punct(peek(), "<<=")) op = ND_SHL;
        else if (is_punct(peek(), ">>=")) op = ND_SHR;
        if (op >= 0) {
            next();
            expect_lvalue(n);
            Node *r   = assign();
            Node *bin = new_node(op, n->ty);
            bin->lhs  = n;
            bin->rhs  = r;
            Node *x   = new_node(ND_ASSIGN, n->ty);
            x->lhs    = n;
            x->rhs    = bin;
            return x;
        }
    }
    if (accept("=") || accept("<-") || accept(":=")) {
        if (n->ty && n->ty->is_const)
            type_err(n->line, "cannot assign to a const value");
        expect_lvalue(n);
        Node *r = assign();
        if (is_char_mismatch(n->ty, r->ty, r))
            type_err(n->line, "cannot implicitly convert '%s' to '%s'; write a cast like (%s)expr",
                     type_name(r->ty), type_name(n->ty), type_name(n->ty));
        if (!type_eq(n->ty, r->ty) && !(is_int(n->ty) && is_int(r->ty)) &&
            !(n->ty->kind == TY_PTR && r->ty->kind == TY_PTR))
            type_err(n->line, "assignment type mismatch: %s = %s", type_name(n->ty),
                     type_name(r->ty));
        if (n->ty->kind == TY_STRUCT && n->ty->has_dtor)
            type_err(n->line, "%s is a resource type; use move() to transfer ownership",
                     type_name(n->ty));
        Node *x = new_node(ND_ASSIGN, n->ty);
        x->lhs = n;
        x->rhs = r;
        return x;
    }
    struct { const char *op; int kind; } ops[] = {
        {"+=", ND_ADD}, {"-=", ND_SUB}, {"*=", ND_MUL}, {"/=", ND_DIV}, {"%=", ND_MOD},
        {"&=", ND_AND}, {"|=", ND_OR},  {"^=", ND_XOR}, {"<<=", ND_SHL}, {">>=", ND_SHR},
    };
    for (int i = 0; i < 10; i++) {
        if (peek()->kind != TK_PUNCT || strcmp(peek()->text, ops[i].op) != 0) continue;
        next();
        expect_lvalue(n);
        Node *bin = bin_int(n, assign(), ops[i].kind, ops[i].op);
        Node *x   = new_node(ND_ASSIGN, n->ty);
        x->lhs = n;
        x->rhs = bin;
        return x;
    }
    return n;
}

static Node *expr(void)
{
    Node *n = assign();
    while (accept(",")) {
        Node *x = new_node(ND_EXPR, n->ty);
        x->lhs = n;
        x->rhs = assign();
        n = x;
    }
    return n;
}

static Node *stmt(void)
{
    if (is_punct(peek(), "{")) {
        expect("{");
        scope_enter();
        Node *b = new_node(ND_BLOCK, NULL);
        while (!accept("}")) {
            if (peek()->kind == TK_EOF) die("unterminated block");
            b->list = push(b->list, stmt());
        }
        scope_leave();
        return b;
    }
    if (accept("switch")) {
        expect("(");
        Node *subj = expr();
        expect(")");
        expect_cond(subj, "switch");
        expect("{");

        Node *conds[64], *bodies[64];
        int   nc = 0;
        Node *deflt = NULL;

        while (!accept("}")) {
            if (accept("case")) {
                Node *c = expr();
                expect_cond(c, "case");
                expect(":");
                Node *blk = new_node(ND_BLOCK, NULL);
                while (!is_ident(peek(), "case") && !is_ident(peek(), "default") &&
                       !is_punct(peek(), "}"))
                    blk->list = push(blk->list, stmt());
                if (nc < 64) { conds[nc] = c; bodies[nc] = blk; nc++; }
            } else if (accept("default")) {
                expect(":");
                Node *blk = new_node(ND_BLOCK, NULL);
                while (!is_punct(peek(), "}"))
                    blk->list = push(blk->list, stmt());
                deflt = blk;
            } else {
                die("expected 'case' or 'default' in switch");
            }
        }

        Node *chain = deflt;
        for (int i = nc - 1; i >= 0; i--) {
            Node *iff = new_node(ND_IF, NULL);
            iff->cond = conds[i];
            iff->then = bodies[i];
            iff->els  = chain;
            chain = iff;
        }
        if (!chain) chain = new_node(ND_BLOCK, NULL);
        return chain;
    }
    if (accept("if")) {
        Node *n = new_node(ND_IF, NULL);
        expect("(");
        n->cond = expr();
        expect(")");
        expect_cond(n->cond, "if");
        n->then = stmt();
        if (accept("else")) n->els = stmt();
        return n;
    }
    if (accept("do")) {
        Node *n = new_node(ND_DOWHILE, NULL);
        n->then = stmt();
        if (!accept("while")) die("do needs a trailing 'while (cond);'");
        expect("(");
        n->cond = expr();
        expect(")");
        expect_cond(n->cond, "do-while");
        expect(";");
        return n;
    }
    if (accept("while")) {
        Node *n = new_node(ND_WHILE, NULL);
        expect("(");
        n->cond = expr();
        expect(")");
        expect_cond(n->cond, "while");
        n->then = stmt();
        return n;
    }
    if (accept("break")) {
        Node *n = new_node(ND_BREAK, NULL);
        expect(";");
        return n;
    }
    if (accept("continue")) {
        Node *n = new_node(ND_CONTINUE, NULL);
        expect(";");
        return n;
    }
    if (accept("return")) {
        Node *n = new_node(ND_RETURN, NULL);
        if (!is_punct(peek(), ";")) n->lhs = expr();
        expect(";");
        if (g_pfn) {
            Type *ret = g_pfn->ret;
            if (!n->lhs) {
                if (ret->kind != TY_VOID)
                    type_err(n->line, "%s must return %s; bare return", g_pfn->name,
                             type_name(ret));
            } else if (ret->kind == TY_VOID) {
                type_err(n->line, "%s returns void, cannot return a value of type %s", g_pfn->name,
                         type_name(n->lhs->ty));
            } else if (!type_eq(n->lhs->ty, ret) && !(is_int(n->lhs->ty) && is_int(ret)) &&
                !(ret->kind == TY_PTR && n->lhs->ty->kind == TY_PTR)) {
                type_err(n->line, "%s returns %s, got %s", g_pfn->name, type_name(ret),
                         type_name(n->lhs->ty));
            }
        }
        return n;
    }
    if (accept(";")) return new_node(ND_BLOCK, NULL);

    /* Go 风格 := :必须在当前作用域里是新名字,类型由右边推导 */
    if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":=")) {
        char *nm = expect_ident();
        next(); /* ':=' */
        Node *r = assign();
        for (Local *l = g_locals; l; l = l->next)
            if (!l->dead && l->depth == g_sdepth && strcmp(l->name, nm) == 0)
                type_err(peek()->line, "no new variables on left side of ':=' ('%s' already declared)",
                         nm);
        Local *l = add_local(nm, r->ty);
        Node  *d = new_node(ND_DECL, r->ty);
        d->name  = nm;
        d->local = l;
        d->rhs   = r;
        expect(";");
        return d;
    }
    if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
        Node *d = decl_core();
        expect(";");
        return d;
    }
    if (is_ident(peek(), "const") && toks[tok_i + 1].kind == TK_IDENT &&
        is_punct(&toks[tok_i + 2], ":")) {
        Node *d = decl_core();
        expect(";");
        return d;
    }
    if (is_ident(peek(), "constexpr")) {
        Node *d = decl_core();
        expect(";");
        return d;
    }
    if (is_ident(peek(), "auto")) {
        Node *d = decl_core();
        expect(";");
        return d;
    }
    if (is_type_start(peek())) {
        int   save = tok_i;
        (void)declspec();
        int is_decl = (peek()->kind == TK_IDENT);
        tok_i = save;
        if (is_decl) {
            Node *d = decl_core();
            expect(";");
            return d;
        }
    }
    if (accept("for")) {
        expect("(");
        scope_enter();
        Node *n = new_node(ND_FOR, NULL);
        if (!is_punct(peek(), ";")) {
            int   save = tok_i;
            Type *ty   = (is_type_start(peek()) && !is_ident(peek(), "auto")) ? declspec() : NULL;
            int   is_decl = (ty && peek()->kind == TK_IDENT);
            tok_i = save;
            if (is_decl) {
                n->lhs = decl_core();
            } else {
                Node *s = new_node(ND_EXPR, NULL);
                s->lhs = expr();
                n->lhs = s;
            }
        }
        expect(";");
        if (!is_punct(peek(), ";")) n->cond = expr();
        expect(";");
        if (!is_punct(peek(), ")")) n->rhs = expr();
        expect(")");
        n->then = stmt();
        scope_leave();
        return n;
    }
    Node *n = new_node(ND_EXPR, NULL);
    n->lhs = expr();
    expect(";");
    return n;
}

/* 解析 "类型 名字[数组][= 初始化]" 的声明部分,不消费结尾的 ';' */
static Node *decl_core(void)
{
    if (is_ident(peek(), "constexpr")) {
        next();
        char *nm = expect_ident();
        expect(":");
        Type *ty = declspec();
        if (!(accept("<-") || accept("="))) die("constexpr needs an initialiser");
        Node *r = assign();
        long long v = 0;
        if (!eval_const(r, &v))
            die("constexpr '%s' must be a compile-time constant", nm);
        Local *l = add_local(nm, ty);
        l->is_constexpr = true;
        l->cval         = v;
        Node *d = new_node(ND_DECL, ty);
        d->name  = nm;
        d->local = l;
        Node *cv = new_node(ND_NUM, ty);
        cv->ival = v;
        d->rhs   = cv;
        return d;
    }
    if ((peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) ||
        (is_ident(peek(), "const") && toks[tok_i + 1].kind == TK_IDENT &&
         is_punct(&toks[tok_i + 2], ":"))) {
        bool cst2 = accept("const");
        char *nm  = expect_ident();
        expect(":");
        Type *ty = declspec();
        while (accept("[")) {
            int an = 0;
            if (peek()->kind == TK_NUM) {
                an = (int)next()->ival;
            } else if (peek()->kind == TK_IDENT) {
                Local *cl = find_local(peek()->text);
                if (!cl || !cl->is_constexpr)
                    die("array length must be a constant (declare it with constexpr)");
                an = (int)cl->cval;
                next();
            } else {
                die("array length must be a constant");
            }
            expect("]");
            ty = array_of(ty, an);
        }
        if (cst2) {
            Type *c = xmalloc(sizeof(Type));
            *c = *ty;
            c->is_const = true;
            ty = c;
        }
        if (find_local(nm)) type_err(peek()->line, "redeclaration of '%s'", nm);
        Local *l = add_local(nm, ty);
        Node  *n = new_node(ND_DECL, ty);
        n->name  = nm;
        n->local = l;
        if (is_punct(peek(), "<-") || is_punct(peek(), "=") || is_punct(peek(), ":=")) {
            next();
            if (is_punct(peek(), "{")) {
                /* 数组初始化式:{1, 2, 3} —— 展开成逐元素赋值 */
                next();
                Node *blk = new_node(ND_BLOCK, NULL);
                blk->list = push(blk->list, n);
                int idx = 0;
                while (!accept("}")) {
                    Node *val = assign();
                    Node *vn  = new_node(ND_VAR, ty);
                    vn->local = l;
                    vn->name  = nm;
                    Node *ix  = new_node(ND_NUM, &ty_i32);
                    ix->ival  = idx++;
                    Node *ei  = new_node(ND_INDEX, ty->base);
                    ei->lhs   = vn;
                    ei->rhs   = ix;
                    Node *as  = new_node(ND_ASSIGN, ty->base);
                    as->lhs   = ei;
                    as->rhs   = val;
                    Node *ex  = new_node(ND_EXPR, NULL);
                    ex->lhs   = as;
                    blk->list = push(blk->list, ex);
                    if (!accept(",")) break;
                }
                expect("}");
                return blk;
            }
            n->rhs  = assign();
            Type *rt = n->rhs->ty;
            if (ty->kind != TY_STRUCT && ty->kind != TY_ARRAY && !type_eq(ty, rt) && !(ty->kind == TY_PTR && ty->base->kind == TY_VOID && (rt->kind == TY_PTR || rt->kind == TY_ARRAY)) &&
                !(ty->kind == TY_PTR && rt->kind == TY_PTR && rt->base->kind == TY_VOID) &&
                !(is_int(ty) && is_int(rt)))
                type_err(n->line, "cannot initialise %s with %s", type_name(ty), type_name(rt));
        }
        return n;
    }
    bool  is_auto = is_ident(peek(), "auto");
    if (is_auto) next(); /* C23 auto:类型由初始化式推导 */
    Type *ty = is_auto ? NULL : declspec();
    if (peek()->kind != TK_IDENT) die("expected a variable name");
    char *nm = expect_ident();
    while (!is_auto && accept("[")) {
        int n = 0;
        if (peek()->kind == TK_NUM) {
            n = (int)next()->ival;
        } else if (peek()->kind == TK_IDENT) {
            Local *cl = find_local(peek()->text);
            if (!cl || !cl->is_constexpr)
                die("array length must be a constant (declare it with constexpr)");
            n = (int)cl->cval;
            next();
        } else {
            die("array length must be a constant");
        }
        expect("]");
        ty = array_of(ty, n);
    }
    if (find_local(nm)) type_err(peek()->line, "redeclaration of '%s'", nm);
    if (is_auto) {
        expect("=");
        Node *r = assign();
        ty      = r->ty;
        Local *l = add_local(nm, ty);
        Node  *n = new_node(ND_DECL, ty);
        n->name  = nm;
        n->local = l;
        n->rhs   = r;
        return n;
    }
    Local *l = add_local(nm, ty);
    Node  *n = new_node(ND_DECL, ty);
    n->name  = nm;
    n->local = l;
    if (accept("=")) {
        n->rhs = assign();
        Type *rt = n->rhs->ty;
        if (ty->kind != TY_STRUCT && ty->kind != TY_ARRAY && !type_eq(ty, rt) && !(ty->kind == TY_PTR && ty->base->kind == TY_VOID && (rt->kind == TY_PTR || rt->kind == TY_ARRAY)) &&
                !(ty->kind == TY_PTR && rt->kind == TY_PTR && rt->base->kind == TY_VOID) &&
            !(is_int(ty) && is_int(rt)))
            type_err(n->line, "cannot initialise %s with %s", type_name(ty), type_name(rt));
    }
    return n;
}

/* ================================================================== */
/* 顶层解析                                                            */
/* ================================================================== */

static void parse_params(Func *f, Type *this_ty)
{
    Type *ps[64];
    char *pn[64];
    int   n = 0;
    expect("(");
    if (!this_ty) {
        if (accept(")")) {
            f->nparams = 0;
            return;
        }
        if (is_ident(peek(), "void") && is_punct(&toks[tok_i + 1], ")")) {
            next();
            expect(")");
            f->nparams = 0;
            return;
        }
    }
    /* 方法的第一个参数写成 this,类型由 class 决定 */
    if (this_ty) {
        bool had_this = is_ident(peek(), "this");
        if (had_this) next();
        ps[n] = ptr_to(this_ty);
        pn[n] = (char *)"this";
        n++;
        if (is_punct(peek(), ")")) {
            next();
            goto done;
        }
        if (had_this) expect(","); /* 显式 this 后面才有逗号 */
    }
    for (;;) {
        if (is_punct(peek(), ".")) {
            expect(".");
            expect(".");
            expect(".");
            f->variadic = true;
            break;
        }
        if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
            char *m2 = expect_ident();
            next(); /* ':' */
            Type *t2 = declspec();
            if (n < 64) { ps[n] = t2; pn[n] = m2; n++; }
            if (!accept(",")) break;
            continue;
        }
        Type *t  = declspec();
        char *nm = NULL;
        if (peek()->kind == TK_IDENT) nm = expect_ident();
        if (n < 64) { ps[n] = t; pn[n] = nm; n++; }
        if (!accept(",")) break;
    }
    expect(")");
done:
    f->nparams = n;
    f->params  = xmalloc((size_t)n * sizeof(Type *));
    f->param_names = xmalloc((size_t)n * sizeof(char *));
    memcpy(f->params, ps, (size_t)n * sizeof(Type *));
    memcpy(f->param_names, pn, (size_t)n * sizeof(char *));
    /* 参数进作用域,函数体里能直接引用 */
    for (int i = 0; i < n; i++)
        if (pn[i]) add_local(pn[i], ps[i]);
}

static void parse_top(void)
{
    while (peek()->kind != TK_EOF) {
        int vis = -1; /* -1 未声明(沿用原值),1 public,0 private */
        if (accept("public")) vis = 1;
        else if (accept("private")) vis = 0;
        if (is_ident(peek(), "alias")) {
            next();
            char *alias = expect_ident();
            expect("=");
            Type *ty = declspec();
            expect(";");
            add_alias(alias, ty);
            continue;
        }
        if (accept("extern")) {
            Type *ty = declspec();
            char *nm = expect_ident();
            Func *f  = find_func(nm);
            if (!f) f = add_func(nm);
            f->ret       = ty;
            if (!f->defined) f->is_extern = true; /* 已定义的函数不被 extern 覆盖 */
            parse_params(f, NULL);
            expect(";");
            continue;
        }
        if (accept("interface")) {
            char *nm = expect_ident();
            Type *st = new_class(nm);
            st->is_iface = true;
            st->size     = 16;
            st->align    = 8;
            expect("{");
            while (!accept("}")) {
                Type *ty = declspec();
                char *mn = expect_ident();
                expect("(");
                if (!is_ident(peek(), "this"))
                    die("first parameter of an interface method must be 'this'");
                next();
                Type *ps[16];
                int   np = 0;
                if (accept(",")) {
                    for (;;) {
                        Type *pt = declspec();
                        if (peek()->kind == TK_IDENT) expect_ident();
                        if (np < 16) ps[np++] = pt;
                        if (!accept(",")) break;
                    }
                }
                expect(")");
                expect(";");
                IfaceMethod m = {0};
                m.name    = mn;
                m.ret     = ty;
                m.nparams = np;
                m.params  = xmalloc((size_t)np * sizeof(Type *));
                memcpy(m.params, ps, (size_t)np * sizeof(Type *));
                st->imeths = realloc(st->imeths, sizeof(IfaceMethod) * (size_t)(st->nimeths + 1));
                st->imeths[st->nimeths++] = m;
            }
            expect(";");
            /* 布局就是 { void *self; const Vtbl *vt; } */
            st->nfields = 2;
            st->fields  = xmalloc(2 * sizeof(Field));
            st->fields[0] = (Field){(char *)"self", ptr_to(&ty_void), 0};
            st->fields[1] = (Field){(char *)"vt", ptr_to(&ty_void), 8};
            continue;
        }
        if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], "(") &&
            strcmp(peek()->text, "class") != 0) {
            char *fn = expect_ident();
            Func *f  = find_func(fn);
            if (!f) f = add_func(fn);
            g_locals    = NULL;
            g_sdepth    = 0;
            g_cur_class = NULL;
            parse_params(f, NULL);
            expect("->");
            f->ret = declspec();
            g_pfn = f;
            if (accept(";")) {   /* 只有声明:不产生代码,只定下可见性 */
                if (vis >= 0) f->is_public = (vis == 1);
                continue;
            }
            if (f->defined) die("redefinition of '%s'", f->name);
            f->defined = true;
            f->is_extern = false; /* 有函数体就是定义 */
            if (vis >= 0) f->is_public = (vis == 1); /* 最后写的可见性说了算 */
            f->body   = stmt();
            f->locals = g_locals;
            check_body(f);
            continue;
        }
        if (accept("impl")) {
            char *iface = expect_ident();
            if (!accept("for")) die("impl syntax: impl <Interface> for <Class> { ... }");
            char *tynm = expect_ident();
            Type *it   = find_class(iface);
            Type *st   = find_class(tynm);
            if (!it || !it->is_iface) die("%s is not an interface", iface);
            if (!st || st->is_iface) die("impl is only allowed on a class");
            expect("{");
            ImplGen *ig = xmalloc(sizeof(ImplGen));
            ig->iface   = iface;
            ig->type    = tynm;
            ig->methods = xmalloc(sizeof(char *) * 32);
            ig->vtbl_name = fmt("%s_%s_vtbl", tynm, iface);
            while (!accept("}")) {
                Type *ty = declspec();
                char *mn = expect_ident();
                Func *f  = add_func(fmt("%s_%s_%s", tynm, iface, mn));
                f->is_method = true;
                f->cls       = tynm;
                f->ret       = ty;
                g_locals     = NULL;
                parse_params(f, st);
                g_pfn        = f;
                f->body   = stmt();
                f->locals = g_locals;
                check_body(f);
                if (ig->n < 32) ig->methods[ig->n++] = mn;
            }
            accept(";");
            {
                Func *asf = find_func(fmt("%s_as_%s", tynm, iface));
                if (!asf) asf = add_func(fmt("%s_as_%s", tynm, iface));
                asf->as_wrapper = true;
                asf->ret     = it;
                asf->nparams = 1;
                asf->params  = xmalloc(sizeof(Type *));
                asf->param_names = xmalloc(sizeof(char *));
                asf->params[0] = ptr_to(st);
                asf->param_names[0] = (char *)"p";
            }
            ig->next = g_impls;
            g_impls  = ig;
            continue;
        }
        if (is_ident(peek(), "class") || is_ident(peek(), "struct")) {
            bool  is_class = is_ident(peek(), "class");
            next(); /* class / struct */
            char *nm = expect_ident();
            Type *st = new_class(nm);
            expect("{");
            while (!accept("}")) {
                if (is_class && accept("~")) {
                    char *dn = expect_ident();
                    if (strcmp(dn, nm) != 0)
                        die("destructor must be named ~%s", nm);
                    expect("(");
                    expect(")");
                    expect(";");
                    st->has_dtor = true;
                    continue;
                }
                char *mn;
                Type *fty;
                bool  math_method = false;
                if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], "(")) {
                    mn          = expect_ident(); /* name(...) -> ret */
                    fty         = NULL;
                    math_method = true;
                } else if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
                    mn = expect_ident();
                    next(); /* ':' */
                    fty = declspec();
                } else {
                    fty = declspec();
                    mn  = expect_ident();
                }
                if (is_punct(peek(), "(")) {
                    /* 方法:声明或内联定义 */
                    if (!is_class) die("a struct cannot have methods");
                    Func *f      = add_func(fmt("%s_%s", nm, mn));
                    f->is_method = true;
                    f->cls       = nm;
                    f->ret       = fty;
                    g_locals    = NULL;
                    g_sdepth    = 0;
                    g_cur_class = st;
                    parse_params(f, st);
                    if (math_method) {
                        expect("->");
                        f->ret = declspec();
                    }
                    if (accept(";")) {
                        g_cur_class = NULL;
                        continue;
                    }
                    g_pfn = f;
                    if (f->defined) die("redefinition of '%s'", f->name);
                    f->defined = true;
                    f->is_extern = false; /* 有函数体就是定义 */
        if (vis >= 0) f->is_public = (vis == 1); /* 最后写的可见性说了算 */
                    f->body     = stmt();
                    f->locals   = g_locals;
                    check_body(f);
                    g_cur_class = NULL;
                    continue;
                }
                /* 字段,可能一次声明多个:int a, b; */
                for (;;) {
                    st->fields = realloc(st->fields, sizeof(Field) * (size_t)(st->nfields + 1));
                    Field *fld = &st->fields[st->nfields++];
                    fld->name   = mn;
                    fld->ty     = fty;
                    fld->offset = 0;
                    if (!accept(",")) break;
                    mn = expect_ident();
                }
                expect(";");
            }
            accept(";");
            int off = 0, align = 1;
            for (int i = 0; i < st->nfields; i++) {
                int a = st->fields[i].ty->align;
                if (a > align) align = a;
                off = (off + a - 1) / a * a;
                st->fields[i].offset = off;
                off += st->fields[i].ty->size;
            }
            off = (off + align - 1) / align * align;
            st->size  = off;
            st->align = align;
            continue;
        }

        Type *ty = declspec();
        char *nm = expect_ident();
        if (accept("::")) {
            char *mn = expect_ident();
            char *irn = fmt("%s_%s", nm, mn);
            Func *f   = find_func(irn);
            if (!f) {
                f = add_func(irn);
                f->is_method = true;
                f->cls       = nm;
            }
            f->ret = ty;
            g_locals    = NULL;
            g_cur_class = find_class(nm);
            parse_params(f, g_cur_class);
            g_pfn       = f;
            f->body   = stmt();
            f->locals = g_locals;
            check_body(f);
            g_cur_class = NULL;
            continue;
        }
        Func *f = find_func(nm);
        if (!f) f = add_func(nm);
        f->ret   = ty;
        g_locals = NULL;
        parse_params(f, NULL);
        g_pfn = f;
        if (f->defined) die("redefinition of '%s'", f->name);
        f->defined   = true;
        f->is_extern = false;
        f->body      = stmt();
        f->locals = g_locals;
        check_body(f);
    }
}

/* ================================================================== */
/* 代码生成                                                            */
/* ================================================================== */

static FILE *out;
static int   g_tmp;
static int   g_label;
static bool  g_terminated;
static Func *g_cur;

/* 作用域栈:每个块记下本块里声明过的资源类型局部变量,退出时逆序析构 */
typedef struct {
    Local *v[512];
    int    n;
} Scope;
static Scope g_scopes[64];
static int   g_nscope;

static void emit(const char *f, ...);

/* 无隐式析构:编译器不会替你调用任何 dtor。
 * 需要销毁就显式写 Name_dtor(&x);(或 x.dtor(),如果你自己提供了方法)。 */
static void flush_scope(int i) { (void)i; }
static void flush_all(void) {}

static void emit(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    vfprintf(out, f, ap);
    va_end(ap);
    fputc('\n', out);
}

static char *tmp(void) { return fmt("%%t%d", g_tmp++); }
static char *label(void) { return fmt("L%d", g_label++); }

/* 记录"当前基本块",短路的 phi 需要真实的前驱块 */
static char *g_cur_bb = (char *)"entry";

static void bb(char *l)
{
    emit("%s:", l);
    g_cur_bb = l;
}

static void gen_stmt(Node *n);
static void gen_expr(Node *n);
static void gen_addr(Node *n);

/* 结果通过这两个全局变量传递 */
static char *rv;
static Type *rty;
static bool  rv_is_addr;

/* 循环栈:break 跳 end,continue 跳 cond */
static char *g_brk[64];
static char *g_cnt[64];
static int   g_nloop; /* rv 是地址(左值)还是聚合值 */

static void cast_to(Type *to)
{
    if (!to || !rty) return;
    if (to->kind == rty->kind) return;
    if (to->kind == TY_VOID) return;
    if (to->kind == TY_F64 || rty->kind == TY_F64) {
        char *t = tmp();
        if (to->kind == TY_F64)
            emit("  %s = %s %s %s to double", t, type_is_unsigned(rty) ? "uitofp" : "sitofp", ir_type(rty), rv);
        else
            emit("  %s = %s double %s to %s", t, type_is_unsigned(to) ? "fptoui" : "fptosi", rv, ir_type(to));
        rv  = t;
        rty = to;
        return;
    }
    char *t = tmp();
    if (to->size > rty->size) {
        emit("  %s = %s %s %s to %s", t, type_is_unsigned(rty) ? "zext" : "sext", ir_type(rty), rv, ir_type(to));
    } else if (to->size < rty->size) {
        emit("  %s = trunc %s %s to %s", t, ir_type(rty), rv, ir_type(to));
    } else if (is_int(to) && is_int(rty)) {
        return;
    } else {
        return;
    }
    rv  = t;
    rty = to;
}

static void gen_addr(Node *n)
{
    rv_is_addr = true;
    switch (n->kind) {
    case ND_VAR:
        rv  = n->local->ir;
        rty = ptr_to(n->local->ty);
        return;
    case ND_MEMBER: {
        gen_addr(n->lhs);
        Type *st = n->lhs->ty->kind == TY_PTR ? n->lhs->ty->base : n->lhs->ty;
        char *t  = tmp();
        emit("  %s = getelementptr %s, ptr %s, i32 0, i32 %d", t, ir_type(st), rv, n->field);
        rv  = t;
        rty = ptr_to(n->ty);
        return;
    }
    case ND_INDEX: {
        /* 指针变量要先取值(load),数组才是取地址 */
        if (n->lhs->ty->kind == TY_PTR) gen_expr(n->lhs);
        else gen_addr(n->lhs);
        char *baseptr = rv;
        Type *at      = n->lhs->ty;
        int   is_ptr  = (at->kind == TY_PTR);
        int   is_arr  = (at->kind == TY_ARRAY);
        (void)is_ptr;
        (void)is_arr;
        gen_expr(n->rhs);
        char *idx = rv;
        if (rty->size < 8) {
            char *z = tmp();
            emit("  %s = sext i32 %s to i64", z, idx);
            idx = z;
        }
        char *t = tmp();
        if (at->kind == TY_PTR)
            emit("  %s = getelementptr %s, ptr %s, i64 %s", t, ir_type(at->base), baseptr, idx);
        else
            emit("  %s = getelementptr %s, ptr %s, i64 0, i64 %s", t, ir_type(at), baseptr, idx);
        rv  = t;
        rty = ptr_to(n->ty);
        return;
    }
    case ND_DEREF:
        gen_expr(n->lhs);
        rty = ptr_to(n->ty);
        return;
    default:
        die("expected an lvalue");
    }
}

static void gen_call(Node *n)
{
    char *args[64];
    Type *argt[64];
    int   na = 0;
    for (NodeList *l = n->args; l; l = l->next) {
        gen_expr(l->node);
        if (na < 64) {
            args[na] = rv;
            argt[na] = rty;
            na++;
        }
    }
    /* 显式参数做一次类型对齐 */
    for (int i = 0; i < na && i < n->fn->nparams; i++) {
        rv  = args[i];
        rty = argt[i];
        cast_to(n->fn->params[i]);
        args[i] = rv;
        argt[i] = n->fn->params[i];
    }

    /* 变参:小于 int 的整数必须提升到 i32(C 的默认实参提升) */
    for (int i = n->fn->nparams; i < na; i++) {
        if (is_int(argt[i]) && argt[i]->size < 4) {
            char *x = tmp();
            emit("  %s = %s %s %s to i32", x, type_is_unsigned(argt[i]) ? "zext" : "sext",
                 ir_type(argt[i]), args[i]);
            args[i] = x;
            argt[i] = &ty_i32;
        }
    }

    /* 签名用被调函数的声明(固定参数 + 可选的 ...),不是实参表 */
    char *sig = xmalloc(1024);
    sig[0] = 0;
    strcat(sig, "(");
    for (int i = 0; i < n->fn->nparams; i++) {
        if (i) strcat(sig, ", ");
        strcat(sig, ir_type(n->fn->params[i]));
    }
    if (n->fn->variadic) strcat(sig, n->fn->nparams ? ", ..." : "...");
    strcat(sig, ")");

    char *argv = xmalloc(2048);
    argv[0] = 0;
    for (int i = 0; i < na; i++) {
        if (i) strcat(argv, ", ");
        strcat(argv, ir_type(argt[i]));
        strcat(argv, " ");
        strcat(argv, args[i]);
    }

    if (n->fn->ret->kind == TY_VOID) {
        emit("  call void %s @%s(%s)", sig, n->fn->ir_name, argv);
        rv  = NULL;
        rty = &ty_void;
        return;
    }
    char *t = tmp();
    emit("  %s = call %s %s @%s(%s)", t, ir_type(n->fn->ret), sig, n->fn->ir_name, argv);
    rv  = t;
    rty = n->fn->ret;
    rv_is_addr = (n->fn->ret->kind != TY_STRUCT); /* 结构体返回值是聚合值,不是地址 */
}

static void gen_expr(Node *n)
{
    switch (n->kind) {
    case ND_NUM:
        if (n->ty->kind == TY_PTR) {
            rv  = (char *)"null";
            rty = n->ty;
            return;
        }
        if (n->ty->kind == TY_F64) {
            union { double d; unsigned long long u; } bits;
            bits.d = strtod(n->name, NULL);
            rv  = fmt("0x%016llX", bits.u);
            rty = &ty_f64;
            return;
        }
        rv  = fmt("%lld", n->ival);
        rty = n->ty ? n->ty : &ty_i32;
        return;
    case ND_STR: {
        char *t = tmp();
        emit("  %s = getelementptr [%d x i8], ptr %s, i64 0, i64 0", t, n->slen + 1, n->gname);
        rv  = t;
        rty = ptr_to(&ty_i8);
        return;
    }
    case ND_VAR:
        gen_addr(n);
        if (n->ty->kind == TY_ARRAY) { /* 数组退化成指向首元素的指针 */
            rty = ptr_to(n->ty->base);
            rv_is_addr = false;
            return;
        }
        if (n->ty->kind == TY_STRUCT) return; /* 结构体值只以地址形式使用 */
        {
            char *t = tmp();
            emit("  %s = load %s, ptr %s", t, ir_type(n->ty), rv);
            rv  = t;
            rty = n->ty;
        }
        return;
    case ND_MEMBER:
        gen_addr(n);
        if (n->ty->kind == TY_STRUCT) return;
        {
            char *t = tmp();
            emit("  %s = load %s, ptr %s", t, ir_type(n->ty), rv);
            rv  = t;
            rty = n->ty;
        }
        return;
    case ND_INDEX:
        gen_addr(n);
        if (n->ty->kind == TY_STRUCT) return;
        {
            char *t = tmp();
            emit("  %s = load %s, ptr %s", t, ir_type(n->ty), rv);
            rv  = t;
            rty = n->ty;
            rv_is_addr = false;
        }
        return;
    case ND_DEREF:
        gen_addr(n);
        if (n->ty->kind == TY_STRUCT) return;
        {
            char *t = tmp();
            emit("  %s = load %s, ptr %s", t, ir_type(n->ty), rv);
            rv  = t;
            rty = n->ty;
        }
        return;
    case ND_ADDR:
        gen_addr(n->lhs);
        rty = ptr_to(n->lhs->ty);
        return;
    case ND_ASSIGN: {
        if (n->lhs->ty->kind == TY_STRUCT)
            die("cannot assign a resource type; use move() to transfer ownership");
        gen_addr(n->lhs);
        char *addr = rv;
        Type *lt  = n->lhs->ty;
        gen_expr(n->rhs);
        cast_to(lt);
        if (lt->kind != TY_STRUCT) emit("  store %s %s, ptr %s", ir_type(lt), rv, addr);
        rv  = rv;
        rty = lt;
        return;
    }
    case ND_CALL:
        gen_call(n);
        return;
    case ND_IFACE_CALL: {
        Type *it = n->is_method_call ? (n->lhs->ty->kind == TY_PTR ? n->lhs->ty->base : n->lhs->ty)
                                     : n->lhs->ty;
        if (n->is_method_call) gen_expr(n->lhs);
        else gen_addr(n->lhs);
        char *base = rv;

        char *p0 = tmp();
        emit("  %s = getelementptr %s, ptr %s, i32 0, i32 0", p0, ir_type(it), base);
        char *self = tmp();
        emit("  %s = load ptr, ptr %s", self, p0);
        char *p1 = tmp();
        emit("  %s = getelementptr %s, ptr %s, i32 0, i32 1", p1, ir_type(it), base);
        char *vt = tmp();
        emit("  %s = load ptr, ptr %s", vt, p1);
        char *slot = tmp();
        emit("  %s = getelementptr ptr, ptr %s, i64 %d", slot, vt, n->field);
        char *fnp = tmp();
        emit("  %s = load ptr, ptr %s", fnp, slot);

        char *argv = xmalloc(2048);
        strcpy(argv, "ptr ");
        strcat(argv, self);
        int na = 0;
        for (NodeList *l = n->args; l; l = l->next) {
            gen_expr(l->node);
            if (na < it->imeths[n->field].nparams) {
                cast_to(it->imeths[n->field].params[na]);
            }
            strcat(argv, ", ");
            strcat(argv, ir_type(rty));
            strcat(argv, " ");
            strcat(argv, rv);
            na++;
        }

        if (n->ty->kind == TY_VOID) {
            emit("  call void %s(%s)", fnp, argv);
            rv  = NULL;
            rty = &ty_void;
            return;
        }
        char *t = tmp();
        emit("  %s = call %s %s(%s)", t, ir_type(n->ty), fnp, argv);
        rv  = t;
        rty = n->ty;
        rv_is_addr = (n->ty->kind != TY_STRUCT);
        return;
    }
    case ND_FPTR:
        rv  = fmt("@%s", n->fn->ir_name);
        rty = n->ty;
        rv_is_addr = false;
        return;
    case ND_ICALL: {
        Type *ft = n->local->ty;
        char *p  = tmp();
        emit("  %s = load ptr, ptr %s", p, n->local->ir);

        char *argv = xmalloc(2048);
        argv[0] = 0;
        char *sig = xmalloc(1024);
        sig[0] = 0;
        strcat(sig, "(");
        int i = 0;
        for (NodeList *l = n->args; l; l = l->next, i++) {
            gen_expr(l->node);
            if (i < ft->nparams) cast_to(ft->params[i]);
            if (i) { strcat(argv, ", "); strcat(sig, ", "); }
            strcat(argv, ir_type(rty));
            strcat(argv, " ");
            strcat(argv, rv);
            strcat(sig, ir_type(rty));
        }
        strcat(sig, ")");
        if (ft->ret->kind == TY_VOID) {
            emit("  call void %s%s(%s)", sig, p, argv);
            rv  = NULL;
            rty = &ty_void;
            return;
        }
        char *t = tmp();
        emit("  %s = call %s %s%s(%s)", t, ir_type(ft->ret), sig, p, argv);
        rv  = t;
        rty = ft->ret;
        rv_is_addr = false;
        return;
    }
    case ND_CAST: {
        Type *to = n->ty;
        gen_expr(n->lhs);
        Type *from = rty;
        if (to->kind == TY_F64 || from->kind == TY_F64) {
            cast_to(to);
            return;
        }
        if (to->size == from->size && is_int(to) && is_int(from)) {
            if (to->is_unsigned != from->is_unsigned) { rv = rv; }
            rty = to;
            return;
        }
        if (to->size > from->size) {
            char *t = tmp();
            emit("  %s = %s %s %s to %s", t, type_is_unsigned(from) ? "zext" : "sext",
                 ir_type(from), rv, ir_type(to));
            rv = t;
        } else if (to->size < from->size) {
            char *t = tmp();
            emit("  %s = trunc %s %s to %s", t, ir_type(from), rv, ir_type(to));
            rv = t;
        }
        rty = to;
        rv_is_addr = false;
        return;
    }
    case ND_BNOT: {
        gen_expr(n->lhs);
        char *t = tmp();
        emit("  %s = xor %s %s, -1", t, ir_type(rty), rv);
        rv  = t;
        rty = &ty_i32;
        return;
    }
    case ND_POSTINC:
    case ND_POSTDEC: {
        gen_addr(n->lhs);
        char *addr = rv;
        char *old  = tmp();
        emit("  %s = load %s, ptr %s", old, ir_type(n->lhs->ty), addr);
        char *nw = tmp();
        emit("  %s = %s %s %s, 1", nw, n->kind == ND_POSTINC ? "add" : "sub",
             ir_type(n->lhs->ty), old);
        emit("  store %s %s, ptr %s", ir_type(n->lhs->ty), nw, addr);
        rv  = old;
        rty = n->lhs->ty;
        rv_is_addr = false;
        return;
    }
    case ND_COND: {
        char *tL = label(), *eL = label(), *endL = label();
        gen_expr(n->cond);
        char *c = tmp();
        emit("  %s = icmp ne i32 %s, 0", c, rv);
        emit("  br i1 %s, label %%%s, label %%%s", c, tL, eL);
        bb(tL);
        gen_expr(n->then);
        char *tv = rv, *tp = g_cur_bb;
        emit("  br label %%%s", endL);
        bb(eL);
        gen_expr(n->els);
        char *ev = rv, *ep = g_cur_bb;
        emit("  br label %%%s", endL);
        bb(endL);
        char *p = tmp();
        emit("  %s = phi i32 [ %s, %%%s ], [ %s, %%%s ]", p, tv, tp, ev, ep);
        rv  = p;
        rty = n->ty;
        rv_is_addr = false;
        return;
    }
    case ND_NEG: {
        gen_expr(n->lhs);
        char *t = tmp();
        emit("  %s = sub i32 0, %s", t, rv);
        rv  = t;
        rty = &ty_i32;
        return;
    }
    case ND_LAND:
    case ND_LOR: {
        char *rhsL = label(), *endL = label();
        gen_expr(n->lhs);
        char *c1 = tmp();
        emit("  %s = icmp ne i32 %s, 0", c1, rv);
        char *pred1 = g_cur_bb;
        if (n->kind == ND_LAND) emit("  br i1 %s, label %%%s, label %%%s", c1, rhsL, endL);
        else emit("  br i1 %s, label %%%s, label %%%s", c1, endL, rhsL);
        bb(rhsL);
        gen_expr(n->rhs);
        char *c2 = tmp();
        emit("  %s = icmp ne i32 %s, 0", c2, rv);
        char *z = tmp();
        emit("  %s = zext i1 %s to i32", z, c2);
        char *pred2 = g_cur_bb;
        emit("  br label %%%s", endL);
        bb(endL);
        char *p = tmp();
        int   lv = (n->kind == ND_LAND) ? 0 : 1;
        emit("  %s = phi i32 [ %d, %%%s ], [ %s, %%%s ]", p, lv, pred1, z, pred2);
        rv  = p;
        rty = &ty_i32;
        rv_is_addr = false;
        return;
    }
    default:
        break;
    }


    /* 二元运算:把窄的一边提升到宽的一边 */
    gen_expr(n->lhs);
    char *l  = rv;
    Type *lt = rty;
    gen_expr(n->rhs);
    char *r  = rv;
    Type *rt = rty;
    if ((n->kind == ND_EQ || n->kind == ND_NE) && lt->kind != rt->kind) {
        if (lt->kind == TY_PTR && (strcmp(r, "0") == 0 || strcmp(r, "null") == 0)) { r = (char *)"null"; rt = lt; }
        else if (rt->kind == TY_PTR && (strcmp(l, "0") == 0 || strcmp(l, "null") == 0)) { l = (char *)"null"; lt = rt; }
        else if (lt->kind == TY_PTR && rt->kind == TY_PTR) { rt = lt; }
    }    if (n->kind != ND_ADD && n->kind != ND_SUB) { }
    int ptrmath = (n->kind == ND_ADD || n->kind == ND_SUB) && (lt->kind == TY_PTR || rt->kind == TY_PTR);
    if (!ptrmath && lt->size > rt->size) {
        char *x = tmp();
        emit("  %s = %s %s %s to %s", x, type_is_unsigned(rt) ? "zext" : "sext", ir_type(rt), r, ir_type(lt));
        r  = x;
        rt = lt;
    } else if (!ptrmath && rt->size > lt->size) {
        char *x = tmp();
        emit("  %s = %s %s %s to %s", x, type_is_unsigned(lt) ? "zext" : "sext", ir_type(lt), l, ir_type(rt));
        l  = x;
        lt = rt;
    }
    if ((n->kind == ND_ADD || n->kind == ND_SUB) &&
        ((lt->kind == TY_PTR && is_int(rt)) || (is_int(lt) && rt->kind == TY_PTR))) {
        char *p   = lt->kind == TY_PTR ? l : r;
        char *idx = lt->kind == TY_PTR ? r : l;
        Type *et  = lt->kind == TY_PTR ? lt->base : rt->base;
        char *t   = tmp();
        Type *it  = lt->kind == TY_PTR ? rt : lt;
        if (it->size < 8) {
            char *x = tmp();
            emit("  %s = sext %s %s to i64", x, ir_type(it), idx);
            idx = x;
        }
        if (n->kind == ND_SUB && lt->kind == TY_PTR) {
            char *neg = tmp();
            emit("  %s = sub i64 0, %s", neg, idx);
            idx = neg;
        }
        emit("  %s = getelementptr %s, ptr %s, i64 %s", t, ir_type(et), p, idx);
        rv  = t;
        rty = lt->kind == TY_PTR ? lt : rt;
        return;
    }
    if (n->kind == ND_SUB && lt->kind == TY_PTR && rt->kind == TY_PTR) {
        char *a   = tmp();
        char *b   = tmp();
        char *d   = tmp();
        char *q   = tmp();
        emit("  %s = ptrtoint ptr %s to i64", a, l);
        emit("  %s = ptrtoint ptr %s to i64", b, r);
        emit("  %s = sub i64 %s, %s", d, a, b);
        emit("  %s = sdiv i64 %s, %lld", q, d, (long long)(lt->base->size ? lt->base->size : 1));
        rv  = q;
        rty = &ty_i64;
        return;
    }
    if (lt->kind == TY_F64 || rt->kind == TY_F64) {
        if (lt->kind != TY_F64) {
            char *x = tmp();
            emit("  %s = %s %s %s to double", x, type_is_unsigned(lt) ? "uitofp" : "sitofp", ir_type(lt), l);
            l = x;
            lt = &ty_f64;
        }
        if (rt->kind != TY_F64) {
            char *x = tmp();
            emit("  %s = %s %s %s to double", x, type_is_unsigned(rt) ? "uitofp" : "sitofp", ir_type(rt), r);
            r = x;
            rt = &ty_f64;
        }
        char *ft = tmp();
        switch (n->kind) {
        case ND_ADD: emit("  %s = fadd double %s, %s", ft, l, r); break;
        case ND_SUB: emit("  %s = fsub double %s, %s", ft, l, r); break;
        case ND_MUL: emit("  %s = fmul double %s, %s", ft, l, r); break;
        case ND_DIV: emit("  %s = fdiv double %s, %s", ft, l, r); break;
        case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE: {
            const char *pred = n->kind == ND_EQ ? "oeq"
                             : n->kind == ND_NE ? "one"
                             : n->kind == ND_LT ? "olt"
                             : n->kind == ND_LE ? "ole"
                             : n->kind == ND_GT ? "ogt" : "oge";
            char *c = tmp();
            emit("  %s = fcmp %s double %s, %s", c, pred, l, r);
            char *z = tmp();
            emit("  %s = zext i1 %s to i32", z, c);
            rv  = z;
            rty = &ty_i32;
            return;
        }
        default: die("this operator is not defined for double");
        }
        rv  = ft;
        rty = &ty_f64;
        return;
    }
    char *t = tmp();
    int   u = type_is_unsigned(lt);
    switch (n->kind) {
    case ND_AND: emit("  %s = and %s %s, %s", t, ir_type(lt), l, r); break;
    case ND_OR:  emit("  %s = or %s %s, %s", t, ir_type(lt), l, r); break;
    case ND_XOR: emit("  %s = xor %s %s, %s", t, ir_type(lt), l, r); break;
    case ND_SHL: emit("  %s = shl %s %s, %s", t, ir_type(lt), l, r); break;
    case ND_SHR: emit("  %s = %s %s %s, %s", t, u ? "lshr" : "ashr", ir_type(lt), l, r); break;
    case ND_ADD: emit("  %s = add %s %s, %s", t, ir_type(lt), l, r); break;
    case ND_SUB: emit("  %s = sub %s %s, %s", t, ir_type(lt), l, r); break;
    case ND_MUL: emit("  %s = mul %s %s, %s", t, ir_type(lt), l, r); break;
    case ND_DIV: emit("  %s = %s %s %s, %s", t, u ? "udiv" : "sdiv", ir_type(lt), l, r); break;
    case ND_MOD: emit("  %s = %s %s %s, %s", t, u ? "urem" : "srem", ir_type(lt), l, r); break;
    case ND_EQ:  emit("  %s = icmp eq %s %s, %s", t, ir_type(lt), l, r); break;
    case ND_NE:  emit("  %s = icmp ne %s %s, %s", t, ir_type(lt), l, r); break;
    case ND_LT:  emit("  %s = icmp %s %s %s, %s", t, u ? "ult" : "slt", ir_type(lt), l, r); break;
    case ND_LE:  emit("  %s = icmp %s %s %s, %s", t, u ? "ule" : "sle", ir_type(lt), l, r); break;
    case ND_GT:  emit("  %s = icmp %s %s %s, %s", t, u ? "ugt" : "sgt", ir_type(lt), l, r); break;
    case ND_GE:  emit("  %s = icmp %s %s %s, %s", t, u ? "uge" : "sge", ir_type(lt), l, r); break;
    default: die("unknown binary operator %d", n->kind);
    }
    if (n->kind >= ND_EQ && n->kind <= ND_GE) {
        char *u = tmp();
        emit("  %s = zext i1 %s to i32", u, t);
        rv  = u;
        rty = &ty_i32;
    } else {
        rv  = t;
        rty = lt;
    }
}

static void gen_stmt(Node *n)
{
    if (g_terminated) return;
    switch (n->kind) {
    case ND_BLOCK: {
        if (g_nscope >= 63) die("scopes nested too deeply");
        int my = g_nscope++;
        g_scopes[my].n = 0;
        for (NodeList *l = n->list; l; l = l->next) gen_stmt(l->node);
        if (!g_terminated) flush_scope(my);
        g_nscope--;
        return;
    }
    case ND_EXPR:
        gen_expr(n->lhs);
        return;
    case ND_DECL: {
        Local *l = n->local;
        if (n->ty->kind == TY_STRUCT) {
            /* 结构体:只支持 move 初始化,或留空(全零) */
            if (!n->rhs) {
                if (l->ty->kind == TY_STRUCT || l->ty->kind == TY_ARRAY)
                    emit("  store %s zeroinitializer, ptr %s", ir_type(l->ty), l->ir);
            } else if (n->rhs->kind == ND_MOVE) {
                gen_addr(n->rhs->lhs);
                char *src = rv;
                emit("  call void @llvm.memcpy.p0.p0.i64(ptr align 8 %s, ptr align 8 %s, i64 %d, i1 false)",
                     l->ir, src, l->ty->size);
                emit("  call void @llvm.memset.p0.i64(ptr align 8 %s, i8 0, i64 %d, i1 false)", src,
                     l->ty->size);
            } else {
                gen_expr(n->rhs);
                if (rv_is_addr) {
                    emit("  call void @llvm.memcpy.p0.p0.i64(ptr align 8 %s, ptr align 8 %s, i64 %d, i1 false)",
                         l->ir, rv, l->ty->size);
                } else {
                    emit("  store %s %s, ptr %s", ir_type(l->ty), rv, l->ir);
                }
            }
        } else if (n->rhs) {
            gen_expr(n->rhs);
            cast_to(n->ty);
            emit("  store %s %s, ptr %s", ir_type(n->ty), rv, l->ir);
        }
        if (l->ty->kind == TY_STRUCT && l->ty->has_dtor) {
            if (g_nscope == 0) die("internal error: resource declared outside any scope");
            Scope *s = &g_scopes[g_nscope - 1];
            if (s->n < 512) s->v[s->n++] = l;
        }
        return;
    }
    case ND_RETURN:
        if (n->lhs) {
            gen_expr(n->lhs);
            cast_to(g_cur->ret);
            char *v = rv; /* 值先算完,再跑析构 */
            flush_all();
            emit("  ret %s %s", ir_type(g_cur->ret), v);
        } else {
            flush_all();
            emit("  ret void");
        }
        g_terminated = true;
        return;
    case ND_IF: {
        char *c  = label();
        char *t  = label();
        char *e  = label();
        gen_expr(n->cond);
        char *cv = tmp();
        emit("  %s = icmp ne i32 %s, 0", cv, rv);
        emit("  br i1 %s, label %%%s, label %%%s", cv, t, e);
        bb(t);
        gen_stmt(n->then);
        if (!g_terminated) emit("  br label %%%s", c);
        g_terminated = false;
        bb(e);
        if (n->els) gen_stmt(n->els);
        if (!g_terminated) emit("  br label %%%s", c);
        g_terminated = false;
        bb(c);
        g_terminated = false;
        return;
    }
    case ND_FOR: {
        char *condL = label(), *bodyL = label(), *stepL = label(), *endL = label();
        if (g_nscope >= 63) die("scopes nested too deeply");
        int my = g_nscope++;
        g_scopes[my].n = 0;
        if (n->lhs) gen_stmt(n->lhs);
        emit("  br label %%%s", condL);
        bb(condL);
        if (n->cond) {
            gen_expr(n->cond);
            char *cv = tmp();
            emit("  %s = icmp ne i32 %s, 0", cv, rv);
            emit("  br i1 %s, label %%%s, label %%%s", cv, bodyL, endL);
        } else {
            emit("  br label %%%s", bodyL);
        }
        bb(bodyL);
        g_brk[g_nloop] = endL;
        g_cnt[g_nloop] = stepL;
        g_nloop++;
        gen_stmt(n->then);
        g_nloop--;
        if (!g_terminated) emit("  br label %%%s", stepL);
        g_terminated = false;
        bb(stepL);
        if (n->rhs) gen_expr(n->rhs);
        emit("  br label %%%s", condL);
        bb(endL);
        flush_scope(my);
        g_nscope--;
        g_terminated = false;
        return;
    }
    case ND_BREAK:
        if (g_nloop == 0) type_err(n->line, "'break' outside a loop");
        emit("  br label %%%s", g_brk[g_nloop - 1]);
        g_terminated = true;
        return;
    case ND_CONTINUE:
        if (g_nloop == 0) type_err(n->line, "'continue' outside a loop");
        emit("  br label %%%s", g_cnt[g_nloop - 1]);
        g_terminated = true;
        return;
    case ND_DOWHILE: {
        char *body = label();
        char *cond = label();
        char *end  = label();
        emit("  br label %%%s", body);
        bb(body);
        g_brk[g_nloop] = end;
        g_cnt[g_nloop] = cond;
        g_nloop++;
        gen_stmt(n->then);
        g_nloop--;
        if (!g_terminated) emit("  br label %%%s", cond);
        g_terminated = false;
        bb(cond);
        gen_expr(n->cond);
        char *cv = tmp();
        emit("  %s = icmp ne i32 %s, 0", cv, rv);
        emit("  br i1 %s, label %%%s, label %%%s", cv, body, end);
        g_terminated = false;
        bb(end);
        g_terminated = false;
        return;
    }
    case ND_WHILE: {
        char *cond = label();
        char *body = label();
        char *end  = label();
        emit("  br label %%%s", cond);
        bb(cond);
        gen_expr(n->cond);
        char *cv = tmp();
        emit("  %s = icmp ne i32 %s, 0", cv, rv);
        emit("  br i1 %s, label %%%s, label %%%s", cv, body, end);
        bb(body);
        g_brk[g_nloop] = end;
        g_cnt[g_nloop] = cond;
        g_nloop++;
        gen_stmt(n->then);
        g_nloop--;
        if (!g_terminated) emit("  br label %%%s", cond);
        g_terminated = false;
        bb(end);
        g_terminated = false;
        return;
    }
    default:
        die("unknown statement %d", n->kind);
    }
}

static void emit_func(Func *f)
{
    if (f->as_wrapper) return;
    if (f->is_extern || !f->body) {
        /* declare */
        fprintf(out, "declare %s @%s(", ir_type(f->ret), f->ir_name);
        for (int i = 0; i < f->nparams; i++) {
            if (i) fprintf(out, ", ");
            fprintf(out, "%s", ir_type(f->params[i]));
        }
        if (f->variadic) fprintf(out, "%s...", f->nparams ? ", " : "");
        fprintf(out, ")\n");
        return;
    }

    fprintf(out, "define %s @%s(", ir_type(f->ret), f->ir_name);
    for (int i = 0; i < f->nparams; i++)
        fprintf(out, "%s%s %%p%d", i ? ", " : "", ir_type(f->params[i]), i);
    fprintf(out, ") {\n");
    bb((char *)"entry");

    g_nscope = 0;
    g_tmp = 0;
    g_label = 0;
    g_terminated = false;
    g_cur = f;

    /* 参数已经在解析时进过 f->locals,这里只把所有局部变量 alloca 出来 */
    for (Local *l = f->locals; l; l = l->next)
        emit("  %s = alloca %s", l->ir, ir_type(l->ty));
    for (int i = 0; i < f->nparams; i++) {
        if (!f->param_names[i]) continue;
        Local *l = NULL;
        for (Local *x = f->locals; x; x = x->next)
            if (strcmp(x->name, f->param_names[i]) == 0) { l = x; break; }
        if (l) emit("  store %s %%p%d, ptr %s", ir_type(l->ty), i, l->ir);
    }

    /* 解析时的局部变量表与本函数对齐 */
    g_locals = f->locals;

    gen_stmt(f->body);

    if (!g_terminated) {
        if (f->ret->kind == TY_VOID) emit("  ret void");
        else emit(f->ret->kind == TY_PTR || f->ret->kind == TY_FUNC ? "  ret %s null" : "  ret %s 0", ir_type(f->ret));
    }
    fprintf(out, "}\n");
}

static char *read_entire(const char *path, long *out_sz)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) die("cannot open %s", path);
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *src = xmalloc((size_t)sz + 1);
    if (fread(src, 1, (size_t)sz, fp) != (size_t)sz) die("failed to read %s", path);
    fclose(fp);
    src[sz] = 0;
    if (out_sz) *out_sz = sz;
    return src;
}

static char *preprocess(const char *path);

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static bool is_directory(const char *p)
{
    struct stat st;
    if (stat(p, &st) != 0) return false;
    return (st.st_mode & S_IFMT) == S_IFDIR;
}

/* 一个目录 = 一个 package:目录里所有 .clsp 编成一个单元,共用一个命名空间 */
static char *load_package(const char *dir, bool no_pp)
{
    DIR *d = opendir(dir);
    if (!d) die("cannot open directory %s", dir);
    char **names = NULL;
    int    n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t L = strlen(e->d_name);
        if (L <= 5 || strcmp(e->d_name + L - 5, ".clsp") != 0) continue;
        names = realloc(names, sizeof(char *) * (size_t)(n + 1));
        names[n++] = fmt("%s/%s", dir, e->d_name);
    }
    closedir(d);
    /* 被别的成员 #include 的文件不再作为成员加入,避免重复定义 */
    char **keep = NULL;
    int    nk = 0;
    for (int i = 0; i < n; i++) {
        char *txt = read_entire(names[i], NULL);
        bool  inc = false;
        for (int j = 0; j < n; j++) {
            if (i == j) continue;
            char *other = read_entire(names[j], NULL);
            const char *base = strrchr(names[i], '/');
            base = base ? base + 1 : names[i];
            if (strstr(other, base) && strstr(other, "#include")) inc = true;
            free(other);
            if (inc) break;
        }
        free(txt);
        if (!inc) {
            keep = realloc(keep, sizeof(char *) * (size_t)(nk + 1));
            keep[nk++] = names[i];
        }
    }
    if (nk > 0) { names = keep; n = nk; }
    if (n == 0) die("package %s contains no .clsp files", dir);
    qsort(names, (size_t)n, sizeof(char *), cmp_str);

    size_t total = 0;
    char **parts = xmalloc(sizeof(char *) * (size_t)n);
    for (int i = 0; i < n; i++) {
        parts[i] = no_pp ? read_entire(names[i], NULL) : preprocess(names[i]);
        total += strlen(parts[i]);
    }
    char *all = xmalloc(total + 4096);
    all[0] = 0;
    /* package 内 extern 声明统一提到最前:这样谁先被读到都能用 */
    for (int i = 0; i < n; i++) {
        const char *p = parts[i];
        while (*p) {
            const char *e = strchr(p, '\n');
            if (!e) e = p + strlen(p);
            if (strncmp(p, "extern ", 7) == 0) {
                size_t L = (size_t)(e - p);
                memcpy(all + strlen(all), p, L);
                strcat(all, "\n");
            }
            p = (*e == '\n') ? e + 1 : e;
        }
    }
    for (int i = 0; i < n; i++) strcat(all, parts[i]);
    return all;
}

/* 预处理直接借 clang -E:宏、#include、条件编译全都免费拿到。
 * 我们的语法(# class / :: / ~T)对预处理器只是 token,不会被改动。 */
static char *preprocess(const char *path)
{
    char cmd[4096];
    char tmp[2048];
    snprintf(tmp, sizeof tmp, "%s.i", path);
    /* 允许 #include 相对源文件目录、当前目录、以及源码根(std/)解析 */
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    for (int i = (int)strlen(dir) - 1; i > 0; i--)
        if (dir[i] == '/' || dir[i] == '\\') { dir[i] = 0; break; }
    snprintf(cmd, sizeof cmd, "clang -E -I\"%s\" -I\"%s/..\" -I. -x c \"%s\" -o \"%s\"", dir, dir, path, tmp);
    if (system(cmd) != 0) die("preprocessing failed (clang -E); clang must be on PATH");
    return read_entire(tmp, NULL);
}

int main(int argc, char **argv)
{
    const char *input = NULL;
    const char *output = NULL;
    bool        no_pp = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) output = argv[++i];
        else if (strcmp(argv[i], "--no-pp") == 0) no_pp = true;
        else if (!input) input = argv[i];
    }
    if (!input) {
        fprintf(stderr, "usage: clasp <file.clsp> [-o out.exe] [--no-pp]\n");
        return 2;
    }

    g_file = input;
    bool is_pkg = is_directory(input);
    if (!is_pkg) {
        /* 编译单元是 package:单文件不能直接编,要编它所在的目录 */
        char dir[1024];
        snprintf(dir, sizeof dir, "%s", input);
        for (int i = (int)strlen(dir) - 1; i > 0; i--)
            if (dir[i] == '/' || dir[i] == '\\') { dir[i] = 0; break; }
        die("the compilation unit is a package, not a file -- compile the directory: clasp %s", dir);
    }
    char *src    = is_pkg ? load_package(input, no_pp)
                          : (no_pp ? read_entire(input, NULL) : preprocess(input));

    lex(src, input);
    parse_top();

    char ll[1024];
    if (is_pkg) {
        char d[1024];
        snprintf(d, sizeof d, "%s", input);
        size_t L = strlen(d);
        while (L > 1 && (d[L - 1] == '/' || d[L - 1] == '\\')) d[--L] = 0;
        snprintf(ll, sizeof ll, "%s/package.ll", d);
    } else {
        snprintf(ll, sizeof ll, "%s.ll", input);
    }
    out = fopen(ll, "wb");
    if (!out) die("cannot write %s", ll);

    fprintf(out, "target triple = \"x86_64-pc-windows-msvc\"\n\n");
    for (int i = 0; i < g_nclasses; i++) {
        Type *t = g_classes[i];
        if (t->nfields == 0) {
            fprintf(out, "%%%s = type { i8 }\n", t->name);
            continue;
        }
        fprintf(out, "%%%s = type { ", t->name);
        for (int k = 0; k < t->nfields; k++)
            fprintf(out, "%s%s", k ? ", " : "", ir_type(t->fields[k].ty));
        fprintf(out, " }\n");
    }
    fprintf(out, "\n");
    /* 字符串常量:[len+1 x i8],末尾补 0 */
    for (int i = 0; i < g_nstrlits; i++) {
        fprintf(out, "%s = private constant [%d x i8] c\"", g_strlits[i].name,
                g_strlits[i].len + 1);
        for (int k = 0; k < g_strlits[i].len; k++) {
            unsigned char c = (unsigned char)g_strlits[i].bytes[k];
            if (c >= 32 && c < 127 && c != '"' && c != '\\') fputc(c, out);
            else fprintf(out, "\\%02X", c);
        }
        fprintf(out, "\\00\"\n");
    }
    fprintf(out, "\n");
    /* vtable + as 函数 */
    for (ImplGen *g = g_impls; g; g = g->next) {
        Type *it = find_class(g->iface);
        if (!it) continue;
        fprintf(out, "@%s = private constant [%d x ptr] [", g->vtbl_name, it->nimeths);
        for (int i = 0; i < it->nimeths; i++) {
            char *fn = fmt("%s_%s_%s", g->type, g->iface, it->imeths[i].name);
            if (!find_func(fn)) die("impl %s for %s is missing method %s", g->iface, g->type, it->imeths[i].name);
            fprintf(out, "%sptr @%s", i ? ", " : "", fn);
        }
        fprintf(out, "]\n");
        fprintf(out, "define %%%s @%s_as_%s(ptr %%p) {\n", g->iface, g->type, g->iface);
        fprintf(out, "  %%s0 = insertvalue %%%s poison, ptr %%p, 0\n", g->iface);
        fprintf(out, "  %%vt = getelementptr [%d x ptr], ptr @%s, i64 0, i64 0\n", it->nimeths,
                g->vtbl_name);
        fprintf(out, "  %%s1 = insertvalue %%%s %%s0, ptr %%vt, 1\n", g->iface);
        fprintf(out, "  ret %%%s %%s1\n}\n", g->iface);
    }
    fprintf(out, "\n");

    for (Func *f = g_funcs; f; f = f->next) emit_func(f);

    fclose(out);

    /* main 的数量决定产物:1 个 -> exe,0 个 -> obj(库),多个 -> 报错 */
    int nmain = 0;
    for (Func *f = g_funcs; f; f = f->next)
        if (f->defined && strcmp(f->name, "main") == 0) nmain++;
    if (nmain > 1) die("package has %d main() definitions, at most one is allowed", nmain);

    /* 默认输出:与源文件同名的 .exe */
    char exebuf[1024];
    if (!output) {
        snprintf(exebuf, sizeof exebuf, "%s", input);
        char *dot = strrchr(exebuf, '.');
        if (dot) *dot = 0;
        strncat(exebuf, ".exe", sizeof exebuf - strlen(exebuf) - 1);
        output = exebuf;
    }
    char cmd[4096];
    if (nmain == 0) {
        /* 没有入口:这是一个库,只产出目标文件 */
        char obj[1024];
        snprintf(obj, sizeof obj, "%s.obj", input);
        snprintf(cmd, sizeof cmd, "clang -c \"%s\" -o \"%s\" -Wno-override-module", ll, obj);
        fprintf(stderr, "clasp: no main() in this package -- compiled to %s (library)\n", obj);
        return system(cmd) == 0 ? 0 : 1;
    }
    snprintf(cmd, sizeof cmd, "clang \"%s\" -o \"%s\" -Wno-override-module", ll, output);
    printf("%s\n", cmd);
    int rc = system(cmd);
    return rc == 0 ? 0 : 1;
}