#pragma once

#include "lexer/Token.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace iyal {

// ============================================================================
// Type AST Nodes
// ============================================================================

struct Expr;

struct TypeNode {
    SourceLocation loc;
    virtual ~TypeNode() = default;
};

struct PrimitiveTypeNode : TypeNode {
    TokenKind kind; // KW_EN*, KW_UEN*, KW_THASAM*, KW_EZHUTHU, KW_SORGAL, KW_ALAVU, KW_UALAVU, KW_BOOLIUM, KW_INMAI
    PrimitiveTypeNode(SourceLocation l, TokenKind k) : kind(k) { loc = std::move(l); }
};

struct NamedTypeNode : TypeNode {
    std::string name;
    std::vector<std::unique_ptr<TypeNode>> typeArgs;
    std::string qualifier; // optional module alias (e.g. M.Type)
    NamedTypeNode(SourceLocation l, std::string n, std::vector<std::unique_ptr<TypeNode>> args = {},
                  std::string qual = "")
        : name(std::move(n)), typeArgs(std::move(args)), qualifier(std::move(qual)) { loc = std::move(l); }
};

struct PointerTypeNode : TypeNode {
    std::unique_ptr<TypeNode> pointee;
    PointerTypeNode(SourceLocation l, std::unique_ptr<TypeNode> p)
        : pointee(std::move(p)) { loc = std::move(l); }
};

struct ArrayTypeNode : TypeNode {
    std::unique_ptr<TypeNode> elementType;
    uint64_t size = 0;
    std::unique_ptr<Expr> sizeExpr;
    ArrayTypeNode(SourceLocation l, std::unique_ptr<TypeNode> elem, uint64_t sz,
                  std::unique_ptr<Expr> se = nullptr);
    ~ArrayTypeNode() override;
};

struct SliceTypeNode : TypeNode {
    std::unique_ptr<TypeNode> elementType;
    SliceTypeNode(SourceLocation l, std::unique_ptr<TypeNode> elem)
        : elementType(std::move(elem)) { loc = std::move(l); }
};

struct FuncTypeNode : TypeNode {
    std::vector<std::unique_ptr<TypeNode>> paramTypes;
    std::unique_ptr<TypeNode> returnType; // nullptr = inmai
    FuncTypeNode(SourceLocation l,
                 std::vector<std::unique_ptr<TypeNode>> params,
                 std::unique_ptr<TypeNode> ret)
        : paramTypes(std::move(params)), returnType(std::move(ret)) { loc = std::move(l); }
};

struct TupleTypeNode : TypeNode {
    std::vector<std::unique_ptr<TypeNode>> elements;
    TupleTypeNode(SourceLocation l, std::vector<std::unique_ptr<TypeNode>> elems)
        : elements(std::move(elems)) { loc = std::move(l); }
};

// ============================================================================
// Expression AST Nodes
// ============================================================================

struct Expr {
    SourceLocation loc;
    virtual ~Expr() = default;
};

inline ArrayTypeNode::ArrayTypeNode(SourceLocation l, std::unique_ptr<TypeNode> elem, uint64_t sz,
                                    std::unique_ptr<Expr> se)
    : elementType(std::move(elem)), size(sz), sizeExpr(std::move(se)) { loc = std::move(l); }
inline ArrayTypeNode::~ArrayTypeNode() = default;

struct IntLitExpr : Expr {
    uint64_t value;
    TokenKind suffixType = TokenKind::END_OF_FILE;
    IntLitExpr(SourceLocation l, uint64_t v, TokenKind suf = TokenKind::END_OF_FILE)
        : value(v), suffixType(suf) { loc = std::move(l); }
};

struct FloatLitExpr : Expr {
    double value;
    TokenKind suffixType = TokenKind::END_OF_FILE;
    FloatLitExpr(SourceLocation l, double v, TokenKind suf = TokenKind::END_OF_FILE)
        : value(v), suffixType(suf) { loc = std::move(l); }
};

struct CharLitExpr : Expr {
    char value;
    CharLitExpr(SourceLocation l, char v) : value(v) { loc = std::move(l); }
};

struct StringLitExpr : Expr {
    std::string value;
    StringLitExpr(SourceLocation l, std::string v) : value(std::move(v)) { loc = std::move(l); }
};

