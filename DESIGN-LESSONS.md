# 从 Vox 拆下来的零件(以及为什么它是畸形的)

看的是 `D:\_project\Vox`(Go,约 9,000 行,不含测试)。

## 畸形的根因:三套并行的程序表示

| 层 | 位置 | 它自己的一套东西 |
| --- | --- | --- |
| ① AST + C 后端 | `internal/compiler/`(ast.go 275, compile.go 1294, cbackend 1134) | 一棵 AST,直接印成 C |
| ② 语言层 | `internal/lang/`(types.go 263, parse.go 259, normalize.go 123) | **又一个 `Type` interface**(IntType/FloatType/BoolType/StringType…) |
| ③ IR 层 | `internal/ir/`(ir.go 399, build.go 262, verify.go 847, interp.go 610) | **又一套类型化值/槽/指令**,外加 verifier 和解释器 |

同一个程序被建模了三次。每个新特性都要在三处落地(或写桥),而**桥就是 bug 的产地**:
`compile.go` 把 AST 变成 C,`ir/build.go` 把 AST 变成 IR,两者对"类型"的理解必须手工保持一致,
一旦不一致,错误就表现为"某种写法在 C 后端能过、在 IR 后端崩"。

这不是写得不好,是**架构允许它长成这样**:没有一条唯一的脊椎,所以每个功能都能自己长一条。

顺带一提,Vox 的 `SCOPE.md` 写得很清醒("small, predictable, finished"),但代码里
`generic.go` 971 行 + `comptime.go` 351 行 + `verify.go` 847 行 + `interp.go` 610 行,
已经远超"最小语言"。**设计文档和代码规模脱节,是野心的直接证据。**

## 为什么 clasp 不(那么)畸形

因为它只有**一条脊椎**:

```
tokens → AST(一个 enum + 一个 struct)→ CIR → LLVM IR → clang
```

- 只有一个 `Type` 结构体、一个 `Node` 结构体、一个 `cir_expr`/`cir_stmt`。
- 没有第二遍 pass、没有回边；每个新特性只是在这条线上加一个分支。
  `defer`、`__ret`、`value { }` 全部是**单趟展开**，不需要额外的分析或表示。
- 代价是规模：从 2,500 长到约 6,000 行（CIR/API + C ABI + 包导入 + 绑定工具）。

### 还清的债：两套 codegen

`05_gen.cpp`（文本后端，直接印 LLVM IR 文本）比 CIR 更早，曾在生产路径上；
`07_api.cpp`（AST → CIR → LLVM C++ API）是后来的。这两套表示曾导致多次文本后端
独有的 bug（整数提升、一元负号、浮点比较、结构体 ABI 等）。

后来已经让独立文本后端退休：`05_gen.cpp` 移到 `work/legacy/` 归档，不再参与构建；
共享的源码读取/包预处理拆到 `04_io.cpp`。现在只有一条路：

```text
AST → CIR → LLVM C++ API → LLVM Module → .ll / exe
```

文本 `.ll` 仍由同一个 LLVM Module 打印；没有第二套 AST codegen。

**判据**:一个特性如果需要"一套新模型"或"一趟新 pass",它就会让架构长歪。
所以这些一个都没做:
泛型(要单态化 = 第二遍)、comptime 求值器(要一个解释器)、借用检查(要约束求解)、
隐式构造析构(要生命周期分析)、模板(要实例化缓存)。

## 值得拆的零件

| 零件 | 位置 | 价值 | 取不取 |
| --- | --- | --- | --- |
| 诊断的源位置设计 | `diag.go` 169 | Position + Source 行索引 + Diagnostic | ✅ 已取(思路) |
| 编译期求值 | `comptime.go` 351 | `constexpr` 的实现骨架:对 AST 求值、缓存结果 | ✅ 已取(`eval_const`) |
| 包加载器 | `loader.go` 129 | 目录 → 编译单元、入口检查 | ✅ 已自建(更简单) |
| IR verifier | `verify.go` 847 | 检查 IR 合法性 | ❌ 不取:`clang` 已经替我们验证了 `.ll`,再写一遍是重复 |
| IR 解释器 | `interp.go` 610 | 不用 clang 就能跑程序 | ❌ 现阶段不取:成本 600 行,收益是"测试快一点" |
| 泛型 | `generic.go` 971 | 类型参数 | ❌ 不取:直接违反最小语言 |
| 归一化层 | `normalize.go` 123 | 语法归一 | ❌ 不取:那是为了同时吃多种写法,我们没有这需求 |

## 一条规则

> **如果一个功能需要"第二套表示"或"第二趟 pass",先问它值不值 1000 行。**
> 不值,就用更笨的办法绕过(显式声明、手写、让用户多写几个字)。

这条规则是 clasp 现在不畸形、而 Vox 畸形的原因。Vox 不是没设计好,
是**每个功能单独看都合理,合起来就成了三个模型**——而架构从来没有阻止这件事发生。
