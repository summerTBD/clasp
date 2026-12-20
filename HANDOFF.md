# clasp — 交接文档（新会话开头读这个）

> 目的：把当前状态压缩成一页，新会话不需要读完整历史。
> 最后更新：**唯一的 CIR + LLVM API 后端：80/80 正向 + 45/45 负向诊断；C-diff 49/49；MLIR 80/80**。
>
> 文档地图：[README.md](README.md) 介绍与构建 · [SYNTAX.md](SYNTAX.md) 语言参考（权威）·
> [PHILOSOPHY.md](PHILOSOPHY.md) 为什么这么设计 · [DESIGN-LESSONS.md](DESIGN-LESSONS.md) 砍掉了什么、为什么。
> 相关项目/示例标注：[PROJECTS.md](PROJECTS.md)（Snake = C ABI/raylib 检查）。
> 本文件只管**当前状态和下一步**。

## 一、项目是什么

自写前端编译器，经 CIR + LLVM C++ API 构造 Module，打印 **LLVM IR 文本**，由 clang 汇编链接。**不产生 .c 文件**。

- 工作目录：`D:\_project\ClaspLanguage\clasp`
- 语言：C++20，单翻译单元（`src/claspc.cpp` 依次 `#include` 各片段）
- 已定语法见下方「语言速查」
- 设计理念：`PHILOSOPHY.md`；判据：`DESIGN-LESSONS.md`

## 二、当前状态（重要）

| 部分 | 状态 |
| --- | --- |
| **统一后端 `clasp.exe`** | ✅ **CIR + LLVM C++ API：80/80 正向 + 45/45 负向；C-diff 49/49；MLIR 80/80** |
| 已退休文本后端 | `05_gen.cpp` 归档在 `work/legacy/`，不再参与编译；共享 IO 拆到 `04_io.cpp` |
| 示例 `examples/` | counter / hello / hello_pkg / iface / modules / shapes / wc —— 全部能编能跑（`pwsh demo.ps1`）；`editor` 是交互式 TUI，demo 跳过；旧的 move / resource / snake 已删除 |
| 真实项目 | `D:\_project\snake\clasp`（raylib 贪吃蛇）—— **C ABI（raylib）检查**；详见 PROJECTS.md |
| 新测试项目 | `D:\_project\jsonq`（JSON 校验/查询，24/24）、`D:\_project\linediff`（行级 diff/patch，4/4）、`D:\_project\wordfreq`（过滤回调词频，6/6） |

### 构建

```powershell
cd D:\_project\ClaspLanguage\clasp; make
# 等价于 pwsh tools\build.ps1：CMake/Ninja + vcpkg LLVM/MLIR，产物 clasp.exe
```

### 工具

| 工具 | 用途 |
| --- | --- |
| `tools/cir-status.ps1` | **API 后端每个测试的失败原因**（`-Group` 聚合，`-Only x,y` 只看几个）|
| `tools/cir-status.ps1 -Run` | 编译 + 运行，和 `expect.txt` 比输出（**这才是"通过"**）|
| `tests/run-negative.ps1` | 负向诊断测试：`tests/negative/*` 必须编译失败，并匹配 `expect.txt` 文案和 `expect.line` 行号；跑统一 `clasp.exe` |
| `tools/check-all.ps1` | 一键构建 + tests/negative/CIR API/C-diff/MLIR POC/MLIR 80 全量回归 |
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
- 编译器现在只构建这一条 `CLASP_API` 路径（独立文本 codegen 已归档）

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
目标数据集中在 `src/03_ast.cpp` 的 `TargetAbi g_target_table`，不再用宿主 `sizeof`。
`--target x86_64-pc-windows-msvc`（或 `--target windows-x64`）可选；目前只实现这一个
目标，C struct ABI lowering 仍是 MS x64 专用。`c_bool` 是真正的 TY_I8 bool
（0/1 归一化，文本/API 两端都处理了与 4 字节 `bool` 互转）；`c_char` 的符号性按目标。
没有 `c_void`/`c_void_p`/`c_longdouble`：指针仍写 `ref void`，long double 尚不支持。
`tests/ctypes` 用真 C 桩检查了 C struct 布局、c_long/c_size_t/c_bool/float 的按值 ABI；
`tests/run.ps1` 的正向数变为 75。`tools/cbindgen.py` 的 BASE 映射已改为输出 c_*。

**Unicode / `rune`（2026-12-17）**：`rune` 是新的独立 `TY_RUNE` 类型（4 字节，u32 布局，
不是 `uint32` 别名）；`char` 仍是 1 字节 C/ASCII 字符，`byte` 仍是 `uint8` 的原始字节。
`'\u{HEX}'` 是 rune 字面量（字面量校验 scalar，排除 surrogate/超过 U+10FFFF）；普通
`'a'` 仍是 char，非 ASCII 的 `'你'` 会报错提示改用 UTF-8 string/rune literal。与
char/byte/uint32 不可隐式转换；显式 `(uint32)r` 可读，`(rune)uint32` 是不校验的 cast。
`rune` 不是 C ABI 类型：按值出现在 `extern "C"` 或 `struct` 字段会被拒绝；跨 C 边界转
`c_uint`/`uint32`。`class Utf8Step`（不能用 struct，因为 struct 是 C struct）和
`std/utf8.clsp` 提供 `utf8_next`/`utf8_encode`/`utf8_count`/`utf8_validate`/
`utf8_is_scalar`；显式字节长度、NUL 不是终止符、非法序列 `valid=false,bytes=1`。
新增 `tests/rune` 和 6 个 rune/字符边界负向测试。

**volatile / atomic（2026-12-17）**：

- `volatile` 类型限定符支持 `volatile T`、`ref volatile T`、`ref const volatile T`；
  Type.is_volatile 经 ND_VAR/ND_MEMBER/ND_INDEX/ND_DEREF 传播，文本后端发
  `load volatile` / `store volatile`（结构体赋值发 volatile memcpy），API 后端在
  LLVM lower 时给 CI_LOAD/CI_STORE/CI_LOADP/CI_STOREP 和 memcpy 设置 volatile；布局、
  type size/align 和 C ABI 不变。指针只允许加 volatile，不能隐式丢；`volatile` 可通过
  真实 C 桩 `tests/volatile/stub.c`（`const volatile int *` / `volatile int *`）验证。
  `@[pure]`/`@[readonly]` 拒绝任何 volatile 类型（`type_has_volatile`），因为 volatile
  访问是副作用。
- 显式原子内建函数：`atomic_load`、`atomic_store`、`atomic_fetch_add`、
  `atomic_exchange`、`atomic_compare_exchange`（按值 expected，返回 bool，不回写旧值）。
  支持非 bool 整数；`std/atomic.clsp` 提供 ATOMIC_RELAXED/ACQUIRE/RELEASE/ACQ_REL/
  SEQ_CST 常量（CONSUME 暂不支持）；内存序必须是常量表达式并逐操作校验。文本后端发
  LLVM `load atomic`/`store atomic`/`atomicrmw`/`cmpxchg`；API 后端新增
  CI_ATOMIC_LOAD/STORE/RMW/CAS 并 lower 到 LLVM atomic 指令。它不是 C `_Atomic T`，
  不改变普通 int/long 的 C ABI；目前不支持指针/rune/浮点原子、volatile+atomic。
  新增 `tests/atomic`、`tests/volatile` 和 7 个 atomic/volatile 负向测试；
  当前文本和 API 各 80 正向 + 45 负向。

**union / pack / align（2026-12-17）**：

- 新增 `TY_STRUCT.is_union`；`union U { ... };` 字段 offset 全 0，size 最大、align 最大，
  不能有方法/泛型/namespace，暂无匿名 union；union 可以作为 struct 或 class 字段，
  按值传参/返回走 `is_c_struct` 的 MS x64 大小分类。文本和 API 后端对 union 以及
  `@[pack(N)]`/`@[packed]`/`@[align(N)]` 的 struct 使用“对齐整数载体 + 剩余字节”的
  LLVM 类型；成员访问按实际 Field.offset 做 `getelementptr i8`，不再用 LLVM 自然
  struct 字段索引，避免 packed/union 字段被 LLVM 自动插入错误 padding。
- 记录属性 `@[pack(N)]`、`@[packed]`、`@[align(N)]`（N 为 2 的幂，align 1..16）；
  pack 将字段 align 上限截到 N，align 提升最终记录 align/size；仅顶层 struct/union，
  不支持 class、字段级 align 或直接解析 `#pragma pack` 源码。`tools/cbindgen.py`
  已更新：AST 的 RecordDecl tag 区分 named union；用 extra
  `-Xclang -fdump-record-layouts-complete` 读取真实 align，给 PackedAttr/MaxFieldAlignmentAttr/
  AlignedAttr 记录发 `@[packed]`/`@[pack(N)]`/`@[align(N)]`。`std/raylib_gen.clsp` 已用新
  cbindgen 重新生成（raylib 的 36 records/21 enums/14 aliases/581 functions，改为 c_* 类型）。
  cbindgen 也补了非 typedef 的普通 `struct`/`union` flush；`D:\_project\snake\clasp`
  已把旧的顶层/局部声明迁到当前语法并重编 snake.exe（文本和 API 都能编译，未运行游戏）。
  同时修复了文本后端 `if (c_bool)` 条件没有提升到 i32 的问题（`tests/boolsem` 增加回归）。
- `tests/union`（含真 C 桩按值 union 传参/返回）、`tests/packalign`（含 packed `P`
  和 pack(4) `Q` 的真 C `#pragma pack` 桩）以及 4 个负向测试。
  当前文本和 API 各 80 正向 + 45 负向。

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

**泛型定义时预检（2026-12-17）**：`parse_top` 之后、`validate_pure_functions` 之前调用
`precheck_generics()`。每个泛型定义（函数和 class）都用占位类型（`is_tparam`，size/align=1，
符号名 `$tparam$...`）调用原来的实例化器试跑一遍；`g_generic_precheck` 开关允许
`Box<T>` 这种未定类型实例化并跳过 `impl` 约束检查。约束方法（如 `a.cmp(b)`）由
`find_constrained_method` 从接口签名 `Self -> T` 合成符号 `Func`，所以泛型体里的方法调用
也能在定义时检查。随后对新生成的函数调用 `check_pure_func`，再恢复 `g_funcs`、`g_classes`、
`g_generic_insts`、`g_generic_finsts`、`g_statics`、`g_strlits`、`g_tbinds` 和解析状态，
预检产物不会进代码生成。定义处已能报：未知名字/函数、参数或返回类型错误、缺少 return 路径、
泛型类方法体错误、泛型纯度签名错误；与具体 T 有关的 `impl` 约束仍在实例化时查。
新增反例：`bad_generic_definition_undefined`、`bad_generic_definition_return`、
`bad_generic_class_unchecked`、`bad_generic_pure_pointer`；正向 74 个全部通过。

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
类成员没有 public/private；`@[public] class`/`struct`/`interface`/泛型类/alias/enum
表示 import 方可引用该类型。`@[public]` 函数对外可见（和 extern 一样是入口），
符号用 `$` 方案；`extern "C"` 保持原名。泛型类实例在诊断里显示成 `class Box<int>`（`type_brief`）。
`extern "C"` 的签名里按值使用 class/接口会报错（只能 struct/内建；要传就用 `ref`）。
**struct 按值传参/返回在所有函数里都用 C ABI**（不只 extern "C"）；class/interface 仍走 LLVM 聚合。
struct 字段只能是 C 可见值类型（内建/struct/数组/指针/函数指针）；class/interface 按值不能做字段，
指针可以。类型本身默认包内可见，必须 `@[public]` 才能被 import 方引用；
类型的成员没有单独可见性。`find_class`/`find_alias`/`find_generic`/enum owner 解析
都会做跨包可见性检查；对应负向测试是 `bad_import_private_class`、
`bad_import_private_alias`、`bad_import_private_enum`。
class/interface 类型名已经按 namespace 修饰（`ns::C` → 内部 `$ns$C`，跨包 `mathlib::Vec`）；
struct 在根包保持原名，在 import 包里同样带包前缀（`mathlib$Pair`）。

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
- 反例测试在 `tests/negative/`（45 条，见 `tests/run-negative.ps1`）：非 constexpr 全局、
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

