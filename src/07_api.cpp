/*
 * 07_api.cpp —— 用 LLVM C++ API 生成 IR(替代文本拼接)
 *
 * 和 05_gen.cpp 的关系:
 *   05_gen.cpp  emit_program_text()  一个 printf 写一段文本
 *   07_api.cpp  emit_program_api()   构建 llvm::Module,最后 print 出来
 *
 * 两者共享同一棵 AST(04_parse 产出),所以可以并存、逐函数迁移。
 * 只有定义了 CLASP_API 时才编译本文件。
 */
#ifdef CLASP_API


#include <map>
#include <string>
#include <vector>

/* ---- 整个程序共享的 LLVM 状态 ---- */
static std::unique_ptr<llvm::LLVMContext> g_ctx;
static std::unique_ptr<llvm::Module>      g_mod;
static llvm::IRBuilder<>                 *g_b;
static std::map<const Type *, llvm::Type *> g_tymap;
static std::map<const Func *, llvm::Function *> g_fnmap;
static std::map<const Local *, llvm::AllocaInst *> g_localmap;
static llvm::Function *g_curllvm;
static llvm::Value    *g_retval;

/* ---- 我们的 Type -> llvm::Type ---- */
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
    case TY_ARRAY:
        r = llvm::ArrayType::get(api_type(t->base), (uint64_t)t->alen);
        break;
    case TY_STRUCT: {
        std::vector<llvm::Type *> fs;
        for (size_t i = 0; i < t->fields.size(); i++) fs.push_back(api_type(t->fields[i].ty));
        r = llvm::StructType::create(*g_ctx, fs, t->name);
        break;
    }
    case TY_FUNC:
        r = llvm::PointerType::get(*g_ctx, 0);
        break;
    default:
        r = llvm::Type::getInt32Ty(*g_ctx);
        break;
    }
    g_tymap[t] = r;
    return r;
}

