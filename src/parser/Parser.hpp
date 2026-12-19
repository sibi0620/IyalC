#pragma once

#include "ast/AST.hpp"
#include "lexer/Token.hpp"
#include <string>
#include <vector>

namespace iyal {

struct ParseError {
    SourceLocation loc;
    std::string message;
    std::string hint;
};

class Parser {
public:
    explicit Parser(std::vector<Token> tokens);

    std::unique_ptr<Program> parseProgram();

    const std::vector<ParseError>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }

private:
    std::vector<Token> tokens_;
    size_t pos_ = 0;
    std::vector<ParseError> errors_;

    const Token& peek(size_t ahead = 0) const;
    const Token& previous() const;
    bool isAtEnd() const;
    bool check(TokenKind kind) const;
    bool match(TokenKind kind);
    const Token& advance();
    const Token& expect(TokenKind kind, const std::string& msg, const std::string& hint = "");

    void reportError(const SourceLocation& loc, const std::string& msg, const std::string& hint = "");
    void synchronize();
    void synchronizeTopLevel();

    // Top-level & declarations
    void parseTopLevelInto(std::vector<std::unique_ptr<Stmt>>& out);
    std::unique_ptr<Stmt> parseTopLevelDecl(std::vector<std::unique_ptr<Stmt>>* batchOut = nullptr,
                                            std::string* outTargetOs = nullptr,
                                            std::string* outTargetArch = nullptr);
    std::unique_ptr<ImportDecl> parseImportDecl();
    std::unique_ptr<ExternDecl> parseExternSignature(const std::string& abi, const SourceLocation& loc,
                                                     bool isPublic = true, bool requireSeyal = true);
    void parseExternDeclInto(std::vector<std::unique_ptr<Stmt>>& out, bool isPublic = true);
    std::unique_ptr<ExternDecl> parseExternDecl();
    std::unique_ptr<FuncDecl> parseFuncDecl(bool isPublic = true);
    std::vector<Param> parseParamList();
    std::vector<std::string> parseTypeParamList(
        std::unordered_map<std::string, std::vector<std::string>>* outBounds = nullptr);
    bool looksLikeTypeArgList() const;
    void expectClosingAngle(const char* msg);
    std::vector<std::unique_ptr<TypeNode>> tryParseTypeArgList();
    std::unique_ptr<Stmt> parseTypeDecl();
    std::unique_ptr<StructDecl> parseStructDecl(const std::string& name, const SourceLocation& loc);
    std::unique_ptr<EnumDecl> parseEnumDecl(const std::string& name, const SourceLocation& loc);
    std::unique_ptr<ClassDecl> parseClassDecl(const std::string& name, const SourceLocation& loc);
    std::unique_ptr<InterfaceDecl> parseInterfaceDecl(const std::string& name, const SourceLocation& loc);
    std::unique_ptr<ExtBlockDecl> parseExtBlockDecl(bool isPublic = true);

    // Types
    std::unique_ptr<TypeNode> parseType();

    // Statements
    std::unique_ptr<BlockStmt> parseBlock(std::unique_ptr<Expr>* outTailExpr = nullptr);
    std::unique_ptr<Stmt> parseStmt(std::unique_ptr<Expr>* outTailExpr = nullptr);
    std::unique_ptr<Stmt> parseLabeledLoop();
    std::unique_ptr<Stmt> parseLetElseOrVarDecl();
    std::unique_ptr<VarDeclStmt> parseVarDecl(bool isConst);
    std::unique_ptr<DestructureDeclStmt> parseDestructureDecl();
    std::unique_ptr<Expr> parseCondMarker(std::unique_ptr<Expr>* outLetPattern = nullptr);
    std::unique_ptr<Stmt> parseCondStartStmt(); // @(cond) -> enil or varai
    std::unique_ptr<IfStmt> parseIfStmt(std::unique_ptr<Expr> firstCond, const SourceLocation& loc,
                                        std::unique_ptr<Expr> firstLetPat = nullptr);
    std::unique_ptr<WhileStmt> parseWhileStmt(std::unique_ptr<Expr> cond, const SourceLocation& loc,
                                              std::unique_ptr<Expr> letPat = nullptr);
    std::unique_ptr<DoWhileStmt> parseDoWhileStmt();
    std::unique_ptr<ForStmt> parseForStmt();
    std::unique_ptr<ForeachStmt> parseForeachStmt();
    std::unique_ptr<MatchStmt> parseMatchStmt();
    std::unique_ptr<ReturnStmt> parseReturnStmt();
    std::unique_ptr<DeferStmt> parseDeferStmt();
    std::unique_ptr<Stmt> parseAssignOrExprStmt(std::unique_ptr<Expr>* outTailExpr = nullptr);

    // Expressions
    bool hasTernaryColonAhead() const;
    bool isStructLitAhead() const;
    bool isArrowLambdaAhead() const;
    std::vector<FieldInit> parseStructLitFields();
    std::unique_ptr<Expr> parseExpr();
    std::unique_ptr<Expr> parsePipeline();
    std::unique_ptr<Expr> parseTernary();
    std::unique_ptr<Expr> parseCoalesce();
    std::unique_ptr<Expr> parseCast();
    std::unique_ptr<Expr> parseLogicalOr();
    std::unique_ptr<Expr> parseLogicalAnd();
    std::unique_ptr<Expr> parseBitOr();
    std::unique_ptr<Expr> parseBitXor();
    std::unique_ptr<Expr> parseBitAnd();
    std::unique_ptr<Expr> parseEquality();
    std::unique_ptr<Expr> parseRelational();
    std::unique_ptr<Expr> parseShift();
    std::unique_ptr<Expr> parseAdditive();
    std::unique_ptr<Expr> parseMultiplicative();
    std::unique_ptr<Expr> parseUnary();
    std::unique_ptr<Expr> parsePostfix();
    std::unique_ptr<Expr> parsePrimary();
    bool suppressStructLit_ = false;
    bool inPatternContext_ = false;
    int pendingGt_ = 0;
    int ternaryThenDepth_ = 0;
};

} // namespace iyal
