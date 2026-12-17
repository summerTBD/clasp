# clasp — 交接文档（新会话开头读这个）

> 目的：把当前状态压缩成一页，新会话不需要读完整历史。
> 最后更新：**两个后端都是 74/74 正向 + 21/21 负向诊断**（正向编译 + 运行 + 输出一致，含 C ABI 回归用例）。
>
> 文档地图：[README.md](README.md) 介绍与构建 · [SYNTAX.md](SYNTAX.md) 语言参考（权威）·
> [PHILOSOPHY.md](PHILOSOPHY.md) 为什么这么设计 · [DESIGN-LESSONS.md](DESIGN-LESSONS.md) 砍掉了什么、为什么。
> 本文件只管**当前状态和下一步**。

## 一、项目是什么

自写前端编译器，输出 **LLVM IR 文本**，由 clang 汇编链接。**不产生 .c 文件**。

- 工作目录：`D:\_project\clasp`
- 语言：C++20，单翻译单元（`src/claspc.cpp` 依次 `#include` 各片段）
- 已定语法见下方「语言速查」
- 设计理念：`PHILOSOPHY.md`；判据：`DESIGN-LESSONS.md`

## 二、当前状态（重要）

| 部分 | 状态 |
| --- | --- |
| **文本后端 `clasp.exe`** | ✅ **74/74 正向 + 21/21 负向通过，生产路径，别动** |
| **CIR + API 后端 `clasp_api.exe`** | ✅ **74/74 正向 + 21/21 负向**（`-Run`：编译 + 运行 + 输出全对） |
| 示例 `examples/` | counter / hello / hello_pkg / iface / modules / shapes / wc —— 全部能编能跑（`pwsh demo.ps1`）；`editor` 是交互式 TUI，demo 跳过；旧的 move / resource / snake 已删除 |
| 真实项目 | `D:\_project\snake\clasp`（raylib 贪吃蛇）—— 两个后端都能编过、能跑，也是 C ABI 的真实用例 |

### 两套构建

```powershell
# 文本后端(g++,无 LLVM 依赖)
cd D:\_project\clasp; make

# API 后端(clang++ + LLVM 23,Ninja)
cmake -S work/api-build -B work/api-build/build-clang -G Ninja `
  -DCMAKE_CXX_COMPILER=E:/Dev_Evens/_LLVM/clang+llvm-23.1.7-x86_64-pc-windows-msvc/bin/clang++.exe `
  -DLLVM_DIR=E:/Dev_Evens/_LLVM/clang+llvm-23.1.7-x86_64-pc-windows-msvc/lib/cmake/llvm
cmake --build work/api-build/build-clang
```

### 工具

| 工具 | 用途 |
| --- | --- |
| `tools/cir-status.ps1` | **API 后端每个测试的失败原因**（`-Group` 聚合，`-Only x,y` 只看几个）|
| `tools/cir-status.ps1 -Run` | 编译 + 运行，和 `expect.txt` 比输出（**这才是"通过"**）|
| `tests/run-negative.ps1` | 负向诊断测试：`tests/negative/*` 必须编译失败，并匹配 `expect.txt` 文案和 `expect.line` 行号；默认文本 + API 两个后端都跑（`-Backend text/api` 可只跑一个）|
| `tools/clasp-fmt.ps1` | .clsp 格式化（**只缩进,不碰 token**）|
| `tools/cbindgen.py` | **C 头文件 → `.clsp` 声明**（clang AST；raylib 581 个函数一键生成）|
| `tools/migrate_param_qualifiers.py` | 一次性给旧参数列表补 `const`；迁移到显式 `const`/`var` 参数语法用 |
| `$env:CLASP_DUMP_CIR = "x.cir"` | 编译时把 CIR 打印到文件 |

测试目录里如果有 `stub.c`，两个测试脚本会先 `clang -c` 成 `.obj`，再用 `--link` 链进被测程序
（`tests/cabi` 就是这么模拟"外部 C 库"的）。

**接一个 C 库**（以 raylib 为例）：

```powershell
python tools/cbindgen.py D:\...\raylib\src\raylib.h -o std/raylib_gen.clsp
```

生成的结构体/enum/函数声明直接 `#include` 进来即可。`std/raylib.clsp` 现在就是
`#include "raylib_gen.clsp"` 加一个 `rgb()` 小工具 —— 手写的声明已经不用维护了。
**clang 版本必须配套**：API 后端链接的是 LLVM 23 的库，所以生成 `.ll` 的 clang 也得是 23
（PATH 上默认是 22.1.8，它不认识 LLVM 23 打印的浮点常量 `f0x…`）。
`cir-status.ps1` 会自动把 `CLASP_CLANG` 指到 23；手动跑时自己设：

```powershell
$env:CLASP_CLANG = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang.exe'
```

## 三、三阶段架构

```
源码 --04_parse--> AST --07_api(builder)--> CIR --07_api(lower)--> LLVM IR --clang--> exe
                                            ↑
                                    08_cir.cpp 定义 + 打印
```

