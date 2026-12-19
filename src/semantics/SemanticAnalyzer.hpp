#pragma once

#include "ast/AST.hpp"
#include "semantics/MIR.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/Type.hpp"
#include <string>
#include <unordered_map>
#include <vector>

namespace iyal {

struct SemanticError {
    SourceLocation loc;
    std::string message;
    std::string hint;
};

struct Symbol {
    std::string name;
    TypePtr type;
    bool isMutable = false;
    bool isConst = false;
    bool isType = false;
    SourceLocation loc;
    bool isLocalVar = false;
    mutable bool isUsed = false;
    bool isPublic = true;
};

class SemanticAnalyzer {
public:
    void analyze(const Program& program, const ModuleGraph* moduleGraph = nullptr,
                 const std::string& targetTriple = "");
    const std::string& targetOs() const { return targetOs_; }
    const std::string& targetArch() const { return targetArch_; }

    const std::vector<SemanticError>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }
    const std::vector<SemanticError>& warnings() const { return warnings_; }
    bool evalConstIntPublic(const Expr* e, int64_t& out) const { return evalConstInt(e, out); }

    TypePtr getExprType(const Expr* e) const;
    TypePtr getVarType(const VarDeclStmt* v) const;
    TypePtr getDestructureInitType(const DestructureDeclStmt* d) const;
    TypePtr lookupType(const std::string& name) const;
    TypePtr lookupValueType(const std::string& name) const;
    TypePtr lookupTypeNode(const TypeNode* node) const;
    const std::vector<std::unique_ptr<Stmt>>& instantiatedDecls() const { return instantiatedDecls_; }
    std::string getResolvedGenericName(const Expr* e) const;
    std::string getResolvedSymbolName(const Expr* e) const;
    std::string resolveSymbolAlias(const std::string& name) const;
    TypePtr getTryReturnType(const Expr* e) const;
    std::string getBuiltinPrintName(const CallExpr* call) const;
    static std::vector<std::string> parsePrintFormatSegments(const std::string& fmt);
    static size_t countPrintPlaceholders(const std::string& fmt);

    struct CapturedVar {
        std::string name;
        TypePtr type;
    };
    const std::vector<CapturedVar>& getLambdaCaptures(const LambdaExpr* lam) const;
    const std::vector<const Expr*>& getResolvedCallArgs(const CallExpr* call) const;
    size_t getResolvedCtorIndex(const CallExpr* call) const;
    std::string getResolvedAssignOp(const AssignStmt* stmt) const;
    const std::unordered_map<std::string, Symbol>& allDeclaredSymbols() const { return allDeclaredSymbols_; }
    std::vector<std::pair<std::string, Symbol>> getModuleMembers(const Type* modTy) const;
    const MIRProgram& mirProgram() const { return mirProgram_; }

private:
    struct LambdaCaptureCtx {
        const LambdaExpr* lam = nullptr;
        size_t scopeDepth = 0;
    };
    std::vector<std::unordered_map<std::string, Symbol>> scopes_;
    std::vector<SemanticError> errors_;
    std::vector<SemanticError> warnings_;

    std::unordered_map<const Expr*, TypePtr> exprTypes_;
    std::unordered_map<const VarDeclStmt*, TypePtr> varTypes_;
    std::unordered_map<const DestructureDeclStmt*, TypePtr> destructureTypes_;
    std::unordered_map<const TypeNode*, TypePtr> typeNodeTypes_;
    std::unordered_map<std::string, int64_t> constIntValues_;
    std::unordered_map<const Expr*, std::string> resolvedGenericNames_;
    std::unordered_map<const Expr*, std::string> resolvedSymbolNames_;
    std::unordered_map<std::string, std::string> symbolAliasTargets_;
    struct ModuleMember {
        std::string localName;
        std::string actualName;
        Symbol sym;
    };
    std::unordered_map<const Type*, std::unordered_map<std::string, ModuleMember>> moduleMembers_;
    std::unordered_map<const Expr*, TypePtr> tryReturnTypes_;
    std::unordered_map<const LambdaExpr*, std::vector<CapturedVar>> lambdaCaptures_;
    std::unordered_map<const CallExpr*, std::vector<const Expr*>> resolvedCallArgs_;
    std::unordered_map<const CallExpr*, size_t> resolvedCtorIndices_;
    std::unordered_map<const AssignStmt*, std::string> resolvedAssignOps_;
    std::unordered_map<const CallExpr*, std::string> builtinPrintCalls_;
    std::unordered_map<std::string, Symbol> allDeclaredSymbols_;
    std::vector<LambdaCaptureCtx> lambdaCaptureStack_;

