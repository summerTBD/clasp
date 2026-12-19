# clasp — 语法参考

这是**语言表面**的唯一权威文档。设计理由见 `PHILOSOPHY.md`，为什么砍掉某些特性见
`DESIGN-LESSONS.md`，当前实现状态见 `HANDOFF.md`。

## 程序形状

- **一个目录 = 一个包**：目录里每个 `.clsp` 编成一个单元，共用一个命名空间；
- 每个成员文件必须以 `package <目录名>;` 开头；
- 恰好 1 个 `main()` → 可执行文件；0 个 → 库（只出 `.obj`）；2 个以上 → 报错；
- `main` 必须写在 `main.clsp` 里。
- `main` 可以像 C 一样接参数：`func main(const argc: int, const argv: ref ref char) -> int`

```powershell
clasp examples\hello -o hello.exe     # 编译一个包
```

## 声明

```c
var x: int;          // 声明,零初始化(标量、指针、结构体、数组都是)
var x: int = 42;     // 声明并初始化
const x: int = 42;   // 不可变;之后赋值会报错
constexpr x: int = 42; // 编译期常量(同时有只读存储)
constexpr WIDE: long = 3000000000; // 顶层 constexpr 类型可写;省略时默认 int
y := 42;             // 声明,类型由右值推导(必须是新名字)
const a := 42;       // 函数内:推断类型后不可变
x = 43;              // 赋值
var a: int[10];      // 定长数组,长度必须是编译期常量
var p: ref int;      // 指针
var pc: ref const int; // 指针,指向的数据只读
var q: ref void = null;  // void 指针
```

变量声明必须写 `var`、`const` 或 `constexpr` 前缀；裸 `x: T = ...` 和 C 风格的
`int x = 42;` 都已删除。函数**每个参数**都必须以 `const` 或 `var` 开头，例如
`func f(const a: int, var b: int)`；字段仍写 `name: type`，例如 `class C { x: int; }`。
`var` / `const` / `constexpr` / `readonly` / `pure` / `inline` 是关键字，不能当变量名。顶层全局变量
同样必须写 `var` 或 `const`（例如 `var g: int = 1;`）。

`=` 同时是初始化和赋值；`:=` 表示"新声明"，推断出来的是可变变量；函数内
`const a := expr` 推断类型并声明只读变量。
`<-` 和 `auto` 都已删除（前者和 `=`、后者和 `:=` 完全重合），解析器会提示改用哪个。

`const` 前缀修饰变量本身；`ref const T` 修饰指向的数据；数组的 `const` 作用于元素。
完整规则和例子见下一节“const、指针与数组”。

`@[...]` 是声明属性，写在声明前。既可以每组单独写，也可以逗号合写：

```c
@[public]
@[readonly]
@[inline]
func f(const a: int) -> int { ... }

@[readonly, inline]
func g(const a: int) -> int { ... }
```

属性名目前是 `public`、`private`、`pure`、`readonly`、`inline`、`always_inline`。`@` 不是 C 预处理指令，
所以来源文件仍能交给 `clang -E` 处理 `#include`/`#define`。

`constexpr` 只支持整数类型（含 `unsigned`、`char`、`short`、`int`、`long`）。顶层
`constexpr` 可以省略类型（默认 `int`）；函数内的 `constexpr` 必须写类型。

## 类型

| 类别 | 写法 |
| --- | --- |
| 整数 | `char`(1) `short`(2) `int`(4) `long`(8)，都可 `unsigned` |
| 浮点 | `float`(4) `double`(8) |
| 布尔 | `bool`（4 字节，赋值时归一化成 0/1） |
| 指针 | `ref T`、`ref const T`（指向只读数据） |
| 数组 | `T[N]`，定长数组（数组本身一维）；数组类型可 `alias`，函数参数可按 C 语义退化 |
| 聚合 | `struct S { ... };`（C 数据）、`union U { ... };`（C 联合）、`class C { ... };` |
| 函数指针 | `fn(T, U) -> R` |
| 别名 | `alias Name = T;` |
| 从表达式取类型 | `typeof(expr) y` |
| 原始字节 | `byte`（`uint8` 的别名，无符号 1 字节） |
| Unicode | `rune`（4 字节 Unicode scalar；独立类型，不是 `uint32` 别名） |

`sizeof(T)`、`sizeof expr`、`(int)x` 强转都可用。

`int`、`long`、`bool` 等是 clasp 的固定语义类型（`long` 固定 8 字节，`bool` 固定 4 字节），
不随目标平台改变。

### union

`union` 是与 C 兼容的联合类型，必须具名；字段全部从 offset 0 开始，size 是最大字段
（按对齐取整），align 是最大字段对齐：

```clasp
union U {
    i: int;
    f: float;
    b: byte;
};

struct Mix { tag: int; u: U; tail: byte; };
class Holder { u: U; x: int; };     // union 可以作为 struct/class 字段
```

- 没有运行时 tag，也没有 active-member 检查；读哪个字段就是按那个字段解释同一块内存；
- union 不能有方法；不能泛型；不能声明在 namespace 里；目前只支持具名 union，匿名
  union/匿名 struct 尚未支持；
- union 可以出现在 `struct` 字段里，也可以出现在 `class` 字段里（class 本身仍走
  LLVM 聚合 ABI）；按值传参/返回走和 C struct 相同的 MS x64 大小分类；
- 文本/API 后端都用显式的“带对齐的字节载体”表示 union/打包记录，成员地址按字段的
  实际 offset 计算，而不是 LLVM 的自然 struct 字段布局。

### pack / align

记录级属性写在 `struct`/`union` 前（`class` 不支持）：

```clasp
@[packed] struct P { a: byte; b: int; c: byte; };       // 等价 pack(1)
@[pack(4)] struct Q { a: byte; b: long; c: byte; };    // 字段对齐上限 4
@[align(16)] struct A { x: int; };                     // 记录对齐至少 16
```