**Unicode 显示宽度**（2026-12-17）：新增生成的 `std/unicode_width.clsp`
（Python `unicodedata` 15.0.0；Mn/Me/Cf=0，East Asian W/F=2，其余=1）。
`tui_core.Screen.put_n` 改为用 `std/utf8.utf8_next` 解码，width=0 的组合/格式字符
追加到前一个 base cell（width=2 仍保留 continuation cell）；无效 UTF-8 用 `?` 占 1 格。
Easedit `TextBuf.char_width` 改用 `utf8_next + unicode_width`，`render_text` 把 base
后的 width=0 字符合进同一个绘制簇，避免单独调用覆盖 base；`tests/tui` 新增
`→`(1) `😀`(2) `e`+combining(1) 的宽度断言。

**Grapheme cluster（2026-12-17）**：新增 `std/grapheme.clsp` +
`std/unicode_grapheme_data.clsp`（从 Unicode 15.0 UCD 生成：`Grapheme_Cluster_Break`、
`Extended_Pictographic`）；实现 UAX #29 的 GB3..GB13（含 emoji ZWJ、regional-
indicator 配对、keycap、组合字符、Hangul jamo；Unicode 15.0 无 GB9c/Indic conjunct）。
`grapheme_next/prev/count/width` 按字节位置工作；`grapheme_width` 处理 W/F、
VS16、keycap 和 ZWJ cluster 的宽度。TUI `Screen.put_n` 改为按整簇写入（`Cell.bytes`
扩到 64 字节，超长 cluster 用 `?` 保底）；Easedit `TextBuf.next_pos/prev_pos` 改为
cluster 边界，新增 `cluster_width`，`render_text` 按整簇绘制，左右移动/退格/删除/x/X
都按 grapheme。`tests/grapheme` 新增 9 类 cluster 断言；另外用 work 下生成的
`work/grapheme_ucd` 对 Unicode 官方 `GraphemeBreakTest.txt` 602/602 用例跑过（未加入
常驻测试）；Easedit 新增 `grapheme_delete`/`grapheme_move_insert`/
`grapheme_family_delete`，测试 28/28。

**Easedit 目录浏览/文档历史**（2026-12-17）：Editor 内建目录列表（Win32
`GetFileAttributesA`/`FindFirstFileA`/`FindNextFileA`；子目录以 `/` 结尾，首行 `../`），
`:open`/`:e`/`:edit`（`!` 强制）打开文件或目录，`Enter` 进入光标条目，
`:back`/`:back!` 与普通模式 `q` 用 `Vec<PathEntry>` 后退栈返回上一个路径；目录视图
禁止插入/保存，`:open`/`:back` 默认保护未保存改动。文档历史只有后退栈，暂无 `:next`；
目录枚举当前仅 Windows。Easedit 测试扩到 28/28（文本和 API），新增
`directory_open_edit`、`open_back_command` 和 `open_q_key_back`。

**Easedit 行选择模式**（2026-12-17）：普通模式 `v`/`V` 进入 `MODE_VISUAL`，
`Ctrl-N/P` + `Ctrl-D/U`/页键调整以当前行为锚点的整行选区；`y` 复制到行内 linewise
yank，`d` 复制后删除，`Delete` 只删除，均只占一个撤销步；选区用 ANSI 蓝底显示
（`TUI_COLOR_BLUE` 背景），`Esc`/`v` 取消，`:` 放弃选区进入命令模式。
整块移动 `h`（下）/ `l`（上）已实现（选区跟随，边界提示），
`tests/run.ps1` 新增 `visual_cut`、`visual_yank_paste`、`visual_move_down`、`visual_move_up`。

**Easedit 命令语言**（2026-12-17）：`execute_command()` 按引号外的 `&&` 切段并依次
执行，段失败就停止（在消息后追加 stopped 提示）；引号支持 `"..."` / `'...'` 包住带
空格路径（无转义）；`--force` 是引号外独立 token，可替代 `!` 用于 `:q`、`:open`、
`:back`（旧 `!` 形式继续支持）。`execute_segment` 返回成功/失败供链判断。
`tests/run.ps1` 新增 `command_chain_ok`、`command_chain_stop`、`command_quotes`、
`command_force`；Easedit 测试 28/28（文本和 API）。

**Easedit 命令补全（2026-12-17）**：内核 `Editor` 增加 `cmd_matches: Vec<CmdMatch>` /
`cmd_sel`；规范内置命令表只暴露 5 个名字：`w`、`wq`、`open`、`back`、`q`，
`--force` / `!` 变体和 `open` 的 `e`/`edit` 别名仍可输入但不单列。`cmd_fuzzy_score`
做大小写不敏感子序列匹配，按首字符位置、连续命中、边界和名称长度打分；匹配命令名和
描述。命令模式 `Up/Down` 选择、`Tab` 接受并加空格、未完成的命令名按 Enter 先补全，
精确名称或带参数后 Enter 执行；状态行上方最多 8 行候选（高亮选中项）。Lua
`ease.command(name, fn, description?)` 第三个参数可选，C 宿主保存命令/描述供内核枚举；
`tests/run.ps1` 新增 `lua_command_completion`，Easedit 测试 28/28。

**Easedit 默认移动与命令历史（2026-12-17）**：普通/目录模式增加 `Ctrl-N/P/F/B`
（下/上/右/左），方向键仍可用；`h/j/k/l` 保留为兼容别名（新增 `hjkl_aliases` 回归）。
行选择模式用 `Ctrl-N/P` 或 `j/k` 扩缩选区，`Ctrl-B/F` 或 `h/l` 整块上/下移。命令模式增加
会话内 `cmd_hist: Vec<String>`，`Up/Down` 与 `Ctrl-P/N` 取上/下一条历史，保留当前
草稿；`PgUp/PgDn` 改用于在补全候选中选择，`Tab` 接受候选。新增 `ctrl_fb`、`ctrl_n`、
`command_history_ctrl` 回归；Easedit 测试 28/28（文本和 API）。

**Windows Ctrl+C / F11 终端修复（2026-12-17）**：
`tui_win32` 的 Terminal 保存/恢复 stdin 控制台 mode，并在运行期间清掉
`ENABLE_PROCESSED_INPUT`，Ctrl+C 现在作为普通键交给编辑器（插入模式等同 Esc），不会
误杀进程。

用户截图的实际触发是 **Windows Terminal F11 全屏**。F11 先把终端改为 158x46，Easedit
下一次 render 的 `Screen.resize` 调用 `Screen.init`；原实现用 `Vec.push(blank)` 循环
填充新 `Cell[7268]`，大聚合体的按值临时量随循环累积栈帧，触发 0xC00000FD stack
overflow，`defer ed.shutdown()` 来不及跑，备用屏幕停留并混入 PowerShell 提示符。修复：
`Vec.init_filled(n, x)` 在向量内部一次填入并设长度，`Screen.init` 改用它；新增
`TUI_KEY_RESIZE = -11`，Win32 `read_key` 用 `_kbhit` + `Sleep(15)` 轮询窗口尺寸并返回
resize 事件，Easedit `run` 收到后直接进入下一轮 render（不再等按键）。已在 PowerShell 7 + Windows Terminal 实测 F11 进入/退出全屏都立即重排、再 `q` 正常恢复终端；
`tests/tui` 增加 46x158 / 30x120 resize 回归。

**编译器 alloca 根因修复（2026-12-17）**：`src/05_gen.cpp` 文本后端曾在 `gen_call` /
`lower_c_struct_arg` 的调用点就地 emit 临时聚合 `alloca`（如大结构体按值参数的副本、
结构体返回槽）。这些 `alloca` 若在循环里执行，每次迭代都移动栈指针；生成 IR 里可以看到
`L1: %t9 = alloca %Big`。现改为：`emit_func` 把函数体先写临时文件，输出时把 body 中
所有 `= alloca` 行提升到 entry（其余指令顺序不变）；API 后端原本用 `alloc_at_entry`。
新增 `tests/vec` 回归：15000 次 `Vec<Big>.push`，覆盖原来约 1.2 MB 栈溢出的路径。文本
80/80、API 80/80、负向各 45/45、C ABI check PASS；Easedit 双后端各 28/28。

**CIR 前置校验（2026-12-17）**：`08_cir.cpp` 新增 `cir_verify_program()`，在 API
后端降级前检查：函数有入口、块标签唯一/非空、非 dead 块有终结符、终结符目标存在、
slot id 合法且参数有 slot、SSA 值定义唯一且使用前已定义（含负 id 的槽地址）、
load/store 槽存在、call 参数个数、GEP/字符串/函数地址字段合法、alloca 类型合法。
`07_api.cpp` 在 `llvm::verifyModule` 后再检查一个语言级不变量：非入口块不允许静态
`AllocaInst`（当前语言没有动态 alloca，CIR 的槽由 `alloc_at_entry` 统一分配）。
CIR 结构错误因此会在降级前直接报错。API 80/80、负向 45/45、Easedit API 28/28。

**CIR 类型级校验（2026-12-18）**：同一 verifier 增加 `CirVal.ty` 规则：每个使用值
的类型必须与定义兼容（相同、同宽整数、`rune`/i32、指针互转，以及 CIR 的聚合值与
指向它的指针之间的兼容视图）；检查 load/store 的槽类型、LOADP/STOREP 地址、
原子 load/store/rmw/cas 的值与地址、binop/cmp/not 操作数、cast 种类与宽度、
call/icall 的实参和返回类型、字符串字节指针、memcpy/memset 大小非负、GEP 结果
为指针且字段号不越界、分支条件为整数、return 值匹配函数返回类型。指针互转在 builder
中改成返回目标视图 `CirVal{v.id, to}`，因此 LOADP/STOREP/原子操作现在也校验
pointee 类型。另在 CIR 层计算 CFG 可达性与支配矩阵，要求每个正 id 值的定义支配
所有使用（LLVM `verifyModule` 仍做最终类型/支配兜底）。API 80/80、负向 45/45、
C ABI check PASS；Easedit 双后端各 28/28。

**API 64 位原子对齐修复（2026-12-18）**：BongoCat `input_state` 移植暴露：API 后端
`CI_ATOMIC_LOAD` / `CI_ATOMIC_STORE` 用 `CreateLoad`/`CreateStore` 的无对齐重载，
生成的 `load/store atomic i64` 只有 `align 4`；Windows MSVC 下 clang 因而调用
`__atomic_load/__atomic_store` 链接失败。文本后端一直用 `t->align` 显式对齐，正常。
现在 API 也改用 `CreateAlignedLoad/CreateAlignedStore(..., MaybeAlign(t->align))`。
`tests/atomic` 增加 long atomic load/store 回归；API 80/80 仍通过，BongoCat
`clasp_port/input_state` 文本/API 各 622 条断言通过。

