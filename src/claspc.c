/*
 * claspc —— clasp 语言的真编译器
 *
 * 一个翻译单元,按依赖顺序拼接成六块(纯物理切分,没有跨文件符号):
 *   00_util  xmalloc / fmt / die
 *   01_lex   token / 词法 / peek / accept
 *   02_type  类型系统 + 类型名 + 类表
 *   03_ast   节点种类 + Node 结构 + 前置声明
 *   04_parse 表达式 / 语句 / 声明 / 顶层
 *   05_gen   LLVM IR 生成
 *   06_main  driver
 */
#include "00_util.c"
#include "01_lex.c"
#include "02_type.c"
#include "03_ast.c"
#include "04_parse.c"
#include "05_gen.c"
#include "06_main.c"
