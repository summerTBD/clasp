#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/raw_ostream.h>

int main() {
    llvm::LLVMContext ctx;
    auto mod = std::make_unique<llvm::Module>("poc", ctx);
    llvm::IRBuilder<> B(ctx);

    auto *i32 = B.getInt32Ty();
    auto *fn  = llvm::Function::Create(
        llvm::FunctionType::get(i32, {i32, i32}, false),
        llvm::Function::ExternalLinkage, "add", mod.get());

    auto *bb = llvm::BasicBlock::Create(ctx, "entry", fn);
    B.SetInsertPoint(bb);
    auto it = fn->arg_begin();
    llvm::Value *a = &*it++;
    llvm::Value *b = &*it;
    B.CreateRet(B.CreateAdd(a, b, "sum"));

    mod->print(llvm::outs(), nullptr);
    return 0;
}