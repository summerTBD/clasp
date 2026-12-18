/*
 * 09_mlir_poc.cpp —— CIR -> MLIR (LLVM dialect) 的最小 SIR POC
 *
 * 目的不是替换 07_api 的 LLVM lowering，而是验证：
 *   CIR 每一条指令的 id + file:line 能作为 MLIR Location
 *   带到 mlir-opt / mlir-translate 的诊断里。
 *
 * 已覆盖：i8/i16/i32/i64/f32/f64 类型、const/load/store/loadp/storep、
 *           整数与浮点运算/cmp、全部 cast、函数参数、标量 CALL/ICALL/FNADDR、
 *           NOT、数组/普通 struct GEP、alloca、memcpy/memset0、
 *           atomic load/store/rmw/cas、字符串常量、标量 static/global、
 *           局部槽 alloca、ret/jmp/cond_br。
 * 仍不支持：raw aggregate（union/packed/align override）、variadic/C-ABI 调用、
 *           非标量全局初始化。
 * 不支持的 op 会明确报错并让 CLASP_EMIT_MLIR 失败；默认不启用。
 */
#ifdef CLASP_API

static mlir::Type mlir_poc_ty(mlir::MLIRContext &ctx, Type *t)
{
    if (!t) return nullptr;
    switch (t->kind) {
    case TY_I8:  return mlir::IntegerType::get(&ctx, 8);
    case TY_I16: return mlir::IntegerType::get(&ctx, 16);
    case TY_I32: return mlir::IntegerType::get(&ctx, 32);
    case TY_I64: return mlir::IntegerType::get(&ctx, 64);
    case TY_RUNE: return mlir::IntegerType::get(&ctx, 32);
    case TY_F32: return mlir::Float32Type::get(&ctx);
    case TY_F64: return mlir::Float64Type::get(&ctx);
    case TY_PTR:
    case TY_FUNC: return mlir::LLVM::LLVMPointerType::get(&ctx);
    case TY_ARRAY: {
        mlir::Type elem = mlir_poc_ty(ctx, t->base);
        if (!elem) return nullptr;
        return mlir::LLVM::LLVMArrayType::get(&ctx, elem, (uint64_t)t->alen);
    }
    case TY_STRUCT: {
        if (type_is_raw_aggregate(t)) {
            llvm::SmallVector<mlir::Type, 2> raw;
            if (t->size <= 0) {
                raw.push_back(mlir::IntegerType::get(&ctx, 8));
            } else {
                int carrierBits = 0;
                if (t->align == 1) carrierBits = 8;
                else if (t->align == 2) carrierBits = 16;
                else if (t->align == 4) carrierBits = 32;
                else if (t->align == 8) carrierBits = 64;
                else if (t->align == 16) carrierBits = 128;
                if (carrierBits == 0) return nullptr;
                raw.push_back(mlir::IntegerType::get(&ctx, carrierBits));
                if (t->size > t->align)
                    raw.push_back(mlir::LLVM::LLVMArrayType::get(
                        &ctx, mlir::IntegerType::get(&ctx, 8),
                        (uint64_t)(t->size - t->align)));
            }
            return mlir::LLVM::LLVMStructType::getLiteral(&ctx, raw, false);
        }
        llvm::SmallVector<mlir::Type, 8> fields;
        for (Field &fld : t->fields) {
            mlir::Type ft = mlir_poc_ty(ctx, fld.ty);
            if (!ft) return nullptr;
            fields.push_back(ft);
        }
        if (fields.empty()) fields.push_back(mlir::IntegerType::get(&ctx, 8));
        return mlir::LLVM::LLVMStructType::getLiteral(&ctx, fields, false);
    }
    case TY_VOID: return mlir::LLVM::LLVMVoidType::get(&ctx);
    default: return nullptr;
    }
}

static mlir::Location mlir_poc_loc(mlir::MLIRContext &ctx, const CirInstr &in)
{
    /* MLIR 的 SourceMgr 诊断只显示文件:行，不会显示 NameLoc/FusedLoc 的名字。
     * 把 CIR id 放在文件名后缀里，诊断里就能同时看到：
     *   main.clsp#cir7:4:0
     * 列号固定为 0：当前只保证到"哪一行"。 */
    std::string file = in.loc_file ? in.loc_file : "?";
    if (in.id != 0) file += "#cir" + std::to_string(in.id);
    mlir::Location base = mlir::FileLineColLoc::get(
        mlir::StringAttr::get(&ctx, file),
        (unsigned)(in.loc_line > 0 ? in.loc_line : 0), 0);
    if (in.id == 0) return base;
    std::string name = "cir#" + std::to_string(in.id);
    return mlir::NameLoc::get(mlir::StringAttr::get(&ctx, name), base);
}

static mlir::Location mlir_poc_func_loc(mlir::MLIRContext &ctx, const CirFunc &f)
{
    return mlir::FileLineColLoc::get(
        mlir::StringAttr::get(&ctx, f.file ? f.file : "?"),
        (unsigned)(f.line > 0 ? f.line : 0), 0);
}

static bool mlir_poc_order(long long o, mlir::LLVM::AtomicOrdering &out)
{
    switch (o) {
    case 0: out = mlir::LLVM::AtomicOrdering::monotonic; return true;
    case 2: out = mlir::LLVM::AtomicOrdering::acquire; return true;
    case 3: out = mlir::LLVM::AtomicOrdering::release; return true;
    case 4: out = mlir::LLVM::AtomicOrdering::acq_rel; return true;
    case 5: out = mlir::LLVM::AtomicOrdering::seq_cst; return true;
    default: return false;
    }
}

static bool mlir_poc_plain_abi(Type *t)
{
    if (!t) return false;
    return t->kind != TY_STRUCT && t->kind != TY_ARRAY && t->kind != TY_VOID;
}

static bool mlir_poc_abi_by_ref(Type *t)
{
    return is_c_struct(t) && t->size != 1 && t->size != 2 &&
           t->size != 4 && t->size != 8;
}

static mlir::Type mlir_poc_abi_ty(mlir::MLIRContext &ctx, Type *t)
{
    if (!is_c_struct(t)) return mlir_poc_ty(ctx, t);
    switch (t->size) {
    case 1: return mlir::IntegerType::get(&ctx, 8);
    case 2: return mlir::IntegerType::get(&ctx, 16);
    case 4: return mlir::IntegerType::get(&ctx, 32);
    case 8: return mlir::IntegerType::get(&ctx, 64);
    default: return mlir::LLVM::LLVMPointerType::get(&ctx);
    }
}

static mlir::Value mlir_poc_alloca_entry(mlir::OpBuilder &b, mlir::MLIRContext &ctx,
                                         mlir::Block *entry, mlir::Location loc,
                                         mlir::Type ty, unsigned align)
{
    auto saved = b.saveInsertionPoint();
    b.setInsertionPointToStart(entry);
    auto one = mlir::LLVM::ConstantOp::create(
        b, loc, b.getI64Type(), (int64_t)1);
    auto a = mlir::LLVM::AllocaOp::create(
        b, loc, mlir::LLVM::LLVMPointerType::get(&ctx), ty,
        one.getResult(), align ? align : 1);
    b.restoreInsertionPoint(saved);
    return a.getResult();
}

