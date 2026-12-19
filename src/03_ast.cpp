enum {
    ND_NUM, ND_STR, ND_VAR, ND_ADD, ND_SUB, ND_MUL, ND_DIV, ND_MOD,
    ND_NEG, ND_EQ, ND_NE, ND_LT, ND_LE, ND_GT, ND_GE, ND_ASSIGN,
    ND_CALL, ND_MEMBER, ND_DEREF, ND_ADDR, ND_IFACE_CALL, ND_LAND, ND_LOR, ND_BREAK, ND_CONTINUE, ND_INDEX, ND_FOR, ND_AND, ND_OR, ND_XOR, ND_SHL, ND_SHR, ND_BNOT, ND_POSTINC, ND_POSTDEC, ND_COND, ND_CAST, ND_FPTR, ND_ICALL,
    ND_BLOCK, ND_IF, ND_WHILE, ND_RETURN, ND_EXPR, ND_DECL, ND_DOWHILE, ND_DEFER,
    ND_BLOCKEXPR, ND_ATOMIC_LOAD, ND_ATOMIC_STORE, ND_ATOMIC_FETCH_ADD,
    ND_ATOMIC_EXCHANGE, ND_ATOMIC_CAS
};

typedef struct Node     Node;
typedef struct NodeList NodeList;
typedef struct Local    Local;
typedef struct Func     Func;

struct Node {
    int       kind;
    int       line;
    const char *file;   /* 源文件位置锚点(行号已有;列号后续再加) */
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
    bool      init_assign; /* compiler-generated subobject initialization, part of a declaration */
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
    bool   is_public;   /* global: exported to importing packages */
    const char *pkg;    /* global's declaring package (NULL for locals) */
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
    bool   is_pure;     /* pure(B 档):pointer-free,可作 LLVM memory(none) */
    bool   is_readonly; /* readonly(A 档):只读指针,可作 LLVM memory(read) */
    bool   is_inline;   /* inline:LLVM alwaysinline 提示 */
    int    line;        /* 声明行,诊断用 */
    bool   is_c_abi;    /* extern "C":按 C ABI 传参(结构体压成整数) */
    bool   as_wrapper; /* Type_as_Iface 这种手写生成的函数,跳过自动 emit */
    bool   uses_result; /* 函数体里用了 `result`(Nim 风格返回变量) */
    Local *result;     /* 隐式返回变量,第一次用到时才建 */
    char  *cls;
    const char *pkg;    /* declaring package; NULL for methods/compiler helpers */
    Node  *body;
    Local *locals; /* 该函数所有局部变量(含参数) */
    Func  *next;
    const char *file;   /* 诊断用的源文件 */
};

static Func  *g_funcs;
#include <vector>
struct StaticVar { char *name; Type *ty; long long init; };
static std::vector<StaticVar> g_statics;
static std::vector<Type *> g_classes; /* 曾经是 realloc 数组:扩容会让已存的 Type* 悬垂 */
static std::vector<std::string> g_ns_stack; /* namespace 前缀栈 */

static Type *g_cur_class; /* 正在解析方法体时,裸字段名解析成 this->field */
static Func *g_pfn; /* 当前正在解析的函数,用于 return 检查 */
static std::vector<bool> g_ns_import; /* 与 g_ns_stack 对齐:import 自动包出的 namespace */
static const char *current_package_name(void);
static bool same_package(const char *pkg);

struct ImportBinding {
    std::string file;
    std::string alias;
    std::string target;   /* canonical package namespace */
};
static std::vector<ImportBinding> g_import_bindings;
static std::vector<std::string> g_import_namespaces; /* canonical names of emitted import_ns packages */

static std::string import_path_key(const char *p)
{
    std::string s = p ? p : "";
    for (size_t i = 0; i < s.size(); i++)
        if (s[i] == '\\') s[i] = '/';
    return s;
}

/* A file may use an imported package alias only if that file itself has the
 * corresponding import. Imports are not package-wide or transitive.
 * Returns the canonical namespace to substitute for alias, or NULL when the
 * name is not an imported package alias at all (e.g. a user namespace). */
static char *resolve_import_alias_here(const char *alias)
{
    bool known = false;
    for (size_t i = 0; i < g_import_bindings.size(); i++)
        if (g_import_bindings[i].alias == alias) { known = true; break; }
    if (!known) {
        for (size_t i = 0; i < g_import_namespaces.size(); i++)
            if (g_import_namespaces[i] == alias)
                die("package '%s' is not imported in this file; add an import for it at the top of this file",
                    alias);
        return NULL;
    }
    std::string here = import_path_key(g_file);
    for (size_t i = 0; i < g_import_bindings.size(); i++)
        if (g_import_bindings[i].alias == alias && g_import_bindings[i].file == here)
            return fmt("%s", g_import_bindings[i].target.c_str());
    die("package '%s' is not imported in this file; add an import for it at the top of this file",
        alias);
    return NULL;
}

