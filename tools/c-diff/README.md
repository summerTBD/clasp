# C99 差分测试基线

每个 `cases/<name>/` 放两份语义相同的程序：

- `case.c`：由 clang `--target=x86_64-pc-windows-msvc -std=c99` 编译，作为 oracle；
- `main.clsp`：用统一的 clasp 编译器（CIR + LLVM API 后端）编译。

运行：

```powershell
cd D:\_project\ClaspLanguage\clasp\tools\c-diff
pwsh .\run.ps1
```

比较 stdout 和退出码，当前 **92/92**。

## 约定

- 主 oracle 是 **ISO/IEC 9899:1999 (C99)**；C11 只作补充参考。
- 只测 clasp 支持的公共子集；clasp 自有类型用 `uint32` / `uint64`，对应 C 的
  `uint32_t` / `uint64_t`。
- **VLA 明确不支持**（`int n = 3; int a[n];`），差分测试不得把它算成 bug；
  它应归入 `unsupported feature`，未来可加负向诊断测试。
- clasp 的 `switch` 是 `case <bool condition>` 判断链，不是 C99 的整数 label 与
  fallthrough；`unsupported/switch_control` 仅保留这个语义差异证据，不参与 C99
  差分。
- clasp 不支持位置式 struct 初始化 `{7}` / `{0}`，只支持 `.field = value`；
  `unsupported/designated_init_positional` 保留这个差异，正式用例只测 designated
  field initializer。
- clasp 不允许嵌套块同名变量遮蔽（`{ int x = ...; }`）；`unsupported/block_scope`
  保留该差异，不计入 C99 差分。
- 以下 C99 语法目前明确不支持，保留在 `unsupported/`：
  - compound literal：`(struct P){...}`；
  - 数组 designated initializer：`{[2]=7}`；
  - `goto` / label；
  - pointer-to-array 声明：`ref int[3]`；
  - 字符串字面量直接初始化 char 数组：`char s[8] = "abc"`。
  - 嵌套 designated initializer：`.in = {.x=1}`（单层 struct 的 `.field=value` 支持）。
  - 十六进制浮点字面量：`0x1.8p1`、`0x1p-2f`（lexer 目前报 expected identifier）。
- **语言差异（不是 bug）**：clasp 的枚举是 scoped enum，成员写 `Color.RED`；
  C99 的枚举常量在包围作用域中。clasp 用 `alias Name = Type;` 取代 C 的
  `typedef` 语法；`typedef_basic` 用等价语义验证了基本别名和指针别名。
- clasp 的固定数组没有越界检查；这是显式的 C 模型，数组索引由程序员负责。
- 有符号溢出、越界、错类型指针等 ISO UB 不作为 clasp bug。
- 实现定义行为只在 Windows x64 ABI 和 clasp 声明的 `c_*` 类型范围内比较。

## 已知覆盖

- `int_promotions`：整型提升、signed/unsigned 比较与回绕；
- `signed_division`：C99 向零截断除法/余数；
- `float_semantics`：NaN、无穷、负零、float 字面量、int→float、float ternary；
- `ternary_conversions`：三元表达式按 usual arithmetic conversions 转 unsigned。
- `unsigned_shifts`：unsigned/signed 右移和左移回绕；
- `short_circuit`：`&&`/`||` 不调用被短路函数；
- `struct_sizes`：struct 布局、sizeof(char/int/uint16)、字段读写；
- `array_pointer`：fixed array、指针下标、指针加法、sizeof(array/pointer)。
- `bitwise_ops`：`& | ^ ~` 与 signed arithmetic right shift；
- `designated_init`：designated field initializer；
- `function_pointer`：函数指针、函数指针参数、重新赋值调用；
- `for_do_while`：for 局部变量、continue/break、do-while、while。
- `compound_assign`：`+= -= *= /= %= <<= >>= |= &= ^=`；
- `narrow_casts`：int→uchar/uint16/uint32、负值转无符号、再转回 int；
- `float_to_int_trunc`：float/double→int 向零截断、float/double 互转；
- `static_global`：全局初值、static 局部累计、跨函数 static 状态；
- `array_of_structs`：struct 数组、字段读写与求和；
- `pointer_diff`：指针差、指针比较、负下标 `q[-1]`；
- `nested_struct_union`：嵌套 struct、union 布局/成员、sizeof、小端成员字节。
- 其余第三批：unsigned_wrap/div_mod、int64_arith、double_arith、
  float_precision、precedence_ops、nested_ternary、if_else_chain、
  nested_loops、recursion_fib、many_args、struct_by_value、array_initializers、
  char_literals、hex_octal_literals、pointer_swap、char_pointer_offset、
  sizeof_scalar_types、macros_preprocessor、array_pass_pointer、logical_truth、
  assignment_chains、sizeof_no_eval、pointer_null、struct_with_array、
  do_while_once、bitwise_uchar_promotion、double_to_float、global_zero、
  mixed_unsigned_arith。
