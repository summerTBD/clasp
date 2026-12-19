/*
 * 07_api.cpp —— AST -> CIR -> LLVM IR
 *
 * 这一层只做"翻译",不做优化。CIR 的定义在 08_cir.cpp。
 * 只有定义了 CLASP_API 时才编译本文件。
 *
 * 约定:
 *   - 源码变量一律是槽(栈上),没有 SSA/phi;
 *   - 结构体/数组的"值"是它的地址,按值用的地方才 load 成聚合值;
 *   - 所有类型提升在 CIR 这一层做完,lowering 只负责照抄成指令。
 */
#ifdef CLASP_API

#include <map>
#include <string>
#include <vector>

#ifdef CLASP_WITH_MLIR
static bool mlir_poc_emit(const char *path);
#endif

/* ========================================================================
 * 第一段:AST -> CIR
 * ===================================================================== */

struct CirCtx {
    CirFunc *f;
    CirBlock *b;                                  /* 当前块 */
    Func    *src;                                 /* 源码函数(查 uses_result) */
    std::map<const Local *, CirSlot> slots;       /* 源码变量 -> 槽 */
    std::vector<std::string> brk;                 /* break 目标 */
    std::vector<std::string> cont;                /* continue 目标 */
    std::vector<std::vector<Node *>> dscopes;     /* 各作用域的 defer 语句(退出时逆序展开) */
    std::vector<size_t> loop_scope;               /* 进入循环时的作用域深度 */
};

static CirVal cir_expr(CirCtx &c, Node *n);
static CirVal cir_addr(CirCtx &c, Node *n);
static void   cir_stmt(CirCtx &c, Node *n);
static void   cir_flush(CirCtx &c, size_t from);

static bool cir_fp(Type *t)
{
    return t && (t->kind == TY_F32 || t->kind == TY_F64);
}

/* Runtime tags stored in the first word of `any`. Keep these stable/unique for
 * every scalar type accepted by is_any_boxable(). */
enum {
    ANY_TAG_NONE = 0,
    ANY_TAG_I8   = 1,
    ANY_TAG_U8   = 2,
    ANY_TAG_I16  = 3,
    ANY_TAG_U16  = 4,
    ANY_TAG_I32  = 5,
    ANY_TAG_U32  = 6,
    ANY_TAG_I64  = 7,
    ANY_TAG_U64  = 8,
    ANY_TAG_F32  = 9,
    ANY_TAG_F64  = 10,
    ANY_TAG_BOOL = 11,
    ANY_TAG_RUNE = 12
};

static int api_any_tag(Type *t)
{
    if (!t) return ANY_TAG_NONE;
    if (t->is_bool) return ANY_TAG_BOOL;
    switch (t->kind) {
    case TY_I8:  return t->is_unsigned ? ANY_TAG_U8  : ANY_TAG_I8;
    case TY_I16: return t->is_unsigned ? ANY_TAG_U16 : ANY_TAG_I16;
    case TY_I32: return t->is_unsigned ? ANY_TAG_U32 : ANY_TAG_I32;
    case TY_I64: return t->is_unsigned ? ANY_TAG_U64 : ANY_TAG_I64;
    case TY_F32: return ANY_TAG_F32;
    case TY_F64: return ANY_TAG_F64;
    case TY_RUNE: return ANY_TAG_RUNE;
    default: return ANY_TAG_NONE;
    }
}

/* 自动生成的基本块名:必须唯一(用块个数当后缀会和嵌套表达式撞车) */
static std::string cir_label(CirCtx &c, const char *prefix)
{
    return std::string(prefix) + std::to_string(c.f->nextlabel++);
}

static CirVal cir_num(CirCtx &c, long long v, Type *t)
{
    if (!t) t = &ty_i32;
    CirVal d = cir_newval(*c.f, t);
    CirInstr &in = cir_emit(*c.b, CI_CONST);
    in.dst = d;
    in.imm = v;
    return d;
}

static CirVal cir_fnum(CirCtx &c, double v, Type *t)
{
    CirVal d = cir_newval(*c.f, t);
    CirInstr &in = cir_emit(*c.b, CI_CONST);
    in.dst  = d;
    in.fimm = v;
    return d;
}

/* ---- 槽登记 ---- */
static CirSlot cir_slot_new(CirCtx &c, Local *l, Type *ty, const char *name, bool global)
{
    CirSlot s = cir_newslot(*c.f, ty, name);
    s.is_global = global;
    c.f->slots.push_back(s);
    if (l) c.slots[l] = s;
    return s;
}

/* 全局/静态变量用解析器给的符号名(去掉 @),普通局部变量用源码名 */
static const char *cir_local_slot_name(Local *l, const char *fallback)
{
    if (l && l->is_static && l->ir) return l->ir[0] == '@' ? l->ir + 1 : l->ir;
    return fallback;
}

/* 变量 -> 槽。不在函数局部表里的就是全局变量。 */
static CirSlot cir_var_slot(CirCtx &c, Node *n)
{
    auto it = c.slots.find(n->local);
    if (it != c.slots.end()) return it->second;
    return cir_slot_new(c, n->local, n->ty,
                        cir_local_slot_name(n->local, n->name), true);
}

static CirSlot cir_decl_slot(CirCtx &c, Node *n)
{
    auto it = c.slots.find(n->local);
    if (it != c.slots.end()) return it->second;
    return cir_slot_new(c, n->local, n->local ? n->local->ty : n->ty,
                        cir_local_slot_name(n->local, n->name),
                        n->local ? n->local->is_static : true);
}

/* ---- 类型转换 ---- */
static CirVal cir_cast1(CirCtx &c, CirVal v, Type *to, int kind)
{
    CirVal d = cir_newval(*c.f, to);
    CirInstr &in = cir_emit(*c.b, CI_CAST);
    in.dst  = d;
    in.a    = v;
    in.cast = kind;
    return d;
}

/* Scalar -> any: emit a stack temp of the any aggregate and return its address
 * as the aggregate value (the same convention as struct variables/calls). */
static CirVal cir_any_pack(CirCtx &c, CirVal v, Type *to)
{
    CirVal d = cir_newval(*c.f, to);
    CirInstr &in = cir_emit(*c.b, CI_ANY_PACK);
    in.dst = d;
    in.a   = v;
    return d;
}

/* any -> scalar: narrow CIR op; the LLVM lowering checks the tag and traps on
 * a mismatch before extracting the payload. */
static CirVal cir_any_unpack(CirCtx &c, CirVal v, Type *to)
{
    CirVal d = cir_newval(*c.f, to);
    CirInstr &in = cir_emit(*c.b, CI_ANY_UNPACK);
    in.dst = d;
    in.a   = v;
    return d;
}

static CirVal cir_cast_to(CirCtx &c, CirVal v, Type *to)
{
    if (!to || !v.ty) return v;
    if (to->kind == TY_VOID) return v;
    /* Built-in any boxing/unboxing. Check before the aggregate early returns:
     * any is represented as a TY_STRUCT aggregate. */
    if (to->is_any) {
        if (v.ty->is_any) return v;
        if (is_any_boxable(v.ty)) return cir_any_pack(c, v, to);
        return v;
    }
    if (v.ty->is_any) {
        if (to->is_any) return v;
        if (is_any_boxable(to)) return cir_any_unpack(c, v, to);
        return v;
    }
    if (to->kind == TY_STRUCT || to->kind == TY_ARRAY) return v;
    if (v.ty->kind == TY_STRUCT || v.ty->kind == TY_ARRAY) return v;
    if (v.ty->kind == TY_FUNC || to->kind == TY_FUNC) return v;

    /* bool:任何非零赋值都归一化成 1(和 C 的 _Bool 一样) */
    if (to->is_bool) {
        if (v.ty->is_bool) {
            if (v.ty->kind == to->kind) return v;
            if (v.ty->size < to->size) return cir_cast1(c, v, to, CV_ZEXT);
            if (v.ty->size > to->size) return cir_cast1(c, v, to, CV_TRUNC);
            return CirVal{v.id, to};
        }
        CirVal z = cir_fp(v.ty) ? cir_fnum(c, 0.0, v.ty) : cir_num(c, 0, v.ty);
        CirVal d = cir_newval(*c.f, to);
        CirInstr &in = cir_emit(*c.b, CI_CMP);
        in.dst = d;
        in.a   = v;
        in.b   = z;
        in.bop = ND_NE;
        return d;
    }

    bool vf = cir_fp(v.ty), tf = cir_fp(to);
    bool vp = v.ty->kind == TY_PTR, tp = to->kind == TY_PTR;

    if (vp || tp) {
        if (vp && tp) return CirVal{v.id, to};   /* 指针互转:IR 不需要指令,但保留新视图类型 */
        if (vp) {                                /* ptr -> int */
            CirVal a = cir_cast1(c, v, &ty_i64, CV_PTRTOINT);
            if (to->size < 8) return cir_cast1(c, a, to, CV_TRUNC);
            return a;
        }
        CirVal a = v;                            /* int -> ptr */
        if (v.ty->size < 8)
            a = cir_cast1(c, v, &ty_i64, type_is_unsigned(v.ty) ? CV_ZEXT : CV_SEXT);
        else if (v.ty->size > 8)
            a = cir_cast1(c, v, &ty_i64, CV_TRUNC);
        return cir_cast1(c, a, ptr_to(&ty_void), CV_INTTOPTR);
    }
    if (vf && tf) {
        if (v.ty->kind == to->kind) return v;
        return cir_cast1(c, v, to, v.ty->size < to->size ? CV_FPEXT : CV_FPTRUNC);
    }
    if (vf)
        return cir_cast1(c, v, to, type_is_unsigned(to) ? CV_FPTOUI : CV_FPTOSI);
    if (tf)
        return cir_cast1(c, v, to, type_is_unsigned(v.ty) ? CV_UITOFp : CV_SITOFp);

    /* 同宽整数的转换不需要指令,但**符号性要换掉**(char -> byte 之后再 widen 才有意义) */
    if (v.ty->kind == to->kind && v.ty->size == to->size) return CirVal{v.id, to};
    if (v.ty->size > to->size) return cir_cast1(c, v, to, CV_TRUNC);
    if (v.ty->size < to->size)
        return cir_cast1(c, v, to, type_is_unsigned(v.ty) ? CV_ZEXT : CV_SEXT);
    if (v.ty->size == to->size) return CirVal{v.id, to};
    return v;
}

/* ---- 内存指令 ---- */
static CirVal cir_loadptr(CirCtx &c, CirVal addr, Type *ty)
{
    CirVal d = cir_newval(*c.f, ty);
    CirInstr &in = cir_emit(*c.b, CI_LOADP);
    in.dst = d;
    in.a   = addr;
    return d;
}

static void cir_storep(CirCtx &c, CirVal addr, CirVal v)
{
    CirInstr &in = cir_emit(*c.b, CI_STOREP);
    in.a = v;
    in.b = addr;
}

static void cir_memcpy(CirCtx &c, CirVal dst, CirVal src, int size)
{
    CirInstr &in = cir_emit(*c.b, CI_MEMCPY);
    in.a   = dst;
    in.b   = src;
    in.imm = size;
}

static void cir_memset0(CirCtx &c, CirVal addr, int size)
{
    CirInstr &in = cir_emit(*c.b, CI_MEMSET0);
    in.a   = addr;
    in.imm = size;
}

/* 地址(-- &x / a[i] / p.x / deref(p)) */
static CirVal cir_addr(CirCtx &c, Node *n)
{
    CirLocGuard loc_guard(n);
    switch (n->kind) {
    case ND_VAR: {
        CirSlot s = cir_var_slot(c, n);
        return CirVal{-s.id, ptr_to(n->ty)};
    }
    case ND_DEREF:
        return cir_expr(c, n->lhs);

    case ND_MEMBER: {
        CirVal base;
        Type *st;
        if (n->lhs->ty && n->lhs->ty->kind == TY_PTR) {
            base = cir_expr(c, n->lhs);
            st   = n->lhs->ty->base;
        } else {
            base = cir_addr(c, n->lhs);
            st   = n->lhs->ty;
        }
        CirVal d = cir_newval(*c.f, ptr_to(n->ty));
        CirInstr &g = cir_emit(*c.b, CI_GEP);
        g.dst    = d;
        g.a      = base;
        g.gep_ty = st;
        g.index  = n->field;
        return d;
    }

    case ND_INDEX: {
        Type *at = n->lhs->ty;
        CirVal base = (at->kind == TY_PTR) ? cir_expr(c, n->lhs) : cir_addr(c, n->lhs);
        CirVal idx  = cir_expr(c, n->rhs);
        CirVal d = cir_newval(*c.f, ptr_to(n->ty));
        CirInstr &g = cir_emit(*c.b, CI_GEP);
        g.dst    = d;
        g.a      = base;
        g.b      = idx;
        g.gep_ty = at->base;
        g.index  = -2;
        return d;
    }

    default:
        die("cir: expected an lvalue");
    }
    return CirVal{0, nullptr};
}

