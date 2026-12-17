#include <map>

static void gen_stmt(Node *n);
static void gen_expr(Node *n);
static void gen_addr(Node *n);
static void emit_ret_result(void);

/* 结果通过这两个全局变量传递 */
static char *rv;
static Type *rty;
static bool  rv_is_addr;

/* 循环栈:break 跳 end,continue 跳 cond */
static char *g_brk[64];
static char *g_cnt[64];
static int   g_loop_scope[64];   /* 进入循环时的作用域深度:break/continue 要展开到这一层 */
static int   g_nloop; /* rv 是地址(左值)还是聚合值 */

static void cast_to(Type *to)
{
    if (!to || !rty) return;
    /* 指向结构体的指针 -> 结构体值:load 出来。
     * 这正是"按值传参/按值返回"需要的转换,ABI 分类交给 LLVM。 */
    if (to->kind == TY_STRUCT && rty->kind == TY_PTR && rty->base->kind == TY_STRUCT) {
        char *t = tmp();
        emit("  %s = load %s, ptr %s", t, ir_type(to), rv);
        rv  = t;
        rty = to;
        rv_is_addr = false;
        return;
    }
    /* 结构体值还是"地址"形式(函数返回的结构体就落在临时槽里):
     * 要按值用时才 load 成聚合值,否则会把指针当聚合值传下去。 */
    if (to->kind == TY_STRUCT && rty->kind == TY_STRUCT) {
        if (rv_is_addr) {
            char *t = tmp();
            emit("  %s = load %s, ptr %s", t, ir_type(to), rv);
            rv  = t;
            rty = to;
            rv_is_addr = false;
        }
        return;
    }
    /* C99 _Bool:任何非零赋值进来都归一化成 1 */
    if (to->is_bool && !rty->is_bool) {
        char *c = tmp();
        char *z = tmp();
        emit("  %s = icmp ne %s %s, 0", c, ir_type(rty), rv);
        emit("  %s = zext i1 %s to %s", z, c, ir_type(to));
        rv  = z;
        rty = to;
        return;
    }
    if (to->kind == rty->kind) return;
    if (to->kind == TY_VOID) return;
    if (to->kind == TY_F64 || to->kind == TY_F32 || rty->kind == TY_F64 || rty->kind == TY_F32) {
        char *t = tmp();
        if ((rty->kind == TY_F64 || rty->kind == TY_F32) &&
            (to->kind == TY_F64 || to->kind == TY_F32)) {
            if (to->kind != rty->kind)
                emit("  %s = %s %s %s to %s", t,
                     to->kind == TY_F64 ? "fpext" : "fptrunc", ir_type(rty), rv, ir_type(to));
            rv  = t;
            rty = to;
            return;
        }
        if (to->kind == TY_F64)
            emit("  %s = %s %s %s to %s", t, type_is_unsigned(rty) ? "uitofp" : "sitofp", ir_type(rty), rv, ir_type(to));
        else
            emit("  %s = %s %s %s to %s", t, type_is_unsigned(to) ? "fptoui" : "fptosi", ir_type(rty), rv, ir_type(to));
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
        /* 接收者是指针时先取值(p.x 自动解引用);否则取它的地址 */
        if (n->lhs->ty->kind == TY_PTR) {
            gen_expr(n->lhs);
            rv_is_addr = false;
        } else {
            gen_addr(n->lhs);
        }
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

/* ---- MS x64 的 C ABI 降级 ---------------------------------------------
 * 整个 ABI 知识只放在这里。规则只有一条:
 *   大小 1/2/4/8 的结构体 -> 当成同宽的整数
 *   其它大小             -> 调用方复制一份,传指针
 * 这和 clang 在 C -> IR 阶段做的是同一件事(CGCall + X86_64ABIInfo)。
 * 不做这一步,LLVM 后端会把聚合体拆成字节寄存器,只有第一个字节有效。 */
static bool abi_c_by_ref(Type *t)
{
    return is_c_struct(t) && t->size != 1 && t->size != 2 &&
           t->size != 4 && t->size != 8;
}

static Type *abi_c_type(Type *t)
{
    if (!is_c_struct(t)) return t;
    switch (t->size) {
    case 1: return &ty_i8;
    case 2: return &ty_i16;
    case 4: return &ty_i32;
    case 8: return &ty_i64;
    default: return ptr_to(t);
    }
}

/* 按 C ABI 把一个 C struct 实参降级:小结构体取值(整数),大结构体传副本指针。
 * 只处理真正的 struct;class/interface 仍以 LLVM 聚合值传递。 */
static void lower_c_struct_arg(Type *pt, char **rvp, Type **rtyp)
{
    if (!is_c_struct(pt)) return;
    char *slot = tmp();
    emit("  %s = alloca %s", slot, ir_type(pt));
    emit("  store %s %s, ptr %s", ir_type(pt), *rvp, slot);
    if (abi_c_by_ref(pt)) {
        *rvp  = slot;
        *rtyp = ptr_to(pt);
    } else {
        Type *it = abi_c_type(pt);
        char *ct = tmp();
        emit("  %s = load %s, ptr %s", ct, ir_type(it), slot);
        *rvp  = ct;
        *rtyp = it;
    }
}

static void gen_call(Node *n)
{
    std::vector<char *> args;
    std::vector<Type *> argt;
    std::vector<bool>   argaddr;   /* 每个实参是"地址"还是"值" —— cast_to 要用 */
    for (NodeList *l = n->args; l; l = l->next) {
        gen_expr(l->node);
        args.push_back(rv);
        argt.push_back(rty);
        argaddr.push_back(rv_is_addr);
    }
    const int na = (int)args.size();
    /* 显式参数做一次类型对齐 */
    for (int i = 0; i < na && i < n->fn->nparams; i++) {
        rv  = args[i];
        rty = argt[i];
        rv_is_addr = argaddr[i];
        cast_to(n->fn->params[i]);
        args[i] = rv;
        argt[i] = n->fn->params[i];
        argaddr[i] = rv_is_addr;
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
    std::string sig = "(";
    for (int i = 0; i < n->fn->nparams; i++) {
        if (i) sig += ", ";
        sig += ir_type(abi_c_type(n->fn->params[i]));
    }
    if (n->fn->variadic) sig += n->fn->nparams ? ", ..." : "...";
    sig += ")";

    /* struct 在所有函数里都按 C ABI 传:小 -> 整数,大 -> 指针副本 */
    for (int i = 0; i < na && i < n->fn->nparams; i++)
        lower_c_struct_arg(n->fn->params[i], &args[i], &argt[i]);

    std::string argv;
    for (int i = 0; i < na; i++) {
        if (i) argv += ", ";
        argv += ir_type(argt[i]);
        argv += " ";
        argv += args[i];
    }

    if (n->fn->ret->kind == TY_VOID) {
        emit("  call void %s @%s(%s)", sig.c_str(), n->fn->ir_name, argv.c_str());
        rv  = NULL;
        rty = &ty_void;
        return;
    }
    /* extern "C" 返回结构体:
     *   小结构体 -> 声明成同宽整数,拿到后落到临时再 load 成聚合值
     *   大结构体 -> sret:调用方分配,第一个参数传指针,函数返回 void */
    if (is_c_struct(n->fn->ret)) {
        Type *st = n->fn->ret;
        char *slot = tmp();
        emit("  %s = alloca %s", slot, ir_type(st));
        if (abi_c_by_ref(st)) {
            std::string sret = std::string("(") + "ptr";
            for (int i = 0; i < n->fn->nparams; i++)
                sret += std::string(", ") + ir_type(abi_c_type(n->fn->params[i]));
            if (n->fn->variadic) sret += n->fn->nparams ? ", ..." : "...";
            sret += ")";
            std::string sargv = std::string("ptr ") + slot;
            if (!argv.empty()) sargv += ", " + argv;
            emit("  call void %s @%s(%s)", sret.c_str(), n->fn->ir_name, sargv.c_str());
        } else {
            char *t = tmp();
            emit("  %s = call %s %s @%s(%s)", t, ir_type(abi_c_type(st)), sig.c_str(),
                 n->fn->ir_name, argv.c_str());
            emit("  store %s %s, ptr %s", ir_type(abi_c_type(st)), t, slot);
        }
        rv  = slot;
        rty = st;
        rv_is_addr = true;
        return;
    }
    char *t = tmp();
    emit("  %s = call %s %s @%s(%s)", t, ir_type(n->fn->ret), sig.c_str(), n->fn->ir_name, argv.c_str());
    rv  = t;
    rty = n->fn->ret;
    /* C 的 bool 只保证低字节有效(AL),高位是垃圾 —— 掩掉 */
    if (n->fn->ret->is_bool) {
        char *m = tmp();
        emit("  %s = and %s %s, 255", m, ir_type(n->fn->ret), t);
        t = m;
    }
    rv  = t;   /* 掩码之后重新取 */
    rv_is_addr = (n->fn->ret->kind != TY_STRUCT); /* 结构体返回值是聚合值,不是地址 */
}

static void gen_expr(Node *n)
{
    switch (n->kind) {
    /* 块表达式 value { ... }:执行完块,把 result 槽里的值当结果 */
    case ND_BLOCKEXPR: {
        if (g_nscope >= 63) die("scopes nested too deeply");
        int my = g_nscope++;
        g_scopes[my].ndefer = 0;
        for (NodeList *l = n->list; l; l = l->next) gen_stmt(l->node);
        if (!g_terminated) flush_scope(my);
        g_nscope--;
        if (g_terminated) {              /* 块里跳走了:这个值用不到 */
            rv  = (char *)"0";
            rty = n->ty;
            rv_is_addr = false;
            return;
        }
        if (n->ty->kind == TY_STRUCT || n->ty->kind == TY_ARRAY) {
            rv  = n->local->ir;
            rty = n->ty;
            rv_is_addr = true;
        } else {
            char *t = tmp();
            emit("  %s = load %s, ptr %s", t, ir_type(n->ty), n->local->ir);
            rv  = t;
            rty = n->ty;
            rv_is_addr = false;
        }
        return;
    }
    case ND_NUM:
        if (n->ty->kind == TY_PTR) {
            rv  = (char *)"null";
            rty = n->ty;
            return;
        }
        if (n->ty->kind == TY_F32) {
            char *fs = fmt("%.9g", strtod(n->name, NULL));
            if (!strchr(fs, '.') && !strchr(fs, 'e') && !strchr(fs, 'E')) fs = fmt("%s.0", fs);
            rv  = fs;
            rty = &ty_f32;
            return;
        }        if (n->ty->kind == TY_F64) {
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
        if (n->local->is_constexpr) {
            rv  = fmt("%lld", n->local->cval);
            rty = n->ty;
            rv_is_addr = false;
            return;
        }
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
        if (n->ty->kind == TY_ARRAY) { /* 数组字段退化成指向首元素的指针 */
            rty = ptr_to(n->ty->base);
            rv_is_addr = false;
            return;
        }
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
        if (n->ty->kind == TY_ARRAY) { /* a[i] 是数组时也要退化 */
            rty = ptr_to(n->ty->base);
            rv_is_addr = false;
            return;
        }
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
        /* 结构体赋值 = 按字节拷贝(和 C 一样) */
        if (n->lhs->ty->kind == TY_STRUCT) {
            gen_addr(n->lhs);
            char *dst = rv;
            gen_expr(n->rhs);
            if (rv_is_addr)
                emit("  call void @llvm.memcpy.p0.p0.i64(ptr align 8 %s, ptr align 8 %s, i64 %d, i1 false)",
                     dst, rv, n->lhs->ty->size);
            else {
                emit("  store %s %s, ptr %s", ir_type(n->lhs->ty), rv, dst);
            }
            rv  = dst;
            rty = n->lhs->ty;
            rv_is_addr = true;
            return;
        }
        gen_addr(n->lhs);
        char *addr = rv;
        Type *lt  = n->lhs->ty;
        gen_expr(n->rhs);
        cast_to(lt);
        emit("  store %s %s, ptr %s", ir_type(lt), rv, addr);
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
            Type *pt = (na < it->imeths[n->field].nparams)
                           ? it->imeths[n->field].params[na] : NULL;
            if (pt) {
                cast_to(pt);
                lower_c_struct_arg(pt, &rv, &rty);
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
        if (is_c_struct(n->ty)) {
            Type *rt = n->ty;
            char *slot = tmp();
            emit("  %s = alloca %s", slot, ir_type(rt));
            if (abi_c_by_ref(rt)) {
                std::string sargv = std::string("ptr ") + slot + ", " + argv;
                emit("  call void %s(%s)", fnp, sargv.c_str());
            } else {
                char *t = tmp();
                emit("  %s = call %s %s(%s)", t, ir_type(abi_c_type(rt)), fnp, argv);
                emit("  store %s %s, ptr %s", ir_type(abi_c_type(rt)), t, slot);
            }
            rv  = slot;
            rty = rt;
            rv_is_addr = true;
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
            if (i < ft->nparams) {
                cast_to(ft->params[i]);
                lower_c_struct_arg(ft->params[i], &rv, &rty);
            }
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
        if (is_c_struct(ft->ret)) {
            Type *rt = ft->ret;
            char *slot = tmp();
            emit("  %s = alloca %s", slot, ir_type(rt));
            if (abi_c_by_ref(rt)) {
                std::string sargv = std::string("ptr ") + slot;
                if (argv[0]) sargv += std::string(", ") + argv;
                std::string inner = sig;
                if (inner.size() >= 2 && inner.front() == '(' && inner.back() == ')')
                    inner = inner.substr(1, inner.size() - 2);
                std::string ssig = std::string("(ptr");
                if (!inner.empty()) ssig += ", " + inner;
                ssig += ")";
                emit("  call void %s%s(%s)", ssig.c_str(), p, sargv.c_str());
            } else {
                char *t = tmp();
                emit("  %s = call %s %s%s(%s)", t, ir_type(abi_c_type(rt)), sig, p, argv);
                emit("  store %s %s, ptr %s", ir_type(abi_c_type(rt)), t, slot);
            }
            rv  = slot;
            rty = rt;
            rv_is_addr = true;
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
        if (to->kind == TY_F64 || to->kind == TY_F32 || from->kind == TY_F64 || from->kind == TY_F32) {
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
    if (is_flt(lt) || is_flt(rt)) {
        Type *fy = (lt->kind == TY_F64 || rt->kind == TY_F64) ? &ty_f64 : &ty_f32;
        if (lt->kind != fy->kind) {
            char *x = tmp();
            emit("  %s = %s %s %s to %s", x,
                 lt->kind == TY_F32 ? "fpext" : type_is_unsigned(lt) ? "uitofp" : "sitofp",
                 ir_type(lt), l, ir_type(fy));
            l  = x;
            lt = fy;
        }
        if (rt->kind != fy->kind) {
            char *x = tmp();
            emit("  %s = %s %s %s to %s", x,
                 rt->kind == TY_F32 ? "fpext" : type_is_unsigned(rt) ? "uitofp" : "sitofp",
                 ir_type(rt), r, ir_type(fy));
            r  = x;
            rt = fy;
        }
        if (n->kind == ND_MOD || n->kind == ND_AND || n->kind == ND_OR ||
            n->kind == ND_XOR || n->kind == ND_SHL || n->kind == ND_SHR)
            die("this operator does not accept floating point operands");
        char *ft = tmp();
        switch (n->kind) {
        case ND_ADD: emit("  %s = fadd %s %s, %s", ft, ir_type(fy), l, r); break;
        case ND_SUB: emit("  %s = fsub %s %s, %s", ft, ir_type(fy), l, r); break;
        case ND_MUL: emit("  %s = fmul %s %s, %s", ft, ir_type(fy), l, r); break;
        case ND_DIV: emit("  %s = fdiv %s %s, %s", ft, ir_type(fy), l, r); break;
        case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE: {
            const char *pred = n->kind == ND_EQ ? "oeq"
                             : n->kind == ND_NE ? "one"
                             : n->kind == ND_LT ? "olt"
                             : n->kind == ND_LE ? "ole"
                             : n->kind == ND_GT ? "ogt" : "oge";
            char *c = tmp();
            emit("  %s = fcmp %s %s %s, %s", c, pred, ir_type(fy), l, r);
            char *z = tmp();
            emit("  %s = zext i1 %s to i32", z, c);
            rv  = z;
            rty = &ty_i32;
            return;
        }
        default: die("unexpected operator on floating point operands");
        }
        rv  = ft;
        rty = fy;
        return;
    }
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
        g_scopes[my].ndefer = 0;
        for (NodeList *l = n->list; l; l = l->next) gen_stmt(l->node);
        if (!g_terminated) flush_scope(my);
        g_nscope--;
        return;
    }
    case ND_EXPR:
        gen_expr(n->lhs);
        return;
    case ND_DEFER:
        if (g_nscope <= 0) die("defer outside a scope");
        {
            Scope *s = &g_scopes[g_nscope - 1];
            if (s->ndefer >= 64) die("too many defer statements in one scope");
            s->defer[s->ndefer++] = n->lhs;
        }
        return;
    case ND_DECL: {
        Local *l = n->local;
        /* static 变量在 .data/.bss 里已经零初始化,而且只该初始化一次:这里不能写 */
        bool stat = l->is_static;
        if (n->ty->kind == TY_STRUCT) {
            /* 结构体:拷贝初始化,或留空(全零) */
            if (!n->rhs) {
                if (!stat && (l->ty->kind == TY_STRUCT || l->ty->kind == TY_ARRAY))
                    emit("  store %s zeroinitializer, ptr %s", ir_type(l->ty), l->ir);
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
        } else {
            /* 没有初始化式:零初始化(文档一直这么承诺;LLVM 会消掉死存储) */
            if (stat) return;
            const char *z = (n->ty->kind == TY_ARRAY || n->ty->kind == TY_STRUCT) ? "zeroinitializer"
                          : (n->ty->kind == TY_PTR || n->ty->kind == TY_FUNC) ? "null"
                          : (n->ty->kind == TY_F64 || n->ty->kind == TY_F32) ? "0.0" : "0";
            emit("  store %s %s, ptr %s", ir_type(n->ty), (char *)z, l->ir);
        }
        return;
    }
    case ND_RETURN: {
        /* 用了 result 的函数:先把返回值写进 result 槽,再走统一的返回路径。
         * defer 因此能看到(甚至改写)result —— 和 Nim 一致。 */
        bool ur = g_cur->uses_result && g_cur->result;
        if (ur) {
            if (n->lhs) {
                if (g_cur->ret->kind == TY_STRUCT) {
                    gen_expr(n->lhs);                       /* 结构体值 = 地址 */
                    if (rv_is_addr)
                        emit("  call void @llvm.memcpy.p0.p0.i64(ptr align 8 %s, ptr align 8 %s, i64 %d, i1 false)",
                             g_cur->result->ir, rv, g_cur->ret->size);
                    else
                        emit("  store %s %s, ptr %s", ir_type(g_cur->ret), rv, g_cur->result->ir);
                } else {
                    gen_expr(n->lhs);
                    cast_to(g_cur->ret);
                    emit("  store %s %s, ptr %s", ir_type(g_cur->ret), rv, g_cur->result->ir);
                }
            }
            flush_all();                 /* defer 先跑:它还能改 result */
            emit_ret_result();
            g_terminated = true;
            return;
        } else if (n->lhs) {
            gen_expr(n->lhs);
        }
        if (n->lhs) {
            /* extern "C" 返回结构体:按 C ABI 出去(小结构体 -> 整数,大结构体 -> sret) */
            if (is_c_struct(g_cur->ret)) {
                char *addr = rv;            /* 结构体值在文本后端就是它的地址 */
                flush_all();
                if (abi_c_by_ref(g_cur->ret)) {
                    char *sp = tmp();
                    emit("  %s = load ptr, ptr %s", sp, (char *)"%sret.addr");
                    emit("  call void @llvm.memcpy.p0.p0.i64(ptr align 8 %s, ptr align 8 %s, i64 %d, i1 false)",
                         sp, addr, g_cur->ret->size);
                    emit("  ret void");
                } else {
                    char *t = tmp();
                    emit("  %s = load %s, ptr %s", t, ir_type(abi_c_type(g_cur->ret)), addr);
                    emit("  ret %s %s", ir_type(abi_c_type(g_cur->ret)), t);
                }
            } else {
                cast_to(g_cur->ret);
                char *v = rv; /* 值先算完,再跑析构 */
                flush_all();
                emit("  ret %s %s", ir_type(g_cur->ret), v);
            }
        } else {
            flush_all();
            emit("  ret void");
        }
        g_terminated = true;
        return;
    }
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
        g_loop_scope[g_nloop] = g_nscope;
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
        flush_to(g_loop_scope[g_nloop - 1]);
        emit("  br label %%%s", g_brk[g_nloop - 1]);
        g_terminated = true;
        return;
    case ND_CONTINUE:
        if (g_nloop == 0) type_err(n->line, "'continue' outside a loop");
        flush_to(g_loop_scope[g_nloop - 1]);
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
        g_loop_scope[g_nloop] = g_nscope;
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
        g_loop_scope[g_nloop] = g_nscope;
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

/* 把 result 槽里的值按返回规则发出去(含 extern "C" 的 ABI 降级) */
static void emit_ret_result(void)
{
    Type *ret  = g_cur->ret;
    char *slot = g_cur->result->ir;
    if (ret->kind == TY_VOID) { emit("  ret void"); return; }
    if (is_c_struct(ret)) {
        if (abi_c_by_ref(ret)) {
            char *sp = tmp();
            emit("  %s = load ptr, ptr %s", sp, (char *)"%sret.addr");
            emit("  call void @llvm.memcpy.p0.p0.i64(ptr align 8 %s, ptr align 8 %s, i64 %d, i1 false)",
                 sp, slot, ret->size);
            emit("  ret void");
        } else {
            char *t = tmp();
            emit("  %s = load %s, ptr %s", t, ir_type(abi_c_type(ret)), slot);
            emit("  ret %s %s", ir_type(abi_c_type(ret)), t);
        }
        return;
    }
    char *t = tmp();
    emit("  %s = load %s, ptr %s", t, ir_type(ret), slot);
    emit("  ret %s %s", ir_type(ret), t);
}

static void emit_fn_attrs(Func *f)
{
    if (f->is_inline) fprintf(out, " alwaysinline");
    if (f->is_pure)        fprintf(out, " memory(none)");
    else if (f->is_readonly) fprintf(out, " memory(read)");
}

static void emit_func(Func *f)
{
    if (f->as_wrapper) return;
    if (f->is_extern || !f->body) {
        /* declare */
        /* extern "C":签名里的结构体已经按 C ABI 降级(小结构体变整数) */
        bool sret = is_c_struct(f->ret) && abi_c_by_ref(f->ret);
        fprintf(out, "declare %s @%s(%s",
                sret ? "void" : ir_type(abi_c_type(f->ret)),
                f->ir_name, sret ? "ptr" : "");
        for (int i = 0; i < f->nparams; i++) {
            if (i || sret) fprintf(out, ", ");
            fprintf(out, "%s", ir_type(abi_c_type(f->params[i])));
        }
        if (f->variadic) fprintf(out, "%s...", (f->nparams || sret) ? ", " : "");
        fprintf(out, ")");
        emit_fn_attrs(f);
        fprintf(out, "\n");
        return;
    }

    /* extern "C" 的函数体也要按 C ABI 发:参数是整数/指针,返回值可能走 sret。
     * 写 extern "C" 就是想给 C 侧调用,所以它一律对外可见。 */
    bool cabi  = f->is_c_abi;
    bool sret  = is_c_struct(f->ret) && abi_c_by_ref(f->ret);
        /* 和 C 的 static 同一个意思:不让链接器看到这个符号(STB_LOCAL) */
    bool hidden = !f->is_public && !f->is_extern && !cabi &&
                  strcmp(f->name, "main") != 0;
    fprintf(out, "define %s%s @%s(", hidden ? "internal " : "",
            sret ? "void" : ir_type(abi_c_type(f->ret)), f->ir_name);
    int ai = 0;
    if (sret) { fprintf(out, "ptr %%sret"); ai++; }
    for (int i = 0; i < f->nparams; i++, ai++)
        fprintf(out, "%s%s %%p%d", ai ? ", " : "",
                ir_type(abi_c_type(f->params[i])), i);
    fprintf(out, ")");
    emit_fn_attrs(f);
    fprintf(out, " {\n");
    bb((char *)"entry");

    g_nscope = 0;
    g_tmp = 0;
    g_label = 0;
    g_terminated = false;
    g_cur = f;

    /* 参数已经在解析时进过 f->locals,这里只把所有局部变量 alloca 出来 */
    for (Local *l = f->locals; l; l = l->next)
        if (!l->is_static) emit("  %s = alloca %s", l->ir, ir_type(l->ty));
    /* result 初值是二进制零(Nim 语义) */
    if (f->uses_result && f->result) {
        const char *z = (f->ret->kind == TY_STRUCT || f->ret->kind == TY_ARRAY)
                            ? "zeroinitializer"
                            : (f->ret->kind == TY_PTR || f->ret->kind == TY_FUNC) ? "null"
                            : (f->ret->kind == TY_F64 || f->ret->kind == TY_F32) ? "0.0" : "0";
        emit("  store %s %s, ptr %s", ir_type(f->ret), (char *)z, f->result->ir);
    }
    if (sret) {
        emit("  %s = alloca ptr", (char *)"%sret.addr");
        emit("  store ptr %%sret, ptr %s", (char *)"%sret.addr");
    }
    for (int i = 0; i < f->nparams; i++) {
        if (!f->param_names[i]) continue;
        Local *l = NULL;
        for (Local *x = f->locals; x; x = x->next)
            if (strcmp(x->name, f->param_names[i]) == 0) { l = x; break; }
        if (!l) continue;
        Type *pt = f->params[i];
        if (is_c_struct(pt)) {
            if (abi_c_by_ref(pt))
                emit("  call void @llvm.memcpy.p0.p0.i64(ptr align 8 %s, ptr align 8 %%p%d, i64 %d, i1 false)",
                     l->ir, i, pt->size);
            else
                emit("  store %s %%p%d, ptr %s", ir_type(abi_c_type(pt)), i, l->ir);
        } else {
            emit("  store %s %%p%d, ptr %s", ir_type(l->ty), i, l->ir);
        }
    }

    /* 解析时的局部变量表与本函数对齐 */
    g_locals = f->locals;

    gen_stmt(f->body);

    if (!g_terminated) {
        if (f->uses_result && f->result) {
            /* 走到结尾 = return result */
            Node fake;
            memset(&fake, 0, sizeof fake);
            fake.kind = ND_RETURN;
            gen_stmt(&fake);
        } else if (f->ret->kind == TY_VOID) emit("  ret void");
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

/* #import:同一个包内只展开一次。
 * 我们的预处理是逐文件跑的,所以"只一次"必须在包这一层记账。 */
static std::vector<std::string> g_imported;

static char *rewrite_imports(const char *text, const char *dir)
{
    std::string out;
    std::string in(text);
    size_t p = 0;
    while (p < in.size()) {
        size_t e = in.find('\n', p);
        if (e == std::string::npos) e = in.size();
        std::string line = in.substr(p, e - p);
        size_t q = line.find_first_not_of(" \t");
        if (q != std::string::npos && line.compare(q, 7, "#import") == 0) {
            size_t a = line.find('"', q);
            size_t b = (a == std::string::npos) ? a : line.find('"', a + 1);
            if (a != std::string::npos && b != std::string::npos) {
                std::string target = line.substr(a + 1, b - a - 1);
                std::string key    = target;
                bool seen = false;
                for (size_t i = 0; i < g_imported.size(); i++)
                    if (g_imported[i] == key) { seen = true; break; }
                if (!seen) {
                    g_imported.push_back(key);
                    out += "#include \"" + target + "\"\n";
                }
                /* 已经导入过 —— 整行丢掉 */
                p = (e < in.size()) ? e + 1 : e;
                continue;
            }
        }
        out += line;
        if (e < in.size()) out += '\n';
        p = (e < in.size()) ? e + 1 : e;
    }
    (void)dir;
    return strdup(out.c_str());
}
static char *preprocess(const char *path);


static bool is_directory(const char *p)
{
    struct stat st;
    if (stat(p, &st) != 0) return false;
    return (st.st_mode & S_IFMT) == S_IFDIR;
}

/* 一个目录 = 一个 package:目录里所有 .clsp 编成一个单元,共用一个命名空间 */

/* 收集成员文件:被别的成员 #include 的不重复加入,main.clsp 排最前 */
static char **pkg_members(const char *dir, int *out_n)
{
    DIR *d = opendir(dir);
    if (!d) die("cannot open directory %s", dir);
    char **names = NULL;
    int    n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t L = strlen(e->d_name);
        if (L <= 5 || strcmp(e->d_name + L - 5, ".clsp") != 0) continue;
        names = xrealloc(names, sizeof(char *) * (size_t)(n + 1));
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
            if (strstr(other, base) && (strstr(other, "#include") || strstr(other, "#import"))) inc = true;
            free(other);
            if (inc) break;
        }
        free(txt);
        if (!inc) {
            keep = xrealloc(keep, sizeof(char *) * (size_t)(nk + 1));
            keep[nk++] = names[i];
        }
    }
    if (nk > 0) { names = keep; n = nk; }
    /* package 必须写在每个成员文件里 —— 否则编译单元就退回成 C 的文件模型 */
    for (int i = 0; i < n; i++) {
        char *txt = read_entire(names[i], NULL);
        if (!txt || !strstr(txt, "package ")) {
            const char *base = strrchr(names[i], '/');
            die("%s must start with 'package <name>;' -- every file belongs to a package",
                base ? base + 1 : names[i]);
        }
        free(txt);
    }
    if (n == 0) die("package %s contains no .clsp files", dir);
    std::sort(names, names + n, [](const char *a, const char *b) { return strcmp(a, b) < 0; });
    /* main.clsp 优先:它的 package 就是整个包的包名,其它文件必须一致 */
    for (int i = 1; i < n; i++) {
        const char *b = strrchr(names[i], '/');
        b = b ? b + 1 : names[i];
        if (strncmp(b, "main.clsp", 9) == 0) {
            char *tmp = names[0];
            names[0] = names[i];
            names[i] = tmp;
            break;
        }
    }
    *out_n = n;
    return names;
}

/* ---- `import foo;`(跨包)----------------------------------------------
 * 纯文本展开:把 foo 的所有成员文件并进来,外面套 `namespace foo { }`。
 * 函数名因此变成 foo$bar,而 `foo.bar()` / `foo::bar()` 的查找已经支持命名空间。
 * 每个文件前插一条 #line,报错仍然指向真正的 .clsp。
 * v1 限制:类型/全局变量名不分命名空间;被导入的包里不能再 import。 */
static std::vector<std::string> g_import_dirs; /* 所有被 import 的包目录,给 -I 用 */

struct ImportEdge {
    std::string alias;   /* spelling in the importing file */
    std::string dir;     /* normalized package directory */
    std::string file;    /* normalized importing source file */
};

struct PkgState {
    int         state; /* 1 = collecting, 2 = emitted */
    std::string dir;
    std::string name;  /* declared package name = canonical namespace */
};

static std::map<std::string, PkgState> g_pkg_states;  /* key: normalized directory */
static std::map<std::string, std::string> g_pkg_name_dirs;
static std::string g_root_body;

static void add_import_dir(const std::string &d)
{
    for (size_t i = 0; i < g_import_dirs.size(); i++)
        if (g_import_dirs[i] == d) return;
    g_import_dirs.push_back(d);
}

static void add_import_namespace(const std::string &name)
{
    for (size_t i = 0; i < g_import_namespaces.size(); i++)
        if (g_import_namespaces[i] == name) return;
    g_import_namespaces.push_back(name);
}

static void add_import_binding(const std::string &file, const std::string &alias,
                               const std::string &target)
{
    for (size_t i = 0; i < g_import_bindings.size(); i++)
        if (g_import_bindings[i].file == file && g_import_bindings[i].alias == alias) {
            if (g_import_bindings[i].target != target)
                die("import alias '%s' refers to two different packages in %s",
                    alias.c_str(), file.c_str());
            return;
        }
    g_import_bindings.push_back(ImportBinding{file, alias, target});
}

static std::string path_dir(const char *p)
{
    std::string s(p);
    size_t k = s.find_last_of("/\\");
    return (k == std::string::npos) ? std::string(".") : s.substr(0, k);
}

static std::string find_import_dir(const std::string &name, const std::string &from)
{
    std::string c[4];
    c[0] = from + "/" + name;
    c[1] = from + "/../" + name;
    c[2] = "./" + name;
    c[3] = g_exe_dir + "/" + name;
    for (int i = 0; i < 4; i++)
        if (is_directory(c[i].c_str())) return c[i];
    return "";
}

static std::string normalize_dir(const std::string &p)
{
    std::error_code ec;
    std::filesystem::path q = std::filesystem::absolute(std::filesystem::path(p), ec);
    if (ec) q = std::filesystem::path(p);
    q = q.lexically_normal();
    return q.generic_string();
}

static bool is_import_ident(const std::string &s)
{
    if (s.empty()) return false;
    if (!(isalpha((unsigned char)s[0]) || s[0] == '_')) return false;
    for (size_t i = 1; i < s.size(); i++)
        if (!(isalnum((unsigned char)s[i]) || s[i] == '_')) return false;
    return true;
}

static std::string import_alias_from_path(const std::string &path)
{
    std::string s = path;
    while (!s.empty() && (s.back() == '/' || s.back() == '\\')) s.pop_back();
    size_t k = s.find_last_of("/\\");
    return (k == std::string::npos) ? s : s.substr(k + 1);
}

static std::string resolve_explicit_import(const std::string &path, const std::string &from)
{
    std::filesystem::path p(path);
    if (p.is_absolute()) return normalize_dir(path);
    return normalize_dir(from + "/" + path);
}

/* import foo;  |  import alias "relative/path";  |  import "relative/path"; */
static void parse_import_line(const std::string &line, size_t q, const std::string &here,
                              std::string &alias, std::string &idir)
{
    size_t i = q + 6;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
    if (i >= line.size() || line[i] == ';')
        die("import needs a package name or a quoted path");
    std::string path;
    if (line[i] == '"' || line[i] == '\'') {
        char quote = line[i++];
        size_t st = i;
        while (i < line.size() && line[i] != quote) i++;
        if (i >= line.size()) die("unterminated import path");
        path = line.substr(st, i - st);
        i++;
        alias = import_alias_from_path(path);
        idir = resolve_explicit_import(path, here);
    } else {
        size_t st = i;
        while (i < line.size() && (isalnum((unsigned char)line[i]) || line[i] == '_')) i++;
        std::string first = line.substr(st, i - st);
        if (first.empty()) die("expected a package name after import");
        size_t j = i;
        while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) j++;
        if (j < line.size() && (line[j] == '"' || line[j] == '\'')) {
            char quote = line[j++];
            size_t st2 = j;
            while (j < line.size() && line[j] != quote) j++;
            if (j >= line.size()) die("unterminated import path");
            path = line.substr(st2, j - st2);
            alias = first;
            idir = resolve_explicit_import(path, here);
        } else {
            alias = first;
            path = first;
            idir = find_import_dir(first, here);
            if (idir.empty())
                die("import %s: no such package (looked next to %s)", first.c_str(), here.c_str());
        }
    }
    if (!is_import_ident(alias)) {
        if (!path.empty())
            die("cannot derive a valid import alias from path '%s'; write  import name \"path\";",
                path.c_str());
        die("import alias '%s' is not a valid identifier", alias.c_str());
    }
    idir = normalize_dir(idir);
    if (!is_directory(idir.c_str()))
        die("import %s: no such package directory '%s'", alias.c_str(), path.c_str());
}

/* Read one member file. Imports are not expanded here: they are recorded and
 * emitted as sibling namespace packages before the importing package, so a
 * package has one canonical namespace regardless of how many importers it has. */
static void merge_file(const char *path, bool strip_package, std::string &out,
                       std::vector<ImportEdge> *deps)
{
    char *raw = read_entire(path, NULL);
    if (!raw) die("cannot open %s", path);
    std::string s(raw);
    free(raw);

    std::string normpath;
    for (size_t i = 0; path[i]; i++) normpath += (path[i] == '\\' ? '/' : path[i]);
    out += "\n#line 1 \"" + normpath + "\"\n";

    std::string here = path_dir(path);
    size_t p = 0;
    while (p <= s.size()) {
        size_t e = s.find('\n', p);
        std::string line = s.substr(p, (e == std::string::npos ? s.size() : e) - p);
        size_t q = line.find_first_not_of(" \t\r");
        bool handled = false;
        if (q != std::string::npos) {
            if (strip_package && line.compare(q, 7, "package") == 0 &&
                line.size() > q + 7 && (line[q + 7] == ' ' || line[q + 7] == '\t')) {
                handled = true;                 /* imported bundle has its own package line */
            } else if (line.compare(q, 6, "import") == 0 &&
                       line.size() > q + 6 && (line[q + 6] == ' ' || line[q + 6] == '\t')) {
                std::string alias, idir;
                parse_import_line(line, q, here, alias, idir);
                deps->push_back(ImportEdge{alias, idir, import_path_key(normpath.c_str())});
                handled = true;
            }
        }
        /* keep a blank line for every removed package/import line so diagnostics
         * in the rest of this file keep their original line numbers */
        if (handled) out += "\n";
        else { out += line; out += '\n'; }
        if (e == std::string::npos) break;
        p = e + 1;
    }
}

static std::string read_package_name(const std::string &dir)
{
    int n = 0;
    char **names = pkg_members(dir.c_str(), &n);
    std::string found;
    for (int fi = 0; fi < n; fi++) {
        char *raw = read_entire(names[fi], NULL);
        if (!raw) die("cannot open %s", names[fi]);
        std::string s(raw);
        free(raw);
        size_t p = 0;
        while (p <= s.size()) {
            size_t e = s.find('\n', p);
            std::string line = s.substr(p, (e == std::string::npos ? s.size() : e) - p);
            size_t q = line.find_first_not_of(" \t\r");
            if (q != std::string::npos && line.compare(q, 7, "package") == 0 &&
                line.size() > q + 7 && (line[q + 7] == ' ' || line[q + 7] == '\t')) {
                size_t a = line.find_first_not_of(" \t", q + 7);
                size_t b = (a == std::string::npos) ? a : line.find_first_of(" \t\r;", a);
                if (a == std::string::npos || b == std::string::npos)
                    die("%s has an invalid package declaration", names[fi]);
                std::string pn = line.substr(a, b - a);
                if (found.empty()) found = pn;
                else if (found != pn)
                    die("file declares 'package %s;' but this package is '%s' (that name comes from another file in this package)",
                        pn.c_str(), found.c_str());
            }
            if (e == std::string::npos) break;
            p = e + 1;
        }
    }
    if (found.empty()) die("package directory %s has no package declaration", dir.c_str());
    return found;
}

static std::string collect_package(const std::string &dir, bool root, std::string &out)
{
    std::map<std::string, PkgState>::iterator it = g_pkg_states.find(dir);
    if (it != g_pkg_states.end()) {
        if (it->second.state == 1)
            die("import cycle involving package directory '%s'", dir.c_str());
        return it->second.name;
    }

    std::string canonical = read_package_name(dir);
    std::map<std::string, std::string>::iterator nd = g_pkg_name_dirs.find(canonical);
    if (nd != g_pkg_name_dirs.end() && nd->second != dir)
        die("package name '%s' is declared by two different directories ('%s' and '%s')",
            canonical.c_str(), nd->second.c_str(), dir.c_str());
    g_pkg_name_dirs[canonical] = dir;

    PkgState ps;
    ps.state = 1;
    ps.dir = dir;
    ps.name = canonical;
    g_pkg_states[dir] = ps;

    int n = 0;
    char **names = pkg_members(dir.c_str(), &n);
    std::string body;
    std::vector<ImportEdge> deps;
    for (int i = 0; i < n; i++)
        merge_file(names[i], !root, body, &deps);

    for (size_t i = 0; i < deps.size(); i++) add_import_dir(deps[i].dir);
    for (size_t i = 0; i < deps.size(); i++) {
        std::string target = collect_package(deps[i].dir, false, out);
        add_import_binding(deps[i].file, deps[i].alias, target);
    }

    if (root) {
        g_root_body = body;
    } else {
        /* import_ns allows struct definitions; all top-level declarations get
         * the declared package name as namespace prefix. Dependencies were
         * emitted above this block. */
        add_import_namespace(canonical);
        out += "import_ns " + canonical + " {\n";
        out += body;
        out += "}\n";
    }
    g_pkg_states[dir].state = 2;
    return canonical;
}

static char *load_package(const char *dir, bool no_pp)
{
    int n = 0;
    char **names = pkg_members(dir, &n);

    if (no_pp) {
        size_t total = 0;
        char **parts = xmalloc(sizeof(char *) * (size_t)n);
        for (int i = 0; i < n; i++) {
            parts[i] = read_entire(names[i], NULL);
            total += strlen(parts[i]);
        }
        char *all = xmalloc(total + 4096);
        all[0] = 0;
        for (int i = 0; i < n; i++) strcat(all, parts[i]);
        return all;
    }

    /* 整个翻译单元拼一次：依赖包先以独立 import_ns 块出现，根包最后。
     * 同一个包被多个地方 import 时只展开一次，避免重复定义。 */
    g_import_dirs.clear();
    g_pkg_states.clear();
    g_pkg_name_dirs.clear();
    g_root_body.clear();
    g_import_bindings.clear();
    g_import_namespaces.clear();
    std::string imported;
    collect_package(normalize_dir(dir), true, imported);
    std::string merged = imported + g_root_body;

    /* `#import "file"` 仍然按"只包含一次"改写(逐文件的那层) */
    char *fixed = rewrite_imports(merged.c_str(), dir);

    std::string imp = std::string(dir) + "/package.imp";
    FILE *ifp = fopen(imp.c_str(), "wb");
    if (!ifp) die("cannot write %s", imp.c_str());
    fwrite(fixed, 1, strlen(fixed), ifp);
    fclose(ifp);

    std::string tmp = std::string(dir) + "/package.i";
    std::string cmd = "clang -E -I\"" + std::string(dir) + "\" -I\"" + std::string(dir) +
                      "/..\" -I. -I\"" + g_exe_dir + "\"";
    for (size_t i = 0; i < g_import_dirs.size(); i++) cmd += " -I\"" + g_import_dirs[i] + "\"";
    cmd += " -x c \"" + imp + "\" -o \"" + tmp + "\"";
    if (system(cmd.c_str()) != 0) die("preprocessing failed (clang -E); clang must be on PATH");
    return read_entire(tmp.c_str(), NULL);
}

/* 预处理直接借 clang -E:宏、#include、条件编译全都免费拿到。
 * 我们的语法(# class / :: / ~T)对预处理器只是 token,不会被改动。 */
/* #import:同一个包内只展开一次。
 * 我们的预处理是逐文件跑的,所以"只一次"必须在包这一层记账。 */
static char *preprocess(const char *path)
{

    /* #import 改写后再预处理 */
    char *raw   = read_entire(path, NULL);
    char *fixed = rewrite_imports(raw, path);
    std::string imp = std::string(path) + ".imp";
    FILE *ifp = fopen(imp.c_str(), "wb");
    if (!ifp) die("cannot write %s", imp.c_str());
    fwrite(fixed, 1, strlen(fixed), ifp);
    fclose(ifp);
    std::string srcfile = imp;

    std::string tmp = imp + ".i";

    /* 允许 #include 相对源文件目录、当前目录、以及源码根(std/)解析 */
    std::string dir(path);

    size_t cut = dir.find_last_of("/\\");
    if (cut != std::string::npos && cut > 0) dir.resize(cut);
    std::string cmd = "clang -E -I\"" + dir + "\" -I\"" + dir + "/..\" -I. -I\"" +
                      g_exe_dir + "\" -x c \"" + srcfile + "\" -o \"" + tmp + "\"";
    if (system(cmd.c_str()) != 0) die("preprocessing failed (clang -E); clang must be on PATH");
    return read_entire(tmp.c_str(), NULL);
}

/* 把整个模块的 IR 写出来(文本后端)。API 后端将来取代它。 */
static void emit_program_text(void)
{
    fprintf(out, "target triple = \"x86_64-pc-windows-msvc\"\n\n");
    for (size_t i = 0; i < g_classes.size(); i++) {
        Type *t = g_classes[i];
        const char *tn = t->sym ? t->sym : t->name;
        if (t->fields.size() == 0) {
            fprintf(out, "%%%s = type { i8 }\n", tn);
            continue;
        }
        fprintf(out, "%%%s = type { ", tn);
        for (int k = 0; k < t->fields.size(); k++)
            fprintf(out, "%s%s", k ? ", " : "", ir_type(t->fields[k].ty));
        fprintf(out, " }\n");
    }
    fprintf(out, "\n");
    /* 字符串常量:[len+1 x i8],末尾补 0 */
    for (size_t i = 0; i < g_global_defs.size(); i++) {
        if (g_global_defs[i].ty->kind == TY_ARRAY) {
            /* 数组全局:[N x T] [T v0, T v1, ...] —— 没写到的元素补 0 */
            long long len = g_global_defs[i].ty->alen;
            Type *el     = g_global_defs[i].ty->base;
            std::string iv;
            for (long long k = 0; k < len; k++) {
                long long v = (size_t)k < g_global_defs[i].init_list.size()
                                  ? g_global_defs[i].init_list[(size_t)k] : 0;
                if (k) iv += ", ";
                iv += ir_type(el);
                iv += " ";
                iv += std::to_string(v);
            }
            fprintf(out, "@%s = %sglobal %s [%s]\n", g_global_defs[i].name,
                    g_global_defs[i].is_public ? "" : "internal ",
                    ir_type(g_global_defs[i].ty), iv.c_str());
        } else if (g_global_defs[i].ty->kind == TY_STRUCT) {
            fprintf(out, "@%s = %sglobal %s zeroinitializer\n", g_global_defs[i].name,
                    g_global_defs[i].is_public ? "" : "internal ",
                    ir_type(g_global_defs[i].ty));
        } else {
            fprintf(out, "@%s = %sglobal %s %lld\n", g_global_defs[i].name,
                    g_global_defs[i].is_public ? "" : "internal ",
                    ir_type(g_global_defs[i].ty), g_global_defs[i].init);
        }
    }
    for (size_t i = 0; i < g_statics.size(); i++) {
        fprintf(out, "%s = internal global %s %lld\n", g_statics[i].name,
                ir_type(g_statics[i].ty), g_statics[i].init);
    }
    for (size_t i = 0; i < g_strlits.size(); i++) {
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
        fprintf(out, "@%s = private constant [%d x ptr] [", g->vtbl_name, it->imeths.size());
        for (int i = 0; i < it->imeths.size(); i++) {
            char *fn = sym3(g->type_seg, g->iface, it->imeths[i].name);
            if (!find_func(fn)) die("impl %s for %s is missing method %s", g->iface, g->type, it->imeths[i].name);
            fprintf(out, "%sptr @%s", i ? ", " : "", fn);
        }
        fprintf(out, "]\n");
        char *asName = fmt("%s_as_%s", g->type, g->iface);
        Func *asfn = find_func(asName);
        const char *asIr = (asfn && asfn->ir_name) ? asfn->ir_name : asName;
        const char *in = it->sym ? it->sym : g->iface;
        fprintf(out, "define internal %%%s @%s(ptr %%p) {\n", in, asIr);
        fprintf(out, "  %%s0 = insertvalue %%%s poison, ptr %%p, 0\n", in);
        fprintf(out, "  %%vt = getelementptr [%d x ptr], ptr @%s, i64 0, i64 0\n", it->imeths.size(),
                g->vtbl_name);
        fprintf(out, "  %%s1 = insertvalue %%%s %%s0, ptr %%vt, 1\n", in);
        fprintf(out, "  ret %%%s %%s1\n}\n", in);
    }
    fprintf(out, "\n");

    for (Func *f = g_funcs; f; f = f->next) emit_func(f);
}
