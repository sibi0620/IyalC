#include "lexer/Lexer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <string_view>

namespace iyal {

namespace {
struct KeywordEntry {
    std::string_view text;
    TokenKind kind;
};

// Keep lexicographically sorted by text for zero-allocation binary search.
constexpr std::array<KeywordEntry, 59> kSortedKeywords = {{
    {"aaga", TokenKind::KW_AAGA},
    {"aam", TokenKind::KW_AAM},
    {"alavu", TokenKind::KW_ALAVU},
    {"alavu_of", TokenKind::KW_ALAVU_OF},
    {"allathu", TokenKind::KW_ALLATHU},
    {"azhi", TokenKind::KW_AZHI},
    {"boolium", TokenKind::KW_BOOLIUM},
    {"edu", TokenKind::KW_EDU},
    {"en16", TokenKind::KW_EN16},
    {"en32", TokenKind::KW_EN32},
    {"en64", TokenKind::KW_EN64},
    {"en8", TokenKind::KW_EN8},
    {"enil", TokenKind::KW_ENIL},
    {"ezhuthu", TokenKind::KW_EZHUTHU},
    {"illai", TokenKind::KW_ILLAI},
    {"illayanil", TokenKind::KW_ILLAYANIL},
    {"inmai", TokenKind::KW_INMAI},
    {"kattamaippu", TokenKind::KW_KATTAMAIPPU},
    {"maari", TokenKind::KW_MAARI},
    {"maradha", TokenKind::KW_MARADHA},
    {"matravai", TokenKind::KW_MATRAVAI},
    {"mudivil", TokenKind::KW_MUDIVIL},
    {"nilai", TokenKind::KW_NILAI},
    {"niruthu", TokenKind::KW_NIRUTHU},
    {"oppu", TokenKind::KW_OPPU},
    {"ovvondraga", TokenKind::KW_OVVONDRAGA},
    {"ovvoru", TokenKind::KW_OVVORU},
    {"pattiyal", TokenKind::KW_PATTIYAL},
    {"poruthu", TokenKind::KW_PORUTHU},
    {"pothu", TokenKind::KW_POTHU},
    {"sei", TokenKind::KW_SEI},
    {"serku", TokenKind::KW_SERKU},
    {"seyal", TokenKind::KW_SEYAL},
    {"sorgal", TokenKind::KW_SORGAL},
    {"sothanai", TokenKind::KW_SOTHANAI},
    {"suya", TokenKind::KW_SUYA},
    {"thani", TokenKind::KW_THANI},
    {"thasam32", TokenKind::KW_THASAM32},
    {"thasam64", TokenKind::KW_THASAM64},
    {"thiruppu", TokenKind::KW_THIRUPPU},
    {"thodakkam", TokenKind::KW_THODAKKAM},
    {"thodaru", TokenKind::KW_THODARU},
    {"thoguppu", TokenKind::KW_THOGUPPU},
    {"u_alavu", TokenKind::KW_UALAVU},
    {"u_en16", TokenKind::KW_UEN16},
    {"u_en32", TokenKind::KW_UEN32},
    {"u_en64", TokenKind::KW_UEN64},
    {"u_en8", TokenKind::KW_UEN8},
    {"ul", TokenKind::KW_UL},
    {"uruvakku", TokenKind::KW_URUVAKKU},
    {"v4f32", TokenKind::KW_V4F32},
    {"v4f64", TokenKind::KW_V4F64},
    {"v4i32", TokenKind::KW_V4I32},
    {"vagai", TokenKind::KW_VAGAI},
    {"vaguppu", TokenKind::KW_VAGUPPU},
    {"varai", TokenKind::KW_VARAI},
    {"veliyil", TokenKind::KW_VELIYIL},
    {"verumai", TokenKind::KW_VERUMAI},
    {"virivu", TokenKind::KW_VIRIVU},
}};

TokenKind lookupKeyword(std::string_view ident) {
    auto it = std::lower_bound(
        kSortedKeywords.begin(), kSortedKeywords.end(), ident,
        [](const KeywordEntry& entry, std::string_view key) { return entry.text < key; });
    if (it != kSortedKeywords.end() && it->text == ident) {
        return it->kind;
    }
    return TokenKind::IDENT;
}
} // namespace

const char* tokenKindToString(TokenKind kind) {
    switch (kind) {
        case TokenKind::END_OF_FILE: return "EOF";
        case TokenKind::INVALID: return "INVALID";
        case TokenKind::IDENT: return "IDENT";
        case TokenKind::INT_LIT: return "INT_LIT";
        case TokenKind::FLOAT_LIT: return "FLOAT_LIT";
        case TokenKind::CHAR_LIT: return "CHAR_LIT";
        case TokenKind::STRING_LIT: return "STRING_LIT";
        case TokenKind::INTERP_START: return "INTERP_START";
        case TokenKind::INTERP_MID: return "INTERP_MID";
        case TokenKind::INTERP_END: return "INTERP_END";
        case TokenKind::KW_SEYAL: return "seyal";
        case TokenKind::KW_THODAKKAM: return "thodakkam";
        case TokenKind::KW_EN8: return "en8";
        case TokenKind::KW_EN16: return "en16";
        case TokenKind::KW_EN32: return "en32";
        case TokenKind::KW_EN64: return "en64";
        case TokenKind::KW_UEN8: return "u_en8";
        case TokenKind::KW_UEN16: return "u_en16";
        case TokenKind::KW_UEN32: return "u_en32";
        case TokenKind::KW_UEN64: return "u_en64";
        case TokenKind::KW_THASAM32: return "thasam32";
        case TokenKind::KW_THASAM64: return "thasam64";
        case TokenKind::KW_EZHUTHU: return "ezhuthu";
        case TokenKind::KW_SORGAL: return "sorgal";
        case TokenKind::KW_ALAVU: return "alavu";
        case TokenKind::KW_UALAVU: return "u_alavu";
        case TokenKind::KW_BOOLIUM: return "boolium";
        case TokenKind::KW_AAM: return "aam";
        case TokenKind::KW_ILLAI: return "illai";
        case TokenKind::KW_EDU: return "edu";
        case TokenKind::KW_MARADHA: return "maradha";
        case TokenKind::KW_MAARI: return "maari";
        case TokenKind::KW_PATTIYAL: return "pattiyal";
        case TokenKind::KW_KATTAMAIPPU: return "kattamaippu";
        case TokenKind::KW_OVVORU: return "ovvoru";
        case TokenKind::KW_OVVONDRAGA: return "ovvondraga";
        case TokenKind::KW_VARAI: return "varai";
        case TokenKind::KW_THODARU: return "thodaru";
        case TokenKind::KW_NIRUTHU: return "niruthu";
        case TokenKind::KW_PORUTHU: return "poruthu";
        case TokenKind::KW_NILAI: return "nilai";
        case TokenKind::KW_MATRAVAI: return "matravai";
        case TokenKind::KW_VAGUPPU: return "vaguppu";
        case TokenKind::KW_POTHU: return "pothu";
        case TokenKind::KW_THANI: return "thani";
        case TokenKind::KW_URUVAKKU: return "uruvakku";
        case TokenKind::KW_SUYA: return "suya";
        case TokenKind::KW_ENIL: return "enil";
        case TokenKind::KW_ALLATHU: return "allathu";
        case TokenKind::KW_ILLAYANIL: return "illayanil";
        case TokenKind::KW_SEI: return "sei";
        case TokenKind::KW_VAGAI: return "vagai";
        case TokenKind::KW_THIRUPPU: return "thiruppu";
        case TokenKind::KW_INMAI: return "inmai";
        case TokenKind::KW_VELIYIL: return "veliyil";
        case TokenKind::KW_UL: return "ul";
        case TokenKind::KW_AAGA: return "aaga";
        case TokenKind::KW_VERUMAI: return "verumai";
        case TokenKind::KW_THOGUPPU: return "thoguppu";
        case TokenKind::KW_SERKU: return "serku";
        case TokenKind::KW_MUDIVIL: return "mudivil";
        case TokenKind::KW_ALAVU_OF: return "alavu_of";
        case TokenKind::KW_AZHI: return "azhi";
        case TokenKind::KW_OPPU: return "oppu";
        case TokenKind::KW_SOTHANAI: return "sothanai";
        case TokenKind::KW_VIRIVU: return "virivu";
        case TokenKind::KW_V4F32: return "v4f32";
        case TokenKind::KW_V4F64: return "v4f64";
        case TokenKind::KW_V4I32: return "v4i32";
        case TokenKind::LPAREN: return "(";
        case TokenKind::RPAREN: return ")";
        case TokenKind::LBRACE: return "{";
        case TokenKind::RBRACE: return "}";
        case TokenKind::LBRACKET: return "[";
        case TokenKind::RBRACKET: return "]";
        case TokenKind::COLON: return ":";
        case TokenKind::COLON_EQ: return ":=";
        case TokenKind::SEMICOLON: return ";";
        case TokenKind::COMMA: return ",";
        case TokenKind::DOT: return ".";
        case TokenKind::DOT_DOT: return "..";
        case TokenKind::ELLIPSIS: return "...";
        case TokenKind::AT: return "@";
        case TokenKind::CARET: return "^";
        case TokenKind::DOLLAR: return "$";
        case TokenKind::QUESTION: return "?";
        case TokenKind::QUESTION_QUESTION: return "??";
        case TokenKind::EQ: return "=";
        case TokenKind::PLUS_EQ: return "+=";
        case TokenKind::MINUS_EQ: return "-=";
        case TokenKind::STAR_EQ: return "*=";
        case TokenKind::SLASH_EQ: return "/=";
        case TokenKind::PERCENT_EQ: return "%=";
        case TokenKind::FAT_ARROW: return "=>";
        case TokenKind::EQ_EQ: return "==";
        case TokenKind::BANG: return "!";
        case TokenKind::BANG_EQ: return "!=";
        case TokenKind::LT: return "<";
        case TokenKind::LT_EQ: return "<=";
        case TokenKind::SHL: return "<<";
        case TokenKind::GT: return ">";
        case TokenKind::GT_EQ: return ">=";
        case TokenKind::SHR: return ">>";
        case TokenKind::PLUS: return "+";
        case TokenKind::MINUS: return "-";
        case TokenKind::STAR: return "*";
        case TokenKind::SLASH: return "/";
        case TokenKind::PERCENT: return "%";
        case TokenKind::TILDE: return "~";
        case TokenKind::AMP: return "&";
        case TokenKind::AMP_AMP: return "&&";
        case TokenKind::PIPE: return "|";
        case TokenKind::PIPE_PIPE: return "||";
        case TokenKind::PIPE_GT: return "|>";
    }
    return "UNKNOWN";
}

Lexer::Lexer(std::string source, std::string filename)
    : source_(std::move(source)), filename_(std::move(filename)) {}

char Lexer::peek(size_t ahead) const {
    if (pos_ + ahead >= source_.size()) return '\0';
    return source_[pos_ + ahead];
}

char Lexer::advance() {
    char c = source_[pos_++];
    if (c == '\n') {
        line_++;
        col_ = 1;
    } else {
        col_++;
    }
    return c;
}

bool Lexer::match(char expected) {
    if (isAtEnd() || source_[pos_] != expected) return false;
    advance();
    return true;
}

void Lexer::addError(const SourceLocation& loc, const std::string& msg) {
    errors_.push_back(LexError{loc, msg});
}

void Lexer::skipWhitespaceAndComments() {
    while (!isAtEnd()) {
        char c = peek();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            advance();
        } else if (c == '/' && peek(1) == '/') {
            while (!isAtEnd() && peek() != '\n') advance();
        } else if (c == '/' && peek(1) == '*') {
            uint32_t startLine = line_;
            uint32_t startCol = col_;
            size_t startOff = pos_;
            advance(); // /
            advance(); // *
            bool closed = false;
            while (!isAtEnd()) {
                if (peek() == '*' && peek(1) == '/') {
                    advance();
                    advance();
                    closed = true;
                    break;
                }
                advance();
            }
            if (!closed) {
                addError({filename_, startLine, startCol, startOff, 2},
                         "Unterminated block comment");
            }
        } else {
            break;
        }
    }
}

