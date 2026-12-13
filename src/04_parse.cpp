static Node *expr(void);
static Node *assign(void);
static Node *stmt(void);
/* 编译期求值:只支持字面量、constexpr 名字、和四则运算 */
static bool eval_const(Node *n, long long *out)
{
    if (!n) return false;
    switch (n->kind) {
    case ND_NUM: *out = n->ival; return true;
    case ND_NEG: {
        long long v;
        if (!eval_const(n->lhs, &v)) return false;
        *out = -v;
        return true;
    }
    case ND_VAR: {
        Local *l = n->local;
        if (l && l->is_constexpr) { *out = l->cval; return true; }
        return false;
    }
    case ND_SHL: case ND_SHR: case ND_AND: case ND_OR: case ND_XOR: {
        long long a, b;
        if (!eval_const(n->lhs, &a) || !eval_const(n->rhs, &b)) return false;
        switch (n->kind) {
        case ND_SHL: *out = a << b; break;
        case ND_SHR: *out = a >> b; break;
        case ND_AND: *out = a & b;  break;
        case ND_OR:  *out = a | b;  break;
        default:     *out = a ^ b;  break;
        }
        return true;
    }
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_MOD: {
        long long a, b;
        if (!eval_const(n->lhs, &a) || !eval_const(n->rhs, &b)) return false;
        if ((n->kind == ND_DIV || n->kind == ND_MOD) && b == 0) return false;
        switch (n->kind) {
        case ND_ADD: *out = a + b; break;
        case ND_SUB: *out = a - b; break;
        case ND_MUL: *out = a * b; break;
        case ND_DIV: *out = a / b; break;
        default:    *out = a % b; break;
        }
        return true;
    }
    }
    return false;
}

static Node *decl_core(void);
static bool is_flt(Type *t) { return t && (t->kind == TY_F64 || t->kind == TY_F32); }

static Node *bin_int(Node *l, Node *r, int kind, const char *op);

static Node *new_node(int kind, Type *ty)
{
    Node *n = xmalloc(sizeof(Node));
    n->kind = kind;
    n->ty   = ty;
    n->line = peek()->line;
    return n;
}

/* char 与其它整数之间必须显式转换;字面量可以,因为它就是写字的人给的常量 */
static bool is_char_mismatch(Type *to, Type *from, Node *rhs)
{
    if (!to || !from) return false;
    if (to->kind != TY_I8 && from->kind != TY_I8) return false;
    if (to->kind == TY_I8 && from->kind == TY_I8 && to->is_char == from->is_char) return false;
    if (rhs && rhs->kind == ND_NUM) return false;
    return true;
}
static void expect_cond(Node *n, const char *what)
{
    if (!is_int(n->ty)) type_err(n->line, "%s condition must be an integer, got %s", what, type_name(n->ty));
}

static void expect_lvalue(Node *n)
{
    if (n->kind != ND_VAR && n->kind != ND_MEMBER && n->kind != ND_DEREF && n->kind != ND_INDEX)
        type_err(n->line, "expected an assignable location (variable, field, or *pointer)");
}

static NodeList *push(NodeList *l, Node *n)
{
    NodeList *x = xmalloc(sizeof(NodeList));
    x->node = n;
    if (!l) return x;
    NodeList *p = l;
    while (p->next) p = p->next;
    p->next = x;
    return l;
}

static bool is_type_start(Token *t)
{
    if (t->kind != TK_IDENT) return false;
    static const char *kw[] = {"void", "char", "short", "int", "long", "struct", "unsigned", "signed", "auto", "typeof", "ref", "fn", "double", "float", "bool", NULL};
    for (int i = 0; kw[i]; i++)
        if (strcmp(t->text, kw[i]) == 0) return true;
    return find_class(t->text) != NULL || find_alias(t->text) != NULL;
}

static bool type_is_unsigned(Type *t)
{
    return t && t->is_unsigned;
}

/* 把内置整数类型复制一份并打上 unsigned 标记 */
static Type *make_unsigned(Type *t)
{
    if (!is_int(t)) return t;
    Type *u = xmalloc(sizeof(Type));
    *u = *t;
    u->is_unsigned = true;
    return u;
}

static Node *expr(void);

static Type *declspec(void)
{
    Type *ty = NULL;
    bool  uns = false;
    bool  cst = false;
    if (is_ident(peek(), "const") &&
        (is_type_start(&toks[tok_i + 1]) || is_ident(&toks[tok_i + 1], "unsigned") ||
         is_ident(&toks[tok_i + 1], "signed") || is_ident(&toks[tok_i + 1], "struct") ||
         is_ident(&toks[tok_i + 1], "ref") || is_ident(&toks[tok_i + 1], "typeof"))) {
        next();
        cst = true;
    }
    if (is_ident(peek(), "fn") && is_punct(&toks[tok_i + 1], "(")) {
        next();
        next();
        Type *ps[16];
        int   np = 0;
        if (!accept(")")) {
            for (;;) {
                if (is_ident(peek(), "void") && is_punct(&toks[tok_i + 1], ")")) {
                    next();
                    break;
                }
                Type *pt = declspec();
                if (np < 16) ps[np++] = pt;
                if (!accept(",")) break;
            }
            expect(")");
        }
        expect("->");
        Type *rt = declspec();
        Type **copy = xmalloc(sizeof(Type *) * (size_t)(np ? np : 1));
        for (int i = 0; i < np; i++) copy[i] = ps[i];
        Type *ft = func_type(rt, copy, np);
        
        return ft;
    }
    if (is_ident(peek(), "ref")) {
        next();
        return ptr_to(declspec());
    }
    if (is_ident(peek(), "typeof")) {
        next();
        expect("(");
        Node *e = expr();
        expect(")");
        ty = e->ty;
        /* 指针只用 ref 表示;* 只为乘法而生 */
        return ty;
    }
    while (is_ident(peek(), "unsigned") || is_ident(peek(), "signed")) {
        if (is_ident(peek(), "unsigned")) uns = true;
        next();
    }
    if (accept("struct")) {
        char *n = expect_ident();
        ty = find_class(n);
        if (!ty) die("unknown struct %s", n);
    } else if (accept("void")) ty = &ty_void;
    else if (accept("double")) ty = &ty_f64;
    else if (accept("float")) ty = &ty_f32;
    else if (accept("bool")) {
        Type *b = xmalloc(sizeof(Type));
        *b = ty_i32;
        b->is_bool = true;
        ty = b;
    }
    else if (accept("char")) {
        Type *c = xmalloc(sizeof(Type));
        *c = ty_i8;
        c->is_char = true;
        ty = c;
    }
    else if (accept("short")) ty = &ty_i16;
    else if (accept("int")) ty = &ty_i32;
    else if (accept("long")) ty = &ty_i64;
    else if (uns) ty = &ty_i32;
    else if (peek()->kind == TK_IDENT && find_alias(peek()->text)) ty = find_alias(next()->text); /* unsigned 单独出现 = unsigned int */
    else if (peek()->kind == TK_IDENT && find_class(peek()->text)) ty = find_class(next()->text);
    else die("expected a type, got '%s'", peek()->text);
    /* 指针只用 ref 表示;* 只为乘法而生 */
    if (uns) {
        ty = make_unsigned(ty);
        ty->is_char = false; /* unsigned char 不是 char */
    }
    if (cst) {
        Type *c = xmalloc(sizeof(Type));
        *c = *ty;
        c->is_const = true;
        ty = c;
    }
    return ty;
}

static void check_call_args(Node *call, Func *f)
{
    int na = 0;
    for (NodeList *l = call->args; l; l = l->next) na++;
    if (na < f->nparams)
        type_err(call->line, "%s expects %d arguments, got %d", f->name, f->nparams, na);
    if (!f->variadic && na > f->nparams)
        type_err(call->line, "%s accepts %d arguments, got %d", f->name, f->nparams, na);
    int i = 0;
    for (NodeList *l = call->args; l && i < f->nparams; l = l->next, i++) {
        Type *pt = f->params[i], *at = l->node->ty;
        bool to_void = (pt->kind == TY_PTR && pt->base->kind == TY_VOID);
        bool decay = to_void ? (at->kind == TY_PTR || at->kind == TY_ARRAY)
                             : (pt->kind == TY_PTR && at->kind == TY_ARRAY && type_eq(pt->base, at->base));
        if (!decay && !type_eq(pt, at) && !(is_int(pt) && is_int(at)))
            type_err(l->node->line, "argument %d of %s should be %s, got %s", i + 1, f->name,
                     type_name(pt), type_name(at));
    }
}

static bool always_returns(Node *n)
{
    if (!n) return false;
    if (n->kind == ND_RETURN) return true;
    if (n->kind == ND_BLOCK) {
        Node *last = NULL;
        for (NodeList *l = n->list; l; l = l->next) last = l->node;
        return always_returns(last);
    }
    if (n->kind == ND_IF) return n->els && always_returns(n->then) && always_returns(n->els);
    return false;
}