- **`src/08_cir.cpp`**：CIR 数据结构 + 文本打印（QBE 风格）
- **`src/07_api.cpp`**：AST→CIR 的 builder + CIR→LLVM 的 lowering
- 全部包在 `#ifdef CLASP_API` 里，**不影响文本后端**

### CIR 语法（QBE 风格 + LLVM 指令集）

```clasp-ir
function i32 $main() {
    %x =i32 alloc4 4
@entry
    store 40, %x
    %t2 =i32 load %x
    %t4 =i32 add %t2, 2
    %t5 =ptr member %p, 1          ← 结构体字段(常量字段号)
    %t6 =ptr index %a, %t3         ← 数组下标(动态)
    %t7 =i64 sext %t2              ← 转换,指令名照抄 LLVM
    %t8 =i32 call $printf(ptr %t1, i32 %t7)
    jnz %t4, @if.then1, @if.end1
@if.then1
    ret %t4
}
```

| 记法 | 含义 |
| --- | --- |
| `%tN` | 临时量(SSA) |
| `%name` | 槽(可变局部/参数/全局) |
| `@label` | 基本块 |
| `$name` | 函数/全局符号 |
| `=i32` | 结果类型后缀 |
| 负 id | 槽的地址(`ref(x)` 的结果),**不产生指令** |
| 常量 | 内联到使用处,不单独占一行 |

**两条约定**：槽一律在栈上（不做 SSA/phi，QBE 官方认可）；**结构体/数组的"值"在 CIR 里是它的地址**，
只有按值使用（传参、返回、赋值源）时才 load 成聚合值 / memcpy。

### CIR 指令集（`08_cir.cpp` 的 `CirOp`）

`CONST / LOAD / STORE`（槽）、`LOADP / STOREP`（指针）、`GEP`、`CAST`、`BINOP`、`CMP`、
`CALL / ICALL`、`STR`、`NOT`、`ALLOCA`、`MEMCPY / MEMSET0`、`FNADDR`。

## 四、API 后端现在覆盖什么

字面量（含 f32/f64）、变量读写、全局变量、**static 局部变量**、
算术/比较/位运算/短路、三目、类型转换（含 bool 归一化）、
成员访问、数组下标、**取地址/解引用/指针算术/指针差**、
函数调用（含变参、函数指针、接口 vtable）、
`if`/`while`/`for`/`do-while`/`break`/`continue`/`return`、**`defer`**（作用域级、零运行时开销）、
结构体按值传参/返回、结构体 `move`、初始化列表（解析器已展开成赋值）、
**C struct 在所有函数里的 C ABI 降级**（1/2/4/8 字节 → 整数寄存器，其余 → 指针 / sret；
`tests/cabi` 用真 C 桩验证了 4 / 8 / 16 / 20 字节四种；非 `extern "C"` 的函数、函数指针、
接口 vtable 调用也一律走这个规则）。class/interface 按值仍是 LLVM 聚合体。

**两个方向都通**：
- clasp 调 C 库（`extern "C" f(...) -> ret;` 声明）——主用法；
- C 库回调 clasp（`extern "C" f(...) -> ret { ... }` 定义）——函数体按 C ABI 发参数和返回值，
  而且 `extern "C"` 的定义默认**对外可见**（不套 `internal`）。

**C ABI 类型 `c_*`（2026-12-17）**：`int/long/bool` 保持 clasp 的固定语义；跟 C 头文件对齐
改用 `c_int`、`c_long`、`c_ulong`、`c_size_t`、`c_ssize_t`、`c_ptrdiff_t`、`c_schar`、
`c_uchar`、`c_longlong`、`c_ulonglong`、`c_float`、`c_double`、`c_bool` 等内置别名。
当前 Windows x64 下 `c_long`=i32、`c_ulong`=u32、`c_size_t`=u64、`c_bool`=1 字节；
Linux x64 的 long 由宿主 `sizeof(long)` 决定为 64 位。`c_bool` 是真正的 TY_I8 bool
（0/1 归一化，文本/API 两端都处理了与 4 字节 `bool` 互转）；`c_char` 的符号性按目标。
没有 `c_void`/`c_void_p`/`c_longdouble`：指针仍写 `ref void`，long double 尚不支持。
`tests/ctypes` 用真 C 桩检查了 C struct 布局、c_long/c_size_t/c_bool/float 的按值 ABI；
`tests/run.ps1` 的正向数变为 74。`tools/cbindgen.py` 的 BASE 映射已改为输出 c_*。

`extern "C"` 还有个块形式，省得每条都写前缀（块里声明和定义都算 C ABI）：

```c
extern "C" {
InitWindow(const w: int, const h: int, const title: ref char) -> void;
ClearBackground(const c: Color) -> void;
}
```

`tests/cabi` 里 C 桩先收 clasp 的结构体，再反调 clasp 的实现，把两个方向都测了。

