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
    INTERP_START,
    INTERP_MID,
    INTERP_END,

    // Keywords (Exact Tanglish Mappings)
    KW_SEYAL,       // fn
    KW_THODAKKAM,   // main
    KW_EN,          // int (64-bit signed)
    KW_EN8,         // int8
    KW_EN16,        // int16
    KW_EN32,        // int32
    KW_EN64,        // int64
    KW_UEN,         // uint (64-bit unsigned)
    KW_UEN8,        // uint8
    KW_UEN16,       // uint16
    KW_UEN32,       // uint32
    KW_UEN64,       // uint64
    KW_THASAM,      // float (64-bit)
    KW_THASAM32,    // float32
    KW_THASAM64,    // float64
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
    KW_INMAI,       // void
    KW_VELIYIL,     // extern
    KW_UL,          // in
    KW_AAGA,        // as (cast)
    KW_VERUMAI,     // null
    KW_SER,         // import (legacy)
    KW_SEKU,        // selective import: seku lib { ... }
    KW_SERKU,       // aliased import end: ... ithai name aga serku
    KW_ITHAI,       // "this" in import alias
    KW_AGA,         // "as" in import alias
    KW_MUDIVIL,     // defer ("at the end")
    KW_ALAVU_OF,    // sizeof
    KW_AZHI,        // destructor ("destroy")
    KW_OPPU,        // interface/trait ("contract")
    KW_SOTHANAI,    // unit test block ("test")
    KW_VIRIVU,      // struct/type method extension block ("extension")
    KW_V4F32,       // 4x float32 SIMD vector
    KW_V4F64,       // 4x float64 SIMD vector
    KW_V4I32,       // 4x int32 SIMD vector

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
    DOT_DOT,        // ..
    ELLIPSIS,       // ...
    AT,             // @
    CARET,          // ^
    DOLLAR,         // $
    QUESTION,       // ?
    QUESTION_QUESTION, // ??

    // Operators
    EQ,             // =
    PLUS_EQ,        // +=
    MINUS_EQ,       // -=
    STAR_EQ,        // *=
    SLASH_EQ,       // /=
    PERCENT_EQ,     // %=
    FAT_ARROW,      // =>
    EQ_EQ,          // ==
    BANG,           // !
    BANG_EQ,        // !=
    LT,             // <
    LT_EQ,          // <=
    SHL,            // <<
    GT,             // >
    GT_EQ,          // >=
    SHR,            // >>
    PLUS,           // +
    MINUS,          // -
    STAR,           // *
    SLASH,          // /
    PERCENT,        // %
    TILDE,          // ~
    AMP,            // &
    AMP_AMP,        // &&
    PIPE,           // |
    PIPE_PIPE,      // ||
    PIPE_GT,        // |>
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
