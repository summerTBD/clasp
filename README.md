# clasp

A small C-shaped language with classes, destructors and interfaces.
It **does not emit C** — the front end is hand-written and the backend is LLVM IR.

```
.clsp -> clasp (lexer/parser/types) -> LLVM IR text -> clang -> .exe
```

1,950 lines of C, 10 tests, no runtime library.

## Build and run

```powershell
cd D:\_project\clasp
pwsh -File build.ps1          # needs gcc or clang
.\clasp.exe examples\hello.clsp
.\examples\hello.exe          # hello, clasp! 42
pwsh -File demo.ps1           # build + run all examples
pwsh -File tests\run.ps1      # run the test suite
```

`clang` must be on PATH: it preprocesses the source and turns IR into an executable.

## The language

```c
extern int printf(char *fmt, ...);

struct pair { int a, b; };          // plain data

class counter {
    int total, count;               // fields

    void add(int v) {               // inline method, `this` is implicit
        total = total + v;          // bare field names work
        count = count + 1;
    }
    int avg() { return total / count; }
};

int main(void)
{
    struct pair p;
    p.a = 4;
    p.b = 6;

    counter c;                      // locals are zero-initialised
    c.add(p.a);
    c.add(p.b);
    printf("%d\n", c.avg());        // 5
    return 0;
}
```

### Destructors are explicit

```c
class handle {
    int fd;
    ~handle();              // declares the destructor; name is fixed: handle_dtor
    void open(int fd);
};

void handle_dtor(handle *this) { if (this->fd) { printf("close %d\n", this->fd); this->fd = 0; } }

handle h;
h.open(10);
handle_dtor(&h);            // YOU call it. Nothing is inserted by the compiler.
```

**The compiler never calls a destructor or constructor implicitly.** No scope-exit
cleanup, no hidden calls at `return`. If you want RAII you write it yourself; if you
forget, it leaks — that is a deliberate trade: no magic, no surprises.

`~name();` only declares the destructor and marks the type as owning, which is what
`move()` requires. Moving is a bit copy plus zeroing the source:

```c
handle h2 = move(h);        // h is zeroed, h2 owns
```

### Interfaces

```c
interface shape { int area(); char *name(); };

class square { int side; void init(int s) { side = s; } };

impl shape for square {
    int area() { return side * side; }
    char *name() { return "square"; }
};

shape s = square_as_shape(&q);
s.area();          // -> s.vt->area(s.self)
```

An interface value is two machine words (`self` + `vt`). No this-adjustment, no thunks,
and one class can implement several interfaces.

### Preprocessor

`clang -E` does it: `#include`, `#define`, `#if` all work. Our syntax is just tokens to it.

## Packages

A directory is a package: every `.clsp` inside is compiled as one unit and shares a
namespace. Exactly **one** `main()` may exist.

```
hello_pkg/
  greet.clsp      greet(name: char *) -> int { ... }
  main.clsp       main() -> int { greet("clasp"); }
```

```powershell
.\clasp.exe examples\hello_pkg      # -> examples\hello_pkg.exe
```

- **1 `main()`** → an executable.
- **0 `main()`** → it is a library; the compiler emits `<dir>.obj` and says so.
- **2+ `main()`** → `error: redefinition of 'main'`.

`extern` declarations are collected from every file and hoisted, so a call is visible
regardless of file order. Function *definitions* still need to be unique.

## Diagnostics

All messages are ASCII English with source positions that point back into your `.clsp`
even through `#include`:

```
_1.clsp:13: error: undeclared variable 'a'
_1.clsp:7:  error: 'add' expects 2 arguments, got 1
_1.clsp:9:  error: assignment type mismatch: int = class P
_1.clsp:4:  error: 'g' returns int, but not all paths return a value
```

## Deliberately not done

| Not done | Why | Workaround |
| --- | --- | --- |
| Full C header parsing | 10k+ lines (preprocessor + declarators + typedef ambiguity) | `extern` declarations for the libc functions you need |
| Implicit ctors/dtors | hidden calls are exactly the C++ complexity we are avoiding | call them yourself |
| Struct pass-by-value | Win64 aggregate ABI | pass a pointer |
| Inheritance | layout coupling is where C++ complexity comes from | composition + interfaces |
| Overloads / templates / exceptions | each is an order of magnitude | don't |

## Known limits

- No `double`, no string type, no `switch`, no dynamic arrays.
- Arrays are one-dimensional and their length must be a literal.
- Structs live in locals only; they cannot be passed by value.
- IR-level errors (if any slip through) point at the generated `.ll`.

## Layout

```
src/claspc.c    single-file compiler: lexer / parser / types / IR / driver
examples/       runnable examples
tests/          *.clsp plus matching .expect files
build.ps1       build the compiler
demo.ps1        build + run every example
```