struct InterpStringExpr : Expr {
    std::vector<std::string> literals;         // N + 1 literal segments
    std::vector<std::unique_ptr<Expr>> exprs;  // N interpolated expressions
    explicit InterpStringExpr(SourceLocation l) { loc = std::move(l); }
};

struct BoolLitExpr : Expr {
    bool value;
    BoolLitExpr(SourceLocation l, bool v) : value(v) { loc = std::move(l); }
};

struct NullLitExpr : Expr {
    explicit NullLitExpr(SourceLocation l) { loc = std::move(l); }
};

struct ThisExpr : Expr {
    explicit ThisExpr(SourceLocation l) { loc = std::move(l); }
};

struct IdentExpr : Expr {
    std::string name;
    std::vector<std::unique_ptr<TypeNode>> typeArgs;
    IdentExpr(SourceLocation l, std::string n, std::vector<std::unique_ptr<TypeNode>> args = {})
        : name(std::move(n)), typeArgs(std::move(args)) { loc = std::move(l); }
};

struct UnaryExpr : Expr {
    TokenKind op; // BANG, MINUS, AMP, STAR
    std::unique_ptr<Expr> operand;
    UnaryExpr(SourceLocation l, TokenKind o, std::unique_ptr<Expr> rhs)
        : op(o), operand(std::move(rhs)) { loc = std::move(l); }
};

struct BinaryExpr : Expr {
    TokenKind op;
    std::unique_ptr<Expr> lhs;
    std::unique_ptr<Expr> rhs;
    BinaryExpr(SourceLocation l, TokenKind o, std::unique_ptr<Expr> left, std::unique_ptr<Expr> right)
        : op(o), lhs(std::move(left)), rhs(std::move(right)) { loc = std::move(l); }
};

struct CastExpr : Expr {
    std::unique_ptr<Expr> expr;
    std::unique_ptr<TypeNode> targetType;
    CastExpr(SourceLocation l, std::unique_ptr<Expr> e, std::unique_ptr<TypeNode> t)
        : expr(std::move(e)), targetType(std::move(t)) { loc = std::move(l); }
};

struct CallExpr : Expr {
    std::unique_ptr<Expr> callee;
    std::vector<std::unique_ptr<Expr>> args;
    std::vector<std::string> argNames;
    CallExpr(SourceLocation l, std::unique_ptr<Expr> c, std::vector<std::unique_ptr<Expr>> a,
             std::vector<std::string> names = {})
        : callee(std::move(c)), args(std::move(a)), argNames(std::move(names)) { loc = std::move(l); }
};

struct MemberExpr : Expr {
    std::unique_ptr<Expr> object;
    std::string member;
    std::vector<std::unique_ptr<TypeNode>> typeArgs;
    MemberExpr(SourceLocation l, std::unique_ptr<Expr> obj, std::string m,
               std::vector<std::unique_ptr<TypeNode>> args = {})
        : object(std::move(obj)), member(std::move(m)), typeArgs(std::move(args)) { loc = std::move(l); }
};

struct IndexExpr : Expr {
    std::unique_ptr<Expr> array;
    std::unique_ptr<Expr> index;
    IndexExpr(SourceLocation l, std::unique_ptr<Expr> arr, std::unique_ptr<Expr> idx)
        : array(std::move(arr)), index(std::move(idx)) { loc = std::move(l); }
};

struct SliceExpr : Expr {
    std::unique_ptr<Expr> target;
    std::unique_ptr<Expr> start; // nullable -> 0
    std::unique_ptr<Expr> end;   // nullable -> target.alavu
    SliceExpr(SourceLocation l, std::unique_ptr<Expr> t, std::unique_ptr<Expr> s, std::unique_ptr<Expr> e)
        : target(std::move(t)), start(std::move(s)), end(std::move(e)) { loc = std::move(l); }
};

struct FieldInit {
    SourceLocation loc;
    std::string name;
    std::unique_ptr<Expr> value;
};