static bool mlir_poc_emit(const char *path)
{
    bool trace = getenv("CLASP_MLIR_TRACE") != nullptr;
    mlir::MLIRContext ctx;
    ctx.getOrLoadDialect<mlir::LLVM::LLVMDialect>();
    mlir::OpBuilder builder(&ctx);

    auto module = mlir::ModuleOp::create(builder.getUnknownLoc());
    builder.setInsertionPointToEnd(module.getBody());

    /* CIR 的字符串常量池 -> 模块级 LLVM 全局字节数组。 */
    auto i8 = mlir::IntegerType::get(&ctx, 8);
    for (size_t si = 0; si < g_cir_strings.size(); si++) {
        const std::string &s = g_cir_strings[si];
        size_t len = s.size() + 1;   /* include trailing NUL */
        auto arrTy = mlir::LLVM::LLVMArrayType::get(&ctx, i8, (uint64_t)len);
        auto value = mlir::StringAttr::get(
            &ctx, llvm::StringRef(s.data(), len));
        std::string nm = "__clasp_str_" + std::to_string(si);
        mlir::LLVM::GlobalOp::create(
            builder, builder.getUnknownLoc(), arrTy, true,
            mlir::LLVM::Linkage::Internal, nm, value, (uint64_t)1);
    }

    /* static/global 槽 -> 模块级 LLVM 全局变量（当前支持标量整数/浮点）。 */
    std::map<std::string, bool> madeGlobals;
    for (CirFunc &f : g_cir.funcs) {
        if (trace) fprintf(stderr, "mlir-trace: func %s\n", f.name ? f.name : "?");
        for (CirSlot &s : f.slots) {
            if (!s.is_global) continue;
            const char *name = s.name ? s.name : "?";
            if (madeGlobals.count(name)) continue;
            mlir::Type gt = mlir_poc_ty(ctx, s.ty);
            if (!gt) {
                fprintf(stderr, "mlir-poc: unsupported global type for %s\n", name);
                return false;
            }
            long long iv = 0;
            for (GlobalVar &gd : g_global_defs) {
                if (gd.name && strcmp(gd.name, name) == 0) { iv = gd.init; break; }
            }
            for (StaticVar &sv : g_statics) {
                const char *sn = sv.name;
                if (sn && sn[0] == '@') sn++;
                if (sn && strcmp(sn, name) == 0) { iv = sv.init; break; }
            }
            uint64_t align = (uint64_t)(s.ty->align > 0 ? s.ty->align : 1);
            if (mlir::isa<mlir::IntegerType>(gt)) {
                auto init = builder.getIntegerAttr(gt, (int64_t)iv);
                mlir::LLVM::GlobalOp::create(
                    builder, builder.getUnknownLoc(), gt, false,
                    mlir::LLVM::Linkage::Internal, name, init, align);
            } else if (auto ft = mlir::dyn_cast<mlir::FloatType>(gt)) {
                double dv = 0;
                memcpy(&dv, &iv, sizeof(dv));
                auto init = builder.getFloatAttr(ft, dv);
                mlir::LLVM::GlobalOp::create(
                    builder, builder.getUnknownLoc(), gt, false,
                    mlir::LLVM::Linkage::Internal, name, init, align);
            } else {
                /* pointer/数组/struct 等聚合：没有可用的 TypedAttr，使用零初始化 region。 */
                auto gv = mlir::LLVM::GlobalOp::create(
                    builder, builder.getUnknownLoc(), gt, false,
                    mlir::LLVM::Linkage::Internal, name, mlir::Attribute(), align);
                auto *initBlk = builder.createBlock(&gv.getInitializer());
                builder.setInsertionPointToStart(initBlk);
                auto zero = mlir::LLVM::ZeroOp::create(
                    builder, builder.getUnknownLoc(), gt);
                mlir::LLVM::ReturnOp::create(
                    builder, builder.getUnknownLoc(), zero.getResult());
                builder.setInsertionPointToEnd(module.getBody());
            }
            madeGlobals[name] = true;
        }
    }

    /* 被 CI_CALL/CI_FNADDR 引用、但没有 CIR body 的函数 -> 外部声明。
     * 当前只支持标量 ABI；printf 这类指针/整数 + vararg 也在其中。 */
    std::map<std::string, bool> definedFuncs;
    for (CirFunc &f : g_cir.funcs)
        if (f.ir_name) definedFuncs[f.ir_name] = true;
    for (ImplGen *g = g_impls; g; g = g->next) {
        if (!find_class(g->iface)) continue;
        std::string asName = std::string(g->type) + "_as_" + g->iface;
        Func *asfn = find_func(asName.c_str());
        std::string asSym = (asfn && asfn->ir_name) ? asfn->ir_name : asName;
        definedFuncs[asSym] = true;
    }
    std::map<std::string, bool> declaredFuncs;
    for (CirFunc &f : g_cir.funcs) {
        for (CirBlock &cb : f.blocks) {
            for (CirInstr &in : cb.instrs) {
                if (in.op != CI_CALL && in.op != CI_FNADDR) continue;
                if (!in.callee || definedFuncs.count(in.callee) ||
                    declaredFuncs.count(in.callee)) continue;
                bool declSret = mlir_poc_abi_by_ref(in.callee_ret);
                mlir::Type rt = in.callee_ret
                    ? (declSret ? mlir::LLVM::LLVMVoidType::get(&ctx)
                                : mlir_poc_abi_ty(ctx, in.callee_ret))
                    : mlir::LLVM::LLVMVoidType::get(&ctx);
                if (!rt) continue;
                bool ok = true;
                llvm::SmallVector<mlir::Type, 4> pt;
                if (declSret) pt.push_back(mlir::LLVM::LLVMPointerType::get(&ctx));
                for (Type *p : in.callee_params) {
                    mlir::Type m = mlir_poc_abi_ty(ctx, p);
                    if (!m) { ok = false; break; }
                    pt.push_back(m);
                }
                if (!ok) continue;
                auto ft = mlir::LLVM::LLVMFunctionType::get(rt, pt, in.callee_variadic);
                builder.setInsertionPointToEnd(module.getBody());
                mlir::LLVM::LLVMFuncOp::create(
                    builder, builder.getUnknownLoc(), in.callee, ft);
                declaredFuncs[in.callee] = true;
            }
        }
    }

    /* 接口实现的 vtable：数组里放各实现方法的函数地址。 */
    for (ImplGen *g = g_impls; g; g = g->next) {
        Type *it = find_class(g->iface);
        if (!it || !g->vtbl_name) continue;
        auto ptrTy = mlir::LLVM::LLVMPointerType::get(&ctx);
        auto arrTy = mlir::LLVM::LLVMArrayType::get(
            &ctx, ptrTy, (uint64_t)it->imeths.size());
        builder.setInsertionPointToEnd(module.getBody());
        auto gv = mlir::LLVM::GlobalOp::create(
            builder, builder.getUnknownLoc(), arrTy, true,
            mlir::LLVM::Linkage::Private, g->vtbl_name, mlir::Attribute());
        auto *init = builder.createBlock(&gv.getInitializer());
        builder.setInsertionPointToStart(init);
        auto arr = mlir::LLVM::PoisonOp::create(
            builder, builder.getUnknownLoc(), arrTy).getResult();
        for (size_t mi = 0; mi < it->imeths.size(); mi++) {
            char *fn = sym3(g->type_seg, g->iface, it->imeths[mi].name);
            auto addr = mlir::LLVM::AddressOfOp::create(
                builder, builder.getUnknownLoc(), ptrTy,
                mlir::FlatSymbolRefAttr::get(&ctx, fn)).getResult();
            arr = mlir::LLVM::InsertValueOp::create(
                builder, builder.getUnknownLoc(), arrTy, arr, addr,
                llvm::ArrayRef<int64_t>{(int64_t)mi}).getResult();
        }
        mlir::LLVM::ReturnOp::create(builder, builder.getUnknownLoc(), arr);
    }
    builder.setInsertionPointToEnd(module.getBody());

    for (CirFunc &f : g_cir.funcs) {
        /* 上一个函数的 lowering 把插入点留在了函数内；下一个 func 要回到 module。 */
        builder.setInsertionPointToEnd(module.getBody());
        bool sret = mlir_poc_abi_by_ref(f.ret);
        mlir::Type retTy = sret ? mlir::LLVM::LLVMVoidType::get(&ctx)
                                : mlir_poc_abi_ty(ctx, f.ret);
        if (!retTy && f.ret) {
            fprintf(stderr, "mlir-poc: unsupported return type in %s\n", f.name);
            return false;
        }
        if (!retTy) retTy = mlir::LLVM::LLVMVoidType::get(&ctx);
        std::vector<mlir::Type> paramTys;
        if (sret) paramTys.push_back(mlir::LLVM::LLVMPointerType::get(&ctx));
        for (CirSlot &p : f.params) {
            mlir::Type pt = mlir_poc_abi_ty(ctx, p.ty);
            if (!pt) {
                fprintf(stderr, "mlir-poc: unsupported parameter type in %s\n", f.name);
                return false;
            }
            paramTys.push_back(pt);
        }
        auto fnTy = mlir::LLVM::LLVMFunctionType::get(retTy, paramTys, false);
        auto fn = mlir::LLVM::LLVMFuncOp::create(
            builder, mlir_poc_func_loc(ctx, f),
            f.ir_name ? f.ir_name : (f.name ? f.name : "?"), fnTy);

        std::map<std::string, mlir::Block *> blocks;
        for (size_t bi = 0; bi < f.blocks.size(); bi++) {
            CirBlock &cb = f.blocks[bi];
            if (cb.dead) continue;
            if (trace) fprintf(stderr, "mlir-trace:   block %s\n", cb.label.c_str());
            mlir::Block *mb = builder.createBlock(&fn.getBody());
            if (bi == 0) {
                for (mlir::Type pt : paramTys)
                    mb->addArgument(pt, mlir_poc_func_loc(ctx, f));
            }
            blocks[cb.label] = mb;
        }
        if (blocks.empty() || !blocks.count(f.blocks[0].label)) {
            fprintf(stderr, "mlir-poc: function %s has no entry block\n", f.name);
            return false;
        }

        std::map<int, mlir::Value> slotPtrs;
        std::map<int, mlir::Value> vals;
        mlir::Block *entry = blocks[f.blocks[0].label];
        mlir::Value sretPtr;
        if (sret) sretPtr = entry->getArgument(0);
        builder.setInsertionPointToStart(entry);

        /* 局部槽全部放在 entry 开头，和 API lowering 的 alloc_at_entry 一致。 */
        for (CirSlot &s : f.slots) {
            if (s.is_global) {
                if (!s.name) {
                    fprintf(stderr, "mlir-poc: global slot has no name in %s\n", f.name);
                    return false;
                }
                auto a = mlir::LLVM::AddressOfOp::create(
                    builder, mlir_poc_func_loc(ctx, f),
                    mlir::LLVM::LLVMPointerType::get(&ctx),
                    mlir::FlatSymbolRefAttr::get(&ctx, s.name));
                slotPtrs[s.id] = a.getResult();
                continue;
            }
            mlir::Type elemTy = mlir_poc_ty(ctx, s.ty);
            if (!elemTy) {
                fprintf(stderr, "mlir-poc: unsupported slot type in %s (slot %d)\n",
                        f.name, s.id);
                return false;
            }
            mlir::Location floc = mlir_poc_func_loc(ctx, f);
            auto one = mlir::LLVM::ConstantOp::create(
                builder, floc, builder.getI64Type(), (int64_t)1);
            auto alloca = mlir::LLVM::AllocaOp::create(
                builder, floc, mlir::LLVM::LLVMPointerType::get(&ctx), elemTy,
                one.getResult(), (unsigned)(s.ty->align > 0 ? s.ty->align : 1));
            slotPtrs[s.id] = alloca.getResult();
        }

        /* 函数参数: entry block 的参数存进对应的参数槽。 */
        for (size_t i = 0; i < f.params.size(); i++) {
            auto it = slotPtrs.find(f.params[i].id);
            if (it == slotPtrs.end()) {
                fprintf(stderr, "mlir-poc: parameter slot %d has no alloca in %s (slots=%zu)\n",
                        f.params[i].id, f.name, f.slots.size());
                return false;
            }
            unsigned argi = (unsigned)i + (sret ? 1u : 0u);
            if (argi >= entry->getNumArguments()) {
                fprintf(stderr, "mlir-poc: function %s has %u block args for %zu params\n",
                        f.name, entry->getNumArguments(), f.params.size());
                return false;
            }
            mlir::Location floc = mlir_poc_func_loc(ctx, f);
            mlir::Value av = entry->getArgument(argi);
            Type *ptype = f.params[i].ty;
            unsigned al = (unsigned)(ptype && ptype->align > 0 ? ptype->align : 1);
            if (is_c_struct(ptype)) {
                if (mlir_poc_abi_by_ref(ptype)) {
                    auto len = mlir::LLVM::ConstantOp::create(
                        builder, floc, builder.getI64Type(), (int64_t)ptype->size);
                    mlir::LLVM::MemcpyOp::create(
                        builder, floc, it->second, av, len.getResult(), false);
                } else {
                    mlir::LLVM::StoreOp::create(
                        builder, floc, av, it->second, al, false);
                }
            } else {
                mlir::LLVM::StoreOp::create(
                    builder, floc, av, it->second, al, false);
            }
        }

        for (size_t bi = 0; bi < f.blocks.size(); bi++) {
            CirBlock &cb = f.blocks[bi];
            if (cb.dead) continue;
            mlir::Block *mb = blocks[cb.label];
            /* entry 已经有 slot alloca；所有块都在已有指令之后追加。 */
            builder.setInsertionPointToEnd(mb);
            mlir::Location lastLoc = mlir_poc_func_loc(ctx, f);

            auto value_of = [&](const CirVal &v) -> mlir::Value {
                if (v.id < 0) {
                    auto it = slotPtrs.find(-v.id);
                    if (it != slotPtrs.end()) return it->second;
                } else {
                    auto it = vals.find(v.id);
                    if (it != vals.end()) return it->second;
                }
                fprintf(stderr, "mlir-poc: value %%t%d used but never defined in %s\n",
                        v.id, f.name);
                return nullptr;
            };

            for (CirInstr &in : cb.instrs) {
                if (trace) fprintf(stderr, "mlir-trace:     op %d id=%d\n", (int)in.op, in.id);
                mlir::Location loc = mlir_poc_loc(ctx, in);
                lastLoc = loc;
                switch (in.op) {
                case CI_CONST: {
                    mlir::Type t = mlir_poc_ty(ctx, in.dst.ty);
                    if (!t) {
                        fprintf(stderr, "mlir-poc: unsupported const type in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    if (in.dst.ty->kind == TY_PTR || in.dst.ty->kind == TY_FUNC) {
                        auto c = mlir::LLVM::ZeroOp::create(builder, loc, t);
                        vals[in.dst.id] = c.getResult();
                    } else if (in.dst.ty->kind == TY_F32 || in.dst.ty->kind == TY_F64) {
                        llvm::APFloat ap(in.fimm);
                        if (in.dst.ty->kind == TY_F32) {
                            bool loses = false;
                            ap.convert(llvm::APFloat::IEEEsingle(),
                                       llvm::APFloat::rmNearestTiesToEven, &loses);
                        }
                        auto c = mlir::LLVM::ConstantOp::create(builder, loc, t, ap);
                        vals[in.dst.id] = c.getResult();
                    } else {
                        auto c = mlir::LLVM::ConstantOp::create(
                            builder, loc, t, (int64_t)in.imm);
                        vals[in.dst.id] = c.getResult();
                    }
                    break;
                }
                case CI_LOAD: {
                    mlir::Type t = mlir_poc_ty(ctx, in.dst.ty);
                    if (!t) {
                        fprintf(stderr, "mlir-poc: unsupported load type in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    auto it = slotPtrs.find(in.slot.id);
                    if (it == slotPtrs.end()) {
                        fprintf(stderr, "mlir-poc: unknown slot %d in %s CIR #%d\n",
                                in.slot.id, f.name, in.id);
                        return false;
                    }
                    auto ld = mlir::LLVM::LoadOp::create(
                        builder, loc, t, it->second,
                        (unsigned)(in.dst.ty && in.dst.ty->align > 0 ? in.dst.ty->align : 1),
                        false);
                    vals[in.dst.id] = ld.getResult();
                    break;
                }
                case CI_STORE: {
                    auto it = slotPtrs.find(in.slot.id);
                    if (it == slotPtrs.end()) {
                        fprintf(stderr, "mlir-poc: unknown slot %d in %s CIR #%d\n",
                                in.slot.id, f.name, in.id);
                        return false;
                    }
                    mlir::Value v = value_of(in.a);
                    if (!v) return false;
                    mlir::LLVM::StoreOp::create(
                        builder, loc, v, it->second,
                        (unsigned)(in.slot.ty && in.slot.ty->align > 0 ? in.slot.ty->align : 1),
                        false);
                    break;
                }
                case CI_LOADP: {
                    mlir::Type t = mlir_poc_ty(ctx, in.dst.ty);
                    mlir::Value addr = value_of(in.a);
                    if (!t || !addr) {
                        fprintf(stderr, "mlir-poc: unsupported loadp in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    auto ld = mlir::LLVM::LoadOp::create(
                        builder, loc, t, addr,
                        (unsigned)(in.dst.ty->align > 0 ? in.dst.ty->align : 1),
                        in.dst.ty->is_volatile);
                    vals[in.dst.id] = ld.getResult();
                    break;
                }
                case CI_STOREP: {
                    mlir::Value v = value_of(in.a), addr = value_of(in.b);
                    if (!v || !addr) {
                        fprintf(stderr, "mlir-poc: unsupported storep in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    bool vol = in.b.ty && in.b.ty->kind == TY_PTR &&
                               in.b.ty->base && in.b.ty->base->is_volatile;
                    mlir::LLVM::StoreOp::create(
                        builder, loc, v, addr,
                        (unsigned)(in.a.ty && in.a.ty->align > 0 ? in.a.ty->align : 1),
                        vol);
                    break;
                }
                case CI_BINOP: {
                    mlir::Value x = value_of(in.a), y = value_of(in.b);
                    if (!x || !y) return false;
                    mlir::Type t = mlir_poc_ty(ctx, in.dst.ty);
                    if (!t) {
                        fprintf(stderr, "mlir-poc: unsupported binop type in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    mlir::Value r;
                    bool isfp = in.dst.ty &&
                        (in.dst.ty->kind == TY_F32 || in.dst.ty->kind == TY_F64);
                    if (isfp) {
                        switch (in.bop) {
                        case ND_ADD: r = mlir::LLVM::FAddOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_SUB: r = mlir::LLVM::FSubOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_MUL: r = mlir::LLVM::FMulOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_DIV: r = mlir::LLVM::FDivOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        default:
                            fprintf(stderr, "mlir-poc: unsupported float binop in %s CIR #%d\n", f.name, in.id);
                            return false;
                        }
                    } else {
                        bool un = type_is_unsigned(in.dst.ty);
                        switch (in.bop) {
                        case ND_ADD: r = mlir::LLVM::AddOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_SUB: r = mlir::LLVM::SubOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_MUL: r = mlir::LLVM::MulOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_DIV:
                            if (un) r = mlir::LLVM::UDivOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult();
                            else r = mlir::LLVM::SDivOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult();
                            break;
                        case ND_MOD:
                            if (un) r = mlir::LLVM::URemOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult();
                            else r = mlir::LLVM::SRemOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult();
                            break;
                        case ND_AND: r = mlir::LLVM::AndOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_OR: r = mlir::LLVM::OrOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_XOR: r = mlir::LLVM::XOrOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_SHL: r = mlir::LLVM::ShlOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult(); break;
                        case ND_SHR:
                            if (un) r = mlir::LLVM::LShrOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult();
                            else r = mlir::LLVM::AShrOp::create(builder, loc, t, mlir::ValueRange{x, y}).getResult();
                            break;
                        default:
                            fprintf(stderr, "mlir-poc: unsupported integer binop in %s CIR #%d\n", f.name, in.id);
                            return false;
                        }
                    }
                    vals[in.dst.id] = r;
                    break;
                }
                case CI_NOT: {
                    mlir::Value v = value_of(in.a);
                    mlir::Type t = mlir_poc_ty(ctx, in.dst.ty);
                    if (!v || !t) {
                        fprintf(stderr, "mlir-poc: unsupported not in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    auto ones = mlir::LLVM::ConstantOp::create(
                        builder, loc, t, (int64_t)-1);
                    auto r = mlir::LLVM::XOrOp::create(
                        builder, loc, t, mlir::ValueRange{v, ones.getResult()});
                    vals[in.dst.id] = r.getResult();
                    break;
                }
                case CI_CAST: {
                    mlir::Value src = value_of(in.a);
                    if (!src) return false;
                    mlir::Type dt = mlir_poc_ty(ctx, in.dst.ty);
                    if (!dt) {
                        fprintf(stderr, "mlir-poc: unsupported cast result type in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    mlir::Value r;
                    switch (in.cast) {
                    case CV_TRUNC:
                        r = mlir::LLVM::TruncOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_ZEXT:
                        r = mlir::LLVM::ZExtOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_SEXT:
                        r = mlir::LLVM::SExtOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_BITCAST:
                        r = mlir::LLVM::BitcastOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_FPTOSI:
                        r = mlir::LLVM::FPToSIOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_FPTOUI:
                        r = mlir::LLVM::FPToUIOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_SITOFp:
                        r = mlir::LLVM::SIToFPOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_UITOFp:
                        r = mlir::LLVM::UIToFPOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_PTRTOINT:
                        r = mlir::LLVM::PtrToIntOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_INTTOPTR:
                        r = mlir::LLVM::IntToPtrOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_FPTRUNC:
                        r = mlir::LLVM::FPTruncOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    case CV_FPEXT:
                        r = mlir::LLVM::FPExtOp::create(builder, loc, dt, mlir::ValueRange{src}).getResult();
                        break;
                    default:
                        fprintf(stderr, "mlir-poc: unsupported cast kind %d in %s CIR #%d\n",
                                in.cast, f.name, in.id);
                        return false;
                    }
                    vals[in.dst.id] = r;
                    break;
                }
                case CI_CALL: {
                    if (!in.callee) {
                        fprintf(stderr, "mlir-poc: unsupported call form in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    bool needsCAbi = in.callee_variadic || in.callee_c_abi ||
                        (in.callee_ret && is_c_struct(in.callee_ret));
                    for (const CirVal &arg : in.args)
                        if (arg.ty && is_c_struct(arg.ty)) needsCAbi = true;
                    for (Type *p : in.callee_params)
                        if (is_c_struct(p)) needsCAbi = true;
                    if (needsCAbi) {
                        bool callSret = mlir_poc_abi_by_ref(in.callee_ret);
                        mlir::Type abiRet = in.callee_ret
                            ? (callSret ? mlir::LLVM::LLVMVoidType::get(&ctx)
                                        : mlir_poc_abi_ty(ctx, in.callee_ret))
                            : mlir::LLVM::LLVMVoidType::get(&ctx);
                        if (!abiRet) return false;
                        llvm::SmallVector<mlir::Value, 4> av;
                        if (callSret) {
                            mlir::Type st = mlir_poc_ty(ctx, in.callee_ret);
                            if (!st) return false;
                            av.push_back(mlir_poc_alloca_entry(
                                builder, ctx, entry, loc, st,
                                (unsigned)(in.callee_ret->align > 0 ? in.callee_ret->align : 1)));
                        }
                        for (size_t k = 0; k < in.args.size(); k++) {
                            const CirVal &arg = in.args[k];
                            mlir::Value v = value_of(arg);
                            if (!v) return false;
                            if (arg.ty && arg.ty->kind == TY_STRUCT) {
                                mlir::Type at = mlir_poc_ty(ctx, arg.ty);
                                if (!at) return false;
                                unsigned al = (unsigned)(arg.ty->align > 0 ? arg.ty->align : 1);
                                auto agg = mlir::LLVM::LoadOp::create(
                                    builder, loc, at, v, al, false).getResult();
                                if (is_c_struct(arg.ty)) {
                                    auto tmp = mlir_poc_alloca_entry(builder, ctx, entry, loc, at, al);
                                    mlir::LLVM::StoreOp::create(
                                        builder, loc, agg, tmp, al, false);
                                    if (mlir_poc_abi_by_ref(arg.ty)) {
                                        av.push_back(tmp);
                                    } else {
                                        auto abiT = mlir_poc_abi_ty(ctx, arg.ty);
                                        auto avv = mlir::LLVM::LoadOp::create(
                                            builder, loc, abiT, tmp, al, false).getResult();
                                        av.push_back(avv);
                                    }
                                } else {
                                    av.push_back(agg);
                                }
                            } else {
                                av.push_back(v);
                            }
                        }
                        mlir::LLVM::CallOp call;
                        if (in.callee_variadic) {
                            llvm::SmallVector<mlir::Type, 4> fixed;
                            if (callSret)
                                fixed.push_back(mlir::LLVM::LLVMPointerType::get(&ctx));
                            for (Type *pt : in.callee_params) {
                                mlir::Type mt = mlir_poc_abi_ty(ctx, pt);
                                if (!mt) return false;
                                fixed.push_back(mt);
                            }
                            auto fnty = mlir::LLVM::LLVMFunctionType::get(abiRet, fixed, true);
                            call = mlir::LLVM::CallOp::create(
                                builder, loc, fnty, llvm::StringRef(in.callee),
                                mlir::ValueRange(av));
                        } else {
                            llvm::SmallVector<mlir::Type, 1> rtys;
                            if (!callSret && in.callee_ret &&
                                in.callee_ret->kind != TY_VOID)
                                rtys.push_back(abiRet);
                            call = mlir::LLVM::CallOp::create(
                                builder, loc, mlir::TypeRange(rtys),
                                llvm::StringRef(in.callee), mlir::ValueRange(av));
                        }
                        if (in.dst.ty && in.dst.ty->kind == TY_STRUCT) {
                            mlir::Type st = mlir_poc_ty(ctx, in.dst.ty);
                            if (!st) return false;
                            unsigned al = (unsigned)(in.dst.ty->align > 0 ? in.dst.ty->align : 1);
                            if (callSret) {
                                vals[in.dst.id] = av[0];
                            } else if (is_c_struct(in.dst.ty)) {
                                if (call->getNumResults() == 0) return false;
                                mlir::Value tmp = mlir_poc_alloca_entry(
                                    builder, ctx, entry, loc, st, al);
                                mlir::LLVM::StoreOp::create(
                                    builder, loc, call->getResult(0), tmp, al, false);
                                vals[in.dst.id] = tmp;
                            } else {
                                if (call->getNumResults() == 0) return false;
                                mlir::Value tmp = mlir_poc_alloca_entry(
                                    builder, ctx, entry, loc, st, al);
                                mlir::LLVM::StoreOp::create(
                                    builder, loc, call->getResult(0), tmp, al, false);
                                vals[in.dst.id] = tmp;
                            }
                        } else if (in.dst.ty && in.dst.ty->kind != TY_VOID) {
                            if (call->getNumResults() == 0) return false;
                            vals[in.dst.id] = call->getResult(0);
                        }
                        break;
                    }
                    bool scalarAbi = (in.callee_ret == nullptr ||
                                      in.callee_ret->kind == TY_VOID ||
                                      mlir_poc_plain_abi(in.callee_ret));
                    for (Type *pt : in.callee_params)
                        if (!mlir_poc_plain_abi(pt)) { scalarAbi = false; break; }
                    if ((in.callee_variadic || in.callee_c_abi) && !scalarAbi) {
                        fprintf(stderr, "mlir-poc: aggregate C-ABI call unsupported in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    llvm::SmallVector<mlir::Value, 4> av;
                    for (const CirVal &arg : in.args) {
                        mlir::Value v = value_of(arg);
                        if (!v) return false;
                        if (!in.callee_c_abi && arg.ty && arg.ty->kind == TY_STRUCT) {
                            /* CIR 的聚合值是地址；非 C-ABI 的内部调用按值传结构体。 */
                            mlir::Type at = mlir_poc_ty(ctx, arg.ty);
                            if (!at) return false;
                            v = mlir::LLVM::LoadOp::create(
                                builder, loc, at, v,
                                (unsigned)(arg.ty->align > 0 ? arg.ty->align : 1),
                                false).getResult();
                        }
                        av.push_back(v);
                    }
                    llvm::SmallVector<mlir::Type, 1> rtys;
                    bool hasRet = in.callee_ret && in.callee_ret->kind != TY_VOID;
                    if (hasRet) {
                        mlir::Type rt = mlir_poc_ty(ctx, in.callee_ret);
                        if (!rt) {
                            fprintf(stderr, "mlir-poc: unsupported call return type in %s CIR #%d\n",
                                    f.name, in.id);
                            return false;
                        }
                        rtys.push_back(rt);
                    }
                    mlir::LLVM::CallOp call;
                    if (in.callee_variadic) {
                        llvm::SmallVector<mlir::Type, 4> fixed;
                        for (Type *pt : in.callee_params) {
                            mlir::Type m = mlir_poc_ty(ctx, pt);
                            if (!m) return false;
                            fixed.push_back(m);
                        }
                        auto fnty = mlir::LLVM::LLVMFunctionType::get(
                            hasRet ? rtys[0] : mlir::LLVM::LLVMVoidType::get(&ctx),
                            fixed, true);
                        call = mlir::LLVM::CallOp::create(
                            builder, loc, fnty, llvm::StringRef(in.callee),
                            mlir::ValueRange(av));
                    } else {
                        call = mlir::LLVM::CallOp::create(
                            builder, loc, mlir::TypeRange(rtys),
                            llvm::StringRef(in.callee), mlir::ValueRange(av));
                    }
                    if (in.dst.ty && in.dst.ty->kind == TY_STRUCT) {
                        if (call->getNumResults() == 0) return false;
                        mlir::Type at = mlir_poc_ty(ctx, in.dst.ty);
                        if (!at) return false;
                        auto saved = builder.saveInsertionPoint();
                        builder.setInsertionPointToStart(entry);
                        auto one = mlir::LLVM::ConstantOp::create(
                            builder, loc, builder.getI64Type(), (int64_t)1);
                        auto tmp = mlir::LLVM::AllocaOp::create(
                            builder, loc, mlir::LLVM::LLVMPointerType::get(&ctx),
                            at, one.getResult(),
                            (unsigned)(in.dst.ty->align > 0 ? in.dst.ty->align : 1));
                        builder.restoreInsertionPoint(saved);
                        mlir::LLVM::StoreOp::create(
                            builder, loc, call->getResult(0), tmp.getResult(),
                            (unsigned)(in.dst.ty->align > 0 ? in.dst.ty->align : 1),
                            false);
                        vals[in.dst.id] = tmp.getResult();
                    } else if (in.dst.ty && in.dst.ty->kind != TY_VOID) {
                        if (call->getNumResults() == 0) {
                            fprintf(stderr, "mlir-poc: call result missing in %s CIR #%d\n",
                                    f.name, in.id);
                            return false;
                        }
                        vals[in.dst.id] = call->getResult(0);
                    }
                    break;
                }
                case CI_CMP: {
                    mlir::Value x = value_of(in.a), y = value_of(in.b);
                    if (!x || !y) return false;
                    bool isfp = in.a.ty &&
                        (in.a.ty->kind == TY_F32 || in.a.ty->kind == TY_F64);
                    mlir::Value cmpv;
                    ClaspCmpPred cp = isfp
                        ? clasp_float_pred(in.bop)
                        : clasp_int_pred(in.bop, type_is_unsigned(in.a.ty));
                    if (isfp) {
                        cmpv = mlir::LLVM::FCmpOp::create(
                            builder, loc,
                            mlir::LLVM::FCmpPredicateAttr::get(
                                &ctx, clasp_cmp_pred_fcmp(cp)),
                            x, y).getResult();
                    } else {
                        cmpv = mlir::LLVM::ICmpOp::create(
                            builder, loc,
                            mlir::LLVM::ICmpPredicateAttr::get(
                                &ctx, clasp_cmp_pred_icmp(cp)),
                            x, y).getResult();
                    }
                    mlir::Type dt = mlir_poc_ty(ctx, in.dst.ty);
                    if (!dt) {
                        fprintf(stderr, "mlir-poc: unsupported cmp result type in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    if (dt == cmpv.getType()) {
                        vals[in.dst.id] = cmpv;
                    } else {
                        auto z = mlir::LLVM::ZExtOp::create(
                            builder, loc, dt, mlir::ValueRange{cmpv});
                        vals[in.dst.id] = z.getResult();
                    }
                    break;
                }
                case CI_ALLOCA: {
                    mlir::Type elem = mlir_poc_ty(ctx, in.dst.ty);
                    if (!elem) {
                        fprintf(stderr, "mlir-poc: unsupported alloca type in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    auto saved = builder.saveInsertionPoint();
                    builder.setInsertionPointToStart(entry);
                    auto one = mlir::LLVM::ConstantOp::create(
                        builder, loc, builder.getI64Type(), (int64_t)1);
                    auto a = mlir::LLVM::AllocaOp::create(
                        builder, loc, mlir::LLVM::LLVMPointerType::get(&ctx), elem,
                        one.getResult(),
                        (unsigned)(in.dst.ty->align > 0 ? in.dst.ty->align : 1));
                    builder.restoreInsertionPoint(saved);
                    vals[in.dst.id] = a.getResult();
                    break;
                }
                case CI_GEP: {
                    mlir::Value base = value_of(in.a);
                    mlir::Type elem = mlir_poc_ty(ctx, in.gep_ty);
                    if (!base || !elem) {
                        fprintf(stderr, "mlir-poc: unsupported GEP in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    if (in.index >= 0) {
                        if (type_is_raw_aggregate(in.gep_ty)) {
                            unsigned off = (unsigned)in.gep_ty->fields[(size_t)in.index].offset;
                            if (off == 0) {
                                vals[in.dst.id] = base;
                            } else {
                                auto offv = mlir::LLVM::ConstantOp::create(
                                    builder, loc, builder.getI64Type(), (int64_t)off).getResult();
                                llvm::SmallVector<mlir::LLVM::GEPArg, 1> idxs;
                                idxs.push_back(mlir::LLVM::GEPArg(offv));
                                auto g = mlir::LLVM::GEPOp::create(
                                    builder, loc, mlir::LLVM::LLVMPointerType::get(&ctx),
                                    mlir::IntegerType::get(&ctx, 8), base, idxs);
                                vals[in.dst.id] = g.getResult();
                            }
                        } else {
                            llvm::SmallVector<mlir::LLVM::GEPArg, 2> idxs;
                            idxs.push_back(mlir::LLVM::GEPArg((int32_t)0));
                            idxs.push_back(mlir::LLVM::GEPArg((int32_t)in.index));
                            auto g = mlir::LLVM::GEPOp::create(
                                builder, loc, mlir::LLVM::LLVMPointerType::get(&ctx),
                                elem, base, idxs);
                            vals[in.dst.id] = g.getResult();
                        }
                    } else if (in.index == -2) {
                        mlir::Value idx = value_of(in.b);
                        if (!idx) return false;
                        auto it = mlir::dyn_cast<mlir::IntegerType>(idx.getType());
                        if (!it || it.getWidth() != 64) {
                            auto i64 = mlir::IntegerType::get(&ctx, 64);
                            idx = mlir::LLVM::SExtOp::create(
                                builder, loc, i64, mlir::ValueRange{idx}).getResult();
                        }
                        llvm::SmallVector<mlir::LLVM::GEPArg, 1> idxs;
                        idxs.push_back(mlir::LLVM::GEPArg(idx));
                        auto g = mlir::LLVM::GEPOp::create(
                            builder, loc, mlir::LLVM::LLVMPointerType::get(&ctx),
                            elem, base, idxs);
                        vals[in.dst.id] = g.getResult();
                    } else {
                        fprintf(stderr, "mlir-poc: unsupported GEP index in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    break;
                }
                case CI_MEMCPY: {
                    mlir::Value dst = value_of(in.a), src = value_of(in.b);
                    if (!dst || !src) {
                        fprintf(stderr, "mlir-poc: unsupported memcpy in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    bool vol = false;
                    if (in.a.ty && in.a.ty->kind == TY_PTR && in.a.ty->base && in.a.ty->base->is_volatile)
                        vol = true;
                    if (in.b.ty && in.b.ty->is_volatile) vol = true;
                    if (in.b.ty && in.b.ty->kind == TY_PTR && in.b.ty->base && in.b.ty->base->is_volatile)
                        vol = true;
                    auto len = mlir::LLVM::ConstantOp::create(
                        builder, loc, builder.getI64Type(), (int64_t)in.imm);
                    mlir::LLVM::MemcpyOp::create(builder, loc, dst, src, len.getResult(), vol);
                    break;
                }
                case CI_MEMSET0: {
                    mlir::Value dst = value_of(in.a);
                    if (!dst) {
                        fprintf(stderr, "mlir-poc: unsupported memset in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    bool vol = false;
                    if (in.a.ty) {
                        if (in.a.ty->is_volatile) vol = true;
                        if (in.a.ty->kind == TY_PTR && in.a.ty->base && in.a.ty->base->is_volatile)
                            vol = true;
                    }
                    auto zero = mlir::LLVM::ConstantOp::create(
                        builder, loc, mlir::IntegerType::get(&ctx, 8), (int64_t)0);
                    auto len = mlir::LLVM::ConstantOp::create(
                        builder, loc, builder.getI64Type(), (int64_t)in.imm);
                    mlir::LLVM::MemsetOp::create(
                        builder, loc, dst, zero.getResult(), len.getResult(), vol);
                    break;
                }
                case CI_ATOMIC_LOAD: {
                    mlir::Type t = mlir_poc_ty(ctx, in.dst.ty);
                    mlir::Value addr = value_of(in.a);
                    mlir::LLVM::AtomicOrdering ord;
                    if (!t || !addr || !mlir_poc_order(in.imm, ord)) {
                        fprintf(stderr, "mlir-poc: unsupported atomic load in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    auto ld = mlir::LLVM::LoadOp::create(
                        builder, loc, t, addr,
                        (unsigned)(in.dst.ty->align > 0 ? in.dst.ty->align : 1),
                        false, false, false, false, ord);
                    vals[in.dst.id] = ld.getResult();
                    break;
                }
                case CI_ATOMIC_STORE: {
                    mlir::Type t = mlir_poc_ty(ctx, in.b.ty);
                    mlir::Value value = value_of(in.b), addr = value_of(in.a);
                    mlir::LLVM::AtomicOrdering ord;
                    if (!t || !value || !addr || !mlir_poc_order(in.imm, ord)) {
                        fprintf(stderr, "mlir-poc: unsupported atomic store in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    mlir::LLVM::StoreOp::create(
                        builder, loc, value, addr,
                        (unsigned)(in.b.ty->align > 0 ? in.b.ty->align : 1),
                        false, false, false, ord);
                    break;
                }
                case CI_ATOMIC_RMW: {
                    mlir::Type t = mlir_poc_ty(ctx, in.dst.ty);
                    mlir::Value addr = value_of(in.a), value = value_of(in.b);
                    mlir::LLVM::AtomicOrdering ord;
                    if (!t || !addr || !value || !mlir_poc_order(in.imm, ord)) {
                        fprintf(stderr, "mlir-poc: unsupported atomic rmw in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    auto bin = (in.bop == 0) ? mlir::LLVM::AtomicBinOp::add
                                             : mlir::LLVM::AtomicBinOp::xchg;
                    auto rmw = mlir::LLVM::AtomicRMWOp::create(
                        builder, loc, bin, addr, value, ord, llvm::StringRef(),
                        (unsigned)(in.dst.ty->align > 0 ? in.dst.ty->align : 1), false);
                    vals[in.dst.id] = rmw.getResult();
                    break;
                }
                case CI_ATOMIC_CAS: {
                    mlir::Type t = mlir_poc_ty(ctx, in.b.ty);
                    mlir::Value addr = value_of(in.a), expected = value_of(in.b);
                    mlir::Value desired = in.args.empty() ? mlir::Value() : value_of(in.args[0]);
                    mlir::LLVM::AtomicOrdering ord;
                    if (!t || !addr || !expected || !desired || !mlir_poc_order(in.imm, ord)) {
                        fprintf(stderr, "mlir-poc: unsupported atomic cas in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    mlir::LLVM::AtomicOrdering failord = mlir::LLVM::AtomicOrdering::monotonic;
                    if (ord == mlir::LLVM::AtomicOrdering::seq_cst) failord = mlir::LLVM::AtomicOrdering::seq_cst;
                    else if (ord == mlir::LLVM::AtomicOrdering::acquire ||
                             ord == mlir::LLVM::AtomicOrdering::acq_rel) failord = mlir::LLVM::AtomicOrdering::acquire;
                    auto cx = mlir::LLVM::AtomicCmpXchgOp::create(
                        builder, loc, addr, expected, desired, ord, failord,
                        llvm::StringRef(),
                        (unsigned)(in.b.ty->align > 0 ? in.b.ty->align : 1),
                        false, false);
                    auto ok = mlir::LLVM::ExtractValueOp::create(
                        builder, loc, cx.getResult(), llvm::ArrayRef<int64_t>{1});
                    mlir::Type dt = mlir_poc_ty(ctx, in.dst.ty);
                    if (!dt) {
                        fprintf(stderr, "mlir-poc: unsupported cas result type in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    if (dt == ok.getResult().getType())
                        vals[in.dst.id] = ok.getResult();
                    else
                        vals[in.dst.id] = mlir::LLVM::ZExtOp::create(
                            builder, loc, dt, mlir::ValueRange{ok.getResult()}).getResult();
                    break;
                }
                case CI_FNADDR: {
                    if (!in.callee) return false;
                    auto a = mlir::LLVM::AddressOfOp::create(
                        builder, loc, mlir::LLVM::LLVMPointerType::get(&ctx),
                        mlir::FlatSymbolRefAttr::get(&ctx, in.callee));
                    vals[in.dst.id] = a.getResult();
                    break;
                }
                case CI_STR: {
                    if (in.strid < 0 || (size_t)in.strid >= g_cir_strings.size()) {
                        fprintf(stderr, "mlir-poc: bad string id in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    std::string nm = "__clasp_str_" + std::to_string(in.strid);
                    auto a = mlir::LLVM::AddressOfOp::create(
                        builder, loc, mlir::LLVM::LLVMPointerType::get(&ctx),
                        mlir::FlatSymbolRefAttr::get(&ctx, nm));
                    vals[in.dst.id] = a.getResult();
                    break;
                }
                case CI_ICALL: {
                    if (in.callee_variadic || in.callee_c_abi) {
                        fprintf(stderr, "mlir-poc: unsupported indirect call form in %s CIR #%d\n",
                                f.name, in.id);
                        return false;
                    }
                    mlir::Value callee = value_of(in.a);
                    if (!callee) return false;
                    llvm::SmallVector<mlir::Value, 5> av;
                    av.push_back(callee);
                    for (const CirVal &arg : in.args) {
                        mlir::Value v = value_of(arg);
                        if (!v) return false;
                        if (arg.ty && arg.ty->kind == TY_STRUCT) {
                            mlir::Type at = mlir_poc_ty(ctx, arg.ty);
                            if (!at) return false;
                            v = mlir::LLVM::LoadOp::create(
                                builder, loc, at, v,
                                (unsigned)(arg.ty->align > 0 ? arg.ty->align : 1),
                                false).getResult();
                        }
                        av.push_back(v);
                    }
                    mlir::Type rt = in.callee_ret ? mlir_poc_ty(ctx, in.callee_ret)
                                                  : mlir::LLVM::LLVMVoidType::get(&ctx);
                    if (!rt) return false;
                    llvm::SmallVector<mlir::Type, 4> pt;
                    for (Type *p : in.callee_params) {
                        mlir::Type m = mlir_poc_ty(ctx, p);
                        if (!m) return false;
                        pt.push_back(m);
                    }
                    auto fnty = mlir::LLVM::LLVMFunctionType::get(rt, pt, false);
                    auto call = mlir::LLVM::CallOp::create(
                        builder, loc, fnty, mlir::ValueRange(av));
                    if (in.dst.ty && in.dst.ty->kind == TY_STRUCT) {
                        if (call->getNumResults() == 0) return false;
                        mlir::Type at = mlir_poc_ty(ctx, in.dst.ty);
                        if (!at) return false;
                        auto saved = builder.saveInsertionPoint();
                        builder.setInsertionPointToStart(entry);
                        auto one = mlir::LLVM::ConstantOp::create(
                            builder, loc, builder.getI64Type(), (int64_t)1);
                        auto tmp = mlir::LLVM::AllocaOp::create(
                            builder, loc, mlir::LLVM::LLVMPointerType::get(&ctx),
                            at, one.getResult(),
                            (unsigned)(in.dst.ty->align > 0 ? in.dst.ty->align : 1));
                        builder.restoreInsertionPoint(saved);
                        mlir::LLVM::StoreOp::create(
                            builder, loc, call->getResult(0), tmp.getResult(),
                            (unsigned)(in.dst.ty->align > 0 ? in.dst.ty->align : 1),
                            false);
                        vals[in.dst.id] = tmp.getResult();
                    } else if (in.dst.ty && in.dst.ty->kind != TY_VOID) {
                        if (call->getNumResults() == 0) return false;
                        vals[in.dst.id] = call->getResult(0);
                    }
                    break;
                }
                default:
                    fprintf(stderr, "mlir-poc: unsupported CIR op %d in %s CIR #%d\n",
                            (int)in.op, f.name, in.id);
                    return false;
                }
            }

            switch (cb.term) {
            case CirBlock::T_RET: {
                mlir::Value rv = value_of(cb.retv);
                if (!rv) return false;
                if (f.ret && f.ret->kind == TY_STRUCT) {
                    if (is_c_struct(f.ret)) {
                        if (sret) {
                            auto len = mlir::LLVM::ConstantOp::create(
                                builder, lastLoc, builder.getI64Type(),
                                (int64_t)f.ret->size);
                            mlir::LLVM::MemcpyOp::create(
                                builder, lastLoc, sretPtr, rv, len.getResult(), false);
                            mlir::LLVM::ReturnOp::create(
                                builder, lastLoc, mlir::ValueRange{});
                        } else {
                            mlir::Type rt = mlir_poc_abi_ty(ctx, f.ret);
                            if (!rt) return false;
                            auto ld = mlir::LLVM::LoadOp::create(
                                builder, lastLoc, rt, rv,
                                (unsigned)(f.ret->align > 0 ? f.ret->align : 1), false);
                            mlir::LLVM::ReturnOp::create(builder, lastLoc, ld.getResult());
                        }
                    } else {
                        /* CIR 的聚合返回值是地址；LLVM return 要的是值。 */
                        mlir::Type rt = mlir_poc_ty(ctx, f.ret);
                        if (!rt) return false;
                        auto ld = mlir::LLVM::LoadOp::create(
                            builder, lastLoc, rt, rv,
                            (unsigned)(f.ret->align > 0 ? f.ret->align : 1), false);
                        mlir::LLVM::ReturnOp::create(builder, lastLoc, ld.getResult());
                    }
                } else {
                    mlir::LLVM::ReturnOp::create(builder, lastLoc, rv);
                }
                break;
            }
            case CirBlock::T_RET_VOID:
                mlir::LLVM::ReturnOp::create(builder, lastLoc, mlir::ValueRange{});
                break;
            case CirBlock::T_JUMP: {
                auto it = blocks.find(cb.target);
                if (it == blocks.end()) {
                    fprintf(stderr, "mlir-poc: unknown jump target %s in %s\n",
                            cb.target.c_str(), f.name);
                    return false;
                }
                mlir::LLVM::BrOp::create(builder, lastLoc, it->second);
                break;
            }
            case CirBlock::T_BRANCH: {
                auto t = blocks.find(cb.iftrue), fblk = blocks.find(cb.iffalse);
                if (t == blocks.end() || fblk == blocks.end()) {
                    fprintf(stderr, "mlir-poc: unknown branch target in %s\n", f.name);
                    return false;
                }
                mlir::Value cond = value_of(cb.cond);
                if (!cond) return false;
                if (auto it = mlir::dyn_cast<mlir::IntegerType>(cond.getType());
                    !it || it.getWidth() != 1) {
                    auto zero = mlir::LLVM::ConstantOp::create(
                        builder, lastLoc, cond.getType(), (int64_t)0);
                    auto ne = mlir::LLVM::ICmpOp::create(
                        builder, lastLoc,
                        mlir::LLVM::ICmpPredicateAttr::get(&ctx, mlir::LLVM::ICmpPredicate::ne),
                        cond, zero.getResult());
                    cond = ne.getResult();
                }
                mlir::LLVM::CondBrOp::create(builder, lastLoc, cond,
                                             t->second, fblk->second);
                break;
            }
            default:
                fprintf(stderr, "mlir-poc: unsupported terminator in %s block %s\n",
                        f.name, cb.label.c_str());
                return false;
            }
        }
    }

    /* 接口转换包装函数 as_<Interface>(ptr) -> {data, vtable}。 */
    for (ImplGen *g = g_impls; g; g = g->next) {
        Type *it = find_class(g->iface);
        if (!it) continue;
        std::string asName = std::string(g->type) + "_as_" + g->iface;
        Func *asfn = find_func(asName.c_str());
        std::string asSym = (asfn && asfn->ir_name) ? asfn->ir_name : asName;
        if (definedFuncs.count(asSym) && !g->vtbl_name) continue;
        mlir::Type ifaceTy = mlir_poc_ty(ctx, it);
        if (!ifaceTy) {
            fprintf(stderr, "mlir-poc: unsupported interface type %s\n", g->iface);
            return false;
        }
        auto ptrTy = mlir::LLVM::LLVMPointerType::get(&ctx);
        std::vector<mlir::Type> params{ptrTy};
        auto fnTy = mlir::LLVM::LLVMFunctionType::get(ifaceTy, params, false);
        builder.setInsertionPointToEnd(module.getBody());
        auto asf = mlir::LLVM::LLVMFuncOp::create(
            builder, builder.getUnknownLoc(), asSym, fnTy,
            mlir::LLVM::Linkage::Internal);
        auto *bb = builder.createBlock(&asf.getBody());
        bb->addArgument(ptrTy, builder.getUnknownLoc());
        builder.setInsertionPointToStart(bb);
        auto poison = mlir::LLVM::PoisonOp::create(
            builder, builder.getUnknownLoc(), ifaceTy).getResult();
        auto s0 = mlir::LLVM::InsertValueOp::create(
            builder, builder.getUnknownLoc(), ifaceTy, poison,
            bb->getArgument(0), llvm::ArrayRef<int64_t>{0}).getResult();
        auto vaddr = mlir::LLVM::AddressOfOp::create(
            builder, builder.getUnknownLoc(), ptrTy,
            mlir::FlatSymbolRefAttr::get(&ctx, g->vtbl_name)).getResult();
        auto arrTy = mlir::LLVM::LLVMArrayType::get(
            &ctx, ptrTy, (uint64_t)it->imeths.size());
        llvm::SmallVector<mlir::LLVM::GEPArg, 2> idxs;
        idxs.push_back(mlir::LLVM::GEPArg((int32_t)0));
        idxs.push_back(mlir::LLVM::GEPArg((int32_t)0));
        auto vptr = mlir::LLVM::GEPOp::create(
            builder, builder.getUnknownLoc(), ptrTy, arrTy, vaddr, idxs).getResult();
        auto s1 = mlir::LLVM::InsertValueOp::create(
            builder, builder.getUnknownLoc(), ifaceTy, s0, vptr,
            llvm::ArrayRef<int64_t>{1}).getResult();
        mlir::LLVM::ReturnOp::create(builder, builder.getUnknownLoc(), s1);
    }

    if (mlir::failed(mlir::verify(module))) {
        fprintf(stderr, "mlir-poc: MLIR verification failed\n");
        return false;
    }

    std::string text;
    llvm::raw_string_ostream os(text);
    mlir::OpPrintingFlags flags;
    /* prettyForm 只适合诊断打印，不是可重新解析的 MLIR 文本；
     * 这里用可解析的 loc(...) 形式，确保 mlir-opt 能读回 Location。 */
    flags.enableDebugInfo(true, false);
    module->print(os, flags);
    os.flush();
    FILE *outf = fopen(path, "wb");
    if (!outf) {
        fprintf(stderr, "mlir-poc: cannot open output %s\n", path);
        return false;
    }
    fputs(text.c_str(), outf);
    fclose(outf);
    return true;
}

#endif /* CLASP_API */