static CirVal cir_expr(CirCtx &c, Node *n)
{
    CirLocGuard loc_guard(n);
    switch (n->kind) {
    case ND_EXPR: {
        if (n->lhs) cir_expr(c, n->lhs);
        if (n->rhs) return cir_expr(c, n->rhs);
        return CirVal{0, n->ty};
    }
    /* 块表达式 value { ... }:语句执行完,result 槽里的值就是它的值 */
    case ND_BLOCKEXPR: {
        c.dscopes.push_back(std::vector<Node *>());
        for (NodeList *l = n->list; l; l = l->next) cir_stmt(c, l->node);
        cir_flush(c, c.dscopes.size() - 1);
        c.dscopes.pop_back();
        auto it = c.slots.find(n->local);
        if (it == c.slots.end()) die("cir: block expression result slot missing");
        if (n->ty->kind == TY_STRUCT || n->ty->kind == TY_ARRAY)
            return CirVal{-it->second.id, n->ty};
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_LOAD);
        in.dst  = d;
        in.slot = it->second;
        return d;
    }
    case ND_NUM:
        if (cir_fp(n->ty) && n->name) return cir_fnum(c, strtod(n->name, NULL), n->ty);
        return cir_num(c, n->ival, n->ty);

    case ND_STR: {
        CirVal d = cir_newval(*c.f, ptr_to(&ty_i8));
        CirInstr &in = cir_emit(*c.b, CI_STR);
        in.dst   = d;
        in.strid = cir_string_id(n->str);
        return d;
    }

    case ND_VAR: {
        if (n->local->is_constexpr)
            return cir_num(c, n->local->cval, n->ty);
        CirSlot s = cir_var_slot(c, n);
        if (n->ty->kind == TY_ARRAY)
            return CirVal{-s.id, ptr_to(n->ty->base)};   /* 数组退化成首元素地址 */
        if (n->ty->kind == TY_STRUCT)
            return CirVal{-s.id, n->ty};                 /* 聚合值 = 它的地址 */
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_LOAD);
        in.dst  = d;
        in.slot = s;
        return d;
    }

    case ND_ADDR:
        return cir_addr(c, n->lhs);

    /* deref(p):拿 p 的地址去 load */
    case ND_DEREF: {
        CirVal p = cir_expr(c, n->lhs);
        if (n->ty->kind == TY_STRUCT) { p.ty = n->ty; return p; }  /* 聚合值就是地址 */
        if (n->ty->kind == TY_ARRAY)  { p.ty = ptr_to(n->ty->base); return p; }
        return cir_loadptr(c, p, n->ty);
    }

    case ND_MEMBER: {
        CirVal addr = cir_addr(c, n);
        if (n->ty->kind == TY_STRUCT) { addr.ty = n->ty; return addr; }
        if (n->ty->kind == TY_ARRAY)  { addr.ty = ptr_to(n->ty->base); return addr; }
        return cir_loadptr(c, addr, n->ty);
    }

    case ND_INDEX: {
        CirVal addr = cir_addr(c, n);
        if (n->ty->kind == TY_STRUCT) { addr.ty = n->ty; return addr; }
        if (n->ty->kind == TY_ARRAY)  { addr.ty = ptr_to(n->ty->base); return addr; }
        return cir_loadptr(c, addr, n->ty);
    }

    case ND_ATOMIC_LOAD: {
        CirVal p = cir_expr(c, n->lhs);
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_ATOMIC_LOAD);
        in.dst = d;
        in.a = p;
        in.imm = n->ival;
        return d;
    }
    case ND_ATOMIC_STORE: {
        CirVal p = cir_expr(c, n->lhs);
        Type *t = n->lhs->ty->base;
        CirVal v = cir_cast_to(c, cir_expr(c, n->rhs), t);
        CirInstr &in = cir_emit(*c.b, CI_ATOMIC_STORE);
        in.a = p;
        in.b = v;
        in.imm = n->ival;
        return CirVal{0, &ty_void};
    }
    case ND_ATOMIC_FETCH_ADD:
    case ND_ATOMIC_EXCHANGE: {
        CirVal p = cir_expr(c, n->lhs);
        Type *t = n->lhs->ty->base;
        CirVal v = cir_cast_to(c, cir_expr(c, n->rhs), t);
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_ATOMIC_RMW);
        in.dst = d;
        in.a = p;
        in.b = v;
        in.bop = n->kind == ND_ATOMIC_FETCH_ADD ? 0 : 1;
        in.imm = n->ival;
        return d;
    }
    case ND_ATOMIC_CAS: {
        CirVal p = cir_expr(c, n->lhs);
        Type *t = n->lhs->ty->base;
        CirVal exp = cir_cast_to(c, cir_expr(c, n->rhs), t);
        CirVal des = cir_cast_to(c, cir_expr(c, n->cond), t);
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_ATOMIC_CAS);
        in.dst = d;
        in.a = p;
        in.b = exp;
        in.args.push_back(des);
        in.imm = n->ival;
        return d;
    }

    case ND_ASSIGN: {
        Type *lt = n->lhs->ty;
        if (lt->kind == TY_STRUCT) {          /* 聚合体:按字节拷贝,不 load */
            CirVal dst = cir_addr(c, n->lhs);
            CirVal src = cir_expr(c, n->rhs);
            cir_memcpy(c, dst, src, lt->size);
            return dst;
        }
        CirVal v = cir_cast_to(c, cir_expr(c, n->rhs), lt);
        if (n->lhs->kind == ND_VAR) {
            CirSlot s = cir_var_slot(c, n->lhs);
            CirInstr &in = cir_emit(*c.b, CI_STORE);
            in.slot = s;
            in.a    = v;
        } else {
            CirVal addr = cir_addr(c, n->lhs);
            cir_storep(c, addr, v);
        }
        return v;
    }

    case ND_DECL: {
        CirSlot s = cir_decl_slot(c, n);
        Type *t = n->ty;
        bool stat = s.is_global;      /* static:.data/.bss 已经零初始化,别再写 */
        if (t->kind == TY_STRUCT) {
            CirVal dst{-s.id, t};
            if (!n->rhs) {
                if (!stat) cir_memset0(c, dst, t->size);
            } else {
                CirVal src = cir_expr(c, n->rhs);
                cir_memcpy(c, dst, src, t->size);
            }
            return dst;
        }
        if (t->kind == TY_ARRAY) {
            CirVal dst{-s.id, ptr_to(t->base)};
            if (!n->rhs && !stat) cir_memset0(c, dst, t->size);
            return dst;
        }
        if (n->rhs) {
            CirVal v = cir_cast_to(c, cir_expr(c, n->rhs), t);
            CirInstr &in = cir_emit(*c.b, CI_STORE);
            in.slot = s;
            in.a    = v;
            return v;
        }
        /* 没有初始化式:零初始化(和文本后端一致) */
        if (stat) return cir_num(c, 0, t);
        CirVal z = cir_num(c, 0, t);
        CirInstr &in = cir_emit(*c.b, CI_STORE);
        in.slot = s;
        in.a    = z;
        return z;
    }

    case ND_CAST:
        return cir_cast_to(c, cir_expr(c, n->lhs), n->ty);

    case ND_NEG: {
        Type *nt = n->ty;
        nt = type_promote_int(nt);
        CirVal z = cir_fp(nt) ? cir_fnum(c, 0.0, nt) : cir_num(c, 0, nt);
        CirVal a = cir_expr(c, n->lhs);
        a = cir_cast_to(c, a, nt);
        CirVal d = cir_newval(*c.f, nt);
        CirInstr &in = cir_emit(*c.b, CI_BINOP);
        in.dst = d; in.a = z; in.b = a; in.bop = ND_SUB;
        return d;
    }

    case ND_BNOT: {
        CirVal a = cir_expr(c, n->lhs);
        Type *bt = n->ty ? n->ty : a.ty;
        bt = type_promote_int(bt);
        a = cir_cast_to(c, a, bt);
        CirVal d = cir_newval(*c.f, bt);
        CirInstr &in = cir_emit(*c.b, CI_NOT);
        in.dst = d;
        in.a   = a;
        return d;
    }

    case ND_POSTINC:
    case ND_POSTDEC: {
        CirVal addr = cir_addr(c, n->lhs);
        Type *t = n->lhs->ty;
        CirVal old = cir_loadptr(c, addr, t);
        if (t->kind == TY_PTR || t->kind == TY_ARRAY) {
            Type *et = t->base;
            CirVal idx = cir_num(c, n->kind == ND_POSTINC ? 1 : -1, &ty_i64);
            CirVal nw = cir_newval(*c.f, t);
            CirInstr &g = cir_emit(*c.b, CI_GEP);
            g.dst = nw;
            g.a = old;
            g.b = idx;
            g.gep_ty = et;
            g.index = -2;
            cir_storep(c, addr, nw);
            return old;
        }
        CirVal one = cir_num(c, 1, t);
        CirVal nw = cir_newval(*c.f, t);
        CirInstr &b = cir_emit(*c.b, CI_BINOP);
        b.dst = nw; b.a = old; b.b = one;
        b.bop = n->kind == ND_POSTINC ? ND_ADD : ND_SUB;
        cir_storep(c, addr, nw);
        return old;
    }

    /* && / ||:结果放临时槽(没有 phi),两块各写 0/1 再 load */
    case ND_LAND:
    case ND_LOR: {
        bool isAnd = n->kind == ND_LAND;
        std::string rhsL   = cir_label(c, "logic.rhs");
        std::string trueL  = cir_label(c, "logic.true");
        std::string falseL = cir_label(c, "logic.false");
        std::string endL   = cir_label(c, "logic.end");

        CirSlot res = cir_newslot(*c.f, &ty_i32, "logic");
        c.f->slots.push_back(res);

        CirVal a = cir_cast_to(c, cir_expr(c, n->lhs), &ty_i32);
        c.b->term    = CirBlock::T_BRANCH;
        c.b->cond    = a;
        c.b->iftrue  = isAnd ? rhsL : trueL;
        c.b->iffalse = isAnd ? falseL : rhsL;

        CirBlock rb; rb.label = rhsL; c.f->blocks.push_back(rb);
        c.b = &c.f->blocks.back();
        CirVal b = cir_cast_to(c, cir_expr(c, n->rhs), &ty_i32);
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

    /* 三目:和 && 一样用临时槽,避免 phi */
    case ND_COND: {
        std::string thenL = cir_label(c, "cond.then");
        std::string elseL = cir_label(c, "cond.else");
        std::string endL  = cir_label(c, "cond.end");

        CirVal cond = cir_cast_to(c, cir_expr(c, n->cond), &ty_i32);
        c.b->term    = CirBlock::T_BRANCH;
        c.b->cond    = cond;
        c.b->iftrue  = thenL;
        c.b->iffalse = elseL;

        Type *rt = n->ty ? n->ty : &ty_i32;
        if (rt->kind == TY_STRUCT) die("cir: ternary on aggregates is not supported");
        CirSlot res = cir_newslot(*c.f, rt, "cond");
        c.f->slots.push_back(res);

        CirBlock tb; tb.label = thenL; c.f->blocks.push_back(tb);
        c.b = &c.f->blocks.back();
        {
            CirVal v = cir_cast_to(c, cir_expr(c, n->then), rt);
            CirInstr &st = cir_emit(*c.b, CI_STORE);
            st.slot = res;
            st.a    = v;
        }
        c.b->term = CirBlock::T_JUMP; c.b->target = endL;

        CirBlock eb; eb.label = elseL; c.f->blocks.push_back(eb);
        c.b = &c.f->blocks.back();
        {
            CirVal v = cir_cast_to(c, cir_expr(c, n->els), rt);
            CirInstr &st = cir_emit(*c.b, CI_STORE);
            st.slot = res;
            st.a    = v;
        }
        c.b->term = CirBlock::T_JUMP; c.b->target = endL;

        CirBlock xb; xb.label = endL; c.f->blocks.push_back(xb);
        c.b = &c.f->blocks.back();
        CirVal out = cir_newval(*c.f, rt);
        CirInstr &ld = cir_emit(*c.b, CI_LOAD);
        ld.dst  = out;
        ld.slot = res;
        return out;
    }

    /* 函数调用:先解析实参,再发射 call(否则 CirInstr 引用会失效) */
    case ND_CALL: {
        std::vector<CirVal> argv;
        int ai = 0;
        for (NodeList *l = n->args; l; l = l->next, ai++) {
            CirVal v = cir_expr(c, l->node);
            Type *want = (n->fn && ai < n->fn->nparams) ? n->fn->params[ai] : nullptr;
            if (want) {
                v = cir_cast_to(c, v, want);
            } else if (is_int(l->node->ty) && l->node->ty->size < 4) {
                /* 变参:C 的默认实参提升,窄整数必须提到 i32 */
                v = cir_cast_to(c, v, &ty_i32);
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
            in.callee_c_abi    = n->fn->is_c_abi;
            for (int k = 0; k < n->fn->nparams; k++) in.callee_params.push_back(n->fn->params[k]);
        }
        return d;
    }

    /* 函数符号 -> 指针 */
    case ND_FPTR: {
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_FNADDR);
        in.dst        = d;
        in.callee     = n->fn->ir_name;
        in.callee_ret = n->fn->ret;
        for (int k = 0; k < n->fn->nparams; k++) in.callee_params.push_back(n->fn->params[k]);
        in.callee_variadic = n->fn->variadic;
        in.callee_c_abi    = n->fn->is_c_abi;
        return d;
    }

    /* 通过函数指针调用 */
    case ND_ICALL: {
        Type *ft = n->local->ty;
        CirSlot s = cir_decl_slot(c, n);      /* n->local 就是那个变量 */
        CirVal fp = cir_newval(*c.f, ft);
        {
            CirInstr &ld = cir_emit(*c.b, CI_LOAD);
            ld.dst  = fp;
            ld.slot = s;
        }
        std::vector<CirVal> argv;
        int ai = 0;
        for (NodeList *l = n->args; l; l = l->next, ai++) {
            CirVal v = cir_expr(c, l->node);
            if (ai < ft->nparams) v = cir_cast_to(c, v, ft->params[ai]);
            argv.push_back(v);
        }
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_ICALL);
        in.dst        = d;
        in.a          = fp;
        in.callee_ret = ft->ret;
        in.args       = argv;
        for (int k = 0; k < ft->nparams; k++) in.callee_params.push_back(ft->params[k]);
        return d;
    }

    /* 接口方法调用:走 vtable */
    case ND_IFACE_CALL: {
        Type *it = n->is_method_call
                       ? (n->lhs->ty->kind == TY_PTR ? n->lhs->ty->base : n->lhs->ty)
                       : n->lhs->ty;
        CirVal base = n->is_method_call ? cir_expr(c, n->lhs) : cir_addr(c, n->lhs);

        Type *pv = ptr_to(&ty_void);

        /* self = iface->self */
        CirVal selfAddr = cir_newval(*c.f, ptr_to(pv));
        {
            CirInstr &g = cir_emit(*c.b, CI_GEP);
            g.dst = selfAddr; g.a = base; g.gep_ty = it; g.index = 0;
        }
        CirVal self = cir_loadptr(c, selfAddr, pv);

        /* vt = iface->vt */
        CirVal vtAddr = cir_newval(*c.f, ptr_to(pv));
        {
            CirInstr &g = cir_emit(*c.b, CI_GEP);
            g.dst = vtAddr; g.a = base; g.gep_ty = it; g.index = 1;
        }
        CirVal vt = cir_loadptr(c, vtAddr, pv);

        /* fn = vt[field] */
        CirVal fnAddr = cir_newval(*c.f, ptr_to(pv));
        {
            CirVal idxc = cir_num(c, n->field, &ty_i64);
            CirInstr &g = cir_emit(*c.b, CI_GEP);
            g.dst = fnAddr; g.a = vt; g.b = idxc; g.gep_ty = pv; g.index = -2;
        }
        CirVal fn = cir_loadptr(c, fnAddr, pv);

        std::vector<CirVal> argv;
        argv.push_back(self);
        int ai = 0;
        for (NodeList *l = n->args; l; l = l->next, ai++) {
            CirVal v = cir_expr(c, l->node);
            if (ai < it->imeths[n->field].nparams)
                v = cir_cast_to(c, v, it->imeths[n->field].params[ai]);
            argv.push_back(v);
        }
        CirVal d = cir_newval(*c.f, n->ty);
        CirInstr &in = cir_emit(*c.b, CI_ICALL);
        in.dst        = d;
        in.a          = fn;
        in.callee_ret = n->ty;
        in.args       = argv;
        in.callee_params.push_back(pv);
        for (int k = 0; k < it->imeths[n->field].nparams; k++)
            in.callee_params.push_back(it->imeths[n->field].params[k]);
        return d;
    }

    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_MOD:
    case ND_AND: case ND_OR:  case ND_XOR: case ND_SHL: case ND_SHR:
    case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE: {
        Type *lt = n->lhs->ty, *rt = n->rhs->ty;
        CirVal a = cir_expr(c, n->lhs);
        CirVal b = cir_expr(c, n->rhs);
        int k = n->kind;

        /* 指针运算:加法/减法变成 GEP */
        if (k == ND_ADD || k == ND_SUB) {
            bool ap = a.ty->kind == TY_PTR, bp = b.ty->kind == TY_PTR;
            if (ap && bp) {                     /* p - q:先转整数再除元素大小 */
                CirVal au = cir_cast_to(c, a, &ty_i64);
                CirVal bu = cir_cast_to(c, b, &ty_i64);
                CirVal d1 = cir_newval(*c.f, &ty_i64);
                { CirInstr &in = cir_emit(*c.b, CI_BINOP); in.dst = d1; in.a = au; in.b = bu; in.bop = ND_SUB; }
                CirVal esz = cir_num(c, lt->base->size ? lt->base->size : 1, &ty_i64);
                CirVal d2 = cir_newval(*c.f, &ty_i64);
                { CirInstr &in = cir_emit(*c.b, CI_BINOP); in.dst = d2; in.a = d1; in.b = esz; in.bop = ND_DIV; }
                return d2;
            }
            if (ap || bp) {
                CirVal p   = ap ? a : b;
                CirVal idx = ap ? b : a;
                Type *et  = ap ? a.ty->base : b.ty->base;
                idx = cir_cast_to(c, idx, &ty_i64);
                if (k == ND_SUB && ap) {         /* p - i = p + (-i) */
                    CirVal z = cir_num(c, 0, &ty_i64);
                    CirVal neg = cir_newval(*c.f, &ty_i64);
                    CirInstr &in = cir_emit(*c.b, CI_BINOP);
                    in.dst = neg; in.a = z; in.b = idx; in.bop = ND_SUB;
                    idx = neg;
                }
                CirVal d = cir_newval(*c.f, ap ? a.ty : b.ty);
                CirInstr &g = cir_emit(*c.b, CI_GEP);
                g.dst = d; g.a = p; g.b = idx; g.gep_ty = et; g.index = -2;
                return d;
            }
        }

        bool cmp = (k >= ND_EQ && k <= ND_GE);
        if (cir_fp(lt) || cir_fp(rt)) {
            Type *fy = (lt->kind == TY_F64 || rt->kind == TY_F64) ? &ty_f64 : &ty_f32;
            a = cir_cast_to(c, a, fy);
            b = cir_cast_to(c, b, fy);
            if (cmp) {
                CirVal d = cir_newval(*c.f, &ty_i32);
                CirInstr &in = cir_emit(*c.b, CI_CMP);
                in.dst = d; in.a = a; in.b = b; in.bop = k;
                return d;
            }
            CirVal d = cir_newval(*c.f, fy);
            CirInstr &in = cir_emit(*c.b, CI_BINOP);
            in.dst = d; in.a = a; in.b = b; in.bop = k;
            return d;
        }

        if (cmp) {
            if (a.ty->kind == TY_PTR || b.ty->kind == TY_PTR) {
                if (a.ty->kind != b.ty->kind) {
                    if (a.ty->kind == TY_PTR) b = cir_cast_to(c, b, a.ty);
                    else                      a = cir_cast_to(c, a, b.ty);
                }
            } else if (is_int(a.ty) && is_int(b.ty)) {
                Type *ct = type_usual_arith_int(a.ty, b.ty);
                a = cir_cast_to(c, a, ct);
                b = cir_cast_to(c, b, ct);
            } else if (a.ty->size != b.ty->size) {
                Type *ct = a.ty->size > b.ty->size ? a.ty : b.ty;
                a = cir_cast_to(c, a, ct);
                b = cir_cast_to(c, b, ct);
            }
            CirVal d = cir_newval(*c.f, &ty_i32);
            CirInstr &in = cir_emit(*c.b, CI_CMP);
            in.dst = d; in.a = a; in.b = b; in.bop = k;
            return d;
        }

        /* 整数运算:两边提升到同一个宽度 */
        Type *ct = lt;
        if (k == ND_SHL || k == ND_SHR) {
            ct = type_promote_int(a.ty);
            a  = cir_cast_to(c, a, ct);
            b  = cir_cast_to(c, b, ct);
        } else if (is_int(a.ty) && is_int(b.ty)) {
            ct = type_usual_arith_int(a.ty, b.ty);
        } else if (a.ty->size != b.ty->size) {
            ct = a.ty->size > b.ty->size ? a.ty : b.ty;
        }
        a = cir_cast_to(c, a, ct);
        b = cir_cast_to(c, b, ct);
        CirVal d = cir_newval(*c.f, ct);
        CirInstr &in = cir_emit(*c.b, CI_BINOP);
        in.dst = d; in.a = a; in.b = b; in.bop = k;
        return d;
    }

    default:
        die("cir: expression kind %d not implemented yet", n->kind);
        return CirVal{0, nullptr};
    }
}

