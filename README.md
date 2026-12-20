# clasp

[![linux](https://github.com/summerTBD/clasp/actions/workflows/linux.yml/badge.svg)](https://github.com/summerTBD/clasp/actions/workflows/linux.yml)
[![windows](https://github.com/summerTBD/clasp/actions/workflows/windows.yml/badge.svg)](https://github.com/summerTBD/clasp/actions/workflows/windows.yml)

**一个不隐藏任何东西的 C** —— C 的 ABI 和内存模型，加上类、接口、包。
前端自己写，后端是 LLVM IR（**不生成 C**）。

```
.clsp → 词法/语法/类型 → AST → CIR → LLVM IR → clang → exe
```

- 编译器约 **9.9k 行 C++20**（含实验性 MLIR POC 和 `clasp make` 转发 shim；不含独立 claspmake 和归档的旧文本后端），单个翻译单元；没有运行时库；
- **81 个正向测试 + 45 个负向诊断测试**，走唯一的 CIR + LLVM API 后端（正向编译运行比输出，负向断言编译失败和诊断文案）；
- Windows x64 与 Linux x86-64 两个目标；Ubuntu CI 跑 C ABI OS shim、正向测试和 C99 差分（[linux.yml](.github/workflows/linux.yml)）；
- 标准库就是 C 标准库：一行 `extern "C"` 声明就能用，或者用 `tools/cbindgen.py` 从头文件生成；
`std/` 里另有 `String`（显式 `data/length/cap` 字节串）、`Vec`（三指针 + `reserve`/`try_push`）、
`Map`（链式哈希 + 自动 rehash/删除）、`Option`、`Result`、`EditBuf`、`TUI` 等可选的小工具；
内建 `any` 支持基本标量的隐式装箱与显式 checked 拆箱。
- C ABI 类型与固定语义类型分开：C 头文件用 `c_int`、`c_long`、`c_size_t`、`c_bool` 等
  目标相关别名；clasp 自己的 `int`、`long`、`bool` 保持固定语义。
- `rune` 是独立的 4 字节 Unicode scalar 类型（不是 `uint32` 别名）；`std/utf8.clsp`
  提供 UTF-8 解码、编码、计数和校验。`char` 仍是 1 字节 C/ASCII 字符，`byte` 是原始字节。
- `std/unicode_width.clsp` 用 Unicode 数据表计算显示宽度；TUI 和 Quill 已不再用
  UTF-8 字节数猜测宽度（组合字符宽度 0 并贴到前一个 cell）。
- `std/grapheme.clsp` 提供 UAX #29 grapheme cluster 分割（含 emoji ZWJ、国旗、keycap、
  Hangul jamo）；TUI 按 cluster 写入 cell，Quill 的光标、删除和渲染按 cluster 工作。
- `volatile` 类型限定符（`volatile int` / `ref volatile int`）生成真实的
  volatile load/store；布局和 C ABI 不变。`pure`/`readonly` 函数不能访问 volatile。
- 显式原子操作 `atomic_load/store/fetch_add/exchange/compare_exchange` 发射 LLVM
  atomic 指令；操作普通整数内存，不是 C `_Atomic` 存储类型，C ABI 不变。
- C `union` 已支持（字段 offset 0、大小/对齐、嵌套在 struct/class、按值 C ABI）；
  `@[packed]` / `@[pack(N)]` / `@[align(N)]` 控制记录的打包与对齐（仅顶层 struct/union）。
- `tools/cbindgen.py` 识别具名 union 以及 packed/`#pragma pack`/aligned 记录并生成上述
  声明；`std/raylib_gen.clsp` 已用新生成器重生成（c_* 类型）。
- 每个函数参数都必须显式写 `const`/`var`（方法接收者 `this` 也一样）；
- 两档纯度检查：`readonly`（A：只读 const 指针，LLVM `memory(read)`）与 `pure`（B：无指针值纯，LLVM `memory(none)`）；另有 `inline` 提示。

语法参考：[SYNTAX.md](SYNTAX.md) · 设计理由：[PHILOSOPHY.md](PHILOSOPHY.md) ·
踩过的坑：[DESIGN-LESSONS.md](DESIGN-LESSONS.md) · 当前状态：[HANDOFF.md](HANDOFF.md) ·
零成本抽象候选：[ZERO-COST-IDEAS.md](ZERO-COST-IDEAS.md) ·
相关项目标注：[PROJECTS.md](PROJECTS.md)

## 构建

```powershell
cd D:\_project\ClaspLanguage\clasp
make                  # 构建唯一的 CIR + LLVM C++ API 后端为 clasp.exe
```

`clang` 必须在 PATH 上：它负责预处理（`#include`/`#define`）和把 `.ll` 编成 exe。
编译器链接 LLVM 23，所以汇编 `.ll` 的 clang 也得是 23（`$env:CLASP_CLANG`）。
`make` 调用 `tools/build.ps1`（CMake/Ninja + vcpkg LLVM/MLIR）。
文本 `.ll` 仍然会生成，但由同一个 LLVM Module 打印，不再有独立的文本 AST codegen。

## `clasp make`

普通 clasp 项目不再需要 Makefile/CMake。独立的 `D:\_project\ClaspLanguage\claspmake`
（类似 Rust 的 cargo）负责读取项目根目录固定文件 `Claspfile` 并调用 `clasp`；
clasp 本身只保留一个 `clasp make` 转发 shim。有 `[package]` 时入口固定为项目
根目录的 `main.clsp`，编译器也会强制检查这个约定。

```toml
[package]
name = "app"
output = "bin/app.exe"
link = ["work/helper.obj", "lib/foo.lib"]
prebuild = ["prepare"]

[task.prepare]
run = pwsh -NoProfile -File tools/prepare.ps1
```

也可以定义 `[vars]`，在路径字段中用 `${name}` / `${env:NAME:-default}`
展开；`[task.*].run` 保持原样不展开，避免和 shell 的 `$` 变量冲突。
临时覆盖用显式的 `--var NAME=VALUE`（例如 `claspmake run --var P=_1`），
不提供 Make 式的裸 `P=_1` 赋值。

```powershell
clasp make            # 运行 prebuild -> 编译 -> postbuild
clasp make test       # 构建后运行 [task.test]
clasp make run        # 构建后运行输出（或 [task.run]）
clasp make clean      # [task.clean]；否则删除 output/package.ll
clasp make <task>     # 直接运行任务
```

`claspmake` 先构建（含 prebuild/postbuild hooks），不需要编译器内置任何构建器。
`clasp make` 会依次在项目目录、clasp.exe 旁边、`../claspmake`、PATH 中寻找
`claspmake.exe`。构建 claspmake 自身：

```powershell
cd D:\_project\ClaspLanguage\claspmake
pwsh .\build.ps1
```

编译器自身的 `Claspfile` 只有 `test` / `check` / `demo` 任务；编译器本身仍通过
`make` 或 `tools/build.ps1` 做 C++/LLVM bootstrap（运行中的 `clasp.exe` 不能覆盖自己）。
Quill 已迁移为第一个完整的 `Claspfile` 项目。

## 测试

```powershell
pwsh tests\run.ps1                 # 统一后端：编译+运行+比输出
pwsh tools\cir-status.ps1 -Run     # CIR/API 状态检查(编译+运行+比输出)
pwsh tools\mlir-poc\run.ps1         # CIR → MLIR Location POC
pwsh tools\mlir-all-tests.ps1      # 全量 80 个测试的 MLIR 端到端回归
pwsh tools\c-diff\run.ps1          # C99 差分测试（clang oracle vs clasp）
pwsh tests\run-negative.ps1        # 负向诊断测试，断言失败信息和行号
pwsh tools\check-all.ps1           # 一键构建 + 上述全部回归
pwsh demo.ps1                      # 编译并跑一遍 examples/
```

## 语言十行版

```c
extern "C" printf(const fmt: ref char, ...) -> int;

class Point {
    x: int;
    y: int;
    func sum(const this: ref const Point) -> int { return this.x + this.y; }
};

interface Shape { func area(const this) -> int; };
impl Shape for Point { func area(const this: ref const Point) -> int { return this.x * this.y; } };

func main() -> int {
    var p: Point;
    p.x = 3;  p.y = 4;
    var sh: Shape = p;             // 隐式转换:自动插 Point_as_Shape(&p)
    printf("%d\n", sh.area());     // 12
    return 0;
}
```

### 三个零成本的语法糖

| 特性 | 例子 | 代价 |
| --- | --- | --- |
| `__ret` | `while (...) { __ret = __ret + i; }` —— 有返回值的函数自带返回变量，零初始化 | 一个栈槽 |
| `defer` | `defer fclose(f);` —— 离开作用域时逆序执行 | 语句被抄到每个出口，无运行时簿记 |
| `value { }` | `x := value { __ret = 5; };` —— 块本身是一个值 | 一个栈槽 + 一次 load |

## C ABI 是核心，不是附属

clasp 的 C struct 按目标 ABI 跟 C 对齐：Windows MS x64 是 **1/2/4/8 字节 → 同宽整数寄存器，
其它大小 → 调用方复制一份传指针，大结构体返回走 sret**；Linux x86-64 走 System V
规则（`<=16` 字节聚合值交给 LLVM x86 后端按 INTEGER/SSE eightbyte 分类，`>16` 字节参数
用 `byval`、返回值用 `sret`）。class/interface 仍用 LLVM 聚合 ABI，不能按值出现在
`extern "C"` 里。

所以整个 C 生态（libc、raylib、任何 `.lib`/`.dll`）直接可用：

```c
extern "C" { 
    InitWindow(const w: int, const h: int, const title: ref char) -> void;
    ClearBackground(const c: Color) -> void; // Color 是 4 字节 → 按 uint32 传
}
```

接一个库不用手抄声明：

```powershell
python tools\cbindgen.py D:\...\raylib.h -o std\raylib_gen.clsp
```

### 文件 I/O：两条路，各有用途

- **直接 C stdio**（`std/libc.clsp`）：`FILE` 只是 `ref void` 的不透明别名（C 的 `FILE*`），
  `fopen/fgets/fprintf/fclose` 直接按 C ABI 调用；兼容 C 库、写小工具最省事。
- **OS 句柄封装**（`std/file.clsp`，需链接 `std/os.c`）：`class File` 直接持有 POSIX fd /
  Windows `HANDLE`，自带读缓冲、`read_line`、`read_all`、`write/write_str/write_line`、
  `seek/tell/size`、EOF/error 状态；`read_file` / `write_file` 是一次性读写便利函数。
  它不包装也不重定义 libc 的 `FILE` 布局，文件路径是字节串（沿用 `std/os` 的 ANSI 路径约定）。
  标准流用 `f.open_stdin()` / `open_stdout()` / `open_stderr()` 接入，它们是非拥有句柄，
  `close()` 不会关闭 fd 0/1/2。

```clasp
var f: File;
f.init();
if (f.open("a.txt", FILE_OPEN_READ)) {
    defer f.close();
    var line: String;
    line.init(128);
    while (f.read_line(ref(line))) { printf("%s\n", line.cstr()); }
}
```

## 明确不做

闭包（环境 + 逃逸分析）、异常、GC、RTTI、运算符重载、兼容 C 源码、类型代数。
**泛型**做了一小块：单态化的泛型类/函数 + 接口约束（`class Box<T> where [T: Ord]`、`func max<T> where [T: Ord]`，见 SYNTAX）；
没有特化、显式类型实参、值模板参数。每一条的理由都写在 `DESIGN-LESSONS.md`：
**一个特性如果需要"第二套表示"，它就会让架构长歪。**

## 目录

```
src/            编译器(单翻译单元,按 00…08 顺序 #include)
  04_parse.cpp    词法之后:语法 + 类型检查 + 语义
  03_semantics.cpp 共享的整数/浮点比较语义表
  04_io.cpp       源码读取、包/import 合并、clang 预处理
  07_api.cpp      CIR 后端:AST → CIR → LLVM C++ API
  08_cir.cpp      CIR 定义 + 打印
std/            用 clasp 写的标准库 + raylib 绑定(cbindgen 生成) + miniaudio 绑定
third_party/    第三方 C 库源码(miniaudio 0.11.26)
tests/          每个目录一个包 + expect.txt，统一后端运行
tools/          cir-status.ps1(状态) / cbindgen.py(头文件→声明) / clasp-fmt.ps1
examples/       可运行的小例子(player 是 miniaudio 音乐播放器 / 真实 C ABI 用例)
work/api-build-mlir/ CIR+LLVM API 的 CMake 工程
```
