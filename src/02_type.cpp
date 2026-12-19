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
    if (strcmp(peek()->text, "var") == 0 || strcmp(peek()->text, "const") == 0 ||
        strcmp(peek()->text, "constexpr") == 0 || strcmp(peek()->text, "pure") == 0 ||
        strcmp(peek()->text, "readonly") == 0 || strcmp(peek()->text, "inline") == 0 ||
        strcmp(peek()->text, "volatile") == 0)
        die("'%s' is a keyword and cannot be used as a name", peek()->text);
    return next()->text;
}

/* ================================================================== */
/* 类型                                                                */
/* ================================================================== */

enum { TY_VOID, TY_I8, TY_I16, TY_I32, TY_I64, TY_PTR, TY_STRUCT, TY_ARRAY, TY_FUNC, TY_F64, TY_F32, TY_RUNE };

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
    char  *sym;       /* 编译器内部名:class/interface = $<name>;struct = <name>(不修饰) */
    char  *gbase;     /* 泛型类实例的基类名;不是实例则为 NULL */
    std::vector<Type *> gargs;
    bool   is_class;  /* class(有方法) vs struct(C struct) */
    bool   is_union;  /* C union: fields share offset 0 */
    int    pack;      /* C pragma-pack cap for fields; 0 = natural */
    int    align_override; /* explicit @[align(N)] on a record; 0 = none */
    bool   is_public; /* type visible to importing packages */
    const char *pkg;  /* owning package (NULL for compiler-built types) */
    Type  *base;
    std::vector<Field> fields;

    int    alen;      /* 数组长度 */
    Type  *ret;       /* TY_FUNC:返回类型 */
    Type **params;    /* TY_FUNC:参数类型 */
    int    nparams;
    int    variadic;
    bool   is_unsigned;
    bool   is_const;
    bool   is_volatile; /* volatile-qualified lvalue: accesses are observable */
    bool   is_char;   /* char 是独立类型:不能和整数隐式互转 */
    bool   is_bool;   /* bool(i32) 或 c_bool(i8);赋值时归一化成 0/1 */
    bool   is_any;    /* 内建装箱类型 any: { i32 tag; i64 payload; } */
    bool   is_iface;  /* interface:{ void *self; const Vtbl *vt; } */
    bool   is_tparam; /* 泛型函数签名模式里的占位类型 T */
    bool   is_self;   /* 接口签名里的 Self 占位类型(复制后仍保留) */
    std::vector<struct IfaceMethod> imeths;
    int                 nimeths;
};

typedef struct IfaceMethod IfaceMethod;
struct IfaceMethod {
    char *name;
    Type *ret;
    Type **params; /* 不含 this */
    int    nparams;
    bool   is_pure;
    bool   is_readonly;
};

/* impl 生成物:每个 (Interface, Type) 一张 vtable + 一个 as 函数 */
typedef struct ImplGen {
    char  *iface;
    char  *type;
    char  *type_seg;  /* 符号里的类型段:$$<len>_<typekey> */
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
static Type ty_rune = {.kind = TY_RUNE, .size = 4, .align = 4, .name = (char *)"rune", .is_unsigned = true};
static Type ty_bool = {.kind = TY_I32, .size = 4, .align = 4, .name = (char *)"bool", .is_bool = true};

/* Built-in any: a plain 16-byte aggregate { i32 tag; i64 payload; }.
 * Keeping it as a TY_STRUCT lets the existing aggregate copy/call/ABI paths
 * carry it; parser/coercion and the two CIR ANY ops enforce its semantics. */
static Type *any_type()
{
    static Type *t = NULL;
    if (!t) {
        t = xmalloc(sizeof(Type));
        t->kind  = TY_STRUCT;
        t->size  = 16;
        t->align = 8;
        t->name  = (char *)"any";
        t->sym   = (char *)"$any";
        t->is_any = true;
        t->fields.push_back(Field{(char *)"tag", &ty_i32, 0});
        t->fields.push_back(Field{(char *)"payload", &ty_i64, 8});
    }
    return t;
}

static Type *ptr_to(Type *base)
{
    Type *t = xmalloc(sizeof(Type));
    t->kind = TY_PTR;
    t->size = 8;
    t->align = 8;
    t->base = base;
    t->name = (char *)"ptr";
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
    case TY_RUNE: return "i32";
    case TY_PTR: return "ptr";
    case TY_STRUCT: return fmt("%%%s", t->sym ? t->sym : t->name);
    case TY_ARRAY: return fmt("[%d x %s]", t->alen, ir_type(t->base));
    case TY_FUNC: return "ptr";
    }
    return "i32";
}

static bool is_int(Type *t)
{
    return t->kind == TY_I8 || t->kind == TY_I16 || t->kind == TY_I32 || t->kind == TY_I64;
}

/* Basic scalar types that may be boxed into `any`. Pointers, arrays, structs
 * and classes are deliberately excluded in this first version. */
static bool is_any_boxable(Type *t)
{
    if (!t) return false;
    return t->kind == TY_I8 || t->kind == TY_I16 || t->kind == TY_I32 ||
           t->kind == TY_I64 || t->kind == TY_F32 || t->kind == TY_F64 ||
           t->kind == TY_RUNE;
}

