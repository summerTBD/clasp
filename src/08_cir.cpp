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
 *
 * 两条约定(整套 lowering 都靠它们):
 *   - 槽(slot)代表源码变量,永远在栈上;没有 SSA/phi。
 *   - 结构体/数组这类聚合值,在 CIR 里的"值"是它的**地址**(指针),
 *     要按值用的时候(lowering)才 load 成聚合值。
 */
#ifdef CLASP_API

#include <map>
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
    bool  is_global = false;   /* 全局变量/静态变量:降级到 GlobalVariable */
};

/* 转换种类(和 LLVM 的指令名一一对应) */
enum CirCast { CV_TRUNC, CV_ZEXT, CV_SEXT, CV_BITCAST,
               CV_FPTOSI, CV_SITOFp, CV_PTRTOINT, CV_INTTOPTR,
               CV_FPTRUNC, CV_FPEXT, CV_FPTOUI, CV_UITOFp };

static const char *cir_cast_name(int k)
{
    switch (k) {
    case CV_TRUNC:    return "trunc";
    case CV_ZEXT:     return "zext";
    case CV_SEXT:     return "sext";
    case CV_BITCAST:  return "bitcast";
    case CV_FPTOSI:   return "fptosi";
    case CV_SITOFp:   return "sitofp";
    case CV_PTRTOINT: return "ptrtoint";
    case CV_INTTOPTR: return "inttoptr";
    case CV_FPTRUNC:  return "fptrunc";
    case CV_FPEXT:    return "fpext";
    case CV_FPTOUI:   return "fptoui";
    default:          return "uitofp";
    }
}

enum CirOp {
    CI_CONST,      /* t = <imm>                      */
    CI_LOAD,       /* t = load slot                  */
    CI_STORE,      /* set slot, t                    */
    CI_LOADP,      /* t = load *a                    */
    CI_STOREP,     /* *b = a                         */
    CI_GEP,        /* t = gep base, <field|index>    */
    CI_CAST,       /* t = <trunc|zext|sext|…> a      */
    CI_BINOP,      /* t = <op> a, b                  */
    CI_CMP,        /* t = <op> a, b                  */
    CI_CALL,       /* t = call $f(a, b, ...)         */
    CI_ICALL,      /* t = call a(b, ...)             */
    CI_STR,        /* t = ptr str @sN                */
    CI_NOT,        /* t = xor a, -1                  */
    CI_ALLOCA,     /* t = alloca <dst.ty>            */
    CI_MEMCPY,     /* memcpy(a <- b, imm)            */
    CI_MEMSET0,    /* memset(a, 0, imm)              */
    CI_FNADDR,     /* t = &$f                        */
};

struct CirInstr {
    CirOp  op;
    CirVal dst;         /* 结果(CI_STORE/CI_MEMCPY 不用) */
    CirVal a, b;        /* 操作数 */
    CirSlot slot;       /* load/store 的槽 */
    long long imm = 0;  /* CI_CONST 整数 / memcpy 长度 */
    double fimm = 0;    /* CI_CONST 浮点 */
    int    bop = 0;     /* 二元/比较运算的种类(复用 Node kind) */
    Type  *gep_ty = nullptr;  /* CI_GEP 的基类型(结构体或元素类型) */
    int    index = -1;        /* CI_GEP:>=0 是字段号,-2 是动态下标 */
    int    cast  = 0;         /* CI_CAST:CV_* */
    const char *callee = nullptr;  /* CI_CALL/CI_FNADDR 的目标符号 */

    /* --- 函数调用 --- */
    std::vector<CirVal> args;      /* 实参(每个都带类型,C 兼容需要) */
    Type  *callee_ret = nullptr;   /* 目标返回类型 */
    std::vector<Type *> callee_params;  /* 声明的形参类型(变参也要用它) */
    bool   callee_variadic = false;
    bool   callee_c_abi = false;   /* 目标是 extern "C":结构体要按 C ABI 降级 */

    /* --- 字符串常量 --- */
    int    strid = -1;             /* CI_STR:全局池下标 */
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
    int nextlabel = 1;                /* 自动生成的基本块名,必须唯一 */
    const char *ir_name;
    bool  is_c_abi;
};

/* 全局:CIR 不是一个"程序"而是一组函数,直接挂在 Func 上 */
struct CirProgram {
    std::vector<CirFunc> funcs;
};

static CirProgram g_cir;

/* 字符串常量池:同一个字面量只存一份 */
static std::vector<std::string> g_cir_strings;
static int cir_string_id(const char *s)
{
    for (size_t i = 0; i < g_cir_strings.size(); i++)
        if (g_cir_strings[i] == s) return (int)i;
    g_cir_strings.push_back(s);
    return (int)g_cir_strings.size() - 1;
}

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

