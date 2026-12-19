#include "parser/Parser.hpp"
#include <stdexcept>

namespace iyal {

namespace {
struct ParsePanic : public std::runtime_error {
    ParsePanic() : std::runtime_error("parse panic") {}
};

bool isPrimitiveTypeToken(TokenKind k) {
    switch (k) {
        case TokenKind::KW_EN8:
        case TokenKind::KW_EN16:
        case TokenKind::KW_EN32:
        case TokenKind::KW_EN64:
        case TokenKind::KW_UEN8:
        case TokenKind::KW_UEN16:
        case TokenKind::KW_UEN32:
        case TokenKind::KW_UEN64:
        case TokenKind::KW_THASAM32:
        case TokenKind::KW_THASAM64:
        case TokenKind::KW_EZHUTHU:
        case TokenKind::KW_SORGAL:
        case TokenKind::KW_ALAVU:
        case TokenKind::KW_UALAVU:
        case TokenKind::KW_BOOLIUM:
        case TokenKind::KW_INMAI:
        case TokenKind::KW_V4F32:
        case TokenKind::KW_V4F64:
        case TokenKind::KW_V4I32:
            return true;
        default:
            return false;
    }
}
} // namespace

Parser::Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {
    if (tokens_.empty() || tokens_.back().kind != TokenKind::END_OF_FILE) {
        Token eof;
        eof.kind = TokenKind::END_OF_FILE;
        tokens_.push_back(std::move(eof));
    }
}

const Token& Parser::peek(size_t ahead) const {
    if (pos_ + ahead >= tokens_.size()) return tokens_.back();
    return tokens_[pos_ + ahead];
}

const Token& Parser::previous() const {
    if (pos_ == 0) return tokens_[0];
    return tokens_[pos_ - 1];
}

bool Parser::isAtEnd() const {
    return peek().kind == TokenKind::END_OF_FILE;
}

bool Parser::check(TokenKind kind) const {
    return peek().kind == kind;
}

bool Parser::match(TokenKind kind) {
    if (!check(kind)) return false;
    advance();
    return true;
}

const Token& Parser::advance() {
    if (!isAtEnd()) pos_++;
    return previous();
}

void Parser::reportError(const SourceLocation& loc, const std::string& msg, const std::string& hint) {
    errors_.push_back(ParseError{loc, msg, hint});
}

const Token& Parser::expect(TokenKind kind, const std::string& msg, const std::string& hint) {
    if (check(kind)) return advance();
    if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc, msg + " (found '" + peek().lexeme + "')", hint);
    throw ParsePanic();
}

void Parser::synchronize() {
    if (!isAtEnd()) advance();
    while (!isAtEnd()) {
        if (previous().kind == TokenKind::SEMICOLON) return;
        switch (peek().kind) {
            case TokenKind::RBRACE:
            case TokenKind::KW_SEYAL:
            case TokenKind::KW_EDU:
            case TokenKind::KW_MARADHA:
            case TokenKind::KW_VAGAI:
            case TokenKind::KW_THIRUPPU:
            case TokenKind::KW_OVVORU:
            case TokenKind::KW_OVVONDRAGA:
            case TokenKind::KW_PORUTHU:
            case TokenKind::KW_NIRUTHU:
            case TokenKind::KW_THODARU:
            case TokenKind::AT:
                return;
            default:
                advance();
        }
    }
}

void Parser::synchronizeTopLevel() {
    if (!isAtEnd()) advance();
    while (!isAtEnd()) {
        switch (peek().kind) {
            case TokenKind::KW_POTHU:
            case TokenKind::KW_THANI:
            case TokenKind::KW_SEYAL:
            case TokenKind::KW_VAGAI:
            case TokenKind::KW_VIRIVU:
            case TokenKind::KW_MARADHA:
            case TokenKind::KW_SOTHANAI:
            case TokenKind::KW_VELIYIL:
            case TokenKind::KW_THOGUPPU:
            case TokenKind::KW_SERKU:
            case TokenKind::AT:
                return;
            default:
                advance();
        }
    }
}

std::unique_ptr<Program> Parser::parseProgram() {
    auto prog = std::make_unique<Program>();

    // Optional module header at top of file:
    //   thoguppu <name>;
    //   veliyil ["C"] thoguppu <name>;
    if (check(TokenKind::KW_THOGUPPU) ||
        (check(TokenKind::KW_VELIYIL) &&
         (peek(1).kind == TokenKind::KW_THOGUPPU ||
          (peek(1).kind == TokenKind::STRING_LIT && peek(2).kind == TokenKind::KW_THOGUPPU)))) {
        try {
            prog->moduleLoc = peek().loc;
            if (match(TokenKind::KW_VELIYIL)) {
                if (check(TokenKind::STRING_LIT)) {
                    std::string abi = advance().strVal;
                    if (abi != "C" && abi != "c") {
                        reportError(previous().loc,
                                    "Unsupported FFI module ABI '\"" + abi + "\"'; only \"C\" is supported");
                    }
                }
                prog->isFfiModule = true;
            }
            expect(TokenKind::KW_THOGUPPU, "Expected 'thoguppu'");
            if (check(TokenKind::IDENT) || check(TokenKind::KW_SORGAL) || check(TokenKind::KW_PATTIYAL)) {
                prog->moduleName = advance().lexeme;
            } else {
                reportError(peek().loc, "Expected module name after 'thoguppu'");
                throw ParsePanic();
            }
            expect(TokenKind::SEMICOLON, "Expected ';' after 'thoguppu' declaration");
            prog->isModule = true;
        } catch (const ParsePanic&) {
            synchronizeTopLevel();
        }
    }

    while (!isAtEnd()) {
        try {
            if (prog->isFfiModule) {
                SourceLocation loc = peek().loc;
                size_t savedPos = pos_;
                bool isPublic = true;
                if (match(TokenKind::KW_POTHU)) {
                    isPublic = true;
                } else if (match(TokenKind::KW_THANI)) {
                    isPublic = false;
                }
                if (check(TokenKind::AT) || check(TokenKind::KW_VAGAI) ||
                    check(TokenKind::KW_MARADHA) || check(TokenKind::KW_SERKU)) {
                    pos_ = savedPos;
                    parseTopLevelInto(prog->declarations);
                } else if (check(TokenKind::KW_VELIYIL)) {
                    parseExternDeclInto(prog->declarations, isPublic);
                } else {
                    prog->declarations.push_back(parseExternSignature("C", loc, isPublic, /*requireSeyal=*/false));
                }
            } else {
                size_t beforeCount = prog->declarations.size();
                parseTopLevelInto(prog->declarations);
                if (prog->isModule) {
                    for (size_t di = beforeCount; di < prog->declarations.size(); ++di) {
                        if (auto* fn = dynamic_cast<const FuncDecl*>(prog->declarations[di].get());
                            fn && fn->name == "thodakkam") {
                            reportError(fn->loc,
                                        "Module '" + prog->moduleName + "' cannot define 'thodakkam' entry point");
                        }
                    }
                }
            }
        } catch (const ParsePanic&) {
            synchronizeTopLevel();
        }
    }
    return prog;
}

void Parser::parseTopLevelInto(std::vector<std::unique_ptr<Stmt>>& out) {
    size_t beforeCount = out.size();
    std::string targetOsFilter;
    std::string targetArchFilter;
    if (auto decl = parseTopLevelDecl(&out, &targetOsFilter, &targetArchFilter)) {
        decl->targetOsFilter = targetOsFilter;
        decl->targetArchFilter = targetArchFilter;
        out.push_back(std::move(decl));
    } else {
        for (size_t i = beforeCount; i < out.size(); ++i) {
            if (out[i]) {
                out[i]->targetOsFilter = targetOsFilter;
                out[i]->targetArchFilter = targetArchFilter;
            }
        }
    }
}

std::unique_ptr<Stmt> Parser::parseTopLevelDecl(std::vector<std::unique_ptr<Stmt>>* batchOut,
                                                std::string* outTargetOs,
                                                std::string* outTargetArch) {
    bool isPacked = false;
    bool isInline = false;
    bool isNoInline = false;
    bool isExportC = false;
    bool isNaked = false;
    uint32_t alignment = 0;
    std::string targetOsFilter;
    std::string targetArchFilter;

    while (check(TokenKind::AT) && peek(1).kind == TokenKind::IDENT) {
        advance(); // '@'
        const Token& attr = advance();
        if (attr.lexeme == "packed") {
            isPacked = true;
        } else if (attr.lexeme == "inline") {
            isInline = true;
        } else if (attr.lexeme == "noinline") {
            isNoInline = true;
        } else if (attr.lexeme == "export_c") {
            isExportC = true;
        } else if (attr.lexeme == "naked") {
            isNaked = true;
        } else if (attr.lexeme == "align") {
            expect(TokenKind::LPAREN, "Expected '(' after '@align'");
            const Token& valTok = expect(TokenKind::INT_LIT, "Expected alignment integer in '@align(N)'");
            alignment = static_cast<uint32_t>(valTok.intVal);
            expect(TokenKind::RPAREN, "Expected ')' after '@align' value");
        } else if (attr.lexeme == "target") {
            expect(TokenKind::LPAREN, "Expected '(' after '@target'");
            const Token& valTok = expect(TokenKind::STRING_LIT, "Expected target OS string in '@target(\"linux\")'");
            targetOsFilter = valTok.strVal;
            expect(TokenKind::RPAREN, "Expected ')' after '@target' value");
        } else if (attr.lexeme == "target_arch") {
            expect(TokenKind::LPAREN, "Expected '(' after '@target_arch'");
            const Token& valTok = expect(TokenKind::STRING_LIT, "Expected architecture string in '@target_arch(\"x86_64\")'");
            targetArchFilter = valTok.strVal;
            expect(TokenKind::RPAREN, "Expected ')' after '@target_arch' value");
        } else {
            reportError(attr.loc, "Unknown compiler attribute '@" + attr.lexeme + "'");
        }
    }
    if (outTargetOs) *outTargetOs = targetOsFilter;
    if (outTargetArch) *outTargetArch = targetArchFilter;

    bool isPublic = true;
    bool hasVisMod = false;
    bool isPothuMod = false;
    if (match(TokenKind::KW_POTHU)) {
        hasVisMod = true;
        isPothuMod = true;
        isPublic = true;
    } else if (match(TokenKind::KW_THANI)) {
        hasVisMod = true;
        isPublic = false;
    }

    if (check(TokenKind::KW_SERKU)) {
        auto imp = parseImportDecl();
        imp->isPublic = isPublic;
        if (isPothuMod) imp->isReexport = true;
        return imp;
    }
    if (check(TokenKind::KW_VELIYIL)) {
        if (batchOut) {
            parseExternDeclInto(*batchOut, isPublic);
            return nullptr;
        }
        auto ext = parseExternDecl();
        ext->isPublic = isPublic;
        return ext;
    }
    if (check(TokenKind::KW_SEYAL)) {
        auto fn = parseFuncDecl(isPublic);
        fn->isInline = isInline;
        fn->isNoInline = isNoInline;
        fn->isExportC = isExportC;
        fn->isNaked = isNaked;
        return fn;
    }
    if (check(TokenKind::KW_VAGAI)) {
        auto td = parseTypeDecl();
        if (auto* d = dynamic_cast<Decl*>(td.get())) d->isPublic = isPublic;
        if (auto* st = dynamic_cast<StructDecl*>(td.get())) {
            st->isPacked = isPacked;
            st->alignment = alignment;
        } else if (auto* cls = dynamic_cast<ClassDecl*>(td.get())) {
            cls->isPacked = isPacked;
            cls->alignment = alignment;
        }
        return td;
    }
    if (check(TokenKind::KW_MARADHA) && peek(1).kind == TokenKind::KW_SEYAL) {
        advance(); // consume 'maradha'
        auto fn = parseFuncDecl(isPublic);
        fn->isInline = isInline;
        fn->isNoInline = isNoInline;
        fn->isExportC = isExportC;
        fn->isConst = true;
        return fn;
    }
    if (check(TokenKind::KW_MARADHA)) {
        auto vd = parseVarDecl(true);
        vd->isPublic = isPublic;
        return vd;
    }
    if (check(TokenKind::KW_VIRIVU)) {
        return parseExtBlockDecl(isPublic);
    }
    if (check(TokenKind::IDENT) && peek(1).kind == TokenKind::BANG && peek(2).kind == TokenKind::LPAREN &&
        (peek().lexeme == "asm_global" || peek().lexeme == "asm_global_intel" ||
         peek().lexeme == "asm" || peek().lexeme == "asm_intel")) {
        Token nameTok = advance();
        advance(); // '!'
        advance(); // '('
        const Token& codeTok = expect(TokenKind::STRING_LIT, "Expected assembly string literal in top-level assembly block");
        expect(TokenKind::RPAREN, "Expected ')' after assembly string");
        match(TokenKind::SEMICOLON); // optional ';'
        auto ga = std::make_unique<GlobalAsmDecl>();
        ga->loc = nameTok.loc;
        ga->isPublic = isPublic;
        ga->code = codeTok.strVal;
        ga->isIntel = (nameTok.lexeme == "asm_global_intel" || nameTok.lexeme == "asm_intel");
        return ga;
    }
    if (!hasVisMod && match(TokenKind::KW_SOTHANAI)) {
        SourceLocation loc = previous().loc;
        const Token& nameTok = expect(TokenKind::STRING_LIT, "Expected test name string after 'sothanai'");
        auto body = parseBlock();
        auto td = std::make_unique<TestDecl>();
        td->loc = loc;
        td->name = nameTok.strVal;
        td->body = std::move(body);
        return td;
    }

    if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc,
                "Expected top-level declaration ('seyal', 'vagai', 'maradha', 'veliyil', or 'serku')",
                "Wrap executable statements inside 'seyal thodakkam() : en64 { ... }'");
    throw ParsePanic();
}