/* ---- 语句 ---- */
/* defer 的展开点:离开作用域时把登记的语句逆序发射一遍。
 * 零运行时开销:没有任何簿记指令,代价只是代码体积。 */
static void cir_flush(CirCtx &c, size_t from)
{
    /* 不清空:同一个作用域可能有很多出口(每个 return 都要抄一遍) */
    for (size_t i = c.dscopes.size(); i > from; i--) {
        for (size_t k = c.dscopes[i - 1].size(); k > 0; k--) {
            Node *d = c.dscopes[i - 1][k - 1];
            cir_stmt(c, d);
        }
    }
}

static void cir_dead(CirCtx &c)
{
    CirBlock nb;
    nb.label = cir_label(c, "dead");
    nb.dead  = true;
    c.f->blocks.push_back(nb);
    c.b = &c.f->blocks.back();
}

static void cir_stmt(CirCtx &c, Node *n)
{
    if (!n) return;
    CirLocGuard loc_guard(n);
    switch (n->kind) {
    case ND_BLOCK: {
        c.dscopes.push_back(std::vector<Node *>());
        for (NodeList *l = n->list; l; l = l->next) cir_stmt(c, l->node);
        cir_flush(c, c.dscopes.size() - 1);       /* 离开块:逆序执行 defer */
        c.dscopes.pop_back();
        return;
    }

    case ND_EXPR:
        if (n->lhs) cir_expr(c, n->lhs);
        return;

    case ND_DECL:
    case ND_ASSIGN:
        cir_expr(c, n);
        return;

    case ND_RETURN: {
        Type *rt = c.f->ret;
        /* 用了 result 的函数:返回值先进 result 槽,defer 之后再把槽里的值返回 */
        if (c.src && c.src->uses_result && c.src->result) {
            auto it = c.slots.find(c.src->result);
            if (it == c.slots.end()) die("cir: result slot missing");
            CirSlot rs = it->second;
            if (n->lhs) {
                if (rt && rt->kind == TY_STRUCT) {
                    CirVal src = cir_expr(c, n->lhs);
                    CirInstr &in = cir_emit(*c.b, CI_MEMCPY);
                    in.a   = CirVal{-rs.id, ptr_to(rt)};
                    in.b   = src;
                    in.imm = rt->size;
                } else {
                    CirVal v = cir_cast_to(c, cir_expr(c, n->lhs), rt);
                    CirInstr &in = cir_emit(*c.b, CI_STORE);
                    in.slot = rs;
                    in.a    = v;
                }
            }
            cir_flush(c, 0);
            if (rt && rt->kind == TY_STRUCT) {
                c.b->term = CirBlock::T_RET;
                c.b->retv = CirVal{-rs.id, rt};
            } else {
                CirVal out = cir_newval(*c.f, rt);
                CirInstr &ld = cir_emit(*c.b, CI_LOAD);
                ld.dst  = out;
                ld.slot = rs;
                c.b->term = CirBlock::T_RET;
                c.b->retv = out;
            }
            cir_dead(c);
            return;
        }
        if (n->lhs) {
            CirVal v = cir_expr(c, n->lhs);
            if (rt && rt->kind != TY_STRUCT) v = cir_cast_to(c, v, rt);
            cir_flush(c, 0);                      /* 先展开所有 defer,再返回 */
            if (rt && rt->kind == TY_STRUCT) {
                c.b->term = CirBlock::T_RET;
                c.b->retv = v;                 /* 聚合值:地址 */
            } else {
                c.b->term = CirBlock::T_RET;
                c.b->retv = v;
            }
        } else {
            cir_flush(c, 0);
            c.b->term = CirBlock::T_RET_VOID;
        }
        cir_dead(c);
        return;
    }

    case ND_IF: {
        CirVal cond = cir_cast_to(c, cir_expr(c, n->cond), &ty_i32);
        std::string thenL = cir_label(c, "if.then");
        std::string elseL = cir_label(c, "if.else");
        std::string endL  = cir_label(c, "if.end");

        c.b->term     = CirBlock::T_BRANCH;
        c.b->cond     = cond;
        c.b->iftrue   = thenL;
        c.b->iffalse  = n->els ? elseL : endL;

        CirBlock tb; tb.label = thenL; c.f->blocks.push_back(tb);
        c.b = &c.f->blocks.back();
        cir_stmt(c, n->then);
        if (c.b->term == CirBlock::T_NONE) { c.b->term = CirBlock::T_JUMP; c.b->target = endL; }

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
        std::string condL = cir_label(c, "while.cond");
        std::string bodyL = cir_label(c, "while.body");
        std::string endL  = cir_label(c, "while.end");

        c.b->term   = CirBlock::T_JUMP;
        c.b->target = condL;

        CirBlock cb; cb.label = condL; c.f->blocks.push_back(cb);
        c.b = &c.f->blocks.back();
        CirVal cond = cir_cast_to(c, cir_expr(c, n->cond), &ty_i32);
        c.b->term    = CirBlock::T_BRANCH;
        c.b->cond    = cond;
        c.b->iftrue  = bodyL;
        c.b->iffalse = endL;

        CirBlock bb; bb.label = bodyL; c.f->blocks.push_back(bb);
        c.b = &c.f->blocks.back();
        c.brk.push_back(endL);
        c.cont.push_back(condL);
        c.loop_scope.push_back(c.dscopes.size());
        cir_stmt(c, n->then);
        c.brk.pop_back();
        c.cont.pop_back();
        c.loop_scope.pop_back();
        if (c.b->term == CirBlock::T_NONE) { c.b->term = CirBlock::T_JUMP; c.b->target = condL; }

        CirBlock xb; xb.label = endL; c.f->blocks.push_back(xb);
        c.b = &c.f->blocks.back();
        return;
    }

    case ND_FOR: {
        std::string condL = cir_label(c, "for.cond");
        std::string bodyL = cir_label(c, "for.body");
        std::string stepL = cir_label(c, "for.step");
        std::string endL  = cir_label(c, "for.end");

        if (n->lhs) cir_stmt(c, n->lhs);
        c.b->term   = CirBlock::T_JUMP;
        c.b->target = condL;

        CirBlock cb; cb.label = condL; c.f->blocks.push_back(cb);
        c.b = &c.f->blocks.back();
        if (n->cond) {
            CirVal cond = cir_cast_to(c, cir_expr(c, n->cond), &ty_i32);
            c.b->term    = CirBlock::T_BRANCH;
            c.b->cond    = cond;
            c.b->iftrue  = bodyL;
            c.b->iffalse = endL;
        } else {
            c.b->term   = CirBlock::T_JUMP;
            c.b->target = bodyL;
        }

        CirBlock bb; bb.label = bodyL; c.f->blocks.push_back(bb);
        c.b = &c.f->blocks.back();
        c.brk.push_back(endL);
        c.cont.push_back(stepL);
        c.loop_scope.push_back(c.dscopes.size());
        cir_stmt(c, n->then);
        c.brk.pop_back();
        c.cont.pop_back();
        c.loop_scope.pop_back();
        if (c.b->term == CirBlock::T_NONE) { c.b->term = CirBlock::T_JUMP; c.b->target = stepL; }

        CirBlock sb; sb.label = stepL; c.f->blocks.push_back(sb);
        c.b = &c.f->blocks.back();
        if (n->rhs) cir_expr(c, n->rhs);
        c.b->term   = CirBlock::T_JUMP;
        c.b->target = condL;

        CirBlock xb; xb.label = endL; c.f->blocks.push_back(xb);
        c.b = &c.f->blocks.back();
        return;
    }

    case ND_DOWHILE: {
        std::string bodyL = cir_label(c, "do.body");
        std::string condL = cir_label(c, "do.cond");
        std::string endL  = cir_label(c, "do.end");

        c.b->term   = CirBlock::T_JUMP;
        c.b->target = bodyL;

        CirBlock bb; bb.label = bodyL; c.f->blocks.push_back(bb);
        c.b = &c.f->blocks.back();
        c.brk.push_back(endL);
        c.cont.push_back(condL);
        c.loop_scope.push_back(c.dscopes.size());
        cir_stmt(c, n->then);
        c.brk.pop_back();
        c.cont.pop_back();
        c.loop_scope.pop_back();
        if (c.b->term == CirBlock::T_NONE) { c.b->term = CirBlock::T_JUMP; c.b->target = condL; }

        CirBlock cb; cb.label = condL; c.f->blocks.push_back(cb);
        c.b = &c.f->blocks.back();
        CirVal cond = cir_cast_to(c, cir_expr(c, n->cond), &ty_i32);
        c.b->term    = CirBlock::T_BRANCH;
        c.b->cond    = cond;
        c.b->iftrue  = bodyL;
        c.b->iffalse = endL;

        CirBlock xb; xb.label = endL; c.f->blocks.push_back(xb);
        c.b = &c.f->blocks.back();
        return;
    }

    case ND_BREAK:
        if (c.brk.empty()) die("'break' outside a loop");
        cir_flush(c, c.loop_scope.back());
        c.b->term   = CirBlock::T_JUMP;
        c.b->target = c.brk.back();
        cir_dead(c);
        return;

    case ND_CONTINUE:
        if (c.cont.empty()) die("'continue' outside a loop");
        cir_flush(c, c.loop_scope.back());
        c.b->term   = CirBlock::T_JUMP;
        c.b->target = c.cont.back();
        cir_dead(c);
        return;

    case ND_DEFER:
        if (c.dscopes.empty()) die("defer outside a scope");
        c.dscopes.back().push_back(n->lhs);
        return;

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
    cf.file = f->file;
    cf.line = f->line;
    g_cir_emit_func = &cf;
    g_cir_cur_file = f->file ? f->file : "?";
    g_cir_cur_line = f->line;

    CirBlock entry;
    entry.label = "entry";
    cf.blocks.push_back(entry);
    /* 块用 &back() 取指针,后面 push_back 会让它失效 —— 预留容量兜住 */
    cf.blocks.reserve(1024);

    CirCtx c;
    c.f = &cf;
    c.b = &cf.blocks[0];
    c.src = f;

    /* 参数 -> 槽 */
    for (int i = 0; i < f->nparams; i++) {
        CirSlot s = cir_newslot(cf, f->params[i], f->param_names ? f->param_names[i] : "p");
        cf.params.push_back(s);
        cf.slots.push_back(s);
    }
    for (Local *l = f->locals; l; l = l->next) {
        if (!l->name) continue;
        /* 参数按名字对号入座:f->locals 的顺序和参数顺序不一定一致 */
        int pidx = -1;
        for (int i = 0; i < f->nparams; i++)
            if (f->param_names && f->param_names[i] && strcmp(l->name, f->param_names[i]) == 0) {
                pidx = i;
                break;
            }
        if (pidx >= 0) {
            c.slots[l] = cf.params[pidx];
        } else {
            /* static 局部变量:名字用解析器给的全局名(@stN) */
            const char *snm = (l->is_static && l->ir) ? (l->ir + 1) : l->name;
            CirSlot ls = cir_newslot(cf, l->ty, snm);
            ls.is_global = l->is_static;
            cf.slots.push_back(ls);
            c.slots[l] = ls;
        }
    }

    /* result 初值:二进制零(Nim 语义) */
    if (f->uses_result && f->result) {
        auto it = c.slots.find(f->result);
        if (it != c.slots.end()) {
            if (f->ret->kind == TY_STRUCT) {
                CirInstr &in = cir_emit(*c.b, CI_MEMSET0);
                in.a   = CirVal{-it->second.id, ptr_to(f->ret)};
                in.imm = f->ret->size;
            } else {
                CirVal z = cir_num(c, 0, f->ret);
                CirInstr &in = cir_emit(*c.b, CI_STORE);
                in.slot = it->second;
                in.a    = z;
            }
        }
    }

    cir_stmt(c, f->body);

    if (c.b->term == CirBlock::T_NONE) {
        if (f->ret->kind == TY_VOID) {
            c.b->term = CirBlock::T_RET_VOID;
        } else if (f->uses_result && f->result) {
            /* 走到结尾 = return result */
            Node fake;
            memset(&fake, 0, sizeof fake);
            fake.kind = ND_RETURN;
            cir_stmt(c, &fake);
        } else {
            CirVal z = cir_num(c, 0, f->ret);
            c.b->term = CirBlock::T_RET;
            c.b->retv = z;
        }
    }
    g_cir_emit_func = nullptr;
    return &g_cir.funcs.back();
}

/* ========================================================================
 * 第二段:CIR -> LLVM IR
 * ===================================================================== */

static std::unique_ptr<llvm::LLVMContext> g_ctx;
static std::unique_ptr<llvm::Module>      g_mod;
static llvm::IRBuilder<>                 *g_b;
static std::map<const Type *, llvm::Type *> g_tymap;
static llvm::MDNode *g_llvm_cur_anchor = nullptr;

/* CIR 指令锚点挂到生成的 LLVM 指令上。!clasp.cir 的字段是
 * [ "clasp.cir", id, file, line ]，LLVM IR 文本里可以直接看到。 */
static llvm::MDNode *cir_llvm_anchor(const CirInstr &in)
{
    if (in.id == 0) return nullptr;
    llvm::SmallVector<llvm::Metadata *, 4> ops;
    ops.push_back(llvm::MDString::get(*g_ctx, "clasp.cir"));
    ops.push_back(llvm::ConstantAsMetadata::get(
        llvm::ConstantInt::get(llvm::Type::getInt32Ty(*g_ctx), (uint64_t)in.id)));
    ops.push_back(llvm::MDString::get(*g_ctx, in.loc_file ? in.loc_file : "?"));
    ops.push_back(llvm::ConstantAsMetadata::get(
        llvm::ConstantInt::get(llvm::Type::getInt32Ty(*g_ctx), (uint64_t)in.loc_line)));
    return llvm::MDNode::get(*g_ctx, ops);
}

static void llvm_tag_new_instructions(llvm::BasicBlock *bb,
                                      llvm::Instruction *before,
                                      llvm::MDNode *anchor)
{
    if (!bb || !anchor) return;
    bool started = (before == nullptr);
    for (llvm::Instruction &inst : *bb) {
        if (!started) {
            if (&inst == before) started = true;
            continue;
        }
        inst.setMetadata("clasp.cir", anchor);
    }
}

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
    case TY_RUNE: r = llvm::Type::getInt32Ty(*g_ctx); break;
    case TY_PTR:
    case TY_FUNC: r = llvm::PointerType::get(*g_ctx, 0); break;
    case TY_ARRAY: r = llvm::ArrayType::get(api_type(t->base), (uint64_t)t->alen); break;
    case TY_STRUCT: {
        std::vector<llvm::Type *> fs;
        if (type_is_raw_aggregate(t)) {
            if (t->size <= 0) {
                fs.push_back(llvm::Type::getInt8Ty(*g_ctx));
            } else {
                llvm::Type *carrier = nullptr;
                if (t->align == 1) carrier = llvm::Type::getInt8Ty(*g_ctx);
                else if (t->align == 2) carrier = llvm::Type::getInt16Ty(*g_ctx);
                else if (t->align == 4) carrier = llvm::Type::getInt32Ty(*g_ctx);
                else if (t->align == 8) carrier = llvm::Type::getInt64Ty(*g_ctx);
                else if (t->align == 16) carrier = llvm::Type::getInt128Ty(*g_ctx);
                else die("unsupported aggregate alignment %d for %s", t->align,
                         t->name ? t->name : "?");
                fs.push_back(carrier);
                if (t->size > t->align)
                    fs.push_back(llvm::ArrayType::get(llvm::Type::getInt8Ty(*g_ctx),
                                                      (uint64_t)(t->size - t->align)));
            }
        } else {
            for (size_t i = 0; i < t->fields.size(); i++) fs.push_back(api_type(t->fields[i].ty));
            if (fs.empty()) fs.push_back(llvm::Type::getInt8Ty(*g_ctx));
        }
        {
            const char *nm = t->sym ? t->sym : (t->name ? t->name : "anon");
            /* const 参数是 Type 的浅拷贝;同样的结构体必须复用同一个 LLVM 类型。 */
            r = llvm::StructType::getTypeByName(*g_ctx, nm);
            if (!r) r = llvm::StructType::create(*g_ctx, fs, nm);
        }
        break;
    }
    default: r = llvm::PointerType::get(*g_ctx, 0); break;
    }
    g_tymap[t] = r;
    return r;
}