struct StructLitExpr : Expr {
    std::string typeName;
    std::vector<std::unique_ptr<TypeNode>> typeArgs;
    std::vector<FieldInit> fields;
    std::string qualifier; // optional module alias (e.g. M.Point { x: 1 })
    StructLitExpr(SourceLocation l, std::string tn, std::vector<FieldInit> f,
                  std::vector<std::unique_ptr<TypeNode>> args = {}, std::string qual = "")
        : typeName(std::move(tn)), typeArgs(std::move(args)), fields(std::move(f)),
          qualifier(std::move(qual)) { loc = std::move(l); }
};

struct ArrayLitExpr : Expr {
    std::vector<std::unique_ptr<Expr>> elements;
    std::unique_ptr<Expr> repeatCount; // non-null for [val; N] repeat literals
    ArrayLitExpr(SourceLocation l, std::vector<std::unique_ptr<Expr>> elems,
                 std::unique_ptr<Expr> rc = nullptr)
        : elements(std::move(elems)), repeatCount(std::move(rc)) { loc = std::move(l); }
};

struct TupleLitExpr : Expr {
    std::vector<std::unique_ptr<Expr>> elements;
    TupleLitExpr(SourceLocation l, std::vector<std::unique_ptr<Expr>> elems)
        : elements(std::move(elems)) { loc = std::move(l); }
};

struct SizeOfExpr : Expr {
    std::unique_ptr<TypeNode> targetType;
    SizeOfExpr(SourceLocation l, std::unique_ptr<TypeNode> t)
        : targetType(std::move(t)) { loc = std::move(l); }
};

struct MacroCallExpr : Expr {
    std::string name;
    std::vector<std::unique_ptr<Expr>> args;
    std::vector<std::unique_ptr<TypeNode>> typeArgs; // optional type arg for type_name!(T), field_count!(T)
    MacroCallExpr(SourceLocation l, std::string n, std::vector<std::unique_ptr<Expr>> a,
                  std::vector<std::unique_ptr<TypeNode>> tArgs = {})
        : name(std::move(n)), args(std::move(a)), typeArgs(std::move(tArgs)) { loc = std::move(l); }
};

struct TryExpr : Expr {
    std::unique_ptr<Expr> expr;
    TryExpr(SourceLocation l, std::unique_ptr<Expr> e)
        : expr(std::move(e)) { loc = std::move(l); }
};

struct TernaryExpr : Expr {
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Expr> thenExpr;
    std::unique_ptr<Expr> elseExpr;
    TernaryExpr(SourceLocation l, std::unique_ptr<Expr> c, std::unique_ptr<Expr> t, std::unique_ptr<Expr> e)
        : cond(std::move(c)), thenExpr(std::move(t)), elseExpr(std::move(e)) { loc = std::move(l); }
};

struct BlockStmt;
struct IfStmt;
struct MatchStmt;
struct Param;

struct BlockExpr : Expr {
    std::unique_ptr<BlockStmt> block;
    BlockExpr(SourceLocation l, std::unique_ptr<BlockStmt> b);
    ~BlockExpr() override;
};

struct IfExpr : Expr {
    std::unique_ptr<IfStmt> ifStmt;
    IfExpr(SourceLocation l, std::unique_ptr<IfStmt> s);
    ~IfExpr() override;
};

struct MatchExpr : Expr {
    std::unique_ptr<MatchStmt> matchStmt;
    MatchExpr(SourceLocation l, std::unique_ptr<MatchStmt> s);
    ~MatchExpr() override;
};

struct LambdaExpr : Expr {
    std::vector<std::pair<std::string, std::unique_ptr<TypeNode>>> params;
    std::unique_ptr<TypeNode> returnType; // nullptr = inmai
    std::unique_ptr<BlockStmt> body;
};

// ============================================================================
// Statement & Declaration AST Nodes
// ============================================================================

struct Stmt {
    SourceLocation loc;
    std::string targetOsFilter;
    std::string targetArchFilter;
    virtual ~Stmt() = default;
};

inline std::string normalizeTargetOsName(std::string s) {
    for (auto& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (s == "win32" || s == "mingw" || s == "mingw32") return "windows";
    if (s == "darwin") return "macos";
    return s;
}

inline std::string normalizeTargetArchName(std::string s) {
    for (auto& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (s == "amd64") return "x86_64";
    if (s == "arm64") return "aarch64";
    if (s == "i686") return "i386";
    return s;
}

inline std::string hostTargetOsName() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__FreeBSD__)
    return "freebsd";
#else
    return "linux";
#endif
}

