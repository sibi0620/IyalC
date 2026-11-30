#pragma once

#include "ast/AST.hpp"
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
};

class SemanticAnalyzer {
public:
    void analyze(const Program& program);

    const std::vector<SemanticError>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }

    TypePtr getExprType(const Expr* e) const;
    TypePtr getVarType(const VarDeclStmt* v) const;
    TypePtr lookupType(const std::string& name) const;
    TypePtr lookupValueType(const std::string& name) const;
    TypePtr resolveTypeNodePublic(const TypeNode* node) { return resolveTypeNode(node); }
    const std::vector<std::unique_ptr<Stmt>>& instantiatedDecls() const { return instantiatedDecls_; }
    std::string getResolvedGenericName(const Expr* e) const;

private:
    std::vector<std::unordered_map<std::string, Symbol>> scopes_;
    std::vector<SemanticError> errors_;

    std::unordered_map<const Expr*, TypePtr> exprTypes_;
    std::unordered_map<const VarDeclStmt*, TypePtr> varTypes_;
    std::unordered_map<const Expr*, std::string> resolvedGenericNames_;

    // Generic templates & monomorphized instances
    std::unordered_map<std::string, const StructDecl*> genericStructs_;
    std::unordered_map<std::string, const ClassDecl*> genericClasses_;
    std::unordered_map<std::string, const FuncDecl*> genericFuncs_;
    std::unordered_map<std::string, TypePtr> instantiatedTypes_;
    std::vector<std::unique_ptr<Stmt>> instantiatedDecls_;

    TypePtr currentReturnType_;
    TypePtr currentClass_;
    int loopDepth_ = 0;

    std::string mangleGenericName(const std::string& base, const std::vector<TypePtr>& args) const;
    TypePtr instantiateGenericType(const std::string& name,
                                   const std::vector<std::unique_ptr<TypeNode>>& typeArgs,
                                   const SourceLocation& loc);
    TypePtr instantiateGenericFunc(const std::string& name,
                                   const std::vector<std::unique_ptr<TypeNode>>& typeArgs,
                                   const SourceLocation& loc,
                                   std::string* outMangled = nullptr);

    void pushScope();
    void popScope();
    bool declareSymbol(const Symbol& sym);
    const Symbol* lookupSymbol(const std::string& name) const;

    void error(const SourceLocation& loc, const std::string& msg, const std::string& hint = "");

    TypePtr resolveTypeNode(const TypeNode* node);
    void predeclareTopLevel(const Stmt* stmt);
    void predeclareTypeDecl(const Stmt* stmt);

    void checkTopLevelDecl(const Stmt* stmt);
    void checkFuncDecl(const FuncDecl* fn, const TypePtr& ownerClass = nullptr);
    void checkClassDecl(const ClassDecl* cls);
    void checkBlock(const BlockStmt* block, bool createScope = true);
    void checkBlockWithExtraVar(const BlockStmt* block, const std::string& varName, const TypePtr& varTy, const SourceLocation& loc);
    void checkStmt(const Stmt* stmt);
    void checkVarDecl(const VarDeclStmt* decl);
    void checkAssign(const AssignStmt* stmt);
    void checkIf(const IfStmt* stmt);
    void checkWhile(const WhileStmt* stmt);
    void checkDoWhile(const DoWhileStmt* stmt);
    void checkFor(const ForStmt* stmt);
    void checkForeach(const ForeachStmt* stmt);
    void checkMatch(const MatchStmt* stmt);

    TypePtr checkExpr(const Expr* expr);
    bool isLValueMutable(const Expr* expr, std::string& reasonOut) const;
    bool isAssignable(const TypePtr& target, const TypePtr& value) const;
};

} // namespace iyal