- `@[packed]` / `@[pack(N)]`：N 必须是正 2 的幂；字段实际对齐取 `min(field.align, N)`，
  union 同样按最大字段 size；packed 结构体允许字段处于非自然对齐 offset；
- `@[align(N)]`：N 必须是 1..16 的 2 的幂，提升记录最终对齐，size 按该对齐取整；
- 只支持记录级 pack/align，不支持字段级 alignas，也不直接解析 `#pragma pack` 源码；
  `tools/cbindgen.py` 会读取 clang 的 record layout 并为 `#pragma pack`、packed、
  aligned 记录生成相应 `@[pack(N)]` / `@[packed]` / `@[align(N)]`；
- C ABI 的 size/align 已按 pack 重新计算；packed 大小不是 1/2/4/8 的 struct 仍走
  指针/sret，和 C 的目标规则一致。

### rune 与 UTF-8

`char` 是 1 字节的 C/ASCII 字符类型，**不等于 Unicode 字符**；`byte` 是 8 位原始字节；
`rune` 是独立的 Unicode scalar value 类型（4 字节，合法范围 `0..0x10FFFF` 且不含代理区）。

```clasp
var r: rune = '\u{4F60}';   // U+4F60 你
var s: ref char = "A你😀";  // UTF-8 字节串，仍是 ref char
```

- `'a'` 是 `char`；`'\u{HEX}'` 是 `rune` 字面量；非 ASCII 的单引号 char 字面量会报错；
- `rune` 与 `char`、`byte`、`uint32` 之间没有隐式转换；显式 `(uint32)r` 可读回码点，
  `(rune)uint32` 是未校验的强制转换（和 C cast 一样），需要验证时用 `std/utf8`；
- `rune` 不是 C ABI 类型：`extern "C"` 不能按值接收/返回 `rune`，`struct` 字段也不能是
  `rune`（C struct 要保持 C 布局）；跨 C 边界用 `c_uint`/`uint32` 并显式转换；
- `rune` 可以放进 `class` 字段、数组、泛型；`std/utf8.clsp` 的 `Utf8Step` 因此是 class。

`std/utf8.clsp` 提供：

```clasp
#include "std/utf8.clsp"

class Utf8Step { value: rune; bytes: int; valid: bool; };
func utf8_next(const s: ref const char, const len: long, const pos: long) -> Utf8Step;
func utf8_encode(const r: rune, const out: ref char, const cap: long) -> int;
func utf8_count(const s: ref const char, const len: long) -> long;
func utf8_validate(const s: ref const char, const len: long) -> bool;
func utf8_is_scalar(const r: rune) -> bool;
```

UTF-8 函数接受显式字节长度，不要求 NUL（所以可以处理带 0 的字符串）；非法序列返回
`valid=false, bytes=1`，截断序列同样按 1 字节跳过。`utf8_encode` 对非法 scalar 或容量
不足返回 0，不做部分写入。字符串长度仍是**字节数**；Unicode 归一化和 grapheme cluster
不在核心类型里，显示宽度由 std/TUI 工具层单独处理。

显示宽度由刚生成的 `std/unicode_width.clsp` 提供：`unicode_width(r: rune)` 对
Mn/Me/Cf 返回 0、East Asian Wide/Fullwidth 返回 2、其余返回 1。

grapheme cluster 由 `std/grapheme.clsp` 处理（UAX #29，Unicode 15.0）：

```clasp
#include "std/grapheme.clsp"

func grapheme_next(const s: ref const char, const len: long, const pos: long) -> long;
func grapheme_prev(const s: ref const char, const len: long, const pos: long) -> long;
func grapheme_count(const s: ref const char, const len: long) -> long;
func grapheme_width(const s: ref const char, const len: long, const pos: long) -> int;
```

`std/tui_core.clsp` 的 `Screen.put_n` 按 cluster 写入 cell（Cell 可存整簇字节）；
Easedit 的 `TextBuf.next_pos`/`prev_pos` 是 cluster 边界，`cluster_width` +
`render_text` 按整簇绘制，左右移动、退格、删除和普通模式的删除都按 grapheme 工作。
ZWJ emoji、regional-indicator 国旗、keycap、Hangul jamo 和组合字符均已覆盖；
Unicode 15.0 不包含 GB9c（Indic conjunct），因此未实现该规则。

### volatile

`volatile` 是类型限定符，写在类型前：

```clasp
var mmio: volatile int;
var p: ref volatile int;
var q: ref const volatile int;
```

- 每次读写 volatile 对象都生成 LLVM `load volatile` / `store volatile`（结构体拷贝用
  volatile memcpy），文本/API 两个后端都保留；
- `volatile` 不改变 size、align、函数符号或 C ABI；`extern "C"` 可用
  `ref volatile int`（对应 C 的 `volatile int *`），按值参数顶层 `volatile` 也可以；
- 指针只允许加限定（`ref int` → `ref volatile int`），不能隐式丢掉 volatile；
  显式 cast 可以，就像 C；
- `volatile` 是访问可见性，不是原子性；`@[pure]` / `@[readonly]` 不能使用任何
  volatile 类型（volatile 访问是副作用）。

### atomic 操作

原子操作是编译器内建函数，不用声明、不引入 `_Atomic` 存储类型：

```clasp
#include "std/atomic.clsp"

var x: int = 1;
var v: int = atomic_load(ref(x), ATOMIC_ACQUIRE);
atomic_store(ref(x), v + 1, ATOMIC_RELEASE);
var old: int = atomic_fetch_add(ref(x), 3, ATOMIC_ACQ_REL);
var old2: int = atomic_exchange(ref(x), 10, ATOMIC_SEQ_CST);
var ok: bool = atomic_compare_exchange(ref(x), 10, 11, ATOMIC_SEQ_CST);
```