inline std::string hostTargetArchName() {
#if defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "aarch64";
#elif defined(__i386__) || defined(_M_IX86)
    return "i386";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm";
#else
    return "unknown";
#endif
}

inline void resolveTargetOsAndArch(const std::string& triple,
                                   std::string& outOs,
                                   std::string& outArch) {
    if (triple.empty()) {
        outOs = hostTargetOsName();
        outArch = hostTargetArchName();
        return;
    }
    std::string lower = triple;
    for (auto& ch : lower) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (lower.find("windows") != std::string::npos || lower.find("mingw") != std::string::npos ||
        lower.find("win32") != std::string::npos) {
        outOs = "windows";
    } else if (lower.find("linux") != std::string::npos) {
        outOs = "linux";
    } else if (lower.find("darwin") != std::string::npos || lower.find("macos") != std::string::npos ||
               lower.find("apple") != std::string::npos) {
        outOs = "macos";
    } else if (lower.find("freebsd") != std::string::npos) {
        outOs = "freebsd";
    } else {
        outOs = hostTargetOsName();
    }

    size_t dash = lower.find('-');
    std::string archTok = (dash == std::string::npos) ? lower : lower.substr(0, dash);
    outArch = archTok.empty() ? hostTargetArchName() : normalizeTargetArchName(archTok);
}

inline bool targetTokenListMatches(const std::string& filter,
                                   const std::string& actual,
                                   std::string (*normalizer)(std::string)) {
    if (filter.empty()) return true;
    size_t start = 0;
    while (start <= filter.size()) {
        size_t sep = filter.find_first_of(",|", start);
        std::string tok = (sep == std::string::npos) ? filter.substr(start) : filter.substr(start, sep - start);
        size_t l = 0;
        while (l < tok.size() && (tok[l] == ' ' || tok[l] == '\t')) ++l;
        size_t r = tok.size();
        while (r > l && (tok[r - 1] == ' ' || tok[r - 1] == '\t')) --r;
        if (r > l && normalizer(tok.substr(l, r - l)) == actual) {
            return true;
        }
        if (sep == std::string::npos) break;
        start = sep + 1;
    }
    return false;
}

inline bool stmtMatchesTarget(const Stmt* s, const std::string& osName, const std::string& archName) {
    if (!s) return true;
    if (!targetTokenListMatches(s->targetOsFilter, osName, normalizeTargetOsName)) return false;
    if (!targetTokenListMatches(s->targetArchFilter, archName, normalizeTargetArchName)) return false;
    return true;
}

struct BlockStmt : Stmt {
    std::vector<std::unique_ptr<Stmt>> statements;
    std::unique_ptr<Expr> tailExpr; // optional value-yielding trailing expression without ';'
    explicit BlockStmt(SourceLocation l) { loc = std::move(l); }
};

inline BlockExpr::BlockExpr(SourceLocation l, std::unique_ptr<BlockStmt> b)
    : block(std::move(b)) { loc = std::move(l); }
inline BlockExpr::~BlockExpr() = default;

struct VarDeclStmt : Stmt {
    bool isConst = false;   // maradha
    bool isMutable = false; // maari
    bool isPublic = true;   // top-level pothu/thani visibility
    std::string name;
    std::unique_ptr<TypeNode> typeAnnotation; // nullptr when inferred via :=
    std::unique_ptr<Expr> initializer;
};

struct DestructureBinding {
    SourceLocation loc;
    std::string fieldName;
    std::string localName;
    bool isMutable = false;
};

struct DestructureDeclStmt : Stmt {
    bool isTuple = false;
    std::vector<DestructureBinding> bindings;
    std::unique_ptr<Expr> initializer;
};

struct AssignStmt : Stmt {
    TokenKind op = TokenKind::EQ; // EQ, PLUS_EQ, MINUS_EQ, STAR_EQ, SLASH_EQ, PERCENT_EQ
    std::unique_ptr<Expr> target;
    std::unique_ptr<Expr> value;
    AssignStmt(SourceLocation l, std::unique_ptr<Expr> t, std::unique_ptr<Expr> v, TokenKind o = TokenKind::EQ)
        : op(o), target(std::move(t)), value(std::move(v)) { loc = std::move(l); }
};