**已经真的连过 raylib**（`work/rlprobe`，不需要开窗口的几个函数）：
`ColorFromHSV` / `ColorAlpha` / `ColorAlphaBlend` / `GetColor` / `GetMousePosition` / `GetFrameTime`，
clasp 两个后端的输出和 C 参考程序（`work/rlprobe/ref.c`）**逐字节一致**。

```powershell
$rl = 'D:\_project\needles\build\_deps\raylib-build\raylib\Release\raylib.lib'
clasp work\rlprobe -o work\rlprobe\text.exe --link "`"$rl`" -lwinmm -lgdi32 -lopengl32 -lshell32 -luser32"
```

## 五、已知差距 / 卡点

1. `cir-status.ps1` 不带 `-Run` 时只看"编译通过"，别拿它当"测试通过"。
2. ~~通过函数指针调用带结构体参数的 `extern "C"` 函数不对~~：已由“C struct 在所有函数里
   都按 C ABI 降级”修掉（2026-12-15，`clasp_abi_check` 里加了 `fp: fn(S8) -> int = sum_s8` 回归）。

## 六、必须遵守的规矩（踩过的坑）

### 1. **只用 `apply_patch` 改源码**

| 手法 | 结果 |
| --- | --- |
| `$str.Replace()` | ❌ 多行不匹配时**静默失败**，不报错 |
| 行号切割 `$l[0..n]` | ❌ 差一行就破坏 C++ 语法，也不报错 |
| **`apply_patch`** | ✅ 带上下文校验，失败就整体不应用 |

改完用 `Select-String` 确认真的落盘了，再编译。

### 2. **`std::vector` 扩容会让 `&back()` / 元素引用失效**

踩过三次：
- `&g_cir.funcs.back()` → 存**下标**，不存指针
- `CirInstr &in = cir_emit(...)` 之后又往同一 vector push → **先解析操作数，再发射指令**
- `c.b = &c.f->blocks.back()` → `blocks.reserve(1024)` 兜住

### 3. **自动生成的基本块名必须用独立计数器**

以前用 `blocks.size()` 当后缀：`(a||b)||c` 这种嵌套里，外层先算后缀、内层再建块，
两层会拿到**同一个** `logic.rhs2` → 标签撞车 → LLVM 报 "Basic Block ... does not have terminator"。
现在 `CirFunc::nextlabel` 自增（`cir_label()`）。

### 4. **参数按名字对号入座，别按下标**

`f->locals` 的顺序和参数声明顺序**不一致**（局部表是链表头插）。以前用 `pi++` 顺序配对，
`mk2(x, y)` 会变成 `x=y, y=x`；现在按 `param_names[i]` 查。

### 5. **变参函数声明要用函数真实签名**

按"第一次调用的实参类型"建声明 → 第二次调用参数更多就报 `Incorrect number of arguments`。
用 `n->fn->params` + `n->fn->variadic`。

### 6. 其他环境坑

- MSVC 编译含中文注释的 C++ 必须 **UTF-8 with BOM**（否则注释吞 `#include`）
- LLVM 23 的 CMake 导出缺 `ZLIB::ZLIB` / `zstd::libzstd_static` → 补空 INTERFACE 目标
- `clang` 编译 `.ll` 时**不会**做 C ABI 降级（那是前端的活）；`.ll` 里 `declare` 的签名决定降级方式
- LLVM 23 打印浮点常量会输出 `f0x…`，clang 22 解析不了 → 用 `CLASP_CLANG` 固定版本

## 七、语言速查（已定，别再改）

```c
package name;                          // 每个成员文件必须有
func f(const a: int) -> int { }        // 定义;每个参数都要 const/var
declare g(const x: int) -> int;        // 前置声明(本包后面定义)
extern "C" printf(const fmt: ref char, ...) -> int; // 外部声明(ABI 必须写)
extern "C" { f(const x: int) -> int; } // 块形式:里面的函数都按 C ABI
const x: int = 5;  constexpr N = 4;    // 常量
enum Dir { UP, DOWN };  Dir.UP         // 枚举成员只能 . 访问
namespace m { func f }  m::f()         // 命名空间只能用 :: 访问
func m::f() { }                        // 限定名定义,不需要 block
class C { f: int; func m(const this: ref C) -> void { } }
class Box<T> where [T: Ord] { v: T; }  Box<int>   // 泛型类:显式实例化 + where 约束
func max<T>(const a: T, const b: T) -> T where [T: Ord] { } // 泛型函数:从实参推导 T
impl Ord for int { ... }                  // impl 可作用于类、别名、内建类型
interface I { func m(const this) -> ret; }; impl I for C { func m(const this: ref C) -> ret { } }
x := 1;  x = 2;                        // 声明推导 / 赋值
defer free(p);                         // 离开作用域时执行(逆序,零运行时开销)
__ret = 5;                             // Nim 风格隐式返回变量(零初始化)
x := value { __ret: int; __ret = 5; };  // 块表达式(第一句必须声明 __ret)
import foo;                            // 跨包:foo/ 的源码并进来,函数名变成 foo$bar
ref T   ref(x)   deref(p)   p.x        // 指针;成员访问一律 `.`(自动解引用)
ref const T                            // 指向只读数据;数组的 const 作用于元素
// `->` 只用于返回类型;成员访问不用 `->`
```

