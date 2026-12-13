# clasp — 交接文档（新会话开头读这个）

> 目的：把当前状态压缩成一页，新会话不需要读完整历史。
> 最后更新：API 后端 17/53 时。

## 一、项目是什么

自写前端编译器，输出 **LLVM IR 文本**，由 clang 汇编链接。**不产生 .c 文件**。

- 工作目录：`D:\_project\clasp`
- 语言：C++20，单翻译单元（`src/claspc.cpp` 依次 `#include` 各片段）
- 已定语法见下方「语言速查」
- 设计理念：`PHILOSOPHY.md`；判据：`DESIGN-LESSONS.md`

## 二、当前状态（重要）

| 部分 | 状态 |
| --- | --- |
| **文本后端 `clasp.exe`** | ✅ **53/53 通过，生产路径，别动** |
| CIR + API 后端 `clasp_api.exe` | 🚧 **17/53**（实验性质，追平中） |
| 贪吃蛇 / PCG 示例 | ✅ 能跑 |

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
| `tools/clasp-fmt.ps1` | .clsp 格式化（**只缩进,不碰 token**）|
| `$env:CLASP_DUMP_CIR = "x.cir"` | 编译时把 CIR 打印到文件 |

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
    %x =i32 alloca 4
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
@if.end1
    ret 0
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

**设计决策**：指令集**照抄 LLVM**（语义不发明）；语法**照抄 QBE**（紧凑可读）；类型用我们自己的（C ABI 要精确到 i8/i16/struct）。**不做 SSA/phi**——源码变量一律用栈槽（QBE 官方认可）。

## 四、当前卡点（按数量）

跑 `pwsh tools/cir-status.ps1 -Group` 看最新。

| 阻塞 | 数量 | 修法 |
| --- | --- | --- |
| `generated IR is invalid` | 14 | 逐个看（脚本只给第一行，需要看完整输出）|
| `member base not supported` | 4 | `f().x`、`a[i].y` 这类非变量基址 |
| `slot N used but never allocated` | 4 | **`getslot` 必须定义在 `getval` 之前**（getval 的负 id 分支要调它）|
| `ND_IFACE_CALL` | 2 | 接口 vtable 调用 |
| `ND_ICALL` | 2 | 函数指针调用 |

### 已实现

字面量、变量读写、全局变量、算术(含浮点)、比较、类型转换、成员访问、数组下标、函数调用(含变参)、字符串常量、`ref`/`deref`、`if`/`while`/`for`、`&&`/`||` 短路、`return`。

### 未实现

`switch`/`do-while`/`break`/`continue`、函数指针、接口、结构体按值传参的 ABI 降级、`move`/资源。

## 五、必须遵守的规矩（踩过的坑）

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
- `c.b = &c.f->blocks.back()` → `blocks.reserve(512)` 兜住

### 3. **变参函数声明要用函数真实签名**

按"第一次调用的实参类型"建声明 → 第二次调用参数更多就报 `Incorrect number of arguments`。用 `n->fn->params` + `n->fn->variadic`。

### 4. 其他环境坑

- MSVC 编译含中文注释的 C++ 必须 **UTF-8 with BOM**（否则注释吞 `#include`）
- LLVM 23 的 CMake 导出缺 `ZLIB::ZLIB` / `zstd::libzstd_static` → 补空 INTERFACE 目标
- `clang` 编译 `.ll` 时**不会**做 C ABI 降级（那是前端的活）；`.ll` 里 `declare` 的签名决定降级方式

## 六、语言速查（已定，别再改）

```c
package name;                          // 每个成员文件必须有
func f(a: int) -> int { }              // 定义
declare g(...) -> ret;                 // 前置声明(本包后面定义)
extern "C" printf(...) -> int;         // 外部声明(ABI 必须写)
const x: int = 5;  constexpr N = 4;    // 常量
enum Dir { UP, DOWN };  Dir.UP         // 枚举成员只能 . 访问
namespace m { func f }  m.f()  m::f()  // 命名空间(两种访问都行)
func m::f() { }                        // 限定名定义,不需要 block
class C { f: int; func m(this: ref C) -> void { } }
interface I { func m(this) -> ret; };  impl I for C { func m(this: ref C) -> ret { } }
x := 1;  x = 2;                        // 声明推导 / 赋值
ref T   ref(x)   deref(p)   p.x        // 指针;成员访问一律 `.`(自动解引用)
// `->` 只用于返回类型;成员访问不用 `->`
```

**C ABI 已完成**（文本后端）：`extern "C"` 的结构体参数/返回值按 MS x64 规则降级（1/2/4/8 字节 → 整数寄存器，其余 → 指针/sret）。实现在 `05_gen.cpp` 的 `abi_c_by_ref` / `abi_c_type` + `gen_call`。

## 七、下一步建议

1. **先修 `slot N used but never allocated`**（4 个，最简单：把 `getslot` lambda 移到 `getval` 之前）
2. 再修 `member base not supported`（4 个）
3. 然后逐个啃 14 个 invalid IR（用 `pwsh tools\cir-status.ps1 -Only <name>` 单个看）
4. 每修一个就跑 `cir-status.ps1` 看解锁了哪些

**每次改动都要保证文本后端仍然 53/53。**
