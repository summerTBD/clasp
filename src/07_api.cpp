/*
 * 07_api.cpp —— AST -> CIR -> LLVM IR
 *
 * 这一层只做"翻译",不做优化。CIR 的定义在 08_cir.cpp。
 * 只有定义了 CLASP_API 时才编译本文件。
 */
#ifdef CLASP_API

#include <map>
#include <string>
#include <vector>

/* ========================================================================
 * 第一段:AST -> CIR
 * ===================================================================== */

struct CirCtx {
    CirFunc *f;
    CirBlock *b;                                  /* 当前块 */
    std::map<const Local *, CirSlot> slots;       /* 源码变量 -> 槽 */
};

static CirVal cir_expr(CirCtx &c, Node *n);

static CirVal cir_num(CirCtx &c, long long v, Type *t)
{
    CirVal d = cir_newval(*c.f, t);
    CirInstr &in = cir_emit(*c.b, CI_CONST);
    in.dst = d;
    in.imm = v;
    return d;
}

static CirVal cir_expr(CirCtx &c, Node *n)
{
    switch (n->kind) {
    case ND_NUM:
        return cir_num(c, n->ival, n->ty);

    case ND_VAR: {
        auto it = c.slots.find(n->local);
        /* 全局变量(顶层声明):第一次用到时登记成全局槽 */
        if (it == c.slots.end()) {
            CirSlot g = cir_newslot(*c.f, n->ty, n->name);
            g.is_global = true;
            c.f->slots.push_back(g);
            c.slots[n->local] = g;
            it = c.slots.find(n->local);
        }
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_LOAD);
        in.dst  = d;
        in.slot = it->second;
        return d;
    }

    case ND_ASSIGN: {
        CirVal v = cir_expr(c, n->rhs);
        auto it = c.slots.find(n->lhs->local);
        /* 全局变量还没被读到过:这里补登记 */
        if (it == c.slots.end()) {
            CirSlot g = cir_newslot(*c.f, n->lhs->ty, n->lhs->name);
            g.is_global = true;
            c.f->slots.push_back(g);
            c.slots[n->lhs->local] = g;
            it = c.slots.find(n->lhs->local);
        }
        CirInstr &in = cir_emit(*c.b, CI_STORE);
        in.slot = it->second;
        in.a    = v;
        return v;
    }

    /* ref(x):变量直接给出它的槽地址(负 id),全局变量也一样 */
    case ND_ADDR: {
        if (n->lhs && n->lhs->kind == ND_VAR) {
            auto it = c.slots.find(n->lhs->local);
            if (it != c.slots.end()) return CirVal{-it->second.id, ptr_to(it->second.ty)};
        }
        return cir_expr(c, n->lhs);   /* 已经是指针就原样返回 */
    }

    /* deref(p):p 本身就是地址,直接当值用 */
    case ND_DEREF:
        return cir_expr(c, n->lhs);

    /* p.x:先拿到 p 的地址,再按字段号取 */
    case ND_MEMBER: {
        CirVal base;
        if (n->lhs->ty->kind == TY_PTR) {
            base = cir_expr(c, n->lhs);          /* 已经是指针 */
        } else if (n->lhs->kind == ND_VAR) {
            auto it = c.slots.find(n->lhs->local);
            if (it == c.slots.end()) die("cir: member of unknown variable");
            base = CirVal{-it->second.id, ptr_to(it->second.ty)};
        } else {
            die("cir: member base not supported");
        }

        CirVal d = cir_newval(*c.f, ptr_to(n->ty));
        CirInstr &g = cir_emit(*c.b, CI_GEP);
        g.dst   = d;
        g.a     = base;
        g.index = n->field;

        CirVal v = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_LOAD);
        in.dst = v;
        in.a   = d;
        return v;
    }

    /* a[i] */
    case ND_INDEX: {
        CirVal base = cir_expr(c, n->lhs);
        CirVal idx  = cir_expr(c, n->rhs);

        CirVal d = cir_newval(*c.f, ptr_to(n->ty));
        CirInstr &g = cir_emit(*c.b, CI_GEP);
        g.dst   = d;
        g.a     = base;
        g.b     = idx;
        g.index = -2;                 /* 动态下标 */

        CirVal v = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_LOAD);
        in.dst = v;
        in.a   = d;
        return v;
    }

    /* (T)x */
    case ND_CAST: {
        CirVal a = cir_expr(c, n->lhs);
        Type *from = n->lhs->ty, *to = n->ty;
        CirVal d = cir_newval(*c.f, to);
        CirInstr &in = cir_emit(*c.b, CI_CAST);
        in.dst = d;
        in.a   = a;
        bool ff = from->kind == TY_F32 || from->kind == TY_F64;
        bool tf = to->kind == TY_F32 || to->kind == TY_F64;
        bool fp = from->kind == TY_PTR, tp = to->kind == TY_PTR;
        if (ff && tf)              in.cast = (from->size < to->size) ? CV_FPEXT : CV_FPTRUNC;
        else if (ff && !tf)        in.cast = CV_FPTOSI;
        else if (!ff && tf)        in.cast = CV_SITOFp;
        else if (fp && !tp)        in.cast = CV_PTRTOINT;
        else if (!fp && tp)        in.cast = CV_INTTOPTR;
        else if (from->size > to->size) in.cast = CV_TRUNC;
        else if (from->size < to->size)
            in.cast = type_is_unsigned(from) ? CV_ZEXT : CV_SEXT;
        else in.cast = CV_BITCAST;
        return d;
    }

    /* 短路求值:&& / || 按需算右边。结果放临时槽(没有 phi),两边各写 0/1 再 load。 */
    case ND_LAND:
    case ND_LOR: {
        bool isAnd = n->kind == ND_LAND;
        size_t idx = c.f->blocks.size();
        std::string rhsL   = std::string("logic.rhs")   + std::to_string(idx);
        std::string trueL  = std::string("logic.true")  + std::to_string(idx);
        std::string falseL = std::string("logic.false") + std::to_string(idx);
        std::string endL   = std::string("logic.end")   + std::to_string(idx);

        CirSlot res = cir_newslot(*c.f, &ty_i32, "logic");
        c.f->slots.push_back(res);

        CirVal a = cir_expr(c, n->lhs);
        c.b->term    = CirBlock::T_BRANCH;
        c.b->cond    = a;
        c.b->iftrue  = isAnd ? rhsL : trueL;
        c.b->iffalse = isAnd ? falseL : rhsL;

        CirBlock rb; rb.label = rhsL; c.f->blocks.push_back(rb);
        c.b = &c.f->blocks.back();
        CirVal b = cir_expr(c, n->rhs);
        c.b->term    = CirBlock::T_BRANCH;
        c.b->cond    = b;
        c.b->iftrue  = trueL;
        c.b->iffalse = falseL;

        CirBlock tb; tb.label = trueL; c.f->blocks.push_back(tb);
        c.b = &c.f->blocks.back();
        {
            CirVal one = cir_num(c, 1, &ty_i32);
            CirInstr &st = cir_emit(*c.b, CI_STORE);
            st.slot = res;
            st.a    = one;
        }
        c.b->term = CirBlock::T_JUMP;
        c.b->target = endL;

        CirBlock fb; fb.label = falseL; c.f->blocks.push_back(fb);
        c.b = &c.f->blocks.back();
        {
            CirVal zero = cir_num(c, 0, &ty_i32);
            CirInstr &st = cir_emit(*c.b, CI_STORE);
            st.slot = res;
            st.a    = zero;
        }
        c.b->term = CirBlock::T_JUMP;
        c.b->target = endL;

        CirBlock eb; eb.label = endL; c.f->blocks.push_back(eb);
        c.b = &c.f->blocks.back();
        CirVal v = cir_newval(*c.f, &ty_i32);
        CirInstr &ld = cir_emit(*c.b, CI_LOAD);
        ld.dst  = v;
        ld.slot = res;
        return v;
    }

    case ND_DECL: {
        Type *t = n->ty;
        CirSlot s = cir_newslot(*c.f, t, n->name);
        c.slots[n->local] = s;
        if (n->rhs) {
            CirVal v = cir_expr(c, n->rhs);
            CirInstr &in = cir_emit(*c.b, CI_STORE);
            in.slot = s;
            in.a    = v;
            return v;
        }
        return cir_num(c, 0, t);
    }

    case ND_NEG: {
        CirVal z = cir_num(c, 0, n->ty);
        CirVal a = cir_expr(c, n->lhs);
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_BINOP);
        in.dst = d; in.a = z; in.b = a; in.bop = ND_SUB;
        return d;
    }

    /* 字符串常量:进全局池,得到一个 i8* */
    case ND_STR: {
        CirVal d = cir_newval(*c.f, ptr_to(&ty_i8));
        CirInstr &in = cir_emit(*c.b, CI_MOVE);
        in.dst   = d;
        in.strid = cir_string_id(n->str);
        return d;
    }

    /* 函数调用:先解析实参,再发射 call(否则 CirInstr 引用会失效) */
    case ND_CALL: {
        std::vector<CirVal> argv;
        int ai = 0;
        for (NodeList *l = n->args; l; l = l->next, ai++) {
            CirVal v = cir_expr(c, l->node);
            /* 实参类型和形参不一致 -> 插一次转换(缺失就会产生非法 IR) */
            Type *want = (n->fn && ai < n->fn->nparams) ? n->fn->params[ai] : nullptr;
            if (want && want != l->node->ty) {
                bool wf = want->kind == TY_F32 || want->kind == TY_F64;
                bool af = l->node->ty->kind == TY_F32 || l->node->ty->kind == TY_F64;
                bool wp = want->kind == TY_PTR, ap = l->node->ty->kind == TY_PTR;
                int  kind = -1;
                if (wf && af)                    kind = (want->size >= l->node->ty->size) ? CV_FPEXT : CV_FPTRUNC;
                else if (af && !wf)              kind = CV_FPTOSI;
                else if (!af && wf)              kind = CV_SITOFp;
                else if (ap && !wp)              kind = CV_PTRTOINT;
                else if (!ap && wp)              kind = CV_INTTOPTR;
                else if (wp && wp)               kind = -1;   /* 指针互转,IR 里不用指令 */
                else if (want->size < l->node->ty->size) kind = CV_TRUNC;
                else if (want->size > l->node->ty->size)
                    kind = type_is_unsigned(l->node->ty) ? CV_ZEXT : CV_SEXT;
                else                             kind = CV_BITCAST;
                if (kind >= 0 && want->kind != TY_STRUCT) {
                    CirVal d2 = cir_newval(*c.f, want);
                    CirInstr &cv = cir_emit(*c.b, CI_CAST);
                    cv.dst  = d2;
                    cv.a    = v;
                    cv.cast = kind;
                    v = d2;
                }
            }
            argv.push_back(v);
        }

        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_CALL);
        in.dst        = d;
        in.callee     = n->fn ? n->fn->ir_name : n->name;
        in.callee_ret = n->ty;
        in.args       = argv;

        /* 声明的形参类型(变参函数必须按这个建声明,不能按实参) */
        if (n->fn) {
            in.callee_variadic = n->fn->variadic;
            for (int k = 0; k < n->fn->nparams; k++) in.callee_params.push_back(n->fn->params[k]);
        }
        return d;
    }

    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_MOD:
    case ND_AND: case ND_OR:  case ND_XOR: case ND_SHL: case ND_SHR: {
        CirVal a = cir_expr(c, n->lhs);
        CirVal b = cir_expr(c, n->rhs);
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_BINOP);
        in.dst = d; in.a = a; in.b = b; in.bop = n->kind;
        return d;
    }

    case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE: {
        CirVal a = cir_expr(c, n->lhs);
        CirVal b = cir_expr(c, n->rhs);
        CirVal d = cir_newval(*c.f, &ty_i32);
        CirInstr &in = cir_emit(*c.b, CI_CMP);
        in.dst = d; in.a = a; in.b = b; in.bop = n->kind;
        return d;
    }

    default:
        die("cir: expression kind %d not implemented yet", n->kind);
        return CirVal{0, nullptr};
    }
}

