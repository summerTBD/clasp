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

enum { TY_VOID, TY_I8, TY_I16, TY_I32, TY_I64, TY_PTR, TY_STRUCT, TY_ARRAY, TY_FUNC, TY_F64, TY_F32 };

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
    std::vector<Field> fields;

    int    alen;      /* 数组长度 */
    Type  *ret;       /* TY_FUNC:返回类型 */
    Type **params;    /* TY_FUNC:参数类型 */
    int    nparams;
    int    variadic;
    bool   has_dtor;  /* class 里写了 ~Name();资源类型 */
    bool   is_unsigned;
    bool   is_const;
    bool   is_char;   /* char 是独立类型:不能和整数隐式互转 */
    bool   is_bool;   /* 4 字节,和 int 同 ABI;赋值时归一化成 0/1 */
    bool   is_iface;  /* interface:{ void *self; const Vtbl *vt; } */
    std::vector<struct IfaceMethod> imeths;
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
static Type ty_f32  = {.kind = TY_F32, .size = 4, .align = 4, .name = (char *)"float"};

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
    case TY_F32: return "float";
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
    case TY_F32: return (char *)"float";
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