    // Generic templates & monomorphized instances
    std::unordered_map<std::string, const StructDecl*> genericStructs_;
    std::unordered_map<std::string, const EnumDecl*> genericEnums_;
    std::unordered_map<std::string, const ClassDecl*> genericClasses_;
    std::unordered_map<std::string, const FuncDecl*> genericFuncs_;
    std::unordered_map<std::string, const TypeAliasDecl*> genericTypeAliases_;
    struct GenericMethodTemplate {
        std::string ownerTypeName;
        const FuncDecl* decl = nullptr;
        bool isPublic = true;
    };
    std::unordered_map<std::string, GenericMethodTemplate> genericMethods_;
    std::unordered_map<std::string, const FuncDecl*> constFuncs_;
    std::unordered_map<std::string, TypePtr> instantiatedTypes_;
    std::vector<std::unique_ptr<Stmt>> instantiatedDecls_;
    MIRProgram mirProgram_;
    std::string targetOs_;
    std::string targetArch_;

    TypePtr currentReturnType_;
    TypePtr currentClass_;
    int loopDepth_ = 0;
    int deferDepth_ = 0;
    bool inTransientTypeClone_ = false;
    std::vector<std::string> loopLabels_;
    std::unordered_set<std::string> activeTypeAliases_;

    std::string mangleGenericName(const std::string& base, const std::vector<TypePtr>& args) const;
    TypePtr instantiateGenericType(const std::string& name,
                                   const std::vector<std::unique_ptr<TypeNode>>& typeArgs,
                                   const SourceLocation& loc);
    TypePtr instantiateGenericFunc(const std::string& name,
                                   const std::vector<std::unique_ptr<TypeNode>>& typeArgs,
                                   const SourceLocation& loc,
                                   std::string* outMangled = nullptr);
    TypePtr instantiateGenericFuncFromTypes(const std::string& name,
                                            const std::vector<TypePtr>& resolvedArgs,
                                            const SourceLocation& loc,
                                            std::string* outMangled = nullptr);
    TypePtr instantiateGenericMethodFromTypes(const std::string& ownerName,
                                              const std::string& methodName,
                                              const std::vector<TypePtr>& resolvedArgs,
                                              const SourceLocation& loc,
                                              std::string* outMangledMethod = nullptr);
    bool inferGenericCallTypeArgs(const FuncDecl* tmpl,
                                  const std::string& label,
                                  const CallExpr* call,
                                  const SourceLocation& loc,
                                  std::vector<TypePtr>& outResolvedArgs);

    void pushScope();
    void popScope();
    bool declareSymbol(const Symbol& sym);
    const Symbol* lookupSymbol(const std::string& name) const;
    const Symbol* lookupSymbolWithDepth(const std::string& name, size_t* outDepth) const;
    void recordCaptureIfNeeded(const std::string& name, const TypePtr& type, size_t symDepth);

    void error(const SourceLocation& loc, const std::string& msg, const std::string& hint = "");
    void warn(const SourceLocation& loc, const std::string& msg, const std::string& hint = "");
    bool evalConstInt(const Expr* e, int64_t& out) const;
    bool evalConstExpr(const Expr* e, const std::unordered_map<std::string, int64_t>& env,
                       int64_t& out, int& steps, int depth) const;
    bool evalConstBool(const Expr* e, const std::unordered_map<std::string, int64_t>& env,
                       bool& out, int& steps, int depth) const;

