# clasp

**一个不隐藏任何东西的 C** —— C 的 ABI 和内存模型，加上类、接口、包。
前端自己写，后端是 LLVM IR（**不生成 C**）。

```
.clsp → 词法/语法/类型 → AST → CIR → LLVM IR → clang → exe
```

- 编译器约 **6.5k 行 C++20**，单个翻译单元；没有运行时库；
- **74 个正向测试 + 21 个负向诊断测试**，两个后端都跑（正向编译运行比输出，负向断言编译失败和诊断文案）；
- 标准库就是 C 标准库：一行 `extern "C"` 声明就能用，或者用 `tools/cbindgen.py` 从头文件生成；
  `std/` 里另有 `Vec`、`String`、`Option`、`Result`、`EditBuf`、`TUI` 等可选的小工具。
- C ABI 类型与固定语义类型分开：C 头文件用 `c_int`、`c_long`、`c_size_t`、`c_bool` 等
  目标相关别名；clasp 自己的 `int`、`long`、`bool` 保持固定语义。
- 每个函数参数都必须显式写 `const`/`var`（方法接收者 `this` 也一样）；
- 两档纯度检查：`readonly`（A：只读 const 指针，LLVM `memory(read)`）与 `pure`（B：无指针值纯，LLVM `memory(none)`）；另有 `inline` 提示。

语法参考：[SYNTAX.md](SYNTAX.md) · 设计理由：[PHILOSOPHY.md](PHILOSOPHY.md) ·
踩过的坑：[DESIGN-LESSONS.md](DESIGN-LESSONS.md) · 当前状态：[HANDOFF.md](HANDOFF.md)

## 构建

```powershell
# 文本后端：g++，不依赖 LLVM（生产路径）
cd D:\_project\clasp
make

# CIR + LLVM API 后端：clang++ + LLVM 23（实验，追平中）
cmake -S work/api-build -B work/api-build/build-clang -G Ninja `
  -DCMAKE_CXX_COMPILER=E:/Dev_Evens/_LLVM/clang+llvm-23.1.7-x86_64-pc-windows-msvc/bin/clang++.exe `
  -DLLVM_DIR=E:/Dev_Evens/_LLVM/clang+llvm-23.1.7-x86_64-pc-windows-msvc/lib/cmake/llvm
cmake --build work/api-build/build-clang
```

`clang` 必须在 PATH 上：它负责预处理（`#include`/`#define`）和把 `.ll` 编成 exe。
API 后端链接的是 LLVM 23，所以汇编 `.ll` 的 clang 也得是 23（`$env:CLASP_CLANG`）。

## 测试

```powershell
pwsh tests\run.ps1                 # 文本后端
pwsh tools\cir-status.ps1 -Run     # API 后端(编译+运行+比输出)
pwsh tests\run-negative.ps1        # 负向测试:两个后端都跑，断言失败信息和行号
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

clasp 的 C struct 按 MS x64 规则跟 C 对齐：**1/2/4/8 字节 → 同宽整数寄存器，其它大小 →
调用方复制一份传指针，大结构体返回走 sret**；普通函数里也按这套 C ABI 传参和返回。
class/interface 仍用 LLVM 聚合 ABI，不能按值出现在 `extern "C"` 里。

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

## 明确不做

闭包（环境 + 逃逸分析）、异常、GC、RTTI、运算符重载、兼容 C 源码、类型代数。
**泛型**做了一小块：单态化的泛型类/函数 + 接口约束（`class Box<T> where [T: Ord]`、`func max<T> where [T: Ord]`，见 SYNTAX）；
没有特化、显式类型实参、值模板参数。每一条的理由都写在 `DESIGN-LESSONS.md`：
**一个特性如果需要"第二套表示"，它就会让架构长歪。**

## 目录

```
src/            编译器(单翻译单元,按 00…08 顺序 #include)
  04_parse.cpp    词法之后:语法 + 类型检查 + 语义
  05_gen.cpp      文本后端:AST → LLVM IR 文本
  07_api.cpp      CIR 后端:AST → CIR → LLVM C++ API
  08_cir.cpp      CIR 定义 + 打印
std/            用 clasp 写的标准库 + raylib 绑定(cbindgen 生成) + miniaudio 绑定
third_party/    第三方 C 库源码(miniaudio 0.11.26)
tests/          每个目录一个包 + expect.txt,两个后端都跑
tools/          cir-status.ps1(状态) / cbindgen.py(头文件→声明) / clasp-fmt.ps1
examples/       可运行的小例子(player 是 miniaudio 音乐播放器 / 真实 C ABI 用例)
work/api-build/ API 后端的 CMake 工程
```