**CIR 位置锚点（2026-12-18，SIR/MLIR 迁移第一步）**：`Node` 增加源文件指针（`file`），
`CirInstr` 增加稳定 `id`、`loc_file`、`loc_line`；`CirFunc` 增加 `file/line/nextinstr`。
`cir_emit` 为每条指令分配每个函数内唯一 id，`cir_expr/cir_addr/cir_stmt` 用
`CirLocGuard` 维护当前 AST 节点位置（递归子表达式返回后恢复父节点）。`CLASP_DUMP_CIR`
输出中每条指令前有 `; @cir #id file:line`；CIR verifier 诊断会附
`in CIR instruction #id at file:line`。列号暂未加入（Token 目前只有 line）。
这一层为后续 `CIR → MLIR/SIR` 的 Location 锚点和 LLVM 反向定位提供基础；MLIR 迁移
本身尚未开始。API 80/80、文本 80/80、负向 45/45 通过，dump 已人工确认锚点。

**LLVM 指令元数据锚点（2026-12-18，第二步）**：API 后端给 CIR 指令生成的 LLVM
指令附 `!clasp.cir` metadata：`["clasp.cir", cir_id, file, line]`。`alloc_at_entry`
创建入口 alloca 时也会附当前 CIR 锚点；每条 CIR 指令 lowering 后的新 LLVM 指令都会
被扫描并附锚点；终结指令沿用该块最后一个 CIR 锚点。`CLASP_DUMP_LLVM_ANCHORS=<file>`
会输出 `cir#id file:line function block opcode` 的反向映射（未带锚点的指令列为 `-`）。
以 wordfreq 为例：1279 条 tagged、214 条 untagged（主要是 slot alloca、参数 prologue
store、无 CIR 指令的空块分支）。这还不是 MLIR `Location`，也没有把 LLVM verifier
error 自动改写为 CIR 错误；它是 SIR 迁移前的反向查表基础。API 80/80 通过；文本未改。

**MLIR 工具链补齐（2026-12-18）**：用 vcpkg (`E:\Dev_Evens\_vcpkg`) 安装了
`llvm[core,mlir,target-x86]:x64-windows-release`，解析版本为 **23.1.8**。安装树在
`E:\Dev_Evens\_vcpkg\installed\x64-windows-release`；MLIR 头文件/库、`MLIRConfig.cmake`、
`share\llvm\LLVMConfig.cmake` 都在；工具在 `tools\llvm\`：`mlir-opt.exe`、
`mlir-translate.exe`。两个工具 `--version` 均为 23.1.8，`mlir-opt --verify-each` 和
`mlir-translate --mlir-to-llvmir` 冒烟通过（translate 用 LLVM dialect 输入）。
注意它比当前 API 后端用的独立 LLVM 23.1.7 新一个小版本；下一步接 MLIR 时 API 编译器
要改用 vcpkg 的 23.1.8 LLVM。vcpkg 用 `x64-windows-release` triplet（默认 x64-windows
会同时构建 Debug+Release）；已清理 buildtrees/包暂存，保留安装树和 binary cache。

同一轮审计旧项目：`D:\_project\snake` 的 `main` 帧循环里调用 `rgb()`（返回
`Color` C struct）以及 `ClearBackground`/`DrawRectangle`/`DrawText` 的 `Color` 按值
参数，旧文本后端会在 main 的循环内留下 8 个 `alloca %Color`（32 字节/帧）；
`Snake.draw` 的 for 循环也每条蛇身每帧 2 个 `Color` alloca（8 字节/身/帧）。这不是
“没事”，只是栈 1 MB 要跑几分钟才满（60 FPS 下初始约 5 分钟，蛇变长更快）。已用修好的
编译器重编 `D:\_project\snake\snake.exe`，新 IR 的 main 8 个与 draw 4 个 `%Color`
alloca 全部在 `entry:`。
其他示例（counter/iface/shapes/editor/tui 等）只使用 class 或没有循环内的大 struct；
`clasp_abi_check` 的 S12/S16/S24 调用在顶层只执行一次。Easedit 已重编并同步 vendor。

**ABI 验证项目**：`D:\_project\ClaspLanguage\clasp_abi_check`（`run.ps1`）把 clasp 程序 + C 桩编在一起，
跑两个后端，既比对 C ABI 行为（8 种结构体大小、sret、反向调用、回调），也检查生成的 `.ll`
符号名。它发现并已修复一处：API 后端之前把所有函数都建成 ExternalLinkage，非 public 的
`helper` 被导出；现在 `emit_program_api` 在 lowering 后按文本后端同一规则改成 InternalLinkage。

**miniaudio 播放器（真实 C ABI 用例）**：`third_party/miniaudio` 是 miniaudio 0.11.26 +
stb_vorbis；`std/miniaudio.clsp` 通过 `examples/player` 播放文件，并把
`ClaspMaOptions` 结构体按值穿过 C ABI。构建：`pwsh examples\player\build.ps1`
（`-Backend api` 可切 API 后端）。miniaudio 自己解码 WAV / FLAC / MP3 / Ogg Vorbis，
不需要 FFmpeg。两个后端都已实测：播放 0.25 秒 WAV、音量 0，正常返回。

**泛型 + C ABI 的回归项目**：`D:\_project\ClaspLanguage\clasp_generic_check`（`run.ps1`）。它把泛型 `id<T>` /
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
   `@[public]` 跨包访问检查，以及 class/struct/interface/泛型类/alias/enum 的类型可见性。
   尚未做：`using import`、包级初始化顺序；这些是可选项，不是当前 import 正确性的前提。
   TargetAbi 表已建立（`--target x86_64-pc-windows-msvc`）；C struct ABI lowering 仍只有
   MS x64 行，其他目标等有实际需求时再加。
2. 真正开窗口跑一次 raylib（画一帧）；`work/rlprobe`、`work/rluse` 已经验过不需要窗口的那些函数
   和自动生成的整套声明。
3. `cbindgen.py` 还没处理 `#define` 常量（`PI`、`DEG2RAD` 这类），以及结构体里的位域、
   匿名 union、匿名 struct（具名 union 和 pack/align 已支持）。
4. 泛型定义时预检已做（`precheck_generics()`）；之后可谈显式类型实参（`max<int>(...)`）、
   值模板参数（编译期整数 `N`）、特化；
   泛型函数签名里支持 `Vec<T>`（目前签名模式里不能实例化未定的 T）。
   `std/vec.clsp` 已经改成泛型 `Vec<T>`（方法风格）；`std/sort.clsp` 加了
   `sort<T>` / `bsearch<T>`（`where [T: Ord]`，`std/ord.clsp` 给 int/long/double/char
   做了 impl）；`std/map.clsp` 还是类型擦除版，下一步才是 `Map<K, V>` + `Hash`/`Eq` 约束。
5. Unicode 已完成 rune/UTF-8、scalar width 和 UAX #29 grapheme cluster（Unicode 15.0）；
   若以后升到 Unicode 15.1+/16，再补 GB9c（Indic conjunct）和更新数据表。
6. **每次改动都要保证两个后端仍然 80/80 正向 + 45/45 负向**：

   ```powershell
   make; pwsh tests\run.ps1              # 文本后端正向
   pwsh tests\run-negative.ps1 -Backend text # 文本后端负向诊断
   cmake --build work/api-build-mlir/build
   pwsh tools\cir-status.ps1 -Run        # API 后端(编译+运行+输出)
   pwsh tests\run-negative.ps1 -Backend api  # API 后端负向诊断
   ```

**MLIR SIR POC（2026-12-18）**：`09_mlir_poc.cpp` 在 `CLASP_EMIT_MLIR=<path>` 时
把 CIR 的 i8/i16/i32/i64 子集降到 MLIR LLVM dialect：const/load/store/add/sub/mul/
cmp、局部槽 alloca、ret/jmp/cond_br。不支持的 op 明确失败；默认不启用。
每条 CIR 指令的 `Location` 是
`FileLineColLoc(file + "#cir<id>", line, 0)` + `NameLoc("cir#id", ...)`；
列号固定 0，只保证到行。MLIR 文本用 `OpPrintingFlags.enableDebugInfo(true, false)`
打印可重新解析的 `loc(...)`。已验证：

- `tools/mlir-poc/run.ps1`：CIR → MLIR → `mlir-opt --verify-each` →
  `mlir-translate --mlir-to-llvmir` → LLVM IR 成功，POC `main` 退出码 15 正确。
- 人为删掉 `llvm.return` 的操作数后，`mlir-opt` 报
  `...main.clsp#cir16:6:0: error: 'llvm.return' op expected 1 operand`。
- 新 API 编译器（`work/api-build-mlir/build/clasp_api.exe`）链接 vcpkg LLVM/MLIR
  23.1.8；API 正向 80/80、API 负向 45/45、文本 80/80 均通过。
- `tools/cir-status.ps1` 和 `tests/run-negative.ps1` 的 API 编译器路径已切到新构建；
  旧 `work/api-build/build-clang/clasp_api.exe` 仅作历史备份保留。

**MLIR POC 扩展（2026-12-18）**：函数 entry block 增加参数（block args 存进参数槽），
支持非 variadic、非 C-ABI 的内部标量 `CI_CALL`；`CI_CAST` 支持
`CV_TRUNC/CV_ZEXT/CV_SEXT`。修复了两个 POC 结构问题：函数参数 block 的 arg types
（改为 `Block::addArgument` 显式加入）和创建多个 `llvm.func` 前必须把 builder
插入点恢复到 module 末尾。`tools/mlir-poc/main.clsp` 现在还覆盖调用和
long→int trunc / int→long sext，POC 退出码为 69；`run.ps1` 通过。

**MLIR POC 扩展 2（2026-12-18）**：补齐 `CI_NOT`、`CI_LOADP/CI_STOREP`、
浮点类型/const/运算/cmp/全部 cast（含 f32/f64、ptrtoint/inttoptr、bitcast）、
数组和普通 struct 的 `CI_GEP`、`CI_ALLOCA`、`CI_MEMCPY/CI_MEMSET0`、
`CI_FNADDR/CI_ICALL`、atomic load/store/rmw/cas。当时的缺口是 raw aggregate
（union/packed/align override）、variadic/C-ABI call、CI_STR；其中 CI_STR
已在下一段补齐。
`CI_ICALL` 的 MLIR `CallOp(calleeType, args)` 约定是 args 第一个元素为
函数指针，再是实际参数。POC 测试扩展为 `tools/mlir-poc/cases/*` 共 8 个 case
（main/float/array/struct/mem/atomic/fp/not），覆盖这些路径并验证退出码；
`run.ps1` 全部通过。API 80/80、文本 80/80 仍通过。

**MLIR POC 全局对象（2026-12-18）**：新增 `CI_STR` 字符串常量池 → 模块级
`llvm.mlir.global internal constant` 字节数组 + `llvm.mlir.addressof`；新增
`is_global` 的 static/global 标量槽 → 模块级可变 `llvm.mlir.global`（从
`g_statics`/`g_global_defs` 取初值），函数入口用 addressof 放入 slot pointer。
目前全局初始化仅支持整数标量；非标量/指针全局仍需补。
`tools/mlir-poc` 新增 string/static/global 三个 case，当前共 **11/11**：
main/float/array/struct/mem/atomic/fp/not/string/static/global；每个 case 都经
`mlir-opt --verify-each`、`mlir-translate --mlir-to-llvmir` 并校验程序退出码。