static void check_body(Func *f)
{
    if (f->ret->kind == TY_VOID || !f->body) return;
    if (!always_returns(f->body))
        type_err(f->body->line, "%s returns %s, but not all paths return a value", f->name,
                 type_name(f->ret));
}
static Node *primary(void)
{
    if (accept("(")) {
        Node *n = expr();
        expect(")");
        return n;
    }
    Token *t = peek();
    if (t->kind == TK_NUM) {
        next();
        Type *lt = &ty_i32;
        if (t->ival > 2147483647LL && t->ival <= 4294967295LL) {
            Type *u = xmalloc(sizeof(Type));
            *u = ty_i32;
            u->is_unsigned = true;
            lt = u;
        } else if (t->ival > 4294967295LL) {
            lt = &ty_i64;
        }
        Node *n = new_node(ND_NUM, lt);
        n->ival = t->ival;
        if ((isdigit((unsigned char)t->text[0]) || t->text[0] == '.') &&
            (strchr(t->text, '.') || strchr(t->text, 'e') || strchr(t->text, 'E'))) {
            size_t tl = strlen(t->text);
            n->ty   = (tl > 0 && (t->text[tl - 1] == 'f' || t->text[tl - 1] == 'F')) ? &ty_f32 : &ty_f64;
            n->name = t->text;
        }
        return n;
    }
    if (t->kind == TK_STR) {
        next();
        Node *n = new_node(ND_STR, ptr_to(&ty_i8));
        n->str  = t->str;
        n->slen = t->slen;
        n->gname = fmt("@.str%zu", g_strlits.size());
        g_strlits.push_back(StrLit{n->gname, t->str, t->slen});


        n->ival = (long long)g_strlits.size() - 1;
        return n;
    }
    if (t->kind == TK_IDENT) {
        next();
        char *name = t->text;
        /* math.abs(5) —— 名字是命名空间就用 . 走限定查找,和成员访问同一个符号 */
        while (is_punct(peek(), ".") && toks[tok_i + 1].kind == TK_IDENT && is_namespace(name)) {
            next();
            char *part = expect_ident();
            name = sym2(name, part);
        }
        /* a::b::c -> a_b_c —— 编译期解析,不经过符号表的隐式规则 */
        while (is_punct(peek(), "::") && toks[tok_i + 1].kind == TK_IDENT) {
            next();
            char *part = expect_ident();
            name = sym2(name, part);
        }
        if (strcmp(name, "_Generic") == 0 && is_punct(peek(), "(")) {
            next();
            Node *ctrl = assign();
            Type *ct = ctrl->ty;
            if (ct->kind == TY_ARRAY) ct = ptr_to(ct->base);   /* 数组先退化成指针 */
            Node *chosen = NULL;
            bool  hasdef = false;
            while (accept(",")) {
                if (is_ident(peek(), "default")) {
                    next();
                    expect(":");
                    Node *e = assign();
                    if (!chosen) { chosen = e; hasdef = true; }
                    continue;
                }
                Type *bt = declspec();
                expect(":");
                Node *e = assign();
                if (!chosen && type_eq(bt, ct)) chosen = e;
            }
            expect(")");
            if (!chosen)
                die("_Generic on type %s has no matching branch and no default", type_name(ct));
            (void)hasdef;
            /* C 里 _Generic 选出的是函数designator,后面可以直接跟实参 */
            if (is_punct(peek(), "(") && chosen->kind == ND_FPTR) {
                next();
                Node *call = new_node(ND_CALL, chosen->fn->ret);
                call->name = chosen->fn->name;
                call->fn   = chosen->fn;
                if (!accept(")")) {
                    do {
                        call->args = push(call->args, assign());
                    } while (accept(","));
                    expect(")");
                }
                return call;
            }
            return chosen;
        }
        /* Dir.UP —— 枚举成员的限定访问(纯编译期,和裸 UP 生成完全相同的 IR) */
        if (is_punct(peek(), ".") && toks[tok_i + 1].kind == TK_IDENT && is_enum_type_name(name)) {
            next();
            char *mn = expect_ident();
            EnumConst *m = find_enum_member(name, mn);
            if (!m) die("'%s' has no member '%s'", name, mn);
            Node *n = new_node(ND_NUM, m->ty);
            n->ival = m->val;
            return n;
        }
        EnumConst *ec = find_enum_const(name);
        if (ec)   /* 裸名不再接受:一个概念只有一种写法 */
            die("'%s' is a member of enum '%s' -- write %s.%s", name, ec->owner, ec->owner, name);
        if (strcmp(name, "null") == 0) {
            Node *n = new_node(ND_NUM, ptr_to(&ty_void));
            n->name = (char *)"null";
            return n;
        }
        if (strcmp(name, "true") == 0) {
            Node *n = new_node(ND_NUM, &ty_i32);
            n->ival = 1;
            return n;
        }
        if (strcmp(name, "false") == 0) {
            Node *n = new_node(ND_NUM, &ty_i32);
            n->ival = 0;
            return n;
        }        if (strcmp(name, "ref") == 0 && is_punct(peek(), "(")) {
            next();
            Node *x = expr();
            expect(")");
            expect_lvalue(x);
            Node *n = new_node(ND_ADDR, ptr_to(x->ty));
            n->lhs = x;
            return n;
        }
        if (strcmp(name, "deref") == 0 && is_punct(peek(), "(")) {
            next();
            Node *x = expr();
            expect(")");
            if (x->ty->kind != TY_PTR) die("deref() needs a pointer, got %s", type_name(x->ty));
            Node *n = new_node(ND_DEREF, x->ty->base);
            n->lhs = x;
            return n;
        }        if (strcmp(name, "move") == 0 && is_punct(peek(), "(")) {
            next();
            Node *in = assign();
            expect(")");
            if (in->ty->kind != TY_STRUCT || !in->ty->has_dtor)
                die("move() requires a resource type (a class with ~Name())");
            Node *m = new_node(ND_MOVE, in->ty);
            m->lhs = in;
            return m;
        }
        if (is_punct(peek(), "(")) {
            Local *fl = find_local(name);
            if (fl && fl->ty->kind == TY_FUNC) {
                next();
                Node *call = new_node(ND_ICALL, fl->ty->ret);
                call->local = fl;
                if (!accept(")")) {
                    do {
                        call->args = push(call->args, assign());
                    } while (accept(","));
                    expect(")");
                }
                return call;
            }
            next();
            Node *call = new_node(ND_CALL, NULL);
            call->name = name;
            call->fn   = find_func(qualified(name));
            if (!call->fn) call->fn = find_func(name);
            if (!call->fn) die("undeclared function '%s'", name);
            if (!accept(")")) {
                do {
                    call->args = push(call->args, assign());
                } while (accept(","));
                expect(")");
            }
            check_call_args(call, call->fn);
            call->ty = call->fn->ret;
            call->ty = call->fn->ret;
            return call;
        }
        Func *pf = find_func(qualified(name));
        if (!pf) pf = find_func(name);
        if (pf) {
            Node *fp = new_node(ND_FPTR, func_type(pf->ret, pf->params, pf->nparams));
            fp->fn = pf;
            return fp;
        }
        Local *l = find_local(name);
        if (!l && g_cur_class) {
            int idx = -1;
            for (int i = 0; i < g_cur_class->fields.size(); i++)
                if (strcmp(g_cur_class->fields[i].name, name) == 0) idx = i;
            if (idx >= 0) {
                Local *th = find_local("this");
                if (th) {
                    Node *v = new_node(ND_VAR, th->ty);
                    v->name  = (char *)"this";
                    v->local = th;
                    Node *d = new_node(ND_DEREF, g_cur_class);
                    d->lhs  = v;
                    Node *m = new_node(ND_MEMBER, g_cur_class->fields[idx].ty);
                    m->lhs   = d;
                    m->field = idx;
                    m->name  = name;
                    return m;
                }
            }
        }
        if (!l) die("undeclared variable '%s'", name);
        Node *n = new_node(ND_VAR, l->ty);
        n->name  = name;
        n->local = l;
        return n;
    }
    die("unexpected '%s'", t->text);
    return NULL;
}

