#pragma once

#include "lexer/Token.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace iyal {

struct Expr;

enum class TypeKind {
    EN,         // i64 (default signed int)
    EN8,        // i8
    EN16,       // i16
    EN32,       // i32
    EN64,       // i64
    UEN,        // u64 (default unsigned int)
    UEN8,       // u8
    UEN16,      // u16
    UEN32,      // u32
    UEN64,      // u64
    THASAM,     // f64 (default float)
    THASAM32,   // f32
    THASAM64,   // f64
    EZHUTHU,    // i8
    SORGAL,     // string (ptr to i8)
    ALAVU,      // isize
    UALAVU,     // usize
    BOOLIUM,    // i1
    INMAI,      // void
    POINTER,    // *T
    ARRAY,      // [T; N]
    SLICE,      // [T]
    TUPLE,      // (T1, T2, ...)
    STRUCT,     // kattamaippu
    ENUM,       // pattiyal
    CLASS,      // vaguppu
    INTERFACE,  // oppu
    FUNCTION,   // seyal
    MODULE,     // imported module alias
    V4F32,      // SIMD <4 x float32>
    V4F64,      // SIMD <4 x float64>
    V4I32,      // SIMD <4 x int32>
    NULL_TYPE,  // verumai
    ERROR_TYPE
};

struct Type;
using TypePtr = std::shared_ptr<Type>;

struct FieldInfo {
    std::string name;
    TypePtr type;
    bool isPublic = true;
    size_t index = 0;
};

struct MethodInfo {
    std::string name;
    TypePtr funcType;
    bool isPublic = true;
};

struct Type {
    TypeKind kind = TypeKind::ERROR_TYPE;
    std::string name;

    // Pointer / Array / Tuple
    TypePtr elementType;
    uint64_t arraySize = 0;
    std::vector<TypePtr> tupleElements;

    // Function
    std::vector<TypePtr> paramTypes;
    std::vector<std::string> paramNames;
    std::vector<const Expr*> defaultArgs;
    TypePtr returnType;
    bool isVariadic = false;

    // Struct / Class
    std::vector<FieldInfo> fields;
    std::unordered_map<std::string, size_t> fieldIndex;
    bool isPacked = false;
    uint32_t alignment = 0;

    // Enum / Tagged Union
    std::unordered_map<std::string, int64_t> enumVariants;
    std::unordered_map<std::string, TypePtr> enumPayloads;
    bool isTaggedUnion() const { return !enumPayloads.empty(); }

    // Class / Module
    std::unordered_map<std::string, MethodInfo> methods;
    std::vector<TypePtr> constructorTypes; // FUNCTION types
    std::vector<std::string> interfaces;
    bool hasDestructor = false;

    bool isInteger() const {
        return kind == TypeKind::EN || kind == TypeKind::EN8 || kind == TypeKind::EN16 ||
               kind == TypeKind::EN32 || kind == TypeKind::EN64 ||
               kind == TypeKind::UEN || kind == TypeKind::UEN8 || kind == TypeKind::UEN16 ||
               kind == TypeKind::UEN32 || kind == TypeKind::UEN64 ||
               kind == TypeKind::ALAVU || kind == TypeKind::UALAVU;
    }

    bool isUnsigned() const {
        return kind == TypeKind::UEN || kind == TypeKind::UEN8 || kind == TypeKind::UEN16 ||
               kind == TypeKind::UEN32 || kind == TypeKind::UEN64 || kind == TypeKind::UALAVU;
    }

    bool isFloat() const {
        return kind == TypeKind::THASAM || kind == TypeKind::THASAM32 || kind == TypeKind::THASAM64;
    }

    unsigned bitWidth() const {
        switch (kind) {
            case TypeKind::EN8:
            case TypeKind::UEN8:
            case TypeKind::EZHUTHU: return 8;
            case TypeKind::EN16:
            case TypeKind::UEN16: return 16;
            case TypeKind::EN32:
            case TypeKind::UEN32:
            case TypeKind::THASAM32: return 32;
            case TypeKind::BOOLIUM: return 1;
            default: return 64;
        }
    }

    bool isNumeric() const {
        return isInteger() || isFloat() || kind == TypeKind::EZHUTHU;
    }

    bool isSimdVec() const {
        return kind == TypeKind::V4F32 || kind == TypeKind::V4F64 || kind == TypeKind::V4I32;
    }