/* Tag check helper for explicit any -> scalar casts. Generated lazily only
 * when an operation needs it; traps on a mismatched runtime tag. */
static llvm::FunctionCallee api_any_check_fn()
{
    llvm::Function *fn = g_mod->getFunction("__clasp_any_check");
    if (fn) return fn;
    auto *i32 = llvm::Type::getInt32Ty(*g_ctx);
    auto *ft = llvm::FunctionType::get(llvm::Type::getVoidTy(*g_ctx), {i32, i32}, false);
    fn = llvm::Function::Create(ft, llvm::Function::InternalLinkage,
                                "__clasp_any_check", g_mod.get());
    auto *entry = llvm::BasicBlock::Create(*g_ctx, "entry", fn);
    auto *ok    = llvm::BasicBlock::Create(*g_ctx, "ok", fn);
    auto *bad   = llvm::BasicBlock::Create(*g_ctx, "bad", fn);
    llvm::IRBuilder<> b(entry);
    b.CreateCondBr(b.CreateICmpEQ(fn->getArg(0), fn->getArg(1)), ok, bad);
    b.SetInsertPoint(bad);
    auto abortFn = g_mod->getOrInsertFunction(
        "abort", llvm::FunctionType::get(llvm::Type::getVoidTy(*g_ctx), false));
    b.CreateCall(abortFn);
    b.CreateUnreachable();
    b.SetInsertPoint(ok);
    b.CreateRetVoid();
    return fn;
}