**MLIR POC 外部声明/hello（2026-12-18）**：扫描 CI_CALL/CI_FNADDR 引用的
非本地函数，生成 `llvm.func @printf(!llvm.ptr, ...) -> i32` 等外部声明；C-ABI
标量/指针参数与 vararg 调用用 `CallOp(LLVMFunctionType, StringRef, args)` 生成，
`callee_c_abi` 的标量组合已支持（聚合 C-ABI 仍明确失败）。`tests/hello` 已经能完整
走 CIR→MLIR→mlir-opt→mlir-translate→LLVM IR 并输出 `hello, clasp! 42`。POC
新增 hello case（含 stdout 校验），当前 **12/12**。
另用 `work/mlir_all_poc.json` 对所有 tests 做了一次分类：44/80 能由 POC 产出
MLIR 并通过 `mlir-opt --verify-each`；剩余主要缺口为聚合 C-ABI call、
raw aggregate/union、非整数全局初始化，以及若干还需逐个定位的 MLIR verifier
失败/编译器崩溃。下一步按这些组继续修。

**MLIR verifier 失败组已修（2026-12-18，taskboard t-mxsx4jnm-p4l7q4）**：
16 个测试（blockexpr/const_ok/grapheme/iface/import_test/multi_iface/nsclass/
option/purefunc/ret_test/rune/stdlib_test/structret/structval/tcon/tparam）
现在全部能由 `CLASP_EMIT_MLIR` 产出 MLIR 并通过 `mlir-opt --verify-each`。
修复内容：① CIR 聚合值为地址 → CI_CALL/ICALL 的 struct 返回值落到入口
临时 alloca 并以指针存入 vals；聚合参数在非 C-ABI 内部调用按值 load；
T_RET 对 struct 返回值从地址 load 后 return。② 补接口 vtable 全局（函数地址
数组）和 `as_<Iface>` 包装函数（`ptr -> {data, vtable}`），并把包装符号标为本地
定义，避免外部声明重复。③ `structret` 在 POC 内按自然 struct 值返回（真正的
Windows C-ABI 外部 struct 互操作仍归任务 t-mxsx4nbz-rhaea7）。
验证：16/16 mlir-opt；POC 12/12 case；默认 API 80/80、文本 80/80。

**MLIR 崩溃组已修（2026-12-18，taskboard t-mxsx4lky-96i637）**：
11 个访问冲突测试（editbuf/enum/map/nulltest/ptr3/ptrarith/result/string/switch/
tui/vec）的根因是 `CI_CONST` 的指针空值路径：CIR `%t = ptr null`
（TY_PTR/TY_FUNC）误用了 LLVM::ConstantOp 的整数构造器。`09_mlir_poc.cpp`
的 CI_CONST 增加 TY_PTR/TY_FUNC 分支，改用 `LLVM::ZeroOp::create(...)` 生成
空指针。新增 `CLASP_MLIR_TRACE=1` 可在 stderr 打印逐函数/块/op 追踪。
验证：11/11 编译成功并通过 `mlir-opt --verify-each`；POC 12/12；API 80/80；
文本 80/80。任务已交 in_review。

**MLIR 聚合 C-ABI 已支持（2026-12-18，taskboard t-mxsx4nbz-rhaea7）**：
`09_mlir_poc.cpp` 增加 `mlir_poc_abi_ty` / `mlir_poc_abi_by_ref`：C struct
大小 1/2/4/8 用对应整数传递，其余用指针/sret；函数签名、入口参数、
variadic/direct C-ABI 调用与外部声明统一使用 ABI 类型。CI_CALL 对 C struct
参数先在入口临时槽中存值，再按小整数 load 或按大结构传指针；返回值走小整数
返回或 sret memcpy。abi2/cabi/ctypes 通过 mlir-opt --verify-each，且
mlir-translate→clang+stub→运行的 stdout 与 expect.txt 全部一致（3/3）。
POC 12/12、API 80/80、文本 80/80。任务已交 in_review。

**MLIR raw aggregate/union 已支持（2026-12-18，taskboard t-mxsx4orl-5tpyji）**：
`mlir_poc_ty` 的 `type_is_raw_aggregate(TY_STRUCT)` 按 API 规则生成
align 对应的整数 carrier（i8/i16/i32/i64/i128）+ 剩余字节数组的 literal
LLVM struct。CI_GEP 对 raw aggregate 使用 `fields[index].offset`：0 直接返回 base，
非 0 用 i8 元素 GEP + i64 字节 offset；动态数组 GEP 用 raw carrier 类型。
packalign/union 编译+stub 链接、mlir-opt --verify-each、mlir-translate→clang+stub→
运行输出与 expect.txt 一致（2/2）。POC 12/12；API/text 各 80/80。任务交 in_review。

**MLIR 非整数全局初始化已支持（2026-12-18，taskboard t-mxsx4qhy-idfhq1）**：
`09_mlir_poc.cpp` 全局 pre-pass 现在整数用 IntegerAttr、浮点用 getFloatAttr；
指针/数组/struct 等没有 TypedAttr 的类型创建无 value 的 GlobalOp，并在
initializer region 中用 `LLVM::ZeroOp` + return 做零初始化。iface_impl 的
`$g_sq` 编译、mlir-opt --verify-each、mlir-translate→clang→运行与 expect
全部通过。POC 12/12；API/text 各 80/80。任务交 in_review。

**MLIR stub 链接组已修（2026-12-18，taskboard t-mxsx4tje-auuqgc）**：
ptrarray/pureextern/volatile 按 cir-status 方式编译 stub.c.obj 并链接。链上后
ptrarray/volatile 暴露 POC bug：C-ABI/variadic 的 CallOp 分支把 TY_VOID
返回类型也放进 results，报 `calling function with void result must not produce
values`。修复为仅 `!callSret && callee_ret->kind != TY_VOID` 才添加结果类型。
三项完成 MLIR emission、mlir-opt --verify-each、mlir-translate→clang+stub→
运行输出与 expect.txt 全部一致（3/3）。POC 12/12；API/text 各 80/80。

**MLIR 全量里程碑（2026-12-18，taskboard t-mxsx4vlm-zpqjiu）**：
`tools/mlir-all-tests.ps1` 对 80 个 tests 逐个执行
`CLASP_EMIT_MLIR → mlir-opt --verify-each → mlir-translate --mlir-to-llvmir →
clang(+stub.c.obj) → 运行 → 与 expect.txt 比较`，结果 **80/80**。
（脚本需设置 `CLASP_CLANG=...23.1.7...clang.exe`；未设置时 f64 会被 PATH 的旧
clang 误报。）默认 API 80/80、文本 80/80。原项目重编译/回归：Easedit text/API 各
28/28；BongoCat shortcut text/API 各 PASS（18 行）；input_state text/API 各 PASS
（624 行）；jsonq 24/24、linediff 4/4、wordfreq 6/6；ABI check 和 generic check
均 PASS。MLIR 路径目前仍是 `CLASP_EMIT_MLIR` 的可选 POC，默认编译仍走
`07_api.cpp` 的 LLVM API 后端，尚未切换为主路径。

