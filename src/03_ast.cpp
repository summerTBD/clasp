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
    Node     *init, *step;   /* ND_FOR:初始化 和 步进 */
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
    bool   is_static;   /* 活到程序结束:存全局,不 alloca */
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
    bool   is_c_abi;    /* extern "C":按 C ABI 传参(结构体压成整数) */
    bool   as_wrapper; /* Type_as_Iface 这种手写生成的函数,跳过自动 emit */
    char  *cls;
    Node  *body;
    Local *locals; /* 该函数所有局部变量(含参数) */
    Func  *next;
};

static Func  *g_funcs;
#include <vector>
struct StaticVar { char *name; Type *ty; long long init; };
static std::vector<StaticVar> g_statics;
static std::vector<Type *> g_classes; /* 曾经是 realloc 数组:扩容会让已存的 Type* 悬垂 */

static Type *g_cur_class; /* 正在解析方法体时,裸字段名解析成 this->field */
static Func *g_pfn; /* 当前正在解析的函数,用于 return 检查 */
static Local *g_locals;
static int    g_local_id;
typedef struct {
    char *name;
    char *bytes;
    int   len;
} StrLit;
static std::vector<StrLit> g_strlits;


typedef struct { char *name; Type *ty; } NamedType;

static Type *find_class(const char *name)
{
    for (size_t i = 0; i < g_classes.size(); i++)
        if (strcmp(g_classes[i]->name, name) == 0) return g_classes[i];
    return NULL;
}

static Type *new_class(const char *name)
{
    Type *t = xmalloc(sizeof(Type));
    
    g_classes.push_back(t);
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

static std::vector<Alias> g_aliases;


static Type *find_alias(const char *name)
{
    for (size_t i = 0; i < g_aliases.size(); i++)
        if (strcmp(g_aliases[i].name, name) == 0) return g_aliases[i].ty;
    return NULL;
}

static void add_alias(char *name, Type *ty)
{
    g_aliases.push_back(Alias{name, ty});
    
    
    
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

struct EnumConst { char *name; long long val; Type *ty; const char *owner; };
static std::vector<EnumConst> g_enums;

/* Dir.UP —— 限定查找;name 和 owner 都对上才算 */
static EnumConst *find_enum_member(const char *owner, const char *n)
{
    for (size_t i = g_enums.size(); i-- > 0;) {
        if (g_enums[i].owner && strcmp(g_enums[i].owner, owner) == 0 &&
            strcmp(g_enums[i].name, n) == 0)
            return &g_enums[i];
    }
    return NULL;
}

/* 这个名字是不是某个枚举的成员(用于解析 Dir.UP) */
static bool is_enum_member(const char *n)
{
    for (size_t i = 0; i < g_enums.size(); i++)
        if (strcmp(g_enums[i].name, n) == 0) return true;
    return false;
}

static bool is_enum_type_name(const char *n)
{
    for (size_t i = 0; i < g_enums.size(); i++)
        if (g_enums[i].owner && strcmp(g_enums[i].owner, n) == 0) return true;
    return false;
}

static EnumConst *find_enum_const(const char *n)
{
    for (size_t i = 0; i < g_enums.size(); i++)
        if (strcmp(g_enums[i].name, n) == 0) return &g_enums[i];
    return NULL;
}

static Type *uver(Type *t)
{
    Type *c = xmalloc(sizeof(Type));
    *c = *t;
    c->is_unsigned = true;
    c->name = (char *)"unsigned";
    return c;
}

static void register_builtin_types(void)
{
    add_alias((char *)"int8",   &ty_i8);
    add_alias((char *)"int16",  &ty_i16);
    add_alias((char *)"int32",  &ty_i32);
    add_alias((char *)"int64",  &ty_i64);
    add_alias((char *)"uint8",  uver(&ty_i8));
    add_alias((char *)"uint16", uver(&ty_i16));
    add_alias((char *)"uint32", uver(&ty_i32));
    add_alias((char *)"uint64", uver(&ty_i64));
    add_alias((char *)"byte",   uver(&ty_i8));
    add_alias((char *)"usize",  uver(&ty_i64));
}

/* 所有"编译器拼出来的符号名"都从这里出。
 * SEP 是分隔符:它不在源码标识符的字母表里,所以用户永远写不出这个名字。 */
#define SYM_SEP "$"

static char *sym2(const char *a, const char *b) { return fmt("%s" SYM_SEP "%s", a, b); }
static char *sym3(const char *a, const char *b, const char *c)
{
    return fmt("%s" SYM_SEP "%s" SYM_SEP "%s", a, b, c);
}

/* namespace 前缀栈:定义时把名字拼成 ns_name */
static std::vector<std::string> g_ns_stack;
static std::vector<std::string> g_ns_names;   /* 已声明的命名空间(含嵌套的完整名) */

static bool is_namespace(const char *n)
{
    for (size_t i = 0; i < g_ns_names.size(); i++)
        if (g_ns_names[i] == n) return true;
    return false;
}

static char *qualified(const char *n)
{
    if (g_ns_stack.empty()) return (char *)n;
    std::string s;
    /* $ 不在源码标识符字母表里,所以用户永远写不出这个符号 —— 冲突在构造上不可能 */
    for (size_t i = 0; i < g_ns_stack.size(); i++) { s += g_ns_stack[i]; s += "$"; }
    s += n;
    return fmt("%s", s.c_str());
}

static bool g_pending_c_abi;   /* 解析 extern "C" 后,给下一个函数打标记 */
static std::string g_exe_dir;   /* clasp.exe 所在目录:用来找自带的 std/ */
static char *g_pkg_name;
static const char *g_pkg_file;   /* 定义包名的文件,用于报错 */   /* package 声明;没有就用目录名 */

struct GlobalVar { char *name; Type *ty; long long init; bool is_public; std::vector<long long> init_list; };
static std::vector<GlobalVar> g_global_defs;   /* 顶层全局变量 */
static std::vector<Local *>   g_globals;        /* 同上的符号视图 */

static Local *find_local(const char *name)
{
    for (Local *l = g_locals; l; l = l->next)
        if (!l->dead && strcmp(l->name, name) == 0) return l;
    for (size_t i = 0; i < g_globals.size(); i++)
        if (strcmp(g_globals[i]->name, name) == 0) return g_globals[i];
    return NULL;
}

/* ================================================================== */
/* 语法分析                                                            */
/* ================================================================== */