std::unique_ptr<ImportDecl> Parser::parseImportDecl() {
    SourceLocation loc = peek().loc;
    auto decl = std::make_unique<ImportDecl>();
    decl->loc = loc;

    expect(TokenKind::KW_SERKU, "Expected 'serku'");

    // Canonical aliased form: `serku Alias aaga module [{ ... }];` or `serku Alias aaga "path";`
    if (check(TokenKind::IDENT) && peek(1).kind == TokenKind::KW_AAGA) {
        decl->alias = advance().lexeme;
        advance(); // 'aaga'
    }

    if (check(TokenKind::STRING_LIT)) {
        decl->path = advance().strVal;
    } else if (check(TokenKind::IDENT) || check(TokenKind::KW_SORGAL) || check(TokenKind::KW_PATTIYAL)) {
        std::string modPath = advance().lexeme;
        while ((check(TokenKind::SLASH) || check(TokenKind::DOT)) &&
               (peek(1).kind == TokenKind::IDENT || peek(1).kind == TokenKind::KW_SORGAL ||
                peek(1).kind == TokenKind::KW_PATTIYAL)) {
            advance(); // '/' or '.'
            modPath += "/" + advance().lexeme;
        }
        decl->libName = std::move(modPath);
    } else {
        if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc, "Expected library name or path after 'serku' (found '" + peek().lexeme + "')");
        throw ParsePanic();
    }

    if (match(TokenKind::LBRACE)) {
        while (!check(TokenKind::RBRACE) && !isAtEnd()) {
            const Token& firstTok = expect(TokenKind::IDENT, "Expected symbol or alias inside import '{ ... }'");
            ImportItem spec;
            spec.loc = firstTok.loc;
            if (match(TokenKind::KW_AAGA)) {
                const Token& origTok = expect(TokenKind::IDENT, "Expected original symbol name after 'aaga'");
                spec.alias = firstTok.lexeme;
                spec.name = origTok.lexeme;
                spec.loc = origTok.loc;
            } else {
                spec.name = firstTok.lexeme;
            }
            decl->items.push_back(spec.name);
            decl->itemSpecs.push_back(std::move(spec));
            if (!match(TokenKind::COMMA)) break;
        }
        expect(TokenKind::RBRACE, "Expected '}' after imported symbol list");
    }

    expect(TokenKind::SEMICOLON, "Expected ';' after 'serku' import declaration");
    return decl;
}

std::unique_ptr<ExternDecl> Parser::parseExternSignature(
    const std::string& abi, const SourceLocation& loc, bool isPublic, bool requireSeyal) {
    auto decl = std::make_unique<ExternDecl>();
    decl->loc = loc;
    decl->abi = (abi == "c") ? "C" : abi;
    decl->isPublic = isPublic;
    if (requireSeyal) {
        expect(TokenKind::KW_SEYAL, "Expected 'seyal' after 'veliyil'");
    } else {
        match(TokenKind::KW_SEYAL);
    }
    const Token& firstTok = expect(TokenKind::IDENT, "Expected external function name");
    if (match(TokenKind::EQ)) {
        // Alias form: `desiredName = [seyal] cSymbol(params...) [: ret];`
        decl->name = firstTok.lexeme;
        match(TokenKind::KW_SEYAL);
        const Token& linkTok = expect(TokenKind::IDENT, "Expected C function name after '='");
        decl->linkName = linkTok.lexeme;
    } else {
        decl->name = firstTok.lexeme;
    }
    expect(TokenKind::LPAREN, "Expected '('");
    if (!check(TokenKind::RPAREN)) {
        if (match(TokenKind::ELLIPSIS)) {
            decl->isVariadic = true;
        } else {
            do {
                if (match(TokenKind::ELLIPSIS)) {
                    decl->isVariadic = true;
                    break;
                }
                const Token& pName = expect(TokenKind::IDENT, "Expected parameter name");
                expect(TokenKind::COLON, "Expected ':' after parameter name");
                auto pTy = parseType();
                decl->params.push_back(Param{pName.loc, pName.lexeme, std::move(pTy), nullptr});
            } while (match(TokenKind::COMMA));
        }
    }
    expect(TokenKind::RPAREN, "Expected ')'");
    if (match(TokenKind::COLON)) {
        decl->returnType = parseType();
    }
    expect(TokenKind::SEMICOLON, "Expected ';' after 'veliyil' function declaration");
    return decl;
}

void Parser::parseExternDeclInto(std::vector<std::unique_ptr<Stmt>>& out, bool isPublic) {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_VELIYIL, "Expected 'veliyil'");
    std::string abi = "C";
    if (check(TokenKind::STRING_LIT)) {
        abi = advance().strVal;
        if (abi == "c") abi = "C";
    }
    if (match(TokenKind::LBRACE)) {
        while (!check(TokenKind::RBRACE) && !isAtEnd()) {
            SourceLocation itemLoc = peek().loc;
            bool itemPub = isPublic;
            if (match(TokenKind::KW_POTHU)) itemPub = true;
            else if (match(TokenKind::KW_THANI)) itemPub = false;
            out.push_back(parseExternSignature(abi, itemLoc, itemPub, /*requireSeyal=*/false));
        }
        expect(TokenKind::RBRACE, "Expected '}' after 'veliyil' block");
        return;
    }
    out.push_back(parseExternSignature(abi, loc, isPublic, /*requireSeyal=*/true));
}

std::unique_ptr<ExternDecl> Parser::parseExternDecl() {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_VELIYIL, "Expected 'veliyil'");
    std::string abi = "C";
    if (check(TokenKind::STRING_LIT)) {
        abi = advance().strVal;
    }
    return parseExternSignature(abi, loc, true, true);
}

std::unique_ptr<FuncDecl> Parser::parseFuncDecl(bool isPublic) {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_SEYAL, "Expected 'seyal'");

    std::string name;
    if (check(TokenKind::KW_THODAKKAM)) {
        name = advance().lexeme;
    } else if (check(TokenKind::IDENT)) {
        name = advance().lexeme;
    } else {
        if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc, "Expected function name or 'thodakkam' after 'seyal'");
        throw ParsePanic();
    }

    std::unordered_map<std::string, std::vector<std::string>> typeParamBounds;
    std::vector<std::string> typeParams = parseTypeParamList(&typeParamBounds);

    expect(TokenKind::LPAREN, "Expected '(' after function name");
    std::vector<Param> params;
    if (!check(TokenKind::RPAREN)) {
        params = parseParamList();
    }
    expect(TokenKind::RPAREN, "Expected ')' after parameter list");

    std::unique_ptr<TypeNode> retType;
    if (match(TokenKind::COLON)) {
        retType = parseType();
    }

    std::unique_ptr<BlockStmt> body;
    if (match(TokenKind::FAT_ARROW)) {
        SourceLocation arrowLoc = previous().loc;
        auto exprVal = parseExpr();
        expect(TokenKind::SEMICOLON, "Expected ';' after '=>' function body");
        body = std::make_unique<BlockStmt>(arrowLoc);
        bool returnsVoid = !retType;
        if (auto* p = dynamic_cast<const PrimitiveTypeNode*>(retType.get())) {
            if (p->kind == TokenKind::KW_INMAI) returnsVoid = true;
        }
        if (returnsVoid) {
            body->statements.push_back(std::make_unique<ExprStmt>(arrowLoc, std::move(exprVal)));
        } else {
            auto rs = std::make_unique<ReturnStmt>();
            rs->loc = arrowLoc;
            rs->value = std::move(exprVal);
            body->statements.push_back(std::move(rs));
        }
    } else {
        body = parseBlock();
    }
    auto fn = std::make_unique<FuncDecl>();
    fn->loc = loc;
    fn->name = std::move(name);
    fn->typeParams = std::move(typeParams);
    fn->typeParamBounds = std::move(typeParamBounds);
    fn->params = std::move(params);
    fn->returnType = std::move(retType);
    fn->body = std::move(body);
    fn->isPublic = isPublic;
    return fn;
}

std::vector<std::string> Parser::parseTypeParamList(
    std::unordered_map<std::string, std::vector<std::string>>* outBounds) {
    std::vector<std::string> tps;
    if (!match(TokenKind::LT)) return tps;
    do {
        const Token& tp = expect(TokenKind::IDENT, "Expected generic type parameter name");
        tps.push_back(tp.lexeme);
        if (match(TokenKind::COLON)) {
            std::vector<std::string> bounds;
            do {
                const Token& bTok = expect(TokenKind::IDENT, "Expected interface constraint name");
                bounds.push_back(bTok.lexeme);
            } while (match(TokenKind::PLUS));
            if (outBounds) (*outBounds)[tp.lexeme] = std::move(bounds);
        }
    } while (match(TokenKind::COMMA));
    expectClosingAngle("Expected '>' after generic type parameters");
    return tps;
}

