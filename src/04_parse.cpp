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
    case ND_SHL: case ND_SHR: case ND_AND: case ND_OR: case ND_XOR: {
        long long a, b;
        if (!eval_const(n->lhs, &a) || !eval_const(n->rhs, &b)) return false;
        switch (n->kind) {
        case ND_SHL: *out = a << b; break;
        case ND_SHR: *out = a >> b; break;
        case ND_AND: *out = a & b;  break;
        case ND_OR:  *out = a | b;  break;
        default:     *out = a ^ b;  break;
        }
        return true;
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
static bool is_flt(Type *t) { return t && (t->kind == TY_F64 || t->kind == TY_F32); }

static Node *bin_int(Node *l, Node *r, int kind, const char *op);

static Node *new_node(int kind, Type *ty)
{
    Node *n = xmalloc(sizeof(Node));
    n->kind = kind;
    n->ty   = ty;
    n->line = peek()->line;
    n->file = g_file;
    return n;
}

/* char 与其它整数之间必须显式转换;字面量可以,因为它就是写字的人给的常量 */
static bool is_char_mismatch(Type *to, Type *from, Node *rhs)
{
    if (!to || !from) return false;
    if (to->is_bool || from->is_bool) return false;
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

/* Const is a shallow qualifier on the value; reading a const struct field keeps
 * that top-level const. Array elements follow the existing pointer-like model. */
static Type *const_type(Type *t)
{
    if (!t) return t;
    if (t->is_const && t->kind != TY_ARRAY) return t;
    Type *c = xmalloc(sizeof(Type));
    *c = *t;
    c->is_const = true;
    if (t->kind == TY_ARRAY) c->base = const_type(t->base);
    return c;
}

/* Volatile is a shallow qualifier on the value, just like const. For an
 * array, the element type carries the qualifier (indexing yields an element
 * lvalue). Pointer-to-volatile is written `ref volatile T`. */
static Type *volatile_type(Type *t)
{
    if (!t) return t;
    if (t->is_volatile && t->kind != TY_ARRAY) return t;
    Type *v = xmalloc(sizeof(Type));
    *v = *t;
    v->is_volatile = true;
    if (t->kind == TY_ARRAY) v->base = volatile_type(t->base);
    return v;
}

static Type *unvolatile_type(Type *t)
{
    if (!t || !t->is_volatile) return t;
    Type *v = xmalloc(sizeof(Type));
    *v = *t;
    v->is_volatile = false;
    return v;
}

/* `:=` 推断出来的绑定默认可变:去掉右值顶层的 const 绑定,但保留 ref const T
 * 这种指向对象上的 const。 */
static Type *unconst_type(Type *t)
{
    if (!t || !t->is_const) return t;
    Type *c = xmalloc(sizeof(Type));
    *c = *t;
    c->is_const = false;
    return c;
}

static void require_mutable(Node *n)
{
    if (n->ty && n->ty->kind == TY_ARRAY)
        type_err(n->line, "arrays are not assignable");
    if (n->ty && n->ty->is_const)
        type_err(n->line, "cannot assign to a const value");
    expect_lvalue(n);
}

/* Compare qualifier placement through pointer/array levels. */
static bool type_quals_equal(Type *a, Type *b)
{
    if (!a || !b) return a == b;
    if (a->kind != b->kind) return false;
    if (a->is_const != b->is_const) return false;
    if (a->is_volatile != b->is_volatile) return false;
    if (a->kind == TY_PTR || a->kind == TY_ARRAY)
        return type_quals_equal(a->base, b->base);
    return true;
}

/* Implicit pointer conversion:
 * - adding const to the destination's pointed-to data is always safe;
 * - otherwise the const placement must match exactly;
 * - explicit casts bypass this check. */
static bool ptr_implicit_ok(Type *dst, Type *src)
{
    if (!dst || !src || dst->kind != TY_PTR) return false;
    if (src->kind != TY_PTR && src->kind != TY_ARRAY) return false;
    Type *db = dst->base;
    Type *sb = src->base;
    if (!db || !sb) return false;
    if (db->kind == TY_VOID || sb->kind == TY_VOID) {
        if (sb->is_volatile && !db->is_volatile) return false;
        if (db->is_const) return true;
        return db->is_const == sb->is_const;
    }
    if (!type_eq(db, sb)) return false;
    if (sb->is_const && !db->is_const) return false;
    if (sb->is_volatile && !db->is_volatile) return false;
    if (db->is_const) return true;
    if (db->is_volatile && !sb->is_volatile) return true;
    return type_quals_equal(db, sb);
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
    /* `any` is contextual: an existing local variable named any shadows it
     * (std/tui_core.clsp uses `var any: bool`), while type positions still
     * accept it through declspec below. */
    if (strcmp(t->text, "any") == 0) return find_local(t->text) == NULL;
static const char *kw[] = {"void", "char", "short", "int", "long", "unsigned", "signed", "typeof", "ref", "fn", "double", "float", "bool", "volatile", "union", NULL};
    for (int i = 0; kw[i]; i++)
        if (strcmp(t->text, kw[i]) == 0) return true;
    return find_class(t->text) != NULL || find_alias(t->text) != NULL;
}

/* ================================================================== */
/* 泛型 class<T>:定义时只记 token 范围,用到的时候按 T 的绑定重解析一遍   */
/* ================================================================== */

struct GenericDef {
    char *name;
    std::vector<char *> params;
    std::vector<std::vector<char *>> cons;  /* 每个类型参数的约束接口(where 子句) */
    bool is_func;               /* 泛型函数(而不是泛型类) */
    bool is_class;              /* 泛型类:class 还是 struct */
    bool is_pure;               /* 泛型函数:pure */
    bool is_readonly;           /* 泛型函数:readonly */
    bool is_inline;             /* 泛型函数:inline */
    int  vis;                   /* 定义点的 public/private 标记(-1 未写) */
    const char *pkg;            /* 定义所在包(可见性检查用) */
    std::vector<std::string> nss; /* 定义时的 namespace 路径(实例化 body 时恢复) */
    int body_start;   /* class:第一个成员 token;func:'(' 的位置 */
    int body_end;     /* '}' 的位置 */
    /* 泛型函数的签名模式(用占位 Type 表示 T);类不用 */
    Type **pat_params;
    int    pat_nparams;
    Type  *pat_ret;
};
static std::vector<GenericDef> g_generics;

struct GenericInst {
    char *name;
    Type *ty;
};
static std::vector<GenericInst> g_generic_insts;
struct GenericFInst {
    char *name;
    Func *fn;
};
static std::vector<GenericFInst> g_generic_finsts;

struct TypeBind {
    std::vector<char *> names;
    std::vector<Type *>  tys;
    std::vector<std::vector<char *>> cons;
};
static std::vector<TypeBind> g_tbinds;
static int g_generic_depth;
static bool g_generic_precheck;
static int g_gt_pending;    /* '>>' 拆开解析时,第二个 '>' 还欠着 */

/* 接口方法签名里的 Self:对 impl 来说 = 实现类型;对约束的泛型体来说 = T */
static Type ty_self = {.kind = TY_STRUCT, .name = (char *)"Self", .is_self = true};
static Type *g_self_type;

/* 接口签名里的 Self 换成具体类型再比较 */
static bool type_eq_self(Type *conc, Type *pat, Type *self)
{
    if (pat && (pat == &ty_self || pat->is_self)) return type_eq(conc, self);
    if (!pat || !conc) return conc == pat;
    if (pat->kind == TY_PTR && conc->kind == TY_PTR)
        return type_eq_self(conc->base, pat->base, self);
    if (pat->kind == TY_ARRAY && conc->kind == TY_ARRAY)
        return pat->alen == conc->alen && type_eq_self(conc->base, pat->base, self);
    if (pat->kind == TY_FUNC && conc->kind == TY_FUNC) {
        if (pat->nparams != conc->nparams) return false;
        if (!type_eq_self(conc->ret, pat->ret, self)) return false;
        for (int i = 0; i < pat->nparams; i++)
            if (!type_eq_self(conc->params[i], pat->params[i], self)) return false;
        return true;
    }
    return type_eq(conc, pat);
}

static bool type_has_self(Type *t)
{
    if (!t) return false;
    if (t == &ty_self || t->is_self) return true;
    if (t->kind == TY_PTR || t->kind == TY_ARRAY) return type_has_self(t->base);
    if (t->kind == TY_FUNC) {
        if (type_has_self(t->ret)) return true;
        for (int i = 0; i < t->nparams; i++)
            if (type_has_self(t->params[i])) return true;
    }
    return false;
}

/* Replace an interface's Self placeholder with the concrete/constrained type. */
static Type *subst_self_type(Type *t, Type *self)
{
    if (!t) return t;
    if (t == &ty_self || t->is_self)
        return t->is_const ? const_type(self) : self;
    if (t->kind == TY_PTR) {
        Type *r = xmalloc(sizeof(Type));
        *r = *t;
        r->base = subst_self_type(t->base, self);
        return r;
    }
    if (t->kind == TY_ARRAY) {
        Type *r = xmalloc(sizeof(Type));
        *r = *t;
        r->base = subst_self_type(t->base, self);
        return r;
    }
    if (t->kind == TY_FUNC) {
        Type *r = xmalloc(sizeof(Type));
        *r = *t;
        r->ret = subst_self_type(t->ret, self);
        if (t->nparams > 0) {
            r->params = xmalloc(sizeof(Type *) * (size_t)t->nparams);
            for (int i = 0; i < t->nparams; i++)
                r->params[i] = subst_self_type(t->params[i], self);
        }
        return r;
    }
    return t;
}

static GenericDef *find_generic_exact(const char *n)
{
    for (size_t i = 0; i < g_generics.size(); i++)
        if (!g_generics[i].is_func && strcmp(g_generics[i].name, n) == 0) return &g_generics[i];
    return NULL;
}

static void check_generic_access(GenericDef *g)
{
    if (!g || !g->pkg || g->vis == 1 || same_package(g->pkg)) return;
    die("generic '%s' is private to package '%s'; mark it @[public] to import it",
        g->name, g->pkg);
}

static GenericDef *find_generic(const char *n)
{
    if (strchr(n, '$') || strchr(n, ':')) {
        std::string e;
        for (const char *p = n; *p; p++) {
            if (p[0] == ':' && p[1] == ':') { e += '$'; p++; }
            else e += *p;
        }
        GenericDef *g = find_generic_exact(e.c_str());
        check_generic_access(g);
        return g;
    }
    for (int k = (int)g_ns_stack.size(); k >= 0; k--) {
        std::string s;
        for (int i = 0; i < k; i++) { s += g_ns_stack[i]; s += '$'; }
        s += n;
        if (GenericDef *g = find_generic_exact(s.c_str())) {
            check_generic_access(g);
            return g;
        }
        if (ns_import_boundary(k)) break;
    }
    return NULL;
}

static Type *find_tparam(const char *n)
{
    if (g_tbinds.empty()) return NULL;
    TypeBind &b = g_tbinds.back();
    for (size_t i = 0; i < b.names.size(); i++)
        if (strcmp(b.names[i], n) == 0) return b.tys[i];
    return NULL;
}

/* 类型的唯一名字(无空格):impl 符号、约束查找、实例名都用它。
 * class 用类名;内建类型用 i8/u8/char/bool/i32/u32/... */
static char *type_key(Type *t)
{
    if (t->is_volatile) {
        Type *u = xmalloc(sizeof(Type));
        *u = *t;
        u->is_volatile = false;
        return fmt("volatile_%s", type_key(u));
    }
    switch (t->kind) {
    case TY_STRUCT: return t->name;
    case TY_PTR: return fmt("P%s", type_key(t->base));
    case TY_ARRAY: return fmt("A%d_%s", t->alen, type_key(t->base));
    case TY_FUNC: {
        std::string s = "F";
        s += type_key(t->ret);
        for (int i = 0; i < t->nparams; i++) { s += "_"; s += type_key(t->params[i]); }
        return fmt("%s", s.c_str());
    }
    case TY_I8:  return t->is_bool ? (char *)"c_bool" : (t->is_char ? (char *)"char" : (t->is_unsigned ? (char *)"u8" : (char *)"i8"));
    case TY_I16: return t->is_unsigned ? (char *)"u16" : (char *)"i16";
    case TY_I32: return t->is_bool ? (char *)"bool" : (t->is_unsigned ? (char *)"u32" : (char *)"i32");
    case TY_I64: return t->is_unsigned ? (char *)"u64" : (char *)"i64";
    case TY_F64: return (char *)"f64";
    case TY_F32: return (char *)"f32";
    case TY_RUNE: return (char *)"rune";
    case TY_VOID: return (char *)"void";
    }
    return (char *)"x";
}

/* 泛型实参拼进实例名:class 加 C 前缀,避免和 i32 这种内建名撞 */
static char *gen_arg_name(Type *t)
{
    if (t->kind == TY_STRUCT) return fmt("C%s", t->name);
    return type_key(t);
}

static char *type_seg(Type *t);

/* ABI 类型 key:
 *   struct:   原样 <name>(不修饰)
 *   class/interface: 编译器内部名 $<name>
 *   泛型类实例: $<base> + 每个类型参数段 $$<len>_<key>
 *   构造类型用带点的标签(源码标识符里没有 '.'): ptr. / arr.<len>. / fn.<n>. */
static char *type_abi_key(Type *t)
{
    if (t->is_volatile) {
        Type *u = xmalloc(sizeof(Type));
        *u = *t;
        u->is_volatile = false;
        return fmt("volatile_%s", type_abi_key(u));
    }
    switch (t->kind) {
    case TY_STRUCT:
        return t->sym ? t->sym : t->name;
    case TY_PTR: return fmt("ptr.%s", type_seg(t->base));
    case TY_ARRAY: return fmt("arr.%d.%s", t->alen, type_seg(t->base));
    case TY_FUNC: {
        std::string s = fmt("fn.%d.%s", t->nparams, type_seg(t->ret));
        for (int i = 0; i < t->nparams; i++) s += type_seg(t->params[i]);
        return fmt("%s", s.c_str());
    }
    case TY_I8:  return t->is_bool ? (char *)"c_bool" : (t->is_char ? (char *)"char" : (t->is_unsigned ? (char *)"u8" : (char *)"i8"));
    case TY_I16: return t->is_unsigned ? (char *)"u16" : (char *)"i16";
    case TY_I32: return t->is_bool ? (char *)"bool" : (t->is_unsigned ? (char *)"u32" : (char *)"i32");
    case TY_I64: return t->is_unsigned ? (char *)"u64" : (char *)"i64";
    case TY_F64: return (char *)"f64";
    case TY_F32: return (char *)"f32";
    case TY_RUNE: return (char *)"rune";
    case TY_VOID: return (char *)"void";
    }
    return (char *)"x";
}

/* 符号里的类型段:$$<len>_<typekey> —— 读到 $$ 和长度就知道它能有多长 */
static char *type_seg(Type *t)
{
    char *k = type_abi_key(t);
    return fmt("$$%d_%s", (int)strlen(k), k);
}

/* 方法符号:类路径 + 方法名 + 类型参数(类型参数放在最后,类名本身不被“修饰”) */
static char *method_sym(Type *st, const char *mn)
{
    std::string s = "$";
    s += (st && st->gbase) ? st->gbase : (st ? st->name : "?");
    s += "$";
    s += mn;
    if (st)
        for (size_t i = 0; i < st->gargs.size(); i++) s += type_seg(st->gargs[i]);
    return fmt("%s", s.c_str());
}

/* 所有 clasp 生成的符号以 $ 开头;C 的裸名字只留给 extern "C" 和 main。
 * 源码里写不出 $,所以两类符号不可能撞名。 */
static char *clasp_sym(const char *name) { return fmt("$%s", name); }

/* 当前是否处在用户手写的 namespace 里(import 自动包出的 namespace 不算) */
static bool in_user_namespace(void)
{
    for (size_t i = 0; i < g_ns_stack.size(); i++)
        if (i >= g_ns_import.size() || !g_ns_import[i]) return true;
    return false;
}

static bool is_c_abi_type_name(const char *n)
{
    static const char *names[] = {
        "c_char", "c_schar", "c_uchar", "c_short", "c_ushort",
        "c_int", "c_uint", "c_long", "c_ulong", "c_longlong", "c_ulonglong",
        "c_float", "c_double", "c_size_t", "c_ssize_t", "c_ptrdiff_t", "c_bool",
        "rune", NULL};
    for (int i = 0; names[i]; i++)
        if (strcmp(n, names[i]) == 0) return true;
    return false;
}

/* class/struct/interface 在同一个限定名里不能重定义;nm 是源码名,qnm 是按当前
 * namespace 拼出的完整路径($ 分隔)。 */
static void check_type_redef(const char *nm, const char *qnm)
{
    if (is_c_abi_type_name(nm))
        die("'%s' is a built-in type name and cannot be redefined", nm);
    static const char *reserved[] = {
        "i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64", "f32", "f64",
        "char", "bool", "void", "int", "long", "short", "double", "float",
        "ref", "fn", "Self", "rune", "volatile", NULL};
    for (int i = 0; reserved[i]; i++)
        if (strcmp(nm, reserved[i]) == 0)
            die("'%s' is a built-in type keyword and cannot be used as a class/struct/interface name",
                nm);
    if (find_class_exact(qnm) || find_generic_exact(qnm))
        die("redefinition of type '%s'", qnm);
}

/* 诊断里显示函数名时去掉内部符号的 $ 前缀 */
static const char *func_label(const char *n)
{
    if (!n) return "?";
    return n[0] == '$' ? n + 1 : n;
}

/* extern "C" 的签名只能出现 C 能理解的值类型:内建和 struct(不能是 class/interface) */
static void check_c_abi_sig(Func *f)
{
    for (int i = 0; i < f->nparams; i++) {
        Type *t = f->params[i];
        if (t && t->kind == TY_RUNE)
            die("extern \"C\" function %s takes rune by value; rune is not a C ABI type "
                "(use c_uint/u32 at the boundary)", func_label(f->name));
        if (t && t->kind == TY_STRUCT && (t->is_class || t->is_iface))
            die("extern \"C\" function %s takes %s by value; "
                "C can only see structs and builtin types (use a struct or a pointer)",
                func_label(f->name), type_name(t));
    }
    if (f->ret && f->ret->kind == TY_RUNE)
        die("extern \"C\" function %s returns rune by value; rune is not a C ABI type "
            "(use c_uint/u32 at the boundary)", func_label(f->name));
    if (f->ret && f->ret->kind == TY_STRUCT && (f->ret->is_class || f->ret->is_iface))
        die("extern \"C\" function %s returns %s by value; "
            "C can only see structs and builtin types (use a struct or a pointer)",
            func_label(f->name), type_name(f->ret));
}

static const char *current_package_name(void)
{
    for (size_t i = 0; i < g_ns_stack.size(); i++)
        if (i < g_ns_import.size() && g_ns_import[i]) return g_ns_stack[i].c_str();
    return g_pkg_name ? g_pkg_name : "";
}

static bool same_package(const char *pkg)
{
    if (!pkg) return true;
    return strcmp(pkg, current_package_name()) == 0;
}

static Func *visible_func(Func *f, const char *asked)
{
    if (!f) return NULL;
    if (f->is_method || f->is_c_abi || f->is_public || !f->pkg || same_package(f->pkg))
        return f;
    die("function '%s' is private to package '%s'; mark it @[public] to import it",
        asked, f->pkg);
    return NULL;
}

/* 按源码名字找函数:先 plain(extern "C"/main/legacy extern),再 $ 前缀(clasp 函数) */
static Func *find_clasp_func(const char *name)
{
    if (strchr(name, '$') || strchr(name, ':')) {
        std::string e;
        for (const char *p = name; *p; p++) {
            if (p[0] == ':' && p[1] == ':') { e += '$'; p++; }
            else e += *p;
        }
        if (Func *f = find_func(e.c_str())) return visible_func(f, name);
        if (Func *f = find_func(clasp_sym(e.c_str()))) return visible_func(f, name);
        return visible_func(find_func(name), name);
    }
    for (int k = (int)g_ns_stack.size(); k >= 0; k--) {
        std::string prefix;
        for (int i = 0; i < k; i++) { prefix += g_ns_stack[i]; prefix += '$'; }
        std::string plain = prefix + name;
        if (Func *f = find_func(plain.c_str())) return visible_func(f, name);
        if (Func *f = find_func(clasp_sym(plain.c_str()))) return visible_func(f, name);
        if (ns_import_boundary(k)) break;
    }
    /* extern "C" names (and main) are deliberately global. */
    return visible_func(find_func(name), name);
}

/* 内建类型名 -> Type*(给 impl 用) */
static Type *find_builtin_type(const char *n)
{
    if (strcmp(n, "any") == 0) return any_type();
    if (strcmp(n, "int") == 0) return &ty_i32;
    if (strcmp(n, "long") == 0) return &ty_i64;
    if (strcmp(n, "short") == 0) return &ty_i16;
    if (strcmp(n, "double") == 0) return &ty_f64;
    if (strcmp(n, "float") == 0) return &ty_f32;
    if (strcmp(n, "void") == 0) return &ty_void;
    if (strcmp(n, "bool") == 0) {
        Type *b = xmalloc(sizeof(Type));
        *b = ty_i32;
        b->is_bool = true;
        return b;
    }
    if (strcmp(n, "char") == 0) {
        Type *c = xmalloc(sizeof(Type));
        *c = ty_i8;
        c->is_char = true;
        return c;
    }
    return NULL;
}

/* 给诊断上下文用:"Vec<class Res>" */
static char *generic_what(const char *name, std::vector<Type *> &args)
{
    std::string s = name;
    s += "<";
    for (size_t i = 0; i < args.size(); i++) {
        if (i) s += ", ";
        s += type_name(args[i]);
    }
    s += ">";
    return fmt("%s", s.c_str());
}

/* ---- 约束与泛型函数 ---- */

static GenericDef *find_gfunc(const char *n)
{
    for (size_t i = 0; i < g_generics.size(); i++)
        if (g_generics[i].is_func && strcmp(g_generics[i].name, n) == 0) return &g_generics[i];
    return NULL;
}

static GenericDef *find_gfunc_scoped(const char *n)
{
    if (strchr(n, '$') || strchr(n, ':')) {
        std::string e;
        for (const char *p = n; *p; p++) {
            if (p[0] == ':' && p[1] == ':') { e += '$'; p++; }
            else e += *p;
        }
        GenericDef *g = find_gfunc(e.c_str());
        check_generic_access(g);
        return g;
    }
    for (int k = (int)g_ns_stack.size(); k >= 0; k--) {
        std::string s;
        for (int i = 0; i < k; i++) { s += g_ns_stack[i]; s += '$'; }
        s += n;
        if (GenericDef *g = find_gfunc(s.c_str())) {
            check_generic_access(g);
            return g;
        }
        if (ns_import_boundary(k)) break;
    }
    return NULL;
}

/* 有没有 impl <iface> for T */
static bool has_impl(Type *t, const char *iface)
{
    char *k = type_key(t);
    for (ImplGen *q = g_impls; q; q = q->next)
        if (strcmp(q->iface, iface) == 0 && strcmp(q->type, k) == 0) return true;
    return false;
}

static void check_type_constraints(GenericDef *g, std::vector<Type *> &args)
{
    for (size_t i = 0; i < g->params.size(); i++) {
        for (size_t j = 0; j < g->cons[i].size(); j++) {
            const char *iface = g->cons[i][j];
            Type *it = find_class(iface);
            if (!it || !it->is_iface)
                die("type parameter %s of %s: '%s' is not an interface",
                    g->params[i], g->name, iface);
            if (!has_impl(args[i], iface))
                die("%s requires %s: %s, but %s does not implement %s",
                    g->name, g->params[i], iface, type_name(args[i]), iface);
        }
    }
}

/* 用实参类型反推泛型函数的类型参数 */
static bool unify_pat(Type *pat, Type *arg, GenericDef *g, std::vector<Type *> &bound)
{
    if (pat && pat->is_tparam) {
        for (size_t i = 0; i < g->params.size(); i++)
            if (strcmp(g->params[i], pat->name) == 0) {
                if (!bound[i]) { bound[i] = arg; return true; }
                return type_eq(bound[i], arg);
            }
        return false;
    }
    if (!pat || !arg) return pat == arg;
    if (pat->kind == TY_PTR && (arg->kind == TY_PTR || arg->kind == TY_ARRAY))
        return unify_pat(pat->base, arg->base, g, bound);
    if (pat->kind == TY_ARRAY && arg->kind == TY_ARRAY)
        return pat->alen == arg->alen && unify_pat(pat->base, arg->base, g, bound);
    return type_eq(pat, arg);
}

/* 泛型体里 `x.m(...)` 且 x 的类型来自某个带约束的类型参数 T:静态解析到 T$I$m */
static Func *find_constrained_method(Type *st, const char *nm)
{
    if (g_tbinds.empty()) return NULL;
    TypeBind &tb = g_tbinds.back();
    for (size_t i = 0; i < tb.names.size(); i++) {
        if (!tb.tys[i] || !type_eq(tb.tys[i], st)) continue;
        if (i >= tb.cons.size()) continue;
        for (size_t j = 0; j < tb.cons[i].size(); j++) {
            const char *iface = tb.cons[i][j];
            Type *it = find_class(iface);
            if (!it || !it->is_iface) continue;
            for (size_t m = 0; m < it->imeths.size(); m++)
                if (strcmp(it->imeths[m].name, nm) == 0) {
                    if (tb.tys[i]->is_tparam) {
                        /* Definition-time precheck: the concrete impl does not
                         * exist yet, but the constraint signature is enough to
                         * typecheck calls. Substitute Self -> T. */
                        Type *self = tb.tys[i];
                        IfaceMethod &im = it->imeths[m];
                        Func *sf = xmalloc(sizeof(Func));
                        sf->name     = fmt("constraint$%s$%s", iface, nm);
                        sf->defined  = true;
                        sf->is_method = true;
                        sf->is_pure = im.is_pure;
                        sf->is_readonly = im.is_readonly;
                        sf->ret = subst_self_type(im.ret, self);
                        sf->nparams = im.nparams + 1;
                        sf->params = xmalloc(sizeof(Type *) * (size_t)sf->nparams);
                        sf->params[0] = ptr_to(st);
                        for (int k = 0; k < im.nparams; k++)
                            sf->params[k + 1] = subst_self_type(im.params[k], self);
                        return sf;
                    }
                    Func *f = find_func(sym3(type_seg(tb.tys[i]), iface, nm));
                    if (f) return f;
                    die("impl %s for %s is missing method %s", iface, type_name(tb.tys[i]), nm);
                }
        }
    }
    return NULL;
}

static Func *instantiate_gfunc(GenericDef *g, std::vector<Type *> &args);

/* 当前 token 序列从 i 开始是不是一个类型开头(含 T、Vec<...>) */
static bool is_type_start_at(int i)
{
    if (i < 0 || i >= ntok) return false;
    if (toks[i].kind == TK_IDENT && find_tparam(toks[i].text)) return true;
    if (toks[i].kind == TK_IDENT && g_self_type && strcmp(toks[i].text, "Self") == 0) return true;
    if (toks[i].kind == TK_IDENT && find_generic(toks[i].text) &&
        is_punct(&toks[i + 1], "<"))
        return true;
    if (toks[i].kind == TK_IDENT && i + 2 < ntok && is_punct(&toks[i + 1], "::") &&
        toks[i + 2].kind == TK_IDENT) {
        std::string p = toks[i].text;
        int j = i + 1;
        while (j + 1 < ntok && is_punct(&toks[j], "::") && toks[j + 1].kind == TK_IDENT) {
            p += "$";
            p += toks[j + 1].text;
            j += 2;
        }
        if (is_punct(&toks[j], "<") && find_generic(p.c_str())) return true;
        if (find_class(p.c_str()) || find_alias(p.c_str())) return true;
    }
    return is_type_start(&toks[i]);
}

/* 类型位置上的名字路径:a::b::c → a$b$c;单个名字原样返回 */
static char *read_type_path(void)
{
    char *first = expect_ident();
    if (!is_punct(peek(), "::")) return first;
    char *mapped = resolve_import_alias_here(first);
    if (mapped) first = mapped;
    std::string s = first;
    while (is_punct(peek(), "::") && toks[tok_i + 1].kind == TK_IDENT) {
        next(); /* :: */
        s += "$";
        s += expect_ident();
    }
    return fmt("%s", s.c_str());
}

/* 吃一个 '>';'>>' 拆成两次吃(第一个先欠着),这样 Vec<Vec<int>> 不用空格 */
static bool accept_gt(void)
{
    if (g_gt_pending) { g_gt_pending--; return true; }
    if (is_punct(peek(), ">")) { next(); return true; }
    if (is_punct(peek(), ">>")) { g_gt_pending = 1; next(); return true; }
    return false;
}

/* where [T: Ord, T: Show, U: Num] —— 约束只写在这里,不写在 <...> 里 */
static char *read_type_path(void);

static void parse_where_clause(GenericDef &gd)
{
    if (!is_ident(peek(), "where")) return;
    next();
    if (!is_punct(peek(), "["))
        die("write constraints in brackets:  where [T: I]  (for example: where [T: Ord])");
    next(); /* [ */
    if (accept("]")) die("where[...] is empty");
    for (;;) {
        char *pn = expect_ident();
        if (!accept(":")) die("expected ':' after %s in where[...]", pn);
        char *in = read_type_path();
        int pi = -1;
        for (size_t i = 0; i < gd.params.size(); i++)
            if (strcmp(gd.params[i], pn) == 0) { pi = (int)i; break; }
        if (pi < 0)
            die("where: '%s' is not a type parameter of %s", pn, gd.name);
        Type *ift = find_class(in);
        gd.cons[pi].push_back(ift ? ift->name : in);
        if (!accept(",")) break;
    }
    expect("]");
}

static Type *instantiate_generic(GenericDef *g, std::vector<Type *> &args, int line);
static void parse_class_body(Type *st, char *nm, bool is_class, int vis);
static void skip_braces(void);

static Node *expr(void);

/* C 的数组声明顺序：int a[2][3] 是“2 个 int[3]”，所以从最右维开始构造。 */
static Type *parse_array_suffix(Type *ty)
{
    long long dims[16];
    int nd = 0;
    while (accept("[")) {
        Node *len = expr();
        long long lv = 0;
        if (!eval_const(len, &lv))
            die("array length must be a compile-time constant");
        if (lv <= 0) die("array length must be positive, got %lld", lv);
        expect("]");
        if (nd >= 16) die("too many array dimensions");
        dims[nd++] = lv;
    }
    for (int i = nd - 1; i >= 0; --i) ty = array_of(ty, (int)dims[i]);
    return ty;
}

static Type *declspec(void)
{
    Type *ty = NULL;
    bool  uns = false;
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
        bool c = false;
        bool v = false;
        for (;;) {
            if (accept("const")) { c = true; continue; }
            if (accept("volatile")) { v = true; continue; }
            break;
        }
        Type *base = declspec();
        if (c) base = const_type(base);
        if (v) base = volatile_type(base);
        return ptr_to(base);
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
    bool vol = false;
    for (;;) {
        if (is_ident(peek(), "volatile")) { vol = true; next(); continue; }
        if (is_ident(peek(), "unsigned")) { uns = true; next(); continue; }
        if (is_ident(peek(), "signed")) { next(); continue; }
        break;
    }
    if (accept("any")) ty = any_type();
    else if (accept("void")) ty = &ty_void;
    else if (accept("double")) ty = &ty_f64;
    else if (accept("float")) ty = &ty_f32;
    else if (accept("bool")) {
        Type *b = xmalloc(sizeof(Type));
        *b = ty_i32;
        b->is_bool = true;
        ty = b;
    }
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
    else if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], "::")) {
        char *full = read_type_path();
        if (is_punct(peek(), "<")) {
            GenericDef *gf = find_generic(full);
            if (!gf) die("unknown generic class '%s'", full);
            next(); /* < */
            std::vector<Type *> args;
            for (;;) {
                args.push_back(declspec());
                if (!accept(",")) break;
            }
            if (!accept_gt()) die("expected '>' to close the type arguments of %s", full);
            ty = instantiate_generic(gf, args, peek()->line);
        } else {
            Type *ct = find_class(full);
            if (!ct) ct = find_alias(full);
            if (!ct) die("unknown type '%s'", full);
            ty = ct;
        }
    }
    else if (peek()->kind == TK_IDENT && find_tparam(peek()->text)) ty = find_tparam(next()->text);
    else if (peek()->kind == TK_IDENT && g_self_type && is_ident(peek(), "Self")) {
        next();
        ty = g_self_type;
    }
    else if (peek()->kind == TK_IDENT && find_generic(peek()->text) &&
             is_punct(&toks[tok_i + 1], "<")) {
        char *gn = next()->text;
        next(); /* < */
        std::vector<Type *> args;
        for (;;) {
            args.push_back(declspec());
            if (!accept(",")) break;
        }
        if (!accept_gt()) die("expected '>' to close the type arguments of %s", gn);
        ty = instantiate_generic(find_generic(gn), args, peek()->line);
    }
    else if (peek()->kind == TK_IDENT && find_alias(peek()->text)) ty = find_alias(next()->text); /* unsigned 单独出现 = unsigned int */
    else if (peek()->kind == TK_IDENT && find_class(peek()->text)) ty = find_class(next()->text);
    else if (peek()->kind == TK_IDENT && find_generic(peek()->text))
        die("'%s' is a generic class: write %s<...>", peek()->text, peek()->text);
    else die("expected a type, got '%s'", peek()->text);
    /* 指针只用 ref 表示;* 只为乘法而生 */
    if (uns) {
    ty = type_unsigned_variant(ty);
        ty->is_char = false; /* unsigned char 不是 char */
    }
    if (vol) ty = volatile_type(ty);
    return ty;
}

