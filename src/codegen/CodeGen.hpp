#pragma once

#include "ast/AST.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <llvm/IR/DIBuilder.h>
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
    CodeGen(const SemanticAnalyzer& sema, const std::string& moduleName = "iyal_module",
            const std::string& targetTriple = "");
    ~CodeGen();

    bool generate(const Program& program, bool emitDebugInfo = false, const std::string& sourceFile = "",
                  bool testMode = false, const std::string& onlyModulePath = "");

    // Phase 5: Optimization pipeline
    void setSanitizers(bool asan, bool ubsan) {
        sanitizeAsan_ = asan;
        sanitizeUbsan_ = ubsan;
    }
    void setEmitMain(bool emit) { emitMain_ = emit; }
    void optimize(OptLevel level, bool enableIyalPasses = true);

    std::string generateCHeader(const Program& program) const;
    bool emitCHeaderFile(const Program& program, const std::string& path, std::string& errOut) const;
    std::string emitIRString() const;
    bool emitIRFile(const std::string& path, std::string& errOut) const;
    bool emitObjectFile(const std::string& path, std::string& errOut) const;
    int runJIT(const std::vector<std::string>& args, std::string& errOut,
               const std::vector<std::string>& extraLibs = {});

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
        std::string label;
        size_t scopeDepth = 0;
    };

    struct CleanupItem {
        const Stmt* deferStmt = nullptr;
        llvm::Value* objPtr = nullptr;
        llvm::Function* dtorFn = nullptr;
        bool onErrorOnly = false;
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
    std::vector<std::vector<CleanupItem>> deferScopes_;
    std::unordered_map<std::string, VarSlot> globalValues_;
    std::unordered_map<std::string, llvm::StructType*> structTypes_;
    std::unordered_map<std::string, TypePtr> iyalTypes_;
    std::unordered_set<std::string> externFuncs_;
    std::unordered_map<std::string, llvm::Function*> externLLVMFuncs_;
    llvm::StructType* sorgalStructType_ = nullptr;
    llvm::StructType* sliceStructType_ = nullptr;
    llvm::StructType* closureStructType_ = nullptr;
    llvm::StructType* traitObjStructType_ = nullptr;
    std::unordered_map<std::string, llvm::Function*> fnThunkCache_;
    std::unordered_map<std::string, llvm::GlobalVariable*> vtableCache_;
    std::unordered_map<const Type*, std::vector<std::string>> vtableSlotCache_;
    std::vector<LoopTarget> loopStack_;
    std::vector<std::string> errors_;
    TypePtr currentClass_;
    TypePtr currentReturnType_;
    size_t lambdaCounter_ = 0;
    bool testMode_ = false;
    bool emitMain_ = true;
    bool sanitizeAsan_ = false;
    bool sanitizeUbsan_ = false;
    llvm::GlobalVariable* testFailGlobal_ = nullptr;
    std::vector<std::pair<std::string, llvm::Function*>> testFuncs_;

    std::unique_ptr<llvm::DIBuilder> diBuilder_;
    llvm::DICompileUnit* diCU_ = nullptr;
    llvm::DIFile* diFile_ = nullptr;
    llvm::DIScope* currentDIScope_ = nullptr;

    llvm::DISubprogram* attachDebugFunction(llvm::Function* fn, const std::string& name, uint32_t line);
    void setDebugLocation(const SourceLocation& loc);

    llvm::StructType* getSorgalType();
    llvm::Value* packSorgal(llvm::Value* ptrVal, llvm::Value* lenVal);
    llvm::Function* getOrDeclareRuntimeFn(llvm::StringRef name, llvm::Type* retTy,
                                          llvm::ArrayRef<llvm::Type*> params, bool isVarArg = false);
    llvm::Function* getMallocFn();
    llvm::Function* getFreeFn();
    llvm::Function* getPutcharFn();
    llvm::Function* getSnprintfFn();
    llvm::Function* getPrintfFn();
    llvm::Function* getStrlenFn();
    llvm::Function* getMemcmpFn();
    llvm::Value* emitSorgalConcat(llvm::Value* lhs, llvm::Value* rhs);
    llvm::Value* emitSorgalEquals(llvm::Value* lhs, llvm::Value* rhs);
    std::pair<llvm::Value*, llvm::Value*> buildSorgalPartsRaw(
        const std::vector<std::pair<llvm::Value*, llvm::Value*>>& parts);
    std::pair<llvm::Value*, llvm::Value*> formatValueToSorgalParts(llvm::Value* val, const TypePtr& ty, int depth = 0);
    std::pair<llvm::Value*, llvm::Value*> formatExprToSorgalParts(const Expr* e);
    llvm::Value* emitBuiltinPrintCall(const CallExpr* call, bool addNewline);
    llvm::StructType* getSliceType();
    llvm::Value* packSlice(llvm::Value* ptrVal, llvm::Value* lenVal);
    llvm::StructType* getClosureType();
    llvm::Value* packClosure(llvm::Value* fnPtr, llvm::Value* envPtr);
    llvm::StructType* getTraitObjType();
    llvm::Value* packTraitObj(llvm::Value* dataPtr, llvm::Value* vtablePtr);
    const std::vector<std::string>& getVTableMethodOrder(const TypePtr& ifaceTy);
    llvm::GlobalVariable* getOrCreateVTable(const TypePtr& clsTy, const TypePtr& ifaceTy);
    llvm::Function* getOrCreateFnThunk(llvm::Function* rawFn);
    llvm::Value* emitClosureCall(llvm::Value* closureVal, const TypePtr& fnType,
                                 const std::vector<const Expr*>& argExprs);
    std::vector<const Expr*> getEffectiveCallArgs(const CallExpr* call) const;
    void appendCallArgs(std::vector<llvm::Value*>& args, const CallExpr* call,
                        llvm::FunctionType* fnTy, size_t paramOffset, bool isExt = false,
                        const TypePtr& calleeIyalFnTy = nullptr);
    llvm::Value* coerceValue(llvm::Value* val, const TypePtr& srcTy, llvm::Type* dstLLVM,
                             const Expr* srcExpr = nullptr, const TypePtr& dstTy = nullptr);
    void emitTrapUnless(llvm::Value* cond, const char* prefix);
    void emitBoundsCheck(llvm::Value* idxVal, llvm::Value* lenVal);
    void emitSliceBoundsCheck(llvm::Value* startVal, llvm::Value* endVal, llvm::Value* totalLenVal, bool checkUpper);

    void pushScope();
    void popScope(bool emitDefers = true);
    void emitScopeDefers(const std::vector<CleanupItem>& defers, llvm::Value* skipObjPtr = nullptr,
                         bool isErrorReturn = false);
    void emitAllDefers(llvm::Value* skipObjPtr = nullptr, bool isErrorReturn = false);
    bool hasActiveErrDefers() const;
    VarSlot* lookupVar(const std::string& name);
    llvm::AllocaInst* createEntryAlloca(llvm::Function* fn, llvm::Type* ty, const std::string& name);

    llvm::Type* toLLVMType(const TypePtr& type);
    llvm::Type* typeNodeToLLVM(const TypeNode* node);
    void registerTypeDecl(const Stmt* stmt);
    void declareFunction(const FuncDecl* fn, const std::string& mangledName,
                         const TypePtr& ownerClass = nullptr, bool linkOnceOdr = false);
    void declareExtern(const ExternDecl* ext);
    llvm::Function* lookupCalleeFunction(const std::string& name) const;

    void genTopLevel(const Stmt* stmt);
    void bindParamSlots(llvm::Function* llvmFn,
                        const std::vector<Param>& params,
                        const TypePtr& fnIyalTy,
                        const TypePtr& suyaClass = nullptr);
    void genFunc(const FuncDecl* fn, const std::string& mangledName, const TypePtr& ownerClass = nullptr);
    void genClass(const ClassDecl* cls);
    void genConstructor(const ClassDecl* cls, const ConstructorDecl& ctor, size_t index);
    void genDestructor(const ClassDecl* cls);

    llvm::Value* genBlockValue(const BlockStmt* block, const TypePtr& resultTy, bool createScope = true);
    llvm::Value* genIfValue(const IfStmt* stmt, const TypePtr& resultTy);
    llvm::Value* genMatchValue(const MatchStmt* stmt, const TypePtr& resultTy);
    void emitPatternMatchAndBind(const Expr* pat, const TypePtr& scrTy, llvm::Value* scrVal,
                                 llvm::BasicBlock* failBB, bool allowBareIdentBind);
    void genBlock(const BlockStmt* block, bool createScope = true);
    void genStmt(const Stmt* stmt);
    void genVarDecl(const VarDeclStmt* decl);
    void genDestructureDecl(const DestructureDeclStmt* decl);
    void genLetElseStmt(const LetElseStmt* stmt);
    void genAssign(const AssignStmt* stmt);
    void genIf(const IfStmt* stmt);
    std::optional<bool> evalTargetCond(const Expr* cond) const;
    void genWhile(const WhileStmt* stmt);
    void genDoWhile(const DoWhileStmt* stmt);
    void genFor(const ForStmt* stmt);
    void genForeach(const ForeachStmt* stmt);
    void genMatch(const MatchStmt* stmt);

    llvm::Value* genExpr(const Expr* expr);
    llvm::Value* genLambda(const LambdaExpr* lam, bool rawCFunction = false);
    llvm::Value* genLValuePtr(const Expr* expr, TypePtr* outType = nullptr);
};

} // namespace iyal