static Node *postfix_tail(Node *n)
{
    for (;;) {
        if (is_punct(peek(), "++") || is_punct(peek(), "--")) {
            int  inc = is_punct(peek(), "++");
            next();
            expect_lvalue(n);
            Node *x = new_node(inc ? ND_POSTINC : ND_POSTDEC, n->ty);
            x->lhs = n;
            n = x;
            continue;
        }
        if (is_punct(peek(), "[")) {
            next();
            if (n->ty->kind != TY_ARRAY && n->ty->kind != TY_PTR) die("subscript is only valid on arrays and pointers");
            Node *idx = expr();
            expect("]");
            Node *x = new_node(ND_INDEX, n->ty->base);
            x->lhs = n;
            x->rhs = idx;
            n = x;
            continue;
        }
        if (is_punct(peek(), "->"))
            die("use '.' instead of '->' -- pointers dereference automatically (p.x)");
        if (!is_punct(peek(), ".")) break;
        next();   /* 成员访问只有 `.`:指针自动解引用,不需要 -> */

        char *nm  = expect_ident();
        /* p.x 里 p 是指针时自动退一层(和 Go 一样,codegen 早就支持了) */
        bool  was_ptr = (n->ty->kind == TY_PTR);
        Type *st  = was_ptr ? n->ty->base : n->ty;
        int idx = -1;
        for (int i = 0; i < st->fields.size(); i++)
            if (strcmp(st->fields[i].name, nm) == 0) idx = i;

        if (st->is_iface) {
            if (!is_punct(peek(), "(")) die("interface %s has no accessible fields", st->name);
            int mi = -1;
            for (int i = 0; i < st->imeths.size(); i++)
                if (strcmp(st->imeths[i].name, nm) == 0) mi = i;
            if (mi < 0) die("interface %s has no method %s", st->name, nm);
            next();
            Node *call = new_node(ND_IFACE_CALL, st->imeths[mi].ret);
            call->lhs            = n;
            call->field          = mi;
            call->name           = nm;
            call->is_method_call = was_ptr; /* 接收者是不是指针 */
            if (!accept(")")) {
                do {
                    call->args = push(call->args, assign());
                } while (accept(","));
                expect(")");
            }
            n = call;
            continue;
        }
        if (is_punct(peek(), "(")) {
            if (idx >= 0) die("%s is a field, not a method", nm);
            char *irn = sym2(st->name, nm);
            Func *f = find_func(irn);
            if (!f) die("class %s has no method %s", st->name, nm);
            next();
            Node *call = new_node(ND_CALL, f->ret);
            call->fn = f;
            call->is_method_call = true;
            if (!was_ptr) {
                Node *a = new_node(ND_ADDR, ptr_to(st));
                a->lhs = n;
                call->args = push(call->args, a);
            } else {
                call->args = push(call->args, n);
            }
            if (!accept(")")) {
                do {
                    call->args = push(call->args, assign());
                } while (accept(","));
                expect(")");
            }
            check_call_args(call, f);
            n = call;
            continue;
        }
        if (idx < 0) die("class %s has no field %s", st->name, nm);
        if (idx < 0) die("class %s has no field %s", st->name, nm);
        Node *d = n;   /* gen_addr 会处理指针接收者 */
        Node *m = new_node(ND_MEMBER, st->fields[idx].ty);
        m->lhs  = d;
        m->field = idx;
        m->name = nm;
        n = m;
    }
    return n;
}

static Node *postfix(void)
{
    return postfix_tail(primary());
}

static Node *one_node(void)
{
    Node *o = new_node(ND_NUM, &ty_i32);
    o->ival = 1;
    return o;
}

static Node *unary(void)
{
    if (accept("!")) {
        Node *x = unary();
        Node *z = new_node(ND_NUM, &ty_i32);
        z->ival = 0;
        Node *n = new_node(ND_EQ, &ty_i32);
        n->lhs = x;
        n->rhs = z;
        return n;
    }
    if (is_ident(peek(), "ref") && is_punct(&toks[tok_i + 1], "(")) {
        next();
        next();
        Node *x = expr();
        expect(")");
        expect_lvalue(x);
        Node *n = new_node(ND_ADDR, ptr_to(x->ty));
        n->lhs = x;
        return n;
    }
    if (is_ident(peek(), "deref") && is_punct(&toks[tok_i + 1], "(")) {
        next();
        next();
        Node *x = expr();
        expect(")");
        if (x->ty->kind != TY_PTR) die("deref() needs a pointer, got %s", type_name(x->ty));
        Node *n = new_node(ND_DEREF, x->ty->base);
        n->lhs = x;
        return postfix_tail(n);
    }
    if (is_ident(peek(), "sizeof")) {
        next();
        Type *ty;
        if (is_punct(peek(), "(") && is_type_start(&toks[tok_i + 1])) {
            next();
            ty = declspec();
            expect(")");
        } else {
            ty = unary()->ty;
        }
        Node *n = new_node(ND_NUM, &ty_i64);
        n->ival = ty->size;
        return n;
    }
    if (is_punct(peek(), "(") && is_type_start(&toks[tok_i + 1])) {
        next();
        Type *ty = declspec();
        expect(")");
        Node *e = unary();
        Node *n = new_node(ND_CAST, ty);
        n->lhs = e;
        return n;
    }
    if (accept("++")) {
        Node *x = unary();
        expect_lvalue(x);
        Node *bin = bin_int(x, one_node(), ND_ADD, "++");
        Node *a   = new_node(ND_ASSIGN, x->ty);
        a->lhs = x;
        a->rhs = bin;
        return a;
    }
    if (accept("--")) {
        Node *x = unary();
        expect_lvalue(x);
        Node *bin = bin_int(x, one_node(), ND_SUB, "--");
        Node *a   = new_node(ND_ASSIGN, x->ty);
        a->lhs = x;
        a->rhs = bin;
        return a;
    }
    if (accept("~")) {
        Node *x = unary();
        Node *n = new_node(ND_BNOT, x->ty);
        n->lhs = x;
        return n;
    }
    if (accept("-")) {
        Node *x = unary();
        Node *n = new_node(ND_NEG, x->ty);
        n->lhs = x;
        return n;
    }
    if (accept("&")) {
        Node *x = unary();
        Node *n = new_node(ND_ADDR, ptr_to(x->ty));
        n->lhs = x;
        return n;
    }
    if (accept("*")) {
        Node *x = unary();
        if (x->ty->kind != TY_PTR) die("'*' requires a pointer");
        Node *n = new_node(ND_DEREF, x->ty->base);
        n->lhs = x;
        return n;
    }
    return postfix();
}

