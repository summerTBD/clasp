# clasp — syntax reference

Two surfaces for the same language. Both compile to the same AST and IR;
pick whichever reads better. Examples use the math surface.

## Program shape

```
main() -> int { ... return 0; }
```

`main` is the entry point. A **directory** is a package: every `.clsp` in it is
compiled as one unit, exactly one `main` (zero means "library" -> object file).

## Declarations

```
x: int;                 // declare, zero-initialised
x: int <- 42;           // declare and assign
y := 42;                // declare, type inferred (Go-style: must be a new name)
x <- 43;                // assign to an existing variable
a: int[10];             // fixed-size array
p: int *;               // pointer
```

C surface works too: `int x = 42;`, `int a[10];`.

## Types

| | |
| --- | --- |
| integers | `char` (1) `short` (2) `int` (4) `long` (8), each `unsigned`-able |
| pointer | `T *` |
| array | `T[N]`, one-dimensional, length is a literal |
| aggregate | `struct name { ... };` (data only), `class name { ... };` |
| inference | `auto x = expr`, `typeof(expr) y` |

`sizeof(T)`, `sizeof expr` and casts `(int)x` work.

## Functions

```
add(a: int, b: int) -> int { return a + b; }

void_c_style_also_works(int a, int b) { }      // C surface
```

`extern` declares a C function; the ABI is the C ABI, so nothing else is needed:

```
extern int printf(char *fmt, ...);
extern void *malloc(long n);
```

## Statements

```
if cond { ... } else { ... }
while cond { ... }
for (init; cond; step) { ... }
break; continue;
return expr;
{ ... }                  // block, new scope
```

Parentheses around conditions are optional in the math surface (`if (x)` also parses).

## Expressions

```
a + b   a - b   a * b   a / b   a % b
a & b   a | b   a ^ b   ~a   a << n   a >> n
a == b  a != b  a < b   a <= b  a > b  a >= b
a && b  a || b          (short-circuit)
-a      !a -> use (a == 0)
cond ? x : y
a[i]                    (arrays and pointers)
p.field  p->field
f(args)  obj.method(args)
move(x)                 // ownership transfer: copy + zero the source
```

## Classes

```
class point {
    x: int;
    y: int;
    sum() -> int { return x + y; }      // `this` is implicit; bare fields work
};
```

- Methods lower to plain functions: `point_sum(ptr %this, ...)`.
- Different classes may share method names (`a_sum`, `b_sum`) — no collision.
- `~name();` declares a destructor named `name_dtor`, **but nothing is called
  implicitly**. You call `point_dtor(&p)` yourself.
- `interface` / `impl` give fat-pointer dynamic dispatch (see README).

## Preprocessor

`clang -E` does it, so `#include`, `#define`, `#if` all work. Include paths are the
source file's directory and the current directory.

## Library

Two layers, both optional:

```
#include "std/libc.clsp"     // declarations only: printf, malloc, strlen, ...
#include "std/sort.clsp"     // written in clasp: sort_ints, bsearch_int
#include "std/str.clsp"      // written in clasp: my_strlen, my_strcmp, my_strcpy
```

Because the ABI matches C, the declaration layer is the whole C standard library —
no binding generator needed for functions you can name.

## Errors

```
demo.clsp:3: error: 'add' expects 2 arguments, got 1
```

`file:line: error: ...`, ASCII only, lines point into your file even through `#include`.
