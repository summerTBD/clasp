#!/usr/bin/env python3
"""cbindgen.py —— 从 C 头文件生成 clasp 的声明(.clsp)

用法:
    python tools/cbindgen.py <header.h> -o <out.clsp> [-I <dir> ...]

原理:让 clang 把头文件解析成 AST(JSON),只读它的声明节点 ——
不自己写 C 语法分析器。类型字符串是 clang 给的(还带 desugared 形式),
我们只负责把它翻译成 clasp 的写法。

映射:
    struct/enum/typedef           -> struct / enum / alias
    extern 函数原型               -> extern "C" { name(...) -> ret; }
    T *                           -> ref T
    T[4](字段)                    -> T[4]
    R (*)(A, B)(参数)             -> fn(A, B) -> R
    C base types                  -> c_* target-ABI aliases (c_int, c_long, ...)
    _Bool / bool                  -> c_bool
"""
import argparse
import json
import os
import re
import subprocess
import sys

# ---------------------------------------------------------------- 类型翻译

BASE = {
    "void": "void",
    "_Bool": "c_bool",
    "bool": "c_bool",
    "char": "c_char",
    "signed char": "c_schar",
    "unsigned char": "c_uchar",
    "short": "c_short",
    "short int": "c_short",
    "signed short": "c_short",
    "unsigned short": "c_ushort",
    "unsigned short int": "c_ushort",
    "int": "c_int",
    "signed int": "c_int",
    "signed": "c_int",
    "unsigned int": "c_uint",
    "unsigned": "c_uint",
    "long": "c_long",
    "long int": "c_long",
    "signed long": "c_long",
    "unsigned long": "c_ulong",
    "unsigned long int": "c_ulong",
    "long long": "c_longlong",
    "long long int": "c_longlong",
    "unsigned long long": "c_ulonglong",
    "float": "c_float",
    "double": "c_double",
}

FUNC_PTR = re.compile(r"^(?P<ret>.*?)\(\s*\*\s*\)\s*\((?P<args>.*)\)$")

unknown = set()

# clasp 的关键字/保留名:参数名撞上就加后缀
RESERVED = {
    "this", "class", "struct", "enum", "interface", "impl", "alias",
    "package", "namespace", "extern", "constexpr", "static", "public",
    "private", "func", "fn", "ref", "deref", "move", "declare", "const", "var",
}


def strip_quals(s):
    s = s.strip()
    for q in ("const ", "volatile ", "restrict ", "struct ", "union ", "enum "):
        while s.startswith(q):
            s = s[len(q):].strip()
    return s


def split_top(s):
    """按顶层逗号切分(不切开 () [] 里的逗号)"""
    out, depth, cur = [], 0, []
    for ch in s:
        if ch in "([":
            depth += 1
        elif ch in ")]":
            depth -= 1
        if ch == "," and depth == 0:
            out.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
    if "".join(cur).strip():
        out.append("".join(cur))
    return out


def conv(t, allow_unknown_ref=False):
    """C 类型字符串 -> clasp 类型字符串;认不出来就返回 None"""
    t = t.strip()
    if not t:
        return None

    m = FUNC_PTR.match(t)
    if m:
        ret = conv(m.group("ret"))
        if ret is None:
            return None
        args = m.group("args").strip()
        if not args or strip_quals(args) == "void":
            return "fn() -> %s" % ret
        parts = [conv(a) for a in split_top(args)]
        if any(p is None for p in parts):
            return None
        return "fn(%s) -> %s" % (", ".join(parts), ret)

    # 字段里的定长数组:T[4]
    m = re.match(r"^(.*?)\[(\d+)\]$", t)
    if m:
        base = conv(m.group(1))
        return None if base is None else "%s[%s]" % (base, m.group(2))

    # 参数里的数组已经退化成指针了,但保险起见
    m = re.match(r"^(.*?)\[\]$", t)
    if m:
        base = conv(m.group(1))
        return None if base is None else "ref %s" % base

    nptr = 0
    while t.endswith("*"):
        nptr += 1
        t = t[:-1].strip()

    t = strip_quals(t)
    if t == "va_list":
        return "ref char"          # MSVC 的 va_list 就是 char *
    # 函数指针再试一次(去掉 const 之后)
    if t in BASE:
        base = BASE[t]
    elif t.startswith("struct ") or t.startswith("enum ") or t.startswith("union "):
        base = strip_quals(t)
    elif re.match(r"^[A-Za-z_]\w*$", t):
        base = t                    # typedef / struct 名,原样用
    else:
        unknown.add(t)
        if not allow_unknown_ref:
            return None
        base = "void"

    return " ".join(["ref"] * nptr + [base])


def ctype(node):
    ty = node.get("type") or {}
    return ty.get("desugaredQualType") or ty.get("qualType") or ""


# ---------------------------------------------------------------- 解析 AST