bool Parser::looksLikeTypeArgList() const {
    if (!check(TokenKind::LT)) return false;
    int angleD = 1;
    int parenD = 0;
    int brackD = 0;
    for (size_t i = 1;; ++i) {
        TokenKind k = peek(i).kind;
        if (k == TokenKind::END_OF_FILE) return false;
        if (parenD == 0 && brackD == 0) {
            if (k == TokenKind::LT) {
                ++angleD;
                continue;
            }
            if (k == TokenKind::GT) {
                if (--angleD == 0) {
                    TokenKind after = peek(i + 1).kind;
                    return after == TokenKind::LPAREN || after == TokenKind::LBRACE || after == TokenKind::DOT;
                }
                continue;
            }
            if (k == TokenKind::SHR) {
                angleD -= 2;
                if (angleD <= 0) {
                    // Only valid if nested >=2 deep and terminated by SHR at outer boundary
                    if (angleD == 0) {
                        TokenKind after = peek(i + 1).kind;
                        return after == TokenKind::LPAREN || after == TokenKind::LBRACE || after == TokenKind::DOT;
                    }
                    return false;
                }
                continue;
            }
            if (k == TokenKind::SEMICOLON || k == TokenKind::LBRACE || k == TokenKind::RBRACE ||
                k == TokenKind::RPAREN || k == TokenKind::RBRACKET || k == TokenKind::EQ ||
                k == TokenKind::COLON_EQ || k == TokenKind::AMP_AMP || k == TokenKind::PIPE_PIPE ||
                k == TokenKind::EQ_EQ || k == TokenKind::BANG_EQ || k == TokenKind::LT_EQ || k == TokenKind::GT_EQ) {
                return false;
            }
        }
        if (k == TokenKind::LPAREN) ++parenD;
        else if (k == TokenKind::RPAREN) { if (parenD > 0) --parenD; else return false; }
        else if (k == TokenKind::LBRACKET) ++brackD;
        else if (k == TokenKind::RBRACKET) { if (brackD > 0) --brackD; else return false; }
    }
}

void Parser::expectClosingAngle(const char* msg) {
    if (pendingGt_ > 0) {
        --pendingGt_;
        return;
    }
    if (match(TokenKind::GT)) return;
    if (match(TokenKind::SHR)) {
        ++pendingGt_;
        return;
    }
    expect(TokenKind::GT, msg);
}

std::vector<std::unique_ptr<TypeNode>> Parser::tryParseTypeArgList() {
    std::vector<std::unique_ptr<TypeNode>> args;
    if (!looksLikeTypeArgList()) return args;
    size_t savedPos = pos_;
    size_t savedErrs = errors_.size();
    int savedPendingGt = pendingGt_;
    try {
        advance(); // '<'
        do {
            args.push_back(parseType());
        } while (match(TokenKind::COMMA));
        expectClosingAngle("Expected '>'");
        if (pendingGt_ != savedPendingGt ||
            (!check(TokenKind::LPAREN) && !check(TokenKind::LBRACE) && !check(TokenKind::DOT))) {
            pos_ = savedPos;
            errors_.resize(savedErrs);
            pendingGt_ = savedPendingGt;
            return {};
        }
        return args;
    } catch (const ParsePanic&) {
        pos_ = savedPos;
        errors_.resize(savedErrs);
        pendingGt_ = savedPendingGt;
        return {};
    }
}

std::vector<Param> Parser::parseParamList() {
    std::vector<Param> params;
    do {
        const Token& nameTok = expect(TokenKind::IDENT, "Expected parameter name");
        expect(TokenKind::COLON, "Expected ':' after parameter name");
        auto ty = parseType();
        std::unique_ptr<Expr> defVal;
        if (match(TokenKind::EQ)) {
            defVal = parseExpr();
        }
        params.push_back(Param{nameTok.loc, nameTok.lexeme, std::move(ty), std::move(defVal)});
    } while (match(TokenKind::COMMA));
    return params;
}

std::unique_ptr<Stmt> Parser::parseTypeDecl() {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_VAGAI, "Expected 'vagai'");
    const Token& nameTok = expect(TokenKind::IDENT, "Expected type name after 'vagai'");
    std::unordered_map<std::string, std::vector<std::string>> typeParamBounds;
    std::vector<std::string> typeParams = parseTypeParamList(&typeParamBounds);

    if (check(TokenKind::KW_KATTAMAIPPU)) {
        auto st = parseStructDecl(nameTok.lexeme, loc);
        st->typeParams = std::move(typeParams);
        st->typeParamBounds = std::move(typeParamBounds);
        return st;
    }
    if (check(TokenKind::KW_PATTIYAL)) {
        auto en = parseEnumDecl(nameTok.lexeme, loc);
        en->typeParams = std::move(typeParams);
        en->typeParamBounds = std::move(typeParamBounds);
        return en;
    }
    if (check(TokenKind::KW_VAGUPPU)) {
        auto cls = parseClassDecl(nameTok.lexeme, loc);
        cls->typeParams = std::move(typeParams);
        cls->typeParamBounds = std::move(typeParamBounds);
        return cls;
    }
    if (check(TokenKind::KW_OPPU)) {
        auto iface = parseInterfaceDecl(nameTok.lexeme, loc);
        iface->typeParams = std::move(typeParams);
        iface->typeParamBounds = std::move(typeParamBounds);
        return iface;
    }
    if (match(TokenKind::EQ)) {
        auto target = parseType();
        expect(TokenKind::SEMICOLON, "Expected ';' after type alias");
        auto alias = std::make_unique<TypeAliasDecl>();
        alias->loc = loc;
        alias->name = nameTok.lexeme;
        alias->typeParams = std::move(typeParams);
        alias->typeParamBounds = std::move(typeParamBounds);
        alias->targetType = std::move(target);
        return alias;
    }

    if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc,
                "Expected 'kattamaippu', 'pattiyal', 'vaguppu', or '=' after 'vagai " + nameTok.lexeme + "'");
    throw ParsePanic();
}

std::unique_ptr<StructDecl> Parser::parseStructDecl(const std::string& name, const SourceLocation& loc) {
    expect(TokenKind::KW_KATTAMAIPPU, "Expected 'kattamaippu'");
    expect(TokenKind::LBRACE, "Expected '{' after 'kattamaippu'");
    auto st = std::make_unique<StructDecl>();
    st->loc = loc;
    st->name = name;
    while (!check(TokenKind::RBRACE) && !isAtEnd()) {
        const Token& fieldName = expect(TokenKind::IDENT, "Expected field name");
        expect(TokenKind::COLON, "Expected ':' after field name");
        auto fieldType = parseType();
        std::unique_ptr<Expr> defVal;
        if (match(TokenKind::EQ)) {
            defVal = parseExpr();
        }
        expect(TokenKind::SEMICOLON, "Expected ';' after struct field");
        st->fields.push_back(FieldDecl{fieldName.loc, fieldName.lexeme, std::move(fieldType), true, std::move(defVal)});
    }
    expect(TokenKind::RBRACE, "Expected '}' at end of 'kattamaippu'");
    return st;
}

std::unique_ptr<EnumDecl> Parser::parseEnumDecl(const std::string& name, const SourceLocation& loc) {
    expect(TokenKind::KW_PATTIYAL, "Expected 'pattiyal'");
    expect(TokenKind::LBRACE, "Expected '{' after 'pattiyal'");
    auto en = std::make_unique<EnumDecl>();
    en->loc = loc;
    en->name = name;
    while (!check(TokenKind::RBRACE) && !isAtEnd()) {
        const Token& varTok = expect(TokenKind::IDENT, "Expected enum variant name");
        std::unique_ptr<TypeNode> payload;
        if (match(TokenKind::LPAREN)) {
            payload = parseType();
            expect(TokenKind::RPAREN, "Expected ')' after enum variant payload type");
        }
        en->variants.push_back(EnumVariantDecl{varTok.loc, varTok.lexeme, std::move(payload)});
        if (!match(TokenKind::COMMA)) break;
    }
    expect(TokenKind::RBRACE, "Expected '}' at end of 'pattiyal'");
    return en;
}

std::unique_ptr<InterfaceDecl> Parser::parseInterfaceDecl(const std::string& name, const SourceLocation& loc) {
    expect(TokenKind::KW_OPPU, "Expected 'oppu'");
    expect(TokenKind::LBRACE, "Expected '{' after 'oppu'");
    auto iface = std::make_unique<InterfaceDecl>();
    iface->loc = loc;
    iface->name = name;
    while (!check(TokenKind::RBRACE) && !isAtEnd()) {
        SourceLocation mLoc = peek().loc;
        expect(TokenKind::KW_SEYAL, "Expected 'seyal' method signature inside 'oppu'");
        const Token& mName = expect(TokenKind::IDENT, "Expected method name after 'seyal'");
        expect(TokenKind::LPAREN, "Expected '(' after method name");
        std::vector<Param> params;
        if (!check(TokenKind::RPAREN)) {
            params = parseParamList();
        }
        expect(TokenKind::RPAREN, "Expected ')' after method parameters");
        std::unique_ptr<TypeNode> retType;
        if (match(TokenKind::COLON)) {
            retType = parseType();
        }
        expect(TokenKind::SEMICOLON, "Expected ';' after interface method signature");
        auto fn = std::make_unique<FuncDecl>();
        fn->loc = mLoc;
        fn->name = mName.lexeme;
        fn->params = std::move(params);
        fn->returnType = std::move(retType);
        fn->isPublic = true;
        iface->methods.push_back(std::move(fn));
    }
    expect(TokenKind::RBRACE, "Expected '}' at end of 'oppu'");
    return iface;
}

std::unique_ptr<ClassDecl> Parser::parseClassDecl(const std::string& name, const SourceLocation& loc) {
    expect(TokenKind::KW_VAGUPPU, "Expected 'vaguppu'");
    std::vector<std::string> interfaces;
    if (match(TokenKind::COLON)) {
        do {
            const Token& ifTok = expect(TokenKind::IDENT, "Expected interface name after ':'");
            interfaces.push_back(ifTok.lexeme);
        } while (match(TokenKind::COMMA));
    }
    expect(TokenKind::LBRACE, "Expected '{' after 'vaguppu'");
    auto cls = std::make_unique<ClassDecl>();
    cls->loc = loc;
    cls->name = name;
    cls->interfaces = std::move(interfaces);

    bool currentPublic = true;
    while (!check(TokenKind::RBRACE) && !isAtEnd()) {
        if (match(TokenKind::KW_POTHU)) {
            expect(TokenKind::COLON, "Expected ':' after 'pothu'");
            currentPublic = true;
            continue;
        }
        if (match(TokenKind::KW_THANI)) {
            expect(TokenKind::COLON, "Expected ':' after 'thani'");
            currentPublic = false;
            continue;
        }
        if (check(TokenKind::KW_URUVAKKU)) {
            SourceLocation ctorLoc = peek().loc;
            advance();
            expect(TokenKind::LPAREN, "Expected '(' after 'uruvakku'");
            std::vector<Param> params;
            if (!check(TokenKind::RPAREN)) {
                params = parseParamList();
            }
            expect(TokenKind::RPAREN, "Expected ')' after constructor parameters");
            auto body = parseBlock();
            cls->constructors.push_back(
                ConstructorDecl{ctorLoc, std::move(params), std::move(body), currentPublic});
            continue;
        }
        if (check(TokenKind::KW_AZHI)) {
            SourceLocation dtorLoc = peek().loc;
            advance();
            expect(TokenKind::LPAREN, "Expected '(' after 'azhi'");
            expect(TokenKind::RPAREN, "Destructor 'azhi()' takes no parameters");
            cls->destructorLoc = dtorLoc;
            cls->destructor = parseBlock();
            continue;
        }
        if (check(TokenKind::KW_SEYAL)) {
            cls->methods.push_back(parseFuncDecl(currentPublic));
            continue;
        }
        // Field declaration
        const Token& fieldName = expect(TokenKind::IDENT, "Expected class member ('pothu:', 'thani:', 'uruvakku', 'seyal', or field)");
        expect(TokenKind::COLON, "Expected ':' after field name");
        auto fieldType = parseType();
        expect(TokenKind::SEMICOLON, "Expected ';' after class field");
        cls->fields.push_back(FieldDecl{fieldName.loc, fieldName.lexeme, std::move(fieldType), currentPublic, nullptr});
    }
    expect(TokenKind::RBRACE, "Expected '}' at end of 'vaguppu'");
    return cls;
}