**BongoCat GUI 第一片（2026-12-18）**：
`D:\_project\ClaspLanguage\BongoCat\ui_paint_border\` 移植了
`src/ui/ui_paint_border.c` 和 `tests/test_nuklear.c` 的 `dashed_border_test`
（圆角虚线边框光栅化）。text/API 两个后端都通过，运行输出 `PASS (2 lines)`；
没有搬完整 Nuklear/SDL 应用，Nuklear smoke 暂未移植。移植过程中修复文本后端
三个浮点 bug：`(float)int` 误生成 `fptosi`（应为 `sitofp`）、float 字面量
用 9 位十进制导致 LLVM 拒绝（改成 16 位 double hex 表达）、浮点一元负号误走
整数 `sub i32 0`（改为 `fneg`）。`tests/f32` 增加 int→float、非精确 float
字面量、负 float 字面量回归，text/API 都通过。

**零成本抽象候选**：已整理到 `ZERO-COST-IDEAS.md`（comptime、distinct/newtype、
when/static if、always_inline、静态泛型约束、assume/unreachable、tagged union、
值结构运算符重载），并在 README 加入口。

**BongoCat GUI 输入探针（2026-12-18）**：
`examples/input_probe/` 用已有 raylib 静态库和 raylib 绑定开真实窗口，运行
`pwsh examples/input_probe/run.ps1`。探针日志按键 down/up、左右 Shift/Ctrl、
字符、鼠标左/右中键、移动、滚轮、双击、窗口焦点丢失/恢复；HUD 显示实时状态和
拖动标记。启动 smoke（强制关闭前）已确认 raylib 5.5/GLFW 窗口和事件输出正常。

**输入探针实测（2026-12-18，用户操作 input_probe.log）**：本机高 DPI 下
raylib 报告 Screen 960x620 / Render 1200x775（1.25x），鼠标坐标仍在逻辑窗口
坐标内；A/D/Space、Shift/Ctrl 的 KEY_DOWN/KEY_UP 成对，CHAR 跟随按键事件，
左/右/中键、拖动、滚轮正负值、双击（7 次）全部有正确顺序；FOCUS_LOST/GAINED
可见。方向键未在探针 tracked[] 列表中，所以没有日志，按用户要求不追。

**BongoCat GUI 第二片（2026-12-18）**：`clasp_port/ui_scale/` 移植
`ui_scale.c` 的 valid_scale/display_layout_scale/query_window_scale/logical_size
纯数学与 fallback 规则，text/API 测试通过。测试暴露浮点 NaN 比较 bug：
`!=` 在两个后端都用 ordered not-equal（`one`/`FCmpONE`），导致
`NaN != NaN` 为 0；改为 unordered not-equal（`une`/`FCmpUNE`）。`tests/f32`
增加 `nan != self = 1` 回归；text/API 80/80 仍通过。

**GUI 库化（2026-12-18）**：BongoCat 的 `ui_paint_border`、`ui_color`、`ui_scale`
已拆成 `BongoCat/clasp_port/lib/bongo_ui_*` 库包，切片目录只保留消费者/测试；
通过相对路径 `import bongo_ui_color "../lib/bongo_ui_color"` 使用。后续项目提取
同样先建库，不再把实现和单个 main 绑在一起。

**BongoCat GUI 第三片（2026-12-18）**：新增库 `lib/bongo_ui_animation`，移植
`ui_animation.c` 的 easing（bezier Newton 迭代、linear/out-cubic/standard/swift/
spring）、显式 `now_ns` 驱动的 animate/animate_eased、pulse hold/fade 和 active
判定。slot 改为调用方持有，暂未搬依赖 `nk_context*` 的 160 槽注册表；
`ui_animation` 消费者 text/API 均 PASS。

**BongoCat GUI 第四片（2026-12-18）**：新增库 `lib/bongo_ui_paint_cache`，
移植 `ui_paint_cache.c` 的 48 槽 key 缓存、32 MiB 字节配额、frame marker、
LRU 淘汰、usage/destroy；GL 纹理上传/Nuklear draw 留在后端。消费测试
`ui_paint_cache` text/API 均 PASS（含 64 MiB 超限拒绝、48 槽满载淘汰）。

**TUI 输入探针（2026-12-18）**：`examples/tui_input_probe/` 用 clasp 声明
Win32 `INPUT_RECORD` 联合布局和 `ReadConsoleInputA`，不走 `_getch`；日志覆盖
KEY_DOWN/UP（含 vk/scan/repeat/char/ctrl）、鼠标移动/按键/滚轮/双击、窗口
resize、焦点事件。启动 smoke 已确认能在真实控制台拿到
`TUI_INPUT_PROBE_START` 并等待输入。

首次 TUI 探针日志只出现 RESIZE、F11 up、ESC down，普通键和鼠标都没进
`ReadConsoleInputA`。怀疑 PowerShell/Windows Terminal 设置了
`ENABLE_VIRTUAL_TERMINAL_INPUT (0x200)`，已在新版探针里清掉 0x200 并打印
old/new console mode，等待用户复测。

**TUI 输入根因确认（2026-12-18，用户复测）**：`old=487 (0x1E7)` 含 0x200；
清除后 `new=152 (0x98)`，A/B/方向键/左 Ctrl/Shift、鼠标移动/左右键/滚轮/
双击全部进入 ReadConsoleInputA。`std/tui_win32.init` 也已清掉 0x200（保留
原有清 processed input），修复 PowerShell/Windows Terminal 下 `_getch()` 拿到
VT 字节流而非 Win32 键记录的问题。full text/API 80/80；Easedit text/API
构建及 28/28 回归均通过。

**libtermkey 0.22 解析核心基线（2026-12-18）**：源码下载到
`D:\_project\ClaspLanguage\third_party\libtermkey\libtermkey-0.22`。Windows 上跳过 terminfo driver，
只用 `termkey.c + driver-csi.c` 编译；`win32_core` 下运行上游 t/ 测试，
**15 项通过**；05read 是 POSIX read/poll 类测试（Windows 不适用），
40ti-override 需要 terminfo driver。已确认核心 CSI/UTF-8/鼠标/键名/字符串解析
可在 Windows 独立运行，下一步可作为 clasp 的输入解析库/绑定压力测试。

**libtermkey clasp 绑定库（2026-12-18）**：`D:\_project\ClaspLanguage\third_party\libtermkey\clasp_port\`
下新增 `lib/termkey/main.clsp`（TermKeyKey Windows x64 size=20、opaque
TermKey `ref void`、解析/鼠标/字符串 API 包装）和 `tests/getkey` 消费者。
对 `win32_core/termkey.obj + driver-csi.obj` 链接，text/API 两个后端均 PASS；
覆盖 02getkey 的 UTF-8/Ctrl/方向键/partial CSI/Ctrl-Escape/Ctrl-Space，外加
X10 mouse press 和 strfkey 格式化断言。

**libvterm 0.3.3 clasp 绑定（2026-12-18）**：源码在
`D:\_project\ClaspLanguage\third_party\libvterm\libvterm-0.3.3`；Windows 跳过 termios `bin/` 工具，在
`win32_core` 编译纯 C99 核心（vterm/encoding/keyboard/mouse/parser/pen/screen/
state/unicode）和上游 `harness.exe`。clasp 库
`clasp_port/lib/vterm/main.clsp` 提供换行/UTF-8/尺寸/屏幕/光标 C ABI 包装；
`clasp_port/tests/basic/run.ps1` text/API 均 PASS（含 16 字节 VTermRect 按值
ABI、CSI 2;3H、屏幕文本、get/set_size）。上游 Perl `.test` 套件尚未跑（本机
没装 Perl）。

**libvterm 上游测试全量通过（2026-12-18）**：`win32_core/run_tests.py` 是
run-test.pl 的 Python 协议移植（PUSH/ENCIN/Perl 字符串字节解码、断言、
screen_row、SEQ/REP），驱动 `harness.exe` 跑完 libvterm 0.3.3 **43/43**
`.test`；覆盖 parser/encoding/state/screen/pen/resize/reflow/mouse/selection/
vttest。修复 runner 中 Perl `\x{9b}` 打包按低字节而非 UTF-8，以及 C* 截断
语义。

**BongoCat GUI 第五片（2026-12-18）**：新增 `lib/bongo_ui_paint`，移植
`ui_paint.c` 的颜色混合/alpha/pack、rounded_distance、gradient_pixel、
rounded_surface_pixel；消费者 `ui_paint` text/API 均 PASS（均为纯光栅，
Nuklear/SDL/GL 绘制仍在后端）。

**libvterm 回调/键盘/鼠标绑定（2026-12-18）**：`clasp_port/lib/vterm/main.clsp`
增加键盘 unichar/key、paste、mouse move/button、output callback 函数指针和
`MOD_*`/`KEY_*` 常量；`tests/basic` 覆盖 `A`/Ctrl-a/Up 输出、callback 计数
与首字节、X10 mouse press 输出。text/API 均 PASS。

**libvterm screen callbacks/cell 绑定（2026-12-18）**：新增 `VTermColor`
（4 字节）、`VTermScreenCell`（40 字节，chars[6]/width/attrs/fg/bg）、
`VTermScreenCallbacks`（9 个函数指针字段）及 `screen_set_callbacks`/
`screen_flush_damage`。`tests/callbacks` text/API 均 PASS，验证了回调结构体、
按值 VTermRect 回调和屏幕 cell 布局。

**BongoCat ui_paint 剩余内核（2026-12-18）**：`lib/bongo_ui_paint` 增加
`radial_pixel`、`sidebar_glow_pixel`、`shadow_pixel`（sqrt/exp、smoothstep、
rounded_distance）；`ui_paint` 消费者覆盖径向中心/边缘 alpha、sidebar glow
中心/边缘、shadow 近边 alpha 与远处衰减，text/API 均 PASS。

**BongoCat ui_input/ui_cursor 纯状态（2026-12-18）**：新增库
`lib/bongo_ui_input`（500ms/6px 双击、clicks、left_up/focus_lost、坐标 scale）
和 `lib/bongo_ui_cursor`（POINTER 优先于 TEXT、resize、hover rect）；消费者
`ui_input`、`ui_cursor` text/API 均 PASS。

**BongoCat ui_paint_shell 缩放（2026-12-18）**：`bongo_ui_paint` 增加
`texture_scale` 和 `paint_texture_metrics`（logical 校验、2.25x clamp、ceil
bounds、min 1、rounded radius lround）；`ui_paint_shell` 消费者验证 1.25x
→125x100/r18、4x clamp→225x180/r23、无效 logical false、零 bounds→1x1，
text/API 均 PASS。

**BongoCat animation registry + float ternary bug（2026-12-18）**：给
`bongo_ui_animation` 增加 160 槽 `AnimationRegistry`（context_key/id 查找、
oldest 淘汰、pulse、active、reset）；`ui_animation` 消费者新增 context 隔离
与 reset 断言，text/API 均 PASS。同时发现并修复文本后端 `cond ? 1.0f : 0.0f`
生成 `phi i32 [floathex]` 的 bug（改为按 `n->ty` 发射 phi），`tests/f32` 增加
float ternary 回归；text/API 80/80 通过。

**always_inline（2026-12-18）**：`@[always_inline]` 作为现有
`@[inline]` 的显式同义属性接入 parser（二者当前都发 LLVM
`alwaysinline`）；`tests/purefunc` 增加 `always_inc` 输出回归，并检查
text/API 的 `package.ll` 都出现 `alwaysinline` 属性；full text/API 80/80。

**C99 差分测试基线（2026-12-18）**：新增 `tools/c-diff/run.ps1` 和
`cases/{int_promotions,signed_division,float_semantics,ternary_conversions}`，
C99 clang 作为 oracle，比较 text/API 的 stdout/exit code。首轮发现
`-1 < 0u` 在两个后端按 signed 比较（C 应转 unsigned）的 usual arithmetic
conversion bug；已修 05_gen/07_api 对相同位宽 signed/unsigned 的提升，
c-diff 4/4、full text/API 80/80。README 记录 C99 baseline、不支持 VLA、UB
分类约定。

**C99 差分第二批（2026-12-18）**：新增 unsigned_shifts、short_circuit、
struct_sizes、array_pointer 用例并全部 PASS（C-DIFF 8/8）；同时确认 clasp
`switch` 是布尔条件链而非 C99 整数 label/fallthrough，`switch_control` 移至
`tools/c-diff/unsupported/` 作为语言差异证据，不作为 bug。

**C99 差分第三批（2026-12-18）**：新增 bitwise_ops、designated_init、
function_pointer、for_do_while；C-DIFF 12/12。确认 clasp 不支持位置式
struct 初始化 `{7}`/`{0}`（只支持 `.field = value`），原用例移至
`tools/c-diff/unsupported/designated_init_positional/`，正式 designated
用例仅使用字段指定初始化。

**C99 差分第四批（2026-12-18）**：新增 compound_assign、narrow_casts、
float_to_int_trunc、static_global、array_of_structs、pointer_diff、
nested_struct_union，全部 PASS；C-DIFF 19/19。覆盖复合赋值、窄化转换、
负浮点转整数、static 状态、struct 数组、指针差/负下标、嵌套 struct/union。

**C99 差分第五批（2026-12-18）**：补齐到约 50 个用例，正式 c-diff 49/49。
新增覆盖：unsigned wrap/divmod、int64、double/float precision、运算符优先级、
嵌套三元/循环、递归、8 参数、struct 按值、数组初始化/字符串数组、char/octal
字面量、指针 swap/offset、sizeof、宏预处理、指针修改数组、逻辑真值、赋值链、
sizeof 不求值、null 指针、结构体数组字段、do-while 一次、uchar 提升、
double→float、global 零初始化、mixed unsigned arithmetic。
发现并修复：文本后端 `~uchar` 未做 int promotion、int64 一元负号固定
`sub i32`；API 后端 `~`/shift 未做 int promotion；lexer 不支持 C99 八进制
字符/字符串转义（`\101`）。`unsupported/block_scope` 记录 clasp 不允许嵌套块
变量遮蔽的语言差异。full text/API 80/80。

**最终重编译整理（2026-12-19）**：重新构建编译器并跑全量回归：文本 80/80、
API 80/80、负向 90/90、C99 差分 49/49、MLIR POC 12/12、MLIR 全量 80/80。
修复 MLIR POC 浮点 `!=` 仍用 ordered `one` 的遗漏（改 `une`），重新通过
MLIR 80/80。新增可复现脚本 `libtermkey/win32_core/build.ps1` 和
`libvterm/win32_core/build.ps1`，重建 C 核心后 libtermkey 02getkey 35 项、
libvterm 上游 43/43、termkey getkey、vterm basic/callbacks text/API 均 PASS。
Easedit text/API build+28/28；BongoCat 10 个 clasp_port 切片全部 text/API PASS；
jsonq 24/24、linediff 4/4、wordfreq 6/6、ABI/generic PASS、snake build 通过、
player text/API、input_probe、tui_input_probe 编译通过、demo.ps1 全量通过
（tui_input_probe 在非交互 stdin 下按预期报 not a Windows console）。

**语义 helper 收口（2026-12-19）**：`02_type.cpp` 增加共享
`type_promote_int` / `type_unsigned_variant` / `type_usual_arith_int`；
`05_gen.cpp` 与 `07_api.cpp` 的整数提升、一元 `~`/负号、比较和普通算术
统一调用这些 helper，删除两份 `unsigned_copy` 复制；移位保留各自的
promote_left 处理。全量回归：text 80/80、API 80/80、negative 90/90、
C-diff 49/49、MLIR POC 12/12、MLIR 全量 80/80。

**比较 predicate 语义表（2026-12-19）**：新增 `src/03_semantics.cpp`（在
03_ast 后、04_parse 前 include），统一 `clasp_int_pred`/`clasp_float_pred`
（浮点 NE 固定为 unordered `une`）和文本 predicate 名；API 后端与 MLIR POC
通过 `clasp_cmp_pred_llvm/icmp/fcmp` 映射到各自 LLVM/MLIR 枚举。文本/API/MLIR
三处重复的 EQ..GE 与 float predicate switch 已移除。全量回归 c-diff 49/49、
text 80/80、API 80/80、negative 90/90、MLIR POC 12/12、MLIR 全量 80/80。

**统一后端收尾（2026-12-19）**：独立文本 codegen `05_gen.cpp` 移到
`work/legacy/05_gen.cpp` 归档并从 `src` 构建移除；共享的读取/包发现/import/
预处理函数拆到 `04_io.cpp`。`clasp.exe` 现在由 `tools/build.ps1` 通过
CMake/Ninja 构建唯一的 CIR + LLVM C++ API 后端（编译产物仍是 `clasp_api`，
复制为根目录 `clasp.exe`）；文本 `.ll` 由 LLVM Module 打印。
`claspc.cpp` 现在强制 `CLASP_API`，`06_main` 不再有文本后端分支。
同时清理：删除 `04_parse` 末尾残留文本 codegen 状态、未使用 `is_enum_member`、
把 `type_is_unsigned`/`make_unsigned` 收口到 `02_type` 的共享 helper；
补齐 `08_cir` 原子枚举打印分支；CMake 加 `_CRT_SECURE_NO_WARNINGS`/
`_CRT_NONSTDC_NO_WARNINGS`，当前构建零 warning。
`tests/run-negative.ps1` 改为只跑统一 `clasp.exe`（45/45）；`tools/c-diff/run.ps1`
改为 clang C99 oracle vs 统一 `clasp.exe`（49/49）；新增 `tools/check-all.ps1`
一键构建并跑全部回归。最终：positive 80/80、negative 45/45、C-diff 49/49、
MLIR POC 12/12、MLIR all 80/80，`CHECK-ALL PASSED`。

**Easedit 外部修改处理（2026-12-19）**：`TextBuf.save` 改为同目录临时文件 +
`MoveFileExA(REPLACE_EXISTING | WRITE_THROUGH)` 原子替换；Editor 记录
FileMeta(exists/attr/mtime/size)，每次按键后和 500ms 空闲 tick 检查（std/tui
新增 `TUI_KEY_TICK`，Win32 read_key 轮询）。无修改自动 reload；有修改进入冲突
提示，`:w` 拒绝、`:w!`/`--force` 覆盖、`:reload!` 丢弃改动、`:refresh` 刷新目录；
删除文件保留缓冲并可 `:w!` 重建。补测试 7 项（named-pipe 脚本化 timed 测试）：
Easedit 35/35 通过。

**`clasp make` + Claspfile（2026-12-19）**：新增 `src/10_make.cpp` 和子命令
`clasp make [task] [--file Claspfile]`。Claspfile 为 TOML 风格小子集：
`[project]` 支持 name/entry/output/link/prebuild/postbuild，`[task name]` 支持
run 命令；默认 `clasp make` 构建，`test`/`run` 先构建再执行任务，
`clean` 运行 clean 任务或删 output/package.ll，其他任务直接执行。
Easedit 已迁移到 `Claspfile` + `tools/prepare.ps1`，`clasp make test` 35/35；
旧 `build.ps1` 只做兼容包装。clasp 根目录 `Claspfile` 提供 test/check/demo
任务（编译器自身仍用 C++/LLVM bootstrap，运行中的 clasp.exe 不能覆盖自己）；
Makefile 改成 bootstrap 入口，`make test` 走 check-all。`clasp make test`
已跑通完整 check-all；编译器源码约 10.2k 行。

**claspmake 独立化 + 固定入口（2026-12-19）**：`10_make.cpp` 只保留
`clasp make` 转发 shim（`_spawnv` 到 claspmake，查找项目目录、clasp 旁边、
`../claspmake`、PATH）；完整构建逻辑移到独立项目
`D:\_project\ClaspLanguage\claspmake\claspmake.cpp`（自举构建 `build.ps1`）。
清单固定 `Claspfile`，语法使用 `[package]` / `[task.NAME]`，`[package]` 的
入口固定 `main.clsp`（不再接受 `entry`）；编译器 `pkg_members` 也强制包根目录
必须有 `main.clsp`。Easedit 已迁移到新语法，`clasp make test` 和
`claspmake test` 均 35/35；`clasp make test` 跑通完整 check-all。README、
Easedit README 同步。

**统一到 ClaspLanguage（2026-12-19）**：工作区改为
`D:\_project\ClaspLanguage`：`clasp/`、`claspmake/`、`Easedit/`、
`third_party/libtermkey`、`third_party/libvterm`。所有脚本/文档里的旧绝对路径
已批量更新；`clasp make`/`claspmake` 的相对发现逻辑（`../claspmake`、
`../clasp`）保持不变。迁移后重建：CMake 旧缓存删除并重新配置；clasp
`clasp make test` 通过完整 check-all，Easedit `clasp make test` 35/35，
libtermkey/libvterm 绑定 PASS，BongoCat 切片、jsonq/linediff/wordfreq、
ABI/generic、snake 均通过。核心子项目保留各自 `.git`，父目录是统一工作区。

**N1256 C99 差分扩展（2026-12-19）**：按 WG14 N1256（C99 + TC1–TC3）新增
usual_arith_matrix、shift_promotions、conditional_side_effects、
assignment_conversions、comma_operator、float_compare_matrix、
integer_literal_types、hex_escape_literals、string_functions 9 组用例，
C-diff 49→58/58。修复：词法整数常量用 strtoull 支持 ULLONG_MAX（此前
strtoll 截成 LLONG_MAX）；CIR 补 ND_EXPR（逗号表达式）求值且 parser 结果类型
取右操作数；lexer 补 `\x` 十六进制字符/字符串转义。full check-all PASS；
Easedit 35/35。

**C99 指针/库补充批（2026-12-19）**：新增 multidim_array、
struct_copy_pointer_fields、function_prototype_forward、malloc_realloc_free、
qsort_callback、math_and_ctype、preprocessor_conditionals、stdio_file_io、
volatile_qualifier；C-diff 58→67/67。确认并归档 unsupported：compound_literal、
designated_array_init、goto_label、pointer_to_array_multidim、
string_literal_array_init。修复二维数组声明顺序（`int a[2][3]` 应为 2 个
int[3]；之前 parser 顺序反了，`sizeof(a[0])` 得到 8 而非 12），统一用
parse_array_suffix 从最右维构造。full check-all PASS，Easedit 35/35。

**任务看板首项：++/-- 与 sizeof（2026-12-19）**：新增 incdec_values、
sizeof_expressions；C-diff 67→69/69。修复：CIR 指针后置 ++/-- 走 GEP 而非
pointer+pointer；三目表达式结果类型按 C99 整数提升/usual arithmetic
conversions 选择；整数二元表达式 AST 结果类型也按 promoted/common type
设置（sizeof 不再采用左操作数的窄类型）。full check-all PASS。

**任务看板：数组参数退化（2026-12-19）**：新增 array_param_decay，覆盖
`int a[]`、`int a[][3]` 参数退化、参数内 sizeof 和行下标；C-diff 70/70，
full check-all PASS；无新增编译器修复。

**任务看板：void* 转换（2026-12-19）**：新增 void_pointer_conversions，
覆盖对象指针 ↔ `void *` 隐式转换、函数返回/传参、NULL 比较；C-diff 71/71，
full check-all PASS；无新增编译器修复。

**任务看板：enum/typedef 语义（2026-12-19）**：新增 enum_values、typedef_basic，
C-diff 73/73，full check-all PASS。确认 clasp 的 enum 是 scoped（`Color.RED`）
而 C99 枚举常量是所在作用域的普通标识符；clasp 用 `alias` 取代 C 的 typedef
语法。基本值和别名语义一致，差异按语言语法记录，不当作 C99 bug。

**任务看板重建：struct/union 初始化（2026-12-19）**：原任务被系统归档且无改动，
重建 t-mxtx4ud8-zu1l2d。新增 struct_init_partial、union_init，均 PASS；
nested_struct_init（嵌套指定初始化）报 unexpected '{'，归入 unsupported。
C-diff 75/75，full check-all PASS。未修改编译器。

**任务看板：语言语义组（2026-12-19）**：新增 const_qualifier、variadic_definition
（可变参数函数定义语法）均 PASS；hex_float_literal 报 expected identifier，
归一为 unsupported。C-diff 77/77，full check-all PASS；未修改编译器。
注：variadic_definition 仅验证可变参数函数定义/调用，不覆盖 va_list/va_arg。

**任务看板：标准库组（2026-12-19）**：新增 bsearch_memmove_memset、
strto_conversions、snprintf_format、math_extended，均 PASS；C-diff 81/81，
full check-all PASS。Windows UCRT 链接路径无 sprintf 符号，格式化测试改用
snprintf 并记录该平台限制；未修改编译器。

**任务看板：预处理器宏操作（2026-12-19）**：新增 macro_stringize_paste、
macro_variadic，均 PASS；C-diff 83/83，full check-all PASS；未修改编译器。

**任务看板：测试基础设施（2026-12-19）**：新增 CLAUSES.md（N1256 条款到
用例分组索引）、external/README.md；移植 c-testsuite single-exec 00001–00009
为 ctest_00001..ctest_00009，全部 PASS；C-diff 92/92。确认本机无 Csmith，
且 Csmith 生成 C 源不能直接喂给 clasp，需 C→clasp 翻译层；未伪造运行结果。
full check-all PASS。

**claspmake 0.2.0（独立通用 Makefile 风格，2026-12-19）**：
`D:\_project\ClaspLanguage\claspmake` 重写为低抽象 C++20 参考实现（约 1.1k 行）：
`[target.NAME]` 通用文件目标（inputs/outputs/deps/run/desc）、`[task.NAME]` phony、
拓扑排序与环检测、mtime 增量、`-n/-B/-s/-f/-C/--var/--list/--version`、
`@`/`-` recipe 前缀、output 自动建父目录与成功校验、内置 clean fallback。
`[package]` 保留并变成隐式增量 `build` 目标（自动收集 `.clsp` 输入、pre/postbuild），
有 package 时 `[task.test]`/`[task.run]` 仍自动先依赖 build。
`${os}`/`${exe_ext}` 便于跨平台；`run` 仍原样交平台 shell；编译调用走直接 argv
（Windows `_spawnv` 对含空格参数自行加引号；POSIX fork+execvp）。
新增 `claspmake/tests/run.ps1` 37 项回归全过；Easedit `clasp make test` 43/43、
`_1` `clasp make run` 输出 16；设计/自举门槛见 `claspmake/DESIGN.md`。

**claspmake 0.3.0（Makefile 特性补齐，2026-12-19）**：在 0.2.0 之上新增
`[rule.PATTERN]` 模式规则（`%` 前缀/后缀/子串手写匹配、按声明顺序尝试、支持链式
推导与已有中间文件复查）、自动变量 `$@ $< $^ $* $| $$`、`order_only` 依赖、
`-k/--keep-going`、多行数组、顶层 `include`/`[include] files`（相对当前清单目录、
递归去重、可用变量/`--var`）、argv 数组 recipe（直接 spawn；Windows
`_spawnv/_spawnvp` 含空格参数自行加引号，POSIX `fork/execvp`；shell 字符串仍原样
交平台 shell，只替换自动变量）。`run` 不做 `${...}` 展开；新增测试夹具覆盖
pattern 链/重建、stem、order-only 不弄脏目标、多行数组、include、argv 空格参数、
`-k`；`claspmake/tests/run.ps1` 52/52 全过。README/DESIGN 同步；尚未做并行 `-j`。

**claspmake 0.3.0 整理与修复（2026-12-19）**：`claspmake.cpp` 按 10 个编号区块组织，
提取 `expand_list/expand_field/add_package_build_target/resolve_graph/finalize_prereq_names/
load_manifest`；`Builder` 拆成 `compute_dirty/build_command/execute_recipe/visit`，便于后续
加内容哈希/并行调度；模式规则实例化改为两阶段 `can_instantiate_pattern`（纯查询）+
`instantiate_pattern_rec`（提交），避免失败候选在图中留下孤儿节点；修复无 outputs 的
`[target]` 没有设为 phony、导致不执行/读取未初始化 mtime 的 bug，并补测试
`target_without_outputs_is_phony`。测试 53/53、Easedit 43/43、`_1` 输出 16。

**std/os C ABI 平台层（2026-12-19）**：新增 `std/os.c` + `std/os.clsp`，给自举工具
提供平面 C ABI：`cm_path_exists / cm_is_dir / cm_mtime_ns / cm_mkdirs /
cm_remove_file / cm_getcwd / cm_chdir / cm_dir_open / cm_dir_next / cm_dir_close /
cm_system / cm_spawn`。单文件双分支：Windows 用 Win32 A API + CRT `_spawnv/_spawnvp`
（只给含空白/引号的参数加引号，含空格参数自己处理反斜杠/引号转义），POSIX 用
stat/mkdir/opendir/readdir + fork/execvp/waitpid；mtime 统一为 Unix epoch ns。
新增 `tests/os`（clasp 端到端，`stub.c` include `std/os.c`）与 `tools/os-selftest.c`
（纯 C 冒烟，可在 Linux CI 里先于 clasp 构建运行）。clasp positive tests **81/81**
（含 os），C 冒烟 Windows 通过；Zig 0.17 交叉编译 `x86_64-linux-musl` 的
`tools/os-selftest.c` 链接成功（未在 Linux 实机运行）。Linux target 与 CI 尚未加。

**Linux 目标与构建解耦（2026-12-19）**：
- `03_ast.cpp` 的 TargetAbi 表新增 `x86_64-unknown-linux-gnu` / `x86_64-linux-gnu` /
  `x86_64-linux-musl` / `linux-x64`（long/ulong=64 位，char signed）；`06_main.cpp`
  默认目标按宿主平台选择（`_WIN32` -> windows-msvc，否则 linux-gnu），仍可 `CLASP_TARGET`
  或 `--target` 覆盖。
- `07_api.cpp` 的 C struct ABI 分成两套：MS x64 保留原 1/2/4/8→寄存器、其它→指针；
  SysV x86-64 用 `<=16` 字节 LLVM 聚合类型（让 LLVM x86 后端做 INTEGER/SSE eightbyte
  分类）+ `>16` 字节 `sret`/`byval` 函数与调用点属性。已用临时 probe 检查生成的
  Linux LLVM IR：`%Small` 原样、`%Big` 参数 `ptr byval(%Big) align 8`、返回
  `ptr sret(%Big)`，调用点带对应属性；并可用 Zig musl 工具链把 clasp 生成的 LLVM IR
  与 `std/os.c` 链接成 Linux ELF（本机无 Linux 运行环境，未执行 ELF）。packed/非对齐
  小结构体的 SysV MEMORY 分类尚未实现，留 TODO。
- 可移植构建：新增根 `CMakeLists.txt`（`CLASP_WITH_MLIR` 默认 OFF，关时只依赖 LLVM
  core/support；`claspc.cpp`/`03_semantics.cpp`/`07_api.cpp` 用 `CLASP_WITH_MLIR` 隔离
  `09_mlir_poc.cpp`）、`tools/build-linux.sh`、`.github/workflows/linux.yml`（Ubuntu 24.04
  安装 LLVM 23，先跑 `tools/os-selftest.c`，构建 clasp，跑 `tests/os` 与正向测试）。
  现有 `tools/build.ps1` 仍走 `work/api-build-mlir` 并保留 MLIR POC；已在 Windows 用根
  CMake（MLIR OFF）验证可编译链接，无 MLIR 依赖。
- `10_make.cpp` 转发器加 POSIX `fork/execvp/waitpid` 分支，`00_util.cpp` 非 MSVC 加
  `<unistd.h>`；`std/os.c` 加 `_POSIX_C_SOURCE=200809L`，Zig `-std=c11 -Wall -Wextra`
  交叉编译 glibc/musl 均无警告。
- Windows 回归：clasp 正向 81/81、C-diff 92/92；`claspmake` 53/53 仍未回退。
  GitHub 无 remote，workflow 尚未在远端实际跑过，Linux 目标/CI 的首次实机结果待验证。

**Linux CI 实机跑通（2026-12-19）**：公开仓库 `https://github.com/summerTBD/clasp`
（remote origin），`.github/workflows/linux.yml` 在 Ubuntu 24.04 + LLVM 23 上已全部通过：
安装 LLVM 23 → `tools/os-selftest.c`（纯 C 的 C ABI OS shim 自测）→
`tools/build-linux.sh`（CMake/LLVM only，MLIR POC off）→ `tests/os`（clasp 端到端 OS shim）→
`tests/run.ps1` **81/81** → `tools/c-diff/run.ps1` **92/92**。CI 修复记录：
POSIX `10_make.cpp` 的 `rc` 声明、`std/os.c` POSIX 目录类型（不依赖 `d_type`，统一 stat 完整路径）、
测试脚本在 Linux 找 `clasp` 而不是 `clasp.exe`、tui 测试在非 Windows 链接 `std/tui_posix.c`、
C-diff 的 C oracle/clasp 在 Linux 加 `-lm`。
SysV x86-64 小聚合体 ABI 已在 `07_api.cpp` 实现：按字段递归分类成两八字节（INTEGER/SSE），
INTEGER 按实际使用字节数转成 iN（如 i24/i64），SSE 转成 float/double/`<2 x float>`，
两个八字节用字面结构 `{piece0, piece1}` 传/返；内存里原结构与 coerced 值通过
`sysv_load_abi_value/sysv_store_abi_value` 按八字节偏移转换；packed/非对齐聚合仍走
byval/sret。`abi2`、`cabi`、`packalign` 在 Linux CI 全部通过；`tests/run.ps1` 在 Linux 可跑。
`tools/c-diff/run.ps1` 现在自动探测 `clasp.exe`/`clasp` 并按宿主选择 oracle target 与 `-lm`。