- 支持 `atomic_load`、`atomic_store`、`atomic_fetch_add`、`atomic_exchange`、
  `atomic_compare_exchange`；
- `std/atomic.clsp` 提供 C `memory_order` 编号的常量：
  `ATOMIC_RELAXED=0`、`ATOMIC_ACQUIRE=2`、`ATOMIC_RELEASE=3`、`ATOMIC_ACQ_REL=4`、
  `ATOMIC_SEQ_CST=5`（`ATOMIC_CONSUME=1` 存在但暂不支持）；
- 当前只支持非 bool 的整数类型（包括 char/short/int/long 的无符号形式）；
  不支持指针原子、rune、浮点、聚合，也不支持 `volatile` + atomic 组合；
- `atomic_compare_exchange` 的 expected 是按值传入，返回 bool；失败时不回写旧值
  （不是 C 的 `_Atomic` 指针 expected 协议）；
- 这些操作对普通整数内存发射 LLVM `load atomic` / `store atomic` / `atomicrmw` /
  `cmpxchg`，不改变 `int` / `long` 的布局或 C ABI；要和 C 的 `_Atomic T` 互操作需要
  另设目标相关 `c_atomic_*` 类型，目前未提供。

### C ABI 类型

跟 C 头文件/外部函数对接时用 `c_*` 内置别名；它们按**目标 C ABI** 解析，实际仍是同一个底层
整数/浮点类型，不是包装类型：

| 组 | 类型 |
| --- | --- |
| C 有符号整数 | `c_schar` `c_short` `c_int` `c_long` `c_longlong` |
| C 无符号整数 | `c_uchar` `c_ushort` `c_uint` `c_ulong` `c_ulonglong` |
| C 字符/布尔 | `c_char` `c_bool` |
| C 浮点 | `c_float` `c_double` |
| 目标尺寸 | `c_size_t` `c_ssize_t` `c_ptrdiff_t` |

所有目标数据都在前端的 `TargetAbi` 表中；当前目标：
`x86_64-pc-windows-msvc`（`--target windows-x64`）与
`x86_64-unknown-linux-gnu` / `x86_64-linux-gnu` / `x86_64-linux-musl` / `linux-x64`。
Windows 下：
`c_int`=i32、`c_long`=i32、`c_ulong`=u32、`c_size_t`=u64、`c_ssize_t`=i64、
`c_ptrdiff_t`=i64；Linux x86-64 下 `c_long`/`c_ulong` 是 64 位，其余标量尺寸相同。
`c_bool` 是 1 字节的 0/1 布尔（不是 4 字节 clasp `bool`），赋值时归一化为 0/1。
宿主机默认目标在 Windows 是 MS x64、在 Linux 是 `x86_64-unknown-linux-gnu`；
也可用 `CLASP_TARGET` 或 `--target` 指定。

`c_char` 是 C 的 plain char（符号性按目标）；要明确符号时用 `c_schar`/`c_uchar`。
没有 `c_void` / `c_void_p` / `c_char_p`：C 指针仍写 `ref void` / `ref char`。
`c_longdouble` 目前没有，因为 clasp 只有 f32/f64。`c_*` 名字是内置类型名，不能被用户
`class` / `struct` / `alias` / `enum` 重定义。

## const、指针与数组

### 三类 const 写在不同位置

```c
var p:  ref int;              // p 可重新指向，指向的数据可写
var pc: ref const int;        // pc 可重新指向，指向的数据只读
const p1: ref int = ...;      // p1 不能重新指向，指向的数据可写
const p2: ref const int = ...; // p2 不能重新指向，指向的数据也只读
```

- **变量本身的 const**：写在声明前缀上。`const p: ref int` 里 `p` 是只读指针，
  不是“指向只读数据的指针”；它指向的数据仍然可写。
- **指向数据的 const**：写在类型里、`ref` 的后面：`ref const T`。
- 注意 `const ref T` 不是合法类型。类型位置只认 `ref const T`；`const` 前缀只能放在
  变量声明前（`const p: ref T`）。`const` 类型属性只能加在 `ref` 后。
- 带 const 的值不能赋值、`++`/`--` 或 `+=` 这类修改；`constexpr` 同样是只读的。

### 指针隐式转换

```c
var x: int;
var p: ref int = ref(x);
var q: ref const int = p;       // 允许：给指向的数据加一层 const
// var r: ref int = q;          // 报错：会去掉 const
var r: ref int = (ref int)q;    // 允许：显式强转
```

- 目标指向的数据是 `const` 时，可以安全地隐式接收：`ref int` → `ref const int`。
- 目标不指向 const 时，两边的 const 层次必须完全一致；不一致必须显式强转。
- “加 const”只对**最外一层指向数据**免费；更深层指针的 const 形状不一致也要强转：
  例如 `ref ref int` 不能直接初始化 `ref ref const int`。
- 结构体也有 const 传播：`const s: S; s.x = 2;`、`s.inner.x = 2;` 都会报错；
  `var t: S = s;` 这种值拷贝仍然允许（顶层 const 不阻止拷贝）。
- 显式强转可以去掉 const，例如 `(ref int)const_ptr`；这是绕过检查的唯一办法。

### 数组

```c
var a: int[3] = {1, 2, 3};      // 元素可写
const ca: int[3] = {4, 5, 6};   // 元素只读

var p: ref int = a;             // 数组退化成指向首元素的指针
var q: ref const int = a;       // 允许：加 const
var r: ref const int = ca;      // 允许
// var s: ref int = ca;         // 报错：const 数组不能直接给可写指针
```

- 数组是一维定长类型 `T[N]`，长度必须是编译期常量；`const a: T[N]` 让**元素**只读，
  和 C 一致。
- 数组在初始化、赋值、传参和返回的指针位置退化为指向首元素的指针。函数参数可以写
  `ref T` / `ref const T`，也可以写 C 风格的数组参数（见下），调用时可以直接传数组；
  ABI 与 C 的 `T *` / `const T *` 相同。
