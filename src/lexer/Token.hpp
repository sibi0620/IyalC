#pragma once

#include <cstdint>
#include <string>

namespace iyal {

struct SourceLocation {
    std::string filename = "<input>";
    uint32_t line = 1;
    uint32_t column = 1;
    size_t offset = 0;
    size_t length = 1;
};

enum class TokenKind {
    END_OF_FILE = 0,
    INVALID,

    // Identifiers and Literals
    IDENT,
    INT_LIT,
    FLOAT_LIT,
    CHAR_LIT,
    STRING_LIT,

    // Keywords (Exact Tanglish Mappings)
    KW_SEYAL,       // fn
    KW_THODAKKAM,   // main
    KW_EN,          // int
    KW_UEN,         // uint
    KW_THASAM,      // float
    KW_EZHUTHU,     // char
    KW_SORGAL,      // string
    KW_ALAVU,       // size
    KW_UALAVU,      // usize
    KW_BOOLIUM,     // bool
    KW_AAM,         // true
    KW_ILLAI,       // false
    KW_EDU,         // let
    KW_MARADHA,     // const
    KW_MAARI,       // mut
    KW_PATTIYAL,    // enum
    KW_KATTAMAIPPU, // struct
    KW_SUTRI,       // loop
    KW_OVVORU,      // for
    KW_OVVONDRAGA,  // foreach
    KW_VARAI,       // while
    KW_THODARU,     // continue
    KW_NIRUTHU,     // break
    KW_PORUTHU,     // match
    KW_NILAI,       // case
    KW_MATRAVAI,    // default
    KW_VAGUPPU,     // class
    KW_POTHU,       // public
    KW_THANI,       // private
    KW_URUVAKKU,    // constructor
    KW_SUYA,        // this
    KW_ENIL,        // if
    KW_ALLATHU,     // else (in 'allathu enil')
    KW_ILLAYANIL,   // else
    KW_SEI,         // do
    KW_VAGAI,       // type

    // Open-mapping keywords
    KW_THIRUPPU,    // return
    KW_ONRUMILLAI,  // void
    KW_VELIYIL,     // extern
    KW_UL,          // in
    KW_AAGA,        // as (cast)
    KW_VERUMAI,     // null
    KW_SER,         // import

    // Punctuation & Delimiters
    LPAREN,         // (
    RPAREN,         // )
    LBRACE,         // {
    RBRACE,         // }
    LBRACKET,       // [
    RBRACKET,       // ]
    COLON,          // :
    COLON_EQ,       // :=
    SEMICOLON,      // ;
    COMMA,          // ,
    DOT,            // .
    ELLIPSIS,       // ...
    AT,             // @
    CARET,          // ^

    // Operators
    EQ,             // =
    EQ_EQ,          // ==
    BANG,           // !
    BANG_EQ,        // !=
    LT,             // <
    LT_EQ,          // <=
    GT,             // >
    GT_EQ,          // >=
    PLUS,           // +
    MINUS,          // -
    STAR,           // *
    SLASH,          // /
    PERCENT,        // %
    AMP,            // &
    AMP_AMP,        // &&
    PIPE_PIPE,      // ||
};

struct Token {
    TokenKind kind = TokenKind::INVALID;
    std::string lexeme;
    SourceLocation loc;

    // Parsed literal values when applicable
    uint64_t intVal = 0;
    double floatVal = 0.0;
    char charVal = '\0';
    std::string strVal;
};

const char* tokenKindToString(TokenKind kind);

} // namespace iyal