static void cir_stmt(CirCtx &c, Node *n);

static void cir_stmt(CirCtx &c, Node *n)
{
    if (!n) return;
    switch (n->kind) {
    case ND_BLOCK:
        for (NodeList *l = n->list; l; l = l->next) cir_stmt(c, l->node);
        return;

    case ND_EXPR:
        if (n->lhs) cir_expr(c, n->lhs);
        return;

    case ND_DECL:
    case ND_ASSIGN:
        cir_expr(c, n);
        return;

    case ND_RETURN: {
        CirVal v{0, nullptr};
        if (n->lhs) v = cir_expr(c, n->lhs);
        if (n->lhs) { c.b->term = CirBlock::T_RET;    c.b->retv = v; }
        else        { c.b->term = CirBlock::T_RET_VOID; }
        /* 后续语句放进一个不可达块,保证每块只有一个终结 */
        CirBlock nb;
        nb.label = "dead" + std::to_string(c.f->blocks.size());
        nb.dead  = true;
        c.f->blocks.push_back(nb);
        c.b = &c.f->blocks.back();
        return;
    }

    case ND_IF: {
        CirVal cond = cir_expr(c, n->cond);
        size_t idx = c.f->blocks.size();
        std::string thenL = "if.then" + std::to_string(idx);
        std::string elseL = "if.else" + std::to_string(idx);
        std::string endL  = "if.end"  + std::to_string(idx);

        c.b->term     = CirBlock::T_BRANCH;
        c.b->cond     = cond;
        c.b->iftrue   = thenL;
        c.b->iffalse  = n->els ? elseL : endL;

        CirBlock tb; tb.label = thenL; c.f->blocks.push_back(tb);
        c.b = &c.f->blocks.back();
        cir_stmt(c, n->then);
        bool thenFalls = c.b->term == CirBlock::T_NONE;
        if (thenFalls) { c.b->term = CirBlock::T_JUMP; c.b->target = endL; }

        if (n->els) {
            CirBlock eb; eb.label = elseL; c.f->blocks.push_back(eb);
            c.b = &c.f->blocks.back();
            cir_stmt(c, n->els);
            if (c.b->term == CirBlock::T_NONE) { c.b->term = CirBlock::T_JUMP; c.b->target = endL; }
        }

        CirBlock xb; xb.label = endL; c.f->blocks.push_back(xb);
        c.b = &c.f->blocks.back();
        return;
    }

    case ND_WHILE: {
        size_t idx = c.f->blocks.size();
        std::string condL = "while.cond" + std::to_string(idx);
        std::string bodyL = "while.body" + std::to_string(idx);
        std::string endL  = "while.end"  + std::to_string(idx);

        c.b->term   = CirBlock::T_JUMP;
        c.b->target = condL;

        CirBlock cb; cb.label = condL; c.f->blocks.push_back(cb);
        c.b = &c.f->blocks.back();
        CirVal cond = cir_expr(c, n->cond);
        c.b->term    = CirBlock::T_BRANCH;
        c.b->cond    = cond;
        c.b->iftrue  = bodyL;
        c.b->iffalse = endL;

        CirBlock bb; bb.label = bodyL; c.f->blocks.push_back(bb);
        c.b = &c.f->blocks.back();
        cir_stmt(c, n->then);
        if (c.b->term == CirBlock::T_NONE) { c.b->term = CirBlock::T_JUMP; c.b->target = condL; }

        CirBlock xb; xb.label = endL; c.f->blocks.push_back(xb);
        c.b = &c.f->blocks.back();
        return;
    }

    default:
        die("cir: statement kind %d not implemented yet", n->kind);
    }
}

