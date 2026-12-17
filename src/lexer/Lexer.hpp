#pragma once

#include "lexer/Token.hpp"
#include <string>
#include <vector>

namespace iyal {

struct LexError {
    SourceLocation loc;
    std::string message;
};

class Lexer {
public:
    explicit Lexer(std::string source, std::string filename = "<input>");

    std::vector<Token> tokenizeAll();
    Token nextToken();

    const std::vector<LexError>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }

private:
    std::string source_;
    std::string filename_;
    size_t pos_ = 0;
    uint32_t line_ = 1;
    uint32_t col_ = 1;
    std::vector<LexError> errors_;
    std::vector<int> interpBraceStack_;
    std::vector<bool> interpMultilineStack_;

    bool isAtEnd() const { return pos_ >= source_.size(); }
    char peek(size_t ahead = 0) const;
    char advance();
    bool match(char expected);
    void skipWhitespaceAndComments();

    Token makeToken(TokenKind kind, size_t startOffset, uint32_t startLine, uint32_t startCol);
    Token lexIdentifierOrKeyword(size_t startOffset, uint32_t startLine, uint32_t startCol);
    Token lexNumber(size_t startOffset, uint32_t startLine, uint32_t startCol);
    Token lexString(size_t startOffset, uint32_t startLine, uint32_t startCol,
                    bool isContinuation = false, bool allowInterpolation = false,
                    bool isMultiline = false, bool isRaw = false);
    Token lexChar(size_t startOffset, uint32_t startLine, uint32_t startCol);

    char parseEscape(uint32_t startLine, uint32_t startCol);
    void addError(const SourceLocation& loc, const std::string& msg);
};

} // namespace iyal