/* ---- 表达式:先只做 API 后端跑通所需的最小子集 ---- */
static llvm::Value *api_expr(Node *n)
{
    switch (n->kind) {
    case ND_NUM:
        if (n->ty->kind == TY_F64) return llvm::ConstantFP::get(*g_ctx, llvm::APFloat((double)n->ival));
        if (n->ty->kind == TY_F32) return llvm::ConstantFP::get(*g_ctx, llvm::APFloat((float)n->ival));
        return llvm::ConstantInt::get(api_type(n->ty), (uint64_t)n->ival, true);

    case ND_VAR: {
        auto it = g_localmap.find(n->local);
        if (it == g_localmap.end()) die("api: variable not allocated: %s", n->name ? n->name : "?");
        return g_b->CreateLoad(api_type(n->ty), it->second, n->name ? n->name : "");
    }

    case ND_NEG: {
        llvm::Value *v = api_expr(n->lhs);
        if (v->getType()->isFloatingPointTy()) return g_b->CreateFNeg(v, "neg");
        return g_b->CreateSub(llvm::ConstantInt::get(v->getType(), 0), v, "neg");
    }

    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_MOD:
    case ND_AND: case ND_OR:  case ND_XOR: case ND_SHL: case ND_SHR: {
        llvm::Value *a = api_expr(n->lhs), *b = api_expr(n->rhs);
        bool fp = a->getType()->isFloatingPointTy();
        bool un = type_is_unsigned(n->ty);
        switch (n->kind) {
        case ND_ADD: return g_b->CreateAdd(a, b, "add");
        case ND_SUB: return g_b->CreateSub(a, b, "sub");
        case ND_MUL: return g_b->CreateMul(a, b, "mul");
        case ND_DIV: return fp ? g_b->CreateFDiv(a, b, "div")
                               : (un ? g_b->CreateUDiv(a, b, "div") : g_b->CreateSDiv(a, b, "div"));
        case ND_MOD: return un ? g_b->CreateURem(a, b, "mod") : g_b->CreateSRem(a, b, "mod");
        case ND_AND: return g_b->CreateAnd(a, b, "and");
        case ND_OR:  return g_b->CreateOr(a, b, "or");
        case ND_XOR: return g_b->CreateXor(a, b, "xor");
        case ND_SHL: return g_b->CreateShl(a, b, "shl");
        default:     return un ? g_b->CreateLShr(a, b, "shr") : g_b->CreateAShr(a, b, "shr");
        }
    }

    case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE: {
        llvm::Value *a = api_expr(n->lhs), *b = api_expr(n->rhs);
        bool fp = a->getType()->isFloatingPointTy();
        bool un = type_is_unsigned(n->lhs->ty);
        llvm::Value *c;
        switch (n->kind) {
        case ND_EQ: c = fp ? g_b->CreateFCmpOEQ(a, b) : g_b->CreateICmpEQ(a, b); break;
        case ND_NE: c = fp ? g_b->CreateFCmpONE(a, b) : g_b->CreateICmpNE(a, b); break;
        case ND_LT: c = fp ? g_b->CreateFCmpOLT(a, b) : (un ? g_b->CreateICmpULT(a, b) : g_b->CreateICmpSLT(a, b)); break;
        case ND_LE: c = fp ? g_b->CreateFCmpOLE(a, b) : (un ? g_b->CreateICmpULE(a, b) : g_b->CreateICmpSLE(a, b)); break;
        case ND_GT: c = fp ? g_b->CreateFCmpOGT(a, b) : (un ? g_b->CreateICmpUGT(a, b) : g_b->CreateICmpSGT(a, b)); break;
        default:    c = fp ? g_b->CreateFCmpOGE(a, b) : (un ? g_b->CreateICmpUGE(a, b) : g_b->CreateICmpSGE(a, b)); break;
        }
        /* 我们的 bool 是 i32,统一拓宽 */
        return g_b->CreateZExt(c, g_b->getInt32Ty(), "bool");
    }

    case ND_ASSIGN: {
        auto it = g_localmap.find(n->lhs->local);
        if (it == g_localmap.end()) die("api: assign to unknown variable");
        llvm::Value *v = api_expr(n->rhs);
        g_b->CreateStore(v, it->second);
        return v;
    }

    case ND_DECL: {
        if (n->rhs) {
            llvm::Value *v = api_expr(n->rhs);
            auto it = g_localmap.find(n->local);
            if (it != g_localmap.end()) g_b->CreateStore(v, it->second);
            return v;
        }
        return nullptr;
    }

    case ND_CAST: {
        llvm::Value *v = api_expr(n->lhs);
        llvm::Type *to  = api_type(n->ty);
        if (v->getType() == to) return v;
        return g_b->CreateIntCast(v, to, !type_is_unsigned(n->lhs->ty), "cast");
    }

    default:
        die("api backend: expression kind %d not implemented yet", n->kind);
        return nullptr;
    }
}

/* ---- 语句 ---- */
static void api_stmt(Node *n)
{
    if (!n) return;
    switch (n->kind) {
    case ND_BLOCK:
        for (NodeList *l = n->list; l; l = l->next) api_stmt(l->node);
        return;

    case ND_EXPR:
        api_expr(n->lhs);
        return;

    /* 声明和赋值在语句位置也要能出现 */
    case ND_DECL:
    case ND_ASSIGN:
        api_expr(n);
        return;

    case ND_RETURN:
        g_b->CreateRet(n->lhs ? api_expr(n->lhs) : nullptr);
        return;

    case ND_IF: {
        llvm::Value *c = api_expr(n->cond);
        llvm::Value *cond = g_b->CreateICmpNE(c, llvm::ConstantInt::get(c->getType(), 0), "ifcond");
        llvm::Function *f = g_curllvm;
        auto *thenBB = llvm::BasicBlock::Create(*g_ctx, "if.then", f);
        auto *elseBB = n->els ? llvm::BasicBlock::Create(*g_ctx, "if.else", f) : nullptr;
        auto *endBB  = llvm::BasicBlock::Create(*g_ctx, "if.end", f);
        g_b->CreateCondBr(cond, thenBB, elseBB ? elseBB : endBB);
        g_b->SetInsertPoint(thenBB);
        api_stmt(n->then);
        if (!g_b->GetInsertBlock()->getTerminator()) g_b->CreateBr(endBB);
        if (elseBB) {
            g_b->SetInsertPoint(elseBB);
            api_stmt(n->els);
            if (!g_b->GetInsertBlock()->getTerminator()) g_b->CreateBr(endBB);
        }
        g_b->SetInsertPoint(endBB);
        return;
    }

    case ND_WHILE: {
        llvm::Function *f = g_curllvm;
        auto *condBB = llvm::BasicBlock::Create(*g_ctx, "while.cond", f);
        auto *bodyBB = llvm::BasicBlock::Create(*g_ctx, "while.body", f);
        auto *endBB  = llvm::BasicBlock::Create(*g_ctx, "while.end", f);
        g_b->CreateBr(condBB);
        g_b->SetInsertPoint(condBB);
        llvm::Value *c = api_expr(n->cond);
        g_b->CreateCondBr(g_b->CreateICmpNE(c, llvm::ConstantInt::get(c->getType(), 0)), bodyBB, endBB);
        g_b->SetInsertPoint(bodyBB);
        api_stmt(n->then);
        if (!g_b->GetInsertBlock()->getTerminator()) g_b->CreateBr(condBB);
        g_b->SetInsertPoint(endBB);
        return;
    }

    default:
        die("api backend: statement kind %d not implemented yet", n->kind);
    }
}