static void check_call_args(Node *call, Func *f)
{
    int na = 0;
    for (NodeList *l = call->args; l; l = l->next) na++;
    if (na < f->nparams)
        type_err(call->line, "%s expects %d arguments, got %d", func_label(f->name), f->nparams, na);
    if (!f->variadic && na > f->nparams)
        type_err(call->line, "%s accepts %d arguments, got %d", func_label(f->name), f->nparams, na);
    int i = 0;
    for (NodeList *l = call->args; l && i < f->nparams; l = l->next, i++) {
        Type *pt = f->params[i], *at = l->node->ty;
        bool ok = type_eq(pt, at) || (is_int(pt) && is_int(at));
        if (pt->kind == TY_PTR && (at->kind == TY_PTR || at->kind == TY_ARRAY))
            ok = ptr_implicit_ok(pt, at);
        if (!ok)
            type_err(l->node->line, "argument %d of %s should be %s, got %s", i + 1, func_label(f->name),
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
    /* while (true) / for (;;) 永远不会"落到结尾",所以不算缺 return */
    if (n->kind == ND_WHILE && n->cond && n->cond->kind == ND_NUM && n->cond->ival != 0)
        return true;
    if (n->kind == ND_FOR && !n->cond) return true;
    if (n->kind == ND_DOWHILE && n->cond && n->cond->kind == ND_NUM && n->cond->ival != 0)
        return true;
    return false;
}

static void check_body(Func *f)
{
    if (f->ret->kind == TY_VOID || !f->body) return;
    /* 用了 result 的函数允许走到结尾(返回 result,零初始化 —— Nim 语义) */
    if (f->uses_result) return;
    if (!always_returns(f->body))
    type_err(f->body->line, "%s returns %s, but not all paths return a value", func_label(f->name),
                 type_name(f->ret));
}

/* ================================================================== */
/* pure / readonly 分档检查                                           */
/* ================================================================== */

static int func_tier(Func *f)
{
    return f->is_pure ? 2 : (f->is_readonly ? 1 : 0);
}

static int iface_method_tier(IfaceMethod *m)
{
    return m->is_pure ? 2 : (m->is_readonly ? 1 : 0);
}

/* B 档(pure)禁止指针;递归检查聚合/数组/函数指针。接口值内部有两个指针。 */
static bool type_has_pointer_rec(Type *t, std::vector<Type *> &seen)
{
    if (!t) return false;
    for (size_t i = 0; i < seen.size(); i++)
        if (seen[i] == t) return false;
    seen.push_back(t);
    switch (t->kind) {
    case TY_PTR:
    case TY_FUNC:
        return true;
    case TY_ARRAY:
        return type_has_pointer_rec(t->base, seen);
    case TY_STRUCT:
        if (t->is_iface) return true;
        for (size_t i = 0; i < t->fields.size(); i++)
            if (type_has_pointer_rec(t->fields[i].ty, seen)) return true;
        return false;
    default:
        return false;
    }
}

static bool type_has_pointer(Type *t)
{
    std::vector<Type *> seen;
    return type_has_pointer_rec(t, seen);
}

/* Volatile access is an observable side effect, so neither @[pure] nor
 * @[readonly] may touch a volatile value or a pointer that can reach one. */
static bool type_has_volatile_rec(Type *t, std::vector<Type *> &seen)
{
    if (!t) return false;
    for (size_t i = 0; i < seen.size(); i++)
        if (seen[i] == t) return false;
    seen.push_back(t);
    if (t->is_volatile) return true;
    switch (t->kind) {
    case TY_PTR:
    case TY_ARRAY:
        return type_has_volatile_rec(t->base, seen);
    case TY_STRUCT:
        for (size_t i = 0; i < t->fields.size(); i++)
            if (type_has_volatile_rec(t->fields[i].ty, seen)) return true;
        return false;
    case TY_FUNC:
        if (type_has_volatile_rec(t->ret, seen)) return true;
        for (int i = 0; i < t->nparams; i++)
            if (type_has_volatile_rec(t->params[i], seen)) return true;
        return false;
    default:
        return false;
    }
}

static bool type_has_volatile(Type *t)
{
    std::vector<Type *> seen;
    return type_has_volatile_rec(t, seen);
}

/* A 档(readonly)要求每个数据指针的指向对象在每一层都带 const。
 * 接口值在语言层是不透明句柄,其内部 self/vt 指针不作为可写数据暴露;
 * readonly 接口方法本身也受 A2 检查,实现方法必须 readonly。 */
static bool type_deep_const_ok_rec(Type *t, std::vector<Type *> &seen)
{
    if (!t) return true;
    for (size_t i = 0; i < seen.size(); i++)
        if (seen[i] == t) return true;
    seen.push_back(t);
    switch (t->kind) {
    case TY_PTR:
        return t->base && t->base->is_const && type_deep_const_ok_rec(t->base, seen);
    case TY_ARRAY:
        return type_deep_const_ok_rec(t->base, seen);
    case TY_STRUCT:
        if (t->is_iface) return true;   /* 不透明句柄,见上 */
        for (size_t i = 0; i < t->fields.size(); i++)
            if (!type_deep_const_ok_rec(t->fields[i].ty, seen)) return false;
        return true;
    case TY_FUNC:
        return true;                    /* 函数不是可写数据;间接调用另由 P2 禁止 */
    default:
        return true;
    }
}

static bool type_deep_const_ok(Type *t)
{
    std::vector<Type *> seen;
    return type_deep_const_ok_rec(t, seen);
}

static void pure_expr(Func *f, Node *n);
static void pure_stmt(Func *f, Node *n);

static const char *tier_word(Func *f)
{
    return f->is_pure ? "pure" : "readonly";
}

static void pure_err(Func *f, int line, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    const char *saved = g_file;
    if (f->file) g_file = f->file;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    type_err(line, "%s function '%s': %s", tier_word(f), func_label(f->name), buf);
    g_file = saved;
}

static const char *pure_local_name(Local *l)
{
    return (l && l->name) ? l->name : "?";
}

static void pure_check_type(Func *f, Type *t, int line, const char *what)
{
    if (!t) return;
    if (type_has_volatile(t))
        pure_err(f, line, "%s uses volatile type %s; volatile accesses are side effects "
                 "and cannot appear in pure/readonly functions", what, type_name(t));
    if (f->is_pure) {
        if (type_has_pointer(t))
            pure_err(f, line, "%s uses pointer-containing type %s; pure (B) functions must be pointer-free",
                     what, type_name(t));
    } else if (f->is_readonly) {
        if (!type_deep_const_ok(t))
            pure_err(f, line, "%s uses type %s whose pointer targets are not recursively const; "
                     "readonly (A) functions require deep const pointers", what, type_name(t));
    }
}

/* P1: only parameters, locals, and constexpr literals. A non-constexpr static/global
 * binding is a storage object the pure function must not touch. */
static void pure_check_var(Func *f, Node *n)
{
    Local *l = n->local;
    if (!l) return;
    if (l->is_static && !l->is_constexpr)
        pure_err(f, n->line,
                 "accesses non-constexpr global/static variable '%s'; only parameters, locals, "
                 "and constexpr literals are allowed", pure_local_name(l));
}

/* Return the stack binding whose storage an lvalue refers to without following a
 * pointer.  p.x where p is a pointer is not the storage of the local binding p. */
static Local *root_storage_local(Node *n)
{
    while (n) {
        if (n->kind == ND_VAR) return n->local;
        if (n->kind == ND_MEMBER || n->kind == ND_INDEX) {
            if (n->lhs && n->lhs->ty && n->lhs->ty->kind == TY_PTR) return NULL;
            n = n->lhs;
            continue;
        }
        if (n->kind == ND_CAST) { n = n->lhs; continue; }
        return NULL;
    }
    return NULL;
}

/* A1 escape: an array-typed stack subobject implicitly decays to a pointer when used
 * as a call argument, a pointer initializer, or a cast.  A mutable binding that does
 * this is explicitly treated as escaping and rejected. */
static void array_escape_expr(Func *f, Node *e)
{
    if (!e) return;
    if (e->kind == ND_COND) {
        array_escape_expr(f, e->then);
        array_escape_expr(f, e->els);
        return;
    }
    Local *l = root_storage_local(e);
    if (l && !(l->ty && l->ty->is_const) && !l->is_constexpr)
        pure_err(f, e->line,
                 "mutable binding '%s' escapes through array-to-pointer decay; declare it const",
                 pure_local_name(l));
}

/* P3: a cast may not discard const on any pointer level.  Top-level value const is a
 * binding property, not pointee qualifier, so ordinary numeric casts are untouched. */
static bool cast_drops_const(Type *s, Type *d)
{
    if (!s || !d) return false;
    if (s->kind == TY_ARRAY) {
        if (d->kind == TY_PTR) {
            if (s->is_const && !d->base->is_const) return true;
            return cast_drops_const(s->base, d->base);
        }
        return false;
    }
    if (s->kind != TY_PTR) return false;
    if (d->kind != TY_PTR) return true;   /* pointer->integer/other: the const target is lost */
    if (s->base && s->base->is_const && d->base && !d->base->is_const) return true;
    if (!s->base || !d->base) return false;
    return cast_drops_const(s->base, d->base);
}

static void check_call_arg_arrays(Func *f, Node *call, Type **params, int nparams, bool variadic)
{
    int i = 0;
    for (NodeList *a = call->args; a; a = a->next, i++) {
        Node *arg = a->node;
        if (!arg || !arg->ty || arg->ty->kind != TY_ARRAY) continue;
        bool pointer_context = i < nparams && params[i] &&
                               (params[i]->kind == TY_PTR || params[i]->kind == TY_ARRAY);
        if (!pointer_context && i >= nparams && variadic) pointer_context = true;
        if (pointer_context) array_escape_expr(f, arg);
    }
}

static void pure_expr(Func *f, Node *n)
{
    if (!n) return;
    pure_check_type(f, n->ty, n->line, "expression");
    switch (n->kind) {
    case ND_NUM:
    case ND_STR:
    case ND_FPTR:
        return;
    case ND_ATOMIC_LOAD:
    case ND_ATOMIC_STORE:
    case ND_ATOMIC_FETCH_ADD:
    case ND_ATOMIC_EXCHANGE:
    case ND_ATOMIC_CAS:
        pure_err(f, n->line, "atomic operations are side effects and cannot be used "
                 "in pure/readonly functions");
        return;
    case ND_VAR:
        pure_check_var(f, n);
        return;
    case ND_ASSIGN:
        if (n->rhs && n->rhs->ty && n->rhs->ty->kind == TY_ARRAY &&
            n->lhs && n->lhs->ty && n->lhs->ty->kind == TY_PTR)
            array_escape_expr(f, n->rhs);
        pure_expr(f, n->lhs);
        pure_expr(f, n->rhs);
        return;
    case ND_POSTINC:
    case ND_POSTDEC:
        pure_expr(f, n->lhs);
        return;
    case ND_CALL:
        if (!n->fn)
            pure_err(f, n->line, "calls an unresolved function");
        if (func_tier(n->fn) < func_tier(f)) {
            if (func_tier(n->fn) == 0)
                pure_err(f, n->line, "calls '%s', which is neither readonly nor pure",
                         func_label(n->fn->name));
            pure_err(f, n->line, "calls %s function '%s'; %s functions may only call same-tier "
                     "or higher-tier functions", tier_word(n->fn), func_label(n->fn->name),
                     tier_word(f));
        }
        check_call_arg_arrays(f, n, n->fn->params, n->fn->nparams, n->fn->variadic);
        for (NodeList *a = n->args; a; a = a->next) pure_expr(f, a->node);
        return;
    case ND_ICALL:
        pure_err(f, n->line,
                 "cannot call a function pointer: P2 tier closure is not part of the function type");
        return;
    case ND_IFACE_CALL:
    {
        Type *t = n->lhs ? n->lhs->ty : NULL;
        if (t && t->kind == TY_PTR) t = t->base;
        if (!t || !t->is_iface || n->field < 0 || n->field >= (int)t->imeths.size()) {
            pure_err(f, n->line, "cannot resolve interface method '%s'", n->name ? n->name : "?");
            return;
        }
        IfaceMethod *m = &t->imeths[n->field];
        if (iface_method_tier(m) < func_tier(f))
            pure_err(f, n->line, "calls interface method '%s' whose tier is lower than the caller's; "
                     "P2 requires same-tier or higher-tier", n->name ? n->name : "?");
        pure_expr(f, n->lhs);
        check_call_arg_arrays(f, n, m->params, m->nparams, false);
        for (NodeList *a = n->args; a; a = a->next) pure_expr(f, a->node);
        return;
    }
    case ND_ADDR:
    {
        Local *l = root_storage_local(n->lhs);
        if (l && l->is_constexpr)
            pure_err(f, n->line, "cannot take the address of constexpr binding '%s'; "
                     "constexpr in tiered functions is a literal", pure_local_name(l));
        if (l && !(l->ty && l->ty->is_const) && !l->is_constexpr)
            pure_err(f, n->line,
                     "mutable binding '%s' escapes: its address is taken; declare it const",
                     pure_local_name(l));
        pure_expr(f, n->lhs);
        return;
    }
    case ND_CAST:
        if (cast_drops_const(n->lhs ? n->lhs->ty : NULL, n->ty))
            pure_err(f, n->line, "cast drops const; P3 forbids const-dropping casts");
        if (n->lhs && n->lhs->ty && n->lhs->ty->kind == TY_ARRAY && n->ty && n->ty->kind == TY_PTR)
            array_escape_expr(f, n->lhs);
        pure_expr(f, n->lhs);
        return;
    case ND_MEMBER:
    case ND_DEREF:
    case ND_NEG:
    case ND_BNOT:
        pure_expr(f, n->lhs);
        return;
    case ND_INDEX:
    case ND_ADD:
    case ND_SUB:
    case ND_MUL:
    case ND_DIV:
    case ND_MOD:
    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE:
    case ND_GT:
    case ND_GE:
    case ND_LAND:
    case ND_LOR:
    case ND_AND:
    case ND_OR:
    case ND_XOR:
    case ND_SHL:
    case ND_SHR:
        pure_expr(f, n->lhs);
        pure_expr(f, n->rhs);
        return;
    case ND_COND:
        pure_expr(f, n->cond);
        pure_expr(f, n->then);
        pure_expr(f, n->els);
        return;
    case ND_EXPR:
        pure_expr(f, n->lhs);
        pure_expr(f, n->rhs);
        return;
    case ND_BLOCKEXPR:
        for (NodeList *l = n->list; l; l = l->next) pure_stmt(f, l->node);
        return;
    case ND_DECL:
    case ND_BLOCK:
    case ND_IF:
    case ND_WHILE:
    case ND_FOR:
    case ND_DOWHILE:
    case ND_RETURN:
        pure_stmt(f, n);
        return;
    case ND_BREAK:
    case ND_CONTINUE:
        return;
    case ND_DEFER:
        pure_stmt(f, n->lhs);
        return;
    default:
        pure_err(f, n->line, "contains an unsupported operation");
        return;
    }
}

static void pure_stmt(Func *f, Node *n)
{
    if (!n) return;
    switch (n->kind) {
    case ND_BLOCK:
        for (NodeList *l = n->list; l; l = l->next) pure_stmt(f, l->node);
        return;
    case ND_IF:
        pure_expr(f, n->cond);
        pure_stmt(f, n->then);
        pure_stmt(f, n->els);
        return;
    case ND_WHILE:
        pure_expr(f, n->cond);
        pure_stmt(f, n->then);
        return;
    case ND_DOWHILE:
        pure_stmt(f, n->then);
        pure_expr(f, n->cond);
        return;
    case ND_FOR:
        pure_stmt(f, n->lhs);
        if (n->cond) pure_expr(f, n->cond);
        if (n->rhs) pure_expr(f, n->rhs);
        pure_stmt(f, n->then);
        return;
    case ND_RETURN:
        if (n->lhs) {
            if (n->lhs->ty && n->lhs->ty->kind == TY_ARRAY &&
                f->ret && f->ret->kind == TY_PTR)
                array_escape_expr(f, n->lhs);
            pure_expr(f, n->lhs);
        }
        return;
    case ND_DECL:
        if (n->local) {
            if (n->local->is_static && !n->local->is_constexpr)
                pure_err(f, n->line,
                         "declares static/global binding '%s'; only constexpr literals are allowed",
                         pure_local_name(n->local));
            pure_check_type(f, n->local->ty, n->line, "local variable");
        }
        if (n->rhs) {
            if (n->rhs->ty && n->rhs->ty->kind == TY_ARRAY && n->local &&
                n->local->ty && n->local->ty->kind == TY_PTR)
                array_escape_expr(f, n->rhs);
            pure_expr(f, n->rhs);
        }
        return;
    case ND_EXPR:
        if (n->lhs) pure_expr(f, n->lhs);
        if (n->rhs) pure_expr(f, n->rhs);
        return;
    case ND_BREAK:
    case ND_CONTINUE:
        return;
    case ND_DEFER:
        pure_stmt(f, n->lhs);
        return;
    default:
        pure_expr(f, n);
        return;
    }
}

/* 解析函数/方法签名后立即检查签名本身的档位合法性。这样 pure 方法、
 * readonly 的浅 const 接收者等错误不会被文件后面的无关语法错误抢先。 */
static void check_pure_signature(Func *f)
{
    if (!func_tier(f)) return;
    if (f->is_pure && f->is_method && f->nparams > 0 && f->params[0] &&
        f->params[0]->kind == TY_PTR)
        pure_err(f, f->line,
                 "pure (B) methods are impossible: 'this' is a pointer; mark the method readonly");
    for (int i = 0; i < f->nparams; i++) {
        Type *pt = f->params[i];
        const char *nm = (f->param_names && f->param_names[i]) ? f->param_names[i] : "?";
        if (!pt || !pt->is_const)
            pure_err(f, f->line, "parameter '%s' must be declared const", nm);
        char what[128];
        snprintf(what, sizeof what, "parameter '%s'", nm);
        pure_check_type(f, pt, f->line, what);
    }
    pure_check_type(f, f->ret, f->line, "return type");
}

static void check_pure_func(Func *f)
{
    if (!func_tier(f)) return;
    check_pure_signature(f);
    if (!f->body) return;
    pure_stmt(f, f->body);
}

static void validate_pure_functions(void)
{
    for (Func *f = g_funcs; f; f = f->next) check_pure_func(f);
}

/* 类值 -> 接口:自动插入 X_as_I(&x)。全语言只有这一种隐式转换,
 * 所以检查点唯一:找不到 impl 就在这里报错。 */
static Node *coerce_to_iface(Type *want, Node *e, int line)
{
    if (!want || !e || !e->ty) return e;
    if (!want->is_iface || e->ty == want) return e;

    Type *st = NULL;
    bool  is_ptr = false;
    if (e->ty->kind == TY_STRUCT && !e->ty->is_iface) st = e->ty;
    else if (e->ty->kind == TY_PTR && e->ty->base->kind == TY_STRUCT &&
             !e->ty->base->is_iface) { st = e->ty->base; is_ptr = true; }
    else if (e->ty->kind == TY_I8 || e->ty->kind == TY_I16 || e->ty->kind == TY_I32 ||
             e->ty->kind == TY_I64 || e->ty->kind == TY_F64 || e->ty->kind == TY_F32) st = e->ty;
    if (!st) return e;

    char *fname = fmt("%s_as_%s", type_key(st), want->name);
    Func *f = find_func(fname);
    if (!f)
        type_err(line, "%s does not implement interface %s "
                       "(write  impl %s for %s { ... })",
                 type_name(st), want->name, want->name,
                 st->kind == TY_STRUCT ? st->name : type_name(st));

    Node *arg = NULL;
    if (is_ptr) {
        arg = e;
    } else {
        if (!(e->kind == ND_VAR || e->kind == ND_MEMBER || e->kind == ND_INDEX ||
              e->kind == ND_DEREF))
            type_err(line, "cannot convert a temporary %s to interface %s; "
                           "store it in a variable first",
                     type_name(e->ty), type_name(want));
        arg = new_node(ND_ADDR, ptr_to(st));
        arg->lhs = e;
    }
    Node *call = new_node(ND_CALL, want);
    call->fn   = f;
    call->name = f->name;
    call->args = push(NULL, arg);
    return call;
}

/* Basic scalar -> any: implicit boxing. The reverse conversion is only
 * accepted in an explicit cast and is handled in unary(). */
static Node *coerce_to_any(Type *want, Node *e, int line)
{
    if (!want || !want->is_any || !e || !e->ty) return e;
    if (e->ty->is_any) return e;
    if (!is_any_boxable(e->ty)) return e;
    Node *n = new_node(ND_CAST, want);
    n->lhs  = e;
    n->line = line;
    return n;
}

/* 按被调函数的形参表,把每个实参做一次接口转换 */
static void coerce_call_args(Node *call, Type **params, int nparams)
{
    int i = 0;
    for (NodeList *l = call->args; l; l = l->next, i++) {
        if (i < nparams) {
            l->node = coerce_to_iface(params[i], l->node, l->node->line);
            l->node = coerce_to_any(params[i], l->node, l->node->line);
        }
    }
}

/* Explicit atomic intrinsics. These operate on ordinary integer memory, not
 * on a C _Atomic storage type; no aggregate/pointer atomics in this first
 * version. */
static int atomic_order_check(const char *name, long long ord, int line)
{
    if (ord == 1)
        type_err(line, "memory_order_consume is not supported; use ACQUIRE for %s", name);
    bool ok = false;
    if (strcmp(name, "atomic_load") == 0)
        ok = (ord == 0 || ord == 2 || ord == 5);
    else if (strcmp(name, "atomic_store") == 0)
        ok = (ord == 0 || ord == 3 || ord == 5);
    else
        ok = (ord == 0 || ord == 2 || ord == 3 || ord == 4 || ord == 5);
    if (!ok)
        type_err(line, "invalid memory order %lld for %s "
                 "(use ATOMIC_RELAXED / ACQUIRE / RELEASE / ACQ_REL / SEQ_CST as appropriate)",
                 ord, name);
    return (int)ord;
}

static void atomic_value_check(Type *t, Node *v, const char *name, int line)
{
    if (!v || !v->ty) return;
    if (!(type_eq(t, v->ty) || (is_int(t) && is_int(v->ty))))
        type_err(line, "%s value must be %s, got %s", name, type_name(t), type_name(v->ty));
}

static Node *parse_atomic_intrinsic(const char *name, int line)
{
    expect("(");
    Node *a[4];
    int n = 0;
    if (!accept(")")) {
        for (;;) {
            if (n >= 4) type_err(line, "%s has too many arguments", name);
            a[n++] = assign();
            if (!accept(",")) break;
        }
        expect(")");
    }
    int want = (strcmp(name, "atomic_load") == 0) ? 2
             : (strcmp(name, "atomic_store") == 0) ? 3
             : (strcmp(name, "atomic_compare_exchange") == 0) ? 4 : 3;
    if (n != want)
        type_err(line, "%s expects %d arguments, got %d", name, want, n);
    if (!a[0] || !a[0]->ty || a[0]->ty->kind != TY_PTR)
        type_err(line, "%s expects a pointer as argument 1, got %s", name,
                 a[0] && a[0]->ty ? type_name(a[0]->ty) : "<none>");
    Type *t = a[0]->ty->base;
    if (type_has_volatile(t))
        type_err(line, "atomic operations cannot be combined with volatile yet");
    if (!is_int(t) || t->is_bool)
        type_err(line, "atomic operations currently support non-bool integer types only, got %s",
                 type_name(t));
    bool mutating = strcmp(name, "atomic_load") != 0;
    if (mutating && t->is_const)
        type_err(line, "%s needs a pointer to mutable memory, got %s", name, type_name(a[0]->ty));
    if (strcmp(name, "atomic_fetch_add") == 0 && t->is_const)
        type_err(line, "atomic_fetch_add needs a pointer to mutable memory");

    int oi = (strcmp(name, "atomic_load") == 0) ? 1
           : (strcmp(name, "atomic_store") == 0) ? 2 : 2;
    if (strcmp(name, "atomic_compare_exchange") == 0) oi = 3;
    long long ord = 0;
    if (!eval_const(a[oi], &ord))
        type_err(line, "%s memory order must be a constant expression", name);
    ord = atomic_order_check(name, ord, line);

    Node *r = NULL;
    if (strcmp(name, "atomic_load") == 0) {
        r = new_node(ND_ATOMIC_LOAD, unconst_type(t));
        r->lhs = a[0];
        r->ival = ord;
        return r;
    }
    if (strcmp(name, "atomic_store") == 0) {
        atomic_value_check(t, a[1], name, line);
        r = new_node(ND_ATOMIC_STORE, &ty_void);
        r->lhs = a[0];
        r->rhs = a[1];
        r->ival = ord;
        return r;
    }
    if (strcmp(name, "atomic_compare_exchange") == 0) {
        atomic_value_check(t, a[1], name, line);
        atomic_value_check(t, a[2], name, line);
        r = new_node(ND_ATOMIC_CAS, &ty_bool);
        r->lhs = a[0];
        r->rhs = a[1];
        r->cond = a[2];
        r->ival = ord;
        return r;
    }
    atomic_value_check(t, a[1], name, line);
    r = new_node(strcmp(name, "atomic_fetch_add") == 0 ? ND_ATOMIC_FETCH_ADD
                                                       : ND_ATOMIC_EXCHANGE, t);
    r->lhs = a[0];
    r->rhs = a[1];
    r->ival = ord;
    return r;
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
        bool tok_rune = t->is_rune;
        bool tok_bad_char = t->bad_char;
        long long tok_val = t->ival;
        next();
        if (tok_bad_char)
            die("char literal must be a single ASCII byte; use a UTF-8 string or a rune literal");
        if (tok_rune) {
            if (tok_val < 0)
                die("invalid rune literal; write '\\u{HEX}' with a Unicode scalar value");
            Node *rn = new_node(ND_NUM, &ty_rune);
            rn->ival = tok_val;
            return rn;
        }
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
        /* 十六进制字面量里也可能有 'e'/'E'(0xE0 不是浮点) */
        bool is_hex = (t->text[0] == '0' && (t->text[1] == 'x' || t->text[1] == 'X'));
        if (!is_hex && (isdigit((unsigned char)t->text[0]) || t->text[0] == '.') &&
            (strchr(t->text, '.') || strchr(t->text, 'e') || strchr(t->text, 'E'))) {
            size_t tl = strlen(t->text);
            n->ty   = (tl > 0 && (t->text[tl - 1] == 'f' || t->text[tl - 1] == 'F')) ? &ty_f32 : &ty_f64;
            n->name = t->text;
        }
        return n;
    }
    if (t->kind == TK_STR) {
        next();
        Node *n = new_node(ND_STR, ptr_to(&ty_i8));
        n->str  = t->str;
        n->slen = t->slen;
        n->gname = fmt("@.str%zu", g_strlits.size());
        g_strlits.push_back(StrLit{n->gname, t->str, t->slen});


        n->ival = (long long)g_strlits.size() - 1;
        return n;
    }
    if (t->kind == TK_IDENT) {
        next();
        char *name = t->text;
        /* value { ... } —— 块表达式。第一句必须声明它的返回值:
         *     value { __ret: int; ... }
         * 类型和"这里花了一个槽"都写在源码里,编译器也不用猜。 */
        if (strcmp(name, "value") == 0 && is_punct(peek(), "{")) {
            next();                       /* { */
            scope_enter();
            Node *b = new_node(ND_BLOCKEXPR, nullptr);
            if (!(peek()->kind == TK_IDENT && strcmp(peek()->text, "__ret") == 0) ||
                !is_punct(&toks[tok_i + 1], ":"))
                die("a value block must start by declaring its result:  __ret: <type>;");
            next();                       /* __ret */
            expect(":");
            Type *ty = declspec();
            expect(";");
            Local *rl = add_local((char *)"__ret", ty);
            Node *d = new_node(ND_DECL, ty);
            d->name  = (char *)"__ret";
            d->local = rl;
            b->list = push(b->list, d);   /* 走正常的声明路径:零初始化 */
            g_blocks.push_back(BlockVal{ty, rl});
            while (!accept("}")) {
                if (peek()->kind == TK_EOF) die("unterminated block expression");
                b->list = push(b->list, stmt());
            }
            g_blocks.pop_back();
            scope_leave();
            b->ty    = ty;
            b->local = rl;
            return b;
        }
        /* 命名空间只能用 :: 访问;`.` 只留给成员和枚举。
         * 除非这个名字同时是个局部变量(那就仍按成员访问走)。 */
        if (is_namespace(name) && is_punct(peek(), ".") && toks[tok_i + 1].kind == TK_IDENT &&
            !find_local(name))
            die("'%s' is a namespace: write %s::%s (namespaces use ::, not .)",
                name, name, toks[tok_i + 1].text);
        /* a::b::c -> a_b_c —— 编译期解析,不经过符号表的隐式规则 */
        if (is_punct(peek(), "::")) {
            char *mapped = resolve_import_alias_here(name);
            if (mapped) name = mapped;
        }
        while (is_punct(peek(), "::") && toks[tok_i + 1].kind == TK_IDENT) {
            next();
            char *part = expect_ident();
            name = sym2(name, part);
        }
        /* 块表达式里的 `__ret`:就是块开头声明的那一个(内层遮蔽外层) */
        if (strcmp(name, "__ret") == 0 && !g_blocks.empty() && g_blocks.back().local &&
            !is_punct(peek(), "(")) {
            BlockVal &bv = g_blocks.back();
            Node *rn = new_node(ND_VAR, bv.ty);
            rn->name  = (char *)"__ret";
            rn->local = bv.local;
            return rn;
        }
        /* `result` —— Nim 风格的隐式返回变量:类型 = 返回类型,初值二进制零。
         * 不是魔法:它就是一个普通局部变量,只是由编译器预先声明。 */
        if (strcmp(name, "__ret") == 0 && g_pfn && g_pfn->ret &&
            g_pfn->ret->kind != TY_VOID && !is_punct(peek(), "(")) {
            if (!g_pfn->result) {
                g_pfn->result = add_local((char *)"__ret", g_pfn->ret);
                g_pfn->uses_result = true;
            }
            Node *rn = new_node(ND_VAR, g_pfn->ret);
            rn->name  = (char *)"__ret";
            rn->local = g_pfn->result;
            return rn;
        }
        if (strcmp(name, "_Generic") == 0 && is_punct(peek(), "(")) {
            next();
            Node *ctrl = assign();
            Type *ct = ctrl->ty;
            if (ct->kind == TY_ARRAY) ct = ptr_to(ct->base);   /* 数组先退化成指针 */
            Node *chosen = NULL;
            bool  hasdef = false;
            while (accept(",")) {
                if (is_ident(peek(), "default")) {
                    next();
                    expect(":");
                    Node *e = assign();
                    if (!chosen) { chosen = e; hasdef = true; }
                    continue;
                }
                Type *bt = declspec();
                expect(":");
                Node *e = assign();
                if (!chosen && type_eq(bt, ct)) chosen = e;
            }
            expect(")");
            if (!chosen)
                die("_Generic on type %s has no matching branch and no default", type_name(ct));
            (void)hasdef;
            /* C 里 _Generic 选出的是函数designator,后面可以直接跟实参 */
            if (is_punct(peek(), "(") && chosen->kind == ND_FPTR) {
                next();
                Node *call = new_node(ND_CALL, chosen->fn->ret);
                call->name = chosen->fn->name;
                call->fn   = chosen->fn;
                if (!accept(")")) {
                    do {
                        call->args = push(call->args, assign());
                    } while (accept(","));
                    expect(")");
                }
                return call;
            }
            return chosen;
        }
        /* Dir.UP —— 枚举成员的限定访问(纯编译期,和裸 UP 生成完全相同的 IR) */
        if (is_punct(peek(), ".") && toks[tok_i + 1].kind == TK_IDENT && is_enum_type_name(name)) {
            next();
            char *mn = expect_ident();
            EnumConst *m = find_enum_member(name, mn);
            if (!m) die("'%s' has no member '%s'", name, mn);
            Node *n = new_node(ND_NUM, m->ty);
            n->ival = m->val;
            return n;
        }
        EnumConst *ec = find_enum_const(name);
        if (ec)   /* 裸名不再接受:一个概念只有一种写法 */
            die("'%s' is a member of enum '%s' -- write %s.%s", name, ec->owner, ec->owner, name);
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
            Func *mf = find_clasp_func(name);
            if (!mf)
                die("'move' is not part of clasp: struct values are copied bytewise; "
                    "use '=' (and release resources yourself, like C)");
        }
        if ((strcmp(name, "atomic_load") == 0 ||
             strcmp(name, "atomic_store") == 0 ||
             strcmp(name, "atomic_fetch_add") == 0 ||
             strcmp(name, "atomic_exchange") == 0 ||
             strcmp(name, "atomic_compare_exchange") == 0) &&
            is_punct(peek(), "(")) {
            return parse_atomic_intrinsic(name, peek()->line);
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
                coerce_call_args(call, fl->ty->params, fl->ty->nparams);
                return call;
            }
            next();
            Node *call = new_node(ND_CALL, NULL);
            call->name = name;
            call->fn   = find_clasp_func(name);
            if (!call->fn) {
                GenericDef *gf = find_gfunc_scoped(name);
                if (gf) {
                    if (!accept(")")) {
                        do {
                            call->args = push(call->args, assign());
                        } while (accept(","));
                        expect(")");
                    }
                    std::vector<Type *> bound(gf->params.size(), NULL);
                    int ai = 0;
                    for (NodeList *l = call->args; l; l = l->next, ai++) {
                        if (ai >= gf->pat_nparams)
                            die("%s takes %d argument(s), got more", gf->name, gf->pat_nparams);
                        if (!unify_pat(gf->pat_params[ai], l->node->ty, gf, bound))
                            die("cannot deduce the type parameters of %s: argument %d has type %s, "
                                "but the parameter is %s", gf->name, ai + 1,
                                type_name(l->node->ty), type_name(gf->pat_params[ai]));
                    }
                    if (ai != gf->pat_nparams)
                        die("%s takes %d argument(s), got %d", gf->name, gf->pat_nparams, ai);
                    for (size_t i = 0; i < bound.size(); i++)
                        if (!bound[i])
                            die("cannot deduce type parameter %s of %s from the arguments",
                                gf->params[i], gf->name);
                    call->fn = instantiate_gfunc(gf, bound);
                    call->ty = call->fn->ret;
                    coerce_call_args(call, call->fn->params, call->fn->nparams);
                    check_call_args(call, call->fn);
                    return call;
                }
                die("undeclared function '%s'", name);
            }
            if (!accept(")")) {
                do {
                    call->args = push(call->args, assign());
                } while (accept(","));
                expect(")");
            }
            coerce_call_args(call, call->fn->params, call->fn->nparams);
            check_call_args(call, call->fn);
            call->ty = call->fn->ret;
            call->ty = call->fn->ret;
            return call;
        }
        Func *pf = find_clasp_func(name);
        if (pf) {
            Node *fp = new_node(ND_FPTR, func_type(pf->ret, pf->params, pf->nparams));
            fp->fn = pf;
            return fp;
        }
        Local *l = find_local(name);
        if (!l && g_cur_class) {
            int idx = -1;
            for (int i = 0; i < g_cur_class->fields.size(); i++)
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
        if (!l) {
            bool type_name = find_class(name) != NULL || find_alias(name) != NULL ||
                             find_builtin_type(name) != NULL ||
                             strcmp(name, "unsigned") == 0 || strcmp(name, "signed") == 0;
            bool decl_follows = peek()->kind == TK_IDENT && tok_i + 1 < ntok &&
                                (is_punct(&toks[tok_i + 1], ";") ||
                                 is_punct(&toks[tok_i + 1], "=") ||
                                 is_punct(&toks[tok_i + 1], ",") ||
                                 is_punct(&toks[tok_i + 1], "[") ||
                                 is_punct(&toks[tok_i + 1], ")"));
            if (type_name && decl_follows)
                die("'%s' is a type, not a variable: C-style declarations are removed; "
                    "write  var %s: %s;  (or a const declaration)",
                    name, peek()->text, name);
            if (is_punct(peek(), "<")) {
                GenericDef *gf = find_gfunc_scoped(name);
                if (gf && gf->is_func)
                    die("generic function '%s' cannot take explicit type arguments; "
                        "type parameters are inferred from the call arguments: write  %s(...)",
                        name, name);
            }
            die("undeclared variable '%s'", name);
        }
        if (l->pkg && !l->is_public && !same_package(l->pkg))
            die("global '%s' is private to package '%s'; mark it @[public] to import it",
                name, l->pkg);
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
            require_mutable(n);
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
        if (is_punct(peek(), "->"))
            die("use '.' instead of '->' -- pointers dereference automatically (p.x)");
        if (!is_punct(peek(), ".")) break;
        next();   /* 成员访问只有 `.`:指针自动解引用,不需要 -> */

        char *nm  = expect_ident();
        /* p.x 里 p 是指针时自动退一层(和 Go 一样,codegen 早就支持了) */
        bool  was_ptr = (n->ty->kind == TY_PTR);
        Type *st  = was_ptr ? n->ty->base : n->ty;
        bool  st_const = st->is_const;
        bool  st_volatile = st->is_volatile;
        int idx = -1;
        for (int i = 0; i < st->fields.size(); i++)
            if (strcmp(st->fields[i].name, nm) == 0) idx = i;

        if (st->is_iface) {
            if (!is_punct(peek(), "(")) die("interface %s has no accessible fields", st->name);
            int mi = -1;
            for (int i = 0; i < st->imeths.size(); i++)
                if (strcmp(st->imeths[i].name, nm) == 0) mi = i;
            if (mi < 0) die("interface %s has no method %s", st->name, nm);
            /* 带 Self 参数/返回的方法不是对象安全的:只能通过约束静态调用 */
            {
                IfaceMethod &imm = st->imeths[mi];
                bool bad = type_has_self(imm.ret);
                for (int k = 0; k < imm.nparams && !bad; k++)
                    if (type_has_self(imm.params[k])) bad = true;
                if (bad)
                    die("method %s of interface %s uses Self; it cannot be called through "
                        "an interface value -- use a generic constraint instead", nm, st->name);
            }
            next();
            Node *call = new_node(ND_IFACE_CALL, st->imeths[mi].ret);
            call->lhs            = n;
            call->field          = mi;
            call->name           = nm;
            call->is_method_call = was_ptr; /* 接收者是不是指针 */
            if (!accept(")")) {
                do {
                    call->args = push(call->args, assign());
                } while (accept(","));
                expect(")");
            }
            coerce_call_args(call, st->imeths[mi].params, st->imeths[mi].nparams);
            n = call;
            continue;
        }
        if (is_punct(peek(), "(")) {
            if (idx >= 0) die("%s is a field, not a method", nm);
            char *irn = method_sym(st, nm);
            Func *f = find_func(irn);
            if (!f) f = find_constrained_method(st, nm);
            if (!f) die("class %s has no method %s", st->name, nm);
            next();
            Node *call = new_node(ND_CALL, f->ret);
            call->fn = f;
            call->is_method_call = true;
            if (!was_ptr) {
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
            coerce_call_args(call, f->params, f->nparams);
            check_call_args(call, f);
            n = call;
            continue;
        }
        if (idx < 0) die("class %s has no field %s", st->name, nm);
        if (idx < 0) die("class %s has no field %s", st->name, nm);
        Node *d = n;   /* gen_addr 会处理指针接收者 */
        Type *mty = st->fields[idx].ty;
        if (st_const) mty = const_type(mty);
        if (st_volatile) mty = volatile_type(mty);
        Node *m = new_node(ND_MEMBER, mty);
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
        if (is_punct(peek(), "(") && is_type_start_at(tok_i + 1)) {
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
    if (is_punct(peek(), "(") && is_type_start_at(tok_i + 1)) {
        next();
        Type *ty = declspec();
        expect(")");
        Node *e = unary();
        if (ty->is_any) {
            if (!e->ty->is_any && !is_any_boxable(e->ty))
                type_err(e->line, "cannot cast %s to any: only basic scalar types can be boxed",
                         type_name(e->ty));
        } else if (e->ty->is_any) {
            if (!is_any_boxable(ty))
                type_err(e->line, "cannot cast any to %s: only basic scalar types can be unboxed",
                         type_name(ty));
        }
        Node *n = new_node(ND_CAST, ty);
        n->lhs = e;
        return n;
    }
    if (accept("++")) {
        Node *x = unary();
        require_mutable(x);
        Node *bin = bin_int(x, one_node(), ND_ADD, "++");
        Node *a   = new_node(ND_ASSIGN, x->ty);
        a->lhs = x;
        a->rhs = bin;
        return a;
    }
    if (accept("--")) {
        Node *x = unary();
        require_mutable(x);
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
    if (is_flt(l->ty) || is_flt(r->ty)) {
        int   cmp = (kind >= ND_EQ && kind <= ND_GE);
        Type *fy  = (l->ty->kind == TY_F64 || r->ty->kind == TY_F64) ? &ty_f64 : &ty_f32;
        Node *x   = new_node(kind, cmp ? &ty_i32 : fy);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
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
    Type *rt = (kind == ND_SHL || kind == ND_SHR)
        ? type_promote_int(l->ty)
        : type_usual_arith_int(l->ty, r->ty);
    Node *x = new_node(kind, rt);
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
    if (is_flt(l->ty) || is_flt(r->ty)) {
        Node *x = new_node(kind, &ty_i32);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
    bool ok_ptr = (l->ty->kind == TY_PTR && (is_int(r->ty) || r->ty->kind == TY_PTR || r->ty->kind == TY_FUNC)) ||
                  (r->ty->kind == TY_PTR && (is_int(l->ty) || l->ty->kind == TY_FUNC));
    bool ok_rune = l->ty->kind == TY_RUNE && r->ty->kind == TY_RUNE;
    if (!(is_int(l->ty) && is_int(r->ty)) && !ok_ptr && !ok_rune)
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
    if (is_int(n->then->ty) && is_int(n->els->ty)) {
        n->ty = type_usual_arith_int(n->then->ty, n->els->ty);
    } else if (n->then->ty->kind == TY_F64 || n->els->ty->kind == TY_F64) {
        n->ty = &ty_f64;
    } else if (n->then->ty->kind == TY_F32 || n->els->ty->kind == TY_F32) {
        n->ty = &ty_f32;
    } else {
        if (!type_eq(n->then->ty, n->els->ty))
            type_err(n->line, "?: branches have different types: %s and %s",
                     type_name(n->then->ty), type_name(n->els->ty));
        n->ty = n->then->ty;
    }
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
            require_mutable(n);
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
    if (is_punct(peek(), "<-"))
        die("'<-' is not part of clasp; use '=' to assign, ':=' to declare a new name");
    if (accept("=") || accept(":=")) {
        require_mutable(n);
        Node *r = assign();
        r = coerce_to_iface(n->ty, r, n->line);
        r = coerce_to_any(n->ty, r, n->line);
        if (is_char_mismatch(n->ty, r->ty, r))
            type_err(n->line, "cannot implicitly convert '%s' to '%s'; write a cast like (%s)expr",
                     type_name(r->ty), type_name(n->ty), type_name(n->ty));
        bool assign_ok = type_eq(n->ty, r->ty) || (is_int(n->ty) && is_int(r->ty));
        if (n->ty->kind == TY_PTR && (r->ty->kind == TY_PTR || r->ty->kind == TY_ARRAY))
            assign_ok = ptr_implicit_ok(n->ty, r->ty);
        if (!assign_ok)
            type_err(n->line, "assignment type mismatch: %s = %s", type_name(n->ty),
                     type_name(r->ty));
        Node *x = new_node(ND_ASSIGN, n->ty);
        x->lhs = n;
        x->rhs = r;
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
        x->ty = x->rhs->ty;
        n = x;
    }
    return n;
}

/* defer 里不允许 return/break/continue,也不允许嵌套 defer:
 * 这些控制流会绕过"把语句抄到出口"的展开点。 */
/* `<-` 已经删掉了:在它可能出现的每个位置给一句准确的提示,而不是 "expected ';'" */
static void reject_arrow(void)
{
    if (is_punct(peek(), "<-"))
        die("'<-' is not part of clasp; use '=' to assign, ':=' to declare a new name");
}

static bool has_abrupt(Node *n)
{
    if (!n) return false;
    if (n->kind == ND_RETURN || n->kind == ND_BREAK || n->kind == ND_CONTINUE ||
        n->kind == ND_DEFER) return true;
    if (has_abrupt(n->lhs) || has_abrupt(n->rhs) || has_abrupt(n->cond) ||
        has_abrupt(n->then) || has_abrupt(n->els) || has_abrupt(n->init) ||
        has_abrupt(n->step)) return true;
    for (NodeList *l = n->list; l; l = l->next) if (has_abrupt(l->node)) return true;
    for (NodeList *l = n->args; l; l = l->next) if (has_abrupt(l->node)) return true;
    return false;
}

static Node *stmt(void)
{
    /* defer stmt;  —— 离开当前作用域时执行(逆序),零运行时开销:
     * 它只是把这条语句抄到每个出口前面,不产生任何簿记指令。 */
    if (is_ident(peek(), "defer")) {
        next();
        Node *d = new_node(ND_DEFER, NULL);
        d->lhs = stmt();
        /* 里面的控制流会绕开"抄写点",直接拒掉 */
        if (has_abrupt(d->lhs))
            die("defer cannot contain return/break/continue/defer");
        return d;
    }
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
    if (is_ident(peek(), "static") && toks[tok_i + 1].kind == TK_IDENT &&
        is_punct(&toks[tok_i + 2], ":")) {
        next();
        char *nm = expect_ident();
        expect(":");
        Type *ty = declspec();
        if (strcmp(nm, "__ret") == 0)
            die("'__ret' is reserved: every function with a return type has it implicitly");
    if (find_local(nm)) type_err(peek()->line, "redeclaration of '%s'", nm);
        Local *l = add_local(nm, ty);
        long long v = 0;
        reject_arrow();
        if (accept("=")) {
            Node *rhs = assign();
            if (!eval_const(rhs, &v))
                die("static '%s' must be initialised with a constant expression", nm);
        }
        expect(";");
        l->is_static = true;
        l->ir = fmt("@$st%d", (int)g_statics.size());
        g_statics.push_back(StaticVar{l->ir, ty, v});
        Node *d = new_node(ND_DECL, ty);
        d->name  = nm;
        d->local = l;
        return d;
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
        if (!g_blocks.empty())
            type_err(peek()->line, "cannot return from inside a block expression");
        Node *n = new_node(ND_RETURN, NULL);
        if (!is_punct(peek(), ";")) n->lhs = expr();
        if (g_pfn && n->lhs) n->lhs = coerce_to_iface(g_pfn->ret, n->lhs, n->line);
        if (g_pfn && n->lhs) n->lhs = coerce_to_any(g_pfn->ret, n->lhs, n->line);
        expect(";");
        if (g_pfn) {
            Type *ret = g_pfn->ret;
            if (!n->lhs) {
                /* 裸 return = return result(Nim 语义);非 void 函数因此需要一个 result 槽 */
                if (ret->kind != TY_VOID && !g_pfn->result) {
                    g_pfn->result     = add_local((char *)"__ret", ret);
                    g_pfn->uses_result = true;
                }
            } else if (ret->kind == TY_VOID) {
                type_err(n->line, "%s returns void, cannot return a value of type %s", g_pfn->name,
                         type_name(n->lhs->ty));
            } else {
                bool ret_ok = type_eq(n->lhs->ty, ret) || (is_int(n->lhs->ty) && is_int(ret));
                if (ret->kind == TY_PTR &&
                    (n->lhs->ty->kind == TY_PTR || n->lhs->ty->kind == TY_ARRAY))
                    ret_ok = ptr_implicit_ok(ret, n->lhs->ty);
                if (!ret_ok)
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
        Type *lt = unconst_type(r->ty);
        Local *l = add_local(nm, lt);
        Node  *d = new_node(ND_DECL, lt);
        d->name  = nm;
        d->local = l;
        d->rhs   = r;
        expect(";");
        return d;
    }
    if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":=")) {
        /* b := expr —— 类型由右值决定(和 typeof 同一个逻辑) */
        char *nm = expect_ident();
        next();
        Node *r = assign();
        if (strcmp(nm, "__ret") == 0)
            die("'__ret' is reserved: every function with a return type has it implicitly");
    if (find_local(nm)) type_err(peek()->line, "redeclaration of '%s'", nm);
        Type *lt = unconst_type(r->ty);
        Local *l = add_local(nm, lt);
        Node *d = new_node(ND_DECL, lt);
        d->name  = nm;
        d->local = l;
        d->rhs   = r;
        expect(";");
        return d;
    }
    if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
        die("variable declarations need 'var' or 'const': write  var %s: ...  or  const %s: ...",
            peek()->text, peek()->text);
    }
    if (is_ident(peek(), "const") && toks[tok_i + 1].kind == TK_IDENT &&
        is_punct(&toks[tok_i + 2], ":")) {
        Node *d = decl_core();
        expect(";");
        return d;
    }
    if (is_ident(peek(), "const") && toks[tok_i + 1].kind == TK_IDENT &&
        is_punct(&toks[tok_i + 2], ":=")) {
        next(); /* const */
        char *nm = expect_ident();
        next(); /* := */
        Node *r = assign();
        for (Local *l = g_locals; l; l = l->next)
            if (!l->dead && l->depth == g_sdepth && strcmp(l->name, nm) == 0)
                type_err(peek()->line, "redeclaration of '%s'", nm);
        Type *ct = const_type(r->ty);
        Local *l = add_local(nm, ct);
        Node *d = new_node(ND_DECL, ct);
        d->name  = nm;
        d->local = l;
        d->rhs   = r;
        expect(";");
        return d;
    }
    if (is_ident(peek(), "var") && toks[tok_i + 1].kind == TK_IDENT &&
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
    /* auto 已删除:它是 C23 的拼写,和 := 完全重合 */
    if (is_ident(peek(), "auto") && toks[tok_i + 1].kind == TK_IDENT)
        die("'auto' was removed: use  x := expr  (or write the type:  var x: T = expr)");
    if (accept("for")) {
        expect("(");
        scope_enter();
        Node *n = new_node(ND_FOR, NULL);
        if (!is_punct(peek(), ";")) {
            if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":=")) {
                char *vn = expect_ident();
                next(); /* := */
                Node *r  = assign();
                Type *lt = unconst_type(r->ty);
                Local *lv = add_local(vn, lt);
                Node  *d  = new_node(ND_DECL, lt);
                d->name  = vn;
                d->local = lv;
                d->rhs   = r;
                n->lhs   = d;
            } else {
            if (is_ident(peek(), "auto") && toks[tok_i + 1].kind == TK_IDENT)
                die("'auto' was removed: use  x := expr  (or write the type:  var x: T = expr)");
            bool  prefixed = ((is_ident(peek(), "const") || is_ident(peek(), "var")) &&
                              toks[tok_i + 1].kind == TK_IDENT &&
                              is_punct(&toks[tok_i + 2], ":")) ||
                             is_ident(peek(), "constexpr");
            if (prefixed) {
                n->lhs = decl_core();
            } else if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
                die("variable declarations need 'var' or 'const': write  var %s: ...",
                    peek()->text);
            } else {
                Node *s = new_node(ND_EXPR, NULL);
                s->lhs = expr();
                n->lhs = s;
            }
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
        ty = const_type(ty);
        if (!is_int(ty))
            die("constexpr '%s' must have an integer type", nm);
        reject_arrow();
        if (!accept("=")) die("constexpr needs an initialiser");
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
    bool cst2 = false;
    if (is_ident(peek(), "const") && toks[tok_i + 1].kind == TK_IDENT &&
        is_punct(&toks[tok_i + 2], ":")) {
        next();
        cst2 = true;
    } else if (is_ident(peek(), "var") && toks[tok_i + 1].kind == TK_IDENT &&
               is_punct(&toks[tok_i + 2], ":")) {
        next();
    } else {
        die("variable declarations need 'var' or 'const': write  var name: type = ...");
    }
    if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
        char *nm  = expect_ident();
        expect(":");
        Type *ty = parse_array_suffix(declspec());
        if (cst2) {
            ty = const_type(ty);
        }
        if (strcmp(nm, "__ret") == 0)
            die("'__ret' is reserved: every function with a return type has it implicitly");
    if (find_local(nm)) type_err(peek()->line, "redeclaration of '%s'", nm);
        Local *l = add_local(nm, ty);
        Node  *n = new_node(ND_DECL, ty);
        n->name  = nm;
        n->local = l;
        reject_arrow();
        if (is_punct(peek(), "=") || is_punct(peek(), ":=")) {
            next();
            if (is_punct(peek(), "{")) {
                /* 数组初始化式:{1, 2, 3} —— 展开成逐元素赋值 */
                next();
                if (ty->kind == TY_STRUCT) {
                    /* 指定字段初始化:{.x = 3, .y = 4}
                     * 字段名写出来,编译器能核对 —— 位置式会丢掉"在给谁赋值"这条信息 */
                    Node *sblk = new_node(ND_BLOCK, NULL);
                    sblk->list = push(sblk->list, n);
                    int seen = 0;
                    while (!accept("}")) {
                        if (!accept(".")) die("expected '.field = value' in the initialiser of %s", type_name(ty));
                        char *fname = expect_ident();
                        Type *fty = NULL;
                        int   fidx = 0;
                        for (int k = 0; k < ty->fields.size(); k++)
                            if (strcmp(ty->fields[k].name, fname) == 0) { fty = ty->fields[k].ty; fidx = k; break; }
                        if (!fty) die("%s has no field '%s'", type_name(ty), fname);
                        if (seen & (1 << 0)) { /* 占位:重复字段检查留到下一步 */ }
                        seen++;
                        expect("=");
                        Node *val = assign();
                        val = coerce_to_any(fty, val, peek()->line);
                        Node *vn = new_node(ND_VAR, ty);
                        vn->local = l;
                        vn->name  = nm;
                        Node *mb = new_node(ND_MEMBER, fty);
                        mb->lhs  = vn;
                        mb->name = fname;
                        mb->field = fidx;
                        Node *as = new_node(ND_ASSIGN, fty);
                        as->init_assign = true;
                        as->lhs  = mb;
                        as->rhs  = val;
                        Node *ex = new_node(ND_EXPR, NULL);
                        ex->lhs  = as;
                        sblk->list = push(sblk->list, ex);
                        if (!accept(",")) break;
                    }
                    expect("}");
                    return sblk;
                }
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
                    as->init_assign = true;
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
            n->rhs  = coerce_to_iface(ty, n->rhs, n->line);
            n->rhs  = coerce_to_any(ty, n->rhs, n->line);
            Type *rt = n->rhs->ty;
            if (ty->kind == TY_ARRAY)
                type_err(n->line, "array initialiser must use { ... }");
            bool init_ok = type_eq(ty, rt) || (is_int(ty) && is_int(rt));
            if (ty->kind == TY_PTR && (rt->kind == TY_PTR || rt->kind == TY_ARRAY))
                init_ok = ptr_implicit_ok(ty, rt);
            if (!init_ok && ty->kind != TY_ARRAY)
                type_err(n->line, "cannot initialise %s with %s", type_name(ty), type_name(rt));
        }
        return n;
    }
    die("expected  name: type  in declaration");
    return NULL;
}

/* ================================================================== */
/* 顶层解析                                                            */
/* ================================================================== */

/* C-style parameter declarators that end in arrays decay like C:
 *   int a[]        -> ref int
 *   int a[][30]    -> ref int[30]
 *   int a[4][30]   -> ref int[30]   (the outer 4 is irrelevant in a parameter)
 * The first dimension may be empty; later dimensions must be sized. */
static Type *param_type(void)
{
    Type *ty = declspec();
    long long dims[16];
    int nd = 0;
    while (accept("[")) {
        if (accept("]")) {
            if (nd != 0)
                die("only the outermost array parameter dimension may be empty");
            dims[nd++] = -1;
            continue;
        }
        Node *len = expr();
        long long lv = 0;
        if (!eval_const(len, &lv))
            die("array length must be a compile-time constant");
        if (lv <= 0)
            die("array length must be positive, got %lld", lv);
        expect("]");
        if (nd >= 16) die("too many array dimensions");
        dims[nd++] = lv;
    }
    if (nd > 0) {
        for (int i = nd - 1; i >= 1; --i) {
            if (dims[i] < 0)
                die("only the outermost array parameter dimension may be empty");
            ty = array_of(ty, (int)dims[i]);
        }
        ty = ptr_to(ty);
    } else if (ty->kind == TY_ARRAY) {
        /* An array typedef used as a parameter type decays by one dimension. */
        ty = ptr_to(ty->base);
    }
    return ty;
}

static void parse_params(Func *f, Type *this_ty)
{
    Type *ps[64];
    char *pn[64];
    int   n = 0;
    f->file = (tok_i < ntok && tok_files[tok_i]) ? tok_files[tok_i] : g_file;
    f->line = peek()->line;
    expect("(");
    if (accept(")")) {
        if (this_ty)
            die("a method must name its receiver: write  const this: ref %s  (or var this: ref %s)",
                type_name(this_ty), type_name(this_ty));
        f->nparams = 0;
        return;
    }
    for (;;) {
        if (is_punct(peek(), ".")) {
            expect(".");
            expect(".");
            expect(".");
            f->variadic = true;
            break;
        }
        bool cst = false;
        if (accept("const")) cst = true;
        else if (accept("var")) cst = false;
        else die("function parameters must start with const or var: write  const name: type  or  var name: type");
        if (peek()->kind != TK_IDENT) die("expected a parameter name after const/var");
        char *m2 = expect_ident();
        Type *t2;
        if (accept(":")) {
            t2 = param_type();
        } else if (this_ty && strcmp(m2, "this") == 0) {
            t2 = ptr_to(this_ty);
        } else {
            die("parameter '%s' needs ':' and a type", m2);
        }
        if (cst) t2 = const_type(t2);
        if (n < 64) { ps[n] = t2; pn[n] = m2; n++; }
        if (!accept(",")) break;
    }
    expect(")");
    f->nparams = n;
    f->params  = xmalloc((size_t)n * sizeof(Type *));
    f->param_names = xmalloc((size_t)n * sizeof(char *));
    memcpy(f->params, ps, (size_t)n * sizeof(Type *));
    memcpy(f->param_names, pn, (size_t)n * sizeof(char *));
    /* 参数进作用域,函数体里能直接引用 */
    for (int i = 0; i < n; i++)
        if (pn[i]) {
            (void)add_local(pn[i], ps[i]);
        }
}

/* 入口必须写在 main.clsp —— 机械规则,编译器不用去猜谁带 main */
static bool is_main_file(const char *p)
{
    if (!p) return false;
    const char *b = p;
    for (const char *q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    /* 预处理后会经手临时文件(main.clsp.imp / .i),按前缀判断 */
    return strncmp(b, "main.clsp", 9) == 0;
}
/* 跳过从当前 '{' 到匹配 '}' 的整段 —— 用于推迟类内方法的函数体 */
static void skip_braces(void)
{
    int depth = 0;
    while (tok_i < ntok) {
        if (is_punct(peek(), "{")) depth++;
        else if (is_punct(peek(), "}")) {
            depth--;
            if (depth == 0) { next(); return; }
        }
        next();
    }
}

/* 类内方法的函数体:等整个类解析完再回来解析(g++ 也是这么做的) */
struct DeferredBody {
    Func *f;
    int   tok;          /* 函数体 '{' 的位置 */
    Local *locals;      /* 参数所在的局部作用域 */
    int   sdepth;
    Type *cur_class;
};

/* struct 字段只能是 C 可见的值类型:内建、struct、数组(元素也合法)、指针/函数指针。
 * class/interface 按值不能塞进 C struct;指针作为不透明句柄可以。 */
static bool c_struct_field_ok(Type *t)
{
    if (!t) return false;
    switch (t->kind) {
    case TY_ARRAY: return c_struct_field_ok(t->base);
    case TY_PTR:
    case TY_FUNC: return true;
    case TY_STRUCT: return is_c_struct(t);
    case TY_RUNE: return false;
    case TY_VOID: return false;
    default: return true;
    }
}

/* 解析类体:调用时 tok_i 指向第一个成员 token('{' 已经吃掉)。
 * 类里的方法体先记下位置,整个类闭合后才回来解析,于是方法之间可以任意互相调用。 */
struct DeclAttrs {
    bool any;
    int  vis;
    bool pure;
    bool readonly;
    bool inline_;
    int  pack;   /* -1 unset; 1 = packed; power of two = pack(N) */
    int  align;  /* -1 unset; power of two = align(N) */
};

/* @[public], @[readonly, inline], or several @[...] groups in sequence.
 * '@' is not a C preprocessor directive, so this survives clang -E. */
static DeclAttrs parse_decl_attrs(void)
{
    if (is_ident(peek(), "pure") || is_ident(peek(), "readonly") || is_ident(peek(), "inline"))
        die("'%s' is no longer a prefix modifier; write @[%s] before the declaration",
            peek()->text, peek()->text);
    DeclAttrs a;
    a.any = false;
    a.vis = -1;
    a.pure = false;
    a.readonly = false;
    a.inline_ = false;
    a.pack = -1;
    a.align = -1;
    while (is_punct(peek(), "@")) {
        next();
        expect("[");
        for (;;) {
            if (peek()->kind != TK_IDENT)
                die("expected an attribute name inside @[...]");
            char *name = next()->text;
            bool has_arg = false;
            long long arg = 0;
            if (accept("(")) {
                if (peek()->kind != TK_NUM || next()->is_rune)
                    die("attribute '%s' expects an integer argument", name);
                arg = toks[tok_i - 1].ival;
                has_arg = true;
                expect(")");
            }
            if (strcmp(name, "public") == 0) {
                if (has_arg) die("@[public] takes no argument");
                a.vis = 1;
            } else if (strcmp(name, "private") == 0) {
                if (has_arg) die("@[private] takes no argument");
                a.vis = 0;
            } else if (strcmp(name, "pure") == 0) {
                if (has_arg) die("@[pure] takes no argument");
                a.pure = true;
            } else if (strcmp(name, "readonly") == 0) {
                if (has_arg) die("@[readonly] takes no argument");
                a.readonly = true;
            } else if (strcmp(name, "inline") == 0 ||
                       strcmp(name, "always_inline") == 0) {
                if (has_arg) die("@[inline] takes no argument");
                a.inline_ = true;
            } else if (strcmp(name, "packed") == 0) {
                if (has_arg) die("@[packed] takes no argument; use @[pack(N)]");
                a.pack = 1;
            } else if (strcmp(name, "pack") == 0) {
                if (!has_arg || arg <= 0 || (arg & (arg - 1)) != 0)
                    die("@[pack(N)] needs a positive power-of-two argument");
                a.pack = (int)arg;
            } else if (strcmp(name, "align") == 0) {
                if (!has_arg || arg <= 0 || (arg & (arg - 1)) != 0 || arg > 16)
                    die("@[align(N)] needs a power-of-two argument in 1..16");
                a.align = (int)arg;
            } else die("unknown attribute '%s' (expected public, private, pure, readonly, inline, always_inline, packed, pack(N), align(N))", name);
            if (accept(",")) continue;
            break;
        }
        expect("]");
        a.any = true;
    }
    return a;
}

static void parse_class_body(Type *st, char *nm, bool is_class, int vis)
{
    std::vector<DeferredBody> pending;
    while (!accept("}")) {
        if (is_class && is_punct(peek(), "~"))
            die("clasp has no destructors: '~Name();' is not supported; "
                "release resources explicitly, like C");
        DeclAttrs ma = parse_decl_attrs();
        if (ma.pack >= 0 || ma.align >= 0)
            die("@[pack]/@[align] can only be applied to top-level struct or union types");
        if (ma.vis != -1)
            die("@[public]/@[private] can only be used on top-level declarations, not class members");
        bool mpure = ma.pure;
        bool mreadonly = ma.readonly;
        bool minline = ma.inline_;
        if (mpure && mreadonly)
            die("'pure' and 'readonly' are mutually exclusive");
        if ((mpure || mreadonly || minline) && !(is_ident(peek(), "func") || is_ident(peek(), "fn")))
            die("@[pure], @[readonly] and @[inline] can only be applied to methods "
                "(use  @[readonly] func name(...) -> ...)");
        char *mn;
        Type *fty;
        bool  math_method = false;
        if ((is_ident(peek(), "func") || is_ident(peek(), "fn")) &&
            toks[tok_i + 1].kind == TK_IDENT && is_punct(&toks[tok_i + 2], "("))
        {
            next();   /* 方法定义可以写 func / fn 开头 */
            math_method = true;
        }
        if ((is_ident(peek(), "func") || is_ident(peek(), "fn")))
            die("class methods must be written  func name(...) -> ret;");
        if (math_method) {
            mn          = expect_ident(); /* name(...) -> ret */
            fty         = NULL;
        } else if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
            mn = expect_ident();
            next(); /* ':' */
            fty = parse_array_suffix(declspec());
        } else {
            die("class fields must be written  name: type;  methods  func name(...) -> ret;");
        }
        if (is_punct(peek(), "(")) {
            /* 方法:声明或内联定义 */
            if (!is_class)
                die(st->is_union ? "a union cannot have methods" : "a struct cannot have methods");
            if (!math_method)
                die("class methods must be written  func name(...) -> ret;");
            Func *f      = add_func(method_sym(st, mn));
            f->is_method = true;
            f->cls       = nm;
            if (mpure) f->is_pure = true;
            if (mreadonly) f->is_readonly = true;
            if (minline) f->is_inline = true;
            f->ret       = fty;
            g_locals    = NULL;
            g_sdepth    = 0;
            g_cur_class = st;
            parse_params(f, st);
            expect("->");
            f->ret = declspec();
            check_pure_signature(f);
            if (accept(";")) {
                g_cur_class = NULL;
                continue;
            }
            g_pfn = f;
            if (f->defined) die("redefinition of '%s'", func_label(f->name));
            f->defined = true;
            f->is_extern = false; /* 有函数体就是定义 */
            if (vis >= 0) f->is_public = (vis == 1);
            pending.push_back(DeferredBody{f, tok_i, g_locals, g_sdepth, st});
            skip_braces();          /* 只跳过,等类闭合后再解析 */
            g_cur_class = NULL;
            continue;
        }
        /* 字段,可能一次声明多个:int a, b; */
        if (!is_class && !c_struct_field_ok(fty))
            die("struct field '%s' has type %s: a C struct field must be a C-visible value type "
                "(class/interface by value are not allowed; use a pointer)", mn, type_name(fty));
        for (;;) {
            st->fields.push_back(Field{mn, fty, 0});
            if (!accept(",")) break;
            mn = expect_ident();
        }
        expect(";");
    }
    accept(";");
    int after_class = tok_i;   /* 重放会移动 tok_i,先存好 */
    for (size_t k = 0; k < pending.size(); k++) {
        tok_i       = pending[k].tok;
        g_locals    = pending[k].locals;
        g_sdepth    = pending[k].sdepth;
        g_cur_class = pending[k].cur_class;
        g_pfn       = pending[k].f;
        pending[k].f->body   = stmt();
        pending[k].f->locals = g_locals;
        check_body(pending[k].f);
    }
    tok_i = after_class;
    g_cur_class = NULL;
    g_pfn       = NULL;
    int off = 0, align = 1;
    for (int i = 0; i < (int)st->fields.size(); i++) {
        int a = st->fields[i].ty->align;
        if (st->pack > 0 && a > st->pack) a = st->pack;
        if (a < 1) a = 1;
        if (a > align) align = a;
        if (st->is_union) {
            st->fields[i].offset = 0;
            if (st->fields[i].ty->size > off) off = st->fields[i].ty->size;
        } else {
            off = (off + a - 1) / a * a;
            st->fields[i].offset = off;
            off += st->fields[i].ty->size;
        }
    }
    if (st->align_override > align) align = st->align_override;
    if (align < 1) align = 1;
    off = (off + align - 1) / align * align;
    st->size  = off;
    st->align = align;
}

static Type *instantiate_generic(GenericDef *g, std::vector<Type *> &args, int line)
{
    if (!g) die("internal error: unknown generic");
    std::vector<std::string> sv_ns = g_ns_stack;
    g_ns_stack = g->nss;
    if (args.size() != g->params.size())
        die("'%s' takes %d type argument%s, got %d", g->name, (int)g->params.size(),
            g->params.size() == 1 ? "" : "s", (int)args.size());
    bool symbolic = false;
    for (size_t i = 0; i < args.size(); i++)
        if (args[i] && args[i]->is_tparam) symbolic = true;
    for (size_t i = 0; i < args.size(); i++)
        if (args[i] && args[i]->is_tparam && !g_generic_precheck)
            die("%s<%s>: a generic function signature cannot instantiate a generic class "
                "with an unresolved type parameter yet", g->name, args[i]->name);
    if (!symbolic) check_type_constraints(g, args);
    std::string disp = g->name;
    std::string nm   = g->name;   /* 符号名:sym */
    for (size_t i = 0; i < args.size(); i++) {
        disp += "$";
        disp += gen_arg_name(args[i]);
        nm += type_seg(args[i]);
    }
    for (size_t i = 0; i < g_generic_insts.size(); i++)
        if (strcmp(g_generic_insts[i].name, nm.c_str()) == 0) {
            Type *hit = g_generic_insts[i].ty;
            g_ns_stack = sv_ns;
            return hit;
        }
    if (g_generic_depth > 32)
        die("type %s instantiates itself too deeply", disp.c_str());
    const char *uf = (tok_i < ntok && tok_files[tok_i]) ? tok_files[tok_i] : g_file;
    int         ul = (tok_i < ntok) ? toks[tok_i].line : g_cur_line;

    Type *st = new_class(fmt("%s", disp.c_str()));
    st->pkg = g->pkg;
    st->is_public = (g->vis == 1);
    st->gbase    = g->name;
    st->gargs    = args;
    st->is_class = g->is_class;
    {
        std::string sym = fmt("$%s", g->name);
        for (size_t i = 0; i < args.size(); i++) sym += type_seg(args[i]);
        st->sym = fmt("%s", sym.c_str());
    }
    g_generic_insts.push_back(GenericInst{fmt("%s", nm.c_str()), st});

    TypeBind tb;
    tb.names = g->params;
    tb.tys   = args;
    tb.cons  = g->cons;
    g_tbinds.push_back(tb);

    int     sv_tok    = tok_i;
    Local  *sv_locals = g_locals;
    int     sv_sdepth = g_sdepth;
    Type   *sv_class  = g_cur_class;
    Func   *sv_pfn    = g_pfn;
    g_generic_depth++;
    diag_ctx_push(generic_what(g->name, args), uf, ul);
    tok_i = g->body_start;
    parse_class_body(st, st->name, g->is_class, g->vis);
    g_generic_depth--;
    tok_i       = sv_tok;
    g_locals    = sv_locals;
    g_sdepth    = sv_sdepth;
    g_cur_class = sv_class;
    g_pfn       = sv_pfn;
    g_tbinds.pop_back();
    diag_ctx_pop();
    g_ns_stack = sv_ns;
    (void)line;
    return st;
}

static Func *instantiate_gfunc(GenericDef *g, std::vector<Type *> &args)
{
    std::vector<std::string> sv_ns = g_ns_stack;
    g_ns_stack = g->nss;
    std::string nm = fmt("$%s", g->name);
    for (size_t i = 0; i < args.size(); i++) {
        nm += type_seg(args[i]);
    }
    for (size_t i = 0; i < g_generic_finsts.size(); i++)
        if (strcmp(g_generic_finsts[i].name, nm.c_str()) == 0) {
            Func *hit = g_generic_finsts[i].fn;
            g_ns_stack = sv_ns;
            return hit;
    }
    if (g_generic_depth > 32) die("%s instantiates itself too deeply", nm.c_str());
    bool symbolic = false;
    for (size_t i = 0; i < args.size(); i++)
        if (args[i] && args[i]->is_tparam) symbolic = true;
    if (!symbolic) check_type_constraints(g, args);
    const char *uf = (tok_i < ntok && tok_files[tok_i]) ? tok_files[tok_i] : g_file;
    int         ul = (tok_i < ntok) ? toks[tok_i].line : g_cur_line;

    Func *f = add_func(fmt("%s", nm.c_str()));
    f->pkg = g->pkg;
    if (g->vis >= 0) f->is_public = (g->vis == 1);
    f->is_pure   = g->is_pure;
    f->is_readonly = g->is_readonly;
    f->is_inline = g->is_inline;
    g_generic_finsts.push_back(GenericFInst{f->name, f});

    TypeBind tb;
    tb.names = g->params;
    tb.tys   = args;
    tb.cons  = g->cons;
    g_tbinds.push_back(tb);

    int     sv_tok    = tok_i;
    Local  *sv_locals = g_locals;
    int     sv_sdepth = g_sdepth;
    Type   *sv_class  = g_cur_class;
    Func   *sv_pfn    = g_pfn;
    g_generic_depth++;
    diag_ctx_push(generic_what(g->name, args), uf, ul);
    tok_i = g->body_start;
    g_locals = NULL;
    g_sdepth = 0;
    g_cur_class = NULL;
    parse_params(f, NULL);
    expect("->");
    f->ret = declspec();
    if (is_ident(peek(), "where")) {
        /* 实例化时约束已经查过,这里只是跳过并重新校验一遍语法 */
        GenericDef tmp;
        tmp.name   = g->name;
        tmp.params = g->params;
        tmp.cons.assign(g->params.size(), std::vector<char *>());
        parse_where_clause(tmp);
    }
    check_pure_signature(f);
    g_pfn = f;
    f->defined = true;
    f->is_extern = false;
    f->body = stmt();
    f->locals = g_locals;
    check_body(f);
    g_generic_depth--;
    tok_i       = sv_tok;
    g_locals    = sv_locals;
    g_sdepth    = sv_sdepth;
    g_cur_class = sv_class;
    g_pfn       = sv_pfn;
    g_tbinds.pop_back();
    diag_ctx_pop();
    g_ns_stack = sv_ns;
    return f;
}

/* 顶层 pure/inline 后面只允许跟函数定义/声明形式;不允许修饰类、变量或外部 C 声明。 */
static bool starts_function_after_quals(void)
{
    if (is_ident(peek(), "func") || is_ident(peek(), "fn")) return true;
    if (is_ident(peek(), "declare") && toks[tok_i + 1].kind == TK_IDENT &&
        is_punct(&toks[tok_i + 2], "("))
        return true;
    if (is_ident(peek(), "extern") && toks[tok_i + 1].kind == TK_STR &&
        toks[tok_i + 2].kind == TK_IDENT && is_punct(&toks[tok_i + 3], "("))
        return true;
    if (peek()->kind == TK_IDENT &&
        (is_punct(&toks[tok_i + 1], "(") || is_punct(&toks[tok_i + 1], "::")))
        return true;
    return false;
}

static void parse_top(void)
{
    bool is_extern_prefix = false;
    goto _start;
math_form:
    is_extern_prefix = true;
_start:
    while (peek()->kind != TK_EOF) {
        /* extern "C" { ... } 的右括号 */
        if (is_punct(peek(), "}") && g_extern_c_block > 0) {
            next();
            g_extern_c_block--;
            continue;
        }
        if (is_punct(peek(), "}") && !g_ns_stack.empty()) {
            next();
            g_ns_stack.pop_back();
            if (!g_ns_import.empty()) g_ns_import.pop_back();
            continue;
        }
        if (is_ident(peek(), "namespace") ||
            (is_ident(peek(), "import_ns") && toks[tok_i + 1].kind == TK_IDENT)) {
            bool imported = is_ident(peek(), "import_ns");
            next();
            char *ns = expect_ident();
            expect("{");
            g_ns_names.push_back(qualified(ns));   /* 完整名:math$bits */
            g_ns_stack.push_back(ns);
            g_ns_import.push_back(imported);
            continue;
        }
        if (is_ident(peek(), "extern") &&
            (is_ident(&toks[tok_i + 1], "func") || is_ident(&toks[tok_i + 1], "fn")))
            die("'extern' already means 'declared elsewhere, no body', so drop 'func': "
                "write  extern \"C\" name(params) -> ret;  or  func name(params) -> ret { ... }");
        DeclAttrs qa = parse_decl_attrs();
        int vis = qa.vis; /* -1 未声明(沿用原值),1 public,0 private */
        bool qual_pure = qa.pure;
        bool qual_readonly = qa.readonly;
        bool qual_inline = qa.inline_;
        if (qual_pure && qual_readonly)
            die("'pure' and 'readonly' are mutually exclusive");
        if ((qual_pure || qual_readonly || qual_inline) && !starts_function_after_quals())
            die("@[pure], @[readonly] and @[inline] can only be applied to functions "
                "(use  @[readonly] func f(...) -> ...)");
        if (qual_pure) g_pending_pure = true;
        if (qual_readonly) g_pending_readonly = true;
        if (qual_inline) g_pending_inline = true;
        bool record_decl = is_ident(peek(), "class") || is_ident(peek(), "struct") ||
                           is_ident(peek(), "union");
        if ((qa.pack >= 0 || qa.align >= 0) && !record_decl)
            die("@[pack]/@[align] can only be applied to top-level struct or union types");
        if ((qa.pack >= 0 || qa.align >= 0) && is_ident(peek(), "class"))
            die("@[pack]/@[align] can only be applied to struct or union types, not class");
        /* 顶层 constexpr:编译期常量,同时有一个只读的全局存储 */
        if (is_ident(peek(), "constexpr")) {
            next();
            char *cn = expect_ident();
            Type *declared = &ty_i32;
            if (accept(":")) {
                declared = declspec();
                if (!is_int(declared))
                    die("constexpr '%s' must have an integer type", cn);
            }
            long long cv = 0;
            if (accept("=")) {
                Node *rhs = assign();
                if (!eval_const(rhs, &cv))
                    die("constexpr '%s' must be a compile-time constant", cn);
            } else die("constexpr needs a value");
            expect(";");
            Type *ct = const_type(declared);
            char *qcn = qualified(cn);
            Local *cl = add_local(qcn, ct);
            cl->is_static    = true;
            cl->is_constexpr = true;
            cl->cval         = cv;
            cl->ir           = fmt("@$%s", qcn);
            cl->pkg          = current_package_name();
            cl->is_public    = (vis == 1);
            g_globals.push_back(cl);
            g_global_defs.push_back(GlobalVar{fmt("$%s", qcn), ct, cv, vis == 1});
            g_locals = cl->next;
            continue;
        }
        bool gconst = false;
        bool gprefixed = false;
        if ((is_ident(peek(), "var") || is_ident(peek(), "const")) &&
            toks[tok_i + 1].kind == TK_IDENT && is_punct(&toks[tok_i + 2], ":")) {
            gconst = is_ident(peek(), "const");
            next();
            gprefixed = true;
        } else if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
            die("global variable declarations need 'var' or 'const': write  var %s: ...",
                peek()->text);
        }
        if (gprefixed) {
            char *gn = expect_ident();
            expect(":");
            Type *gt = declspec();
            /* 数组后缀:dx: int[4] —— 顶层数组要先知道长度才能分配存储 */
            gt = parse_array_suffix(gt);
            if (gconst) {
                gt = const_type(gt);
            }
            long long gv = 0;
            std::vector<long long> ginit;
            reject_arrow();
            if (accept("=")) {
                if (gt->kind == TY_ARRAY && accept("{")) {
                    while (!accept("}")) {
                        Node *e = assign();
                        long long ev = 0;
                        if (!eval_const(e, &ev)) die("array initialiser must be constant");
                        ginit.push_back(ev);
                        if (!accept(",")) { expect("}"); break; }
                    }
                } else {
                    Node *rhs = assign();
                    if (!eval_const(rhs, &gv))
                        die("global must be initialised with a constant expression");
                }
            }
            expect(";");
            char *qgn = qualified(gn);
            Local *gl = add_local(qgn, gt);
            gl->is_static = true;
            gl->ir = fmt("@$%s", qgn);
            gl->pkg = current_package_name();
            gl->is_public = (vis == 1);
            g_globals.push_back(gl);
            g_global_defs.push_back(GlobalVar{fmt("$%s", qgn), gt, gv, vis == 1, ginit});
            g_locals = gl->next;   /* 别让它留在函数作用域里 */
            continue;
        }
        if (is_ident(peek(), "package")) {
            next();
            char *pn = expect_ident();
            expect(";");
            if (!g_pkg_name) g_pkg_name = pn;
            else if (strcmp(g_pkg_name, pn) != 0)
                die("file declares 'package %s;' but this package is '%s' (that name comes from another file in this package)", pn, g_pkg_name);
            continue;
        }
        if (is_ident(peek(), "enum")) {
            next();
            char *en = expect_ident();
            if (is_c_abi_type_name(en))
                die("'%s' is a built-in type name and cannot be redefined", en);
            char *qen = qualified(en);
            Type *under = &ty_i32;
            if (accept(":")) under = declspec();
            expect("{");
            long long ev = 0;
            while (!accept("}")) {
                char *cn = expect_ident();
                if (accept("=")) {
                    Node *e = assign();
                    if (!eval_const(e, &ev)) die("enum value must be a constant expression");
                }
                g_enums.push_back(EnumConst{cn, ev, under, qen});
                ev += 1;
                if (!accept(",")) { expect("}"); break; }
            }
            expect(";");
            add_alias_owned(qen, under, current_package_name(), vis == 1);
            continue;
        }
        if (is_ident(peek(), "alias")) {
            next();
            char *alias = expect_ident();
            if (is_c_abi_type_name(alias))
                die("'%s' is a built-in type name and cannot be redefined", alias);
            char *qalias = qualified(alias);
            expect("=");
            Type *ty = parse_array_suffix(declspec());
            expect(";");
            add_alias_owned(qalias, ty, current_package_name(), vis == 1);
            continue;
        }
        /* extern 允许新形状:extern name(params) -> ret;  —— 走数学形式 */
        /* extern "C" name(...) -> ret;  —— 唯一的外部声明形式,只有它走 C ABI */
        if (is_ident(peek(), "extern") && toks[tok_i + 1].kind == TK_STR &&
            toks[tok_i + 2].kind == TK_IDENT && is_punct(&toks[tok_i + 3], "(")) {
            next();          /* extern */
            if (strcmp(toks[tok_i].str, "C") != 0)
                die("only extern \"C\" is supported");
            next();          /* "C" */
            is_extern_prefix = true;
            g_pending_c_abi  = true;
            goto math_form;
        }
        /* extern "C" { ... } —— 块里的每个函数都按 C ABI 处理(块形式只是省得重复写) */
        if (is_ident(peek(), "extern") && toks[tok_i + 1].kind == TK_STR &&
            is_punct(&toks[tok_i + 2], "{")) {
            next();          /* extern */
            if (strcmp(toks[tok_i].str, "C") != 0)
                die("only extern \"C\" is supported");
            next();          /* "C" */
            next();          /* { */
            g_extern_c_block++;
            continue;
        }
        /* extern "C" var NAME: TYPE; —— 外部 C 数据符号（例如 POSIX 的 stdin）。
         * 只有声明，不分配/初始化存储；符号名保持裸 C 名。 */
        if (is_ident(peek(), "extern") && toks[tok_i + 1].kind == TK_STR &&
            strcmp(toks[tok_i + 1].str, "C") == 0 &&
            is_ident(&toks[tok_i + 2], "var")) {
            next();          /* extern */
            next();          /* "C" */
            next();          /* var */
            char *gn = expect_ident();
            expect(":");
            Type *gt = declspec();
            gt = parse_array_suffix(gt);
            if (is_punct(peek(), "="))
                die("extern \"C\" var %s must not have an initializer", gn);
            expect(";");
            Local *gl = add_local(gn, gt);
            gl->is_static = true;
            gl->ir = fmt("@%s", gn);
            gl->pkg = current_package_name();
            gl->is_public = true;
            g_globals.push_back(gl);
            g_global_defs.push_back(GlobalVar{gn, gt, 0, true, {}, true});
            g_locals = gl->next;
            continue;
        }
        /* 裸 extern 不再接受:ABI 必须写清楚 */
        if (is_ident(peek(), "extern") && toks[tok_i + 1].kind == TK_IDENT &&
            is_punct(&toks[tok_i + 2], "("))
            die("write  extern \"C\" %s(...) -> ret;  -- the ABI must be spelled out",
                toks[tok_i + 1].text);
        /* declare name(...) -> ret;  —— 定义在本包后面,不需要 ABI 标记 */
        if (is_ident(peek(), "declare") && toks[tok_i + 1].kind == TK_IDENT &&
            is_punct(&toks[tok_i + 2], "(")) {
            next();
            is_extern_prefix = true;
            goto math_form;
        }
        if (is_ident(peek(), "extern")) {
            die("external C functions must be declared with extern \"C\": "
                "extern \"C\" name(params) -> ret;   or   extern \"C\" { ... }");
        }
        if (accept("interface")) {
            char *nm = expect_ident();
            char *qnm = qualified(nm);
            check_type_redef(nm, qnm);
            Type *st = new_class(qnm);
            st->sym = clasp_sym(qnm);
            st->pkg = current_package_name();
            st->is_public = (vis == 1);
            g_ns_names.push_back(nm);   /* class 也能当 namespace */
            st->is_iface = true;
            st->size     = 16;
            st->align    = 8;
            Type *saved_self = g_self_type;
            g_self_type      = &ty_self;   /* 接口签名里的 Self 是占位类型 */
            expect("{");
            while (!accept("}")) {
                DeclAttrs ia = parse_decl_attrs();
                bool mpure = ia.pure;
                bool mreadonly = ia.readonly;
                if (ia.vis != -1 || ia.inline_)
                    die("@[public]/@[private]/@[inline] are not allowed on interface methods");
                if (mpure && mreadonly)
                    die("'pure' and 'readonly' are mutually exclusive");
                if (mpure)
                    die("pure (B) interface methods are impossible: 'this' is a pointer; "
                        "mark the method readonly or leave it unmarked");
                if (!(is_ident(peek(), "func") || is_ident(peek(), "fn")))
                    die("interface methods must be written  func name(...) -> ret;"
                        " (mark it @[readonly])");
                next();
                char *mn = expect_ident();
                expect("(");
                bool this_const = false;
                if (accept("const")) this_const = true;
                else if (accept("var")) this_const = false;
                else die("interface parameter must start with const or var; write  const this, ...");
                if (!is_ident(peek(), "this"))
                    die("first parameter of an interface method must be this");
                next();
                Type *this_ty = NULL;
                if (accept(":")) this_ty = declspec();   /* this: ref T —— 类型只是占位 */
                if (mreadonly) {
                    if (!this_const)
                        die("readonly interface method '%s': the receiver must be const", mn);
                    if (this_ty && !type_deep_const_ok(this_ty))
                        die("readonly interface method '%s': the receiver type must be "
                            "recursively const", mn);
                }
                Type *ps[16];
                int   np = 0;
                if (accept(",")) {
                    for (;;) {
                        bool cst = false;
                        if (accept("const")) cst = true;
                        else if (accept("var")) cst = false;
                        else die("interface method parameters must start with const or var");
                        char *aname = expect_ident();
                        expect(":");
                        Type *pt = declspec();
                        if (cst) pt = const_type(pt);
                        if (mreadonly) {
                            if (!cst)
                                die("readonly interface method '%s': parameter '%s' must be const",
                                    mn, aname);
                            if (!type_deep_const_ok(pt))
                                die("readonly interface method '%s': parameter '%s' must be "
                                    "recursively const", mn, aname);
                        }
                        if (np < 16) ps[np++] = pt;
                        if (!accept(",")) break;
                    }
                }
                expect(")");
                expect("->");
                Type *ty = declspec();
                if (mreadonly && !type_deep_const_ok(ty))
                    die("readonly interface method '%s': return type must be recursively const", mn);
                expect(";");
                IfaceMethod m = {0};
                m.name    = mn;
                m.ret     = ty;
                m.nparams = np;
                m.params  = xmalloc((size_t)np * sizeof(Type *));
                memcpy(m.params, ps, (size_t)np * sizeof(Type *));
                m.is_pure = mpure;
                m.is_readonly = mreadonly;

                st->imeths.push_back(m);
            }
            g_self_type = saved_self;
            expect(";");
            /* 布局就是 { void *self; const Vtbl *vt; } */
            st->fields.clear();

            st->fields.push_back(Field{(char *)"self", ptr_to(&ty_void), 0});
            st->fields.push_back(Field{(char *)"vt", ptr_to(&ty_void), 8});
            continue;
        }
        /* func name<T, U>(...) -> ret where [T: I] { ... } —— 泛型函数定义。
         * 定义时把签名按占位类型(is_tparam)解析一遍得到模式,记下 token 范围;
         * 调用时从实参推 T,再把这段 token 按绑定重解析出真正的函数。 */
        {
            int save = tok_i;
            int save_pending = g_gt_pending;
            if (is_ident(peek(), "func") || is_ident(peek(), "fn")) next();
            if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], "<")) {
                char *gnm = next()->text;
                next(); /* < */
                std::vector<char *> ps;
                bool ok = true;
                for (;;) {
                    if (peek()->kind != TK_IDENT) { ok = false; break; }
                    ps.push_back(next()->text);
                    if (is_punct(peek(), ":"))
                        die("constraints go in a 'where [T: I]' clause after the header");
                    if (!accept(",")) break;
                }
                if (ok && !ps.empty() && accept_gt() && is_punct(peek(), "(")) {
                    char *nm = (g_pending_c_abi || g_extern_c_block > 0) ? gnm : qualified(gnm);
                    GenericDef gd;
                    gd.name        = nm;
                    gd.params      = ps;
                    gd.cons.assign(ps.size(), std::vector<char *>());
                    gd.is_func     = true;
                    gd.is_class    = false;
                    gd.is_pure     = qual_pure || g_pending_pure;
                    gd.is_readonly = qual_readonly || g_pending_readonly;
                    gd.is_inline   = qual_inline || g_pending_inline;
                    g_pending_pure = false;
                    g_pending_readonly = false;
                    g_pending_inline = false;
                    gd.vis         = vis;
                    gd.pkg         = current_package_name();
                    gd.nss         = g_ns_stack;
                    gd.body_start  = tok_i;   /* '(' */
                    gd.body_end    = 0;
                    gd.pat_ret     = NULL;
                    TypeBind tb;
                    tb.names = ps;
                    tb.cons  = gd.cons;
                    for (size_t i = 0; i < ps.size(); i++) {
                        Type *tp = xmalloc(sizeof(Type));
                        tp->kind      = TY_STRUCT;
                        tp->name      = ps[i];
                        tp->is_tparam = true;
                        tb.tys.push_back(tp);
                    }
                    g_tbinds.push_back(tb);
                    Local  *sv_locals = g_locals;
                    int     sv_sdepth = g_sdepth;
                    Type   *sv_class  = g_cur_class;
                    Func   *sv_pfn    = g_pfn;
                    Func   *pat = xmalloc(sizeof(Func));
                    g_locals = NULL; g_sdepth = 0; g_cur_class = NULL; g_pfn = pat;
                    parse_params(pat, NULL);
                    expect("->");
                    pat->ret = declspec();
                    gd.pat_params  = pat->params;
                    gd.pat_nparams = pat->nparams;
                    gd.pat_ret     = pat->ret;
                    g_locals    = sv_locals;
                    g_sdepth    = sv_sdepth;
                    g_cur_class = sv_class;
                    g_pfn       = sv_pfn;
                    g_tbinds.pop_back();
                    parse_where_clause(gd);
                    if (!is_punct(peek(), "{"))
                        die("generic function %s needs a body: func %s<...>(...) -> ret { ... }",
                            nm, gnm);
                    skip_braces();
                    g_generics.push_back(gd);
                    continue;
                }
            }
            tok_i = save;
            g_gt_pending = save_pending;
        }
        /* func name(...) -> ret  /  fn name(...) -> ret —— 函数定义的关键字形式 */
        if ((is_ident(peek(), "func") || is_ident(peek(), "fn")) &&
            toks[tok_i + 1].kind == TK_IDENT &&
            (is_punct(&toks[tok_i + 2], "(") || is_punct(&toks[tok_i + 2], "::"))) {
            next();
        }
        if (is_ident(peek(), "extern") &&
            (is_ident(&toks[tok_i + 1], "func") || is_ident(&toks[tok_i + 1], "fn")))
            die("'extern' already means 'declared elsewhere, no body', so drop 'func': "
                "write  extern \"C\" name(params) -> ret;  or  func name(params) -> ret { ... }");
        bool ext_prefix = is_ident(peek(), "extern") && toks[tok_i + 1].kind == TK_IDENT &&
                          is_punct(&toks[tok_i + 2], "(");
        if (ext_prefix) next();
        if (peek()->kind == TK_IDENT &&
            (is_punct(&toks[tok_i + 1], "(") || is_punct(&toks[tok_i + 1], "::")) &&
            strcmp(peek()->text, "class") != 0) {
            /* extern "C" 是 C 链接:符号名不参与命名空间改写(不然 import 进来的
             * 包里声明的 printf 会变成 pkg$printf,链接时找不到)。 */
            char *nm0 = expect_ident();
            bool  cabi_here = (g_pending_c_abi || g_extern_c_block > 0);
            char *fn;
            if (cabi_here) fn = nm0;
            else if (strcmp(nm0, "main") == 0 && g_ns_stack.empty()) fn = (char *)"main";
            else fn = clasp_sym(qualified(nm0));
            /* func a::b::f —— 名字本身就是限定路径(和 namespace 块前缀叠加) */
            while (is_punct(peek(), "::") && toks[tok_i + 1].kind == TK_IDENT) {
                Type *dst = find_class(nm0);
                if (dst && dst->kind == TY_STRUCT && !dst->is_iface && !dst->is_class)
                    die("'%s' is a struct, not a class: a struct is a C struct and cannot have methods",
                        nm0);
                next();
                fn = sym2(fn, expect_ident());
            }
            Func *f  = find_func(fn);
            if (!f) f = add_func(fn);
            f->pkg = current_package_name();
            bool use_pure = qual_pure || g_pending_pure;
            bool use_readonly = qual_readonly || g_pending_readonly;
            bool use_inline = qual_inline || g_pending_inline;
            g_pending_pure = false;
            g_pending_readonly = false;
            g_pending_inline = false;
            if (use_pure) f->is_pure = true;
            if (use_readonly) f->is_readonly = true;
            if (use_inline) f->is_inline = true;
            g_locals    = NULL;
            bool in_c_block = (g_extern_c_block > 0);
            if (g_pending_c_abi || in_c_block) {
                f->is_c_abi = true;
                g_pending_c_abi = false;
            }
            g_sdepth    = 0;
            g_cur_class = NULL;
            parse_params(f, NULL);
            expect("->");
            f->ret = declspec();
            if (f->is_c_abi) check_c_abi_sig(f);
            check_pure_signature(f);
            g_pfn = f;
            if (accept(";")) {   /* 只有声明:不产生代码;链接时到 C 库找 */
                bool is_ext = ext_prefix || is_extern_prefix || in_c_block;
                is_extern_prefix = false;
                if (!is_ext)
                    die("'%s' has no body: write  extern \"C\" %s(...) -> ret;  "
                        "or declare %s(...) -> ret;  or give it a body with func %s(...) -> ret { ... }",
                        func_label(f->name), func_label(f->name), func_label(f->name), func_label(f->name));
                f->is_extern = true;
                if (vis >= 0) f->is_public = (vis == 1);
                continue;
            }
            if (f->defined) die("redefinition of '%s'", func_label(f->name));
            f->defined = true;
            f->is_extern = false; /* 有函数体就是定义 */
            if (strcmp(f->name, "main") == 0 && !is_main_file(g_file))
                die("the entry point must live in main.clsp, not in %s", g_file ? g_file : "?");
            if (vis >= 0) f->is_public = (vis == 1); /* 最后写的可见性说了算 */
            f->body   = stmt();
            f->locals = g_locals;
            check_body(f);
            continue;
        }
        if (accept("impl")) {
            char *iface = read_type_path();
            if (!accept("for")) die("impl syntax: impl <Interface> for <Class> { ... }");
            char *tynm = read_type_path();
            Type *it   = find_class(iface);
            Type *st   = find_class(tynm);
            if (!st) st = find_alias(tynm);
            if (!st) st = find_builtin_type(tynm);
            if (!it || !it->is_iface) die("%s is not an interface", iface);
            iface = it->name;   /* 完整内部路径:符号/约束查表都用它 */
            if (!st || st->is_iface)
                die("impl is only allowed on a class or a built-in type, got '%s'", tynm);
            if (st->kind == TY_STRUCT && !st->is_class)
                die("impl %s for struct '%s' is not allowed: a struct is a C struct and has no methods",
                    iface, tynm);
            char *key = type_key(st);
            char *tseg = type_seg(st);
            for (ImplGen *q = g_impls; q; q = q->next)
                if (strcmp(q->iface, iface) == 0 && strcmp(q->type, key) == 0)
                    die("duplicate impl %s for %s", iface, tynm);
            Type *saved_self = g_self_type;
            g_self_type = st;            /* impl 里的 Self 就是实现类型 */
            expect("{");
            ImplGen *ig = xmalloc(sizeof(ImplGen));
            ig->iface   = iface;
            ig->type    = key;
            ig->type_seg = tseg;
            ig->methods = xmalloc(sizeof(char *) * 32);
            ig->vtbl_name = sym3(tseg, iface, "vtbl");
            while (!accept("}")) {
        DeclAttrs ia = parse_decl_attrs();
        if (ia.pack >= 0 || ia.align >= 0)
            die("@[pack]/@[align] can only be applied to top-level struct or union types");
        if (ia.vis != -1)
            die("@[public]/@[private] are not allowed on impl methods");
        bool mpure = ia.pure;
        bool mreadonly = ia.readonly;
        bool minline = ia.inline_;
        if (mpure && mreadonly)
            die("'pure' and 'readonly' are mutually exclusive");
                if (!(is_ident(peek(), "func") || is_ident(peek(), "fn")))
                    die("impl methods must be written  func name(...) -> ret { ... } "
                        "(mark it with @[...] attributes)");
                next();
                char *mn = expect_ident();
                Func *f  = add_func(sym3(tseg, iface, mn));
                f->is_method = true;
                f->cls       = key;
            if (mpure) f->is_pure = true;
            if (mreadonly) f->is_readonly = true;
                if (minline) f->is_inline = true;
                g_locals     = NULL;
                parse_params(f, st);
                expect("->");
                f->ret = declspec();
                check_pure_signature(f);
                g_pfn        = f;
                f->body   = stmt();
                f->locals = g_locals;
                check_body(f);

                /* 签名必须和接口声明完全一致 —— 否则 vtable 调用会按错的 ABI 传参 */
                IfaceMethod *im = NULL;
                for (size_t k = 0; k < it->imeths.size(); k++)
                    if (strcmp(it->imeths[k].name, mn) == 0) im = &it->imeths[k];
                if (!im)
                    type_err(g_cur_line, "impl %s for %s: '%s' is not a method of %s",
                             iface, tynm, mn, iface);
                {
                    int imt = im->is_pure ? 2 : (im->is_readonly ? 1 : 0);
                    int ft  = f->is_pure ? 2 : (f->is_readonly ? 1 : 0);
                    if (imt && ft < imt)
                        type_err(g_cur_line,
                                 "impl %s for %s: %s must be %s (interface says %s)",
                                 iface, tynm, mn, imt == 2 ? "pure" : "readonly",
                                 imt == 2 ? "pure" : "readonly");
                }
                if (!type_eq_self(f->ret, im->ret, st))
                    type_err(g_cur_line, "impl %s for %s: %s returns %s, interface says %s",
                             iface, tynm, mn, type_name(f->ret), type_name(im->ret));
                if (f->nparams - 1 != im->nparams)
                    type_err(g_cur_line,
                             "impl %s for %s: %s takes %d argument(s) besides this, interface says %d",
                             iface, tynm, mn, f->nparams - 1, im->nparams);
                for (int k = 0; k < im->nparams; k++)
                    if (!type_eq_self(f->params[k + 1], im->params[k], st))
                        type_err(g_cur_line,
                                 "impl %s for %s: %s argument %d is %s, interface says %s",
                                 iface, tynm, mn, k + 1, type_name(f->params[k + 1]),
                                 type_name(im->params[k]));
                if (ig->n < 32) ig->methods[ig->n++] = mn;
            }
            accept(";");
            {
                /* 接口里每个方法都必须实现 */
                for (size_t k = 0; k < it->imeths.size(); k++)
                    if (!find_func(sym3(tseg, iface, it->imeths[k].name)))
                        type_err(g_cur_line, "impl %s for %s is missing method %s",
                                 iface, tynm, it->imeths[k].name);
                Func *asf = find_func(fmt("%s_as_%s", key, iface));   /* 用户要写这个名字,必须可读 */
                if (!asf) asf = add_func(fmt("%s_as_%s", key, iface));
                asf->as_wrapper = true;
                asf->ir_name = clasp_sym(asf->name);   /* 源码名可读,符号仍以 $ 开头 */
                asf->ret     = it;
                asf->nparams = 1;
                asf->params  = xmalloc(sizeof(Type *));
                asf->param_names = xmalloc(sizeof(char *));
                asf->params[0] = ptr_to(st);
                asf->param_names[0] = (char *)"p";
            }
            ig->next = g_impls;
            g_impls  = ig;
            g_self_type = saved_self;
            continue;
        }
        if (is_ident(peek(), "class") || is_ident(peek(), "struct") ||
            is_ident(peek(), "union")) {
            bool  is_class = is_ident(peek(), "class");
            bool  is_union = is_ident(peek(), "union");
            next(); /* class / struct / union */
            char *nm = expect_ident();
            if (!is_class && in_user_namespace())
                die("a struct or union cannot be declared inside a namespace: "
                    "it is a C aggregate and its name is global");
            char *qnm = qualified(nm);
            if (is_punct(peek(), "<")) {
                if (!is_class)
                    die("a struct/union cannot be generic: a C aggregate is not a class; "
                        "use class for generic types");
                check_type_redef(nm, qnm);
                /* 泛型类:只记下 token 范围,实例化的时候再解析 */
                next(); /* < */
                std::vector<char *> ps;
                for (;;) {
                    ps.push_back(expect_ident());
                    if (is_punct(peek(), ":"))
                        die("constraints go in a 'where [T: I]' clause after the class header");
                    if (!accept(",")) break;
                }
                if (!accept_gt()) die("expected '>' after the type parameters of %s", nm);
                GenericDef gd;
                gd.name       = qnm;
                gd.params     = ps;
                gd.cons.assign(ps.size(), std::vector<char *>());
                gd.is_func    = false;
                gd.is_class   = is_class;
                gd.is_pure    = false;
                gd.is_readonly = false;
                gd.is_inline  = false;
                gd.vis        = vis;
                gd.pkg        = current_package_name();
                gd.nss        = g_ns_stack;
                gd.pat_params = NULL;
                gd.pat_nparams = 0;
                gd.pat_ret     = NULL;
                parse_where_clause(gd);
                if (!is_punct(peek(), "{")) die("expected '{' after the type parameters of %s", nm);
                int bs = tok_i + 1;
                skip_braces();
                gd.body_start = bs;
                gd.body_end   = tok_i - 1;
                g_generics.push_back(gd);
                accept(";");
                continue;
            }
            check_type_redef(nm, qnm);
            Type *st = new_class(qnm);
            st->is_class = is_class;
            st->is_union = is_union;
            st->pack = qa.pack >= 0 ? qa.pack : 0;
            st->align_override = qa.align >= 0 ? qa.align : 0;
            st->sym = is_class ? clasp_sym(qnm) : qnm;
            st->pkg = current_package_name();
            st->is_public = (vis == 1);
            if (is_class) g_ns_names.push_back(nm);   /* class 也能当 namespace;struct 不行 */
            expect("{");
            parse_class_body(st, nm, is_class, vis);
            continue;
        }

        if (is_type_start_at(tok_i))
            die("C-style declarations/functions were removed: use  func name(...) -> ret { ... }  "
                "or  var name: T = ...");
        die("unexpected '%s' at top level", peek()->text);
    }
    if (g_extern_c_block > 0)
        die("unclosed  extern \"C\" { ... }  block");
}

/* At definition time instantiate a generic once with symbolic T placeholders.
 * This catches syntax, name-resolution, constraint-method, return-path and
 * purity errors without waiting for an external caller. Instantiation still
 * runs later with concrete types for the T-dependent checks. */
struct GenericPrecheckSnapshot {
    Func *funcs;
    size_t classes, generic_insts, generic_finsts, statics, strlits, tbinds;
    std::vector<std::string> ns;
    Local *locals;
    Func *pfn;
    Type *cur_class, *self_type;
    int tok, cur_line, sdepth, generic_depth, gt_pending, extern_c_block;
    const char *file;
    bool pending_c_abi, pending_pure, pending_readonly, pending_inline;
};

static GenericPrecheckSnapshot save_precheck_state(void)
{
    GenericPrecheckSnapshot s;
    s.funcs = g_funcs;
    s.classes = g_classes.size();
    s.generic_insts = g_generic_insts.size();
    s.generic_finsts = g_generic_finsts.size();
    s.statics = g_statics.size();
    s.strlits = g_strlits.size();
    s.tbinds = g_tbinds.size();
    s.ns = g_ns_stack;
    s.locals = g_locals;
    s.pfn = g_pfn;
    s.cur_class = g_cur_class;
    s.self_type = g_self_type;
    s.tok = tok_i;
    s.cur_line = g_cur_line;
    s.sdepth = g_sdepth;
    s.generic_depth = g_generic_depth;
    s.gt_pending = g_gt_pending;
    s.extern_c_block = g_extern_c_block;
    s.file = g_file;
    s.pending_c_abi = g_pending_c_abi;
    s.pending_pure = g_pending_pure;
    s.pending_readonly = g_pending_readonly;
    s.pending_inline = g_pending_inline;
    return s;
}

static void restore_precheck_state(const GenericPrecheckSnapshot &s)
{
    g_funcs = s.funcs;
    g_classes.resize(s.classes);
    g_generic_insts.resize(s.generic_insts);
    g_generic_finsts.resize(s.generic_finsts);
    g_statics.resize(s.statics);
    g_strlits.resize(s.strlits);
    g_tbinds.resize(s.tbinds);
    g_ns_stack = s.ns;
    g_locals = s.locals;
    g_pfn = s.pfn;
    g_cur_class = s.cur_class;
    g_self_type = s.self_type;
    tok_i = s.tok;
    g_cur_line = s.cur_line;
    g_sdepth = s.sdepth;
    g_generic_depth = s.generic_depth;
    g_gt_pending = s.gt_pending;
    g_extern_c_block = s.extern_c_block;
    g_file = s.file;
    g_pending_c_abi = s.pending_c_abi;
    g_pending_pure = s.pending_pure;
    g_pending_readonly = s.pending_readonly;
    g_pending_inline = s.pending_inline;
}

static std::vector<Type *> make_precheck_args(GenericDef *gd)
{
    std::vector<Type *> args;
    for (size_t i = 0; i < gd->params.size(); i++) {
        Type *t = xmalloc(sizeof(Type));
        t->kind = TY_STRUCT;
        t->name = gd->params[i];
        t->sym = fmt("$tparam$%s$%s", gd->name, gd->params[i]);
        t->is_tparam = true;
        t->size = 1;
        t->align = 1;
        args.push_back(t);
    }
    return args;
}

static void precheck_generics(void)
{
    if (g_generics.empty()) return;
    g_generic_precheck = true;
    for (size_t gi = 0; gi < g_generics.size(); gi++) {
        GenericDef *gd = &g_generics[gi];
        GenericPrecheckSnapshot snap = save_precheck_state();
        std::vector<Type *> args = make_precheck_args(gd);
        if (gd->is_func) instantiate_gfunc(gd, args);
        else             instantiate_generic(gd, args, 0);
        /* check_pure_func normally runs on the real function list after parse;
         * run it now on the throw-away instances before restoring the lists. */
        for (Func *f = g_funcs; f && f != snap.funcs; f = f->next)
            check_pure_func(f);
        restore_precheck_state(snap);
    }
    g_generic_precheck = false;
}