static CirFunc *cir_build(Func *f)
{
    if (!f->body) return nullptr;

    g_cir.funcs.push_back(CirFunc{});
    CirFunc &cf = g_cir.funcs.back();
    cf.name    = f->name;
    cf.ir_name = f->ir_name;
    cf.ret     = f->ret;
    cf.is_c_abi = f->is_c_abi;

    CirBlock entry;
    entry.label = "entry";
    cf.blocks.push_back(entry);
    /* 块用 &back() 取指针,后面 push_back 会让它失效 —— 预留容量兜住 */
    cf.blocks.reserve(512);

    CirCtx c;
    c.f = &cf;
    c.b = &cf.blocks[0];

    /* 参数 -> 槽 */
    for (int i = 0; i < f->nparams; i++) {
        CirSlot s = cir_newslot(cf, f->params[i], f->param_names ? f->param_names[i] : "p");
        cf.params.push_back(s);
        cf.slots.push_back(s);
    }
    int pi = 0;
    for (Local *l = f->locals; l; l = l->next) {
        if (!l->name) continue;
        bool is_param = false;
        for (int i = 0; i < f->nparams; i++)
            if (f->param_names && strcmp(l->name, f->param_names[i]) == 0) is_param = true;
        if (is_param) {
            if (pi < (int)cf.params.size()) c.slots[l] = cf.params[pi++];
        } else {
            CirSlot ls = cir_newslot(cf, l->ty, l->name);
            cf.slots.push_back(ls);
            c.slots[l] = ls;
        }
    }

    cir_stmt(c, f->body);

    if (c.b->term == CirBlock::T_NONE) {
        if (f->ret->kind == TY_VOID) c.b->term = CirBlock::T_RET_VOID;
        else {
            CirVal z = cir_num(c, 0, f->ret);
            c.b->term = CirBlock::T_RET;
            c.b->retv = z;
        }
    }
    return &g_cir.funcs.back();
}

