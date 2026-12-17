/*
 * claspc —— clasp 语言的真编译器
 * 一个翻译单元,按依赖顺序拼接:
 */
#ifdef CLASP_API
/* LLVM 的 C++ 头必须最先包含:我们的宏(如 min/max)会污染它们 */
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/Support/raw_ostream.h>
#endif

#include "00_util.cpp"
#include "01_lex.cpp"
#include "02_type.cpp"
#include "03_ast.cpp"
#include "04_parse.cpp"
#include "05_gen.cpp"
#include "08_cir.cpp"
#include "07_api.cpp"
#include "06_main.cpp"