**包命名空间 / 跨包 `import`**（2026-12-17）：目录是 package 边界，同目录
所有文件 `package` 名必须一致，但不强制等于目录名。`import foo;` 的依赖包先以独立
`import_ns foo { ... }` 块 emit 在根包之前，同一个包按规范化目录只展开一次；导入包
自己也可以 import（循环依赖报错；`tests/import_test` 用 mathlib → support 和 main →
support 验证）。**所有**顶层声明都进包命名空间：函数、class/interface、struct、
全局变量、const、enum、alias 都带 `pkg$` 前缀；包内不写前缀，跨包用 `foo::name`。
包边界之外的 unqualified 查找不会泄漏到根包或其他包。`extern "C"` 仍保持裸 C 名。

- 每个源文件仍有 `#line` 映射；整份翻译单元只跑一次 `clang -E`；
- import 绑定是**文件级**的：文件里写了 import 才能在该文件用对应别名；
  `resolve_import_alias_here()` 按当前 `g_file` 检查并映射到声明的 package 名
  （`tests/negative/bad_import_not_in_file` 回归）。
- import 语法支持 `import foo;`、`import alias "path";`、`import "path";`；路径相对当前文件。
  多个文件/多个别名指向同一个包时只 emit 一次；包语义命名空间是**声明的 package 名**，
  本地 alias 映射到它。直接用未绑定的 canonical 名也会被拒绝
  （`tests/negative/bad_import_canonical_name`）。
- 跨包函数/全局变量访问要求 `@[public]`；默认和 `@[private]` 对 import 方不可见
  （`bad_import_private_func`、`bad_import_private_global`）。类型/别名/枚举暂不检查可见性。
- `tests/import_test` 覆盖直接 import、路径 import、同一包多个 alias、package 名与目录名
  不同（support/ 声明 support_core）、全局 const/var、enum、alias、struct、嵌套包和依赖去重。

**`#import "file"`** 仍然只是"同包内 include 一次"，和上面的 `import 包名;` 是两回事。

**`defer` 的语义**（`tests/defer` 是完整用例）：

- **作用域级**（离它最近的那个 `{}`），不是函数级；块结束 / `return` / `break` / `continue` 都会展开；
- **逆序**执行；表达式在**离开时**求值（Zig 语义，不是 Go 的"登记时捕获参数"）；
- **零运行时开销**：没有栈、没有标志位、没有清理函数——只是把语句抄到每个出口前面，代价只在代码体积；
- `defer` 里不能写 `return`/`break`/`continue`/`defer`（会绕过抄写点，解析器直接拒）。

**`__ret` 的语义**（`tests/ret_test`）：

- 每个**有返回类型**的函数都隐式有一个 `__ret`，类型 = 返回类型，初值**二进制零**；
- `return expr` ≡ `__ret = expr; return`；裸 `return;` ≡ `return __ret`；
- 函数里用到 `__ret` 时，走到结尾 = `return __ret`（不再要求“所有路径都 return”）；
- `defer` 在赋值之后、真正返回之前跑，所以能读到也能改写 `__ret`（逆序，后写的先跑）；
- **不做** Nim 的“最后一个表达式隐式返回”：那会把控制流藏起来，和“看得见”冲突；
- 实现上 `__ret` 就是一个普通栈槽，零运行时开销；没用 `__ret` 的函数走原来的老路径。

**接口的隐式转换**（`tests/iface_impl`）：类值出现在期望接口的位置时，自动插入 `X_as_I(&x)`。
四个位置都支持：声明初始化、赋值、实参、`return`。检查点因此只有一个——**转换处**：

- 没有 `impl` → `error: class Sq does not implement interface Shape (write impl Shape for Sq { ... })`；
- 想转临时值（函数返回的类值）→ `cannot convert a temporary ... store it in a variable first`；
- 生命周期不检查：接口里存的是 `self` 指针，对象必须活得比接口长（和 C 存指针同理）。
  `return q;`（q 是局部变量）会得到悬垂指针——编译器不会拦。

**块表达式 `value { ... }`**（`tests/blockexpr`）：

- 一个块就是一个值；**第一句必须是 `__ret: <type>;`** —— 类型写在源码里，不做推断；
- 声明走普通变量规则 → 零初始化，所以读没赋过值的 `__ret` 得到 0（行为确定，不用猜）；
- 块里不能 `return`（它是表达式）；`defer` 照常工作；
- 嵌套时 `__ret` 属于最内层的块；
- 实现上就是一个局部槽 + 一次 load，没有闭包、没有环境捕获——所以是零运行时开销。