/* ---- System V x86-64 aggregate classification ---------------------------
 * Only the scalar classes used by clasp exist: INTEGER and SSE (float/double).
 * Each <=16-byte struct is split into one or two eightbytes. In LLVM IR we
 * pass/return each eightbyte as one coerced value: iN for INTEGER, float,
 * double, or <2 x float> for SSE. A two-eightbyte aggregate is represented as
 * a literal struct of those pieces; LLVM x86 lowers each field to the right
 * register class, which matches clang's SysV C ABI for naturally aligned
 * aggregates. Packed/unaligned aggregates go through byval/sret. */
enum SysvAbiClass { SYSV_NONE = 0, SYSV_INTEGER = 1, SYSV_SSE = 2 };

struct SysvAbiInfo {
    int cls[2];
    int used[2];       /* highest used byte inside each eightbyte */
    int sse_float[2];
    int sse_double[2];
    int memory;
    SysvAbiInfo()
    {
        for (int i = 0; i < 2; i++) {
            cls[i] = SYSV_NONE;
            used[i] = 0;
            sse_float[i] = 0;
            sse_double[i] = 0;
        }
        memory = 0;
    }
};

static void sysv_merge_class(SysvAbiInfo &info, int eb, int k)
{
    if (k == SYSV_NONE) return;
    if (k == SYSV_INTEGER || info.cls[eb] == SYSV_INTEGER) info.cls[eb] = SYSV_INTEGER;
    else info.cls[eb] = k;
}

static void sysv_walk_type(Type *t, int base, SysvAbiInfo &info)
{
    if (!t || info.memory) return;
    if (t->kind == TY_STRUCT) {
        for (size_t i = 0; i < t->fields.size(); i++) {
            Field &f = t->fields[i];
            if (f.ty && f.ty->align > 0 && (f.offset % f.ty->align) != 0) {
                info.memory = 1;
                return;
            }
            sysv_walk_type(f.ty, base + f.offset, info);
            if (info.memory) return;
        }
        return;
    }
    if (t->kind == TY_ARRAY) {
        if (!t->base || t->base->size <= 0) return;
        for (int i = 0; i < t->alen; i++) {
            sysv_walk_type(t->base, base + i * t->base->size, info);
            if (info.memory) return;
        }
        return;
    }
    int sz = t->size;
    if (sz <= 0) return;
    int off = base;
    int eb0 = off / 8;
    int eb1 = (off + sz - 1) / 8;
    if (off < 0 || sz > 8 || eb0 < 0 || eb1 >= 2 || eb0 != eb1) {
        info.memory = 1;
        return;
    }
    int end = off % 8 + sz;
    if (end > info.used[eb0]) info.used[eb0] = end;
    if (t->kind == TY_F32 || t->kind == TY_F64) {
        if (t->kind == TY_F32) info.sse_float[eb0]++;
        else info.sse_double[eb0]++;
        sysv_merge_class(info, eb0, SYSV_SSE);
    } else {
        sysv_merge_class(info, eb0, SYSV_INTEGER);
    }
}

static SysvAbiInfo sysv_classify(Type *t)
{
    SysvAbiInfo info;
    if (!t || t->size > 16) {
        info.memory = 1;
        return info;
    }
    sysv_walk_type(t, 0, info);
    return info;
}

static bool sysv_has_pieces(const SysvAbiInfo &info)
{
    return info.cls[0] != SYSV_NONE || info.cls[1] != SYSV_NONE;
}

static llvm::Type *sysv_piece_type(const SysvAbiInfo &info, int eb)
{
    if (info.cls[eb] == SYSV_INTEGER) {
        unsigned bits = (unsigned)(info.used[eb] * 8);
        if (bits == 0 || bits > 64) bits = (bits > 64) ? 64 : 8;
        return llvm::Type::getIntNTy(*g_ctx, bits);
    }
    if (info.cls[eb] == SYSV_SSE) {
        if (info.sse_double[eb] > 0) return llvm::Type::getDoubleTy(*g_ctx);
        if (info.sse_float[eb] >= 2)
            return llvm::FixedVectorType::get(llvm::Type::getFloatTy(*g_ctx), 2);
        return llvm::Type::getFloatTy(*g_ctx);
    }
    return nullptr;
}

static llvm::Type *sysv_coerced_type(Type *t)
{
    SysvAbiInfo info = sysv_classify(t);
    std::vector<llvm::Type *> pieces;
    for (int eb = 0; eb < 2; eb++) {
        llvm::Type *pt = sysv_piece_type(info, eb);
        if (pt) pieces.push_back(pt);
    }
    if (pieces.size() == 1) return pieces[0];
    if (pieces.empty()) return llvm::Type::getInt8Ty(*g_ctx);
    return llvm::StructType::get(*g_ctx, pieces);
}

static llvm::Value *sysv_ptr_at(llvm::Value *base, int off)
{
    if (off == 0) return base;
    return g_b->CreateConstGEP1_64(g_b->getInt8Ty(), base, (uint64_t)off, "abi.off");
}

/* Load coerced eightbyte values from memory holding the original aggregate. */
static llvm::Value *sysv_load_abi_value(Type *t, llvm::Value *mem)
{
    SysvAbiInfo info = sysv_classify(t);
    std::vector<llvm::Type *> tys;
    std::vector<llvm::Value *> vals;
    for (int eb = 0; eb < 2; eb++) {
        llvm::Type *pt = sysv_piece_type(info, eb);
        if (!pt) continue;
        llvm::Value *addr = sysv_ptr_at(mem, eb * 8);
        llvm::LoadInst *ld = g_b->CreateLoad(pt, addr, "abi.ld");
        ld->setAlignment(llvm::Align(1));
        tys.push_back(pt);
        vals.push_back(ld);
    }
    if (vals.size() == 1) return vals[0];
    llvm::StructType *st = llvm::StructType::get(*g_ctx, tys);
    llvm::Value *agg = llvm::UndefValue::get(st);
    for (size_t k = 0; k < vals.size(); k++)
        agg = g_b->CreateInsertValue(agg, vals[k], {(unsigned)k});
    return agg;
}

/* Store coerced eightbyte values into memory holding the original aggregate. */
static void sysv_store_abi_value(Type *t, llvm::Value *abi, llvm::Value *mem)
{
    SysvAbiInfo info = sysv_classify(t);
    std::vector<int> ebs;
    for (int eb = 0; eb < 2; eb++)
        if (sysv_piece_type(info, eb)) ebs.push_back(eb);
    if (ebs.size() == 1) {
        llvm::StoreInst *st = g_b->CreateStore(abi, sysv_ptr_at(mem, ebs[0] * 8));
        st->setAlignment(llvm::Align(1));
        return;
    }
    for (size_t k = 0; k < ebs.size(); k++) {
        llvm::Value *piece = g_b->CreateExtractValue(abi, {(unsigned)k});
        llvm::StoreInst *st = g_b->CreateStore(piece, sysv_ptr_at(mem, ebs[k] * 8));
        st->setAlignment(llvm::Align(1));
    }
}

/* ---- C ABI aggregate lowering ------------------------------------------
 * MS x64: size 1/2/4/8 -> same-width integer register; other sizes -> pointer
 *         (our own by-ref convention, no LLVM byval/sret attributes).
 * SysV x86-64: <=16-byte aggregates stay as LLVM aggregate values (the LLVM
 *         x86 backend classifies INTEGER/SSE eightbytes); >16-byte aggregates
 *         use generic pointers marked byval (arguments) / sret (returns).
 * LLVM 后端按 .ll 里的签名决定降级方式,所以这一步必须由前端做。 */
static bool api_abi_by_ref(Type *t)
{
    if (!is_c_struct(t)) return false;
    if (!g_target_abi.ms_x64_abi) {
        SysvAbiInfo info = sysv_classify(t);
        return info.memory || t->size > 16 || !sysv_has_pieces(info);
    }
    return t->size != 1 && t->size != 2 && t->size != 4 && t->size != 8;
}

static llvm::Type *api_abi_type(Type *t)
{
    if (!g_target_abi.ms_x64_abi) {
        if (is_c_struct(t) && api_abi_by_ref(t))
            return llvm::PointerType::get(*g_ctx, 0);
        if (is_c_struct(t)) return sysv_coerced_type(t);
        return api_type(t);
    }
    if (!is_c_struct(t)) return api_type(t);
    switch (t->size) {
    case 1:  return llvm::Type::getInt8Ty(*g_ctx);
    case 2:  return llvm::Type::getInt16Ty(*g_ctx);
    case 4:  return llvm::Type::getInt32Ty(*g_ctx);
    case 8:  return llvm::Type::getInt64Ty(*g_ctx);
    default: return llvm::PointerType::get(*g_ctx, 0);
    }
}

/* SysV aggregate attributes: sret on the hidden return pointer and byval on
 * indirect struct parameters. MS x64 keeps the existing manual treatment. */
static void api_attach_function_abi_attrs(llvm::Function *fn, Type *ret,
                                          const std::vector<Type *> &params)
{
    if (!fn || g_target_abi.ms_x64_abi) return;
    unsigned idx = 0;
    if (ret && is_c_struct(ret) && api_abi_by_ref(ret)) {
        fn->addParamAttr(0, llvm::Attribute::getWithStructRetType(*g_ctx, api_type(ret)));
        fn->addParamAttr(0, llvm::Attribute::getWithAlignment(*g_ctx,
                          llvm::Align((uint64_t)(ret->align > 0 ? ret->align : 8))));
        idx = 1;
    }
    for (size_t i = 0; i < params.size(); i++, idx++) {
        Type *pt = params[i];
        if (pt && is_c_struct(pt) && api_abi_by_ref(pt)) {
            fn->addParamAttr(idx, llvm::Attribute::getWithByValType(*g_ctx, api_type(pt)));
            fn->addParamAttr(idx, llvm::Attribute::getWithAlignment(*g_ctx,
                              llvm::Align((uint64_t)(pt->align > 0 ? pt->align : 8))));
        }
    }
}

static void api_attach_call_abi_attrs(llvm::CallInst *call, Type *ret,
                                      const std::vector<Type *> &params)
{
    if (!call || g_target_abi.ms_x64_abi) return;
    unsigned idx = 0;
    if (ret && is_c_struct(ret) && api_abi_by_ref(ret)) {
        call->addParamAttr(0, llvm::Attribute::getWithStructRetType(*g_ctx, api_type(ret)));
        call->addParamAttr(0, llvm::Attribute::getWithAlignment(*g_ctx,
                           llvm::Align((uint64_t)(ret->align > 0 ? ret->align : 8))));
        idx = 1;
    }
    for (size_t i = 0; i < params.size(); i++, idx++) {
        Type *pt = params[i];
        if (pt && is_c_struct(pt) && api_abi_by_ref(pt)) {
            call->addParamAttr(idx, llvm::Attribute::getWithByValType(*g_ctx, api_type(pt)));
            call->addParamAttr(idx, llvm::Attribute::getWithAlignment(*g_ctx,
                                llvm::Align((uint64_t)(pt->align > 0 ? pt->align : 8))));
        }
    }
}