**claspmake 用 clasp 自举完成（M4，2026-12-19）**：clasp 实现位于
`D:\_project\ClaspLanguage\claspmake_clsp`（独立 git 仓库，公开远端
`https://github.com/summerTBD/clasp-claspmake`）。M3 已对齐 C++ 参考实现：
`[rule.PATTERN]` 模式规则/链式实例化、自动变量 `$@ $< $^ $* $| $$`、include 递归合并、
`--var`/`-n`/`-B`/`-s`/`-k`/`--list`/`--version`、package 增量构建/postbuild/clean。
Windows 用 clasp 版二进制直接跑 C++ 版的 53 项黑盒测试 **53/53**；Ubuntu 24.04 CI
（`.github/workflows/linux.yml`，checkout summerTBD/clasp 并构建）跑自有测试 **44/44**
（4 项依赖本地 Easedit/`_1` 跳过）与兼容测试 **53/53**。Windows 实机用 clasp 版
构建 Easedit（43/43）和 `_1`（输出 16）。已把 clasp 版二进制安装为
`clasp/claspmake.exe`，`clasp make` 默认使用它；C++ 版 `claspmake/claspmake.exe`
保留回退。claspmake_clsp 通过 `clasp make test` 自构建自测 **48/48**。

**CI 补全（2026-12-19）**：`clasp` 仓库的 Linux workflow 已加入 `tests/run-negative.ps1`
（45/45），并新增 `windows.yml`（GitHub windows-2022，下载官方 LLVM 23.1.7 Windows 包、
用 7-Zip 解压、Ninja + clang++ 构建，跑正向 81 项 + 负向 45 项 + c-diff 92 项）；
`clasp-claspmake` 也补了 `windows.yml`。两个仓库最新提交的 Linux + Windows CI 均绿。
Windows CI 构建注意：不能用 MSVC cl（源码用了 `(Type){...}` compound literal），
用 LLVM 包里的 clang++；LLVM 官方包 CMake 需要提前提供 `ZLIB::ZLIB`（已在根
`CMakeLists.txt` 无条件补上）。

