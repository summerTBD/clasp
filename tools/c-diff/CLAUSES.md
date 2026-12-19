# C99 用例条款索引

参考：WG14 N1256（ISO/IEC 9899:1999 + TC1–TC3 Committee Draft，2007-09-07）。
这是可读索引，不是逐字引用标准。

## 字符、词法与字面量

- 6.4.4.1 整数常量与后缀：`integer_literal_types`
- 6.4.4.2 浮点常量：`float_semantics`、`float_precision`、`double_arith`
- 6.4.4.4 字符/字符串转义：`char_literals`、`hex_octal_literals`、`hex_escape_literals`
- 6.10.3 宏替换、`#` / `##` / `__VA_ARGS__`：`macros_preprocessor`、`macro_stringize_paste`、`macro_variadic`
- 6.10.1 条件包含：`preprocessor_conditionals`

## 类型、转换和对象表示

- 6.2.5 / 6.2.6 类型和表示：`sizeof_scalar_types`、`struct_sizes`
- 6.3.1.1 整数提升：`int_promotions`、`bitwise_uchar_promotion`、`narrow_casts`、`shift_promotions`
- 6.3.1.3 signed/unsigned 转换：`narrow_casts`、`mixed_unsigned_arith`、`usual_arith_matrix`
- 6.3.1.4 / 6.3.1.5 浮点/整数转换：`float_to_int_trunc`、`double_to_float`、`float_semantics`
- 6.3.1.8 usual arithmetic conversions：`int_promotions`、`usual_arith_matrix`、`ternary_conversions`、`assignment_conversions`
- 6.3.2.1 数组与指针转换：`array_pointer`、`array_pass_pointer`、`array_param_decay`、`multidim_array`、`pointer_diff`、`pointer_swap`、`char_pointer_offset`
- 6.3.2.3 `void *` 转换：`void_pointer_conversions`
- 6.7.3 类型限定符：`const_qualifier`、`volatile_qualifier`

## 表达式

- 6.5.2.1 下标：`array_pointer`、`multidim_array`、`ctest_00004`
- 6.5.2.2 函数调用：`function_pointer`、`recursion_fib`、`many_args`
- 6.5.2.3 结构体成员：`struct_sizes`、`struct_by_value`、`struct_copy_pointer_fields`、`nested_struct_union`、`struct_with_array`
- 6.5.2.4 / 6.5.3.1 前缀/后缀自增自减：`incdec_values`、`ctest_00006`、`ctest_00007`
- 6.5.3.4 `sizeof`：`sizeof_scalar_types`、`sizeof_expressions`、`sizeof_no_eval`、`incdec_values`
- 6.5.4 强制转换：`narrow_casts`、`float_to_int_trunc`、`double_to_float`
- 6.5.5 乘除、取模：`signed_division`、`unsigned_div_mod`、`unsigned_wrap`、`int64_arith`、`double_arith`、`precedence_ops`、`ctest_00009`
- 6.5.6 加法和指针算术：`array_pointer`、`char_pointer_offset`、`pointer_diff`、`pointer_null`
- 6.5.7 移位：`unsigned_shifts`、`shift_promotions`、`bitwise_uchar_promotion`
- 6.5.8 / 6.5.9 关系和相等：`int_promotions`、`float_compare_matrix`、`logical_truth`、`usual_arith_matrix`
- 6.5.10–6.5.12 位运算：`bitwise_ops`、`unsigned_shifts`
- 6.5.13 / 6.5.14 逻辑运算：`short_circuit`、`logical_truth`
- 6.5.15 条件运算符：`nested_ternary`、`ternary_conversions`、`conditional_side_effects`、`sizeof_expressions`
- 6.5.16 赋值和复合赋值：`compound_assign`、`assignment_chains`、`assignment_conversions`
- 6.5.17 逗号运算符：`comma_operator`

## 声明、初始化和函数

- 6.7.2.2 枚举：`enum_values`
- 6.7.5.3 函数声明/原型：`function_prototype_forward`、`array_param_decay`、`variadic_definition`
- 6.7.7 `typedef`（clasp 用 `alias`）：`typedef_basic`
- 6.7.8 初始化：`array_initializers`、`designated_init`、`struct_init_partial`、`union_init`、`nested_struct_union`、`static_global`、`global_zero`、`array_of_structs`
- 6.8 语句和控制流：`if_else_chain`、`for_do_while`、`nested_loops`、`do_while_once`、`ctest_00007`、`ctest_00008`
- 6.9 函数：`recursion_fib`、`many_args`、`struct_by_value`、`function_pointer`
- c-testsuite 基础迁移样例：`ctest_00001`–`ctest_00009`

## 标准库

- 7.4 字符处理：`math_and_ctype`
- 7.12 数学：`math_and_ctype`、`math_extended`
- 7.19 输入输出：`stdio_file_io`、`snprintf_format`
- 7.20 一般工具：`malloc_realloc_free`、`qsort_callback`、`strto_conversions`
- 7.20.5 搜索与排序：`bsearch_memmove_memset`、`qsort_callback`
- 7.21 字符串：`string_functions`、`bsearch_memmove_memset`

## 未支持/语言差异（不计入通过用例）

- VLA：`unsupported/` 中没有单独用例，规则见 README
- `switch` 语义：`unsupported/switch_control`
- 位置式 struct 初始化：`unsupported/designated_init_positional`
- 嵌套块遮蔽：`unsupported/block_scope`
- compound literal：`unsupported/compound_literal`
- 数组 designated initializer：`unsupported/designated_array_init`
- `goto` / label：`unsupported/goto_label`
- pointer-to-array：`unsupported/pointer_to_array_multidim`
- 字符串字面量数组初始化：`unsupported/string_literal_array_init`
- 嵌套 designated initializer：`unsupported/nested_struct_init`
- 十六进制浮点字面量：`unsupported/hex_float_literal`