/* namespace 搜索到 import_ns 这一层就不能再走到根包/其他包去。 */
static bool ns_import_boundary(int depth)
{
    return depth > 0 && depth <= (int)g_ns_import.size() && g_ns_import[depth - 1];
}

/* 块表达式 value { ... } 的上下文栈:最内层的 result 属于最内层的块 */
struct BlockVal { Type *ty; Local *local; };
static std::vector<BlockVal> g_blocks;

static Local *g_locals;
static int    g_local_id;
typedef struct {
    char *name;
    char *bytes;
    int   len;
} StrLit;
static std::vector<StrLit> g_strlits;


typedef struct { char *name; Type *ty; } NamedType;

static Type *find_class_exact(const char *name)
{
    for (size_t i = 0; i < g_classes.size(); i++)
        if (strcmp(g_classes[i]->name, name) == 0) return g_classes[i];
    return NULL;
}

/* 类型名查找:名字里带 $/:: 的是完整路径;否则从当前 namespace 向外层找。
 * 类型内部路径用 $ 分隔(源码标识符写不出 $)。 */
static Type *find_class(const char *name)
{
    if (strchr(name, '$') || strchr(name, ':')) {
        std::string e;
        for (const char *p = name; *p; p++) {
            if (p[0] == ':' && p[1] == ':') { e += '$'; p++; }
            else e += *p;
        }
        Type *t = find_class_exact(e.c_str());
        if (t && t->pkg && !t->is_public && !same_package(t->pkg))
            die("type '%s' is private to package '%s'; mark it @[public] to import it",
                t->name, t->pkg);
        return t;
    }
    for (int n = (int)g_ns_stack.size(); n >= 0; n--) {
        std::string s;
        for (int i = 0; i < n; i++) { s += g_ns_stack[i]; s += '$'; }
        s += name;
        if (Type *t = find_class_exact(s.c_str())) {
            if (t->pkg && !t->is_public && !same_package(t->pkg))
                die("type '%s' is private to package '%s'; mark it @[public] to import it",
                    t->name, t->pkg);
            return t;
        }
        if (ns_import_boundary(n)) break;
    }
    return NULL;
}

static Type *new_class(const char *name)
{
    Type *t = xmalloc(sizeof(Type));
    
    g_classes.push_back(t);
    t->kind  = TY_STRUCT;
    t->name  = (char *)name;
    t->sym   = t->name;
    t->align = 1;
    return t;
}

typedef struct {
    char *name;
    Type *ty;
    const char *pkg;
    bool is_public;
} Alias;

static std::vector<Alias> g_aliases;


static const char *current_package_name(void);
static bool same_package(const char *pkg);

static Alias *find_alias_entry_exact(const char *name)
{
    for (size_t i = g_aliases.size(); i-- > 0;)
        if (strcmp(g_aliases[i].name, name) == 0) return &g_aliases[i];
    return NULL;
}

static Alias *find_alias_entry(const char *name)
{
    if (strchr(name, '$') || strchr(name, ':')) {
        std::string e;
        for (const char *p = name; *p; p++) {
            if (p[0] == ':' && p[1] == ':') { e += '$'; p++; }
            else e += *p;
        }
        return find_alias_entry_exact(e.c_str());
    }
    for (int n = (int)g_ns_stack.size(); n >= 0; n--) {
        std::string s;
        for (int i = 0; i < n; i++) { s += g_ns_stack[i]; s += '$'; }
        s += name;
        if (Alias *a = find_alias_entry_exact(s.c_str())) return a;
        if (ns_import_boundary(n)) break;
    }
    /* built-in aliases (int32, uint8, ...) live at root and remain visible
     * everywhere; package-local aliases already won above. */
    return find_alias_entry_exact(name);
}

static Type *find_alias(const char *name)
{
    Alias *a = find_alias_entry(name);
    if (!a) return NULL;
    if (a->pkg && !a->is_public && !same_package(a->pkg))
        die("type '%s' is private to package '%s'; mark it @[public] to import it",
            a->name, a->pkg);
    return a->ty;
}

static void add_alias(char *name, Type *ty)
{
    g_aliases.push_back(Alias{name, ty, NULL, true});
}