**Windows TUI 中文输入法修复（2026-12-19）**：`std/tui_win32.clsp` 的 `Terminal.read_key`
不再用 `_kbhit/_getch`（UTF-8 多字节会被拆成多次读取，`_kbhit` 不报告 CRT 暂存后续字节；
IME 的 `VK_PROCESSKEY` 无 `UnicodeChar` 又被当成扩展键前缀，第二次 `_getch` 永久阻塞）。
现改为 `GetNumberOfConsoleInputEvents` + `ReadConsoleInputW` 读 `INPUT_RECORD`：
跳过 key-up、非按键事件、无字符的 `VK_PROCESSKEY`；`UnicodeChar` 非 0 时按 UTF-16
代理对合并返回码点（中文/emoji），repeat_count 缓存到 `pending` 字段；方向键/Home/End/
Del/PgUp/PgDn 按虚拟键码（并留 scan code 回退）映射；Ctrl 字母仍由非零控制字符返回。
`std/tui_win32.clsp` 的 `InputRecord` 用 2 字节 pad 对齐 Win32 联合体，实测
sizeof(KEY_EVENT_RECORD)=16、sizeof(INPUT_RECORD)=20。真实 Windows Terminal 控制台验证：
输入 `a中Xbc`（含右方向键）正确保存；注入 `VK_PROCESSKEY` + 中文字符 + 'a' + 左键 + Esc
的 probe 返回 20013/97/-4/27，没有卡住。Easedit 测试仍 70/70。

**extern "C" 块与 FILE*（2026-12-19）**：`std/libc.clsp`、`std/os.clsp`、`std/vec.clsp`、
`std/map.clsp`、`std/num.clsp`、`std/tui_win32.clsp`、`std/tui_posix.clsp` 以及 Easedit
的 C 声明已统一改成 `extern "C" { ... }` 块；`std/file.clsp` 现在只 `#include "libc.clsp"`
做兼容。顺带修了 `parse_top` 的右括号优先级：以前在 `import_ns`/namespace 里遇到
`extern "C" { ... }` 的 `}` 会先弹出 namespace，导致 `g_extern_c_block` 泄漏、后续普通
函数被误当 C ABI；现在先关闭 extern 块再关闭 namespace。`FILE` 不实现内部布局（它是
CRT/libc 私有类型，版本/平台相关）；`std/libc.clsp` 用 `alias FILE = ref void;` 记录
`FILE*` 是不透明指针，文件 I/O 声明统一使用 `FILE`（ABI 与 `ref void` 相同）。
`tests/file_io` 只包含 `std/libc.clsp` 也能用 `fgets`；正向 81/81、Easedit 70/70、
claspmake_clsp 自有 48/48、兼容 53/53。