    TypePtr resolveTypeNode(const TypeNode* node);
    TypePtr buildFunctionType(const std::vector<Param>& params, const TypeNode* returnType,
                              const TypePtr& overrideRet = nullptr, bool isVariadic = false,
                              bool allowDefaultArgs = true);
    void populateRecordFields(const std::vector<FieldDecl>& fields, const std::string& kindLabel,
                              const std::string& ownerName, bool forcePublic, const TypePtr& targetTy);
    bool mapCallArguments(const CallExpr* call, const TypePtr& fnTy, bool emitErrors,
                          std::vector<const Expr*>& outMapped,
                          std::vector<const Expr*>* outVariadic = nullptr);
    void predeclareTopLevel(const Stmt* stmt);
    void predeclareTypeDecl(const Stmt* stmt);
    void registerImportBindings(const ImportDecl* imp, const ModuleGraph* moduleGraph);
    const ModuleMember* lookupModuleMember(const std::string& modAlias, const std::string& memberName,
                                           const SourceLocation& loc, bool reportIfMissing = true);
    void checkSymbolVisibility(const Symbol& sym, const SourceLocation& useLoc);

    void checkTopLevelDecl(const Stmt* stmt);
    void checkFuncDecl(const FuncDecl* fn, const TypePtr& ownerClass = nullptr);
    void checkClassDecl(const ClassDecl* cls);
    TypePtr checkBlockValue(const BlockStmt* block, bool createScope = true, const TypePtr& expectedTy = nullptr,
                            bool expectValue = false);
    TypePtr checkIfValue(const IfStmt* stmt, const TypePtr& expectedTy = nullptr, bool expectValue = false);
    TypePtr checkMatchValue(const MatchStmt* stmt, const TypePtr& expectedTy = nullptr, bool expectValue = false);
    void checkPatternBind(const Expr* pat, const TypePtr& scrTy, const SourceLocation& loc,
                          bool allowBareIdentBind,
                          std::unordered_map<std::string, bool>* coveredEnumVariants = nullptr,
                          std::unordered_set<std::string>* seenBindings = nullptr);
    void checkBlock(const BlockStmt* block, bool createScope = true);
    void checkBlockWithExtraVar(const BlockStmt* block, const std::string& varName, const TypePtr& varTy,
                                const SourceLocation& loc, const Expr* guardExpr = nullptr);
    void checkStmt(const Stmt* stmt);
    void checkVarDecl(const VarDeclStmt* decl);
    void checkDestructureDecl(const DestructureDeclStmt* decl);
    void checkLetElseStmt(const LetElseStmt* stmt);
    void checkAssign(const AssignStmt* stmt);
    void checkIf(const IfStmt* stmt);
    void checkWhile(const WhileStmt* stmt);
    void checkDoWhile(const DoWhileStmt* stmt);
    void checkFor(const ForStmt* stmt);
    void checkForeach(const ForeachStmt* stmt);
    void checkMatch(const MatchStmt* stmt);

    TypePtr checkExpr(const Expr* expr);
    TypePtr checkExprWithExpected(const Expr* expr, const TypePtr& expectedTy);
    TypePtr checkLambdaExpr(const LambdaExpr* lam, const TypePtr& expectedFnTy);
    bool tryNarrowLiteralExpr(const TypePtr& targetTy, const Expr* expr);
    bool isLValueMutable(const Expr* expr, std::string& reasonOut) const;
    bool isAssignable(const TypePtr& target, const TypePtr& value) const;
    void checkBuiltinPrintCall(const CallExpr* call, const std::string& fnName);
    void resolveCallArguments(const CallExpr* call, const TypePtr& fnTy, bool isCtor = false);
    void checkClassConstructorCall(const CallExpr* call, const TypePtr& clsTy);
    void checkTypeConstraints(const std::vector<std::string>& typeParams,
                              const std::unordered_map<std::string, std::vector<std::string>>& bounds,
                              const std::vector<TypePtr>& resolvedArgs,
                              const SourceLocation& loc);
};

} // namespace iyal
