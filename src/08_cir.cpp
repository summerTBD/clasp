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
    CI_ANY_PACK,   /* t = pack scalar a into any    */
    CI_ANY_UNPACK, /* t = unbox any a into scalar   */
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
    CI_ATOMIC_LOAD,  /* dst = atomic load *a (imm=order) */
    CI_ATOMIC_STORE, /* atomic store *a <- b (imm=order) */
    CI_ATOMIC_RMW,   /* dst = atomicrmw bop *a, b (imm=order) */
    CI_ATOMIC_CAS    /* dst = bool cmpxchg *a, b, args[0] (imm=order) */
};

struct CirInstr {
    CirOp  op;
    int    id = 0;            /* 稳定锚点:每条 CIR 指令一个 */
    const char *loc_file = nullptr;
    int    loc_line = 0;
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
    int nextinstr = 1;                /* 指令锚点 */
    const char *file = nullptr;
    int    line = 0;
    const char *ir_name;
    bool  is_c_abi;
};

/* 全局:CIR 不是一个"程序"而是一组函数,直接挂在 Func 上 */
struct CirProgram {
    std::vector<CirFunc> funcs;
};

static CirProgram g_cir;
static CirFunc *g_cir_emit_func = nullptr;
static const char *g_cir_cur_file = "?";
static int g_cir_cur_line = 0;

/* 用 RAII 维护当前 AST 节点的位置：递归生成子表达式后恢复父节点位置。 */
struct CirLocGuard {
    const char *prev_file;
    int prev_line;
    explicit CirLocGuard(Node *n) {
        prev_file = g_cir_cur_file;
        prev_line = g_cir_cur_line;
        if (n) {
            if (n->file) g_cir_cur_file = n->file;
            if (n->line > 0) g_cir_cur_line = n->line;
        }
    }
    ~CirLocGuard() {
        g_cir_cur_file = prev_file;
        g_cir_cur_line = prev_line;
    }
};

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
    if (g_cir_emit_func) i.id = g_cir_emit_func->nextinstr++;
    i.loc_file = g_cir_cur_file;
    i.loc_line = g_cir_cur_line;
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
    case TY_RUNE:   return "i32";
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
                if (in.id != 0)
                    fprintf(o, "    ; @cir #%d %s:%d\n", in.id,
                            in.loc_file ? in.loc_file : "?", in.loc_line);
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
                case CI_ANY_PACK:
                    fprintf(o, "    %%t%d =any pack ", in.dst.id);
                    cir_operand(o, consts, in.a);
                    fprintf(o, "\n");
                    break;
                case CI_ANY_UNPACK:
                    fprintf(o, "    %%t%d =%s any_unpack ", in.dst.id, cir_ty(in.dst.ty));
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
                /* 原子指令由 lowering 直接消费；文本 CIR dump 暂时不展开。 */
                case CI_ATOMIC_LOAD:
                case CI_ATOMIC_STORE:
                case CI_ATOMIC_RMW:
                case CI_ATOMIC_CAS:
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

/* 类型视图兼容: CIR 的 SSA 值在 builder 里可能被同一 id 重新标注为同宽
 * 整数(view)或另一种指针类型(指针互转不产生 LLVM 指令)。 */
static bool cir_verify_view_ok(Type *a, Type *b)
{
    if (type_eq(a, b)) return true;
    if (!a || !b) return false;
    if (is_int(a) && is_int(b) && a->size == b->size) return true;
    /* rune 和 4 字节整数在 CIR 中也可能共享同一个 SSA id。 */
    if ((a->kind == TY_RUNE && b->kind == TY_I32) ||
        (b->kind == TY_RUNE && a->kind == TY_I32)) return true;
    if (a->kind == TY_PTR && b->kind == TY_PTR) return true;
    /* CIR 的聚合"值"就是它的地址：同一个 id 可以按 struct 值使用，
     * 也可以按 struct* 指针使用。 */
    if (a->kind == TY_STRUCT && b->kind == TY_PTR && type_eq(b->base, a)) return true;
    if (b->kind == TY_STRUCT && a->kind == TY_PTR && type_eq(a->base, b)) return true;
    return false;
}