std::unique_ptr<ExtBlockDecl> Parser::parseExtBlockDecl(bool isPublic) {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_VIRIVU, "Expected 'virivu'");
    const Token& targetTok = expect(TokenKind::IDENT, "Expected target struct/class name after 'virivu'");
    expect(TokenKind::LBRACE, "Expected '{' after 'virivu' type name");
    auto ext = std::make_unique<ExtBlockDecl>();
    ext->loc = loc;
    ext->targetName = targetTok.lexeme;
    ext->isPublic = isPublic;
    bool curPublic = true;
    while (!check(TokenKind::RBRACE) && !isAtEnd()) {
        if (match(TokenKind::KW_POTHU)) {
            if (match(TokenKind::COLON)) {
                curPublic = true;
                continue;
            }
            ext->methods.push_back(parseFuncDecl(true));
            continue;
        }
        if (match(TokenKind::KW_THANI)) {
            if (match(TokenKind::COLON)) {
                curPublic = false;
                continue;
            }
            ext->methods.push_back(parseFuncDecl(false));
            continue;
        }
        ext->methods.push_back(parseFuncDecl(curPublic));
    }
    expect(TokenKind::RBRACE, "Expected '}' at end of 'virivu' block");
    return ext;
}

std::unique_ptr<TypeNode> Parser::parseType() {
    SourceLocation loc = peek().loc;
    if (match(TokenKind::STAR)) {
        return std::make_unique<PointerTypeNode>(loc, parseType());
    }
    if (match(TokenKind::LPAREN)) {
        auto first = parseType();
        if (match(TokenKind::COMMA)) {
            std::vector<std::unique_ptr<TypeNode>> elems;
            elems.push_back(std::move(first));
            if (!check(TokenKind::RPAREN)) {
                do {
                    elems.push_back(parseType());
                } while (match(TokenKind::COMMA));
            }
            expect(TokenKind::RPAREN, "Expected ')' after tuple type");
            return std::make_unique<TupleTypeNode>(loc, std::move(elems));
        }
        expect(TokenKind::RPAREN, "Expected ')' after type");
        return first;
    }
    if (match(TokenKind::LBRACKET)) {
        auto elem = parseType();
        if (match(TokenKind::SEMICOLON)) {
            auto sizeExpr = parseExpr();
            uint64_t sz = 0;
            if (auto* il = dynamic_cast<const IntLitExpr*>(sizeExpr.get())) {
                sz = il->value;
                sizeExpr.reset();
            }
            expect(TokenKind::RBRACKET, "Expected ']' at end of array type");
            return std::make_unique<ArrayTypeNode>(loc, std::move(elem), sz, std::move(sizeExpr));
        }
        expect(TokenKind::RBRACKET, "Expected ']' or '; N]' in array/slice type");
        return std::make_unique<SliceTypeNode>(loc, std::move(elem));
    }
    if (match(TokenKind::KW_SEYAL)) {
        expect(TokenKind::LPAREN, "Expected '(' after 'seyal' in function type");
        std::vector<std::unique_ptr<TypeNode>> paramTypes;
        if (!check(TokenKind::RPAREN)) {
            do {
                paramTypes.push_back(parseType());
            } while (match(TokenKind::COMMA));
        }
        expect(TokenKind::RPAREN, "Expected ')' after function type parameters");
        std::unique_ptr<TypeNode> retType;
        if (match(TokenKind::COLON)) {
            retType = parseType();
        }
        return std::make_unique<FuncTypeNode>(loc, std::move(paramTypes), std::move(retType));
    }
    if (isPrimitiveTypeToken(peek().kind)) {
        TokenKind k = advance().kind;
        return std::make_unique<PrimitiveTypeNode>(loc, k);
    }
    if (check(TokenKind::IDENT)) {
        std::string qualifier;
        std::string n = advance().lexeme;
        if (match(TokenKind::DOT)) {
            qualifier = std::move(n);
            n = expect(TokenKind::IDENT, "Expected type name after module qualifier '.'").lexeme;
        }
        std::vector<std::unique_ptr<TypeNode>> typeArgs;
        if (match(TokenKind::LT)) {
            do {
                typeArgs.push_back(parseType());
            } while (match(TokenKind::COMMA));
            expectClosingAngle("Expected '>' after generic type arguments");
        }
        return std::make_unique<NamedTypeNode>(loc, std::move(n), std::move(typeArgs), std::move(qualifier));
    }

    if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc, "Expected type name");
    throw ParsePanic();
}

std::unique_ptr<BlockStmt> Parser::parseBlock(std::unique_ptr<Expr>* outTailExpr) {
    SourceLocation loc = peek().loc;
    expect(TokenKind::LBRACE, "Expected '{'");
    auto block = std::make_unique<BlockStmt>(loc);
    while (!check(TokenKind::RBRACE) && !isAtEnd()) {
        try {
            std::unique_ptr<Expr> maybeTail;
            auto stmt = parseStmt(&maybeTail);
            if (maybeTail) {
                block->tailExpr = std::move(maybeTail);
                break;
            }
            if (stmt) block->statements.push_back(std::move(stmt));
        } catch (const ParsePanic&) {
            synchronize();
        }
    }
    expect(TokenKind::RBRACE, "Expected '}'");
    if (outTailExpr && block->tailExpr) {
        *outTailExpr = nullptr;
    }
    return block;
}

std::unique_ptr<Stmt> Parser::parseLabeledLoop() {
    SourceLocation loc = peek().loc;
    advance(); // '@'
    std::string label = advance().lexeme;
    expect(TokenKind::COLON, "Expected ':' after loop label");
    std::unique_ptr<Stmt> loopStmt;
    if (check(TokenKind::AT)) {
        std::unique_ptr<Expr> letPat;
        SourceLocation wLoc = peek().loc;
        auto cond = parseCondMarker(&letPat);
        expect(TokenKind::KW_VARAI, "Labeled '@" + label + ":' expects a loop ('varai', 'sei', 'ovvoru', or 'ovvondraga')");
        auto ws = parseWhileStmt(std::move(cond), wLoc, std::move(letPat));
        ws->label = label;
        loopStmt = std::move(ws);
    } else if (check(TokenKind::KW_SEI)) {
        auto dws = parseDoWhileStmt();
        dws->label = label;
        loopStmt = std::move(dws);
    } else if (check(TokenKind::KW_OVVORU)) {
        auto fs = parseForStmt();
        fs->label = label;
        loopStmt = std::move(fs);
    } else if (check(TokenKind::KW_OVVONDRAGA)) {
        auto fes = parseForeachStmt();
        fes->label = label;
        loopStmt = std::move(fes);
    } else {
        reportError(loc, "Labeled '@" + label + ":' must precede a loop ('varai', 'sei', 'ovvoru', or 'ovvondraga')");
        throw ParsePanic();
    }
    return loopStmt;
}

std::unique_ptr<Stmt> Parser::parseLetElseOrVarDecl() {
    SourceLocation loc = peek().loc;
    // Fast-path `edu maari ...` or typed `edu name : Type = ...` directly to parseVarDecl (zero double-parse)
    if (peek(1).kind == TokenKind::KW_MAARI ||
        (peek(1).kind == TokenKind::IDENT && peek(2).kind == TokenKind::COLON)) {
        return parseVarDecl(false);
    }
    // Single-pass `edu name := expr;` vs `edu name := expr illayanil { ... }`
    if (peek(1).kind == TokenKind::IDENT &&
        (peek(2).kind == TokenKind::COLON_EQ || peek(2).kind == TokenKind::EQ)) {
        advance(); // 'edu'
        const Token& nameTok = advance();
        advance(); // ':=' or '='
        auto initExpr = parseExpr();
        if (match(TokenKind::KW_ILLAYANIL)) {
            auto elseBlk = parseBlock();
            match(TokenKind::SEMICOLON);
            auto le = std::make_unique<LetElseStmt>();
            le->loc = loc;
            le->pattern = std::make_unique<IdentExpr>(nameTok.loc, nameTok.lexeme);
            le->scrutinee = std::move(initExpr);
            le->elseBlock = std::move(elseBlk);
            return le;
        }
        expect(TokenKind::SEMICOLON, "Expected ';' after variable declaration");
        auto decl = std::make_unique<VarDeclStmt>();
        decl->loc = loc;
        decl->name = nameTok.lexeme;
        decl->initializer = std::move(initExpr);
        return decl;
    }
    // Fast-path flat tuple/struct destructuring (which supports `maari` per binding) when no `illayanil` follows
    bool startsWithComposite = (peek(1).kind == TokenKind::LBRACE || peek(1).kind == TokenKind::LPAREN);
    if (startsWithComposite) {
        size_t savedPos = pos_;
        size_t savedErrs = errors_.size();
        try {
            auto dest = parseDestructureDecl();
            return dest;
        } catch (const ParsePanic&) {
        }
        pos_ = savedPos;
        errors_.resize(savedErrs);
    }
    {
        size_t savedPos = pos_;
        size_t savedErrs = errors_.size();
        bool prevPat = inPatternContext_;
        try {
            advance(); // 'edu'
            inPatternContext_ = true;
            auto pat = parseExpr();
            inPatternContext_ = prevPat;
            if (match(TokenKind::COLON_EQ) || match(TokenKind::EQ)) {
                auto scrut = parseExpr();
                bool hasElse = match(TokenKind::KW_ILLAYANIL);
                if (hasElse) {
                    auto elseBlk = parseBlock();
                    match(TokenKind::SEMICOLON); // optional trailing ';'
                    auto le = std::make_unique<LetElseStmt>();
                    le->loc = loc;
                    le->pattern = std::move(pat);
                    le->scrutinee = std::move(scrut);
                    le->elseBlock = std::move(elseBlk);
                    return le;
                }
                if ((dynamic_cast<const TupleLitExpr*>(pat.get()) || dynamic_cast<const StructLitExpr*>(pat.get())) &&
                    match(TokenKind::SEMICOLON)) {
                    auto le = std::make_unique<LetElseStmt>();
                    le->loc = loc;
                    le->pattern = std::move(pat);
                    le->scrutinee = std::move(scrut);
                    return le;
                }
            }
        } catch (const ParsePanic&) {
        }
        inPatternContext_ = prevPat;
        pos_ = savedPos;
        errors_.resize(savedErrs);
    }
    if (startsWithComposite) {
        return parseDestructureDecl();
    }
    return parseVarDecl(false);
}