struct DeferStmt : Stmt {
    std::unique_ptr<Stmt> action;
    bool onErrorOnly = false; // mudivil? (errdefer)
    DeferStmt(SourceLocation l, std::unique_ptr<Stmt> a, bool onErr = false)
        : action(std::move(a)), onErrorOnly(onErr) { loc = std::move(l); }
};

struct LetElseStmt : Stmt {
    std::unique_ptr<Expr> pattern;
    std::unique_ptr<Expr> scrutinee;
    std::unique_ptr<BlockStmt> elseBlock;
};

struct ExprStmt : Stmt {
    std::unique_ptr<Expr> expr;
    ExprStmt(SourceLocation l, std::unique_ptr<Expr> e) : expr(std::move(e)) { loc = std::move(l); }
};

struct IfBranch {
    SourceLocation loc;
    std::unique_ptr<Expr> condition;
    std::unique_ptr<BlockStmt> body;
    std::unique_ptr<Expr> letPattern; // non-null for @(edu Pat := expr) enil
};

struct IfStmt : Stmt {
    IfBranch ifBranch;
    std::vector<IfBranch> elseIfBranches;
    std::unique_ptr<BlockStmt> elseBranch; // optional
};

inline IfExpr::IfExpr(SourceLocation l, std::unique_ptr<IfStmt> s)
    : ifStmt(std::move(s)) { loc = std::move(l); }
inline IfExpr::~IfExpr() = default;

// While loop: [@label:] @(cond) varai { body } or @(edu Pat := expr) varai { body }
struct WhileStmt : Stmt {
    std::string label;
    std::unique_ptr<Expr> condition;
    std::unique_ptr<BlockStmt> body;
    std::unique_ptr<Expr> letPattern;
};

// Do-while loop: [@label:] sei { body } @(cond) varai
struct DoWhileStmt : Stmt {
    std::string label;
    std::unique_ptr<BlockStmt> body;
    std::unique_ptr<Expr> condition;
};

struct ForStmt : Stmt {
    std::string label;
    std::unique_ptr<Stmt> init; // VarDeclStmt or AssignStmt or nullptr
    std::unique_ptr<Expr> condition;
    std::unique_ptr<Stmt> step; // AssignStmt or ExprStmt or nullptr
    std::unique_ptr<BlockStmt> body;
};

struct ForeachStmt : Stmt {
    std::string label;
    std::string varName;
    std::vector<std::string> varNames;
    std::vector<SourceLocation> varLocs;
    std::unique_ptr<Expr> collection;
    std::unique_ptr<Expr> rangeEnd; // non-null for a..b or a..=b range loops
    bool rangeInclusive = false;
    std::unique_ptr<BlockStmt> body;
};

struct MatchArm {
    SourceLocation loc;
    std::unique_ptr<Expr> pattern;
    std::vector<std::unique_ptr<Expr>> extraPatterns; // optional commas: nilai 1, 2, 3 { ... }
    std::unique_ptr<Expr> rangeEnd;                   // optional range: nilai 1..5 or 1..=5 { ... }
    bool rangeInclusive = false;
    std::string bindingName; // optional for tagged union: nilai Enum.Variant(val) { ... }
    std::unique_ptr<BlockStmt> body;
    std::unique_ptr<Expr> guard; // optional @(cond) guard
};

struct MatchStmt : Stmt {
    std::unique_ptr<Expr> scrutinee;
    std::vector<MatchArm> arms;
    std::unique_ptr<BlockStmt> defaultArm; // optional matravai
};

inline MatchExpr::MatchExpr(SourceLocation l, std::unique_ptr<MatchStmt> s)
    : matchStmt(std::move(s)) { loc = std::move(l); }
inline MatchExpr::~MatchExpr() = default;

struct ReturnStmt : Stmt {
    std::unique_ptr<Expr> value; // optional
};

struct BreakStmt : Stmt {
    std::string label;
    explicit BreakStmt(SourceLocation l, std::string lbl = "")
        : label(std::move(lbl)) { loc = std::move(l); }
};