/* ---- 一个函数的 IR ---- */
static void api_func(Func *f)
{
    if (!f->body) return;

    std::vector<llvm::Type *> pt;
    for (int i = 0; i < f->nparams; i++) pt.push_back(api_type(f->params[i]));
    auto *ft = llvm::FunctionType::get(api_type(f->ret), pt, f->variadic);
    auto *fn = llvm::Function::Create(ft, llvm::Function::ExternalLinkage, f->ir_name, g_mod.get());
    g_fnmap[f] = fn;
    g_curllvm  = fn;

    auto *bb = llvm::BasicBlock::Create(*g_ctx, "entry", fn);
    g_b->SetInsertPoint(bb);

    /* 参数落到 alloca,后面按变量用 */
    auto argit = fn->arg_begin();
    for (int i = 0; i < f->nparams; i++, ++argit) {
        auto *slot = g_b->CreateAlloca(api_type(f->params[i]), nullptr, f->param_names[i]);
        g_b->CreateStore(&*argit, slot);
        for (Local *l = f->locals; l; l = l->next)
            if (l->name && f->param_names[i] && strcmp(l->name, f->param_names[i]) == 0)
                g_localmap[l] = slot;
    }

    /* 剩下的局部变量(不是参数的) */
    for (Local *l = f->locals; l; l = l->next) {
        if (!l->name || g_localmap.count(l)) continue;
        g_localmap[l] = g_b->CreateAlloca(api_type(l->ty), nullptr, l->name);
    }

    api_stmt(f->body);
    if (!g_b->GetInsertBlock()->getTerminator()) {
        if (f->ret->kind == TY_VOID) g_b->CreateRetVoid();
        else g_b->CreateRet(llvm::Constant::getNullValue(api_type(f->ret)));
    }
}

/* ---- 驱动:建模块、生成所有函数、验证、写文件 ---- */
static void emit_program_api(void)
{
    g_ctx = std::make_unique<llvm::LLVMContext>();
    g_mod = std::make_unique<llvm::Module>("clasp", *g_ctx);
    g_mod->setTargetTriple(llvm::Triple("x86_64-pc-windows-msvc"));
    g_b = new llvm::IRBuilder<>(*g_ctx);

    for (Func *f = g_funcs; f; f = f->next) api_func(f);

    std::string err;
    llvm::raw_string_ostream os(err);
    if (llvm::verifyModule(*g_mod, &os)) {
        fprintf(stderr, "clasp: generated IR is invalid:\n%s\n", os.str().c_str());
        exit(2);
    }

    std::string text;
    llvm::raw_string_ostream ts(text);
    g_mod->print(ts, nullptr);
    ts.flush();
    fputs(text.c_str(), out);
}

#endif /* CLASP_API */