/* 全局变量的初值(源码里写了就用源码的,否则 0) */
static llvm::Constant *api_global_init(GlobalVar &gd)
{
    llvm::Type *t = api_type(gd.ty);
    if (gd.ty->kind == TY_ARRAY) {
        auto *at = llvm::dyn_cast<llvm::ArrayType>(t);
        std::vector<llvm::Constant *> els;
        for (int k = 0; k < gd.ty->alen; k++) {
            long long v = (size_t)k < gd.init_list.size() ? gd.init_list[k] : 0;
            els.push_back(llvm::ConstantInt::get(api_type(gd.ty->base), (uint64_t)v, true));
        }
        if (at) return llvm::ConstantArray::get(at, els);
    } else if (gd.ty->kind == TY_STRUCT) {
        return llvm::Constant::getNullValue(t);
    } else if (gd.ty->kind == TY_F64 || gd.ty->kind == TY_F32) {
        double d = 0;
        memcpy(&d, &gd.init, sizeof(d));
        return llvm::ConstantFP::get(t, d);
    } else if (gd.ty->kind == TY_PTR || gd.ty->kind == TY_FUNC) {
        return llvm::Constant::getNullValue(t);
    }
    return llvm::ConstantInt::get(t, (uint64_t)gd.init, true);
}

static llvm::GlobalVariable *api_global(const char *name, Type *ty)
{
    if (llvm::GlobalVariable *g = g_mod->getNamedGlobal(name)) return g;

    llvm::Constant *init = llvm::Constant::getNullValue(api_type(ty));
    bool pub = false;
    bool found = false;
    bool external = false;
    for (size_t i = 0; i < g_global_defs.size(); i++) {
        if (strcmp(g_global_defs[i].name, name) != 0) continue;
        pub  = g_global_defs[i].is_public;
        external = g_global_defs[i].is_extern;
        if (external) {
            init = nullptr;
        } else {
            init = api_global_init(g_global_defs[i]);
        }
        found = true;
        break;
    }
    if (!found) {
        /* static 局部变量:初值在 g_statics 里 */
        for (size_t i = 0; i < g_statics.size(); i++) {
            const char *sn = g_statics[i].name;
            if (sn && sn[0] == '@') sn++;
            if (!sn || strcmp(sn, name) != 0) continue;
            Type *st = g_statics[i].ty;
            if (st->kind == TY_F64 || st->kind == TY_F32) {
                double d = 0;
                memcpy(&d, &g_statics[i].init, sizeof(d));
                init = llvm::ConstantFP::get(api_type(st), d);
            } else if (st->kind == TY_PTR || st->kind == TY_FUNC) {
                init = llvm::Constant::getNullValue(api_type(st));
            } else {
                init = llvm::ConstantInt::get(api_type(st), (uint64_t)g_statics[i].init, true);
            }
            break;
        }
    }
    auto *gv = new llvm::GlobalVariable(
        *g_mod, api_type(ty), false,
        (pub || external) ? llvm::GlobalValue::ExternalLinkage : llvm::GlobalValue::InternalLinkage,
        init, name);
    return gv;
}

static llvm::AtomicOrdering api_atomic_order(long long o)
{
    switch (o) {
    case 0: return llvm::AtomicOrdering::Monotonic;
    case 2: return llvm::AtomicOrdering::Acquire;
    case 3: return llvm::AtomicOrdering::Release;
    case 4: return llvm::AtomicOrdering::AcquireRelease;
    case 5: return llvm::AtomicOrdering::SequentiallyConsistent;
    default: die("internal error: invalid atomic memory order %lld", o);
    }
    return llvm::AtomicOrdering::SequentiallyConsistent;
}