**泛型类 / 泛型函数 / 约束**（`tests/tparam`、`tests/tcon`）：类泛型实例化时把类体 token
按 `T` 重解析得到 `Box$i32`；泛型函数定义时把签名按占位类型（`is_tparam`）解析出模式，
调用时从实参推 `T` 再重解析出 `max$i32`；约束 `where [T: I]` 在实例化时查 `impl I for 类型`
（`type_key` 做符号名），不满足就在**使用点**报错；泛型体里的约束方法调用静态解析到
`类型$接口$方法`（零开销）。`impl` 目标可以是类、别名或内建类型；接口签名里可以用
`Self`（带 Self 的方法不能通过接口值调用，只能经约束静态调用）。`>>` 在类型参数里拆成
两次闭合；实例化过程中报错会附带 `in instantiation of Vec<class Res>, from main.clsp:11`
这样的上下文（`g_diag_ctx`）。没有特化、显式类型实参、值模板参数。

**符号名（函数修饰 ABI）**：所有 clasp 生成的符号以 `$` 开头（函数和全局/静态变量;名字段 `$<名字>`，
类型段 `$$<长度>_<类型 key>` 放最后）；`extern "C"` 和 `main` 保持裸名（旧式 `extern`
声明已移除,外部 C 函数必须写 `extern "C"`）。`public` 函数对外可见但符号仍是 `$...`（顶层 `$func`、命名空间 `$ns$func`），
不占 C 的符号名；其余函数/方法默认 **internal 链接**（类方法、impl 方法、`as` 包装、泛型实例）。
`Box<int>` 的方法 → `$Box$push$$3_i32`，`Box<Box<int>>` → `$Box$push$$11_$Box$$3_i32`，
泛型函数 → `$max$$3_i32`，impl 方法 → `$$3_i32$Ord$cmp`，vtbl → `$$3_i32$Ord$vtbl`，
namespace 函数 → `$util$twice`，类方法 → `$Point$sum`。
类型 key：struct 用**原名不修饰**（`Q`）；class/接口用编译器内部名 `$<namespace 路径>$<名字>`
（顶层 `$P`/`$Ord`，namespace 里 `$ns$C`）；泛型类实例 = `$<基名>` + 类型参数段
（`Box<int>` → `$Box$$3_i32`，namespace 里 `$ns$Box$$3_i32`）；构造类型用带点的标签
（源码标识符里没有 `.`）：`ptr.$$<len>_<key>`、`arr.<len>.$$<len>_<key>`、
`fn.<n>.$$<len>_<返回>$$<len>_<参数>...`；内建 `i32` 等。Type.name 是源码/诊断名，
Type.sym 是编译器内部名（struct=原名，class/接口=`$<路径>$<名字>`，实例=`$Box$$3_i32`），
LLVM 类型名也用 Type.sym（`%Q` / `%$P`）。
符号里不写参数/返回类型（没有重载）。实现在 `04_parse.cpp` 的 `type_abi_key` /
`type_seg` / `method_sym`；`Type.gbase` / `Type.gargs` / `Type.is_class` / `Type.sym` 记录实例与
class/struct 区别（诊断里 `Box<int>` 由 `type_brief` 显示）；`ImplGen.type_seg` 交给两个
后端拼 impl 方法/vtbl 名；`as` 包装保持可读的 `X_as_I` 但改成 internal。

**class / struct / public 的边界**（2026-12-14 定）：`struct` 是完全的 C struct（布局/按值传递
与 C 相同，可作 `extern "C"` 参数，名字不修饰）；不能有方法（类内和 `S::method` 都报错）、
不能 `impl` 接口、不能泛型（`struct S<T>` 报错）、不能声明在 namespace 里、不当 namespace 用；
预留的类型关键字（i32/int/...）不能当类型名。`class` 是语言内部用的，内部名带 namespace 路径
（顶层 `$<名字>`，namespace 里 `$ns$<名字>`），
方法/impl/as/泛型实例默认 internal 链接，
类成员没有 public/private，`@[public] class` 直接报错。`@[public]` 函数对外可见（和 extern 一样是入口），
符号用 `$` 方案；`extern "C"` 保持原名。泛型类实例在诊断里显示成 `class Box<int>`（`type_brief`）。
`extern "C"` 的签名里按值使用 class/接口会报错（只能 struct/内建；要传就用 `ref`）。
**struct 按值传参/返回在所有函数里都用 C ABI**（不只 extern "C"）；class/interface 仍走 LLVM 聚合。
struct 字段只能是 C 可见值类型（内建/struct/数组/指针/函数指针）；class/interface 按值不能做字段，
指针可以。class/struct/interface 声明本身不能写 public/private。
class/interface 类型名已经按 namespace 修饰（`ns::C` → 内部 `$ns$C`，跨包 `mathlib::Vec`）；
struct 保持全局原名，被导入的包里可以定义 struct（通过 `import_ns`）。