std::unique_ptr<Stmt> Parser::parseStmt(std::unique_ptr<Expr>* outTailExpr) {
    if (check(TokenKind::KW_EDU)) {
        return parseLetElseOrVarDecl();
    }
    if (check(TokenKind::KW_MARADHA)) return parseVarDecl(true);
    if (check(TokenKind::KW_VAGAI)) return parseTypeDecl();
    if (check(TokenKind::AT) && peek(1).kind == TokenKind::IDENT && peek(2).kind == TokenKind::COLON) {
        return parseLabeledLoop();
    }
    if (check(TokenKind::AT)) return parseCondStartStmt();
    if (check(TokenKind::KW_SEI)) return parseDoWhileStmt();
    if (check(TokenKind::KW_OVVORU)) return parseForStmt();
    if (check(TokenKind::KW_OVVONDRAGA)) return parseForeachStmt();
    if (check(TokenKind::KW_PORUTHU)) return parseMatchStmt();
    if (check(TokenKind::KW_THIRUPPU)) return parseReturnStmt();
    if (check(TokenKind::KW_MUDIVIL)) return parseDeferStmt();
    if (check(TokenKind::KW_NIRUTHU)) {
        SourceLocation loc = advance().loc;
        std::string lbl;
        if (match(TokenKind::AT)) {
            lbl = expect(TokenKind::IDENT, "Expected loop label name after '@'").lexeme;
        }
        expect(TokenKind::SEMICOLON, "Expected ';' after 'niruthu'");
        return std::make_unique<BreakStmt>(loc, std::move(lbl));
    }
    if (check(TokenKind::KW_THODARU)) {
        SourceLocation loc = advance().loc;
        std::string lbl;
        if (match(TokenKind::AT)) {
            lbl = expect(TokenKind::IDENT, "Expected loop label name after '@'").lexeme;
        }
        expect(TokenKind::SEMICOLON, "Expected ';' after 'thodaru'");
        return std::make_unique<ContinueStmt>(loc, std::move(lbl));
    }
    if (check(TokenKind::LBRACE)) return parseBlock();
    return parseAssignOrExprStmt(outTailExpr);
}

std::unique_ptr<DestructureDeclStmt> Parser::parseDestructureDecl() {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_EDU, "Expected 'edu'");
    auto stmt = std::make_unique<DestructureDeclStmt>();
    stmt->loc = loc;
    if (match(TokenKind::LPAREN)) {
        stmt->isTuple = true;
        size_t idx = 0;
        while (!check(TokenKind::RPAREN) && !isAtEnd()) {
            bool isMut = match(TokenKind::KW_MAARI);
            const Token& varTok = expect(TokenKind::IDENT, "Expected variable name in tuple destructuring '(...)'");
            stmt->bindings.push_back(DestructureBinding{
                varTok.loc, std::to_string(idx++), varTok.lexeme, isMut});
            if (!match(TokenKind::COMMA)) break;
        }
        expect(TokenKind::RPAREN, "Expected ')' at end of tuple destructuring pattern");
    } else {
        expect(TokenKind::LBRACE, "Expected '{' or '(' in destructuring binding");
        while (!check(TokenKind::RBRACE) && !isAtEnd()) {
            bool isMut = match(TokenKind::KW_MAARI);
            const Token& fieldTok = expect(TokenKind::IDENT, "Expected field name in destructuring '{ ... }'");
            std::string localName = fieldTok.lexeme;
            if (match(TokenKind::COLON)) {
                const Token& aliasTok = expect(TokenKind::IDENT, "Expected local variable name after ':'");
                localName = aliasTok.lexeme;
            }
            stmt->bindings.push_back(DestructureBinding{fieldTok.loc, fieldTok.lexeme, std::move(localName), isMut});
            if (!match(TokenKind::COMMA)) break;
        }
        expect(TokenKind::RBRACE, "Expected '}' at end of destructuring pattern");
    }
    if (!match(TokenKind::COLON_EQ) && !match(TokenKind::EQ)) {
        if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc, "Expected ':=' or '=' after destructuring pattern");
        throw ParsePanic();
    }
    stmt->initializer = parseExpr();
    expect(TokenKind::SEMICOLON, "Expected ';' after destructuring declaration");
    return stmt;
}

std::unique_ptr<VarDeclStmt> Parser::parseVarDecl(bool isConst) {
    SourceLocation loc = peek().loc;
    advance(); // edu or maradha

    auto decl = std::make_unique<VarDeclStmt>();
    decl->loc = loc;
    decl->isConst = isConst;
    if (!isConst && match(TokenKind::KW_MAARI)) {
        decl->isMutable = true;
    }

    const Token& nameTok = expect(TokenKind::IDENT, "Expected variable name");
    decl->name = nameTok.lexeme;

    if (match(TokenKind::COLON_EQ)) {
        decl->initializer = parseExpr();
    } else if (match(TokenKind::COLON)) {
        decl->typeAnnotation = parseType();
        expect(TokenKind::EQ, "Expected '=' after type annotation in declaration");
        decl->initializer = parseExpr();
    } else {
        if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc,
                    "Expected ': Type =' or ':=' in variable declaration",
                    "Use 'edu y := 2.0;' for type inference or 'edu maari x : en64 = 32;' for explicit type");
        throw ParsePanic();
    }

    expect(TokenKind::SEMICOLON, "Expected ';' after variable declaration");
    return decl;
}

std::unique_ptr<Expr> Parser::parseCondMarker(std::unique_ptr<Expr>* outLetPattern) {
    if (!match(TokenKind::AT)) {
        if (check(TokenKind::KW_THOGUPPU)) {
            reportError(peek().loc,
                        "'thoguppu' module declaration must appear at the top of the file");
            throw ParsePanic();
        }
        reportError(peek().loc, "Expected '@' before condition '(...)'");
        throw ParsePanic();
    }
    expect(TokenKind::LPAREN, "Expected '(' after condition marker");
    std::unique_ptr<Expr> cond;
    if (outLetPattern && match(TokenKind::KW_EDU)) {
        bool prevPat = inPatternContext_;
        inPatternContext_ = true;
        *outLetPattern = parseExpr();
        inPatternContext_ = prevPat;
        if (!match(TokenKind::COLON_EQ) && !match(TokenKind::EQ)) {
            reportError(peek().loc, "Expected ':=' or '=' after pattern in '@(edu <pattern> := <expr>)'");
            throw ParsePanic();
        }
        cond = parseExpr();
    } else {
        cond = parseExpr();
    }
    expect(TokenKind::RPAREN, "Expected ')' after condition");
    return cond;
}

std::unique_ptr<Stmt> Parser::parseCondStartStmt() {
    SourceLocation loc = peek().loc;
    std::unique_ptr<Expr> letPat;
    auto cond = parseCondMarker(&letPat);

    if (match(TokenKind::KW_ENIL)) {
        return parseIfStmt(std::move(cond), loc, std::move(letPat));
    }
    if (match(TokenKind::KW_VARAI)) {
        return parseWhileStmt(std::move(cond), loc, std::move(letPat));
    }

    if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc,
                "Expected 'enil' or 'varai' after condition marker",
                "Use '@(cond) enil { ... }' for conditionals or '@(cond) varai { ... }' for while loops");
    throw ParsePanic();
}

std::unique_ptr<IfStmt> Parser::parseIfStmt(std::unique_ptr<Expr> firstCond, const SourceLocation& loc,
                                            std::unique_ptr<Expr> firstLetPat) {
    auto stmt = std::make_unique<IfStmt>();
    stmt->loc = loc;
    stmt->ifBranch.loc = loc;
    stmt->ifBranch.condition = std::move(firstCond);
    stmt->ifBranch.letPattern = std::move(firstLetPat);
    stmt->ifBranch.body = parseBlock();

    while (check(TokenKind::AT) && peek(1).kind == TokenKind::LPAREN) {
        size_t savedPos = pos_;
        size_t savedErrs = errors_.size();
        SourceLocation branchLoc = peek().loc;
        std::unique_ptr<Expr> branchLetPat;
        auto branchCond = parseCondMarker(&branchLetPat);
        if (!match(TokenKind::KW_ALLATHU)) {
            pos_ = savedPos;
            errors_.resize(savedErrs);
            break;
        }
        expect(TokenKind::KW_ENIL, "Expected 'enil' after 'allathu'");
        auto branchBody = parseBlock();
        stmt->elseIfBranches.push_back(IfBranch{
            branchLoc, std::move(branchCond), std::move(branchBody), std::move(branchLetPat)});
    }

    if (match(TokenKind::KW_ILLAYANIL)) {
        stmt->elseBranch = parseBlock();
    }

    return stmt;
}

std::unique_ptr<WhileStmt> Parser::parseWhileStmt(std::unique_ptr<Expr> cond, const SourceLocation& loc,
                                                  std::unique_ptr<Expr> letPat) {
    auto stmt = std::make_unique<WhileStmt>();
    stmt->loc = loc;
    stmt->condition = std::move(cond);
    stmt->letPattern = std::move(letPat);
    stmt->body = parseBlock();
    return stmt;
}

std::unique_ptr<DoWhileStmt> Parser::parseDoWhileStmt() {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_SEI, "Expected 'sei'");
    auto stmt = std::make_unique<DoWhileStmt>();
    stmt->loc = loc;
    stmt->body = parseBlock();
    stmt->condition = parseCondMarker();
    expect(TokenKind::KW_VARAI, "Expected 'varai' after '@(cond)' in 'sei ... varai' do-while loop");
    return stmt;
}

std::unique_ptr<ForStmt> Parser::parseForStmt() {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_OVVORU, "Expected 'ovvoru'");
    expect(TokenKind::LPAREN, "Expected '(' after 'ovvoru'");
    auto stmt = std::make_unique<ForStmt>();
    stmt->loc = loc;

    // init
    if (match(TokenKind::SEMICOLON)) {
        stmt->init = nullptr;
    } else if (check(TokenKind::KW_EDU)) {
        stmt->init = parseVarDecl(false);
    } else {
        stmt->init = parseAssignOrExprStmt();
    }

    // condition
    if (!check(TokenKind::SEMICOLON)) {
        stmt->condition = parseExpr();
    }
    expect(TokenKind::SEMICOLON, "Expected ';' after 'ovvoru' condition");

    // step
    if (!check(TokenKind::RPAREN)) {
        SourceLocation stepLoc = peek().loc;
        auto lhs = parseExpr();
        if (match(TokenKind::EQ) || match(TokenKind::PLUS_EQ) || match(TokenKind::MINUS_EQ) ||
            match(TokenKind::STAR_EQ) || match(TokenKind::SLASH_EQ) || match(TokenKind::PERCENT_EQ)) {
            TokenKind op = previous().kind;
            auto rhs = parseExpr();
            stmt->step = std::make_unique<AssignStmt>(stepLoc, std::move(lhs), std::move(rhs), op);
        } else {
            stmt->step = std::make_unique<ExprStmt>(stepLoc, std::move(lhs));
        }
    }
    expect(TokenKind::RPAREN, "Expected ')' after 'ovvoru' clauses");
    stmt->body = parseBlock();
    return stmt;
}

