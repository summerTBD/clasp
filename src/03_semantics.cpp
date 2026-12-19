/*
 * 03_semantics.cpp —— 两个后端共享的表达式语义表。
 *
 * 比较运算的 signed/unsigned 和 floating NaN 语义只在这里决定；
 * 文本/API/MLIR 后端只负责把统一 predicate 映射成各自 IR 的名字。
 */

typedef enum {
    CLASP_CMP_EQ,
    CLASP_CMP_NE,
    CLASP_CMP_SLT, CLASP_CMP_SLE, CLASP_CMP_SGT, CLASP_CMP_SGE,
    CLASP_CMP_ULT, CLASP_CMP_ULE, CLASP_CMP_UGT, CLASP_CMP_UGE,
    CLASP_CMP_FEQ, CLASP_CMP_FNE, CLASP_CMP_FLT,
    CLASP_CMP_FLE, CLASP_CMP_FGT, CLASP_CMP_FGE
} ClaspCmpPred;

static ClaspCmpPred clasp_int_pred(int op, bool is_unsigned)
{
    switch (op) {
    case ND_EQ: return CLASP_CMP_EQ;
    case ND_NE: return CLASP_CMP_NE;
    case ND_LT: return is_unsigned ? CLASP_CMP_ULT : CLASP_CMP_SLT;
    case ND_LE: return is_unsigned ? CLASP_CMP_ULE : CLASP_CMP_SLE;
    case ND_GT: return is_unsigned ? CLASP_CMP_UGT : CLASP_CMP_SGT;
    case ND_GE: return is_unsigned ? CLASP_CMP_UGE : CLASP_CMP_SGE;
    default: die("internal error: not an integer comparison operator");
    }
    return CLASP_CMP_EQ;
}

static ClaspCmpPred clasp_float_pred(int op)
{
    switch (op) {
    case ND_EQ: return CLASP_CMP_FEQ;
    case ND_NE: return CLASP_CMP_FNE;   /* unordered: NaN != NaN is true */
    case ND_LT: return CLASP_CMP_FLT;
    case ND_LE: return CLASP_CMP_FLE;
    case ND_GT: return CLASP_CMP_FGT;
    case ND_GE: return CLASP_CMP_FGE;
    default: die("internal error: not a floating comparison operator");
    }
    return CLASP_CMP_FEQ;
}

#ifdef CLASP_API
static llvm::CmpInst::Predicate clasp_cmp_pred_llvm(ClaspCmpPred p)
{
    switch (p) {
    case CLASP_CMP_EQ:  return llvm::CmpInst::ICMP_EQ;
    case CLASP_CMP_NE:  return llvm::CmpInst::ICMP_NE;
    case CLASP_CMP_SLT: return llvm::CmpInst::ICMP_SLT;
    case CLASP_CMP_SLE: return llvm::CmpInst::ICMP_SLE;
    case CLASP_CMP_SGT: return llvm::CmpInst::ICMP_SGT;
    case CLASP_CMP_SGE: return llvm::CmpInst::ICMP_SGE;
    case CLASP_CMP_ULT: return llvm::CmpInst::ICMP_ULT;
    case CLASP_CMP_ULE: return llvm::CmpInst::ICMP_ULE;
    case CLASP_CMP_UGT: return llvm::CmpInst::ICMP_UGT;
    case CLASP_CMP_UGE: return llvm::CmpInst::ICMP_UGE;
    case CLASP_CMP_FEQ: return llvm::CmpInst::FCMP_OEQ;
    case CLASP_CMP_FNE: return llvm::CmpInst::FCMP_UNE;
    case CLASP_CMP_FLT: return llvm::CmpInst::FCMP_OLT;
    case CLASP_CMP_FLE: return llvm::CmpInst::FCMP_OLE;
    case CLASP_CMP_FGT: return llvm::CmpInst::FCMP_OGT;
    case CLASP_CMP_FGE: return llvm::CmpInst::FCMP_OGE;
    }
    return llvm::CmpInst::ICMP_EQ;
}

#ifdef CLASP_WITH_MLIR
static mlir::LLVM::ICmpPredicate clasp_cmp_pred_icmp(ClaspCmpPred p)
{
    switch (p) {
    case CLASP_CMP_EQ:  return mlir::LLVM::ICmpPredicate::eq;
    case CLASP_CMP_NE:  return mlir::LLVM::ICmpPredicate::ne;
    case CLASP_CMP_SLT: return mlir::LLVM::ICmpPredicate::slt;
    case CLASP_CMP_SLE: return mlir::LLVM::ICmpPredicate::sle;
    case CLASP_CMP_SGT: return mlir::LLVM::ICmpPredicate::sgt;
    case CLASP_CMP_SGE: return mlir::LLVM::ICmpPredicate::sge;
    case CLASP_CMP_ULT: return mlir::LLVM::ICmpPredicate::ult;
    case CLASP_CMP_ULE: return mlir::LLVM::ICmpPredicate::ule;
    case CLASP_CMP_UGT: return mlir::LLVM::ICmpPredicate::ugt;
    case CLASP_CMP_UGE: return mlir::LLVM::ICmpPredicate::uge;
    default: return mlir::LLVM::ICmpPredicate::eq;
    }
}

static mlir::LLVM::FCmpPredicate clasp_cmp_pred_fcmp(ClaspCmpPred p)
{
    switch (p) {
    case CLASP_CMP_FEQ: return mlir::LLVM::FCmpPredicate::oeq;
    case CLASP_CMP_FNE: return mlir::LLVM::FCmpPredicate::une;
    case CLASP_CMP_FLT: return mlir::LLVM::FCmpPredicate::olt;
    case CLASP_CMP_FLE: return mlir::LLVM::FCmpPredicate::ole;
    case CLASP_CMP_FGT: return mlir::LLVM::FCmpPredicate::ogt;
    case CLASP_CMP_FGE: return mlir::LLVM::FCmpPredicate::oge;
    default: return mlir::LLVM::FCmpPredicate::oeq;
    }
}
#endif
#endif