- 数组不能整体赋值或拷贝；初始化只能写 `{ ... }` 或省略初始化（零填充）。例如
  `var b: int[3] = a;` 和 `b = a;` 都报错。
- `const` 结构体里的数组字段也按元素只读处理：`const s: S; s.arr[0] = 1;` 报错。
- 数组类型可以起别名：`alias Row = int[3];`。`ref Row` 就是指向 `int[3]` 的指针，
  `p[i][j]` 按行访问；`ref char[4]` 仍然是“4 个 `ref char` 的数组”，两者不要混淆。
- 函数参数支持 C 的数组声明形式：`const rows: int[][3]` 退化为指向 `int[3]` 的指针，
  `const rows: int[4][3]` 也同样退化（最外层长度在参数类型里不参与 ABI）；最外层允许空 `[]`，
  后续维度必须有长度。内部调用时 `rows[i][j]` 正常访问。C 侧的函数签名
  `void f(int rows[][3], ...)` 与 clasp 侧的 `f(const rows: int[][3], ...)` ABI 相同。

## 函数

```c
add(const a: int, const b: int) -> int { return a + b; }
```

每个**有返回类型**的函数都有一个隐式的 `__ret`（Nim 风格），初值二进制零：

```c
func sum_to(const n: int) -> int {
    i := 0;
    while (i <= n) { __ret = __ret + i; i += 1; }
    // 走到结尾 = return __ret
}

func f() -> int { __ret = 1; defer __ret = 2; return; }   // 返回 2
```

- `return expr` ≡ `__ret = expr; return`；
- 裸 `return;` ≡ `return __ret`；
- 用到 `__ret` 的函数可以走到结尾（返回它）；没用到的函数仍然要求所有路径 `return`；
- **没有**"最后一个表达式隐式返回"——那会把控制流藏起来。

`__ret` 是保留名，不能拿来声明变量。

### readonly / pure / inline

`@[readonly]` 和 `@[pure]` 是两档语法纯度检查，`@[inline]` 只是独立的优化提示；
`@[always_inline]` 是它的显式同义写法（当前两个属性都发 LLVM `alwaysinline`）。

| 档位 | 属性 | 允许 | LLVM 属性 |
| --- | --- | --- | --- |
| A：readonly 弱纯 | `@[readonly]` | 读深层 const 指针指向的数据；无对外可见写入；不保证引用透明 | `memory(read)` |
| B：value pure 值纯 | `@[pure]` | 只看参数值；无指针、无外部内存访问；不保证终止或排除 UB | `memory(none)` |

```c
@[pure] func add(const a: int, const b: int) -> int {
    var c: int = a + b;
    c = c + 1;
    return c;                       // 栈局部 var 允许修改，只要不逃逸
}

@[readonly] func sum(const p: ref const int, const n: int) -> int {
    var i: int = 0;
    var s: int = 0;
    while (i < n) { s = s + p[i]; i = i + 1; }
    return s;
}

@[inline] func inc(const a: int) -> int { return a + 1; }
@[readonly, inline] func dec(const a: int) -> int { return a - 1; }
@[pure] declare later(const n: int) -> int; // 前向声明;定义必须同档或更高
```

- 每个参数都必须显式写 `const` 或 `var`（包括方法接收者 `this`）。`readonly`/`pure`
  函数的每个参数都必须是 `const`；`var` 参数不能用于这两档。
- `readonly` 的指针类型必须**递归 const**：`const p: ref const int` 可以，嵌套指针每一层都要
  `ref const`（例如 `const p: ref const ref const int`）；结构体/类字段里递归出现的指针也受
  同一规则约束。只写一层 `ref const` 不够时编译器会报错。
- `pure` 的每个类型都必须递归**不含指针**：不能用 `ref`、函数指针类型、接口值、带 `this`
  的方法，也不能用含指针字段的 class/struct/数组元素。因此 `pure` 方法不可能存在；方法和接口
  方法如要声明纯度只能用 `readonly`（或保持默认的普通方法）。
- 字符串字面量的静态类型是 `ref char`（可变目标），所以既不满足 `readonly` 的递归 const，
  也不满足 `pure` 的无指针；`readonly`/`pure` 函数体内不能直接写字符串字面量。需要字符串时
  从普通函数传入 `const s: ref const char`。
- A1：`readonly`/`pure` 函数内的栈局部变量可以写 `var` 并赋值，但地址一旦被取走、或数组退化
  为指针传入调用，编译器就把它视为逃逸并要求改成 `const`；参数始终是 `const`。这两档不能访问
  非 `constexpr` 的全局变量或静态变量。
- A2/A3 与 B1/B2：`readonly` 用递归 const 指针并禁止写入；`readonly` 和 `pure` 都禁止
  volatile 类型和 atomic 操作（它们是副作用）；`pure` 还递归禁止指针并禁止内联汇编
  （内联汇编目前没有）。
- 两档共同遵守 **P1/P2/P3**：
  - **P1 作用域**：只能访问参数和内部局部绑定；全局变量只允许 `constexpr`，并在两档函数里
    折叠成字面量（不会生成对全局存储的 load）。
  - **P2 调用闭合**：只能调用同档或更高档函数：`readonly` 可调用 `readonly`/`pure`，
    `pure` 只能调用 `pure`；普通函数、函数指针/间接调用都拒绝。接口方法须声明 `readonly`，
    所有 `impl` 实现也须是 `readonly`；`pure` 接口方法不存在。
  - **P3 禁止去常转换**：显式 cast 不得丢弃指针目标上的任何一层 `const`；普通值/数字转换不受
    影响。隐式转换仍按类型系统只允许加 const。
