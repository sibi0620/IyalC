#pragma once

#include "ast/AST.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Value.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace llvm {
class TargetMachine;
}

namespace iyal {

enum class OptLevel {
    O0 = 0,
    O1 = 1,
    O2 = 2,
    O3 = 3
};

class CodeGen {
public:
    CodeGen(const SemanticAnalyzer& sema, const std::string& moduleName = "iyal_module");
    ~CodeGen();

    bool generate(const Program& program);

    // Phase 5: Optimization pipeline
    void optimize(OptLevel level, bool enableIyalPasses = true);

    std::string emitIRString() const;
    bool emitIRFile(const std::string& path, std::string& errOut) const;
    bool emitObjectFile(const std::string& path, std::string& errOut) const;

    llvm::Module* module() { return module_.get(); }
    const std::vector<std::string>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }

private:
    struct VarSlot {
        llvm::Value* ptr = nullptr; // AllocaInst* or GlobalVariable*
        llvm::Type* llvmType = nullptr;
        TypePtr iyalType;
    };

    struct LoopTarget {
        llvm::BasicBlock* continueBB = nullptr;
        llvm::BasicBlock* breakBB = nullptr;
    };

    const SemanticAnalyzer& sema_;
    std::unique_ptr<llvm::LLVMContext> ctx_;
    std::unique_ptr<llvm::Module> module_;
    std::unique_ptr<llvm::IRBuilder<>> builder_;
    std::unique_ptr<llvm::TargetMachine> targetMachine_;

    // Cached common LLVM types for fast compile-time lookups
    llvm::Type* voidTy_ = nullptr;
    llvm::Type* i1Ty_ = nullptr;
    llvm::Type* i8Ty_ = nullptr;
    llvm::Type* i16Ty_ = nullptr;
    llvm::Type* i32Ty_ = nullptr;
    llvm::Type* i64Ty_ = nullptr;
    llvm::Type* f32Ty_ = nullptr;
    llvm::Type* f64Ty_ = nullptr;
    llvm::PointerType* ptrTy_ = nullptr;

    std::vector<std::unordered_map<std::string, VarSlot>> namedValues_;
    std::vector<std::vector<const Stmt*>> deferScopes_;
    std::unordered_map<std::string, VarSlot> globalValues_;
    std::unordered_map<std::string, llvm::StructType*> structTypes_;
    std::unordered_map<std::string, TypePtr> iyalTypes_;
    std::unordered_set<std::string> externFuncs_;
    llvm::StructType* sorgalStructType_ = nullptr;
    std::vector<LoopTarget> loopStack_;
    std::vector<std::string> errors_;
    TypePtr currentClass_;
    size_t lambdaCounter_ = 0;

    llvm::StructType* getSorgalType();
    llvm::Value* packSorgal(llvm::Value* ptrVal, llvm::Value* lenVal);

    void pushScope();
    void popScope(bool emitDefers = true);
    void emitScopeDefers(const std::vector<const Stmt*>& defers);
    void emitAllDefers();
    VarSlot* lookupVar(const std::string& name);
    llvm::AllocaInst* createEntryAlloca(llvm::Function* fn, llvm::Type* ty, const std::string& name);

    llvm::Type* toLLVMType(const TypePtr& type);
    llvm::Type* typeNodeToLLVM(const TypeNode* node);
    void registerTypeDecl(const Stmt* stmt);
    void declareFunction(const FuncDecl* fn, const std::string& mangledName, const TypePtr& ownerClass = nullptr);
    void declareExtern(const ExternDecl* ext);

    void genTopLevel(const Stmt* stmt);
    void genFunc(const FuncDecl* fn, const std::string& mangledName, const TypePtr& ownerClass = nullptr);
    void genClass(const ClassDecl* cls);
    void genConstructor(const ClassDecl* cls, const ConstructorDecl& ctor, size_t index);

    void genBlock(const BlockStmt* block, bool createScope = true);
    void genStmt(const Stmt* stmt);
    void genVarDecl(const VarDeclStmt* decl);
    void genAssign(const AssignStmt* stmt);
    void genIf(const IfStmt* stmt);
    void genWhile(const WhileStmt* stmt);
    void genDoWhile(const DoWhileStmt* stmt);
    void genLoop(const LoopStmt* stmt);
    void genFor(const ForStmt* stmt);
    void genForeach(const ForeachStmt* stmt);
    void genMatch(const MatchStmt* stmt);

    llvm::Value* genExpr(const Expr* expr);
    llvm::Value* genLValuePtr(const Expr* expr, TypePtr* outType = nullptr);
};

} // namespace iyal