Token Lexer::makeToken(TokenKind kind, size_t startOffset, uint32_t startLine, uint32_t startCol) {
    Token tok;
    tok.kind = kind;
    tok.lexeme = source_.substr(startOffset, pos_ - startOffset);
    tok.loc = {filename_, startLine, startCol, startOffset, pos_ - startOffset};
    return tok;
}

Token Lexer::lexIdentifierOrKeyword(size_t startOffset, uint32_t startLine, uint32_t startCol) {
    while (!isAtEnd() && (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_')) {
        advance();
    }
    Token tok = makeToken(TokenKind::IDENT, startOffset, startLine, startCol);
    tok.kind = lookupKeyword(tok.lexeme);
    return tok;
}

static TokenKind lookupNumericSuffix(std::string_view suf) {
    if (suf == "i8" || suf == "en8") return TokenKind::KW_EN8;
    if (suf == "i16" || suf == "en16") return TokenKind::KW_EN16;
    if (suf == "i32" || suf == "en32") return TokenKind::KW_EN32;
    if (suf == "i64" || suf == "en64") return TokenKind::KW_EN64;
    if (suf == "u8" || suf == "u_en8") return TokenKind::KW_UEN8;
    if (suf == "u16" || suf == "u_en16") return TokenKind::KW_UEN16;
    if (suf == "u32" || suf == "u_en32") return TokenKind::KW_UEN32;
    if (suf == "u64" || suf == "u_en64") return TokenKind::KW_UEN64;
    if (suf == "isize" || suf == "alavu") return TokenKind::KW_ALAVU;
    if (suf == "usize" || suf == "u_alavu") return TokenKind::KW_UALAVU;
    if (suf == "f32" || suf == "thasam32") return TokenKind::KW_THASAM32;
    if (suf == "f64" || suf == "thasam64") return TokenKind::KW_THASAM64;
    return TokenKind::END_OF_FILE;
}

Token Lexer::lexNumber(size_t startOffset, uint32_t startLine, uint32_t startCol) {
    bool isFloat = false;
    int base = 10;
    char digitsStack[128];
    size_t digitsLen = 0;
    std::string digitsHeap;
    auto pushDigit = [&](char ch) {
        if (digitsHeap.empty() && digitsLen + 1 < sizeof(digitsStack)) {
            digitsStack[digitsLen++] = ch;
        } else {
            if (digitsHeap.empty()) {
                digitsHeap.assign(digitsStack, digitsLen);
            }
            digitsHeap.push_back(ch);
        }
    };
    auto getDigitsStr = [&]() -> const char* {
        if (!digitsHeap.empty()) return digitsHeap.c_str();
        digitsStack[digitsLen] = '\0';
        return digitsStack;
    };
    auto isDigitsEmpty = [&]() -> bool {
        return digitsHeap.empty() && digitsLen == 0;
    };
    auto isValidSuffixAfterUnderscore = [&](size_t relOffset) -> bool {
        size_t p = pos_ + relOffset;
        if (p >= source_.size()) return false;
        if (!std::isalpha(static_cast<unsigned char>(source_[p])) && source_[p] != '_') return false;
        size_t end = p;
        while (end < source_.size() &&
               (std::isalnum(static_cast<unsigned char>(source_[end])) || source_[end] == '_')) {
            ++end;
        }
        return lookupNumericSuffix(std::string_view(source_.data() + p, end - p)) != TokenKind::END_OF_FILE;
    };

    pushDigit(source_[startOffset]);

    if (source_[startOffset] == '0' && (peek() == 'x' || peek() == 'X')) {
        base = 16;
        advance(); // 'x'/'X'
        digitsLen = 0;
        while (!isAtEnd()) {
            char c = peek();
            if (std::isxdigit(static_cast<unsigned char>(c))) {
                pushDigit(advance());
            } else if (c == '_' && !isValidSuffixAfterUnderscore(1) &&
                       std::isxdigit(static_cast<unsigned char>(peek(1)))) {
                advance();
            } else {
                break;
            }
        }
        if (isDigitsEmpty()) {
            addError({filename_, startLine, startCol, startOffset, pos_ - startOffset},
                     "Expected at least one hexadecimal digit after '0x'");
        }
    } else if (source_[startOffset] == '0' && (peek() == 'b' || peek() == 'B')) {
        base = 2;
        advance(); // 'b'/'B'
        digitsLen = 0;
        while (!isAtEnd()) {
            char c = peek();
            if (c == '0' || c == '1') {
                pushDigit(advance());
            } else if (c == '_' && !isValidSuffixAfterUnderscore(1) &&
                       (peek(1) == '0' || peek(1) == '1')) {
                advance();
            } else {
                break;
            }
        }
        if (isDigitsEmpty()) {
            addError({filename_, startLine, startCol, startOffset, pos_ - startOffset},
                     "Expected at least one binary digit after '0b'");
        }
    } else {
        while (!isAtEnd()) {
            char c = peek();
            if (std::isdigit(static_cast<unsigned char>(c))) {
                pushDigit(advance());
            } else if (c == '_' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
                advance();
            } else {
                break;
            }
        }
        if (peek() == '.' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
            isFloat = true;
            pushDigit(advance()); // '.'
            while (!isAtEnd()) {
                char c = peek();
                if (std::isdigit(static_cast<unsigned char>(c))) {
                    pushDigit(advance());
                } else if (c == '_' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
                    advance();
                } else {
                    break;
                }
            }
        }
        if (!isAtEnd() && (peek() == 'e' || peek() == 'E')) {
            // Only enter exponent parsing if followed by digits or +/- digits (keeps '1ef32'/'1en32' intact)
            bool hasSign = (peek(1) == '+' || peek(1) == '-');
            char afterSign = hasSign ? peek(2) : peek(1);
            if (std::isdigit(static_cast<unsigned char>(afterSign))) {
                isFloat = true;
                pushDigit(advance());
                if (hasSign) pushDigit(advance());
                while (!isAtEnd()) {
                    char c = peek();
                    if (std::isdigit(static_cast<unsigned char>(c))) {
                        pushDigit(advance());
                    } else if (c == '_' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
                        advance();
                    } else {
                        break;
                    }
                }
            }
        }
    }

    TokenKind suffixKind = TokenKind::END_OF_FILE;
    if (!isAtEnd() && (std::isalpha(static_cast<unsigned char>(peek())) || peek() == '_')) {
        size_t look = 0;
        if (peek() == '_') ++look;
        size_t sufStart = look;
        while (pos_ + look < source_.size() &&
               (std::isalnum(static_cast<unsigned char>(source_[pos_ + look])) || source_[pos_ + look] == '_')) {
            ++look;
        }
        if (look > sufStart) {
            std::string_view candidate(source_.data() + pos_ + sufStart, look - sufStart);
            TokenKind sk = lookupNumericSuffix(candidate);
            if (sk != TokenKind::END_OF_FILE) {
                suffixKind = sk;
                for (size_t k = 0; k < look; ++k) advance();
            }
        }
    }

    bool suffixIsFloat = (suffixKind == TokenKind::KW_THASAM32 || suffixKind == TokenKind::KW_THASAM64);
    if (isFloat && suffixKind != TokenKind::END_OF_FILE && !suffixIsFloat) {
        addError({filename_, startLine, startCol, startOffset, pos_ - startOffset},
                 "Integer type suffix cannot be applied to a floating-point literal");
    }
    Token tok = makeToken((isFloat || suffixIsFloat) ? TokenKind::FLOAT_LIT : TokenKind::INT_LIT,
                          startOffset, startLine, startCol);
    tok.suffixKind = suffixKind;
    if (isFloat) {
        tok.floatVal = std::strtod(getDigitsStr(), nullptr);
    } else {
        errno = 0;
        uint64_t val = isDigitsEmpty() ? 0ULL : std::strtoull(getDigitsStr(), nullptr, base);
        if (errno == ERANGE) {
            addError({filename_, startLine, startCol, startOffset, pos_ - startOffset},
                     "Integer literal overflows 64-bit unsigned range");
        }
        if (suffixIsFloat) {
            tok.floatVal = static_cast<double>(val);
        } else {
            tok.intVal = val;
        }
    }
    return tok;
}

char Lexer::parseEscape(uint32_t startLine, uint32_t startCol) {
    if (isAtEnd()) return '\0';
    char esc = advance();
    switch (esc) {
        case 'n': return '\n';
        case 't': return '\t';
        case 'r': return '\r';
        case '\\': return '\\';
        case '\'': return '\'';
        case '"': return '"';
        case '0': return '\0';
        case '{': return '{';
        case '}': return '}';
        default:
            addError({filename_, startLine, startCol, pos_ - 1, 1},
                     std::string("Unknown escape sequence '\\") + esc + "'");
            return esc;
    }
}

Token Lexer::lexString(size_t startOffset, uint32_t startLine, uint32_t startCol,
                       bool isContinuation, bool allowInterpolation,
                       bool isMultiline, bool isRaw) {
    std::string val;
    if (isMultiline && !isContinuation) {
        if (peek() == '\r' && peek(1) == '\n') {
            advance();
            advance();
        } else if (peek() == '\n') {
            advance();
        }
    }
    auto atCloseQuote = [&]() -> bool {
        if (isMultiline) {
            return peek() == '"' && peek(1) == '"' && peek(2) == '"';
        }
        return peek() == '"';
    };
    while (!isAtEnd() && !atCloseQuote() && (isMultiline || peek() != '\n')) {
        if (!isRaw && peek() == '\\') {
            advance();
            val.push_back(parseEscape(line_, col_));
        } else if (!isRaw && allowInterpolation && peek() == '{') {
            advance(); // consume '{'
            interpBraceStack_.push_back(0);
            interpMultilineStack_.push_back(isMultiline);
            Token tok = makeToken(isContinuation ? TokenKind::INTERP_MID : TokenKind::INTERP_START,
                                  startOffset, startLine, startCol);
            tok.strVal = std::move(val);
            return tok;
        } else {
            val.push_back(advance());
        }
    }
    // If a multiline string closes with >3 quotes (e.g. `"""foo""""`), preserve extra leading quotes as content
    while (isMultiline && peek() == '"' && peek(1) == '"' && peek(2) == '"' && peek(3) == '"') {
        val.push_back(advance());
    }
    if (isAtEnd() || (!isMultiline && peek() == '\n')) {
        addError({filename_, startLine, startCol, startOffset, pos_ - startOffset},
                 "Unterminated string literal");
        return makeToken(TokenKind::INVALID, startOffset, startLine, startCol);
    }
    if (isMultiline) {
        advance();
        advance();
        advance();
    } else {
        advance(); // closing '"'
    }
    Token tok = makeToken(isContinuation ? TokenKind::INTERP_END : TokenKind::STRING_LIT,
                          startOffset, startLine, startCol);
    tok.strVal = std::move(val);
    return tok;
}

Token Lexer::lexChar(size_t startOffset, uint32_t startLine, uint32_t startCol) {
    if (isAtEnd() || peek() == '\n') {
        addError({filename_, startLine, startCol, startOffset, 1}, "Unterminated character literal");
        return makeToken(TokenKind::INVALID, startOffset, startLine, startCol);
    }
    if (peek() == '\'') {
        advance(); // consume closing '\''
        addError({filename_, startLine, startCol, startOffset, 2}, "Empty character literal");
        return makeToken(TokenKind::INVALID, startOffset, startLine, startCol);
    }
    char ch = '\0';
    if (peek() == '\\') {
        advance();
        ch = parseEscape(line_, col_);
    } else {
        ch = advance();
    }
    if (isAtEnd() || peek() != '\'') {
        addError({filename_, startLine, startCol, startOffset, pos_ - startOffset},
                 "Unterminated character literal");
        while (!isAtEnd() && peek() != '\'' && peek() != '\n') advance();
        if (peek() == '\'') advance();
        return makeToken(TokenKind::INVALID, startOffset, startLine, startCol);
    }
    advance(); // closing '\''
    Token tok = makeToken(TokenKind::CHAR_LIT, startOffset, startLine, startCol);
    tok.charVal = ch;
    return tok;
}

Token Lexer::nextToken() {
    skipWhitespaceAndComments();
    if (isAtEnd()) {
        if (!interpBraceStack_.empty()) {
            interpBraceStack_.clear();
            interpMultilineStack_.clear();
            addError({filename_, line_, col_, pos_, 0}, "Unterminated string interpolation before end of file");
        }
        Token eof;
        eof.kind = TokenKind::END_OF_FILE;
        eof.loc = {filename_, line_, col_, pos_, 0};
        return eof;
    }

    size_t startOff = pos_;
    uint32_t startLine = line_;
    uint32_t startCol = col_;
    char c = advance();

    if (c == 'r' && peek() == '"') {
        advance(); // consume opening '"'
        if (peek() == '"' && peek(1) == '"') {
            advance();
            advance();
            return lexString(startOff, startLine, startCol, false, false, true, true);
        }
        return lexString(startOff, startLine, startCol, false, false, false, true);
    }
    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
        return lexIdentifierOrKeyword(startOff, startLine, startCol);
    }
    if (std::isdigit(static_cast<unsigned char>(c))) {
        return lexNumber(startOff, startLine, startCol);
    }
    if (c == '"') {
        if (peek() == '"' && peek(1) == '"') {
            advance();
            advance();
            return lexString(startOff, startLine, startCol, false, false, true, false);
        }
        return lexString(startOff, startLine, startCol, false, false, false, false);
    }
    if (c == '$' && peek() == '"') {
        advance(); // consume opening '"' of $"..."
        if (peek() == '"' && peek(1) == '"') {
            advance();
            advance();
            return lexString(startOff, startLine, startCol, false, true, true, false);
        }
        return lexString(startOff, startLine, startCol, false, true, false, false);
    }
    if (c == '\'') {
        return lexChar(startOff, startLine, startCol);
    }

    switch (c) {
        case '(': return makeToken(TokenKind::LPAREN, startOff, startLine, startCol);
        case ')': return makeToken(TokenKind::RPAREN, startOff, startLine, startCol);
        case '{':
            if (!interpBraceStack_.empty()) interpBraceStack_.back()++;
            return makeToken(TokenKind::LBRACE, startOff, startLine, startCol);
        case '}':
            if (!interpBraceStack_.empty()) {
                if (interpBraceStack_.back() == 0) {
                    interpBraceStack_.pop_back();
                    bool isMl = !interpMultilineStack_.empty() ? interpMultilineStack_.back() : false;
                    if (!interpMultilineStack_.empty()) interpMultilineStack_.pop_back();
                    return lexString(startOff, startLine, startCol, true, true, isMl, false);
                }
                interpBraceStack_.back()--;
            }
            return makeToken(TokenKind::RBRACE, startOff, startLine, startCol);
        case '[': return makeToken(TokenKind::LBRACKET, startOff, startLine, startCol);
        case ']': return makeToken(TokenKind::RBRACKET, startOff, startLine, startCol);
        case ';': return makeToken(TokenKind::SEMICOLON, startOff, startLine, startCol);
        case ',': return makeToken(TokenKind::COMMA, startOff, startLine, startCol);
        case '.':
            if (peek() == '.' && peek(1) == '.') {
                advance();
                advance();
                return makeToken(TokenKind::ELLIPSIS, startOff, startLine, startCol);
            }
            if (peek() == '.') {
                advance();
                return makeToken(TokenKind::DOT_DOT, startOff, startLine, startCol);
            }
            return makeToken(TokenKind::DOT, startOff, startLine, startCol);
        case '@': return makeToken(TokenKind::AT, startOff, startLine, startCol);
        case '^': return makeToken(TokenKind::CARET, startOff, startLine, startCol);
        case '$': return makeToken(TokenKind::DOLLAR, startOff, startLine, startCol);
        case '?':
            if (match('?')) return makeToken(TokenKind::QUESTION_QUESTION, startOff, startLine, startCol);
            return makeToken(TokenKind::QUESTION, startOff, startLine, startCol);
        case '+':
            if (match('=')) return makeToken(TokenKind::PLUS_EQ, startOff, startLine, startCol);
            return makeToken(TokenKind::PLUS, startOff, startLine, startCol);
        case '-':
            if (match('=')) return makeToken(TokenKind::MINUS_EQ, startOff, startLine, startCol);
            return makeToken(TokenKind::MINUS, startOff, startLine, startCol);
        case '*':
            if (match('=')) return makeToken(TokenKind::STAR_EQ, startOff, startLine, startCol);
            return makeToken(TokenKind::STAR, startOff, startLine, startCol);
        case '/':
            if (match('=')) return makeToken(TokenKind::SLASH_EQ, startOff, startLine, startCol);
            return makeToken(TokenKind::SLASH, startOff, startLine, startCol);
        case '%':
            if (match('=')) return makeToken(TokenKind::PERCENT_EQ, startOff, startLine, startCol);
            return makeToken(TokenKind::PERCENT, startOff, startLine, startCol);
        case '~': return makeToken(TokenKind::TILDE, startOff, startLine, startCol);
        case ':':
            if (match('=')) return makeToken(TokenKind::COLON_EQ, startOff, startLine, startCol);
            return makeToken(TokenKind::COLON, startOff, startLine, startCol);
        case '=':
            if (match('=')) return makeToken(TokenKind::EQ_EQ, startOff, startLine, startCol);
            if (match('>')) return makeToken(TokenKind::FAT_ARROW, startOff, startLine, startCol);
            return makeToken(TokenKind::EQ, startOff, startLine, startCol);
        case '!':
            if (match('=')) return makeToken(TokenKind::BANG_EQ, startOff, startLine, startCol);
            return makeToken(TokenKind::BANG, startOff, startLine, startCol);
        case '<':
            if (match('=')) return makeToken(TokenKind::LT_EQ, startOff, startLine, startCol);
            if (match('<')) return makeToken(TokenKind::SHL, startOff, startLine, startCol);
            return makeToken(TokenKind::LT, startOff, startLine, startCol);
        case '>':
            if (match('=')) return makeToken(TokenKind::GT_EQ, startOff, startLine, startCol);
            if (match('>')) return makeToken(TokenKind::SHR, startOff, startLine, startCol);
            return makeToken(TokenKind::GT, startOff, startLine, startCol);
        case '&':
            if (match('&')) return makeToken(TokenKind::AMP_AMP, startOff, startLine, startCol);
            return makeToken(TokenKind::AMP, startOff, startLine, startCol);
        case '|':
            if (match('|')) return makeToken(TokenKind::PIPE_PIPE, startOff, startLine, startCol);
            if (match('>')) return makeToken(TokenKind::PIPE_GT, startOff, startLine, startCol);
            return makeToken(TokenKind::PIPE, startOff, startLine, startCol);
        default:
            addError({filename_, startLine, startCol, startOff, 1},
                     std::string("Unexpected character '") + c + "'");
            return makeToken(TokenKind::INVALID, startOff, startLine, startCol);
    }
}

std::vector<Token> Lexer::tokenizeAll() {
    std::vector<Token> tokens;
    tokens.reserve(source_.size() / 4 + 16);
    while (true) {
        Token tok = nextToken();
        tokens.push_back(std::move(tok));
        if (tokens.back().kind == TokenKind::END_OF_FILE) break;
    }
    return tokens;
}

} // namespace iyal