static bool cir_verify_float(Type *t)
{
    return t && (t->kind == TY_F32 || t->kind == TY_F64);
}

static bool cir_verify_ptr_to(Type *p, Type *v)
{
    if (!p) return false;
    if (p->kind == TY_PTR) return cir_verify_view_ok(p->base, v);
    /* 聚合值本身就是地址，没有额外的 * 指针值。 */
    if (p->kind == TY_STRUCT) return cir_verify_view_ok(p, v);
    return false;
}

/* CIR 自己的轻量校验:LLVM verifyModule 只能在后端降级之后检查 LLVM
 * 合法性，不能检查 CIR 的槽/标签/终结符约定。这里在降级之前检查
 * 结构性不变量，错误直接报成内部编译器错误，避免默默生成错误 IR。 */
static void cir_verify_program(const CirProgram &p)
{
    for (size_t fi = 0; fi < p.funcs.size(); fi++) {
        const CirFunc &f = p.funcs[fi];
        const char *fname = f.name ? f.name : "?";
        if (f.blocks.empty()) die("cir verify: function %s has no entry block", fname);

        std::map<std::string, int> labels;
        for (size_t bi = 0; bi < f.blocks.size(); bi++) {
            const CirBlock &b = f.blocks[bi];
            if (b.label.empty()) die("cir verify: function %s has an empty block label", fname);
            if (labels.count(b.label)) die("cir verify: function %s has duplicate block %s", fname, b.label.c_str());
            labels[b.label] = (int)bi;
        }

        std::map<int, int> slots;
        for (size_t si = 0; si < f.slots.size(); si++) {
            const CirSlot &s = f.slots[si];
            if (s.id <= 0) die("cir verify: function %s has an invalid slot id", fname);
            if (slots.count(s.id)) die("cir verify: function %s has duplicate slot %d", fname, s.id);
            if (!s.ty) die("cir verify: function %s slot %d has no type", fname, s.id);
            slots[s.id] = 1;
        }
        for (size_t pi = 0; pi < f.params.size(); pi++)
            if (!slots.count(f.params[pi].id))
                die("cir verify: function %s parameter %d has no slot", fname, f.params[pi].id);

        if (f.blocks[0].dead) die("cir verify: function %s entry block is dead", fname);
        /* CFG 可达性与支配关系。CIR 的值是函数作用域，但定义仍必须支配
         * 所有使用；LLVM verifier 最终会查，提前在 CIR 层报错更容易定位。 */
        const int nb = (int)f.blocks.size();
        std::vector<std::vector<int>> preds((size_t)nb);
        for (int bi = 0; bi < nb; bi++) {
            const CirBlock &b = f.blocks[(size_t)bi];
            if (b.dead) continue;
            auto add_edge = [&](const std::string &to) {
                auto it = labels.find(to);
                if (it == labels.end()) return;
                int ti = it->second;
                if (!f.blocks[(size_t)ti].dead) preds[(size_t)ti].push_back(bi);
            };
            if (b.term == CirBlock::T_JUMP) add_edge(b.target);
            else if (b.term == CirBlock::T_BRANCH) { add_edge(b.iftrue); add_edge(b.iffalse); }
        }
        std::vector<char> reachable((size_t)nb, 0);
        std::vector<int> work;
        reachable[0] = 1;
        work.push_back(0);
        while (!work.empty()) {
            int bi = work.back(); work.pop_back();
            const CirBlock &b = f.blocks[(size_t)bi];
            auto visit = [&](const std::string &to) {
                auto it = labels.find(to);
                if (it == labels.end()) return;
                int ti = it->second;
                if (!f.blocks[(size_t)ti].dead && !reachable[(size_t)ti]) {
                    reachable[(size_t)ti] = 1;
                    work.push_back(ti);
                }
            };
            if (b.term == CirBlock::T_JUMP) visit(b.target);
            else if (b.term == CirBlock::T_BRANCH) { visit(b.iftrue); visit(b.iffalse); }
        }
        std::vector<std::vector<char>> dom((size_t)nb, std::vector<char>((size_t)nb, 0));
        for (int bi = 0; bi < nb; bi++) {
            if (!reachable[(size_t)bi]) continue;
            for (int j = 0; j < nb; j++) dom[(size_t)bi][(size_t)j] = 1;
        }
        bool dom_changed = true;
        while (dom_changed) {
            dom_changed = false;
            for (int bi = 1; bi < nb; bi++) {
                if (!reachable[(size_t)bi]) continue;
                std::vector<char> nd((size_t)nb, 1);
                bool saw_pred = false;
                for (size_t pi = 0; pi < preds[(size_t)bi].size(); pi++) {
                    int p = preds[(size_t)bi][pi];
                    if (!reachable[(size_t)p]) continue;
                    saw_pred = true;
                    for (int j = 0; j < nb; j++)
                        if (!dom[(size_t)p][(size_t)j]) nd[(size_t)j] = 0;
                }
                if (!saw_pred) for (int j = 0; j < nb; j++) nd[(size_t)j] = 0;
                nd[(size_t)bi] = 1;
                if (nd != dom[(size_t)bi]) {
                    dom[(size_t)bi] = nd;
                    dom_changed = true;
                }
            }
        }

        std::map<int, Type *> defs;
        std::map<int, int> def_block;
        int cur_bi = -1;
        auto use = [&](const CirVal &v) {
            if (v.id > 0) {
                auto it = defs.find(v.id);
                if (it == defs.end())
                    die("cir verify: function %s uses undefined value %%t%d", fname, v.id);
                int db = def_block[v.id];
                if (cur_bi >= 0 && db != cur_bi && !(reachable[(size_t)cur_bi] &&
                    reachable[(size_t)db] && dom[(size_t)db][(size_t)cur_bi]))
                    die("cir verify: function %s value %%t%d does not dominate its use", fname, v.id);
                if (!v.ty || !cir_verify_view_ok(it->second, v.ty))
                    die("cir verify: function %s uses %%t%d with a mismatched type", fname, v.id);
            }
            if (v.id < 0 && !slots.count(-v.id))
                die("cir verify: function %s uses unknown slot %d", fname, -v.id);
            if (v.id < 0 && !v.ty)
                die("cir verify: function %s uses a slot address without a type", fname);
        };
        for (size_t bi = 0; bi < f.blocks.size(); bi++) {
            const CirBlock &b = f.blocks[bi];
            if (b.dead) continue;
            cur_bi = (int)bi;
            if (b.term == CirBlock::T_NONE)
                die("cir verify: function %s block %s has no terminator", fname, b.label.c_str());

            for (size_t ii = 0; ii < b.instrs.size(); ii++) {
                const CirInstr &in = b.instrs[ii];
                g_diag_cir_id = in.id;
                g_diag_cir_file = in.loc_file;
                g_diag_cir_line = in.loc_line;
                use(in.a);
                use(in.b);
                for (size_t ai = 0; ai < in.args.size(); ai++) use(in.args[ai]);

                if (in.op == CI_LOAD || in.op == CI_STORE) {
                    if (in.slot.id <= 0 || !slots.count(in.slot.id))
                        die("cir verify: function %s uses unknown load/store slot %d", fname, in.slot.id);
                } else if (in.op == CI_STR) {
                    if (in.strid < 0 || in.strid >= (int)g_cir_strings.size())
                        die("cir verify: function %s uses invalid string id %d", fname, in.strid);
                } else if (in.op == CI_CALL) {
                    if (!in.callee) die("cir verify: function %s has a call without callee", fname);
                    if (in.args.size() < in.callee_params.size())
                        die("cir verify: function %s call %s has too few arguments", fname, in.callee);
                    if (!in.callee_variadic && in.args.size() != in.callee_params.size())
                        die("cir verify: function %s call %s has wrong argument count", fname, in.callee);
                } else if (in.op == CI_ICALL) {
                    if (in.args.size() < in.callee_params.size())
                        die("cir verify: function %s indirect call has too few arguments", fname);
                } else if (in.op == CI_FNADDR) {
                    if (!in.callee) die("cir verify: function %s has a function address without target", fname);
                } else if (in.op == CI_GEP) {
                    if (!in.gep_ty) die("cir verify: function %s has GEP without base type", fname);
                    if (in.index < -2) die("cir verify: function %s has invalid GEP index", fname);
                } else if (in.op == CI_ALLOCA) {
                    if (!in.dst.ty || in.dst.ty->kind == TY_VOID)
                        die("cir verify: function %s has an untyped alloca", fname);
                }
                if (in.dst.id > 0 && !in.dst.ty)
                    die("cir verify: function %s instruction %d has no result type", fname, (int)in.op);

                /* 类型约定与 07_api.cpp 的 CIR -> LLVM lowering 对齐。
                 * 这里只验 CIR 自己的契约；最终 LLVM 类型由 verifyModule 再验。 */
                if (in.op == CI_LOAD) {
                    if (!type_eq(in.dst.ty, in.slot.ty))
                        die("cir verify: function %s load result does not match slot type", fname);
                } else if (in.op == CI_STORE) {
                    if (!cir_verify_view_ok(in.a.ty, in.slot.ty))
                        die("cir verify: function %s store value does not match slot type", fname);
                } else if (in.op == CI_LOADP) {
                    if (!cir_verify_ptr_to(in.a.ty, in.dst.ty))
                        die("cir verify: function %s load pointer type mismatch", fname);
                } else if (in.op == CI_STOREP) {
                    if (!cir_verify_ptr_to(in.b.ty, in.a.ty))
                        die("cir verify: function %s store pointer type mismatch", fname);
                } else if (in.op == CI_ATOMIC_LOAD) {
                    if (!cir_verify_ptr_to(in.a.ty, in.dst.ty) || !is_int(in.dst.ty))
                        die("cir verify: function %s atomic load type mismatch", fname);
                } else if (in.op == CI_ATOMIC_STORE) {
                    if (!cir_verify_ptr_to(in.a.ty, in.b.ty) || !is_int(in.b.ty))
                        die("cir verify: function %s atomic store type mismatch", fname);
                } else if (in.op == CI_ATOMIC_RMW) {
                    if (!cir_verify_ptr_to(in.a.ty, in.dst.ty) ||
                        !cir_verify_view_ok(in.b.ty, in.dst.ty) || !is_int(in.dst.ty))
                        die("cir verify: function %s atomic rmw type mismatch", fname);
                } else if (in.op == CI_ATOMIC_CAS) {
                    if (!cir_verify_ptr_to(in.a.ty, in.b.ty) ||
                        in.args.size() != 1 ||
                        !cir_verify_view_ok(in.args[0].ty, in.b.ty) ||
                        !is_int(in.b.ty) || !in.dst.ty || !is_int(in.dst.ty))
                        die("cir verify: function %s atomic compare-exchange type mismatch", fname);
                } else if (in.op == CI_BINOP) {
                    if (!cir_verify_view_ok(in.a.ty, in.b.ty) ||
                        !cir_verify_view_ok(in.dst.ty, in.a.ty) || !in.a.ty ||
                        !(is_int(in.a.ty) || cir_verify_float(in.a.ty)))
                        die("cir verify: function %s binary operand/result type mismatch", fname);
                } else if (in.op == CI_CMP) {
                    if (!cir_verify_view_ok(in.a.ty, in.b.ty) || !in.dst.ty ||
                        !is_int(in.dst.ty))
                        die("cir verify: function %s compare operand/result type mismatch", fname);
                } else if (in.op == CI_NOT) {
                    if (!is_int(in.dst.ty) || !cir_verify_view_ok(in.dst.ty, in.a.ty))
                        die("cir verify: function %s bitwise-not type mismatch", fname);
                } else if (in.op == CI_GEP) {
                    if (!in.dst.ty || in.dst.ty->kind != TY_PTR)
                        die("cir verify: function %s GEP result must be a pointer", fname);
                    if (in.index >= 0 &&
                        (in.index >= (int)in.gep_ty->fields.size()))
                        die("cir verify: function %s GEP field index %d out of range", fname, in.index);
                } else if (in.op == CI_CAST) {
                    Type *from = in.a.ty;
                    Type *to = in.dst.ty;
                    bool ok = false;
                    switch (in.cast) {
                    case CV_TRUNC:
                        ok = is_int(from) && is_int(to) && to->size < from->size; break;
                    case CV_ZEXT:
                    case CV_SEXT:
                        ok = is_int(from) && is_int(to) && to->size > from->size; break;
                    case CV_BITCAST:
                        ok = from && to && from->size == to->size; break;
                    case CV_FPTOSI:
                    case CV_FPTOUI:
                        ok = cir_verify_float(from) && is_int(to); break;
                    case CV_SITOFp:
                    case CV_UITOFp:
                        ok = is_int(from) && cir_verify_float(to); break;
                    case CV_PTRTOINT:
                        ok = from && from->kind == TY_PTR && is_int(to); break;
                    case CV_INTTOPTR:
                        ok = is_int(from) && to && to->kind == TY_PTR; break;
                    case CV_FPTRUNC:
                        ok = cir_verify_float(from) && cir_verify_float(to) && to->size < from->size; break;
                    case CV_FPEXT:
                        ok = cir_verify_float(from) && cir_verify_float(to) && to->size > from->size; break;
                    default:
                        die("cir verify: function %s has unknown cast kind %d", fname, in.cast);
                    }
                    if (!ok)
                        die("cir verify: function %s cast kind %d has mismatched types", fname, in.cast);
                } else if (in.op == CI_CALL || in.op == CI_ICALL) {
                    if (!in.callee_ret || !in.dst.ty ||
                        !cir_verify_view_ok(in.dst.ty, in.callee_ret))
                        die("cir verify: function %s call result type does not match callee return", fname);
                    for (size_t k = 0; k < in.callee_params.size(); k++)
                        if (!cir_verify_view_ok(in.args[k].ty, in.callee_params[k]))
                            die("cir verify: function %s call argument %d type mismatch", fname, (int)k);
                } else if (in.op == CI_STR) {
                    if (!in.dst.ty || in.dst.ty->kind != TY_PTR || !in.dst.ty->base ||
                        !is_int(in.dst.ty->base) || in.dst.ty->base->size != 1)
                        die("cir verify: function %s string result must be a byte pointer", fname);
                } else if (in.op == CI_MEMCPY || in.op == CI_MEMSET0) {
                    if (!in.a.ty || (in.op == CI_MEMCPY && !in.b.ty) || in.imm < 0)
                        die("cir verify: function %s has a memory operation with bad type/size", fname);
                }

                if (in.dst.id > 0) {
                    if (defs.count(in.dst.id))
                        die("cir verify: function %s defines %%t%d twice", fname, in.dst.id);
                    defs[in.dst.id] = in.dst.ty;
                    def_block[in.dst.id] = cur_bi;
                } else if (in.dst.id < 0) {
                    die("cir verify: function %s has a negative destination id", fname);
                }
                g_diag_cir_id = 0;
            }

            if (b.term == CirBlock::T_RET) {
                use(b.retv);
                if (f.ret && f.ret->kind != TY_VOID &&
                    (!b.retv.ty || !cir_verify_view_ok(b.retv.ty, f.ret)))
                    die("cir verify: function %s return value type mismatch", fname);
            }
            if (b.term == CirBlock::T_BRANCH) {
                use(b.cond);
                if (!b.cond.ty || !is_int(b.cond.ty))
                    die("cir verify: function %s branch condition is not an integer", fname);
                if (!labels.count(b.iftrue) || !labels.count(b.iffalse))
                    die("cir verify: function %s branch target missing", fname);
            }
            if (b.term == CirBlock::T_JUMP && !labels.count(b.target))
                die("cir verify: function %s jump target %s missing", fname, b.target.c_str());
        }
    }
    g_diag_cir_id = 0;
}

#endif /* CLASP_API */