- N1256 条款补充批：
  - `usual_arith_matrix`（6.3.1.8）：int/unsigned/int64/uint64 混合转换与比较；
  - `shift_promotions`（6.5.7 + 6.3.1.1）：char/uint16/uint32 移位提升；
  - `conditional_side_effects`（6.5.15）：只求值选中的分支；
  - `assignment_conversions`（6.5.16.1/2）：复合赋值的转换；
  - `comma_operator`（6.5.17）：逗号表达式求值与结果类型；
  - `float_compare_matrix`（6.5.8/6.5.9）：NaN/Inf/±0 的 6 种比较；
  - `integer_literal_types`（6.4.4.1）：0xFFFFFFFF、2147483648、ULLONG_MAX；
  - `hex_escape_literals`（6.4.4.4）：`\x41` / `\101` 字符转义；
  - `string_functions`（7.21）：strlen/strcmp/strncmp/strchr/strcat。
- 指针/结构体/库补充批：
  - `multidim_array`：二维数组、`a[1][2]`、`sizeof(a[0])`；
  - `struct_copy_pointer_fields`：struct 按值复制指针字段；
  - `function_prototype_forward`：declare/原型与前向调用；
  - `malloc_realloc_free`：malloc/realloc/free；
  - `qsort_callback`：qsort + 函数指针回调；
  - `math_and_ctype`：sqrt/fabs、isalpha/isdigit/toupper；
  - `preprocessor_conditionals`：#if/#ifdef/#else/#undef；
  - `stdio_file_io`：fopen/fwrite/fseek/fread/fclose/remove；
  - `volatile_qualifier`：volatile 读写。
- 自增/`sizeof` 补充批：
  - `incdec_values`（6.5.2.4/6.5.3.1）：前置/后置 ++/--、数组下标副作用、指针后置 ++；
  - `sizeof_expressions`（6.5.3.4/6.5.15）：数组元素、成员、表达式、三目类型提升后的 sizeof。
- 数组参数补充批：
  - `array_param_decay`（6.7.5.3）：`int a[]` / `int a[][3]` 参数退化为指针、参数内 sizeof 与行下标。
- 对象模型补充批：
  - `void_pointer_conversions`（6.3.2.3）：对象指针与 `void *` 隐式互转、函数返回/传参、NULL 比较。
- 枚举/别名补充批：
  - `enum_values`（6.7.2.2）：枚举显式值、隐式递增、枚举变量；
  - `typedef_basic`（6.7.7）：基本类型别名、指针别名。
- 初始化补充批：
  - `struct_init_partial`（6.7.8）：designated struct 成员、未指定成员归零；
  - `union_init`（6.7.8）：union designated 初始化，整数与字节视图按小端目标比较。
- 语言语义组补充批：
  - `const_qualifier`（6.7.3）：const 对象、指向 const 的指针、只读读取；
  - `variadic_definition`（6.7.5.3）：`func first(const n: int, ...)` 可变参数
    函数声明/定义与调用（仅测语法本身；`va_list/va_arg` 仍未覆盖）。
- 标准库组补充批：
  - `bsearch_memmove_memset`（7.20.5/7.21.2/7.21.4）：bsearch、memset、memmove、memcmp；
  - `strto_conversions`（7.20.1）：strtol/strtoul/strtod、进制、endptr；
  - `snprintf_format`（7.19.6.6）：snprintf 格式化与截断返回值；Windows UCRT 的链接路径未提供 sprintf 符号，故只测 snprintf；
  - `math_extended`（7.12）：pow/floor/ceil/fmod/fabs。
- 预处理器组补充批：
  - `macro_stringize_paste`（6.10.3.2/6.10.3.3）：`#` 字符串化、`##` token pasting、间接展开；
  - `macro_variadic`（6.10.3）：可变参数宏、`__VA_ARGS__` 与参数转发。

规范参考：WG14 N1256（C99:1999 + TC1–TC3 Committee Draft，2007-09-07）。
该文件是公开的 WG14 草案；ISO 正式版收费。

按条款查用例见 [CLAUSES.md](CLAUSES.md)。外部测试集与 Csmith 可用性说明见
[external/README.md](external/README.md)：已移植 c-testsuite single-exec 的
00001–00009 共 9 个基础测试；本机没有 Csmith，且 Csmith 生成 C 源，需 C→clasp
翻译层后才能自动差分。

## 分类

- `compiler bug`：clasp 声称支持的 C99 子集行为不对；
- `unsupported feature`：VLA、bitfield、`_Complex`、`long double` 等；
- `ABI/implementation-defined`：需要先限定目标和 `c_*`；
- `UB`：不作为 clasp 错误。