- 检查是语法/绑定层的保守检查：不做别名分析，A1 以“地址是否被取/数组是否退化”判定逃逸。
  `readonly` 的接口值按不透明句柄处理（其内部 `self`/`vt` 指针不参与递归 const 检查），但接口
  方法的可见调用仍受 P2 档位约束。`@[pure] extern` 是信任声明（假设被声明的 C 函数确实无读写）。
- 代码生成：`readonly` 发 LLVM `memory(read)`，`pure` 发 `memory(none)`，`inline` 发
  `alwaysinline`。文本和 API 后端都支持。
- `pure` / `readonly` / `inline` 仍是保留名，不能当变量名；声明属性统一用 `@[...]`。

### 块表达式 `value { ... }`

块可以是一个值，来源是块里赋给 `__ret` 的值：

```c
x := value {
    __ret: int;             // 第一句必须是声明:类型 + "这里花了一个槽"
    __ret = 2;
    __ret = __ret * 3;      // x == 6
};
```

块**必须**以 `__ret: <type>;` 开头——类型写在源码里（不做推断），声明顺带把它零初始化，
所以"读一个还没赋值的 `__ret`"是确定的 0，不用猜。块里不能 `return`；
`defer` 照常工作；嵌套时 `__ret` 属于最内层的块。

## defer

```c
defer fclose(f);       // 离开当前作用域时执行
```

- **作用域级**（最近的 `{}`），不是函数级；
- 逆序执行；块结束、`return`、`break`、`continue` 都会展开；
- 表达式在**离开时**求值（Zig 语义），不是登记时捕获；
- **零运行时开销**：只是把语句抄到每个出口前面，代价只在代码体积；
- 里面不能写 `return`/`break`/`continue`/`defer`。

## 语句

```c
if cond { ... } else { ... }
while cond { ... }
for (init; cond; step) { ... }
do { ... } while cond;
break; continue;
return expr;  return;
defer stmt;
switch (x) { case cond: ...; default: ...; }   // 条件式 switch,展开成 if 链
{ ... }                                        // 新作用域
```

条件两侧的括号可写可不写（`if (x)` 也认）。

## 表达式

```c
a + b   a - b   a * b   a / b   a % b
a & b   a | b   a ^ b   ~a   a << n   a >> n
a == b  a != b  a < b   a <= b  a > b  a >= b
a && b  a || b          // 短路
-a      !a              // !a 等价于 (a == 0)
cond ? x : y
a[i]                    // 数组和指针
p.field                 // 成员访问一律 .，指针自动解引用（没有 ->）
f(args)   obj.method(args)
```

`&&` / `||` 用临时槽实现（没有 phi）；三目同理。

## 类

```c
class Point {
    x: int;
    y: int;

    /* 接收者也是参数，必须写 const/var；只读对象用 ref const，const this: ref Point 仍可改字段 */
    func sum(const this: ref const Point) -> int { return this.x + this.y; }
};
```

- 方法降级成普通函数：`Point$sum(ptr %this, ...)`；
- 不同类可以同名方法，不会冲突；
- **没有构造函数，也没有析构函数**：结构体就是字节，赋值/初始化都是逐字节拷贝（C 语义）。
  要释放资源就自己写函数并自己调用（和 C 一样，写 `handle_close(&h)` 这种）。
- `struct` 是 **C struct**：布局、字段偏移、按值传递和 C 完全一致（只是语法不是 C），
  不能有方法（包括 `S::method` 这种类外定义），不能 `impl` 接口，也不当 namespace 用；
  按值传参/返回在所有函数里都按 C ABI；字段只能是 C 可见值类型（class/interface 按值不能做字段，
  指针可以）；可以写 `@[public]` 把类型导出给 import 方；
  `class` 是语言内部用的（方法、泛型、接口），默认 internal 链接。
- 类型（class/struct/interface/泛型类/alias/enum）默认只在本包可见；import 方访问必须
  `@[public]`。`@[private]` 或省略属性都是包内可见。类型里的方法/字段没有单独可见性：
  类型公开后，它的成员也都能被 import 方使用。

## 泛型类

```c
class Box<T> {
    v: T;
    func set(const this: ref Box<T>, const x: T) -> void { this.v = x; }
    func get(const this: ref const Box<T>) -> T { return this.v; }
};

var b: Box<int>;
b.set(7);
var c: Box<Box<int>>;      // 嵌套:>> 自动拆成两个闭合
```

- 只有类能带类型参数；类型参数只出现在类型位置（字段、参数、返回值）；
- 实例化是**显式**的：必须写 `Box<int>`，没有推导；
- 编译期把类体按 `T` 的绑定**重新解析一遍**，得到普通类 `Box$i32`；
  两个后端照常处理，没有第二套 IR；
- 泛型定义在解析完整个包后、代码生成前会先用占位 T 做一次**定义时预检**：名字/函数
  解析、参数和返回类型、return 路径、约束方法调用、泛型类方法体和纯度签名都在定义处报错；
  即使从未被实例化也会检查。具体 `T` 是否实现约束等依赖实参的检查仍在实例化时报错；
- 方法接收者和其他参数一样必须写 `const`/`var`；可以写完整类型
  `const this: ref Box<T>`，也可以省略 `this` 后面的类型 `const this`；
- 约束写在头的后面、`{` 前面，放进方括号：
  `class Box<T> where [T: Ord] { ... }`（在 `<...>` 里写 `T:` 会被拒绝）。
  `where [T: Ord, T: Show]` 可以重复同一个参数，给一个 T 加多条约束。

泛型函数：类型参数从实参推导（不能写 `max<int>(...)`）：

```c
func max<T>(const a: T, const b: T) -> T where [T: Ord] {
    if (a.cmp(b) < 0) { return b; }
    return a;
}
max(3, 9);                 // T = int,实例化成 max$i32
```

- `where [T: I]` 中的 `I` 是接口；实例化时检查 `impl I for 实际类型`，
  没有就报错在**使用点**（`max requires T: Ord, but class Foo does not implement Ord`）；