**参数限定符（2026-12-17，破坏性语法变更）**：所有函数参数（包括方法接收者 `this`）都必须
显式写 `const` 或 `var`：`func f(const a: int, var b: int)`。`const` 修饰参数绑定本身，
`ref const T` 仍修饰指向的数据；`var` 是可变绑定。`const this: ref C` 只禁止重绑 `this`，
还可以改 `this.field`；只读接收者写 `const this: ref const C`。参数限定符不改变函数类型/ABI；
旧的无前缀参数语法直接报错。`:=` 从右值推断类型时会去掉顶层 const 绑定（`x := const_param`
得到可变局部），`const x := expr` 才得到只读局部。
一次性迁移：`python tools/migrate_param_qualifiers.py <目录>`（默认给所有参数补 `const`，
然后根据编译器的“cannot assign to a const value”把少数参数改成 `var`；`readonly`/`pure`
函数的指针参数还要改成递归 `ref const`）。`tools/cbindgen.py` 已改为默认生成 `const` 参数。参数语法的
正向回归在 `tests/params`（`var` 绑定和 `const p: ref T` 仍可写目标）。

**`@[...]` 声明属性（2026-12-17）**：原先写在声明前的 `public/private/pure/readonly/inline`
前缀已迁移为属性；可多组叠写或逗号合写：
`@[public]`、`@[readonly]`、`@[inline]`、`@[readonly, inline]`。
`@` 不是 C 预处理指令，所以仍可由 `clang -E` 预处理。类/接口/impl 方法可用相应属性
（类成员不允许 public/private；interface/impl 不允许 inline）；旧前缀会被拒绝。
迁移脚本 `tools/migrate_prefix_attrs.py` 已一次性转换 `D:\_project` 下的 `.clsp`。
默认输出名改为输入目录的末级名字（不再用 package 名）；package 声明仍必须同文件
一致，但 package 名不强制等于目录名。

**`readonly` / `pure` / `inline`（2026-12-17 分档）**：

- `readonly` 是 A 档（弱纯/readonly）：只读深层 const 指针，无对外可见写入，LLVM
  `memory(read)`。`pure` 是 B 档（值纯/readnone）：类型递归无指针，无外部内存访问，
  LLVM `memory(none)`。`inline` 是独立提示，发 `alwaysinline`；可与两档组合。
- 语法：`@[readonly] func f(const ...)`, `@[pure] func f(const ...)`,
  `@[readonly, inline] func`, `@[pure, inline] func`；同样用于泛型函数和
  `declare`/`extern "C"`。所有参数（含 `this`）
  必须是 `const`。方法/接口方法的 `this` 是指针，所以 `pure` 方法不存在；方法和接口方法
  可以写 `readonly`。纯接口方法会被解析器直接拒绝。
- 档位规则：
  - **A1**：`readonly`/`pure` 的栈局部绑定允许 `var` 并赋值，但地址被取（`ref(x)`、方法
    接收者等）或数组退化为指针传入调用即视为逃逸，必须改成 `const`；参数始终 `const` 且
    不能写。非 `constexpr` 的全局/静态变量不可访问。
  - **A2**：`readonly` 的所有指针类型必须递归 const：`ref const int`；嵌套指针每层都要
    `ref const`，聚合中的指针字段递归检查。接口值按不透明句柄处理（内部 `self`/`vt` 不检查），
    但接口方法必须标 `readonly` 且所有 `impl` 也 `readonly`。
  - **B1**：`pure` 的类型递归不含指针（`ref`、函数指针、接口、含指针字段的 class/struct 都
    不行）。`this` 是隐含指针，因此纯方法不可能存在。A3/B2 的 volatile/atomic/asm 目前语言
    没有，是空规则。
- 所有档位共同遵守 **P1/P2/P3**：
  - **P1 作用域**：只能访问参数和内部局部；全局变量只允许 `constexpr`，并在两档函数中
    折叠为字面量（`gen_expr`/`cir_expr` 对 `Local.is_constexpr` 直接发常量，不再 load 全局）。
  - **P2 调用闭合**：`readonly` 可调用 `readonly`/`pure`，`pure` 只能调用 `pure`；普通
    函数和函数指针调用拒绝。接口调用的方法档位不能低于调用者。
  - **P3 禁止去常转换**：显式 cast 不得丢弃任何指针层级的 const（`ref const T -> ref T`
    等拒绝）；普通数字/值 cast 不受影响。
- 检查是解析完成后的语法/绑定层检查，因此前向声明、递归、互相递归和泛型实例都能看到最终
  档位。A1 是保守的“地址是否被取/数组是否退化”规则，不做别名分析；P3 只看显式 cast，
  隐式转换仍只允许加 const。`@[pure] extern` 是信任声明。
- 两档在 `check_pure_signature()` / `check_pure_func()` 中检查；签名（参数/返回、递归
  指针/指针-free）在解析到函数/方法头后立即检查，所以 `pure` 方法、readonly 浅 const
  接收者这类错误不会被文件后面的无关语法错误抢先；本地声明、每个表达式类型和调用在整包
  解析后检查。`tests/purefunc`、`tests/purearray`、`tests/tiergeneric` 覆盖 `pure` 值函数、
  `readonly` 指针/方法/接口、栈局部 `var`、数组、递归和泛型；`tests/pureextern` 覆盖纯
  extern 声明/定义。