static Node *bin_int(Node *l, Node *r, int kind, const char *op)
{
    if (is_flt(l->ty) || is_flt(r->ty)) {
        int   cmp = (kind >= ND_EQ && kind <= ND_GE);
        Type *fy  = (l->ty->kind == TY_F64 || r->ty->kind == TY_F64) ? &ty_f64 : &ty_f32;
        Node *x   = new_node(kind, cmp ? &ty_i32 : fy);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
    if (kind == ND_SUB &&
        (l->ty->kind == TY_PTR || l->ty->kind == TY_ARRAY) &&
        (r->ty->kind == TY_PTR || r->ty->kind == TY_ARRAY)) {
        if (kind == ND_SUB) {
            Node *x = new_node(kind, &ty_i64);
            x->lhs = l;
            x->rhs = r;
            return x;
        }
    }
    if ((kind == ND_ADD || kind == ND_SUB) &&
        (((l->ty->kind == TY_PTR || l->ty->kind == TY_ARRAY) && is_int(r->ty)) ||
         (is_int(l->ty) && (r->ty->kind == TY_PTR || r->ty->kind == TY_ARRAY)))) {
        Type *pt = l->ty->kind == TY_ARRAY ? ptr_to(l->ty->base)
                 : r->ty->kind == TY_ARRAY ? ptr_to(r->ty->base)
                 : l->ty->kind == TY_PTR ? l->ty : r->ty;
        Node *x = new_node(kind, pt);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
    if (l->ty->kind == TY_F64 || r->ty->kind == TY_F64) {
        int cmp = (kind >= ND_EQ && kind <= ND_GE);
        Node *x = new_node(kind, cmp ? &ty_i32 : &ty_f64);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
    if (!is_int(l->ty) || !is_int(r->ty))
        type_err(l->line, "'%s' requires integer operands, got %s and %s", op, type_name(l->ty),
                 type_name(r->ty));
    Node *x = new_node(kind, l->ty);
    x->lhs = l;
    x->rhs = r;
    return x;
}

static Node *mul(void)
{
    Node *n = unary();
    for (;;) {
        if (accept("*")) n = bin_int(n, unary(), ND_MUL, "*");
        else if (accept("/")) n = bin_int(n, unary(), ND_DIV, "/");
        else if (accept("%")) n = bin_int(n, unary(), ND_MOD, "%");
        else return n;
    }
}

static Node *add(void)
{
    Node *n = mul();
    for (;;) {
        if (accept("+")) n = bin_int(n, mul(), ND_ADD, "+");
        else if (accept("-")) n = bin_int(n, mul(), ND_SUB, "-");
        else return n;
    }
}

static Node *cmp_int(Node *l, Node *r, int kind, const char *op)
{
    if (l->ty->kind == TY_F64 || r->ty->kind == TY_F64) {
        Node *x = new_node(kind, &ty_i32);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
    if (is_flt(l->ty) || is_flt(r->ty)) {
        Node *x = new_node(kind, &ty_i32);
        x->lhs = l;
        x->rhs = r;
        return x;
    }
    bool ok_ptr = (l->ty->kind == TY_PTR && (is_int(r->ty) || r->ty->kind == TY_PTR || r->ty->kind == TY_FUNC)) ||
                  (r->ty->kind == TY_PTR && (is_int(l->ty) || l->ty->kind == TY_FUNC));
    if (!(is_int(l->ty) && is_int(r->ty)) && !ok_ptr)
        type_err(l->line, "'%s' cannot compare %s with %s", op, type_name(l->ty),
                 type_name(r->ty));
    Node *x = new_node(kind, &ty_i32);
    x->lhs = l;
    x->rhs = r;
    x->ty = &ty_i32;
    return x;
}

static Node *shift(void)
{
    Node *n = add();
    for (;;) {
        if (accept("<<")) n = bin_int(n, add(), ND_SHL, "<<");
        else if (accept(">>")) n = bin_int(n, add(), ND_SHR, ">>");
        else return n;
    }
}

static Node *rel(void)
{
    Node *n = shift();
    for (;;) {
        if (accept("<")) n = cmp_int(n, shift(), ND_LT, "<");
        else if (accept("<=")) n = cmp_int(n, shift(), ND_LE, "<=");
        else if (accept(">")) n = cmp_int(n, shift(), ND_GT, ">");
        else if (accept(">=")) n = cmp_int(n, shift(), ND_GE, ">=");
        else return n;
    }
}

static Node *eq(void)
{
    Node *n = rel();
    for (;;) {
        if (accept("==")) n = cmp_int(n, rel(), ND_EQ, "==");
        else if (accept("!=")) n = cmp_int(n, rel(), ND_NE, "!=");
        else return n;
    }
}

static Node *band(void)
{
    Node *n = eq();
    while (accept("&")) n = bin_int(n, eq(), ND_AND, "&");
    return n;
}

static Node *bxor(void)
{
    Node *n = band();
    while (accept("^")) n = bin_int(n, band(), ND_XOR, "^");
    return n;
}

static Node *bor(void)
{
    Node *n = bxor();
    while (accept("|")) n = bin_int(n, bxor(), ND_OR, "|");
    return n;
}

static Node *land(void)
{
    Node *n = bor();
    while (accept("&&")) {
        Node *x = new_node(ND_LAND, &ty_i32);
        x->lhs = n;
        x->rhs = bor();
        n = x;
    }
    return n;
}

static Node *lor(void)
{
    Node *n = land();
    while (accept("||")) {
        Node *x = new_node(ND_LOR, &ty_i32);
        x->lhs = n;
        x->rhs = land();
        n = x;
    }
    return n;
}

static Node *cond_expr(void)
{
    Node *c = lor();
    if (!accept("?")) return c;
    Node *n = new_node(ND_COND, NULL);
    n->cond = c;
    n->then = expr();
    expect(":");
    n->els = cond_expr();
    if (!type_eq(n->then->ty, n->els->ty) && !(is_int(n->then->ty) && is_int(n->els->ty)))
        type_err(n->line, "?: branches have different types: %s and %s",
                 type_name(n->then->ty), type_name(n->els->ty));
    n->ty = n->then->ty;
    return n;
}

static Node *assign(void)
{
    Node *n = cond_expr();
    {
        int op = -1;
        if (is_punct(peek(), "+=")) op = ND_ADD;
        else if (is_punct(peek(), "-=")) op = ND_SUB;
        else if (is_punct(peek(), "*=")) op = ND_MUL;
        else if (is_punct(peek(), "/=")) op = ND_DIV;
        else if (is_punct(peek(), "%=")) op = ND_MOD;
        else if (is_punct(peek(), "&=")) op = ND_AND;
        else if (is_punct(peek(), "|=")) op = ND_OR;
        else if (is_punct(peek(), "^=")) op = ND_XOR;
        else if (is_punct(peek(), "<<=")) op = ND_SHL;
        else if (is_punct(peek(), ">>=")) op = ND_SHR;
        if (op >= 0) {
            next();
            expect_lvalue(n);
            Node *r   = assign();
            Node *bin = new_node(op, n->ty);
            bin->lhs  = n;
            bin->rhs  = r;
            Node *x   = new_node(ND_ASSIGN, n->ty);
            x->lhs    = n;
            x->rhs    = bin;
            return x;
        }
    }
    if (is_punct(peek(), "<-"))
        die("'<-' was removed; use '=' to assign, and ':=' to declare a new name");
    if (accept("=") || accept(":=")) {
        if (n->ty && n->ty->is_const)
            type_err(n->line, "cannot assign to a const value");
        expect_lvalue(n);
        Node *r = assign();
        if (is_char_mismatch(n->ty, r->ty, r))
            type_err(n->line, "cannot implicitly convert '%s' to '%s'; write a cast like (%s)expr",
                     type_name(r->ty), type_name(n->ty), type_name(n->ty));
        if (!type_eq(n->ty, r->ty) && !(is_int(n->ty) && is_int(r->ty)) &&
            !(n->ty->kind == TY_PTR && r->ty->kind == TY_PTR))
            type_err(n->line, "assignment type mismatch: %s = %s", type_name(n->ty),
                     type_name(r->ty));
        if (n->ty->kind == TY_STRUCT && n->ty->has_dtor)
            type_err(n->line, "%s is a resource type; use move() to transfer ownership",
                     type_name(n->ty));
        Node *x = new_node(ND_ASSIGN, n->ty);
        x->lhs = n;
        x->rhs = r;
        return x;
    }
    struct { const char *op; int kind; } ops[] = {
        {"+=", ND_ADD}, {"-=", ND_SUB}, {"*=", ND_MUL}, {"/=", ND_DIV}, {"%=", ND_MOD},
        {"&=", ND_AND}, {"|=", ND_OR},  {"^=", ND_XOR}, {"<<=", ND_SHL}, {">>=", ND_SHR},
    };
    for (int i = 0; i < 10; i++) {
        if (peek()->kind != TK_PUNCT || strcmp(peek()->text, ops[i].op) != 0) continue;
        next();
        expect_lvalue(n);
        Node *bin = bin_int(n, assign(), ops[i].kind, ops[i].op);
        Node *x   = new_node(ND_ASSIGN, n->ty);
        x->lhs = n;
        x->rhs = bin;
        return x;
    }
    return n;
}

static Node *expr(void)
{
    Node *n = assign();
    while (accept(",")) {
        Node *x = new_node(ND_EXPR, n->ty);
        x->lhs = n;
        x->rhs = assign();
        n = x;
    }
    return n;
}

static Node *stmt(void)
{
    if (is_punct(peek(), "{")) {
        expect("{");
        scope_enter();
        Node *b = new_node(ND_BLOCK, NULL);
        while (!accept("}")) {
            if (peek()->kind == TK_EOF) die("unterminated block");
            b->list = push(b->list, stmt());
        }
        scope_leave();
        return b;
    }
    if (is_ident(peek(), "static") && toks[tok_i + 1].kind == TK_IDENT &&
        is_punct(&toks[tok_i + 2], ":")) {
        next();
        char *nm = expect_ident();
        expect(":");
        Type *ty = declspec();
        if (find_local(nm)) type_err(peek()->line, "redeclaration of '%s'", nm);
        Local *l = add_local(nm, ty);
        long long v = 0;
        if (accept("<-") || accept("=")) {
            Node *rhs = assign();
            if (!eval_const(rhs, &v))
                die("static '%s' must be initialised with a constant expression", nm);
        }
        expect(";");
        l->is_static = true;
        l->ir = fmt("@st%d", (int)g_statics.size());
        g_statics.push_back(StaticVar{l->ir, ty, v});
        Node *d = new_node(ND_DECL, ty);
        d->name  = nm;
        d->local = l;
        return d;
    }
    if (accept("switch")) {
        expect("(");
        Node *subj = expr();
        expect(")");
        expect_cond(subj, "switch");
        expect("{");

        Node *conds[64], *bodies[64];
        int   nc = 0;
        Node *deflt = NULL;

        while (!accept("}")) {
            if (accept("case")) {
                Node *c = expr();
                expect_cond(c, "case");
                expect(":");
                Node *blk = new_node(ND_BLOCK, NULL);
                while (!is_ident(peek(), "case") && !is_ident(peek(), "default") &&
                       !is_punct(peek(), "}"))
                    blk->list = push(blk->list, stmt());
                if (nc < 64) { conds[nc] = c; bodies[nc] = blk; nc++; }
            } else if (accept("default")) {
                expect(":");
                Node *blk = new_node(ND_BLOCK, NULL);
                while (!is_punct(peek(), "}"))
                    blk->list = push(blk->list, stmt());
                deflt = blk;
            } else {
                die("expected 'case' or 'default' in switch");
            }
        }

        Node *chain = deflt;
        for (int i = nc - 1; i >= 0; i--) {
            Node *iff = new_node(ND_IF, NULL);
            iff->cond = conds[i];
            iff->then = bodies[i];
            iff->els  = chain;
            chain = iff;
        }
        if (!chain) chain = new_node(ND_BLOCK, NULL);
        return chain;
    }
    if (accept("if")) {
        Node *n = new_node(ND_IF, NULL);
        expect("(");
        n->cond = expr();
        expect(")");
        expect_cond(n->cond, "if");
        n->then = stmt();
        if (accept("else")) n->els = stmt();
        return n;
    }
    if (accept("do")) {
        Node *n = new_node(ND_DOWHILE, NULL);
        n->then = stmt();
        if (!accept("while")) die("do needs a trailing 'while (cond);'");
        expect("(");
        n->cond = expr();
        expect(")");
        expect_cond(n->cond, "do-while");
        expect(";");
        return n;
    }
    if (accept("while")) {
        Node *n = new_node(ND_WHILE, NULL);
        expect("(");
        n->cond = expr();
        expect(")");
        expect_cond(n->cond, "while");
        n->then = stmt();
        return n;
    }
    if (accept("break")) {
        Node *n = new_node(ND_BREAK, NULL);
        expect(";");
        return n;
    }
    if (accept("continue")) {
        Node *n = new_node(ND_CONTINUE, NULL);
        expect(";");
        return n;
    }
    if (accept("return")) {
        Node *n = new_node(ND_RETURN, NULL);
        if (!is_punct(peek(), ";")) n->lhs = expr();
        expect(";");
        if (g_pfn) {
            Type *ret = g_pfn->ret;
            if (!n->lhs) {
                if (ret->kind != TY_VOID)
                    type_err(n->line, "%s must return %s; bare return", g_pfn->name,
                             type_name(ret));
            } else if (ret->kind == TY_VOID) {
                type_err(n->line, "%s returns void, cannot return a value of type %s", g_pfn->name,
                         type_name(n->lhs->ty));
            } else if (!type_eq(n->lhs->ty, ret) && !(is_int(n->lhs->ty) && is_int(ret)) &&
                !(ret->kind == TY_PTR && n->lhs->ty->kind == TY_PTR)) {
                type_err(n->line, "%s returns %s, got %s", g_pfn->name, type_name(ret),
                         type_name(n->lhs->ty));
            }
        }
        return n;
    }
    if (accept(";")) return new_node(ND_BLOCK, NULL);

    /* Go 风格 := :必须在当前作用域里是新名字,类型由右边推导 */
    if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":=")) {
        char *nm = expect_ident();
        next(); /* ':=' */
        Node *r = assign();
        for (Local *l = g_locals; l; l = l->next)
            if (!l->dead && l->depth == g_sdepth && strcmp(l->name, nm) == 0)
                type_err(peek()->line, "no new variables on left side of ':=' ('%s' already declared)",
                         nm);
        Local *l = add_local(nm, r->ty);
        Node  *d = new_node(ND_DECL, r->ty);
        d->name  = nm;
        d->local = l;
        d->rhs   = r;
        expect(";");
        return d;
    }
    if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":=")) {
        /* b := expr —— 类型由右值决定(和 typeof 同一个逻辑) */
        char *nm = expect_ident();
        next();
        Node *r = assign();
        if (find_local(nm)) type_err(peek()->line, "redeclaration of '%s'", nm);
        Local *l = add_local(nm, r->ty);
        Node *d = new_node(ND_DECL, r->ty);
        d->name  = nm;
        d->local = l;
        d->rhs   = r;
        expect(";");
        return d;
    }
    if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
        Node *d = decl_core();
        expect(";");
        return d;
    }
    if (is_ident(peek(), "const") && toks[tok_i + 1].kind == TK_IDENT &&
        is_punct(&toks[tok_i + 2], ":")) {
        Node *d = decl_core();
        expect(";");
        return d;
    }
    if (is_ident(peek(), "constexpr")) {
        Node *d = decl_core();
        expect(";");
        return d;
    }
    if (is_ident(peek(), "auto")) {
        Node *d = decl_core();
        expect(";");
        return d;
    }
    if (is_type_start(peek())) {
        int   save = tok_i;
        (void)declspec();
        int is_decl = (peek()->kind == TK_IDENT);
        tok_i = save;
        if (is_decl) {
            Node *d = decl_core();
            expect(";");
            return d;
        }
    }
    if (accept("for")) {
        expect("(");
        scope_enter();
        Node *n = new_node(ND_FOR, NULL);
        if (!is_punct(peek(), ";")) {
            if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":=")) {
                char *vn = expect_ident();
                next(); /* := */
                Node *r  = assign();
                Local *lv = add_local(vn, r->ty);
                Node  *d  = new_node(ND_DECL, r->ty);
                d->name  = vn;
                d->local = lv;
                d->rhs   = r;
                n->lhs   = d;
            } else {
            int   save = tok_i;
            Type *ty   = (is_type_start(peek()) && !is_ident(peek(), "auto")) ? declspec() : NULL;
            int   is_decl = (ty && peek()->kind == TK_IDENT) ||
                            (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":"));
            tok_i = save;
            if (is_decl) {
                n->lhs = decl_core();
            } else {
                Node *s = new_node(ND_EXPR, NULL);
                s->lhs = expr();
                n->lhs = s;
            }
            }
        }
        expect(";");
        if (!is_punct(peek(), ";")) n->cond = expr();
        expect(";");
        if (!is_punct(peek(), ")")) n->rhs = expr();
        expect(")");
        n->then = stmt();
        scope_leave();
        return n;
    }
    Node *n = new_node(ND_EXPR, NULL);
    n->lhs = expr();
    expect(";");
    return n;
}