- 泛型体里的 `a.cmp(b)`（a 的类型是带约束的 T）静态解析到 `类型$接口$方法`，
  不走 vtable；接收者是值还是 `ref T` 都行；
- 签名模式里暂不支持 `Vec<T>` 这种"用未确定的 T 去实例化泛型类"；
  函数体里可以（那时 T 已经绑定了）；
- 还没有：显式类型实参、特化、值参数（`N` 这类编译期整数）。

## 接口

```c
interface Shape {
    func area(const this) -> int;
};

impl Shape for Square {
    func area(const this: ref const Square) -> int { return this.side * this.side; }
};
```

接口值是两个机器字 `{ self, vt }`；每个 `impl` 生成一张 vtable 和一个 `Square_as_Shape`。
`impl` 里的方法签名必须和接口声明完全一致（返回类型、参数个数和类型），少一个都编译不过。
`impl` 的目标可以是类、别名，或内建类型（`impl Ord for int { ... }`）。

接口签名里可以写 `Self`（表示实现类型）：

```c
interface Ord {
    func cmp(const this, const other: Self) -> int;
};

impl Ord for int {
    func cmp(const this: ref const int, const other: int) -> int { ... }
};
```

带 `Self` 参数/返回的方法**不是对象安全的**：通过接口值调用会报错，
只能经泛型约束静态调用（和 Rust 的 `dyn` 限制一样）。

**隐式转换**：类值出现在期望接口的位置时，自动插入 `X_as_I(&x)`——

```c
var sh: Shape = q;      // q: Sq
sh = r;                 // 赋值
describe(q);            // 实参
return q;               // 返回值
```

检查点只有转换处：没写 `impl` 就报 `class Sq does not implement interface Shape`。
接口里存的是 `self` 指针，**对象必须活得比接口长**（和 C 存指针一样，编译器不延长生命周期）。

## extern "C"

外部 C 函数必须写 ABI。结构体按目标规则降级：

- **MS x64**：1/2/4/8 字节 → 同宽整数寄存器；其它大小 → 调用方复制传指针；大结构体返回 → sret。
- **SysV x86-64**：`<=16` 字节的聚合值保留为 LLVM 聚合类型，由 LLVM x86 后端按整数/SSE
  eightbyte 分类；`>16` 字节参数用 `byval` 指针、返回值用 `sret` 隐藏指针。
  目前按大小分流，packed/非自然对齐结构体的 SysV MEMORY 类别尚未细分。

```c
extern "C" printf(const fmt: ref char, ...) -> int;
extern "C" malloc(const n: c_size_t) -> ref void;
extern "C" GetWindowLongA(const hwnd: ref void, const index: c_int) -> c_long;

extern "C" {                            // 块形式:里面都是 C ABI
    InitWindow(const w: int, const h: int, const title: ref char) -> void;
    my_callback(const x: int) -> int { return x * 2; } // 也能写定义,给 C 侧回调
}
```

块形式也可以写在 `namespace` / `import_ns` 里（例如被 import 的包包含 `std/libc.clsp`），
解析器会先关闭最近打开的 `extern "C"` 块，再关闭 namespace。

C 的 `FILE` 是不透明类型，不在 clasp 里重定义其布局；`std/libc.clsp` 用
`alias FILE = ref void` 表示 C 的 `FILE*`，文件 I/O 声明统一写 `FILE` 参数/返回值。

外部 C **数据**符号用 `extern "C" var NAME: TYPE;` 声明（只有声明，不分配存储，
符号名保持裸 C 名），例如 POSIX libc 的 `extern "C" var stdin: FILE;`。
`std/libc.clsp` 已处理平台差异：Windows UCRT 的 `stdin/stdout/stderr` 实际是
`__acrt_iob_func(0/1/2)` 宏，POSIX 则是真实数据符号，因此两端用户代码都可以直接写
`fgets(s, n, stdin)` / `fprintf(stdout, ...)`。

### `any`：内建的基本类型装箱值

`any` 是一个按值保存的 16 字节聚合（内部布局 `{ i32 tag; i64 payload; }`，对齐 8），
不是接口也不是 C 的 `void*`。第一版只支持**基本标量类型**：
`bool`、`char`/`byte`/`unsigned char`、`short`/`unsigned short`、
`int`/`unsigned int`、`long`/`unsigned long`、`float`、`double`、`rune`。
指针、数组、`struct`、`class` 和 `void` 都不能装箱（第一版有意限制）。

```clasp
var a: any = 42;           // 隐式装箱 int
var b: any = 3.5;          // 隐式装箱 double
var n: int = (int)a;       // 必须显式拆箱
var d: double = (double)b;
```

- `T -> any` 在变量初始化、赋值、函数参数、返回值、struct 字段初始化处**隐式**进行；
- `any -> T` 只能写显式 cast `(T)expr`，且 `T` 只能是上述基本类型；
- 运行时检查 tag：把装 `double` 的 `any` cast 成 `(int)` 会触发 trap（`abort`），
  不会把 payload 当另一种类型解释；需要数值转换时先拆箱再做普通 cast：
  `(int)(double)a`。拆箱必须匹配装箱时的同一基本类型（`any` 装 `int` 时不能直接 `(long)a`）；
- `any` 隐式转回基本类型、`any` 转指针/struct/class/数组、把非基本类型装箱，都是编译错误；
- `any` 是上下文类型名：局部变量仍然可以叫 `any`（例如 `var any: bool`），
  有同名局部变量时表达式里的 `any` 指的是变量；类型位置 `x: any` 仍表示内建类型；
- `sizeof(any) == 16`；`Vec<any>` 等按字节复制/搬运的泛型容器可以使用；
- **不要**把 `any` 直接传给 C 变参函数或 `extern "C"` 签名；需要先显式拆箱成基本类型。

