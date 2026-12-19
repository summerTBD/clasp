/*
 * claspc —— clasp 语言的真编译器
 * 一个翻译单元,按依赖顺序拼接:
 */
#ifndef CLASP_API
#error "clasp is built with CLASP_API (CIR + LLVM C++ API backend)"
#endif

#ifdef CLASP_API
/* LLVM 的 C++ 头必须最先包含:我们的宏(如 min/max)会污染它们 */
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IR/Metadata.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/Support/raw_ostream.h>
#ifdef CLASP_WITH_MLIR
#include <mlir/IR/BuiltinOps.h>
#include <mlir/IR/BuiltinTypes.h>
#include <mlir/IR/Builders.h>
#include <mlir/IR/Location.h>
#include <mlir/IR/MLIRContext.h>
#include <mlir/IR/Verifier.h>
#include <mlir/Dialect/LLVMIR/LLVMDialect.h>
#endif
#endif
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "00_util.cpp"
#include "01_lex.cpp"
#include "02_type.cpp"
#include "03_ast.cpp"
#include "03_semantics.cpp"
#include "04_parse.cpp"
#include "04_io.cpp"
#include "08_cir.cpp"
#include "07_api.cpp"
#ifdef CLASP_WITH_MLIR
#include "09_mlir_poc.cpp"
#endif
#include "10_make.cpp"
#include "06_main.cpp"
