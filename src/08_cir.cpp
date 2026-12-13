/*
 * 08_cir.cpp —— clasp IR(中间表示)
 *
 * 三层结构(和 VOX 的 internal/ir + cbackend 一样):
 *
 *     源码  --04_parse-->  AST  --本文件-->  CIR  --07_api-->  LLVM IR
 *                                            ↑
 *                                      可打印成文本,给人看
 *
 * 为什么要这一层:
 *   1. 可读 —— "claim x, value is 40" 比 "%t3 = alloca i32, align 4" 好懂
 *   2. 可换后端 —— 同一份 CIR 可以出 LLVM / C / 解释执行
 *   3. 稳定 —— 不受 LLVM 版本和文本语法变化影响
 *   4. 可验证 —— 能在这里写 verify,而不是等 clang 报错
 */
#ifdef CLASP_API

#include <string>
#include <vector>

/* ---- 值:SSA 临时量 ---- */
struct CirVal {
    int  id;
    Type *ty;
};

/* ---- 槽:可变局部变量(和 SSA 值区分开) ---- */
struct CirSlot {
    int   id;
    Type *ty;
    const char *name;
};

enum CirOp {
    CI_CONST,      /* t = const <imm>            */
    CI_LOAD,       /* t = load slot              */
    CI_STORE,      /* set slot, t                */
    CI_BINOP,      /* t = <op> a, b              */
    CI_CMP,        /* t = <op> a, b              */
    CI_CALL,       /* t = call f(a, b, ...)      */
    CI_MOVE,       /* t = move u(单纯拷贝)       */
};

struct CirInstr {
    CirOp  op;
    CirVal dst;         /* 结果(CI_STORE 不用) */
    CirVal a, b;        /* 操作数 */
    CirSlot slot;       /* load/store 的槽 */
    long long imm;      /* CI_CONST */
    int    bop;         /* 二元运算的种类(复用 Node kind) */
    const char *note;   /* 调试用:源码里的名字 */
};

struct CirBlock {
    std::string label;
    std::vector<CirInstr> instrs;
    /* 终结指令 */
    enum { T_NONE, T_RET, T_RET_VOID, T_JUMP, T_BRANCH } term = T_NONE;
    CirVal    retv{0, nullptr};
    std::string target;               /* T_JUMP */
    CirVal    cond{0, nullptr};       /* T_BRANCH */
    std::string iftrue, iffalse;
    bool        dead = false;   /* 不可达块(ret 之后),打印和降级都跳过 */
};

struct CirFunc {
    const char *name;
    Type  *ret;
    std::vector<CirSlot> params;
    std::vector<CirSlot> slots;    /* 所有槽(含参数),给打印用 */
    std::vector<CirBlock> blocks;     /* blocks[0] 是 entry */
    int nextval  = 1;
    int nextslot = 1;
    const char *ir_name;
    bool  is_c_abi;
};

/* 全局:CIR 不是一个"程序"而是一组函数,直接挂在 Func 上 */
struct CirProgram {
    std::vector<CirFunc> funcs;
};

static CirProgram g_cir;

/* ---- 构建工具 ---- */
static CirVal cir_newval(CirFunc &f, Type *t)
{
    CirVal v{f.nextval++, t};
    return v;
}

static CirSlot cir_newslot(CirFunc &f, Type *t, const char *name)
{
    CirSlot s{f.nextslot++, t, name};
    return s;
}

static CirInstr &cir_emit(CirBlock &b, CirOp op)
{
    CirInstr i{};
    i.op = op;
    b.instrs.push_back(i);
    return b.instrs.back();
}

/* ---- 打印:这是给人看的那一层 ---- */
static const char *cir_binop_name(int k)
{
    switch (k) {
    case ND_ADD: return "add";
    case ND_SUB: return "sub";
    case ND_MUL: return "mul";
    case ND_DIV: return "div";
    case ND_MOD: return "mod";
    case ND_AND: return "and";
    case ND_OR:  return "or";
    case ND_XOR: return "xor";
    case ND_SHL: return "shl";
    case ND_SHR: return "shr";
    default:     return "?";
    }
}

static const char *cir_cmp_name(int k)
{
    switch (k) {
    case ND_EQ: return "eq";
    case ND_NE: return "ne";
    case ND_LT: return "lt";
    case ND_LE: return "le";
    case ND_GT: return "gt";
    case ND_GE: return "ge";
    default:    return "?";
    }
}

static void cir_print_into(FILE *o, const CirProgram &p)
{
    for (size_t fi = 0; fi < p.funcs.size(); fi++) {
        const CirFunc &f = p.funcs[fi];
        fprintf(o, "func %s(", f.name);
        for (size_t i = 0; i < f.params.size(); i++) {
            if (i) fprintf(o, ", ");
            fprintf(o, "%s: %s", f.params[i].name ? f.params[i].name : "?",
                    type_name(f.params[i].ty));
        }
        fprintf(o, ") -> %s {\n", type_name(f.ret));

        for (size_t si = 0; si < f.slots.size(); si++)
            fprintf(o, "  slot %s : %s\n", f.slots[si].name ? f.slots[si].name : "?", type_name(f.slots[si].ty));
        for (size_t bi = 0; bi < f.blocks.size(); bi++) {
            const CirBlock &b = f.blocks[bi];
            if (b.dead) continue;
            fprintf(o, "%s:\n", b.label.c_str());
            for (size_t ii = 0; ii < b.instrs.size(); ii++) {
                const CirInstr &in = b.instrs[ii];
                fprintf(o, "    ");
                switch (in.op) {
                case CI_CONST:
                    fprintf(o, "t%d = const %lld", in.dst.id, in.imm);
                    break;
                case CI_LOAD:
                    fprintf(o, "t%d = load %s", in.dst.id, in.slot.name ? in.slot.name : "?");
                    break;
                case CI_STORE:
                    fprintf(o, "set %s, t%d", in.slot.name ? in.slot.name : "?", in.a.id);
                    break;
                case CI_BINOP:
                    fprintf(o, "t%d = %s t%d, t%d", in.dst.id, cir_binop_name(in.bop), in.a.id, in.b.id);
                    break;
                case CI_CMP:
                    fprintf(o, "t%d = %s t%d, t%d", in.dst.id, cir_cmp_name(in.bop), in.a.id, in.b.id);
                    break;
                case CI_CALL:
                    fprintf(o, "t%d = call %s(", in.dst.id, in.note ? in.note : "?");
                    fprintf(o, ")");
                    break;
                case CI_MOVE:
                    fprintf(o, "t%d = move t%d", in.dst.id, in.a.id);
                    break;
                }
                fprintf(o, "\n");
            }
            switch (b.term) {
            case CirBlock::T_RET:      fprintf(o, "    ret t%d\n", b.retv.id); break;
            case CirBlock::T_RET_VOID: fprintf(o, "    ret\n"); break;
            case CirBlock::T_JUMP:     fprintf(o, "    jump %s\n", b.target.c_str()); break;
            case CirBlock::T_BRANCH:
                fprintf(o, "    jump_if t%d, %s, %s\n", b.cond.id,
                        b.iftrue.c_str(), b.iffalse.c_str());
                break;
            default: break;
            }
        }
        fprintf(o, "}\n\n");
    }
}

#endif /* CLASP_API */