注意 clasp 的字符/布尔字面量（`'x'`、`true`）按整数类型处理，所以
`var a: any = 'x'` 装进去的是 `int`；想装成 `char` 应写 `var c: char = 'x'; var a: any = c;`。
`any` 目前没有内建的 tag 查询/打印；内部字段名不作为稳定 API。

**C struct 在所有函数里都按 C ABI 传参/返回**（不只 `extern "C"` 边界；大小 1/2/4/8 走整数，
其它走指针 / sret）。class/interface 按值仍是 LLVM 聚合值，且不能跨 C 边界按值传递。

`extern "C"` 的签名只能按值使用内建类型和 `struct`；`class`/接口按值出现在 C ABI 签名里会
报错（要传就用 `ref` 指针，class 是语言内部类型）。`struct` 可以按值、按 sret 和 C 互通。

## 符号名（函数修饰）

- **所有 clasp 自己生成的函数符号都以 `$` 开头**：每个名字段是 `$<标识符>`，
  类型参数段是 `$$<长度>_<类型 key>` 并统一放在最后。源码标识符里写不出 `$`，
  所以 clasp 符号永远不会和 C 的裸符号名冲突。全局变量和静态局部变量也用 `$` 符号
  （静态局部是 internal；`@[public]` 全局变量导出成 `$name`）。
- `extern "C"` 的函数：**裸原名，不修饰**（C ABI）；`main` 也是裸名——仅有的例外。
  旧式 `extern int printf(...)` 声明已经移除，所有外部 C 函数都必须写 `extern "C"`。
- `@[public]` 函数：对外导出（和 `extern` 一样是入口），但符号仍然是 `$` 命名空间里的
  `$...`（顶层 `$func`，命名空间里 `$ns$func`），所以不会占 C 的符号名。
- 其余函数、方法、impl 方法、泛型实例、`as` 包装默认是 **internal 链接**
  （不出现在对外符号表里）。

| 写法 | 符号 |
| --- | --- |
| `func max<T>` 的 `max<int>` | `$max$$3_i32` |
| `Box<int>` 的方法 `push` | `$Box$push$$3_i32` |
| `Box<Box<int>>` 的方法 `push` | `$Box$push$$11_$Box$$3_i32` |
| `Box<struct Q>` 的方法 `push` | `$Box$push$$1_Q` |
| `Box<class P>` 的方法 `push` | `$Box$push$$2_$P` |
| `impl Ord for int` 的 `cmp` / vtbl | `$$3_i32$Ord$cmp` / `$$3_i32$Ord$vtbl` |
| `impl Ord for P` 的 `cmp` / vtbl | `$$2_$P$Ord$cmp` / `$$2_$P$Ord$vtbl` |
| `impl Ord for int` 的 `as` 包装 | 源码名 `i32_as_Ord`，符号 `$i32_as_Ord`（内部链接） |
| `namespace util { func twice }` | `$util$twice` |
| `Point` 的方法 `sum` | `$Point$sum` |
| `namespace ns { class C { func get } }` 的方法 | `$ns$C$get` |
| `Box<ns::C>` 的方法 | `$Box$get$$5_$ns$C` |

类型 key 是自定界的编码：

- 内建：`i8 u8 i16 u16 i32 u32 i64 u64 f32 f64 bool char void`
- **struct：根包用原样名字（`Q`），被 import 的包里加包前缀（`pkg$Q`）**
- **class / 接口：编译器内部名 `$<namespace 路径>$<名字>`**（顶层 `$P` / `$Ord`，
  `namespace ns` 里的 `class C` 是 `$ns$C`）
- 泛型类实例：`$<基名>` + 每个类型参数段（`Box<int>` → `$Box$$3_i32`，
  `Box<Box<int>>` → `$Box$$11_$Box$$3_i32`）
- 构造类型用带点的标签（源码标识符里没有 `.`）：指针 `ptr.$$<len>_<key>`、
  数组 `arr.<len>.$$<len>_<key>`、函数 `fn.<参数个数>.$$<len>_<返回 key>$$<len>_<参数 key>...`

因为**没有函数重载**，符号里**不编码参数类型和返回类型**。源码标识符里写不出 `$`，
所以 `$$` 只可能来自编译器。

`struct` 是 **C struct**：布局、按值传递、字段偏移和 C 完全一致（只是语法不是 C），
在根包里名字仍是原名（LLVM 类型 `%Q`、类型 key `Q`）；在 import 的包里会带包前缀
（LLVM 类型 `%pkg$Q`），但不能声明在用户手写 namespace 里。class 的特殊行为它完全没有：
不能有方法（类内和 `S::method` 都报错）、不能 `impl` 接口、不能泛型（`struct S<T>` 报错）、
不能声明在用户手写 namespace 里；跨包引用需 `@[public]`。字段只能是 C 可见的值类型：内建、struct、
数组（元素也合法）、指针和函数指针；class/interface **按值**不能做字段（指针作为不透明句柄可以）。
按值传参/返回在所有函数里都按 C ABI（和 `extern "C"` 完全一致）。`class`/接口是语言内部用的，内部名带 namespace 路径和 `$`
（LLVM 类型 `%$ns$C`），默认内部链接；源码里用 `ns::C` 引用。错误信息里泛型实例显示成
`class Box<int>` / `struct Q` 这种可读形式。

## 包与 `import`

一个目录就是一个 package；目录里所有文件必须声明同一个 `package` 名，但 package 名不强制
等于目录名。包内源码仍然写不带包前缀的名字，例如在 `mathlib` 里函数可以直接用
`Pair`、`BONUS`。跨包时，函数、class、interface、struct、全局变量、别名和枚举都放进
**包声明名对应的命名空间**。

