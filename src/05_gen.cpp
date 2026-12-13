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
    /* C99 _Bool:任何非零赋值进来都归一化成 1 */
    if (to->is_bool && !rty->is_bool) {
        char *c = tmp();
        char *z = tmp();
        emit("  %s = icmp ne %s %s, 0", c, ir_type(rty), rv);
        emit("  %s = zext i1 %s to i32", z, c);
        rv  = z;
        rty = to;
        return;
    }
    if (to->is_bool && rty->is_bool) return;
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
    return t && t->kind == TY_STRUCT && t->size != 1 && t->size != 2 &&
           t->size != 4 && t->size != 8;
}

static Type *abi_c_type(Type *t)
{
    if (!t || t->kind != TY_STRUCT) return t;
    switch (t->size) {
    case 1: return &ty_i8;
    case 2: return &ty_i16;
    case 4: return &ty_i32;
    case 8: return &ty_i64;
    default: return ptr_to(t);
    }
}

static void gen_call(Node *n)
{
    std::vector<char *> args;
    std::vector<Type *> argt;
    for (NodeList *l = n->args; l; l = l->next) {
        gen_expr(l->node);
        args.push_back(rv);
        argt.push_back(rty);
    }
    const int na = (int)args.size();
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
    std::string sig = "(";
    for (int i = 0; i < n->fn->nparams; i++) {
        if (i) sig += ", ";
        sig += ir_type(n->fn->is_c_abi ? abi_c_type(n->fn->params[i]) : n->fn->params[i]);
    }
    if (n->fn->variadic) sig += n->fn->nparams ? ", ..." : "...";
    sig += ")";

    /* extern "C":把结构体实参转成 ABI 形式(小->整数,大->指针副本) */
    if (n->fn->is_c_abi) {
        for (int i = 0; i < na && i < n->fn->nparams; i++) {
            Type *pt = n->fn->params[i];
            if (!pt || pt->kind != TY_STRUCT) continue;

            /* 对齐之后 args[i] 是聚合值;先落到临时,再按 ABI 形式取 */
            char *slot = tmp();
            emit("  %s = alloca %s", slot, ir_type(pt));
            emit("  store %s %s, ptr %s", ir_type(pt), args[i], slot);

            if (abi_c_by_ref(pt)) {
                args[i] = slot;                 /* 传指针 */
                argt[i] = ptr_to(pt);
            } else {
                Type *it = abi_c_type(pt);
                char *ct = tmp();
                emit("  %s = load %s, ptr %s", ct, ir_type(it), slot);
                args[i] = ct;                   /* 传整数 */
                argt[i] = it;
            }
        }
    }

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
    if (n->fn->is_c_abi && n->fn->ret->kind == TY_STRUCT) {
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
        emit("  %s = and i32 %s, 255", m, t);
        t = m;
    }
    rv  = t;   /* 掩码之后重新取 */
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
        /* extern "C":签名里的结构体已经按 C ABI 降级(小结构体变整数) */
        bool sret = f->is_c_abi && abi_c_by_ref(f->ret);
        fprintf(out, "declare %s @%s(%s",
                sret ? "void" : ir_type(f->is_c_abi ? abi_c_type(f->ret) : f->ret),
                f->ir_name, sret ? "ptr" : "");
        for (int i = 0; i < f->nparams; i++) {
            if (i || sret) fprintf(out, ", ");
            fprintf(out, "%s", ir_type(f->is_c_abi ? abi_c_type(f->params[i]) : f->params[i]));
        }
        if (f->variadic) fprintf(out, "%s...", (f->nparams || sret) ? ", " : "");
        fprintf(out, ")\n");
        return;
    }

        /* 和 C 的 static 同一个意思:不让链接器看到这个符号(STB_LOCAL) */
    bool hidden = !f->is_public && !f->is_extern && !f->is_method &&
                  strcmp(f->name, "main") != 0;
    fprintf(out, "define %s%s @%s(", hidden ? "internal " : "", ir_type(f->ret), f->ir_name);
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
        if (!l->is_static) emit("  %s = alloca %s", l->ir, ir_type(l->ty));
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

    size_t total = 0;
    char **parts = xmalloc(sizeof(char *) * (size_t)n);
    for (int i = 0; i < n; i++) {
        parts[i] = no_pp ? read_entire(names[i], NULL) : preprocess(names[i]);
        total += strlen(parts[i]);
    }
    char *all = xmalloc(total + 4096);
    all[0] = 0;
    for (int i = 0; i < n; i++) strcat(all, parts[i]);
    return all;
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
        if (t->fields.size() == 0) {
            fprintf(out, "%%%s = type { i8 }\n", t->name);
            continue;
        }
        fprintf(out, "%%%s = type { ", t->name);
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
            fprintf(out, "@%s = %s global %s [%s]\n", g_global_defs[i].name,
                    g_global_defs[i].is_public ? "external" : "internal",
                    ir_type(g_global_defs[i].ty), iv.c_str());
        } else if (g_global_defs[i].ty->kind == TY_STRUCT) {
            fprintf(out, "@%s = %s global %s zeroinitializer\n", g_global_defs[i].name,
                    g_global_defs[i].is_public ? "external" : "internal",
                    ir_type(g_global_defs[i].ty));
        } else {
            fprintf(out, "@%s = %s global %s %lld\n", g_global_defs[i].name,
                    g_global_defs[i].is_public ? "external" : "internal",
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
            char *fn = sym3(g->type, g->iface, it->imeths[i].name);
            if (!find_func(fn)) die("impl %s for %s is missing method %s", g->iface, g->type, it->imeths[i].name);
            fprintf(out, "%sptr @%s", i ? ", " : "", fn);
        }
        fprintf(out, "]\n");
    fprintf(out, "define %%%s @%s(ptr %%p) {\n", g->iface, fmt("%s_as_%s", g->type, g->iface));
        fprintf(out, "  %%s0 = insertvalue %%%s poison, ptr %%p, 0\n", g->iface);
        fprintf(out, "  %%vt = getelementptr [%d x ptr], ptr @%s, i64 0, i64 0\n", it->imeths.size(),
                g->vtbl_name);
        fprintf(out, "  %%s1 = insertvalue %%%s %%s0, ptr %%vt, 1\n", g->iface);
        fprintf(out, "  ret %%%s %%s1\n}\n", g->iface);
    }
    fprintf(out, "\n");

    for (Func *f = g_funcs; f; f = f->next) emit_func(f);
}