std::unique_ptr<ForeachStmt> Parser::parseForeachStmt() {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_OVVONDRAGA, "Expected 'ovvondraga'");
    std::string varName;
    std::vector<std::string> varNames;
    std::vector<SourceLocation> varLocs;
    if (match(TokenKind::LPAREN)) {
        do {
            const Token& vt = expect(TokenKind::IDENT, "Expected loop variable name inside '(...)'");
            varNames.push_back(vt.lexeme);
            varLocs.push_back(vt.loc);
        } while (match(TokenKind::COMMA));
        expect(TokenKind::RPAREN, "Expected ')' after loop variables in 'ovvondraga'");
        varName = varNames.front();
    } else {
        const Token& varTok = expect(TokenKind::IDENT, "Expected loop variable name after 'ovvondraga'");
        varName = varTok.lexeme;
        varLocs.push_back(varTok.loc);
    }
    expect(TokenKind::KW_UL, "Expected 'ul' after loop variable in 'ovvondraga'");
    bool prevSuppress = suppressStructLit_;
    suppressStructLit_ = true;
    auto coll = parseExpr();
    std::unique_ptr<Expr> rangeEnd;
    bool rangeInclusive = false;
    if (match(TokenKind::DOT_DOT)) {
        if (match(TokenKind::EQ)) rangeInclusive = true;
        rangeEnd = parseExpr();
    }
    suppressStructLit_ = prevSuppress;
    auto body = parseBlock();

    auto stmt = std::make_unique<ForeachStmt>();
    stmt->loc = loc;
    stmt->varName = std::move(varName);
    stmt->varNames = std::move(varNames);
    stmt->varLocs = std::move(varLocs);
    stmt->collection = std::move(coll);
    stmt->rangeEnd = std::move(rangeEnd);
    stmt->rangeInclusive = rangeInclusive;
    stmt->body = std::move(body);
    return stmt;
}

std::unique_ptr<MatchStmt> Parser::parseMatchStmt() {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_PORUTHU, "Expected 'poruthu'");
    auto stmt = std::make_unique<MatchStmt>();
    stmt->loc = loc;
    bool prevSuppress = suppressStructLit_;
    suppressStructLit_ = true;
    stmt->scrutinee = parseExpr();
    suppressStructLit_ = prevSuppress;
    expect(TokenKind::LBRACE, "Expected '{' after 'poruthu' expression");

    auto parseArmBody = [&]() -> std::unique_ptr<BlockStmt> {
        if (match(TokenKind::FAT_ARROW)) {
            SourceLocation aLoc = previous().loc;
            auto b = std::make_unique<BlockStmt>(aLoc);
            b->tailExpr = parseExpr();
            match(TokenKind::COMMA) || match(TokenKind::SEMICOLON);
            return b;
        }
        auto b = parseBlock();
        match(TokenKind::COMMA);
        return b;
    };

    while (!check(TokenKind::RBRACE) && !isAtEnd()) {
        if (match(TokenKind::KW_NILAI)) {
            SourceLocation armLoc = previous().loc;
            bool prevSup = suppressStructLit_;
            bool prevPat = inPatternContext_;
            suppressStructLit_ = true;
            inPatternContext_ = true;
            auto pattern = parseExpr();
            std::vector<std::unique_ptr<Expr>> extraPatterns;
            std::unique_ptr<Expr> rangeEnd;
            bool rangeInclusive = false;
            if (match(TokenKind::DOT_DOT)) {
                if (match(TokenKind::EQ)) rangeInclusive = true;
                rangeEnd = parseExpr();
            } else {
                while (match(TokenKind::COMMA)) {
                    extraPatterns.push_back(parseExpr());
                }
            }
            suppressStructLit_ = prevSup;
            inPatternContext_ = prevPat;
            std::unique_ptr<Expr> guard;
            if (check(TokenKind::AT)) {
                guard = parseCondMarker();
            }
            auto body = parseArmBody();
            stmt->arms.push_back(MatchArm{armLoc, std::move(pattern), std::move(extraPatterns),
                                          std::move(rangeEnd), rangeInclusive, "",
                                          std::move(body), std::move(guard)});
        } else if (match(TokenKind::KW_MATRAVAI)) {
            stmt->defaultArm = parseArmBody();
        } else {
            if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc, "Expected 'nilai' or 'matravai' inside 'poruthu' block");
            throw ParsePanic();
        }
    }
    expect(TokenKind::RBRACE, "Expected '}' at end of 'poruthu'");
    return stmt;
}

std::unique_ptr<ReturnStmt> Parser::parseReturnStmt() {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_THIRUPPU, "Expected 'thiruppu'");
    auto stmt = std::make_unique<ReturnStmt>();
    stmt->loc = loc;
    if (!check(TokenKind::SEMICOLON)) {
        stmt->value = parseExpr();
    }
    expect(TokenKind::SEMICOLON, "Expected ';' after 'thiruppu'");
    return stmt;
}

std::unique_ptr<DeferStmt> Parser::parseDeferStmt() {
    SourceLocation loc = peek().loc;
    expect(TokenKind::KW_MUDIVIL, "Expected 'mudivil'");
    bool onErr = match(TokenKind::QUESTION);
    std::unique_ptr<Stmt> action;
    if (check(TokenKind::LBRACE)) {
        action = parseBlock();
    } else {
        action = parseAssignOrExprStmt();
    }
    return std::make_unique<DeferStmt>(loc, std::move(action), onErr);
}

std::unique_ptr<Stmt> Parser::parseAssignOrExprStmt(std::unique_ptr<Expr>* outTailExpr) {
    SourceLocation loc = peek().loc;
    auto lhs = parseExpr();
    if (match(TokenKind::EQ) || match(TokenKind::PLUS_EQ) || match(TokenKind::MINUS_EQ) ||
        match(TokenKind::STAR_EQ) || match(TokenKind::SLASH_EQ) || match(TokenKind::PERCENT_EQ)) {
        TokenKind op = previous().kind;
        auto rhs = parseExpr();
        expect(TokenKind::SEMICOLON, "Expected ';' after assignment");
        return std::make_unique<AssignStmt>(loc, std::move(lhs), std::move(rhs), op);
    }
    if (outTailExpr && !check(TokenKind::SEMICOLON) && check(TokenKind::RBRACE)) {
        *outTailExpr = std::move(lhs);
        return nullptr;
    }
    expect(TokenKind::SEMICOLON, "Expected ';' after expression");
    return std::make_unique<ExprStmt>(loc, std::move(lhs));
}

// ============================================================================
// Expressions
// ============================================================================

static bool canStartExprToken(TokenKind k) {
    switch (k) {
        case TokenKind::INT_LIT:
        case TokenKind::FLOAT_LIT:
        case TokenKind::CHAR_LIT:
        case TokenKind::STRING_LIT:
        case TokenKind::INTERP_START:
        case TokenKind::KW_AAM:
        case TokenKind::KW_ILLAI:
        case TokenKind::KW_VERUMAI:
        case TokenKind::KW_SUYA:
        case TokenKind::KW_SORGAL:
        case TokenKind::KW_V4F32:
        case TokenKind::KW_V4F64:
        case TokenKind::KW_V4I32:
        case TokenKind::IDENT:
        case TokenKind::KW_ALAVU_OF:
        case TokenKind::LPAREN:
        case TokenKind::LBRACKET:
        case TokenKind::KW_SEYAL:
        case TokenKind::LBRACE:
        case TokenKind::AT:
        case TokenKind::KW_PORUTHU:
        case TokenKind::BANG:
        case TokenKind::MINUS:
        case TokenKind::TILDE:
        case TokenKind::AMP:
        case TokenKind::STAR:
            return true;
        default:
            return false;
    }
}

bool Parser::hasTernaryColonAhead() const {
    if (!canStartExprToken(peek(1).kind)) return false;
    int braceDepth = 0;
    int neededColons = ternaryThenDepth_ + 1;
    int foundColons = 0;
    for (size_t i = 1;; ++i) {
        const Token& t = peek(i);
        switch (t.kind) {
            case TokenKind::END_OF_FILE:
                return false;
            case TokenKind::LPAREN:
            case TokenKind::LBRACKET:
            case TokenKind::LBRACE:
                ++braceDepth;
                break;
            case TokenKind::RPAREN:
            case TokenKind::RBRACKET:
            case TokenKind::RBRACE:
                if (braceDepth == 0) return false;
                --braceDepth;
                break;
            case TokenKind::SEMICOLON:
            case TokenKind::COMMA:
            case TokenKind::EQ:
            case TokenKind::COLON_EQ:
            case TokenKind::FAT_ARROW:
                if (braceDepth == 0) return false;
                break;
            case TokenKind::COLON:
                if (braceDepth == 0 && ++foundColons >= neededColons) return true;
                break;
            default:
                break;
        }
    }
}

std::unique_ptr<Expr> Parser::parseExpr() { return parsePipeline(); }