/* 比较指令名带上符号性,和 QBE 一样:eq/ne/slt/sle/sgt/sge/ult/… */
static const char *cir_cmp_name(int k, bool un)
{
    switch (k) {
    case ND_EQ: return "eq";
    case ND_NE: return "ne";
    case ND_LT: return un ? "ult" : "slt";
    case ND_LE: return un ? "ule" : "sle";
    case ND_GT: return un ? "ugt" : "sgt";
    case ND_GE: return un ? "uge" : "sge";
    default:    return "?";
    }
}

/* 短类型名,写在结果后面当后缀:%=i32 add … */
static const char *cir_ty(Type *t)
{
    if (!t) return "void";
    switch (t->kind) {
    case TY_VOID:   return "void";
    case TY_I8:     return "i8";
    case TY_I16:    return "i16";
    case TY_I32:    return "i32";
    case TY_I64:    return "i64";
    case TY_F32:    return "f32";
    case TY_F64:    return "f64";
    case TY_PTR:    return "ptr";
    case TY_FUNC:   return "fn";
    case TY_STRUCT: return fmt(":%s", t->name);
    case TY_ARRAY:  return fmt("[%d x %s]", t->alen, cir_ty(t->base));
    default:        return "?";
    }
}

/* 操作数:整数常量直接内联(和 QBE 一样),其它临时量写成 %tN */
static void cir_operand(FILE *o, const std::map<int, long long> &consts, CirVal v)
{
    auto it = consts.find(v.id);
    if (it != consts.end()) fprintf(o, "%lld", it->second);
    else                    fprintf(o, "%%t%d", v.id);
}

