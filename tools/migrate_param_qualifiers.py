#!/usr/bin/env python3
"""One-shot migration: prepend `const` to every unqualified function parameter.

This is intentionally a source-text transform, not a second grammar.  It finds
parenthesised parameter lists followed by `->`, skips function-pointer types
(preceded by `fn`), and inserts `const ` before each named parameter that does
not already start with const/var.  Later the compiler's "cannot assign to const"
errors identify the parameters that must really be `var`.
"""
from __future__ import annotations

import argparse
import os
import sys
from dataclasses import dataclass
from typing import Iterable


@dataclass
class Tok:
    text: str
    start: int
    end: int


def tokens(s: str) -> list[Tok]:
    out: list[Tok] = []
    i = 0
    n = len(s)
    line_start = True
    while i < n:
        c = s[i]
        if c in " \t\r":
            i += 1
            continue
        if c == "\n":
            i += 1
            line_start = True
            continue
        if line_start and c == "#":
            # Preprocessor directive: skip the rest of the physical line.
            while i < n and s[i] != "\n":
                i += 1
            continue
        if s.startswith("//", i):
            j = s.find("\n", i)
            i = n if j < 0 else j
            continue
        if s.startswith("/*", i):
            j = s.find("*/", i + 2)
            if j < 0:
                raise ValueError("unterminated block comment")
            i = j + 2
            line_start = False
            continue
        if c in "\"'":
            quote = c
            j = i + 1
            while j < n:
                if s[j] == "\\":
                    j += 2
                    continue
                if s[j] == quote:
                    j += 1
                    break
                j += 1
            out.append(Tok(s[i:j], i, j))
            i = j
            line_start = False
            continue
        if c.isalpha() or c == "_":
            j = i + 1
            while j < n and (s[j].isalnum() or s[j] == "_"):
                j += 1
            out.append(Tok(s[i:j], i, j))
            i = j
            line_start = False
            continue
        if c.isdigit():
            j = i + 1
            while j < n and (s[j].isalnum() or s[j] == "."):
                j += 1
            out.append(Tok(s[i:j], i, j))
            i = j
            line_start = False
            continue
        if s.startswith("->", i):
            out.append(Tok("->", i, i + 2))
            i += 2
            line_start = False
            continue
        if s.startswith("...", i):
            out.append(Tok("...", i, i + 3))
            i += 3
            line_start = False
            continue
        out.append(Tok(c, i, i + 1))
        i += 1
        line_start = False
    return out


def source_files(paths: Iterable[str]) -> list[str]:
    found: list[str] = []
    for p in paths:
        if os.path.isfile(p):
            if p.endswith(".clsp"):
                found.append(p)
            continue
        for dirpath, dirnames, filenames in os.walk(p):
            dirnames[:] = [d for d in dirnames if d not in ("work", "out")]
            for name in filenames:
                if name.endswith(".clsp"):
                    found.append(os.path.join(dirpath, name))
    return sorted(set(found))


def migrate_text(s: str) -> tuple[str, int]:
    toks = tokens(s)
    # Match every ')' to its '('.
    stack: list[int] = []
    match: dict[int, int] = {}
    for i, t in enumerate(toks):
        if t.text == "(":
            stack.append(i)
        elif t.text == ")":
            if stack:
                open_i = stack.pop()
                match[i] = open_i

    inserts: list[int] = []
    for i, t in enumerate(toks):
        if t.text != "->" or i == 0 or toks[i - 1].text != ")":
            continue
        close_i = i - 1
        open_i = match.get(close_i)
        if open_i is None:
            continue
        # `fn(...) -> R` is a function-pointer type, not a parameter list.
        if open_i > 0 and toks[open_i - 1].text == "fn":
            continue

        seg_start = open_i + 1
        paren = 0
        angle = 0
        bracket = 0
        for k in range(open_i + 1, close_i + 1):
            tok = toks[k]
            if k == close_i or (tok.text == "," and paren == 0 and angle == 0 and bracket == 0):
                if seg_start < k:
                    first = toks[seg_start]
                    if first.text not in ("const", "var", "constexpr", "..."):
                        inserts.append(first.start)
                seg_start = k + 1
                continue
            if tok.text == "(":
                paren += 1
            elif tok.text == ")":
                paren -= 1
            elif tok.text == "<":
                angle += 1
            elif tok.text == ">" and angle > 0:
                angle -= 1
            elif tok.text == "[":
                bracket += 1
            elif tok.text == "]" and bracket > 0:
                bracket -= 1

    if not inserts:
        return s, 0
    out: list[str] = []
    last = 0
    for pos in sorted(inserts):
        out.append(s[last:pos])
        out.append("const ")
        last = pos
    out.append(s[last:])
    return "".join(out), len(inserts)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("paths", nargs="+", help=".clsp files or directories")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    files = source_files(args.paths)
    changed = 0
    inserted = 0
    for path in files:
        raw = open(path, "rb").read()
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:
            print(f"skip (not UTF-8): {path}", file=sys.stderr)
            continue
        new, n = migrate_text(text)
        if n:
            changed += 1
            inserted += n
            print(f"{n:4d}  {path}")
            if not args.dry_run:
                open(path, "wb").write(new.encode("utf-8"))
    print(f"{inserted} parameter(s) in {changed} file(s)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