- 反例测试在 `tests/negative/`（21 条，见 `tests/run-negative.ps1`）：非 constexpr 全局、
  pure 调 readonly、readonly 输入深层非 const、pure 使用指针/方法、var 局部逃逸/数组退化、
  去常 cast、纯接口方法、泛型实例化指针、缺参数限定符、旧 C 风格声明、显式泛型实参等。
  测试断言编译失败、错误文案和错误行号，文本/API 两个后端都跑。

`std/ord.clsp` 的 `Ord` 接口和 int/long/double/char 四个 impl 已迁移为 `readonly`；
`tests/stdlib_test` 的 Point impl 同步迁移。`tests/tiergeneric` 新增
`@[readonly] func std_max<T>(...) where [T: Ord]`，验证 readonly 泛型约束能调用底层
readonly 比较方法。

**声明统一**：变量声明必须带 `var` / `const` / `constexpr`；裸 `name: T`、C 风格变量/函数/
方法/接口/impl 写法和 `const` 后置都已删除。`var` / `const` / `constexpr` / `readonly` / `pure` / `inline`
是关键字，不能当名字。
顶层 `const name: T` 真正按不可变处理。
函数内还可以写 `const name := expr`（从右值推断类型，结果只读）。

**数组与 const 属性**：数组按 C 语义处理——`const a: T[N]` 让元素只读，数组在指针位置
退化为首元素指针，不能整体赋值/拷贝；函数参数可写 `const p: ref T` /
`const p: ref const T`（参数绑定本身也必须写 `const`/`var`），也接受
C 风格数组参数，C ABI 与
`T *` / `const T *` 相同。类型属性 `ref const T` 表示指向只读数据；指针隐式转换只允许
给第一层指向数据加 const，去掉 const 或更深层 const 形状不一致时要显式强转。
`tests/cabi` 已加入数组字段结构体和 `ref const int` 参数的 C ABI 回归。

**数组别名与指针到数组**（2026-12-15）：

- `alias Row = int[3];` 给数组类型起别名；`ref Row` 是指向 `int[3]` 的指针。
- 函数参数接受 C 风格数组声明：`f(rows: int[][3], n: int)` 中 `rows` 退化为指向
  `int[3]` 的指针；最外层维度可空或任意常量，后续维度必须定长。
- `tests/ptrarray` 覆盖 C 侧 `int (rows)[][3]` 与 clasp 侧双向调用、别名 `Row`、
  `ref Row` 变量以及 `p[i][j]` 行访问。现有的 `ref char[4]` 仍表示 4 个指针的数组。

**新增标准库**（2026-12-15）：`std/string.clsp`（`String`：NUL 结尾字节串，
无 UTF-8 语义）、`std/option.clsp`（`Option<T>`，零初始化为 none）、
`std/result.clsp`（`Result<T,E>`，class tag，非 C ABI）。对应测试
`tests/string`、`tests/option`、`tests/result`。

**TUI 基础层**（2026-12-17）：已按 core/backend 拆文件：
`std/tui_core.clsp`（Cell/Screen、行级 diff `render_to`/`flush`、16 色 ANSI
前景/背景 attr），`std/tui_win32.clsp`（Win32 console+ANSI 后端），
`std/tui_posix.clsp` + `std/tui_posix.c`（termios/原始输入，已用 Zig 交叉编译检查，
未在 Linux 实机跑过）。`std/tui.clsp` 只是 `#ifdef _WIN32` 的 umbrella；
`tests/tui` 验证只重画变化行和颜色 SGR。Easedit 的 Lua 层新增
`ease.set_highlighter` + `ease.highlight`，自带 `plugins/clasp_highlight.lua`
做词法级关键字着色（不是 LSP、不分析语法）。

**Easedit 目录浏览/文档历史**（2026-12-17）：Editor 内建目录列表（Win32
`GetFileAttributesA`/`FindFirstFileA`/`FindNextFileA`；子目录以 `/` 结尾，首行 `../`），
`:open`/`:e`/`:edit`（`!` 强制）打开文件或目录，`Enter` 进入光标条目，
`:back`/`:back!` 与普通模式 `q` 用 `Vec<PathEntry>` 后退栈返回上一个路径；目录视图
禁止插入/保存，`:open`/`:back` 默认保护未保存改动。文档历史只有后退栈，暂无 `:next`；
目录枚举当前仅 Windows。Easedit 测试扩到 20/20（文本和 API），新增
`directory_open_edit`、`open_back_command` 和 `open_q_key_back`。

**Easedit 行选择模式**（2026-12-17）：普通模式 `v`/`V` 进入 `MODE_VISUAL`，
`j/k` + `Ctrl-D/U`/页键调整以当前行为锚点的整行选区；`y` 复制到行内 linewise
yank，`d` 复制后删除，`Delete` 只删除，均只占一个撤销步；选区用 ANSI 蓝底显示
（`TUI_COLOR_BLUE` 背景），`Esc`/`v` 取消，`:` 放弃选区进入命令模式。
整块移动 `h`（下）/ `l`（上）已实现（选区跟随，边界提示），
`tests/run.ps1` 新增 `visual_cut`、`visual_yank_paste`、`visual_move_down`、`visual_move_up`。