/* 解析 "类型 名字[数组][= 初始化]" 的声明部分,不消费结尾的 ';' */
static Node *decl_core(void)
{
    if (is_ident(peek(), "constexpr")) {
        next();
        char *nm = expect_ident();
        expect(":");
        Type *ty = declspec();
        if (!(accept("<-") || accept("="))) die("constexpr needs an initialiser");
        Node *r = assign();
        long long v = 0;
        if (!eval_const(r, &v))
            die("constexpr '%s' must be a compile-time constant", nm);
        Local *l = add_local(nm, ty);
        l->is_constexpr = true;
        l->cval         = v;
        Node *d = new_node(ND_DECL, ty);
        d->name  = nm;
        d->local = l;
        Node *cv = new_node(ND_NUM, ty);
        cv->ival = v;
        d->rhs   = cv;
        return d;
    }
    if ((peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) ||
        (is_ident(peek(), "const") && toks[tok_i + 1].kind == TK_IDENT &&
         is_punct(&toks[tok_i + 2], ":"))) {
        bool cst2 = accept("const");
        char *nm  = expect_ident();
        expect(":");
        Type *ty = declspec();
        while (accept("[")) {
            {   /* 长度可以是任意编译期常量表达式 */
                Node *len = expr();
                long long lv = 0;
                if (!eval_const(len, &lv))
                    die("array length must be a compile-time constant");
                if (lv <= 0) die("array length must be positive, got %lld", lv);
                expect("]");
                ty = array_of(ty, (int)lv);
            }
        }
        if (cst2) {
            Type *c = xmalloc(sizeof(Type));
            *c = *ty;
            c->is_const = true;
            ty = c;
        }
        if (find_local(nm)) type_err(peek()->line, "redeclaration of '%s'", nm);
        Local *l = add_local(nm, ty);
        Node  *n = new_node(ND_DECL, ty);
        n->name  = nm;
        n->local = l;
        if (is_punct(peek(), "=") || is_punct(peek(), ":=")) {
            next();
            if (is_punct(peek(), "{")) {
                /* 数组初始化式:{1, 2, 3} —— 展开成逐元素赋值 */
                next();
                if (ty->kind == TY_STRUCT) {
                    /* 指定字段初始化:{.x = 3, .y = 4}
                     * 字段名写出来,编译器能核对 —— 位置式会丢掉"在给谁赋值"这条信息 */
                    Node *sblk = new_node(ND_BLOCK, NULL);
                    sblk->list = push(sblk->list, n);
                    int seen = 0;
                    while (!accept("}")) {
                        if (!accept(".")) die("expected '.field = value' in the initialiser of %s", type_name(ty));
                        char *fname = expect_ident();
                        Type *fty = NULL;
                        int   fidx = 0;
                        for (int k = 0; k < ty->fields.size(); k++)
                            if (strcmp(ty->fields[k].name, fname) == 0) { fty = ty->fields[k].ty; fidx = k; break; }
                        if (!fty) die("%s has no field '%s'", type_name(ty), fname);
                        if (seen & (1 << 0)) { /* 占位:重复字段检查留到下一步 */ }
                        seen++;
                        expect("=");
                        Node *val = assign();
                        Node *vn = new_node(ND_VAR, ty);
                        vn->local = l;
                        vn->name  = nm;
                        Node *mb = new_node(ND_MEMBER, fty);
                        mb->lhs  = vn;
                        mb->name = fname;
                        mb->field = fidx;
                        Node *as = new_node(ND_ASSIGN, fty);
                        as->lhs  = mb;
                        as->rhs  = val;
                        Node *ex = new_node(ND_EXPR, NULL);
                        ex->lhs  = as;
                        sblk->list = push(sblk->list, ex);
                        if (!accept(",")) break;
                    }
                    expect("}");
                    return sblk;
                }
                Node *blk = new_node(ND_BLOCK, NULL);
                blk->list = push(blk->list, n);
                int idx = 0;
                while (!accept("}")) {
                    Node *val = assign();
                    Node *vn  = new_node(ND_VAR, ty);
                    vn->local = l;
                    vn->name  = nm;
                    Node *ix  = new_node(ND_NUM, &ty_i32);
                    ix->ival  = idx++;
                    Node *ei  = new_node(ND_INDEX, ty->base);
                    ei->lhs   = vn;
                    ei->rhs   = ix;
                    Node *as  = new_node(ND_ASSIGN, ty->base);
                    as->lhs   = ei;
                    as->rhs   = val;
                    Node *ex  = new_node(ND_EXPR, NULL);
                    ex->lhs   = as;
                    blk->list = push(blk->list, ex);
                    if (!accept(",")) break;
                }
                expect("}");
                return blk;
            }
            n->rhs  = assign();
            Type *rt = n->rhs->ty;
            if (!(ty->kind == TY_STRUCT && type_eq(ty, rt)) && ty->kind != TY_ARRAY && !type_eq(ty, rt) && !(ty->kind == TY_PTR && ty->base->kind == TY_VOID && (rt->kind == TY_PTR || rt->kind == TY_ARRAY)) &&
                !(ty->kind == TY_PTR && rt->kind == TY_PTR && rt->base->kind == TY_VOID) &&
                !(is_int(ty) && is_int(rt)))
                type_err(n->line, "cannot initialise %s with %s", type_name(ty), type_name(rt));
        }
        return n;
    }
    bool  is_auto = is_ident(peek(), "auto");
    if (is_auto) next(); /* C23 auto:类型由初始化式推导 */
    Type *ty = is_auto ? NULL : declspec();
    if (peek()->kind != TK_IDENT) die("expected a variable name");
    char *nm = expect_ident();
    while (!is_auto && accept("[")) {
        {   /* 长度可以是任意编译期常量表达式 */
            Node *len = expr();
            long long lv = 0;
            if (!eval_const(len, &lv))
                die("array length must be a compile-time constant");
            if (lv <= 0) die("array length must be positive, got %lld", lv);
            expect("]");
            ty = array_of(ty, (int)lv);
        }
    }
    if (find_local(nm)) type_err(peek()->line, "redeclaration of '%s'", nm);
    if (is_auto) {
        expect("=");
        Node *r = assign();
        ty      = r->ty;
        Local *l = add_local(nm, ty);
        Node  *n = new_node(ND_DECL, ty);
        n->name  = nm;
        n->local = l;
        n->rhs   = r;
        return n;
    }
    Local *l = add_local(nm, ty);
    Node  *n = new_node(ND_DECL, ty);
    n->name  = nm;
    n->local = l;
    if (accept("=")) {
        n->rhs = assign();
        Type *rt = n->rhs->ty;
        if (!(ty->kind == TY_STRUCT && type_eq(ty, rt)) && ty->kind != TY_ARRAY && !type_eq(ty, rt) && !(ty->kind == TY_PTR && ty->base->kind == TY_VOID && (rt->kind == TY_PTR || rt->kind == TY_ARRAY)) &&
                !(ty->kind == TY_PTR && rt->kind == TY_PTR && rt->base->kind == TY_VOID) &&
            !(is_int(ty) && is_int(rt)))
            type_err(n->line, "cannot initialise %s with %s", type_name(ty), type_name(rt));
    }
    return n;
}