static bool type_is_unsigned(Type *t)
{
    return t && t->is_unsigned;
}

/* C99 整数提升：小于 int 的整数提升为 int；其余保持不变。 */
static Type *type_promote_int(Type *t)
{
    if (!t) return t;
    if (t->kind == TY_I8 || t->kind == TY_I16) return &ty_i32;
    return t;
}

/* 内置整数的同宽 unsigned 版本；不改变布局和位宽。 */
static Type *type_unsigned_variant(Type *t)
{
    if (!is_int(t) || t->is_unsigned) return t;
    Type *u = (Type *)xmalloc(sizeof(Type));
    *u = *t;
    u->is_unsigned = true;
    return u;
}

/* C99 usual arithmetic conversions（内置有符号/无符号整数）。 */
static Type *type_usual_arith_int(Type *a, Type *b)
{
    a = type_promote_int(a);
    b = type_promote_int(b);
    if (!is_int(a) || !is_int(b)) return a;
    if (a->size == b->size) {
        if (a->is_unsigned || b->is_unsigned)
            return type_unsigned_variant(a->is_unsigned ? a : b);
        return a;
    }
    Type *big = a->size > b->size ? a : b;
    /* 位宽更大的 signed 可以容纳更窄的 signed/unsigned；big 若为 unsigned
     * 则结果仍为 unsigned。 */
    return big;
}

/* 真正的 C struct(不是 class/interface):布局和传参都按 C ABI */
static bool is_c_struct(Type *t)
{
    return t && t->kind == TY_STRUCT && !t->is_class && !t->is_iface;
}

/* A C aggregate whose field positions cannot be represented by LLVM's
 * naturally laid-out struct type: unions, packed records, or over-aligned
 * records. Both backends lower these to an aligned byte carrier type and use
 * explicit field offsets for member access. */
static bool type_is_raw_aggregate(Type *t)
{
    return t && t->kind == TY_STRUCT && !t->is_class && !t->is_iface &&
           (t->is_union || t->pack > 0 || t->align_override > 0);
}

/* ---------------- 类型名与诊断 ---------------- */

static const char *type_name(Type *t);

/* 诊断显示:内部路径 ns$Class → ns::Class */
static const char *pretty_path(const char *s)
{
    if (!s) return "?";
    if (!strchr(s, '$')) return s;
    std::string r;
    for (const char *p = s; *p; p++) {
        if (*p == '$') r += "::";
        else r += *p;
    }
    return fmt("%s", r.c_str());
}

/* 诊断里用的简短类型名(泛型实例显示成 Box<int>,不显示内部符号名) */
static const char *type_brief(Type *t)
{
    if (!t) return "<none>";
    if (t->is_any) return "any";
    if (t->kind == TY_STRUCT) {
        if (t->gbase) {
            std::string s = pretty_path(t->gbase);
            s += "<";
            for (size_t i = 0; i < t->gargs.size(); i++) {
                if (i) s += ", ";
                s += type_brief(t->gargs[i]);
            }
            s += ">";
            return fmt("%s", s.c_str());
        }
        return pretty_path(t->name);
    }
    return type_name(t);
}

static const char *type_name(Type *t)
{
    if (!t) return "<none>";
    const char *c = t->is_const ? "const " : "";
    const char *v = t->is_volatile ? "volatile " : "";
    if (t->is_any) return fmt("%s%sany", c, v);
    if (t->is_bool) return fmt("%s%s%s", c, v, t->size == 1 ? "c_bool" : "bool");
    switch (t->kind) {
    case TY_VOID: return fmt("%s%svoid", c, v);
    case TY_I8: return fmt("%s%s%s", c, v, t->is_unsigned ? "unsigned char" : "char");
    case TY_I16: return fmt("%s%s%s", c, v, t->is_unsigned ? "unsigned short" : "short");
    case TY_I32: return fmt("%s%s%s", c, v, t->is_unsigned ? "unsigned" : "int");
    case TY_I64: return fmt("%s%s%s", c, v, t->is_unsigned ? "unsigned long" : "long");
    case TY_PTR: return fmt("%s*", type_name(t->base));
    case TY_ARRAY: return fmt("%s[%d]", type_name(t->base), t->alen);
    case TY_FUNC: return fmt("fn(...) -> %s", type_name(t->ret));
    case TY_F64: return fmt("%s%sdouble", c, v);
    case TY_F32: return fmt("%s%sfloat", c, v);
    case TY_RUNE: return fmt("%s%srune", c, v);
    case TY_STRUCT:
        if (t->is_iface) return fmt("%s%sinterface %s", c, v, pretty_path(t->name));
        return fmt("%s%s%s %s", c, v, t->is_class ? "class" : (t->is_union ? "union" : "struct"),
                   type_brief(t));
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
    if (a->kind == TY_ARRAY) return a->alen == b->alen && type_eq(a->base, b->base);
    if (a->kind == TY_STRUCT)
        return a == b || (a->sym && b->sym && strcmp(a->sym, b->sym) == 0);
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
    diag_ctx_print();
    exit(1);
}


/* ================================================================== */
/* AST                                                                 */
/* ================================================================== */