def build(ast, srcname):
    structs, enums, aliases, funcs = [], [], [], []
    pending_struct = None
    pending_enum = None

    for d in ast.get("inner", []):
        kind = d.get("kind")
        name = d.get("name")

        if d.get("isImplicit"):
            continue

        if kind == "RecordDecl":
            if name and d.get("completeDefinition"):
                pending_struct = d
            elif name and not d.get("completeDefinition"):
                # 前向声明(opaque):只出空壳,好让 ref 能用
                structs.append((name, []))
            continue

        if kind == "EnumDecl":
            pending_enum = d
            continue

        if kind == "TypedefDecl":
            tn = d.get("name") or ""
            if tn.startswith("__"):
                continue
            full = ctype(d)

            if full.startswith("enum "):
                en = full[len("enum "):].strip()
                if pending_enum is not None:
                    enums.append((tn, pending_enum))
                    pending_enum = None
                else:
                    aliases.append((tn, "int"))
                continue

            if full.startswith("struct ") or full.startswith("union "):
                sn = strip_quals(full)
                if pending_struct is not None and (d.get("type") or {}).get("qualType", "").startswith(("struct ", "union ")):
                    structs.append((tn, pending_struct))
                    pending_struct = None
                else:
                    aliases.append((tn, sn))
                continue

            # 普通 typedef / 函数指针 typedef
            ct = conv(full)
            if ct:
                aliases.append((tn, ct))
            continue

        if kind == "FunctionDecl":
            fn = d.get("name") or ""
            if not fn or fn.startswith("__"):
                continue
            if d.get("storageClass") == "static":
                continue
            inner = d.get("inner", [])
            if any(c.get("kind") == "CompoundStmt" for c in inner):
                continue
            full = ctype(d)
            if not full:
                continue
            m = re.match(r"^(.*?)\((.*)\)$", full, re.S)
            if not m:
                continue
            ret = conv(m.group(1))
            if ret is None:
                continue

            params, bad = [], False
            pnodes = [c for c in inner if c.get("kind") == "ParmVarDecl"]
            if pnodes:
                for i, p in enumerate(pnodes):
                    ct = conv(ctype(p))
                    if ct is None:
                        bad = True
                        break
                    nm = p.get("name") or ("p%d" % i)
                    if nm in RESERVED:
                        nm += "_"
                    params.append("const %s: %s" % (nm, ct))
            else:
                args = m.group(2).strip()
                if args and strip_quals(args) != "void":
                    for i, a in enumerate(split_top(args)):
                        if a.strip() == "...":
                            continue
                        ct = conv(a)
                        if ct is None:
                            bad = True
                            break
                        params.append("const p%d: %s" % (i, ct))
            if bad:
                continue
            if "..." in full:
                params.append("...")
            funcs.append((fn, params, ret))

    def emit_struct(name, node):
        fields = []
        for f in node.get("inner", []):
            if f.get("kind") != "FieldDecl":
                continue
            fname = f.get("name")
            if not fname:
                continue        # 匿名位域之类,跳过
            ct = conv(ctype(f))
            if ct is None:
                continue
            fields.append((fname, ct))
        return (name, fields)

    out_structs = []
    for item in structs:
        name, node = item
        if isinstance(node, list):
            out_structs.append((name, node))
        else:
            out_structs.append(emit_struct(name, node))

    return out_structs, enums, aliases, funcs


def render(structs, enums, aliases, funcs, header):
    L = []
    L.append("#pragma once")
    L.append("/* 由 tools/cbindgen.py 从 %s 生成,别手改。 */" % header)
    L.append("")

    for name, fields in structs:
        if not fields:
            L.append("struct %s { };" % name)
        else:
            L.append("struct %s {" % name)
            for fn, ft in fields:
                L.append("    %s: %s;" % (fn, ft))
            L.append("};")
        L.append("")

    for name, node in enums:
        L.append("enum %s {" % name)
        vals = []
        for c in node.get("inner", []):
            if c.get("kind") not in ("ConstantDecl", "EnumConstantDecl"):
                continue
            v = (c.get("value") or "").strip()
            if not v:
                inner = c.get("inner") or []
                if inner:
                    v = (inner[0].get("value") or "").strip()
            vals.append("%s = %s" % (c.get("name"), v) if v else c.get("name"))
        L.append("    " + ", ".join(vals))
        L.append("};")
        L.append("")

    for name, ty in aliases:
        L.append("alias %s = %s;" % (name, ty))
    if aliases:
        L.append("")

    if funcs:
        L.append('extern "C" {')
        for name, params, ret in funcs:
            L.append("    %s(%s) -> %s;" % (name, ", ".join(params), ret))
        L.append("}")
        L.append("")
    return "\n".join(L)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("header")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("-I", "--include", action="append", default=[])
    ap.add_argument("--clang", default=os.environ.get("CLASP_CLANG", "clang"))
    ap.add_argument("--ast", default="", help="复用已生成的 ast.json")
    a = ap.parse_args()

    if a.ast and os.path.exists(a.ast):
        ast = json.load(open(a.ast, encoding="utf-8"))
    else:
        cmd = [a.clang, "-x", "c", "-fsyntax-only", "-Xclang", "-ast-dump=json"]
        for d in a.include:
            cmd += ["-I", d]
        cmd.append(a.header)
        p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
        if p.returncode != 0:
            sys.stderr.write(p.stderr[:4000])
            return 2
        ast = json.loads(p.stdout)

    structs, enums, aliases, funcs = build(ast, a.header)
    text = render(structs, enums, aliases, funcs, os.path.basename(a.header))
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)

    sys.stderr.write("cbindgen: %d structs, %d enums, %d aliases, %d functions -> %s\n"
                     % (len(structs), len(enums), len(aliases), len(funcs), a.out))
    if unknown:
        sys.stderr.write("cbindgen: unmapped types: %s\n" % ", ".join(sorted(unknown)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