static void add_alias_owned(char *name, Type *ty, const char *pkg, bool is_public)
{
    g_aliases.push_back(Alias{name, ty, pkg, is_public});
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

static const char *resolve_enum_owner(const char *n)
{
    if (strchr(n, '$') || strchr(n, ':')) {
        std::string e;
        for (const char *p = n; *p; p++) {
            if (p[0] == ':' && p[1] == ':') { e += '$'; p++; }
            else e += *p;
        }
        for (size_t i = 0; i < g_enums.size(); i++)
            if (g_enums[i].owner && strcmp(g_enums[i].owner, e.c_str()) == 0) {
                (void)find_alias(g_enums[i].owner);
                return g_enums[i].owner;
            }
        return NULL;
    }
    for (int k = (int)g_ns_stack.size(); k >= 0; k--) {
        std::string s;
        for (int i = 0; i < k; i++) { s += g_ns_stack[i]; s += '$'; }
        s += n;
        for (size_t i = 0; i < g_enums.size(); i++)
            if (g_enums[i].owner && strcmp(g_enums[i].owner, s.c_str()) == 0) {
                (void)find_alias(g_enums[i].owner);
                return g_enums[i].owner;
            }
        if (ns_import_boundary(k)) break;
    }
    return NULL;
}

/* Dir.UP —— 限定查找;name 和 owner 都对上才算 */
static EnumConst *find_enum_member(const char *owner, const char *n)
{
    const char *resolved = resolve_enum_owner(owner);
    if (!resolved) return NULL;
    for (size_t i = g_enums.size(); i-- > 0;) {
        if (g_enums[i].owner && strcmp(g_enums[i].owner, resolved) == 0 &&
            strcmp(g_enums[i].name, n) == 0)
            return &g_enums[i];
    }
    return NULL;
}

static bool is_enum_type_name(const char *n)
{
    return resolve_enum_owner(n) != NULL;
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

/* All target-dependent C ABI facts live in this table.
 * ms_x64_abi selects the Windows x64 aggregate rules; the other rows use the
 * System V x86-64 rules (<=16-byte structs in registers, larger byval/sret). */
struct TargetAbi {
    const char *name;
    const char *triple;
    int short_size;
    int int_size;
    int long_size;
    int longlong_size;
    int ptr_size;
    int float_size;
    int double_size;
    int bool_size;
    bool char_signed;
    bool ms_x64_abi;
};
static const TargetAbi g_target_table[] = {
    {"x86_64-pc-windows-msvc", "x86_64-pc-windows-msvc", 2, 4, 4, 8, 8, 4, 8, 1, true, true},
    {"windows-x64",            "x86_64-pc-windows-msvc", 2, 4, 4, 8, 8, 4, 8, 1, true, true},
    {"x86_64-unknown-linux-gnu", "x86_64-unknown-linux-gnu", 2, 4, 8, 8, 8, 4, 8, 1, true, false},
    {"x86_64-linux-gnu",         "x86_64-unknown-linux-gnu", 2, 4, 8, 8, 8, 4, 8, 1, true, false},
    {"x86_64-linux-musl",        "x86_64-linux-musl",        2, 4, 8, 8, 8, 4, 8, 1, true, false},
    {"linux-x64",                "x86_64-unknown-linux-gnu", 2, 4, 8, 8, 8, 4, 8, 1, true, false},
};
static TargetAbi g_target_abi = {"x86_64-pc-windows-msvc", "x86_64-pc-windows-msvc",
                                 2, 4, 4, 8, 8, 4, 8, 1, true, true};

static void select_target(const char *name)
{
    if (!name || !*name) return;
    for (size_t i = 0; i < sizeof(g_target_table) / sizeof(g_target_table[0]); i++)
        if (strcmp(name, g_target_table[i].name) == 0 ||
            strcmp(name, g_target_table[i].triple) == 0) {
            g_target_abi = g_target_table[i];
            return;
        }
    die("unsupported target '%s' (supported: x86_64-pc-windows-msvc, x86_64-unknown-linux-gnu, "
        "x86_64-linux-gnu, x86_64-linux-musl, linux-x64)", name);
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

    /* C ABI scalar types. These are target-dependent aliases; clasp's own
     * int/long/bool keep their fixed language semantics. */
    Type *cchar = xmalloc(sizeof(Type));
    *cchar = ty_i8;
    cchar->is_char = true;
    if (!g_target_abi.char_signed) cchar->is_unsigned = true;
    add_alias((char *)"c_char",  cchar);
    add_alias((char *)"c_schar", &ty_i8);
    add_alias((char *)"c_uchar", uver(&ty_i8));
    if (g_target_abi.short_size != 2 || g_target_abi.int_size != 4 ||
        (g_target_abi.long_size != 4 && g_target_abi.long_size != 8) ||
        g_target_abi.longlong_size != 8 ||
        g_target_abi.ptr_size != 8 || g_target_abi.float_size != 4 ||
        g_target_abi.double_size != 8 || g_target_abi.bool_size != 1)
        die("target ABI table contains an unsupported scalar width");
    add_alias((char *)"c_short", &ty_i16);
    add_alias((char *)"c_ushort", uver(&ty_i16));
    add_alias((char *)"c_int",   &ty_i32);
    add_alias((char *)"c_uint",  uver(&ty_i32));
    add_alias((char *)"c_long",  g_target_abi.long_size == 8 ? &ty_i64 : &ty_i32);
    add_alias((char *)"c_ulong", g_target_abi.long_size == 8 ? uver(&ty_i64) : uver(&ty_i32));
    add_alias((char *)"c_longlong", &ty_i64);
    add_alias((char *)"c_ulonglong", uver(&ty_i64));
    add_alias((char *)"c_float", &ty_f32);
    add_alias((char *)"c_double", &ty_f64);
    add_alias((char *)"c_size_t", g_target_abi.ptr_size == 8 ? uver(&ty_i64) : uver(&ty_i32));
    add_alias((char *)"c_ssize_t", g_target_abi.ptr_size == 8 ? &ty_i64 : &ty_i32);
    add_alias((char *)"c_ptrdiff_t", g_target_abi.ptr_size == 8 ? &ty_i64 : &ty_i32);

    Type *cbool = xmalloc(sizeof(Type));
    *cbool = ty_i8;
    cbool->is_bool = true;
    cbool->is_unsigned = true;
    cbool->name = (char *)"c_bool";
    add_alias((char *)"c_bool", cbool);
    add_alias((char *)"rune", &ty_rune);
}

/* 所有"编译器拼出来的符号名"都从这里出。
 * SEP 是分隔符:它不在源码标识符的字母表里,所以用户永远写不出这个名字。 */
#define SYM_SEP "$"

static char *sym2(const char *a, const char *b) { return fmt("%s" SYM_SEP "%s", a, b); }
static char *sym3(const char *a, const char *b, const char *c)
{
    return fmt("%s" SYM_SEP "%s" SYM_SEP "%s", a, b, c);
}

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
static bool g_pending_pure;    /* 解析 pure 后,给下一个函数声明/定义打标记 */
static bool g_pending_readonly; /* 解析 readonly 后,给下一个函数声明/定义打标记 */
static bool g_pending_inline;  /* 解析 inline 后,给下一个函数声明/定义打标记 */
static int  g_extern_c_block;  /* extern "C" { ... } 的嵌套层数:块里的函数都是 C ABI */
static std::string g_exe_dir;   /* clasp.exe 所在目录:用来找自带的 std/ */
static char *g_pkg_name;
static const char *g_pkg_file;   /* 定义包名的文件,用于报错 */   /* package 声明;没有就用目录名 */

struct GlobalVar {
    char *name;
    Type *ty;
    long long init;
    bool is_public;
    std::vector<long long> init_list;
    bool is_extern = false;  /* extern "C" var: declaration only, no definition */
};
static std::vector<GlobalVar> g_global_defs;   /* 顶层全局变量 */
static std::vector<Local *>   g_globals;        /* 同上的符号视图 */

static Local *find_local(const char *name)
{
    for (Local *l = g_locals; l; l = l->next)
        if (!l->dead && strcmp(l->name, name) == 0) return l;
    if (strchr(name, '$') || strchr(name, ':')) {
        std::string e;
        for (const char *p = name; *p; p++) {
            if (p[0] == ':' && p[1] == ':') { e += '$'; p++; }
            else e += *p;
        }
        for (size_t i = 0; i < g_globals.size(); i++)
            if (strcmp(g_globals[i]->name, e.c_str()) == 0) return g_globals[i];
        return NULL;
    }
    for (int n = (int)g_ns_stack.size(); n >= 0; n--) {
        std::string s;
        for (int i = 0; i < n; i++) { s += g_ns_stack[i]; s += '$'; }
        s += name;
        for (size_t i = 0; i < g_globals.size(); i++)
            if (strcmp(g_globals[i]->name, s.c_str()) == 0) return g_globals[i];
        if (ns_import_boundary(n)) break;
    }
    return NULL;
}

/* ================================================================== */
/* 语法分析                                                            */
/* ================================================================== */