/* ========================================================================
 * 第二段:CIR -> LLVM IR
 * ===================================================================== */

static std::unique_ptr<llvm::LLVMContext> g_ctx;
static std::unique_ptr<llvm::Module>      g_mod;
static llvm::IRBuilder<>                 *g_b;
static std::map<const Type *, llvm::Type *> g_tymap;
static std::map<const Func *, llvm::Function *> g_fnmap;

static llvm::Type *api_type(Type *t)
{
    if (!t) return llvm::Type::getVoidTy(*g_ctx);
    auto it = g_tymap.find(t);
    if (it != g_tymap.end()) return it->second;

    llvm::Type *r = nullptr;
    switch (t->kind) {
    case TY_VOID: r = llvm::Type::getVoidTy(*g_ctx); break;
    case TY_I8:   r = llvm::Type::getInt8Ty(*g_ctx);  break;
    case TY_I16:  r = llvm::Type::getInt16Ty(*g_ctx); break;
    case TY_I32:  r = llvm::Type::getInt32Ty(*g_ctx); break;
    case TY_I64:  r = llvm::Type::getInt64Ty(*g_ctx); break;
    case TY_F32:  r = llvm::Type::getFloatTy(*g_ctx);  break;
    case TY_F64:  r = llvm::Type::getDoubleTy(*g_ctx); break;
    case TY_PTR:  r = llvm::PointerType::get(*g_ctx, 0); break;
    case TY_ARRAY: r = llvm::ArrayType::get(api_type(t->base), (uint64_t)t->alen); break;
    case TY_STRUCT: {
        std::vector<llvm::Type *> fs;
        for (size_t i = 0; i < t->fields.size(); i++) fs.push_back(api_type(t->fields[i].ty));
        r = llvm::StructType::create(*g_ctx, fs, t->name);
        break;
    }
    default: r = llvm::PointerType::get(*g_ctx, 0); break;
    }
    g_tymap[t] = r;
    return r;
}