**Easedit 命令语言**（2026-12-17）：`execute_command()` 按引号外的 `&&` 切段并依次
执行，段失败就停止（在消息后追加 stopped 提示）；引号支持 `"..."` / `'...'` 包住带
空格路径（无转义）；`--force` 是引号外独立 token，可替代 `!` 用于 `:q`、`:open`、
`:back`（旧 `!` 形式继续支持）。`execute_segment` 返回成功/失败供链判断。
`tests/run.ps1` 新增 `command_chain_ok`、`command_chain_stop`、`command_quotes`、
`command_force`；Easedit 测试 20/20（文本和 API）。

**ABI 验证项目**：`D:\_project\clasp_abi_check`（`run.ps1`）把 clasp 程序 + C 桩编在一起，
跑两个后端，既比对 C ABI 行为（8 种结构体大小、sret、反向调用、回调），也检查生成的 `.ll`
符号名。它发现并已修复一处：API 后端之前把所有函数都建成 ExternalLinkage，非 public 的
`helper` 被导出；现在 `emit_program_api` 在 lowering 后按文本后端同一规则改成 InternalLinkage。

**miniaudio 播放器（真实 C ABI 用例）**：`third_party/miniaudio` 是 miniaudio 0.11.26 +
stb_vorbis；`std/miniaudio.clsp` 通过 `examples/player` 播放文件，并把
`ClaspMaOptions` 结构体按值穿过 C ABI。构建：`pwsh examples\player\build.ps1`
（`-Backend api` 可切 API 后端）。miniaudio 自己解码 WAV / FLAC / MP3 / Ogg Vorbis，
不需要 FFmpeg。两个后端都已实测：播放 0.25 秒 WAV、音量 0，正常返回。

**泛型 + C ABI 的回归项目**：`D:\_project\clasp_generic_check`（`run.ps1`）。它把泛型 `id<T>` /
`Box<T>` / `Duo<A,B>` / namespace 里的泛型类与函数、约束、回调/函数指针、反向调用和
1/2/3/4/8/12/16/24 字节的 struct 编在一起，既比对运行结果，也检查 IR 里的实例签名：
C struct 实例走 C ABI（整数/sret），class 实例保持 LLVM 聚合 ABI。

之前遗留的「资源类」机制（`~Name();` 标记 + `move()`）已经**删除**：这不是设计里要的东西，
clasp 和 C 一样没有构造函数/析构函数，所有结构体都是字节拷贝；`~Name()`/`move()` 现在会给出
明确报错，`tests/dtor`、`tests/move` 也随语义一起删除。

**C ABI 两个后端都已完成**：`extern "C"` 的结构体参数/返回值按 MS x64 规则降级（1/2/4/8 字节 → 整数寄存器，其余 → 指针/sret）。`tests/abi2` 覆盖 1/2/3/8/12/16/24 字节 × 两个方向 × 回调。
文本后端在 `05_gen.cpp` 的 `abi_c_by_ref` / `abi_c_type` + `gen_call`；API 后端在 `07_api.cpp` 的
`api_abi_by_ref` / `api_abi_type` + `CI_CALL` 的 lowering。

## 八、下一步建议

1. package/import（借 Odin 语义，不抄源码）已完成：所有顶层声明进包命名空间、声明名
   与目录名解耦、嵌套 import、依赖去重、显式路径与 alias、文件级绑定、函数/全局量的
   `@[public]` 跨包访问检查。尚未做：类型/别名/枚举的 visibility、`using import`、
   包级初始化顺序；这些是可选项，不是当前 import 正确性的前提。
2. 真正开窗口跑一次 raylib（画一帧）；`work/rlprobe`、`work/rluse` 已经验过不需要窗口的那些函数
   和自动生成的整套声明。
3. `cbindgen.py` 还没处理 `#define` 常量（`PI`、`DEG2RAD` 这类），以及结构体里的位域/匿名联合。
4. 泛型的下一步：显式类型实参（`max<int>(...)`）、值模板参数（编译期整数 `N`）、特化；
   泛型函数签名里支持 `Vec<T>`（目前签名模式里不能实例化未定的 T）。
   `std/vec.clsp` 已经改成泛型 `Vec<T>`（方法风格）；`std/sort.clsp` 加了
   `sort<T>` / `bsearch<T>`（`where [T: Ord]`，`std/ord.clsp` 给 int/long/double/char
   做了 impl）；`std/map.clsp` 还是类型擦除版，下一步才是 `Map<K, V>` + `Hash`/`Eq` 约束。
5. **每次改动都要保证两个后端仍然 74/74 正向 + 21/21 负向**：

   ```powershell
   make; pwsh tests\run.ps1              # 文本后端正向
   pwsh tests\run-negative.ps1 -Backend text # 文本后端负向诊断
   cmake --build work/api-build/build-clang
   pwsh tools\cir-status.ps1 -Run        # API 后端(编译+运行+输出)
   pwsh tests\run-negative.ps1 -Backend api  # API 后端负向诊断
   ```