    TypePtr simdElementType() const;

    std::string toString() const {
        switch (kind) {
            case TypeKind::EN: return "en";
            case TypeKind::EN8: return "en8";
            case TypeKind::EN16: return "en16";
            case TypeKind::EN32: return "en32";
            case TypeKind::EN64: return "en64";
            case TypeKind::UEN: return "u_en";
            case TypeKind::UEN8: return "u_en8";
            case TypeKind::UEN16: return "u_en16";
            case TypeKind::UEN32: return "u_en32";
            case TypeKind::UEN64: return "u_en64";
            case TypeKind::THASAM: return "thasam";
            case TypeKind::THASAM32: return "thasam32";
            case TypeKind::THASAM64: return "thasam64";
            case TypeKind::EZHUTHU: return "ezhuthu";
            case TypeKind::SORGAL: return "sorgal";
            case TypeKind::ALAVU: return "alavu";
            case TypeKind::UALAVU: return "u_alavu";
            case TypeKind::BOOLIUM: return "boolium";
            case TypeKind::INMAI: return "inmai";
            case TypeKind::V4F32: return "v4f32";
            case TypeKind::V4F64: return "v4f64";
            case TypeKind::V4I32: return "v4i32";
            case TypeKind::MODULE: return "module(" + name + ")";
            case TypeKind::NULL_TYPE: return "verumai";
            case TypeKind::ERROR_TYPE: return "<error>";
            case TypeKind::POINTER:
                return "*" + (elementType ? elementType->toString() : "?");
            case TypeKind::ARRAY:
                return "[" + (elementType ? elementType->toString() : "?") + "; " +
                       std::to_string(arraySize) + "]";
            case TypeKind::SLICE:
                return "[" + (elementType ? elementType->toString() : "?") + "]";
            case TypeKind::TUPLE: {
                std::string s = "(";
                for (size_t i = 0; i < tupleElements.size(); ++i) {
                    if (i > 0) s += ", ";
                    s += tupleElements[i] ? tupleElements[i]->toString() : "?";
                }
                s += ")";
                return s;
            }
            case TypeKind::STRUCT:
            case TypeKind::ENUM:
            case TypeKind::CLASS:
            case TypeKind::INTERFACE:
                return name;
            case TypeKind::FUNCTION: {
                std::string s = "seyal(";
                for (size_t i = 0; i < paramTypes.size(); ++i) {
                    if (i > 0) s += ", ";
                    s += paramTypes[i]->toString();
                }
                s += ") : " + (returnType ? returnType->toString() : "inmai");
                return s;
            }
        }
        return "<unknown>";
    }

    bool equals(const Type& other) const {
        if (kind == TypeKind::ERROR_TYPE || other.kind == TypeKind::ERROR_TYPE) return true;
        if (kind != other.kind) return false;
        switch (kind) {
            case TypeKind::POINTER:
            case TypeKind::SLICE:
                return elementType && other.elementType && elementType->equals(*other.elementType);
            case TypeKind::ARRAY:
                return arraySize == other.arraySize && elementType && other.elementType &&
                       elementType->equals(*other.elementType);
            case TypeKind::TUPLE:
                if (tupleElements.size() != other.tupleElements.size()) return false;
                for (size_t i = 0; i < tupleElements.size(); ++i) {
                    if (!tupleElements[i] || !other.tupleElements[i] ||
                        !tupleElements[i]->equals(*other.tupleElements[i])) {
                        return false;
                    }
                }
                return true;
            case TypeKind::STRUCT:
            case TypeKind::ENUM:
            case TypeKind::CLASS:
            case TypeKind::INTERFACE:
                return name == other.name;
            case TypeKind::FUNCTION:
                if (paramTypes.size() != other.paramTypes.size() || isVariadic != other.isVariadic)
                    return false;
                for (size_t i = 0; i < paramTypes.size(); ++i) {
                    if (!paramTypes[i]->equals(*other.paramTypes[i])) return false;
                }
                if (returnType && other.returnType) return returnType->equals(*other.returnType);
                return !returnType && !other.returnType;
            default:
                return true;
        }
    }
};

