#!/usr/bin/env python3
"""One-shot migration: old declaration prefixes -> @[...] attributes.

    public pure func f(...)   ->   @[public, pure] func f(...)
    readonly inline func f    ->   @[readonly, inline] func f
    pure declare f(...)       ->   @[pure] declare f(...)

The lexer skips comments/strings and preprocessor lines; line count is
preserved so existing diagnostic-line tests remain valid.
"""
from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
from migrate_param_qualifiers import tokens  # same tiny C-like tokenizer

MODS = {"public", "private", "pure", "readonly", "inline"}
DECLS = {"func", "fn", "declare", "extern", "class", "struct", "interface",
         "impl", "var", "const", "constexpr", "alias", "enum"}


def migrate_text(s: str) -> tuple[str, int]:
    toks = tokens(s)
    edits: list[tuple[int, int, str]] = []
    i = 0
    while i < len(toks):
        if toks[i].text not in MODS:
            i += 1
            continue
        j = i
        while j < len(toks) and toks[j].text in MODS:
            j += 1
        is_decl = j < len(toks) and toks[j].text in DECLS
        # math-style function definition: `public api_add(...) -> ...`
        if not is_decl and j + 1 < len(toks) and toks[j].text.isidentifier() and \
                toks[j + 1].text in ("(", "::"):
            is_decl = True
        if not is_decl:
            i += 1
            continue
        prev = toks[i - 1] if i else None
        gap = s[prev.end if prev else 0:toks[i].start]
        at_stmt_start = (prev is None or "\n" in gap or
                         (prev is not None and prev.text in (";", "{", "}")))
        if not at_stmt_start:
            i += 1
            continue
        attrs = "@[" + ", ".join(t.text for t in toks[i:j]) + "]"
        between = s[toks[i].start:toks[j].start]
        nl = between.count("\n")
        repl = attrs + ("\n" * nl if nl else " ")
        edits.append((toks[i].start, toks[j].start, repl))
        i = j
    for start, end, repl in reversed(edits):
        s = s[:start] + repl + s[end:]
    return s, len(edits)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("paths", nargs="+")
    args = ap.parse_args()
    files: list[str] = []
    for p in args.paths:
        if os.path.isfile(p):
            if p.endswith(".clsp"):
                files.append(p)
            continue
        for dp, dns, fns in os.walk(p):
            dns[:] = [d for d in dns if d not in ("work", "out", "target")]
            for fn in fns:
                if fn.endswith(".clsp"):
                    files.append(os.path.join(dp, fn))
    files = sorted(set(files))
    total = 0
    changed = 0
    for f in files:
        s = open(f, encoding="utf-8").read()
        new, n = migrate_text(s)
        if n:
            changed += 1
            total += n
            print(f"{f}: {n}")
            if not args.dry_run:
                open(f, "w", encoding="utf-8", newline="\n").write(new)
    print(f"{total} declaration(s) in {changed} file(s)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