std::unique_ptr<Expr> Parser::parsePipeline() {
    auto expr = parseTernary();
    while (match(TokenKind::PIPE_GT)) {
        SourceLocation pipeLoc = previous().loc;
        auto rhs = parseTernary();
        if (auto* call = dynamic_cast<CallExpr*>(rhs.get())) {
            call->args.insert(call->args.begin(), std::move(expr));
            if (!call->argNames.empty()) {
                call->argNames.insert(call->argNames.begin(), "");
            }
            expr = std::move(rhs);
        } else if (dynamic_cast<IdentExpr*>(rhs.get()) || dynamic_cast<MemberExpr*>(rhs.get())) {
            std::vector<std::unique_ptr<Expr>> args;
            args.push_back(std::move(expr));
            expr = std::make_unique<CallExpr>(pipeLoc, std::move(rhs), std::move(args));
        } else {
            reportError(pipeLoc, "Expected function name or call expression on right side of '|>'");
            throw ParsePanic();
        }
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseTernary() {
    auto cond = parseCoalesce();
    if (match(TokenKind::QUESTION)) {
        SourceLocation loc = previous().loc;
        ++ternaryThenDepth_;
        std::unique_ptr<Expr> thenExpr;
        try {
            thenExpr = parseExpr();
        } catch (...) {
            --ternaryThenDepth_;
            throw;
        }
        --ternaryThenDepth_;
        expect(TokenKind::COLON, "Expected ':' in ternary expression");
        auto elseExpr = parseTernary();
        return std::make_unique<TernaryExpr>(loc, std::move(cond), std::move(thenExpr), std::move(elseExpr));
    }
    return cond;
}

std::unique_ptr<Expr> Parser::parseCoalesce() {
    auto expr = parseCast();
    while (match(TokenKind::QUESTION_QUESTION)) {
        SourceLocation loc = previous().loc;
        auto rhs = parseCast();
        expr = std::make_unique<BinaryExpr>(loc, TokenKind::QUESTION_QUESTION, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseCast() {
    auto expr = parseLogicalOr();
    while (match(TokenKind::KW_AAGA)) {
        SourceLocation loc = previous().loc;
        auto ty = parseType();
        expr = std::make_unique<CastExpr>(loc, std::move(expr), std::move(ty));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseLogicalOr() {
    auto expr = parseLogicalAnd();
    while (match(TokenKind::PIPE_PIPE)) {
        TokenKind op = previous().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseLogicalAnd();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseLogicalAnd() {
    auto expr = parseBitOr();
    while (match(TokenKind::AMP_AMP)) {
        TokenKind op = previous().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseBitOr();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseBitOr() {
    auto expr = parseBitXor();
    while (match(TokenKind::PIPE)) {
        TokenKind op = previous().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseBitXor();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseBitXor() {
    auto expr = parseBitAnd();
    while (match(TokenKind::CARET)) {
        TokenKind op = previous().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseBitAnd();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseBitAnd() {
    auto expr = parseEquality();
    while (match(TokenKind::AMP)) {
        TokenKind op = previous().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseEquality();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseEquality() {
    auto expr = parseRelational();
    while (check(TokenKind::EQ_EQ) || check(TokenKind::BANG_EQ)) {
        TokenKind op = advance().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseRelational();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseRelational() {
    auto expr = parseShift();
    while (check(TokenKind::LT) || check(TokenKind::LT_EQ) ||
           check(TokenKind::GT) || check(TokenKind::GT_EQ)) {
        TokenKind op = advance().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseShift();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseShift() {
    auto expr = parseAdditive();
    while (check(TokenKind::SHL) || check(TokenKind::SHR)) {
        TokenKind op = advance().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseAdditive();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseAdditive() {
    auto expr = parseMultiplicative();
    while (check(TokenKind::PLUS) || check(TokenKind::MINUS)) {
        TokenKind op = advance().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseMultiplicative();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseMultiplicative() {
    auto expr = parseUnary();
    while (check(TokenKind::STAR) || check(TokenKind::SLASH) || check(TokenKind::PERCENT)) {
        TokenKind op = advance().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseUnary();
        expr = std::make_unique<BinaryExpr>(loc, op, std::move(expr), std::move(rhs));
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseUnary() {
    if (check(TokenKind::BANG) || check(TokenKind::MINUS) || check(TokenKind::TILDE) ||
        check(TokenKind::AMP) || check(TokenKind::STAR)) {
        TokenKind op = advance().kind;
        SourceLocation loc = previous().loc;
        auto rhs = parseUnary();
        return std::make_unique<UnaryExpr>(loc, op, std::move(rhs));
    }
    return parsePostfix();
}

bool Parser::isStructLitAhead() const {
    if (inPatternContext_ && check(TokenKind::LBRACE)) {
        if (peek(1).kind == TokenKind::IDENT &&
            (peek(2).kind == TokenKind::COLON || peek(2).kind == TokenKind::COMMA)) {
            return true;
        }
        if (peek(1).kind == TokenKind::IDENT && peek(2).kind == TokenKind::RBRACE) {
            TokenKind after = peek(3).kind;
            if (after == TokenKind::LBRACE || after == TokenKind::FAT_ARROW ||
                after == TokenKind::COLON || after == TokenKind::AT ||
                after == TokenKind::COLON_EQ || after == TokenKind::EQ ||
                after == TokenKind::KW_ILLAYANIL || after == TokenKind::COMMA) {
                return true;
            }
        }
        return false;
    }
    if (suppressStructLit_) return false;
    return check(TokenKind::LBRACE) &&
           (peek(1).kind == TokenKind::RBRACE ||
            (peek(1).kind == TokenKind::IDENT &&
             (peek(2).kind == TokenKind::COLON || peek(2).kind == TokenKind::COMMA ||
              peek(2).kind == TokenKind::RBRACE)));
}

std::vector<FieldInit> Parser::parseStructLitFields() {
    advance(); // '{'
    std::vector<FieldInit> fields;
    while (!check(TokenKind::RBRACE) && !isAtEnd()) {
        const Token& fName = expect(TokenKind::IDENT, "Expected field name in struct literal");
        std::unique_ptr<Expr> fVal;
        if (match(TokenKind::COLON)) {
            fVal = parseExpr();
        } else {
            fVal = std::make_unique<IdentExpr>(fName.loc, fName.lexeme);
        }
        fields.push_back(FieldInit{fName.loc, fName.lexeme, std::move(fVal)});
        if (!match(TokenKind::COMMA)) break;
    }
    expect(TokenKind::RBRACE, "Expected '}' at end of struct literal");
    return fields;
}

std::unique_ptr<Expr> Parser::parsePostfix() {
    auto expr = parsePrimary();
    while (true) {
        if (match(TokenKind::LPAREN)) {
            SourceLocation loc = previous().loc;
            std::vector<std::unique_ptr<Expr>> args;
            std::vector<std::string> argNames;
            bool hasAnyNamed = false;
            bool prevSup = suppressStructLit_;
            int prevTern = ternaryThenDepth_;
            suppressStructLit_ = false;
            ternaryThenDepth_ = 0;
            try {
                if (!check(TokenKind::RPAREN)) {
                    do {
                        std::string argName;
                        if (check(TokenKind::IDENT) && peek(1).kind == TokenKind::COLON) {
                            argName = advance().lexeme;
                            advance(); // ':'
                            hasAnyNamed = true;
                        }
                        argNames.push_back(std::move(argName));
                        args.push_back(parseExpr());
                    } while (match(TokenKind::COMMA));
                }
            } catch (...) {
                suppressStructLit_ = prevSup;
                ternaryThenDepth_ = prevTern;
                throw;
            }
            suppressStructLit_ = prevSup;
            ternaryThenDepth_ = prevTern;
            expect(TokenKind::RPAREN, "Expected ')' after argument list");
            if (!hasAnyNamed) argNames.clear();
            expr = std::make_unique<CallExpr>(loc, std::move(expr), std::move(args), std::move(argNames));
        } else if (match(TokenKind::DOT)) {
            SourceLocation loc = previous().loc;
            std::string memName;
            if (check(TokenKind::IDENT) || check(TokenKind::KW_ALAVU) || check(TokenKind::INT_LIT)) {
                memName = advance().lexeme;
            } else {
                if (check(TokenKind::KW_THOGUPPU)) {
        reportError(peek().loc,
                    "'thoguppu' module declaration must appear at the top of the file");
        throw ParsePanic();
    }

    reportError(peek().loc, "Expected member name after '.' (found '" + peek().lexeme + "')");
                throw ParsePanic();
            }
            if (auto* qualId = dynamic_cast<IdentExpr*>(expr.get());
                qualId && qualId->typeArgs.empty() && !memName.empty() &&
                !std::isdigit(static_cast<unsigned char>(memName[0]))) {
                size_t savedPos = pos_;
                size_t savedErrs = errors_.size();
                std::vector<std::unique_ptr<TypeNode>> typeArgs;
                if (check(TokenKind::LT)) {
                    typeArgs = tryParseTypeArgList();
                }
                if (isStructLitAhead()) {
                    auto fields = parseStructLitFields();
                    expr = std::make_unique<StructLitExpr>(
                        qualId->loc, std::move(memName), std::move(fields),
                        std::move(typeArgs), qualId->name);
                    continue;
                }
                pos_ = savedPos;
                errors_.resize(savedErrs);
            }
            std::vector<std::unique_ptr<TypeNode>> memTypeArgs;
            if (check(TokenKind::LT)) {
                size_t mSavedPos = pos_;
                size_t mSavedErrs = errors_.size();
                auto candidate = tryParseTypeArgList();
                if (!candidate.empty() && check(TokenKind::LPAREN)) {
                    memTypeArgs = std::move(candidate);
                } else {
                    pos_ = mSavedPos;
                    errors_.resize(mSavedErrs);
                }
            }
            expr = std::make_unique<MemberExpr>(loc, std::move(expr), std::move(memName), std::move(memTypeArgs));
        } else if (match(TokenKind::LBRACKET)) {
            SourceLocation loc = previous().loc;
            std::unique_ptr<Expr> startExpr;
            bool prevSup = suppressStructLit_;
            int prevTern = ternaryThenDepth_;
            suppressStructLit_ = false;
            ternaryThenDepth_ = 0;
            try {
                if (!check(TokenKind::DOT_DOT)) {
                    startExpr = parseExpr();
                }
                if (match(TokenKind::DOT_DOT)) {
                    std::unique_ptr<Expr> endExpr;
                    if (!check(TokenKind::RBRACKET)) {
                        endExpr = parseExpr();
                    }
                    suppressStructLit_ = prevSup;
                    ternaryThenDepth_ = prevTern;
                    expect(TokenKind::RBRACKET, "Expected ']' after slice range");
                    expr = std::make_unique<SliceExpr>(loc, std::move(expr), std::move(startExpr), std::move(endExpr));
                } else {
                    suppressStructLit_ = prevSup;
                    ternaryThenDepth_ = prevTern;
                    expect(TokenKind::RBRACKET, "Expected ']' after index");
                    expr = std::make_unique<IndexExpr>(loc, std::move(expr), std::move(startExpr));
                }
            } catch (...) {
                suppressStructLit_ = prevSup;
                ternaryThenDepth_ = prevTern;
                throw;
            }
        } else if (check(TokenKind::QUESTION) && !hasTernaryColonAhead()) {
            SourceLocation loc = advance().loc;
            expr = std::make_unique<TryExpr>(loc, std::move(expr));
        } else {
            break;
        }
    }
    return expr;
}

bool Parser::isArrowLambdaAhead() const {
    if (!check(TokenKind::LPAREN)) return false;
    size_t i = 1;
    if (peek(i).kind != TokenKind::RPAREN) {
        while (true) {
            if (peek(i).kind != TokenKind::IDENT) return false;
            ++i;
            if (peek(i).kind == TokenKind::COLON) {
                ++i;
                int parenD = 0, angleD = 0, brackD = 0;
                while (peek(i).kind != TokenKind::END_OF_FILE) {
                    TokenKind k = peek(i).kind;
                    if (parenD == 0 && angleD == 0 && brackD == 0 &&
                        (k == TokenKind::COMMA || k == TokenKind::RPAREN)) {
                        break;
                    }
                    if (k == TokenKind::LPAREN) ++parenD;
                    else if (k == TokenKind::RPAREN) { if (parenD > 0) --parenD; else break; }
                    else if (k == TokenKind::LT) ++angleD;
                    else if (k == TokenKind::GT) { if (angleD > 0) --angleD; }
                    else if (k == TokenKind::SHR) { angleD = std::max(0, angleD - 2); }
                    else if (k == TokenKind::LBRACKET) ++brackD;
                    else if (k == TokenKind::RBRACKET) { if (brackD > 0) --brackD; }
                    ++i;
                }
            }
            if (peek(i).kind == TokenKind::COMMA) {
                ++i;
                continue;
            }
            if (peek(i).kind == TokenKind::RPAREN) break;
            return false;
        }
    }
    ++i; // past ')'
    if (peek(i).kind == TokenKind::FAT_ARROW) return true;
    if (peek(i).kind == TokenKind::COLON) {
        ++i;
        int parenD = 0, angleD = 0, brackD = 0;
        while (peek(i).kind != TokenKind::END_OF_FILE) {
            TokenKind k = peek(i).kind;
            if (parenD == 0 && angleD == 0 && brackD == 0 && k == TokenKind::FAT_ARROW) return true;
            if (parenD == 0 && angleD == 0 && brackD == 0 &&
                (k == TokenKind::SEMICOLON || k == TokenKind::COMMA || k == TokenKind::RPAREN || k == TokenKind::LBRACE)) {
                return false;
            }
            if (k == TokenKind::LPAREN) ++parenD;
            else if (k == TokenKind::RPAREN) { if (parenD > 0) --parenD; }
            else if (k == TokenKind::LT) ++angleD;
            else if (k == TokenKind::GT) { if (angleD > 0) --angleD; }
            else if (k == TokenKind::SHR) { angleD = std::max(0, angleD - 2); }
            else if (k == TokenKind::LBRACKET) ++brackD;
            else if (k == TokenKind::RBRACKET) { if (brackD > 0) --brackD; }
            ++i;
        }
    }
    return false;
}

std::unique_ptr<Expr> Parser::parsePrimary() {
    const Token& tok = peek();
    if (match(TokenKind::INT_LIT)) {
        return std::make_unique<IntLitExpr>(tok.loc, tok.intVal, tok.suffixKind);
    }
    if (match(TokenKind::FLOAT_LIT)) {
        return std::make_unique<FloatLitExpr>(tok.loc, tok.floatVal, tok.suffixKind);
    }
    if (match(TokenKind::CHAR_LIT)) {
        return std::make_unique<CharLitExpr>(tok.loc, tok.charVal);
    }
    if (match(TokenKind::STRING_LIT)) {
        return std::make_unique<StringLitExpr>(tok.loc, tok.strVal);
    }
    if (match(TokenKind::INTERP_START)) {
        auto node = std::make_unique<InterpStringExpr>(tok.loc);
        node->literals.push_back(tok.strVal);
        do {
            node->exprs.push_back(parseExpr());
            if (match(TokenKind::INTERP_MID)) {
                node->literals.push_back(previous().strVal);
            } else {
                const Token& endTok = expect(TokenKind::INTERP_END,
                                             "Expected '}' and closing string in interpolated string");
                node->literals.push_back(endTok.strVal);
                break;
            }
        } while (!isAtEnd());
        return node;
    }
    if (match(TokenKind::KW_AAM)) {
        return std::make_unique<BoolLitExpr>(tok.loc, true);
    }
    if (match(TokenKind::KW_ILLAI)) {
        return std::make_unique<BoolLitExpr>(tok.loc, false);
    }
    if (match(TokenKind::KW_VERUMAI)) {
        return std::make_unique<NullLitExpr>(tok.loc);
    }
    if (match(TokenKind::KW_SUYA)) {
        return std::make_unique<ThisExpr>(tok.loc);
    }
    if ((check(TokenKind::KW_SORGAL) || check(TokenKind::KW_V4F32) ||
         check(TokenKind::KW_V4F64) || check(TokenKind::KW_V4I32)) &&
        peek(1).kind == TokenKind::BANG && peek(2).kind == TokenKind::LPAREN) {
        std::string name = advance().lexeme;
        advance(); // '!'
        advance(); // '('
        std::vector<std::unique_ptr<Expr>> args;
        if (!check(TokenKind::RPAREN)) {
            do {
                args.push_back(parseExpr());
            } while (match(TokenKind::COMMA));
        }
        expect(TokenKind::RPAREN, "Expected ')' after macro arguments");
        return std::make_unique<MacroCallExpr>(tok.loc, std::move(name), std::move(args));
    }
    if (match(TokenKind::LBRACE)) {
        pos_--; // rewind '{'
        return std::make_unique<BlockExpr>(tok.loc, parseBlock());
    }
    if (check(TokenKind::AT)) {
        SourceLocation condLoc = peek().loc;
        std::unique_ptr<Expr> letPat;
        auto cond = parseCondMarker(&letPat);
        expect(TokenKind::KW_ENIL, "Expected 'enil' after '@(...)' in conditional expression");
        return std::make_unique<IfExpr>(tok.loc, parseIfStmt(std::move(cond), condLoc, std::move(letPat)));
    }
    if (check(TokenKind::KW_PORUTHU)) {
        return std::make_unique<MatchExpr>(tok.loc, parseMatchStmt());
    }
    if (check(TokenKind::IDENT)) {
        if (peek(1).kind == TokenKind::FAT_ARROW) {
            std::string pname = advance().lexeme;
            advance(); // '=>'
            SourceLocation exprLoc = peek().loc;
            auto retExpr = parseExpr();
            auto lam = std::make_unique<LambdaExpr>();
            lam->loc = tok.loc;
            lam->params.push_back({pname, nullptr});
            auto blk = std::make_unique<BlockStmt>(exprLoc);
            auto retStmt = std::make_unique<ReturnStmt>();
            retStmt->loc = exprLoc;
            retStmt->value = std::move(retExpr);
            blk->statements.push_back(std::move(retStmt));
            lam->body = std::move(blk);
            return lam;
        }
        std::string name = advance().lexeme;
        // Macro invocation: name!(args...)
        if (check(TokenKind::BANG) && peek(1).kind == TokenKind::LPAREN) {
            advance(); // '!'
            advance(); // '('
            std::vector<std::unique_ptr<Expr>> args;
            std::vector<std::unique_ptr<TypeNode>> macroTypeArgs;
            if ((name == "type_name" || name == "field_count") && !check(TokenKind::RPAREN)) {
                size_t savedPos = pos_;
                size_t savedErrs = errors_.size();
                bool parsedAsExpr = false;
                try {
                    if (canStartExprToken(peek().kind)) {
                        auto e = parseExpr();
                        if (errors_.size() == savedErrs && check(TokenKind::RPAREN)) {
                            args.push_back(std::move(e));
                            parsedAsExpr = true;
                        }
                    }
                } catch (const ParsePanic&) {
                }
                if (!parsedAsExpr) {
                    pos_ = savedPos;
                    errors_.resize(savedErrs);
                    macroTypeArgs.push_back(parseType());
                }
            } else if (!check(TokenKind::RPAREN)) {
                do {
                    args.push_back(parseExpr());
                } while (match(TokenKind::COMMA));
            }
            expect(TokenKind::RPAREN, "Expected ')' after macro arguments");
            return std::make_unique<MacroCallExpr>(tok.loc, std::move(name), std::move(args), std::move(macroTypeArgs));
        }
        std::vector<std::unique_ptr<TypeNode>> typeArgs;
        if (check(TokenKind::LT)) {
            typeArgs = tryParseTypeArgList();
        }
        // Check for struct literal: Name[<T>] { field: val, ... } or Name[<T>] {}
        if (isStructLitAhead()) {
            auto fields = parseStructLitFields();
            return std::make_unique<StructLitExpr>(tok.loc, std::move(name), std::move(fields), std::move(typeArgs));
        }
        return std::make_unique<IdentExpr>(tok.loc, std::move(name), std::move(typeArgs));
    }
    if (isArrowLambdaAhead()) {
        expect(TokenKind::LPAREN, "Expected '('");
        auto lam = std::make_unique<LambdaExpr>();
        lam->loc = tok.loc;
        if (!check(TokenKind::RPAREN)) {
            do {
                const Token& pName = expect(TokenKind::IDENT, "Expected parameter name");
                std::unique_ptr<TypeNode> pTy;
                if (match(TokenKind::COLON)) {
                    pTy = parseType();
                }
                lam->params.push_back({pName.lexeme, std::move(pTy)});
            } while (match(TokenKind::COMMA));
        }
        expect(TokenKind::RPAREN, "Expected ')' after lambda parameters");
        if (match(TokenKind::COLON)) {
            lam->returnType = parseType();
        }
        expect(TokenKind::FAT_ARROW, "Expected '=>' in arrow lambda");
        SourceLocation exprLoc = peek().loc;
        auto retExpr = parseExpr();
        auto blk = std::make_unique<BlockStmt>(exprLoc);
        auto retStmt = std::make_unique<ReturnStmt>();
        retStmt->loc = exprLoc;
        retStmt->value = std::move(retExpr);
        blk->statements.push_back(std::move(retStmt));
        lam->body = std::move(blk);
        return lam;
    }
    if (match(TokenKind::LPAREN)) {
        bool prevSup = suppressStructLit_;
        int prevTern = ternaryThenDepth_;
        suppressStructLit_ = false;
        ternaryThenDepth_ = 0;
        std::unique_ptr<Expr> inner;
        std::vector<std::unique_ptr<Expr>> elems;
        bool isTuple = false;
        try {
            inner = parseExpr();
            if (match(TokenKind::COMMA)) {
                isTuple = true;
                elems.push_back(std::move(inner));
                if (!check(TokenKind::RPAREN)) {
                    do {
                        elems.push_back(parseExpr());
                    } while (match(TokenKind::COMMA));
                }
            }
        } catch (...) {
            suppressStructLit_ = prevSup;
            ternaryThenDepth_ = prevTern;
            throw;
        }
        suppressStructLit_ = prevSup;
        ternaryThenDepth_ = prevTern;
        if (isTuple) {
            expect(TokenKind::RPAREN, "Expected ')' at end of tuple literal");
            return std::make_unique<TupleLitExpr>(tok.loc, std::move(elems));
        }
        expect(TokenKind::RPAREN, "Expected ')' after expression");
        return inner;
    }
    if (match(TokenKind::LBRACKET)) {
        std::vector<std::unique_ptr<Expr>> elems;
        std::unique_ptr<Expr> repeatCnt;
        bool prevSup = suppressStructLit_;
        int prevTern = ternaryThenDepth_;
        suppressStructLit_ = false;
        ternaryThenDepth_ = 0;
        try {
            if (!check(TokenKind::RBRACKET)) {
                elems.push_back(parseExpr());
                if (match(TokenKind::SEMICOLON)) {
                    repeatCnt = parseExpr();
                } else {
                    while (match(TokenKind::COMMA)) {
                        if (check(TokenKind::RBRACKET)) break;
                        elems.push_back(parseExpr());
                    }
                }
            }
        } catch (...) {
            suppressStructLit_ = prevSup;
            ternaryThenDepth_ = prevTern;
            throw;
        }
        suppressStructLit_ = prevSup;
        ternaryThenDepth_ = prevTern;
        expect(TokenKind::RBRACKET, "Expected ']' at end of array literal");
        return std::make_unique<ArrayLitExpr>(tok.loc, std::move(elems), std::move(repeatCnt));
    }
    if (match(TokenKind::KW_ALAVU_OF)) {
        expect(TokenKind::LPAREN, "Expected '(' after 'alavu_of'");
        auto ty = parseType();
        expect(TokenKind::RPAREN, "Expected ')' after type in 'alavu_of'");
        return std::make_unique<SizeOfExpr>(tok.loc, std::move(ty));
    }
    if (match(TokenKind::KW_SEYAL)) {
        auto lam = std::make_unique<LambdaExpr>();
        lam->loc = tok.loc;
        expect(TokenKind::LPAREN, "Expected '(' after 'seyal' in lambda");
        if (!check(TokenKind::RPAREN)) {
            do {
                const Token& pName = expect(TokenKind::IDENT, "Expected parameter name");
                std::unique_ptr<TypeNode> pTy;
                if (match(TokenKind::COLON)) {
                    pTy = parseType();
                }
                lam->params.push_back({pName.lexeme, std::move(pTy)});
            } while (match(TokenKind::COMMA));
        }
        expect(TokenKind::RPAREN, "Expected ')' after lambda parameters");
        if (match(TokenKind::COLON)) {
            lam->returnType = parseType();
        }
        if (match(TokenKind::FAT_ARROW)) {
            SourceLocation exprLoc = peek().loc;
            auto retExpr = parseExpr();
            auto blk = std::make_unique<BlockStmt>(exprLoc);
            auto retStmt = std::make_unique<ReturnStmt>();
            retStmt->loc = exprLoc;
            retStmt->value = std::move(retExpr);
            blk->statements.push_back(std::move(retStmt));
            lam->body = std::move(blk);
        } else {
            lam->body = parseBlock();
        }
        return lam;
    }

    reportError(tok.loc, "Expected expression (found '" + tok.lexeme + "')");
    throw ParsePanic();
}

} // namespace iyal
