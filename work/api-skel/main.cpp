// api-skel —— 验证 "源码 -> LLVM C++ API -> .ll -> clang -> exe" 这条链
//
// 目的:证明 API 路线的每一环都能工作,然后照这个形状重写 05_gen.cpp。
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/raw_ostream.h>
#include <string>
#include <vector>
#include <map>

// ---- 我们的类型(将来直接用 02_type.cpp 里的 Type) ----
enum Kind { K_I8, K_I16, K_I32, K_I64, K_PTR, K_STRUCT };
struct GType {
    Kind kind;
    GType *base = nullptr;                 // K_PTR
    std::vector<GType *> fields;           // K_STRUCT
    std::string name;
};

static GType I8{K_I8}, I16{K_I16}, I32{K_I32}, I64{K_I64};

// ---- 类型映射:LLVM 的 llvm::Type 是每个 context 一份,结构体要缓存 ----
struct TypeMap {
    llvm::LLVMContext &ctx;
    std::map<std::string, llvm::StructType *> structs;

    llvm::Type *get(GType *t) {
        switch (t->kind) {
        case K_I8:  return llvm::Type::getInt8Ty(ctx);
        case K_I16: return llvm::Type::getInt16Ty(ctx);
        case K_I32: return llvm::Type::getInt32Ty(ctx);
        case K_I64: return llvm::Type::getInt64Ty(ctx);
        case K_PTR: return llvm::PointerType::get(ctx, 0);
        case K_STRUCT: {
            auto it = structs.find(t->name);
            if (it != structs.end()) return it->second;
            std::vector<llvm::Type *> fs;
            for (auto *f : t->fields) fs.push_back(get(f));
            auto *st = llvm::StructType::create(ctx, fs, t->name);
            structs[t->name] = st;
            return st;
        }
        }
        return nullptr;
    }
};

int main() {
    llvm::LLVMContext ctx;
    auto mod = std::make_unique<llvm::Module>("skel", ctx);
    llvm::IRBuilder<> builder(ctx);
    TypeMap tm{ctx};

    // func main() -> int { return 42; }
    auto *fn = llvm::Function::Create(
        llvm::FunctionType::get(tm.get(&I32), {}, false),
        llvm::Function::ExternalLinkage, "main", mod.get());
    auto *bb = llvm::BasicBlock::Create(ctx, "entry", fn);
    builder.SetInsertPoint(bb);
    builder.CreateRet(builder.getInt32(42));

    // API 的杀手级好处:生成完立刻验证,不是等 clang 解析
    std::string err;
    llvm::raw_string_ostream os(err);
    if (llvm::verifyModule(*mod, &os)) {
        llvm::errs() << "IR invalid: " << os.str() << "\n";
        return 1;
    }
    mod->print(llvm::outs(), nullptr);
    return 0;
}