namespace types {
inline TypePtr makePrim(TypeKind k) {
    auto t = std::make_shared<Type>();
    t->kind = k;
    return t;
}
inline TypePtr en() { static auto t = makePrim(TypeKind::EN); return t; }
inline TypePtr en8() { static auto t = makePrim(TypeKind::EN8); return t; }
inline TypePtr en16() { static auto t = makePrim(TypeKind::EN16); return t; }
inline TypePtr en32() { static auto t = makePrim(TypeKind::EN32); return t; }
inline TypePtr en64() { static auto t = makePrim(TypeKind::EN64); return t; }
inline TypePtr uen() { static auto t = makePrim(TypeKind::UEN); return t; }
inline TypePtr uen8() { static auto t = makePrim(TypeKind::UEN8); return t; }
inline TypePtr uen16() { static auto t = makePrim(TypeKind::UEN16); return t; }
inline TypePtr uen32() { static auto t = makePrim(TypeKind::UEN32); return t; }
inline TypePtr uen64() { static auto t = makePrim(TypeKind::UEN64); return t; }
inline TypePtr thasam() { static auto t = makePrim(TypeKind::THASAM); return t; }
inline TypePtr thasam32() { static auto t = makePrim(TypeKind::THASAM32); return t; }
inline TypePtr thasam64() { static auto t = makePrim(TypeKind::THASAM64); return t; }
inline TypePtr ezhuthu() { static auto t = makePrim(TypeKind::EZHUTHU); return t; }
inline TypePtr sorgal() { static auto t = makePrim(TypeKind::SORGAL); return t; }
inline TypePtr alavu() { static auto t = makePrim(TypeKind::ALAVU); return t; }
inline TypePtr ualavu() { static auto t = makePrim(TypeKind::UALAVU); return t; }
inline TypePtr boolium() { static auto t = makePrim(TypeKind::BOOLIUM); return t; }
inline TypePtr inmai() { static auto t = makePrim(TypeKind::INMAI); return t; }
inline TypePtr v4f32() { static auto t = makePrim(TypeKind::V4F32); return t; }
inline TypePtr v4f64() { static auto t = makePrim(TypeKind::V4F64); return t; }
inline TypePtr v4i32() { static auto t = makePrim(TypeKind::V4I32); return t; }
inline TypePtr nullType() { static auto t = makePrim(TypeKind::NULL_TYPE); return t; }
inline TypePtr error() { static auto t = makePrim(TypeKind::ERROR_TYPE); return t; }

inline TypePtr pointer(TypePtr elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::POINTER;
    t->elementType = std::move(elem);
    return t;
}
inline TypePtr array(TypePtr elem, uint64_t sz) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::ARRAY;
    t->elementType = std::move(elem);
    t->arraySize = sz;
    return t;
}
inline TypePtr slice(TypePtr elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::SLICE;
    t->elementType = std::move(elem);
    return t;
}
inline TypePtr tuple(std::vector<TypePtr> elems) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::TUPLE;
    t->tupleElements = std::move(elems);
    return t;
}

inline TypePtr fromTokenKind(TokenKind kind) {
    switch (kind) {
        case TokenKind::KW_EN: return en();
        case TokenKind::KW_EN8: return en8();
        case TokenKind::KW_EN16: return en16();
        case TokenKind::KW_EN32: return en32();
        case TokenKind::KW_EN64: return en64();
        case TokenKind::KW_UEN: return uen();
        case TokenKind::KW_UEN8: return uen8();
        case TokenKind::KW_UEN16: return uen16();
        case TokenKind::KW_UEN32: return uen32();
        case TokenKind::KW_UEN64: return uen64();
        case TokenKind::KW_THASAM: return thasam();
        case TokenKind::KW_THASAM32: return thasam32();
        case TokenKind::KW_THASAM64: return thasam64();
        case TokenKind::KW_EZHUTHU: return ezhuthu();
        case TokenKind::KW_SORGAL: return sorgal();
        case TokenKind::KW_ALAVU: return alavu();
        case TokenKind::KW_UALAVU: return ualavu();
        case TokenKind::KW_BOOLIUM: return boolium();
        case TokenKind::KW_INMAI: return inmai();
        case TokenKind::KW_V4F32: return v4f32();
        case TokenKind::KW_V4F64: return v4f64();
        case TokenKind::KW_V4I32: return v4i32();
        default: return nullptr;
    }
}
} // namespace types

inline TypePtr Type::simdElementType() const {
    if (kind == TypeKind::V4F32) return types::thasam32();
    if (kind == TypeKind::V4F64) return types::thasam();
    if (kind == TypeKind::V4I32) return types::en32();
    return nullptr;
}

} // namespace iyal