/* ================================================================== */
/* 顶层解析                                                            */
/* ================================================================== */

static void parse_params(Func *f, Type *this_ty)
{
    Type *ps[64];
    char *pn[64];
    int   n = 0;
    expect("(");
    if (!this_ty) {
        if (accept(")")) {
            f->nparams = 0;
            return;
        }
        if (is_ident(peek(), "void") && is_punct(&toks[tok_i + 1], ")")) {
            next();
            expect(")");
            f->nparams = 0;
            return;
        }
    }
    if (this_ty && is_punct(peek(), ")"))
        die("a method must name its receiver: write  func %s(this: ref %s, ...) -> ret",
            f->name, type_name(this_ty));
    /* 方法的第一个参数写成 this,类型由 class 决定;
     * 但写成 "名字: 类型" 时它就是普通参数 —— 想叫 this、self、me 都行。 */
    if (this_ty && !(peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":"))) {
        bool had_this = is_ident(peek(), "this");
        if (had_this) next();
        ps[n] = ptr_to(this_ty);
        pn[n] = (char *)"this";
        n++;
        if (is_punct(peek(), ")")) {
            next();
            goto done;
        }
        if (had_this) expect(","); /* 显式 this 后面才有逗号 */
    }
    for (;;) {
        if (is_punct(peek(), ".")) {
            expect(".");
            expect(".");
            expect(".");
            f->variadic = true;
            break;
        }
        /* 顶层 constexpr:编译期常量,同时有一个只读的全局存储 */
        if (is_ident(peek(), "constexpr")) {
            next();
            char *cn = expect_ident();
            if (accept(":")) (void)declspec();
            long long cv = 0;
            if (accept("=") || accept("<-")) {
                Node *rhs = assign();
                if (!eval_const(rhs, &cv))
                    die("constexpr '%s' must be a compile-time constant", cn);
            } else die("constexpr needs a value");
            expect(";");
            Type *ct = xmalloc(sizeof(Type));
            *ct = ty_i32;
            ct->is_const = true;
            Local *cl = add_local(cn, ct);
            cl->is_static    = true;
            cl->is_constexpr = true;
            cl->cval         = cv;
            cl->ir           = fmt("@%s", cn);
            g_globals.push_back(cl);
            g_global_defs.push_back(GlobalVar{cn, ct, cv, false});
            g_locals = cl->next;
            continue;
        }
        if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
            char *m2 = expect_ident();
            next(); /* ':' */
            Type *t2 = declspec();
            if (n < 64) { ps[n] = t2; pn[n] = m2; n++; }
            if (!accept(",")) break;
            continue;
        }
        Type *t  = declspec();
        char *nm = NULL;
        if (peek()->kind == TK_IDENT) nm = expect_ident();
        if (n < 64) { ps[n] = t; pn[n] = nm; n++; }
        if (!accept(",")) break;
    }
    expect(")");
done:
    f->nparams = n;
    f->params  = xmalloc((size_t)n * sizeof(Type *));
    f->param_names = xmalloc((size_t)n * sizeof(char *));
    memcpy(f->params, ps, (size_t)n * sizeof(Type *));
    memcpy(f->param_names, pn, (size_t)n * sizeof(char *));
    /* 参数进作用域,函数体里能直接引用 */
    for (int i = 0; i < n; i++)
        if (pn[i]) add_local(pn[i], ps[i]);
}

