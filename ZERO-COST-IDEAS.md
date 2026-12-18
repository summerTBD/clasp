# clasp 零成本抽象候选（2026-12-18）

目标：写得更高层，但生成的 LLVM IR 与手写低层代码一致；不能靠隐藏堆分配、
运行时反射或额外错误检查来“实现抽象”。先收集，不代表立刻全部实现。

## 已有且应保持的零成本基础

- 泛型类的单态化（每个具体类型单独实例化）。
- `inline`、`pure`、`readonly`、`defer`、块表达式；
- 显式 `const`/`var`、`ref const` 与 `volatile`；
- `@[packed]` / `@[pack(N)]` / `@[align(N)]` 与 raw union 布局。
- 反例：`interface` 现在是 vtable 动态分派，不是零成本；需要静态分派时必须
  另给编译期约束或让编译器在具体类型可见时去虚拟化。

## 优先级建议

### P0-1. `comptime` / `const fn`：编译期求值普通函数

语法候选：

```text
comptime func make_table(const n: int) -> int[256] { ... }
const table: int[256] = make_table(256);
```

用法：查找表、哈希初值、协议常量、GUI 颜色/间距表、数组尺寸计算。
**编译期原则**：参数全部是编译期值、函数没有副作用/外部内存访问、循环有界；
不满足就在编译期报错，不偷偷留到运行期。前端可以先用常量解释器，生成
TypedAttr/GlobalOp initializer，运行时零指令。
验收：常量表达式进入 `package.ll` 时是字面量或全局初始化数据，不出现 helper
调用；同一个函数仍可运行期调用。

参考：Zig `comptime` 把普通函数/类型计算放进编译期（[Zig 文档](https://ziglang.org/documentation/0.12.1/#5)）。

### P0-2. `distinct` / newtype：零布局的类型标签

语法候选：

```text
distinct UserId = int;
distinct Meters = float;
func move(const m: Meters) -> void { ... }
```

`UserId` 与 `int` 不能隐式互换，但布局、ABI、对齐、参数传递与底层类型完全一致；
显式 `.raw` 或 `cast(UserId, n)` 才能取出。适合单位、句柄、颜色/像素索引、
枚举值边界，不引入任何构造函数调用或包装字段。
验收：`sizeof/alignof` 与底层类型相同；两个后端 emitted LLVM IR 中不出现额外
struct/alloca；参数仍是同一寄存器/ABI 槽。
参考：Rust newtype/`repr(transparent)` 的位级零开销（[Rust zero-cost notes](https://github.com/umuro/functional-rust/blob/master/examples/119-zero-cost-abs/COMPARISON.md)）。

### P0-3. `when` / `static if`：按类型或编译期值删掉分支

语法候选：

```text
func draw(const shape: T) -> void {
    when T == Circle { ... }
    when T == Rect { ... }
}
```

类型条件、平台条件、`comptime` 条件在语义分析阶段选一条路径；未选中的分支
不进入 CIR。它比预处理器 `#if` 更强，因为能看泛型实参和类型信息；不要生成
`if (false)` 这种运行期空壳。
验收：`when` 条件为假时没有对应基本块/LLVM 指令（不是靠 LLVM 优化后碰巧删除）。
参考：Zig 的编译期类型分支（[Zig 文档](https://ziglang.org/documentation/0.9.1/#5)）。

### P0-4. `@[always_inline]` 与 `inline` 的可靠边界

现在 `inline` 是提示。加 `@[always_inline]` 给薄包装、泛型适配器、几何/颜色 helper
一个可验证的承诺；`@[noinline]` 用于冷路径/调试。验收可用生成的 LLVM IR 检查
`alwaysinline` 属性，而不是只靠论文式声明。注意：代码体积是代价，不能滥用。

### P1-1. 泛型约束 + 静态分派（不是新的 vtable）

已有泛型类按类型单态化，但没有“T 必须有 area()”的编译期约束。可加入：

```text
func describe(T: ShapeLike)(const s: ref T) -> int { return s.area(); }
```

类型检查阶段解析方法；每个实参类型生成独立函数，方法调用直接 call（可 inline），
不创建 interface 值、不查 vtable。动态 `interface` 保留给真正运行时多态。
验收：生成的函数不接受隐藏 vtable 参数，不出现间接 call；若实现只是把 interface
vtable 带进去，则不符合零成本目标。

### P1-2. `assume(cond)` / `unreachable()`：把断言变成优化信息

`assume` 在 release 中生成 `llvm.assume`（没有运行分支），是给编译器的事实；
`unreachable()` 生成 `llvm.unreachable`，让分支后的死代码可被删除。适合
“switch 已穷举”“尺寸是 2 的幂”“索引已在检查过范围”的显式契约。
验收：`assume` 不改变语义运行结果；IR 无显式 icmp-br；`unreachable` 后面不再
生成可达的基本块。不要把普通 `assert` 偷偷降成 `assume`，那会改变安全语义。

### P1-3. 带标签 union（tagged union / enum with payload）

BongoCat 大量手写 tag + union；可考虑：

```text
enum Expr {
    Num(int);
    Add(ref Expr, ref Expr);
}
```

布局是 tag + union；`match`/`switch` 静态检查穷举，模式绑定直接 GEP + load，
不分配盒子、不用函数指针。它能在保持现有 C union 布局的前提下消除“tag 与
active field 手写不同步”的错误。实现量比 newtype 大，适合作为第二梯队。
验收：与手写 tag+union 的 `sizeof/alignof` 一致；匹配不产生堆对象或额外间接调用。

### P1-4. 值结构体上的运算符重载（只做静态绑定）

GUI 的向量/矩形/颜色计算可写：

```text
func +(const a: Vec2, const b: Vec2) -> Vec2 { ... }
```

前端把运算符重写为普通的静态函数调用；没有泛型歧义时直接内联，结果与展开的
`a.x + b.x` 相同。**限制**：不引入虚运算符、不做运行期反射；运算符必须是编译期
可解析的普通函数。验收：IR 不出现函数指针或额外包装对象；等价手写表达式与
重载表达式生成相同的核心指令。

## 建议落点与实现顺序

1. `distinct`：只改类型检查/打印，两个后端几乎无需新 lowering；先拿它做教科书样例。
2. `comptime`：先支持纯整数/浮点、定长数组、无外部调用的函数；复用 CIR 解释器。
3. `when`：在 `sem`/泛型实例化阶段裁剪 AST，不需要 LLVM 新 op。
4. `always_inline`：属性透传到 LLVM，加一个 IR 检查测试。
5. `assume`/`unreachable`：扩 CIR 两个 op；两个后端各一行 LLVM intrinsic。
6. 泛型约束/静态分派、tagged union、运算符重载：等前四项有稳定测试后再做。

## 参考

- Zig comptime 官方文档：<https://ziglang.org/documentation/0.12.1/#5>
- Zig 早期文档的编译期表与常量生成示例：<https://ziglang.org/documentation/0.9.1/#5>
- Rust newtype / `repr(transparent)` 与零成本对比：<https://github.com/umuro/functional-rust/blob/master/examples/119-zero-cost-abs/COMPARISON.md>
- 零成本抽象里的静态分派 vs 动态分派：<https://skillhub.360.com/skills/actionbook/rust-skills/m04-zero-cost>