static void cir_lower(CirFunc &f, Func *src)
{
    /* C struct 在所有函数里都按 C ABI 发;class/interface 仍用 LLVM 聚合值 */
    bool sret = f.ret && api_abi_by_ref(f.ret);

    std::vector<llvm::Type *> pt;
    std::vector<Type *> param_types;
    if (sret) pt.push_back(llvm::PointerType::get(*g_ctx, 0));
    for (size_t i = 0; i < f.params.size(); i++) {
        pt.push_back(api_abi_type(f.params[i].ty));
        param_types.push_back(f.params[i].ty);
    }
    auto *ftype = llvm::FunctionType::get(
        sret ? llvm::Type::getVoidTy(*g_ctx) : api_abi_type(f.ret),
        pt, src ? src->variadic : false);
    /* 可能已有同名"声明"(之前某次调用先建了它),复用,不要再 Create */
    llvm::Function *fn = f.ir_name ? g_mod->getFunction(f.ir_name) : nullptr;
    if (fn) {
        if (fn->getFunctionType() != ftype)
            die("cir: %s declared with a different signature", f.ir_name);
    } else {
        fn = llvm::Function::Create(ftype, llvm::Function::ExternalLinkage, f.ir_name, g_mod.get());
    }
    api_attach_function_abi_attrs(fn, f.ret, param_types);

    /* 所有块先建出来,便于前向引用 */
    std::map<std::string, llvm::BasicBlock *> bbs;
    for (size_t i = 0; i < f.blocks.size(); i++) {
        if (f.blocks[i].dead) continue;   /* 不可达块不建,否则没有终结指令 */
        bbs[f.blocks[i].label] = llvm::BasicBlock::Create(*g_ctx, f.blocks[i].label, fn);
    }

    llvm::BasicBlock *entryBB = bbs[f.blocks[0].label];
    g_b->SetInsertPoint(entryBB);

    /* 槽表:每个槽的类型和归属(参数/局部/全局) */
    std::map<int, CirSlot> slotinfo;
    for (size_t i = 0; i < f.slots.size(); i++) slotinfo[f.slots[i].id] = f.slots[i];

    std::map<int, llvm::AllocaInst *> slotmap;

    auto alloc_at_entry = [&](llvm::Type *t, const char *name) -> llvm::AllocaInst * {
        llvm::BasicBlock *save = g_b->GetInsertBlock();
        g_b->SetInsertPoint(entryBB, entryBB->begin());
        auto *a = g_b->CreateAlloca(t, nullptr, name ? name : "");
        if (g_llvm_cur_anchor) a->setMetadata("clasp.cir", g_llvm_cur_anchor);
        g_b->SetInsertPoint(save);
        return a;
    };

    /* 槽 -> alloca(全部提前分配:取过地址的槽也必须存在) */
    for (size_t i = 0; i < f.slots.size(); i++) {
        const CirSlot &s = f.slots[i];
        if (s.is_global) continue;
        llvm::Type *st = api_type(s.ty);
        if (!st->isSized()) st = g_b->getInt32Ty();
        slotmap[s.id] = alloc_at_entry(st, s.name);
    }

    /* 参数存进对应槽 */
    llvm::Value *sret_ptr = nullptr;
    {
        auto argit = fn->arg_begin();
        if (sret) { sret_ptr = &*argit; ++argit; }
        for (size_t i = 0; i < f.params.size(); i++) {
            llvm::Value *av = &*argit;
            ++argit;
            auto it = slotmap.find(f.params[i].id);
            if (it == slotmap.end()) continue;
            Type *ptype = f.params[i].ty;
            if (is_c_struct(ptype)) {
                if (api_abi_by_ref(ptype))
                    g_b->CreateMemCpy(it->second, llvm::MaybeAlign(1), av, llvm::MaybeAlign(1),
                                      llvm::ConstantInt::get(g_b->getInt64Ty(),
                                                             (uint64_t)ptype->size));
                else if (!g_target_abi.ms_x64_abi)
                    sysv_store_abi_value(ptype, av, it->second);
                else
                    g_b->CreateStore(av, it->second);
            } else {
                g_b->CreateStore(av, it->second);
            }
        }
    }

    /* 值是"函数作用域":CIR 里定义支配使用,跨块引用合法。 */
    std::map<int, llvm::Value *> vals;

    auto slot_ptr = [&](const CirSlot &s) -> llvm::Value * {
        if (s.is_global) return api_global(s.name ? s.name : "g", s.ty);
        auto it = slotmap.find(s.id);
        if (it != slotmap.end()) return it->second;
        auto *a = alloc_at_entry(api_type(s.ty ? s.ty : &ty_i32), s.name);
        slotmap[s.id] = a;
        return a;
    };

    auto getval = [&](CirVal v) -> llvm::Value * {
        if (v.id < 0) {                       /* 负 id = 槽的地址 */
            int sid = -v.id;
            auto si = slotinfo.find(sid);
            if (si != slotinfo.end()) return slot_ptr(si->second);
            die("cir: slot %d used but never allocated", sid);
        }
        auto it = vals.find(v.id);
        if (it == vals.end() || !it->second)
            die("cir: %%t%d used but never defined", v.id);
        return it->second;
    };

    for (size_t bi = 0; bi < f.blocks.size(); bi++) {
        CirBlock &b = f.blocks[bi];
        if (b.dead) continue;
        llvm::BasicBlock *bb = bbs[b.label];
        g_b->SetInsertPoint(bb);
        llvm::MDNode *last_term_anchor = nullptr;

        for (size_t ii = 0; ii < b.instrs.size(); ii++) {
            CirInstr &in = b.instrs[ii];
            llvm::MDNode *anchor = cir_llvm_anchor(in);
            g_llvm_cur_anchor = anchor;
            llvm::Instruction *before = bb->empty() ? nullptr : &bb->back();
            switch (in.op) {
            case CI_CONST: {
                llvm::Type *t = api_type(in.dst.ty);
                llvm::Value *v = nullptr;
                if (in.dst.ty && in.dst.ty->kind == TY_PTR)
                    v = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(t));
                else if (in.dst.ty && (in.dst.ty->kind == TY_F32 || in.dst.ty->kind == TY_F64))
                    v = llvm::ConstantFP::get(t, in.fimm);
                else
                    v = llvm::ConstantInt::get(t, (uint64_t)in.imm, true);
                vals[in.dst.id] = v;
                break;
            }
            case CI_LOAD:
                vals[in.dst.id] = g_b->CreateLoad(api_type(in.dst.ty),
                                                  slot_ptr(in.slot),
                                                  in.dst.ty && in.dst.ty->is_volatile,
                                                  in.slot.name ? in.slot.name : "");
                break;
            case CI_STORE:
                g_b->CreateStore(getval(in.a), slot_ptr(in.slot),
                                 in.slot.ty && in.slot.ty->is_volatile);
                break;

            case CI_LOADP:
                vals[in.dst.id] = g_b->CreateLoad(api_type(in.dst.ty), getval(in.a),
                                                  in.dst.ty && in.dst.ty->is_volatile);
                break;
            case CI_STOREP:
                g_b->CreateStore(getval(in.a), getval(in.b),
                                 in.b.ty && in.b.ty->kind == TY_PTR && in.b.ty->base &&
                                 in.b.ty->base->is_volatile);
                break;
            case CI_ATOMIC_LOAD: {
                Type *t = in.dst.ty;
                llvm::LoadInst *ld = g_b->CreateAlignedLoad(
                    api_type(t), getval(in.a), llvm::MaybeAlign(t->align));
                ld->setAtomic(api_atomic_order(in.imm));
                vals[in.dst.id] = ld;
                break;
            }
            case CI_ATOMIC_STORE: {
                Type *t = in.b.ty;
                llvm::StoreInst *st = g_b->CreateAlignedStore(
                    getval(in.b), getval(in.a), llvm::MaybeAlign(t->align));
                st->setAtomic(api_atomic_order(in.imm));
                break;
            }
            case CI_ATOMIC_RMW: {
                Type *t = in.dst.ty;
                llvm::AtomicRMWInst::BinOp op = (in.bop == 0)
                    ? llvm::AtomicRMWInst::Add : llvm::AtomicRMWInst::Xchg;
                llvm::AtomicRMWInst *rmw = g_b->CreateAtomicRMW(
                    op, getval(in.a), getval(in.b), llvm::MaybeAlign(t->align),
                    api_atomic_order(in.imm));
                vals[in.dst.id] = rmw;
                break;
            }
            case CI_ATOMIC_CAS: {
                Type *t = in.b.ty;
                llvm::AtomicOrdering so = api_atomic_order(in.imm);
                llvm::AtomicOrdering fo = llvm::AtomicOrdering::Monotonic;
                if (so == llvm::AtomicOrdering::SequentiallyConsistent) {
                    fo = llvm::AtomicOrdering::SequentiallyConsistent;
                } else if (so == llvm::AtomicOrdering::Acquire ||
                           so == llvm::AtomicOrdering::AcquireRelease) {
                    fo = llvm::AtomicOrdering::Acquire;
                }
                llvm::AtomicCmpXchgInst *cx = g_b->CreateAtomicCmpXchg(
                    getval(in.a), getval(in.b), getval(in.args[0]),
                    llvm::MaybeAlign(t->align), so, fo);
                llvm::Value *old = g_b->CreateExtractValue(cx, {0u});
                llvm::Value *ok = g_b->CreateExtractValue(cx, {1u});
                llvm::Value *z = g_b->CreateZExt(ok, llvm::Type::getInt32Ty(*g_ctx));
                vals[in.dst.id] = z;
                break;
            }

            /* 字符串常量:变成一个全局常量,用它的指针 */
            case CI_STR: {
                llvm::GlobalVariable *gv = g_b->CreateGlobalString(
                    g_cir_strings[(size_t)in.strid].c_str(), "str");
                vals[in.dst.id] = gv;
                break;
            }

            /* 函数调用:目标还没定义就按声明的形参类型现造一个声明 */
            case CI_CALL: {
                std::vector<llvm::Value *> av;
                std::vector<llvm::Type *> at;
                size_t nfixed = in.callee_params.size();
                for (size_t k = 0; k < in.args.size(); k++) {
                    llvm::Value *v = getval(in.args[k]);
                    Type *at0 = in.args[k].ty;
                    Type *pt  = (k < nfixed) ? in.callee_params[k] : at0;
                    if (at0 && at0->kind == TY_STRUCT) {
                        /* 聚合实参:先落到临时,再按 C ABI 取(整数或指针) */
                        if (!g_target_abi.ms_x64_abi && is_c_struct(at0) && !api_abi_by_ref(at0)) {
                            v = sysv_load_abi_value(at0, v);
                        } else {
                            llvm::Value *agg = g_b->CreateLoad(api_type(at0), v);
                            if (is_c_struct(at0)) {
                            auto *slot = alloc_at_entry(api_type(at0), "arg");
                            g_b->CreateStore(agg, slot);
                            v = api_abi_by_ref(pt) ? (llvm::Value *)slot
                                                   : g_b->CreateLoad(api_abi_type(pt), slot);
                            } else v = agg;
                        }
                    }
                    av.push_back(v);
                }

                /* C struct 按 C ABI 降级;class/interface 仍是聚合值 */
                Type *rt = in.callee_ret;
                bool sret = rt && api_abi_by_ref(rt);
                for (size_t k = 0; k < in.callee_params.size(); k++)
                    at.push_back(api_abi_type(in.callee_params[k]));
                if (sret) at.insert(at.begin(), llvm::PointerType::get(*g_ctx, 0));

                llvm::Function *callee = in.callee ? g_mod->getFunction(in.callee) : nullptr;
                if (!callee) {
                    std::vector<llvm::Type *> decl_at = at;
                    if (decl_at.empty())
                        for (size_t k = 0; k < av.size(); k++) decl_at.push_back(av[k]->getType());
                    llvm::Type *lret = sret ? llvm::Type::getVoidTy(*g_ctx)
                                            : api_abi_type(rt);
                    auto *ft = llvm::FunctionType::get(lret, decl_at,
                                                       in.callee_variadic);
                    callee = llvm::Function::Create(ft, llvm::Function::ExternalLinkage,
                                                    in.callee ? in.callee : "", g_mod.get());
                    api_attach_function_abi_attrs(callee, rt, in.callee_params);
                }

                if (sret) {
                    auto *tmp = alloc_at_entry(api_type(rt), "agg");
                    std::vector<llvm::Value *> all;
                    all.push_back(tmp);
                    all.insert(all.end(), av.begin(), av.end());
                    llvm::CallInst *call = g_b->CreateCall(callee, all);
                    api_attach_call_abi_attrs(call, rt, in.callee_params);
                    vals[in.dst.id] = tmp;
                    break;
                }
                llvm::CallInst *call = g_b->CreateCall(callee, av);
                api_attach_call_abi_attrs(call, rt, in.callee_params);
                llvm::Value *r = call;
                if (in.dst.ty && in.dst.ty->kind == TY_STRUCT) {
                    auto *tmp = alloc_at_entry(api_type(in.dst.ty), "agg");
                    if (!g_target_abi.ms_x64_abi && is_c_struct(in.dst.ty) && !api_abi_by_ref(in.dst.ty))
                        sysv_store_abi_value(in.dst.ty, r, tmp);
                    else
                        g_b->CreateStore(r, tmp);
                    vals[in.dst.id] = tmp;
                } else if (in.dst.ty && in.dst.ty->kind != TY_VOID) {
                    vals[in.dst.id] = r;
                }
                break;
            }

            /* 通过函数指针调用 */
            case CI_ICALL: {
                std::vector<llvm::Value *> av;
                for (size_t k = 0; k < in.args.size(); k++) {
                    llvm::Value *v = getval(in.args[k]);
                    Type *at0 = in.args[k].ty;
                    Type *pt = (k < in.callee_params.size()) ? in.callee_params[k] : at0;
                    if (at0 && at0->kind == TY_STRUCT) {
                        if (!g_target_abi.ms_x64_abi && is_c_struct(at0) && !api_abi_by_ref(at0)) {
                            v = sysv_load_abi_value(at0, v);
                        } else {
                            llvm::Value *agg = g_b->CreateLoad(api_type(at0), v);
                            if (is_c_struct(at0)) {
                            auto *slot = alloc_at_entry(api_type(at0), "arg");
                            g_b->CreateStore(agg, slot);
                            v = api_abi_by_ref(pt) ? (llvm::Value *)slot
                                                   : g_b->CreateLoad(api_abi_type(pt), slot);
                            } else v = agg;
                        }
                    }
                    av.push_back(v);
                }
                Type *rt = in.callee_ret;
                bool sret = rt && api_abi_by_ref(rt);
                std::vector<llvm::Type *> at;
                if (sret) at.push_back(llvm::PointerType::get(*g_ctx, 0));
                for (size_t k = 0; k < in.callee_params.size(); k++)
                    at.push_back(api_abi_type(in.callee_params[k]));
                auto *ft = llvm::FunctionType::get(sret ? llvm::Type::getVoidTy(*g_ctx)
                                                        : api_abi_type(rt),
                                                   at, in.callee_variadic);
                if (sret) {
                    auto *tmp = alloc_at_entry(api_type(rt), "agg");
                    std::vector<llvm::Value *> all;
                    all.push_back(tmp);
                    all.insert(all.end(), av.begin(), av.end());
                    llvm::CallInst *call = g_b->CreateCall(ft, getval(in.a), all);
                    api_attach_call_abi_attrs(call, rt, in.callee_params);
                    vals[in.dst.id] = tmp;
                } else {
                    llvm::CallInst *call = g_b->CreateCall(ft, getval(in.a), av);
                    api_attach_call_abi_attrs(call, rt, in.callee_params);
                    llvm::Value *r = call;
                    if (in.dst.ty && in.dst.ty->kind == TY_STRUCT) {
                        auto *tmp = alloc_at_entry(api_type(in.dst.ty), "agg");
                        if (!g_target_abi.ms_x64_abi && is_c_struct(in.dst.ty) && !api_abi_by_ref(in.dst.ty))
                            sysv_store_abi_value(in.dst.ty, r, tmp);
                        else
                            g_b->CreateStore(r, tmp);
                        vals[in.dst.id] = tmp;
                    } else if (in.dst.ty && in.dst.ty->kind != TY_VOID) {
                        vals[in.dst.id] = r;
                    }
                }
                break;
            }

            case CI_FNADDR: {
                const char *nm = in.callee ? in.callee : "";
                llvm::Function *fn2 = g_mod->getFunction(nm);
                if (!fn2) {
                    /* 函数符号的签名要按 C ABI 降级,和它的定义/调用一致 */
                    bool sret = in.callee_ret && api_abi_by_ref(in.callee_ret);
                    std::vector<llvm::Type *> at;
                    if (sret) at.push_back(llvm::PointerType::get(*g_ctx, 0));
                    for (size_t k = 0; k < in.callee_params.size(); k++)
                        at.push_back(api_abi_type(in.callee_params[k]));
                    llvm::Type *lret = sret ? llvm::Type::getVoidTy(*g_ctx)
                                            : api_abi_type(in.callee_ret);
                    auto *ft = llvm::FunctionType::get(lret, at, in.callee_variadic);
                    fn2 = llvm::Function::Create(ft, llvm::Function::ExternalLinkage, nm, g_mod.get());
                    api_attach_function_abi_attrs(fn2, in.callee_ret, in.callee_params);
                }
                vals[in.dst.id] = fn2;
                break;
            }

            case CI_BINOP: {
                llvm::Value *x = getval(in.a), *y = getval(in.b);
                llvm::Value *r = nullptr;
                Type *t = in.dst.ty ? in.dst.ty : in.a.ty;
                bool un = type_is_unsigned(t);
                if (cir_fp(t)) {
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

            case CI_NOT:
                vals[in.dst.id] = g_b->CreateNot(getval(in.a), "not");
                break;

            /* 字段/下标:一条 GEP */
            case CI_GEP: {
                llvm::Value *base = getval(in.a);
                llvm::Value *r = nullptr;
                if (in.index >= 0) {
                    if (type_is_raw_aggregate(in.gep_ty)) {
                        int off = in.gep_ty->fields[(size_t)in.index].offset;
                        if (off == 0) {
                            r = base;
                        } else {
                            r = g_b->CreateGEP(llvm::Type::getInt8Ty(*g_ctx), base,
                                llvm::ConstantInt::get(g_b->getInt64Ty(), (uint64_t)off), "member");
                        }
                    } else {
                        r = g_b->CreateStructGEP(api_type(in.gep_ty), base, (unsigned)in.index, "member");
                    }
                } else {
                    llvm::Value *idx = getval(in.b);
                    if (!idx->getType()->isIntegerTy(64))
                        idx = g_b->CreateSExt(idx, g_b->getInt64Ty());
                    r = g_b->CreateGEP(api_type(in.gep_ty), base, idx, "index");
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
                case CV_FPTOUI:   r = g_b->CreateFPToUI(x, to); break;
                case CV_SITOFp:   r = g_b->CreateSIToFP(x, to); break;
                case CV_UITOFp:   r = g_b->CreateUIToFP(x, to); break;
                case CV_PTRTOINT: r = g_b->CreatePtrToInt(x, to); break;
                case CV_INTTOPTR: r = g_b->CreateIntToPtr(x, to); break;
                case CV_FPTRUNC:  r = g_b->CreateFPTrunc(x, to); break;
                default:          r = g_b->CreateFPExt(x, to); break;
                }
                vals[in.dst.id] = r;
                break;
            }

            case CI_ANY_PACK: {
                /* dst is the any aggregate; a is the scalar to box. */
                llvm::Value *x = getval(in.a);
                Type *st = in.a.ty;
                llvm::Value *bits = nullptr;
                if (st->kind == TY_F64) {
                    bits = g_b->CreateBitCast(x, g_b->getInt64Ty());
                } else if (st->kind == TY_F32) {
                    llvm::Value *lo = g_b->CreateBitCast(x, g_b->getInt32Ty());
                    bits = g_b->CreateZExt(lo, g_b->getInt64Ty());
                } else if (st->size == 8) {
                    bits = x;
                } else if (st->is_unsigned || st->is_bool || st->kind == TY_RUNE) {
                    bits = g_b->CreateZExt(x, g_b->getInt64Ty());
                } else {
                    bits = g_b->CreateSExt(x, g_b->getInt64Ty());
                }
                llvm::Type *at = api_type(in.dst.ty);
                llvm::Value *tmp = alloc_at_entry(at, "any");
                llvm::Value *agg = llvm::UndefValue::get(at);
                agg = g_b->CreateInsertValue(agg,
                    llvm::ConstantInt::get(g_b->getInt32Ty(), (uint64_t)api_any_tag(st)),
                    {0u});
                agg = g_b->CreateInsertValue(agg, bits, {1u});
                g_b->CreateStore(agg, tmp);
                vals[in.dst.id] = tmp;
                break;
            }

            case CI_ANY_UNPACK: {
                /* a is a pointer to the any aggregate; dst is the requested
                 * scalar type. Check the tag, then extract payload bits. */
                llvm::Value *p = getval(in.a);
                llvm::Type *at = api_type(in.a.ty);
                Type *dt = in.dst.ty;
                int tag = api_any_tag(dt);
                llvm::Value *tagp = g_b->CreateStructGEP(at, p, 0u, "any.tag");
                llvm::Value *got  = g_b->CreateLoad(g_b->getInt32Ty(), tagp);
                llvm::FunctionCallee chk = api_any_check_fn();
                g_b->CreateCall(chk, {got, llvm::ConstantInt::get(g_b->getInt32Ty(), (uint64_t)tag)});
                llvm::Value *payp = g_b->CreateStructGEP(at, p, 1u, "any.payload");
                llvm::Value *bits = g_b->CreateLoad(g_b->getInt64Ty(), payp);
                llvm::Value *r = nullptr;
                if (dt->kind == TY_F64) {
                    r = g_b->CreateBitCast(bits, g_b->getDoubleTy());
                } else if (dt->kind == TY_F32) {
                    llvm::Value *lo = g_b->CreateTrunc(bits, g_b->getInt32Ty());
                    r = g_b->CreateBitCast(lo, g_b->getFloatTy());
                } else {
                    llvm::Type *to = api_type(dt);
                    if (to->isIntegerTy(64)) r = bits;
                    else if (to->isIntegerTy()) r = g_b->CreateTrunc(bits, to);
                    else die("any: unsupported unbox target %s", type_name(dt));
                }
                vals[in.dst.id] = r;
                break;
            }

            case CI_CMP: {
                llvm::Value *x = getval(in.a), *y = getval(in.b);
                bool isfp = cir_fp(in.a.ty);
                bool un = isfp ? false : (in.a.ty && in.a.ty->kind == TY_PTR
                                              ? true : type_is_unsigned(in.a.ty));
                ClaspCmpPred cp = isfp ? clasp_float_pred(in.bop)
                                       : clasp_int_pred(in.bop, un);
                auto pred = clasp_cmp_pred_llvm(cp);
                llvm::Value *c = isfp ? g_b->CreateFCmp(pred, x, y)
                                      : g_b->CreateICmp(pred, x, y);
                vals[in.dst.id] = g_b->CreateZExt(c, api_type(in.dst.ty), "bool");
                break;
            }

            case CI_ALLOCA:
                vals[in.dst.id] = alloc_at_entry(api_type(in.dst.ty), "tmp");
                break;

            case CI_MEMCPY: {
                llvm::Value *d = getval(in.a);
                llvm::Value *s = getval(in.b);
                bool vol = false;
                if (in.a.ty && in.a.ty->kind == TY_PTR && in.a.ty->base && in.a.ty->base->is_volatile)
                    vol = true;
                if (in.b.ty && in.b.ty->is_volatile) vol = true;
                if (in.b.ty && in.b.ty->kind == TY_PTR && in.b.ty->base && in.b.ty->base->is_volatile)
                    vol = true;
                g_b->CreateMemCpy(d, llvm::MaybeAlign(1), s, llvm::MaybeAlign(1),
                                  llvm::ConstantInt::get(g_b->getInt64Ty(), (uint64_t)in.imm), vol);
                break;
            }
            case CI_MEMSET0: {
                llvm::Value *d = getval(in.a);
                bool vol = false;
                if (in.a.ty) {
                    if (in.a.ty->is_volatile) vol = true;
                    if (in.a.ty->kind == TY_PTR && in.a.ty->base && in.a.ty->base->is_volatile)
                        vol = true;
                }
                g_b->CreateMemSet(d, llvm::ConstantInt::get(g_b->getInt8Ty(), 0),
                                  llvm::ConstantInt::get(g_b->getInt64Ty(), (uint64_t)in.imm),
                                  llvm::MaybeAlign(1), vol);
                break;
            }

            default:
                die("cir: instruction %d not lowered yet", (int)in.op);
            }
            if (anchor) {
                llvm_tag_new_instructions(bb, before, anchor);
                last_term_anchor = anchor;
            }
            g_llvm_cur_anchor = nullptr;
        }

        llvm::Instruction *term_before = bb->empty() ? nullptr : &bb->back();
        g_llvm_cur_anchor = last_term_anchor;
        switch (b.term) {
        case CirBlock::T_RET: {
            llvm::Value *v = getval(b.retv);
            if (f.ret && f.ret->kind == TY_STRUCT) {
                if (is_c_struct(f.ret) && sret) {
                    g_b->CreateMemCpy(sret_ptr, llvm::MaybeAlign(1), v, llvm::MaybeAlign(1),
                                      llvm::ConstantInt::get(g_b->getInt64Ty(),
                                                             (uint64_t)f.ret->size));
                    g_b->CreateRetVoid();
                } else if (is_c_struct(f.ret)) {
                    if (!g_target_abi.ms_x64_abi)
                        g_b->CreateRet(sysv_load_abi_value(f.ret, v));
                    else
                        g_b->CreateRet(g_b->CreateLoad(api_abi_type(f.ret), v));
                } else {
                    g_b->CreateRet(g_b->CreateLoad(api_type(f.ret), v));
                }
            } else {
                g_b->CreateRet(v);
            }
            break;
        }
        case CirBlock::T_RET_VOID:
            g_b->CreateRetVoid();
            break;
        case CirBlock::T_JUMP:
            g_b->CreateBr(bbs[b.target]);
            break;
        case CirBlock::T_BRANCH: {
            llvm::Value *c = getval(b.cond);
            if (!c->getType()->isIntegerTy(1))
                c = g_b->CreateICmpNE(c, llvm::ConstantInt::get(c->getType(), 0), "ifcond");
            g_b->CreateCondBr(c, bbs[b.iftrue], bbs[b.iffalse]);
            break;
        }
        default:
            break;
        }
        llvm_tag_new_instructions(bb, term_before, last_term_anchor);
        g_llvm_cur_anchor = nullptr;
    }
}

/* ---- interface:每个 (Interface, Type) 一张 vtable + 一个 as 函数 ---- */
static void emit_impls_api(void)
{
    for (ImplGen *g = g_impls; g; g = g->next) {
        Type *it = find_class(g->iface);
        if (!it) continue;

        std::vector<llvm::Constant *> fns;
        bool ok = true;
        for (int i = 0; i < it->imeths.size(); i++) {
            char *fn = sym3(g->type_seg, g->iface, it->imeths[i].name);
            llvm::Function *f = g_mod->getFunction(fn);
            if (!f) { ok = false; break; }
            fns.push_back(f);
        }
        if (!ok) die("impl %s for %s is missing a method", g->iface, g->type);

        auto *arrTy = llvm::ArrayType::get(llvm::PointerType::get(*g_ctx, 0), fns.size());
        auto *vt = new llvm::GlobalVariable(*g_mod, arrTy, true,
                                            llvm::GlobalValue::PrivateLinkage,
                                            llvm::ConstantArray::get(arrTy, fns),
                                            g->vtbl_name);

        std::string asName = fmt("%s_as_%s", g->type, g->iface);
        Func *asfn = find_func(asName.c_str());
        std::string asSym = (asfn && asfn->ir_name) ? asfn->ir_name : asName;
        llvm::Function *asf = g_mod->getFunction(asSym);
        if (!asf) {
            auto *ft = llvm::FunctionType::get(api_type(it),
                                               {llvm::PointerType::get(*g_ctx, 0)}, false);
            asf = llvm::Function::Create(ft, llvm::Function::ExternalLinkage, asSym, g_mod.get());
        }
        if (asf->empty()) {
            auto *bb = llvm::BasicBlock::Create(*g_ctx, "entry", asf);
            g_b->SetInsertPoint(bb);
            llvm::Value *v0 = llvm::PoisonValue::get(api_type(it));
            llvm::Value *s0 = g_b->CreateInsertValue(v0, &*asf->arg_begin(), 0);
            llvm::Value *vtp = g_b->CreateConstGEP2_64(arrTy, vt, 0, 0);
            llvm::Value *s1 = g_b->CreateInsertValue(s0, vtp, 1);
            g_b->CreateRet(s1);
        }
        asf->setLinkage(llvm::GlobalValue::InternalLinkage);
    }
}

/* 调试/反向定位：把带 !clasp.cir 的 LLVM 指令与没带锚点的指令一起列出。 */
static void dump_llvm_anchors(void)
{
    const char *path = getenv("CLASP_DUMP_LLVM_ANCHORS");
    if (!path || !*path) return;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    long tagged = 0;
    long untagged = 0;
    for (llvm::Function &fn : *g_mod) {
        if (fn.isDeclaration()) continue;
        for (llvm::BasicBlock &bb : fn) {
            for (llvm::Instruction &inst : bb) {
                llvm::MDNode *md = inst.getMetadata("clasp.cir");
                if (md && md->getNumOperands() >= 4) {
                    auto *idmd = llvm::dyn_cast<llvm::ConstantAsMetadata>(md->getOperand(1));
                    auto *filemd = llvm::dyn_cast<llvm::MDString>(md->getOperand(2));
                    auto *linemd = llvm::dyn_cast<llvm::ConstantAsMetadata>(md->getOperand(3));
                    if (idmd && filemd && linemd) {
                        auto *idc = llvm::dyn_cast<llvm::ConstantInt>(idmd->getValue());
                        auto *linec = llvm::dyn_cast<llvm::ConstantInt>(linemd->getValue());
                        if (idc && linec) {
                            fprintf(f, "cir#%llu\t%s:%llu\t%s\t%s\t%s\n",
                                    (unsigned long long)idc->getZExtValue(),
                                    filemd->getString().str().c_str(),
                                    (unsigned long long)linec->getZExtValue(),
                                    fn.getName().str().c_str(),
                                    bb.getName().str().c_str(),
                                    inst.getOpcodeName());
                            tagged++;
                            continue;
                        }
                    }
                }
                fprintf(f, "-\t-\t%s\t%s\t%s\n",
                        fn.getName().str().c_str(), bb.getName().str().c_str(),
                        inst.getOpcodeName());
                untagged++;
            }
        }
    }
    fprintf(f, "# tagged=%ld untagged=%ld\n", tagged, untagged);
    fclose(f);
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
    cir_verify_program(g_cir);

    /* 2) 打印 CIR(给人看,失败也不影响) */
    {
        const char *dump = getenv("CLASP_DUMP_CIR");
        if (dump) {
            FILE *cir = fopen(dump, "wb");
            if (cir) { cir_print_into(cir, g_cir); fclose(cir); }
        }
    }
    const char *mlir_path = getenv("CLASP_EMIT_MLIR");
#ifdef CLASP_WITH_MLIR
    if (mlir_path && *mlir_path) {
        if (!mlir_poc_emit(mlir_path)) {
            fprintf(stderr, "clasp: mlir-poc emission failed\n");
            exit(3);
        }
    }
#else
    (void)mlir_path;
#endif

    /* 3) CIR -> LLVM */
    g_ctx = std::make_unique<llvm::LLVMContext>();
    g_mod = std::make_unique<llvm::Module>("clasp", *g_ctx);
    g_mod->setTargetTriple(llvm::Triple(g_target_abi.triple));
    g_b = new llvm::IRBuilder<>(*g_ctx);
    for (size_t i = 0; i < order.size(); i++) cir_lower(g_cir.funcs[order[i].first], order[i].second);
    /* 和文本后端保持一致:非 public、非 extern "C"、非方法、非 main 的函数是内部链接。
     * 调用点可能先建过 External 的声明,所以统一在 lowering 之后改一次。 */
    for (Func *f = g_funcs; f; f = f->next) {
        llvm::Function *fn = g_mod->getFunction(f->ir_name);
        if (!fn) continue;
        if (f->is_inline) fn->addFnAttr(llvm::Attribute::AlwaysInline);
        if (f->is_pure)        fn->setDoesNotAccessMemory();
        else if (f->is_readonly) fn->setOnlyReadsMemory();
        if (!f->body) continue;
        bool hidden = !f->is_public && !f->is_extern && !f->is_c_abi &&
                      strcmp(f->name, "main") != 0;
        if (!hidden) continue;
        fn->setLinkage(llvm::GlobalValue::InternalLinkage);
    }
    emit_impls_api();

    /* 4) 验证 */
    std::string err;
    llvm::raw_string_ostream os(err);
    if (llvm::verifyModule(*g_mod, &os)) {
        fprintf(stderr, "clasp: generated IR is invalid:\n%s\n", os.str().c_str());
        exit(2);
    }
    /* 语言目前不支持动态 alloca。LLVM verifyModule 允许循环里的 alloca，
     * 但这样的静态临时槽会每轮移动栈指针；我们的 CIR 降级统一走
     * alloc_at_entry，这里把它变成可自动检查的不变量。 */
    for (llvm::Function &fn : *g_mod) {
        if (fn.isDeclaration()) continue;
        for (llvm::BasicBlock &bb : fn) {
            if (&bb == &fn.getEntryBlock()) continue;
            for (llvm::Instruction &inst : bb) {
                if (llvm::isa<llvm::AllocaInst>(inst)) {
                    fprintf(stderr, "clasp: generated IR has static alloca outside entry in %s\n",
                            fn.getName().str().c_str());
                    exit(2);
                }
            }
        }
    }
    dump_llvm_anchors();

    /* 5) 写文件 */
    std::string text;
    llvm::raw_string_ostream ts(text);
    g_mod->print(ts, nullptr);
    ts.flush();
    fputs(text.c_str(), out);
}

#endif /* CLASP_API */