**高层 File 用 OS 句柄而不是包装 FILE（2026-12-19）**：按需求，`std/libc.clsp` 保留
C stdio 的 `FILE/fopen/fgets` 直接绑定（不透明 `FILE = ref void`）；新增另一条路
`std/file.clsp` 的 `class File`，底层直接持有 OS 句柄：`std/os.c` 新增 `cm_file_open`/
`cm_file_read`/`cm_file_write`/`cm_file_close`/`cm_file_seek`/`cm_file_tell`/
`cm_file_size`/`cm_file_flush`。Windows 用 `CreateFileA/ReadFile/WriteFile/SetFilePointerEx/
GetFileSizeEx/FlushFileBuffers/CloseHandle`，POSIX 用 `open/read/write/lseek/fstat/fsync/close`
（fd 编码为 fd+1 以保留 NULL 为失败值）。`File` 提供读缓冲（8KB）、`read_byte`/`read_line`
（去 LF/CRLF、长行拼接、EOF 最后无换行行）、`read_all`、`write`/`write_str`/`write_line`、
`seek`（考虑未消费缓冲的逻辑位置）/`tell`/`size`/`flush`/`close`、EOF/error 状态；
便利函数 `read_file`/`write_file`。`tests/file_class`（stub.c include `std/os.c`）覆盖
写/追加/读行/长行/seek/tell/size/缺失文件错误，正向现为 82/82；`tools/os-selftest.c`
也覆盖纯 C 的 OS 文件句柄读写/seek/EOF。claspmake_clsp 自有 48/48、兼容 53/53。
EOF/错误语义：`open` 返回 bool，失败置 error_flag；`read_line` 只在 EOF 无字符或错误时
false；`write` 不设用户态写缓冲，`flush` 调 OS flush。

**TUI truecolor 调色板 + Easedit Dracula 主题（2026-12-19）**：`std/tui_core.clsp` 的 attr
扩为 flags bits0..2 / 前景 bits8..15 / 背景 bits16..23（`TUI_COLOR_MASK=255`，
`TUI_BG_SHIFT=16`；前景 shift=8 保持，所以 Easedit `ease_lua.c` 的 `n<<8` 不用改）。
新增全局 `tui_pal_r/g/b/set[256]` 和 `tui_define_rgb(id,r,g,b)`；`tui_emit_sgr` 对已注册 id
发 truecolor `38;2;r;g;b` / `48;2;r;g;b`，未注册 id 保持旧的 16 色 ANSI 码，所以其他 TUI
程序行为不变。Easedit 新增 `src/theme.clsp`（启动时 `ease_theme_apply()`）：背景
`#282a36`、当前行 `#2f3241`、选区/状态栏 `#44475a`、前景 `#f8f8f2`、行号 `#6272a4`，
并把 ANSI 1..16 映射到 Dracula 官方终端色；`editor.clsp` 的文本/行号/选区/状态栏/命令补全
全部改用主题 attr；`plugins/clasp_highlight.lua` 改为 Dracula 语义色（关键词粉、类型青、
修饰符亮紫粉、字面量绿、字符串黄、注释灰蓝），并实际给注释/字符串上色。真实 Windows
Terminal 截图确认观感；Easedit 测试更新 highlight 断言为 RGB 码后 70/70；clasp 正向 82/82。

**stdin/stdout/stderr 可直接使用 + extern "C" 外部数据符号（2026-12-19）**：用户写
`fgets(s, n, stdin)` 报 undeclared（UCRT 的 stdin 是宏 `__acrt_iob_func(0)` 不是链接
符号）。新增语法 `extern "C" var NAME: TYPE;`（仅声明、无初始化，GlobalVar 加
is_extern，Local 裸 C 名 `ir="@NAME"`；07_api 的 api_global 对外部符号生成
ExternalLinkage 无初始化 GlobalVariable 声明），用于 POSIX 的 `stdin/stdout/stderr`
真实数据符号。`std/libc.clsp` 末尾按平台提供：`_WIN32` 声明 `__acrt_iob_func(index)->FILE`
并 `#define stdin/out/err __acrt_iob_func(0/1/2)`；非 Windows 用 `extern "C" var`。
`tests/stdio_streams` 验证三个流非空及 `fprintf(stdout,...)`，正向 83/83；`_1` 恢复
`fgets(s, n, stdin)` 在 Windows 实测输入回显通过；Easedit 70/70、claspmake_clsp 48/48。

**File class 标准流（2026-12-19）**：`std/os.c` 加 `cm_file_stdin/stdout/stderr`（Windows
GetStdHandle(STD_INPUT/OUTPUT/ERROR_HANDLE)；POSIX 返回 fd+1 编码的 0/1/2）。
`File` 加 `owned` 标志和 `open_standard()`：`open_stdin()`/`open_stdout()`/`open_stderr()`
使用非拥有句柄，`close()` 只释放读缓冲并清空，不关 fd 0/1/2；路径 `open()` 仍拥有句柄。
Windows `cm_file_read` 把 `ReadFile` 的 `ERROR_BROKEN_PIPE`/`ERROR_HANDLE_EOF` 当 EOF
（匿名管道关闭不会返回成功 0 字节）；否则管道输入在结束时 error_flag 被置位。
`tests/file_std_streams` 用 `stdin.txt` + tests/run.ps1 的 stdin 重定向，验证
open_stdin/read_line/CRLF/EOF/无错、open_stdout/write_line、open_stderr；正向 84/84。
`_1` 改用 `File.open_stdin()` 读行，Claspfile 预构建 `std/os.c` 到 `os.obj` 并链接；
Windows 管道输入实测通过。

**cm_file_read 只做一次 read（2026-12-19）**：之前 `cm_file_read` 为了填满
`n` 字节而循环 `ReadFile`/`read`；在管道或交互式 stdin 上，第一次 `ReadFile` 只返回
当前可用的那一行，循环会继续等剩余 8191 字节，直到 EOF/Ctrl+C，导致 `File.read_line`
看起来“把全部行一次读进来且不实时输出”。现在 Windows 单次 `ReadFile`、POSIX 单次
`read`（仅 EINTR 重试），返回当前可用字节（0=EOF/-1=错误）；缓冲层需要更多时再调用。
`ERROR_BROKEN_PIPE`/`ERROR_HANDLE_EOF` 仍按 0（EOF）处理。`_1` 恢复单行 `fgets` 等价行为：
class File 的 `read_line` 调用一次后打印并退出；管道输入实测正常。正向 84/84。

**容器库重做（2026-12-19）**：`std/string.clsp` 不再基于 Vec<char>，改为显式
`data + n + cap` 的字节串（参考 klib kstring / Redis sds 的布局思想）：始终维护末尾 NUL，
但长度以 n 为准，因此嵌入 NUL 也可保存；`append_char`/`append_bytes`/`append_cstr`/
`append_string`/`append_int`/`set`/`truncate` 不再靠 pop 终止符实现，并新增
`capacity()`/`reserve(extra)`；支持自追加（按 data 指针判定浅拷贝别名）和 INT_MIN；
`string.clsp` 不再隐式 include `vec.clsp`（`tui_core` 显式 include Vec）。`std/vec.clsp`
保留三指针布局，新增 `is_empty()`/`reserve(want)`/`try_push(x)->bool`，push/init 分配失败
退出，try_push 失败保持旧缓冲；pop/get 仍是调用者保证下标/非空。`std/map.clsp` 保留
链式哈希表 + 裸键值 API，新增 3/4 负载自动 rehash（khash/stb_ds 风格增长）、`del`、
`free_map`、`int_del`，修正负 hash 索引（+nb 而非取绝对值）。新增回归
`tests/string_ds`（扩容、嵌入 NUL、自追加、clone、truncate、reserve、INT_MIN）、
`tests/map_grow`（5000 键 rehash/覆盖/删除/free）、`tests/vec_ds`（reserve/try_push）。
正向 87/87；Quill 用临时二进制 70/70（安装中的 quill.exe 被正在运行的编辑器锁住，
关闭后 clasp make 可更新）；claspmake_clsp 48/48、兼容 53/53。

**String 字段改名（2026-12-20）**：`String` 的 `n` 字段改成 `length`（`data/length/cap`），
`truncate` 参数改 `new_len`；仍在 `std/string.clsp` 内保持显式长度语义。正向 87/87；
`_1` 同步使用 `line.length`。`_1` 同时修复：`isspace` 取反、to_int 死循环/不乘 10/无符号处理、
忽略 EOF 的 while(true)、输出无换行；实测输入 12/48/49 输出 b < a / b < a / b == a。

**内建 any（2026-12-20）**：`TY_STRUCT` 形式的 16 字节内建装箱类型 `{i32 tag; i64 payload;}`
（Type.is_any；02_type.cpp `any_type()`；type_name/type_brief 显示 `any`，sym `$any`）。
`is_any_boxable()` 限定基本标量（bool/i8..i64/unsigned/float/double/rune）；parser 在变量
初始化、赋值、函数参数（coerce_call_args）、return、struct 字段初始化处隐式插入 scalar->any
转换（coerce_to_any），cast 处校验 any 只可显式拆到基本类型、非基本不可装箱。CIR 新增
CI_ANY_PACK/CI_ANY_UNPACK（cir_cast_to 特判），LLVM API lowering 直接打包 tag/payload；
unpack 经 lazy 生成的 `__clasp_any_check` 校验 tag，不匹配 abort；integer sign/zero extend、
f32/f64 bitcast、bool/rune/unsigned tag 均支持。`any` 是上下文类型名：is_type_start 见
同名局部变量时按变量处理（保住 tui_core 的 `var any: bool`）。限制：仅基本标量、无 RTTI/
tag 查询、不用于 extern "C"/C varargs。测试：`tests/any`（int/double/char/bool/float/uint/
long、函数参数返回、struct 字段、Vec<any>）；negative 新增 bad_any_unbox_implicit /
bad_any_to_struct / bad_any_pointer_box / bad_any_to_pointer。正向 88/88、negative 49/49；Quill 70/70、claspmake_clsp 48/48 + 兼容 53/53。

**sscan 初版与插件/文档同步（2026-12-20）**：`D:\ACM\__clasp\sscan` 实现基于内建 any 的
`sscan`（只支持 `{}` 风格：`{}`/`{:d}`/`{:ld}`/`{:u}`/`{:lu}`/`{:f}`/`{:c}`/`{:s}`/`{:b}`/
`{:x}`/`{:o}`，`{{`/`}}` 字面量；`%` 作为普通字面量）；`ScanResult` 存 `Vec<any>` 标量 +
独立字符串池，`sscan(source,fmt,ref(result))->int`，error 码 0/1/2/3；`clasp make run/test`
通过。DSH 插件 `dsh-file-input` 升 0.4.0：vendor/easedit 换成 vendor/quill（当前 Quill 二进制
+配置+插件），所有文案/代码/文档改 Quill，set_plugin(include:dsh-file-input) 已 applied；
`dsh-clasp-language-guide` 升 1.1.0：Quill、claspmake_clsp、any/新容器说明，已 applied。
docs: README/PROJECTS/SYNTAX 的 Easedit 改 Quill；BongoCat 10 个切片（含用 Vec 的 input_state）
与 third_party 3 个 clasp port 回归全部通过；C++ claspmake 仍保留未提交的 0.3.0 工作。
