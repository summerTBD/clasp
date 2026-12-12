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
    g_classes = xrealloc(g_classes, (size_t)(g_nclasses + 1) * sizeof(Type *));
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
    g_aliases = xrealloc(g_aliases, sizeof(Alias) * (size_t)(g_nalias + 1));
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