static void cir_print_into(FILE *o, const CirProgram &p)
{
    for (size_t fi = 0; fi < p.funcs.size(); fi++) {
        const CirFunc &f = p.funcs[fi];
        fprintf(o, "function %s $%s(", cir_ty(f.ret), f.name);
        for (size_t i = 0; i < f.params.size(); i++) {
            if (i) fprintf(o, ", ");
            fprintf(o, "%s %%%s", cir_ty(f.params[i].ty),
                    f.params[i].name ? f.params[i].name : "p");
        }
        fprintf(o, ") {\n");

        /* 非参数槽:栈上分配 */
        for (size_t si = 0; si < f.slots.size(); si++) {
            const CirSlot &s = f.slots[si];
            if (s.is_global) {
                fprintf(o, "    global %%%s =%s\n", s.name ? s.name : "?", cir_ty(s.ty));
                continue;
            }
            bool is_param = false;
            for (size_t k = 0; k < f.params.size(); k++)
                if (f.params[k].id == s.id) is_param = true;
            if (is_param) continue;
            fprintf(o, "    %%%s =%s alloc4 %d\n", s.name ? s.name : "?",
                    cir_ty(s.ty), s.ty ? (int)s.ty->size : 0);
        }

        for (size_t bi = 0; bi < f.blocks.size(); bi++) {
            const CirBlock &b = f.blocks[bi];
            if (b.dead) continue;
            fprintf(o, "@%s\n", b.label.c_str());

            std::map<int, long long> consts;
            for (size_t ii = 0; ii < b.instrs.size(); ii++) {
                const CirInstr &ci = b.instrs[ii];
                if (ci.op != CI_CONST || !ci.dst.ty) continue;
                if (ci.dst.ty->kind == TY_F32 || ci.dst.ty->kind == TY_F64) continue;
                if (ci.dst.ty->kind == TY_PTR) continue;
                consts[ci.dst.id] = ci.imm;
            }

            for (size_t ii = 0; ii < b.instrs.size(); ii++) {
                const CirInstr &in = b.instrs[ii];
                switch (in.op) {
                case CI_CONST:
                    if (consts.count(in.dst.id)) continue;   /* 整数常量内联 */
                    if (in.dst.ty && in.dst.ty->kind == TY_PTR)
                        fprintf(o, "    %%t%d =ptr null\n", in.dst.id);
                    else if (in.dst.ty && (in.dst.ty->kind == TY_F32 || in.dst.ty->kind == TY_F64))
                        fprintf(o, "    %%t%d =%s %g\n", in.dst.id, cir_ty(in.dst.ty), in.fimm);
                    else
                        fprintf(o, "    %%t%d =%s %lld\n", in.dst.id, cir_ty(in.dst.ty), in.imm);
                    break;
                case CI_LOAD:
                    fprintf(o, "    %%t%d =%s load %%%s\n", in.dst.id, cir_ty(in.dst.ty),
                            in.slot.name ? in.slot.name : "?");
                    break;
                case CI_STORE:
                    fprintf(o, "    store ");
                    cir_operand(o, consts, in.a);
                    fprintf(o, ", %%%s\n", in.slot.name ? in.slot.name : "?");
                    break;
                case CI_LOADP:
                    fprintf(o, "    %%t%d =%s load *", in.dst.id, cir_ty(in.dst.ty));
                    cir_operand(o, consts, in.a);
                    fprintf(o, "\n");
                    break;
                case CI_STOREP:
                    fprintf(o, "    store ");
                    cir_operand(o, consts, in.a);
                    fprintf(o, ", *");
                    cir_operand(o, consts, in.b);
                    fprintf(o, "\n");
                    break;
                case CI_GEP:
                    fprintf(o, "    %%t%d =ptr ", in.dst.id);
                    fprintf(o, "%s ", in.index >= 0 ? "member" : "index");
                    cir_operand(o, consts, in.a);
                    if (in.index >= 0) {
                        fprintf(o, ", %d", in.index);
                    } else {
                        fprintf(o, ", ");
                        cir_operand(o, consts, in.b);
                    }
                    fprintf(o, "\n");
                    break;
                case CI_CAST:
                    fprintf(o, "    %%t%d =%s %s ", in.dst.id, cir_ty(in.dst.ty),
                            cir_cast_name(in.cast));
                    cir_operand(o, consts, in.a);
                    fprintf(o, "\n");
                    break;
                case CI_BINOP:
                    fprintf(o, "    %%t%d =%s %s ", in.dst.id, cir_ty(in.dst.ty),
                            cir_binop_name(in.bop));
                    cir_operand(o, consts, in.a);
                    fprintf(o, ", ");
                    cir_operand(o, consts, in.b);
                    fprintf(o, "\n");
                    break;
                case CI_CMP:
                    fprintf(o, "    %%t%d =%s %s ", in.dst.id, cir_ty(in.dst.ty),
                            cir_cmp_name(in.bop, type_is_unsigned(in.a.ty)));
                    cir_operand(o, consts, in.a);
                    fprintf(o, ", ");
                    cir_operand(o, consts, in.b);
                    fprintf(o, "\n");
                    break;
                case CI_CALL: {
                    fprintf(o, "    %%t%d =%s call $%s(", in.dst.id, cir_ty(in.dst.ty),
                            in.callee ? in.callee : "?");
                    for (size_t k = 0; k < in.args.size(); k++) {
                        if (k) fprintf(o, ", ");
                        fprintf(o, "%s ", cir_ty(in.args[k].ty));
                        cir_operand(o, consts, in.args[k]);
                    }
                    fprintf(o, ")\n");
                    break;
                }
                case CI_ICALL: {
                    fprintf(o, "    %%t%d =%s icall ", in.dst.id, cir_ty(in.dst.ty));
                    cir_operand(o, consts, in.a);
                    fprintf(o, "(");
                    for (size_t k = 0; k < in.args.size(); k++) {
                        if (k) fprintf(o, ", ");
                        fprintf(o, "%s ", cir_ty(in.args[k].ty));
                        cir_operand(o, consts, in.args[k]);
                    }
                    fprintf(o, ")\n");
                    break;
                }
                case CI_STR:
                    fprintf(o, "    %%t%d =ptr str @s%d\n", in.dst.id, in.strid);
                    break;
                case CI_NOT:
                    fprintf(o, "    %%t%d =%s not ", in.dst.id, cir_ty(in.dst.ty));
                    cir_operand(o, consts, in.a);
                    fprintf(o, "\n");
                    break;
                case CI_ALLOCA:
                    fprintf(o, "    %%t%d =%s alloca\n", in.dst.id, cir_ty(in.dst.ty));
                    break;
                case CI_MEMCPY:
                    fprintf(o, "    memcpy *");
                    cir_operand(o, consts, in.a);
                    fprintf(o, " <- *");
                    cir_operand(o, consts, in.b);
                    fprintf(o, ", %lld\n", in.imm);
                    break;
                case CI_MEMSET0:
                    fprintf(o, "    memset *");
                    cir_operand(o, consts, in.a);
                    fprintf(o, ", 0, %lld\n", in.imm);
                    break;
                case CI_FNADDR:
                    fprintf(o, "    %%t%d =ptr $%s\n", in.dst.id, in.callee ? in.callee : "?");
                    break;
                }
            }

            switch (b.term) {
            case CirBlock::T_RET:
                fprintf(o, "    ret ");
                cir_operand(o, consts, b.retv);
                fprintf(o, "\n");
                break;
            case CirBlock::T_RET_VOID: fprintf(o, "    ret\n"); break;
            case CirBlock::T_JUMP:     fprintf(o, "    jmp @%s\n", b.target.c_str()); break;
            case CirBlock::T_BRANCH:
                fprintf(o, "    jnz ");
                cir_operand(o, consts, b.cond);
                fprintf(o, ", @%s, @%s\n", b.iftrue.c_str(), b.iffalse.c_str());
                break;
            default: break;
            }
        }
        fprintf(o, "}\n\n");
    }
}

#endif /* CLASP_API */