static void cir_lower(CirFunc &f, Func *src)
{
    std::vector<llvm::Type *> pt;
    for (size_t i = 0; i < f.params.size(); i++) pt.push_back(api_type(f.params[i].ty));
    auto *ftype = llvm::FunctionType::get(api_type(f.ret), pt, src ? src->variadic : false);
    /* 可能已有同名"声明"(之前某次调用先建了它),复用,不要再 Create */
    llvm::Function *fn = f.ir_name ? g_mod->getFunction(f.ir_name) : nullptr;
    if (fn) {
        if (fn->getFunctionType() != ftype)
            die("cir: %s declared with a different signature", f.ir_name);
    } else {
        fn = llvm::Function::Create(ftype, llvm::Function::ExternalLinkage, f.ir_name, g_mod.get());
    }
    if (src) g_fnmap[src] = fn;

    /* 所有块先建出来,便于前向引用 */
    std::map<std::string, llvm::BasicBlock *> bbs;
    for (size_t i = 0; i < f.blocks.size(); i++) {
        if (f.blocks[i].dead) continue;   /* 不可达块不建,否则没有终结指令 */
        bbs[f.blocks[i].label] = llvm::BasicBlock::Create(*g_ctx, f.blocks[i].label, fn);
    }

    /* 槽 -> alloca(放在 entry 最前面) */
    llvm::BasicBlock *entryBB = bbs[f.blocks[0].label];
    g_b->SetInsertPoint(entryBB);
    std::map<int, llvm::AllocaInst *> slotmap;
    for (size_t i = 0; i < f.blocks.size(); i++) {
        for (size_t j = 0; j < f.blocks[i].instrs.size(); j++) {
            const CirInstr &in = f.blocks[i].instrs[j];
            if (in.op == CI_LOAD || in.op == CI_STORE) {
                if (!slotmap.count(in.slot.id)) {
                    auto *a = g_b->CreateAlloca(api_type(in.slot.ty), nullptr,
                                                in.slot.name ? in.slot.name : "");
                    slotmap[in.slot.id] = a;
                }
            }
        }
    }
    /* 参数存进对应槽(参数槽 id 从 1 开始,和 cf.params 顺序一致) */
    {
        auto argit = fn->arg_begin();
        for (size_t i = 0; i < f.params.size(); i++, ++argit) {
            auto it = slotmap.find(f.params[i].id);
            if (it != slotmap.end()) g_b->CreateStore(&*argit, it->second);
        }
    }

    /* 值是"函数作用域":CIR 里定义支配使用,跨块引用合法。
     * 之前放在块里,跨块查不到就静默拿到 nullptr,CreateCall 直接崩。 */
    std::map<int, llvm::Value *> vals;
    auto getval = [&](CirVal v) -> llvm::Value * {
        /* 负 id = 槽的地址(ref(x) 的结果),直接查槽 */
        if (v.id < 0) {
            auto it3 = slotmap.find(-v.id);
            if (it3 == slotmap.end())
                die("cir: slot %d used but never allocated", -v.id);
            return it3->second;
        }
        auto it2 = vals.find(v.id);
        if (it2 == vals.end() || !it2->second)
            die("cir: %%t%d used but never defined", v.id);
        return it2->second;
    };

    /* 槽的 alloca:参数没有 CI_ALLOCA,所以这里惰性补上 */
    auto getslot = [&](CirSlot s) -> llvm::AllocaInst * {
        auto it2 = slotmap.find(s.id);
        if (it2 != slotmap.end()) return it2->second;
        llvm::BasicBlock *save = g_b->GetInsertBlock();
        g_b->SetInsertPoint(entryBB, entryBB->begin());
        /* 类型缺失(比如还没解析到)时兜底成 i32,不要生成 alloca void */
        llvm::Type *st = api_type(s.ty);
        if (!st || !st->isSized()) {
            fprintf(stderr, "clasp: warning: slot '%s' has no usable type, using i32\n",
                    s.name ? s.name : "?");
            st = g_b->getInt32Ty();
        }
        auto *a = g_b->CreateAlloca(st, nullptr, s.name ? s.name : "");
        slotmap[s.id] = a;
        g_b->SetInsertPoint(save);
        return a;
    };

    for (size_t bi = 0; bi < f.blocks.size(); bi++) {
        CirBlock &b = f.blocks[bi];
        if (b.dead) continue;
        llvm::BasicBlock *bb = bbs[b.label];
        g_b->SetInsertPoint(bb);

        for (size_t ii = 0; ii < b.instrs.size(); ii++) {
            CirInstr &in = b.instrs[ii];
            switch (in.op) {
            case CI_CONST:
                vals[in.dst.id] = llvm::ConstantInt::get(api_type(in.dst.ty), (uint64_t)in.imm, true);
                break;
            case CI_LOAD:
                vals[in.dst.id] = g_b->CreateLoad(api_type(in.dst.ty), getslot(in.slot),
                                                  in.slot.name ? in.slot.name : "");
                break;
            case CI_STORE:
                g_b->CreateStore(getval(in.a), getslot(in.slot));
                break;

            /* 字符串常量:变成一个全局常量,用它的指针 */
            case CI_MOVE:
                if (in.strid >= 0) {
                    llvm::GlobalVariable *gv = g_b->CreateGlobalString(
                        g_cir_strings[(size_t)in.strid].c_str(), "str");
                    vals[in.dst.id] = gv;
                } else {
                    vals[in.dst.id] = getval(in.a);
                }
                break;

            /* 函数调用:目标还没定义就按实参类型现造一个声明 */
            case CI_CALL: {
                std::vector<llvm::Value *> av;
                for (size_t k = 0; k < in.args.size(); k++) av.push_back(getval(in.args[k]));

                llvm::Function *callee = in.callee ? g_mod->getFunction(in.callee) : nullptr;
                if (!callee) {
                    std::vector<llvm::Type *> at;
                    if (!in.callee_params.empty()) {
                        /* 有声明:按声明的形参类型 + 变参标记 */
                        for (size_t k = 0; k < in.callee_params.size(); k++)
                            at.push_back(api_type(in.callee_params[k]));
                    } else {
                        for (size_t k = 0; k < av.size(); k++) at.push_back(av[k]->getType());
                    }
                    auto *ft = llvm::FunctionType::get(api_type(in.callee_ret), at,
                                                       in.callee_variadic);
                    callee = llvm::Function::Create(ft, llvm::Function::ExternalLinkage,
                                                    in.callee ? in.callee : "", g_mod.get());
                }
                llvm::Value *r = g_b->CreateCall(callee, av);
                if (in.dst.ty && in.dst.ty->kind != TY_VOID) vals[in.dst.id] = r;
                break;
            }
            case CI_BINOP: {
                llvm::Value *x = getval(in.a), *y = getval(in.b);
                llvm::Value *r = nullptr;
                bool un = type_is_unsigned(in.dst.ty);
                /* 浮点用 fadd/fsub/fmul/fdiv,整数才用 add/sub/mul/sdiv… */
                if (in.dst.ty->kind == TY_F32 || in.dst.ty->kind == TY_F64) {
                    switch (in.bop) {
                    case ND_ADD: r = g_b->CreateFAdd(x, y, "fadd"); break;
                    case ND_SUB: r = g_b->CreateFSub(x, y, "fsub"); break;
                    case ND_MUL: r = g_b->CreateFMul(x, y, "fmul"); break;
                    default:     r = g_b->CreateFDiv(x, y, "fdiv"); break;
                    }
                    vals[in.dst.id] = r;
                    break;
                }
                switch (in.bop) {
                case ND_ADD: r = g_b->CreateAdd(x, y, "add"); break;
                case ND_SUB: r = g_b->CreateSub(x, y, "sub"); break;
                case ND_MUL: r = g_b->CreateMul(x, y, "mul"); break;
                case ND_DIV: r = un ? g_b->CreateUDiv(x, y, "div") : g_b->CreateSDiv(x, y, "div"); break;
                case ND_MOD: r = un ? g_b->CreateURem(x, y, "mod") : g_b->CreateSRem(x, y, "mod"); break;
                case ND_AND: r = g_b->CreateAnd(x, y, "and"); break;
                case ND_OR:  r = g_b->CreateOr(x, y, "or"); break;
                case ND_XOR: r = g_b->CreateXor(x, y, "xor"); break;
                case ND_SHL: r = g_b->CreateShl(x, y, "shl"); break;
                default:     r = un ? g_b->CreateLShr(x, y, "shr") : g_b->CreateAShr(x, y, "shr"); break;
                }
                vals[in.dst.id] = r;
                break;
            }
            /* 成员/下标:一条 GEP */
            case CI_GEP: {
                llvm::Value *base = getval(in.a);
                llvm::Value *r = nullptr;
                if (in.index >= 0) {
                    Type *st = in.dst.ty->base;
                    r = g_b->CreateStructGEP(api_type(st), base, (unsigned)in.index, "member");
                } else {
                    llvm::Value *idx = getval(in.b);
                    if (!idx->getType()->isIntegerTy(64))
                        idx = g_b->CreateSExt(idx, g_b->getInt64Ty());
                    r = g_b->CreateGEP(api_type(in.dst.ty->base), base, idx, "index");
                }
                vals[in.dst.id] = r;
                break;
            }

            /* 类型转换 */
            case CI_CAST: {
                llvm::Value *x  = getval(in.a);
                llvm::Type  *to = api_type(in.dst.ty);
                llvm::Value *r  = nullptr;
                switch (in.cast) {
                case CV_TRUNC:    r = g_b->CreateTrunc(x, to); break;
                case CV_ZEXT:     r = g_b->CreateZExt(x, to); break;
                case CV_SEXT:     r = g_b->CreateSExt(x, to); break;
                case CV_BITCAST:  r = g_b->CreateBitCast(x, to); break;
                case CV_FPTOSI:   r = g_b->CreateFPToSI(x, to); break;
                case CV_SITOFp:   r = g_b->CreateSIToFP(x, to); break;
                case CV_PTRTOINT: r = g_b->CreatePtrToInt(x, to); break;
                case CV_INTTOPTR: r = g_b->CreateIntToPtr(x, to); break;
                case CV_FPTRUNC:  r = g_b->CreateFPTrunc(x, to); break;
                default:          r = g_b->CreateFPExt(x, to); break;
                }
                vals[in.dst.id] = r;
                break;
            }

            case CI_CMP: {
                llvm::Value *x = vals[in.a.id], *y = vals[in.b.id];
                bool un = type_is_unsigned(in.a.ty);
                llvm::Value *c = nullptr;
                switch (in.bop) {
                case ND_EQ: c = g_b->CreateICmpEQ(x, y); break;
                case ND_NE: c = g_b->CreateICmpNE(x, y); break;
                case ND_LT: c = un ? g_b->CreateICmpULT(x, y) : g_b->CreateICmpSLT(x, y); break;
                case ND_LE: c = un ? g_b->CreateICmpULE(x, y) : g_b->CreateICmpSLE(x, y); break;
                case ND_GT: c = un ? g_b->CreateICmpUGT(x, y) : g_b->CreateICmpSGT(x, y); break;
                default:    c = un ? g_b->CreateICmpUGE(x, y) : g_b->CreateICmpSGE(x, y); break;
                }
                vals[in.dst.id] = g_b->CreateZExt(c, g_b->getInt32Ty(), "bool");
                break;
            }
            default:
                die("cir: instruction %d not lowered yet", (int)in.op);
            }
        }

        switch (b.term) {
        case CirBlock::T_RET:
            g_b->CreateRet(vals[b.retv.id]);
            break;
        case CirBlock::T_RET_VOID:
            g_b->CreateRetVoid();
            break;
        case CirBlock::T_JUMP:
            g_b->CreateBr(bbs[b.target]);
            break;
        case CirBlock::T_BRANCH: {
            llvm::Value *c = vals[b.cond.id];
            llvm::Value *cc = g_b->CreateICmpNE(c, llvm::ConstantInt::get(c->getType(), 0), "ifcond");
            g_b->CreateCondBr(cc, bbs[b.iftrue], bbs[b.iffalse]);
            break;
        }
        default:
            break;
        }
    }
}