```c
import mathlib;
mathlib::add(2, 3);     // -> mathlib$add，命名空间只用 ::
var v: mathlib::Vec;    // class 类型也带包前缀
var p: mathlib::Pair;   // struct 同样带包前缀
mathlib::counter = 5;   // 全局变量也带包前缀
mathlib::Color.RED       // 枚举也带包前缀
```

import 的三种写法：

```c
import foo;                 // 找与当前文件相邻的 foo/;本地别名 = foo
import m "some/dir";        // 显式路径(相对于当前文件);本地别名 = m
import "some/dir";          // 显式路径;本地别名 = 路径最后一段
```

`import` 的本地别名可以在不同文件里不同，也可以在一个文件里给同一个包起多个别名
（都会指向同一个声明的 package 名）。例如目录 `support/` 声明 `package support_core;`
时，`import s "support";` 后用 `s::triple`，但 `support_core::triple` 不能绕过别名直接用。

实现上依赖包先以独立的 `import_ns foo { ... }` 块放在根包之前，同一个包被多个地方
import 时只展开一次（按规范化目录去重）；同一个 package 名出现在两个目录、循环依赖都会
报错。依赖包自己也可以继续 import。整份翻译单元仍只跑一次 `clang -E`，`extern "C"` 符号
仍不进包命名空间。

import 是**文件级**的：当前文件必须自己写 `import foo;` 才能用 `foo::...`，其他文件
import 过不算（没有隐式传递 import）；同一包里的文件仍不需要互相 import。

`#import "x.clsp"` 是另一回事——同包内"包含一次"。

## 可见性

```c
@[public]  api_add(...) -> int { ... }   // 跨包可访问，也对外导出符号
@[private] helper(...)  -> int { ... }   // 默认，不导出且其他包不能调用
```

跨包引用函数、全局变量、class/struct/interface、泛型类、alias 或 enum 时，目标必须是
`@[public]`；否则报 `is private to package ...`。这是编译期访问检查，不只是链接符号；
同一包内访问不受影响。extern "C" 的 C 符号保持裸名，不走这个可见性检查。

方法、字段没有单独的可见性：类型本身公开后，成员随类型可见。类型没有额外的符号导出；
`@[public]` 类型只表示“import 方可以引用这个名字”。`@[...]` 可以每个属性单独一组，
也可以逗号合在一组。

## 预处理

`clang -E` 负责：`#include`、`#define`、`#if`、`#pragma once` 都能用；`#import "x"` 等价于
"只包含一次"。

宏存在是架构的副产品，**不是语言特性**：文本替换、无类型、不卫生、报错指不到宏本身。
常量用 `constexpr`，小函数用 `func`，宏只留给 `#include` 和条件编译。

## 标准库与 C 绑定

```c
#include "std/libc.clsp"    // 声明层:printf / malloc / strlen / ...
#include "std/vec.clsp"     // 泛型动态数组 Vec<T>(init/push/get/pop/len/clear/free_vec)
#include "std/map.clsp"     // 哈希表(还是类型擦除的旧版)
#include "std/ord.clsp"     // Ord 接口 + int/long/double/char 的实现
#include "std/sort.clsp"    // sort_ints/bsearch_int + 泛型 sort<T>/bsearch<T> where [T: Ord]
#include "std/str.clsp"     // clasp 自己写的字符串函数
#include "std/string.clsp"  // String: 拥有的、NUL 结尾的字节串（不解释 UTF-8）
#include "std/utf8.clsp"    // rune/UTF-8 解码、编码、计数、校验
#include "std/unicode_width.clsp" // 单 rune 显示宽度（Mn/Me/Cf=0，W/F=2）
#include "std/grapheme.clsp" // UAX #29 grapheme cluster 分割、计数、宽度
#include "std/atomic.clsp"  // 原子操作的内存序常量（操作本身是内建函数）
#include "std/option.clsp"  // Option<T>: 零初始化为 none，set/clear/unwrap
#include "std/result.clsp"  // Result<T,E>: init_ok/init_err、is_ok/is_err
#include "std/editbuf.clsp" // EditBuf: 独立于终端的文本缓冲区
#include "std/tui.clsp"     // Screen/Cell、行级 diff；POSIX 另链接 std/tui_posix.c
```

`String` 没有宽字符/UTF-8 约束，也没有析构；赋值是浅拷贝，用 `clone_into` 复制、
`free` 显式释放。`Option<T>` / `Result<T,E>` 用 class 的 tag 字段表示两种状态，
不经过 C ABI；C 接口继续用错误码/返回值。

接第三方 C 库不用手抄声明：

```powershell
python tools\cbindgen.py <raylib.h> -o std/raylib_gen.clsp
```

生成器把 C 的 `int`/`long`/`_Bool` 等基础类型映射为 `c_int`/`c_long`/`c_bool` 等，
不再把 Windows 的 LLP64 结论写死在生成的源码里。`size_t` 等 typedef 目前仍由 clang
展开成底层 C 类型（同时生成 `alias size_t = ...`）；手写声明可直接使用 `c_size_t`。

`std/raylib.clsp` 就是这么做出来的（36 个 struct / 21 个 enum / 581 个函数）。

## 诊断

```
file.clsp:12:3: error: class Sq does not implement interface Shape (write  impl Shape for Sq { ... })
```

全部 ASCII 英文；`#include` 和 `import` 之后报错仍然指向你写的那一行（靠 `#line` 映射）。

## 明确不做

| 不做 | 原因 |
| --- | --- |
| 特化 / 显式类型实参 / 值模板参数 | 泛型类、泛型函数、约束已做（见"泛型类"） |
| 闭包 / 捕获 | 环境结构 + 逃逸分析 + 生命周期 |
| 异常 / GC / RTTI | 隐藏控制流或隐藏分配 |
| 运算符重载 | 每个运算符都要查表，收益低 |
| 兼容 C 源码 | 要写完整的 C 前端（1 万行起） |
| 类型代数 / comptime 求值器 | 要在编译器里塞第二门语言 |