struct ContinueStmt : Stmt {
    std::string label;
    explicit ContinueStmt(SourceLocation l, std::string lbl = "")
        : label(std::move(lbl)) { loc = std::move(l); }
};

// Declarations
struct Decl : Stmt {
    bool isPublic = true; // top-level pothu/thani visibility
    virtual ~Decl() = default;
};

struct Param {
    SourceLocation loc;
    std::string name;
    std::unique_ptr<TypeNode> type;
    std::unique_ptr<Expr> defaultValue;
};

struct FieldDecl {
    SourceLocation loc;
    std::string name;
    std::unique_ptr<TypeNode> type;
    bool isPublic = true;
    std::unique_ptr<Expr> defaultValue;
};

struct FuncDecl : Decl {
    std::string name; // "thodakkam" or identifier
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, std::vector<std::string>> typeParamBounds;
    std::vector<Param> params;
    std::unique_ptr<TypeNode> returnType; // nullptr means inmai (void)
    std::unique_ptr<BlockStmt> body;
    bool isInline = false;
    bool isNoInline = false;
    bool isExportC = false;
    bool isConst = false; // maradha seyal compile-time function
    bool isNaked = false; // @naked: raw assembly body without prologue/epilogue
};

struct ConstructorDecl {
    SourceLocation loc;
    std::vector<Param> params;
    std::unique_ptr<BlockStmt> body;
    bool isPublic = true;
};

struct ExternDecl : Decl {
    std::string abi = "C";
    std::string name;      // Iyal-visible function name
    std::string linkName;  // Actual C/ABI symbol name (if empty, defaults to `name`)
    std::vector<Param> params;
    bool isVariadic = false;
    std::unique_ptr<TypeNode> returnType; // nullptr means inmai (void)
};

struct StructDecl : Decl {
    std::string name;
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, std::vector<std::string>> typeParamBounds;
    std::vector<FieldDecl> fields;
    bool isPacked = false;
    uint32_t alignment = 0;
};

struct EnumVariantDecl {
    SourceLocation loc;
    std::string name;
    std::unique_ptr<TypeNode> payloadType; // nullptr for unit variant
};

struct EnumDecl : Decl {
    std::string name;
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, std::vector<std::string>> typeParamBounds;
    std::vector<EnumVariantDecl> variants;
};

struct ClassDecl : Decl {
    std::string name;
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, std::vector<std::string>> typeParamBounds;
    std::vector<std::string> interfaces;
    std::vector<FieldDecl> fields;
    std::vector<ConstructorDecl> constructors;
    std::unique_ptr<BlockStmt> destructor;
    SourceLocation destructorLoc;
    std::vector<std::unique_ptr<FuncDecl>> methods;
    bool isPacked = false;
    uint32_t alignment = 0;
};

struct InterfaceDecl : Decl {
    std::string name;
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, std::vector<std::string>> typeParamBounds;
    std::vector<std::unique_ptr<FuncDecl>> methods;
};

struct ExtBlockDecl : Decl {
    std::string targetName;
    std::vector<std::unique_ptr<FuncDecl>> methods;
};

struct TestDecl : Decl {
    std::string name;
    std::unique_ptr<BlockStmt> body;
};

struct TypeAliasDecl : Decl {
    std::string name;
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, std::vector<std::string>> typeParamBounds;
    std::unique_ptr<TypeNode> targetType;
};

struct GlobalAsmDecl : Decl {
    std::string code;
    bool isIntel = false;
};

struct ImportItem {
    std::string name;
    std::string alias; // optional local alias via `alias aaga name`
    SourceLocation loc;
};

struct ImportDecl : Decl {
    std::string path;
    std::string libName;
    bool isReexport = false;           // true when prefixed with `pothu`
    std::vector<std::string> items;    // empty = import all
    std::vector<ImportItem> itemSpecs; // full item list with optional aliases
    std::string alias;                 // non-empty = module alias
};

struct Program {
    bool isModule = false;
    bool isFfiModule = false;
    std::string moduleName;
    SourceLocation moduleLoc;
    std::vector<std::unique_ptr<Stmt>> declarations;
};

} // namespace iyal