/* ========================================================================
 * 驱动:建 CIR -> 打印 -> 降级到 LLVM -> 验证 -> 写文件
 * ===================================================================== */

static void emit_program_api(void)
{
    g_cir.funcs.clear();

    /* 1) AST -> CIR */
    std::vector<std::pair<size_t, Func *>> order;   /* 存下标,不存指针 */
    for (Func *f = g_funcs; f; f = f->next) {
        if (!f->body) continue;
        CirFunc *cf = cir_build(f);
        if (cf) order.push_back({g_cir.funcs.size() - 1, f});
    }

    /* 2) 打印 CIR(给人看,失败也不影响) */
    {
        const char *dump = getenv("CLASP_DUMP_CIR");
        if (dump) {
            FILE *cir = fopen(dump, "wb");
            if (cir) { cir_print_into(cir, g_cir); fclose(cir); }
        }
    }

    /* 3) CIR -> LLVM */
    g_ctx = std::make_unique<llvm::LLVMContext>();
    g_mod = std::make_unique<llvm::Module>("clasp", *g_ctx);
    g_mod->setTargetTriple(llvm::Triple("x86_64-pc-windows-msvc"));
    g_b = new llvm::IRBuilder<>(*g_ctx);
    for (size_t i = 0; i < order.size(); i++) cir_lower(g_cir.funcs[order[i].first], order[i].second);

    /* 4) 验证 */
    std::string err;
    llvm::raw_string_ostream os(err);
    if (llvm::verifyModule(*g_mod, &os)) {
        fprintf(stderr, "clasp: generated IR is invalid:\n%s\n", os.str().c_str());
        exit(2);
    }

    /* 5) 写文件 */
    std::string text;
    llvm::raw_string_ostream ts(text);
    g_mod->print(ts, nullptr);
    ts.flush();
    fputs(text.c_str(), out);
}

#endif /* CLASP_API */