/* 入口必须写在 main.clsp —— 机械规则,编译器不用去猜谁带 main */
static bool is_main_file(const char *p)
{
    if (!p) return false;
    const char *b = p;
    for (const char *q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    /* 预处理后会经手临时文件(main.clsp.imp / .i),按前缀判断 */
    return strncmp(b, "main.clsp", 9) == 0;
}
/* 跳过从当前 '{' 到匹配 '}' 的整段 —— 用于推迟类内方法的函数体 */
static void skip_braces(void)
{
    int depth = 0;
    while (tok_i < ntok) {
        if (is_punct(peek(), "{")) depth++;
        else if (is_punct(peek(), "}")) {
            depth--;
            if (depth == 0) { next(); return; }
        }
        next();
    }
}

/* 类内方法的函数体:等整个类解析完再回来解析(g++ 也是这么做的) */
struct DeferredBody {
    Func *f;
    int   tok;          /* 函数体 '{' 的位置 */
    Local *locals;      /* 参数所在的局部作用域 */
    int   sdepth;
    Type *cur_class;
};

static void parse_top(void)
{
    bool is_extern_prefix = false;
    goto _start;
math_form:
    is_extern_prefix = true;
_start:
    while (peek()->kind != TK_EOF) {
        if (is_punct(peek(), "}") && !g_ns_stack.empty()) {
            next();
            g_ns_stack.pop_back();
            continue;
        }
        if (is_ident(peek(), "namespace")) {
            next();
            char *ns = expect_ident();
            expect("{");
            g_ns_names.push_back(qualified(ns));   /* 完整名:math$bits */
            g_ns_stack.push_back(ns);
            continue;
        }
        if (is_ident(peek(), "extern") &&
            (is_ident(&toks[tok_i + 1], "func") || is_ident(&toks[tok_i + 1], "fn")))
            die("'extern' already means 'declared elsewhere, no body', so drop 'func': "
                "write  extern name(params) -> ret;  or  func name(params) -> ret { ... }");
        int vis = -1; /* -1 未声明(沿用原值),1 public,0 private */
        if (accept("public")) vis = 1;
        else if (accept("private")) vis = 0;
        /* 顶层 constexpr:编译期常量,同时有一个只读的全局存储 */
        if (is_ident(peek(), "constexpr")) {
            next();
            char *cn = expect_ident();
            if (accept(":")) (void)declspec();
            long long cv = 0;
            if (accept("=") || accept("<-")) {
                Node *rhs = assign();
                if (!eval_const(rhs, &cv))
                    die("constexpr '%s' must be a compile-time constant", cn);
            } else die("constexpr needs a value");
            expect(";");
            Type *ct = xmalloc(sizeof(Type));
            *ct = ty_i32;
            ct->is_const = true;
            Local *cl = add_local(cn, ct);
            cl->is_static    = true;
            cl->is_constexpr = true;
            cl->cval         = cv;
            cl->ir           = fmt("@%s", cn);
            g_globals.push_back(cl);
            g_global_defs.push_back(GlobalVar{cn, ct, cv, false});
            g_locals = cl->next;
            continue;
        }
        if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
            char *gn = expect_ident();
            expect(":");
            (void)accept("const");
            Type *gt = declspec();
            /* 数组后缀:dx: int[4] —— 顶层数组要先知道长度才能分配存储 */
            while (accept("[")) {
                Node *len = expr();
                long long lv = 0;
                if (!eval_const(len, &lv)) die("global array length must be a constant");
                expect("]");
                gt = array_of(gt, (int)lv);
            }
            long long gv = 0;
            std::vector<long long> ginit;
            if (accept("<-") || accept("=")) {
                if (gt->kind == TY_ARRAY && accept("{")) {
                    while (!accept("}")) {
                        Node *e = assign();
                        long long ev = 0;
                        if (!eval_const(e, &ev)) die("array initialiser must be constant");
                        ginit.push_back(ev);
                        if (!accept(",")) { expect("}"); break; }
                    }
                } else {
                    Node *rhs = assign();
                    if (!eval_const(rhs, &gv))
                        die("global must be initialised with a constant expression");
                }
            }
            expect(";");
            Local *gl = add_local(gn, gt);
            gl->is_static = true;
            gl->ir = fmt("@%s", gn);
            g_globals.push_back(gl);
            g_global_defs.push_back(GlobalVar{gn, gt, gv, vis == 1, ginit});
            g_locals = gl->next;   /* 别让它留在函数作用域里 */
            continue;
        }
        if (is_ident(peek(), "package")) {
            next();
            char *pn = expect_ident();
            expect(";");
            if (!g_pkg_name) g_pkg_name = pn;
            else if (strcmp(g_pkg_name, pn) != 0)
                die("file declares 'package %s;' but this package is '%s' (that name comes from main.clsp)", pn, g_pkg_name);
            continue;
        }
        if (is_ident(peek(), "enum")) {
            next();
            char *en = expect_ident();
            Type *under = &ty_i32;
            if (accept(":")) under = declspec();
            expect("{");
            long long ev = 0;
            while (!accept("}")) {
                char *cn = expect_ident();
                if (accept("=")) {
                    Node *e = assign();
                    if (!eval_const(e, &ev)) die("enum value must be a constant expression");
                }
                g_enums.push_back(EnumConst{cn, ev, under, en});
                ev += 1;
                if (!accept(",")) { expect("}"); break; }
            }
            expect(";");
            add_alias(en, under);
            continue;
        }
        if (is_ident(peek(), "alias")) {
            next();
            char *alias = expect_ident();
            expect("=");
            Type *ty = declspec();
            expect(";");
            add_alias(alias, ty);
            continue;
        }
        /* extern 允许新形状:extern name(params) -> ret;  —— 走数学形式 */
        /* extern "C" name(...) -> ret;  —— 唯一的外部声明形式,只有它走 C ABI */
        if (is_ident(peek(), "extern") && toks[tok_i + 1].kind == TK_STR &&
            toks[tok_i + 2].kind == TK_IDENT && is_punct(&toks[tok_i + 3], "(")) {
            next();          /* extern */
            if (strcmp(toks[tok_i].str, "C") != 0)
                die("only extern \"C\" is supported");
            next();          /* "C" */
            is_extern_prefix = true;
            g_pending_c_abi  = true;
            goto math_form;
        }
        /* 裸 extern 不再接受:ABI 必须写清楚 */
        if (is_ident(peek(), "extern") && toks[tok_i + 1].kind == TK_IDENT &&
            is_punct(&toks[tok_i + 2], "("))
            die("write  extern \"C\" %s(...) -> ret;  -- the ABI must be spelled out",
                toks[tok_i + 1].text);
        /* declare name(...) -> ret;  —— 定义在本包后面,不需要 ABI 标记 */
        if (is_ident(peek(), "declare") && toks[tok_i + 1].kind == TK_IDENT &&
            is_punct(&toks[tok_i + 2], "(")) {
            next();
            is_extern_prefix = true;
            goto math_form;
        }
        if (accept("extern")) {
            Type *ty = declspec();
            char *nm = expect_ident();
            Func *f  = find_func(nm);
            if (!f) f = add_func(nm);
            f->ret       = ty;
            if (!f->defined) f->is_extern = true; /* 已定义的函数不被 extern 覆盖 */
            parse_params(f, NULL);
            expect(";");
            continue;
        }
        if (accept("interface")) {
            char *nm = expect_ident();
            Type *st = new_class(nm);
        g_ns_names.push_back(nm);
            g_ns_names.push_back(nm);   /* class 也能当 namespace */
            st->is_iface = true;
            st->size     = 16;
            st->align    = 8;
            expect("{");
            while (!accept("}")) {
                bool math = is_ident(peek(), "func") || is_ident(peek(), "fn");
                if (math) next();
                Type *ty = math ? NULL : declspec();
                char *mn = expect_ident();
                expect("(");
                if (!is_ident(peek(), "this"))
                    die("first parameter of an interface method must be this");
                next();
                if (math && accept(":")) (void)declspec();   /* this: ref T —— 类型只是占位 */
                Type *ps[16];
                int   np = 0;
                if (accept(",")) {
                    for (;;) {
                        Type *pt;
                        if (math) {
                            (void)expect_ident();
                            expect(":");
                            pt = declspec();
                        } else {
                            pt = declspec();
                            if (peek()->kind == TK_IDENT) expect_ident();
                        }
                        if (np < 16) ps[np++] = pt;
                        if (!accept(",")) break;
                    }
                }
                expect(")");
                if (math) { expect("->"); ty = declspec(); }
                expect(";");
                IfaceMethod m = {0};
                m.name    = mn;
                m.ret     = ty;
                m.nparams = np;
                m.params  = xmalloc((size_t)np * sizeof(Type *));
                memcpy(m.params, ps, (size_t)np * sizeof(Type *));

                st->imeths.push_back(m);
            }
            expect(";");
            /* 布局就是 { void *self; const Vtbl *vt; } */
            st->fields.clear();

            st->fields.push_back(Field{(char *)"self", ptr_to(&ty_void), 0});
            st->fields.push_back(Field{(char *)"vt", ptr_to(&ty_void), 8});
            continue;
        }
        /* func name(...) -> ret  /  fn name(...) -> ret —— 函数定义的关键字形式 */
        if ((is_ident(peek(), "func") || is_ident(peek(), "fn")) &&
            toks[tok_i + 1].kind == TK_IDENT &&
            (is_punct(&toks[tok_i + 2], "(") || is_punct(&toks[tok_i + 2], "::"))) {
            next();
        }
        if (is_ident(peek(), "extern") &&
            (is_ident(&toks[tok_i + 1], "func") || is_ident(&toks[tok_i + 1], "fn")))
            die("'extern' already means 'declared elsewhere, no body', so drop 'func': "
                "write  extern name(params) -> ret;  or  func name(params) -> ret { ... }");
        bool ext_prefix = is_ident(peek(), "extern") && toks[tok_i + 1].kind == TK_IDENT &&
                          is_punct(&toks[tok_i + 2], "(");
        if (ext_prefix) next();
        if (peek()->kind == TK_IDENT &&
            (is_punct(&toks[tok_i + 1], "(") || is_punct(&toks[tok_i + 1], "::")) &&
            strcmp(peek()->text, "class") != 0) {
            char *fn = qualified(expect_ident());
            /* func a::b::f —— 名字本身就是限定路径(和 namespace 块前缀叠加) */
            while (is_punct(peek(), "::") && toks[tok_i + 1].kind == TK_IDENT) {
                next();
                fn = sym2(fn, expect_ident());
            }
            Func *f  = find_func(fn);
            if (!f) f = add_func(fn);
            g_locals    = NULL;
            if (g_pending_c_abi) { f->is_c_abi = true; g_pending_c_abi = false; }
            g_sdepth    = 0;
            g_cur_class = NULL;
            parse_params(f, NULL);
            expect("->");
            f->ret = declspec();
            g_pfn = f;
            if (accept(";")) {   /* 只有声明:不产生代码;链接时到 C 库找 */
                bool is_ext = ext_prefix || is_extern_prefix;
                is_extern_prefix = false;
                if (!is_ext)
                    die("'%s' has no body, so it is a declaration: write  extern %s(...) -> ret;"
                        "   or give it a body with func %s(...) -> ret { ... }",
                        f->name, f->name, f->name);
                f->is_extern = true;
                if (vis >= 0) f->is_public = (vis == 1);
                continue;
            }
            if (f->defined) die("redefinition of '%s'", f->name);
            f->defined = true;
            f->is_extern = false; /* 有函数体就是定义 */
            if (strcmp(f->name, "main") == 0 && !is_main_file(g_file))
                die("the entry point must live in main.clsp, not in %s", g_file ? g_file : "?");
            if (vis >= 0) f->is_public = (vis == 1); /* 最后写的可见性说了算 */
            f->body   = stmt();
            f->locals = g_locals;
            check_body(f);
            continue;
        }
        if (accept("impl")) {
            char *iface = expect_ident();
            if (!accept("for")) die("impl syntax: impl <Interface> for <Class> { ... }");
            char *tynm = expect_ident();
            Type *it   = find_class(iface);
            Type *st   = find_class(tynm);
            if (!it || !it->is_iface) die("%s is not an interface", iface);
            if (!st || st->is_iface) die("impl is only allowed on a class");
            expect("{");
            ImplGen *ig = xmalloc(sizeof(ImplGen));
            ig->iface   = iface;
            ig->type    = tynm;
            ig->methods = xmalloc(sizeof(char *) * 32);
            ig->vtbl_name = sym3(tynm, iface, "vtbl");
            while (!accept("}")) {
                bool math = is_ident(peek(), "func") || is_ident(peek(), "fn");
                if (math) next();
                Type *ty = math ? NULL : declspec();
                char *mn = expect_ident();
                Func *f  = add_func(sym3(tynm, iface, mn));
                f->is_method = true;
                f->cls       = tynm;
                f->ret       = math ? NULL : ty;
                g_locals     = NULL;
                parse_params(f, st);
                if (math) { expect("->"); f->ret = declspec(); }
                g_pfn        = f;
                f->body   = stmt();
                f->locals = g_locals;
                check_body(f);
                if (ig->n < 32) ig->methods[ig->n++] = mn;
            }
            accept(";");
            {
                Func *asf = find_func(fmt("%s_as_%s", tynm, iface));   /* 用户要写这个名字,必须可读 */
                if (!asf) asf = add_func(fmt("%s_as_%s", tynm, iface));
                asf->as_wrapper = true;
                asf->ret     = it;
                asf->nparams = 1;
                asf->params  = xmalloc(sizeof(Type *));
                asf->param_names = xmalloc(sizeof(char *));
                asf->params[0] = ptr_to(st);
                asf->param_names[0] = (char *)"p";
            }
            ig->next = g_impls;
            g_impls  = ig;
            continue;
        }
        if (is_ident(peek(), "class") || is_ident(peek(), "struct")) {
            bool  is_class = is_ident(peek(), "class");
            next(); /* class / struct */
            char *nm = expect_ident();
            Type *st = new_class(nm);
        g_ns_names.push_back(nm);
            g_ns_names.push_back(nm);   /* class 也能当 namespace */
            expect("{");
            std::vector<DeferredBody> pending;   /* 推迟解析的方法体 */
            while (!accept("}")) {
                if (is_class && accept("~")) {
                    char *dn = expect_ident();
                    if (strcmp(dn, nm) != 0)
                        die("destructor must be named ~%s", nm);
                    expect("(");
                    expect(")");
                    expect(";");
                    st->has_dtor = true;
                    continue;
                }
                char *mn;
                Type *fty;
                bool  math_method = false;
                if ((is_ident(peek(), "func") || is_ident(peek(), "fn")) &&
                    toks[tok_i + 1].kind == TK_IDENT && is_punct(&toks[tok_i + 2], "("))
                    next();   /* 方法定义可以写 func / fn 开头 */
                if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], "(")) {
                    mn          = expect_ident(); /* name(...) -> ret */
                    fty         = NULL;
                    math_method = true;
                } else if (peek()->kind == TK_IDENT && is_punct(&toks[tok_i + 1], ":")) {
                    mn = expect_ident();
                    next(); /* ':' */
                    fty = declspec();
                    while (accept("[")) {   /* 数组字段:int arr[MAXLEN] */
                        Node *len = expr();
                        long long lv = 0;
                        if (!eval_const(len, &lv)) die("array length must be a compile-time constant");
                        if (lv <= 0) die("array length must be positive, got %lld", lv);
                        expect("]");
                        fty = array_of(fty, (int)lv);
                    }
                } else {
                    fty = declspec();
                    mn  = expect_ident();
                }
                if (is_punct(peek(), "(")) {
                    /* 方法:声明或内联定义 */
                    if (!is_class) die("a struct cannot have methods");
                    Func *f      = add_func(sym2(nm, mn));
                    f->is_method = true;
                    f->cls       = nm;
                    f->ret       = fty;
                    g_locals    = NULL;
                    g_sdepth    = 0;
                    g_cur_class = st;
                    parse_params(f, st);
                    if (math_method) {
                        expect("->");
                        f->ret = declspec();
                    }
                    if (accept(";")) {
                        g_cur_class = NULL;
                        continue;
                    }
                    g_pfn = f;
                    if (f->defined) die("redefinition of '%s'", f->name);
                    f->defined = true;
                    f->is_extern = false; /* 有函数体就是定义 */
        if (vis >= 0) f->is_public = (vis == 1); /* 最后写的可见性说了算 */
                    pending.push_back(DeferredBody{f, tok_i, g_locals, g_sdepth, st});
                    skip_braces();          /* 只跳过,等类闭合后再解析 */
                    g_cur_class = NULL;
                    continue;
                }
                /* 字段,可能一次声明多个:int a, b; */
                for (;;) {
                    st->fields.push_back(Field{mn, fty, 0});




                    if (!accept(",")) break;
                    mn = expect_ident();
                }
                expect(";");
            }
            accept(";");
            int after_class = tok_i;   /* 重放会移动 tok_i,先存好 */
            /* 类已完整:现在才解析各个函数体,于是方法之间可以任意互相调用 */
            for (size_t k = 0; k < pending.size(); k++) {
                tok_i       = pending[k].tok;
                g_locals    = pending[k].locals;
                g_sdepth    = pending[k].sdepth;
                g_cur_class = pending[k].cur_class;
                g_pfn       = pending[k].f;
                pending[k].f->body   = stmt();
                pending[k].f->locals = g_locals;
                check_body(pending[k].f);
            }
            tok_i = after_class;
            g_cur_class = NULL;
            g_pfn       = NULL;
            int off = 0, align = 1;
            for (int i = 0; i < st->fields.size(); i++) {
                int a = st->fields[i].ty->align;
                if (a > align) align = a;
                off = (off + a - 1) / a * a;
                st->fields[i].offset = off;
                off += st->fields[i].ty->size;
            }
            off = (off + align - 1) / align * align;
            st->size  = off;
            st->align = align;
            continue;
        }

        Type *ty = declspec();
        char *nm = expect_ident();
        if (accept("::")) {
            char *mn = expect_ident();
            char *irn = sym2(nm, mn);
            Func *f   = find_func(irn);
            if (!f) {
                f = add_func(irn);
                f->is_method = true;
                f->cls       = nm;
            }
            f->ret = ty;
            g_locals    = NULL;
            g_cur_class = find_class(nm);
            parse_params(f, g_cur_class);
            g_pfn       = f;
            f->body   = stmt();
            f->locals = g_locals;
            check_body(f);
            g_cur_class = NULL;
            continue;
        }
        Func *f = find_func(nm);
        if (!f) f = add_func(nm);
        f->ret   = ty;
        g_locals = NULL;
        parse_params(f, NULL);
        g_pfn = f;
        if (f->defined) die("redefinition of '%s'", f->name);
        f->defined   = true;
        f->is_extern = false;
        f->body      = stmt();
        f->locals = g_locals;
        check_body(f);
    }
}

/* ================================================================== */
/* 代码生成                                                            */
/* ================================================================== */

static FILE *out;
static int   g_tmp;
static int   g_label;
static bool  g_terminated;
static Func *g_cur;

/* 作用域栈:每个块记下本块里声明过的资源类型局部变量,退出时逆序析构 */
typedef struct {
    Local *v[512];
    int    n;
} Scope;
static Scope g_scopes[64];
static int   g_nscope;

static void emit(const char *f, ...);

/* 无隐式析构:编译器不会替你调用任何 dtor。
 * 需要销毁就显式写 Name_dtor(&x);(或 x.dtor(),如果你自己提供了方法)。 */
static void flush_scope(int i) { (void)i; }
static void flush_all(void) {}

static void emit(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    vfprintf(out, f, ap);
    va_end(ap);
    fputc('\n', out);
}

static char *tmp(void) { return fmt("%%t%d", g_tmp++); }
static char *label(void) { return fmt("L%d", g_label++); }

/* 记录"当前基本块",短路的 phi 需要真实的前驱块 */
static char *g_cur_bb = (char *)"entry";

static void bb(char *l)
{
    emit("%s:", l);
    g_cur_bb = l;
}

