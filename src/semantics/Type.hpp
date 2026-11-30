#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace iyal {

enum class TypeKind {
    EN,         // i64
    UEN,        // u64
    THASAM,     // f64
    EZHUTHU,    // i8
    SORGAL,     // string (ptr to i8)
    ALAVU,      // isize
    UALAVU,     // usize
    BOOLIUM,    // i1
    ONRUMILLAI, // void
    POINTER,    // *T
    ARRAY,      // [T; N]
    STRUCT,     // kattamaippu
    ENUM,       // pattiyal
    CLASS,      // vaguppu
    FUNCTION,   // seyal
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

    // Pointer / Array
    TypePtr elementType;
    uint64_t arraySize = 0;

    // Function
    std::vector<TypePtr> paramTypes;
    TypePtr returnType;
    bool isVariadic = false;

    // Struct / Class
    std::vector<FieldInfo> fields;
    std::unordered_map<std::string, size_t> fieldIndex;

    // Enum
    std::unordered_map<std::string, int64_t> enumVariants;

    // Class
    std::unordered_map<std::string, MethodInfo> methods;
    std::vector<TypePtr> constructorTypes; // FUNCTION types

    bool isInteger() const {
        return kind == TypeKind::EN || kind == TypeKind::UEN ||
               kind == TypeKind::ALAVU || kind == TypeKind::UALAVU;
    }

    bool isUnsigned() const {
        return kind == TypeKind::UEN || kind == TypeKind::UALAVU;
    }

    bool isNumeric() const {
        return isInteger() || kind == TypeKind::THASAM || kind == TypeKind::EZHUTHU;
    }

    std::string toString() const {
        switch (kind) {
            case TypeKind::EN: return "en";
            case TypeKind::UEN: return "uen";
            case TypeKind::THASAM: return "thasam";
            case TypeKind::EZHUTHU: return "ezhuthu";
            case TypeKind::SORGAL: return "sorgal";
            case TypeKind::ALAVU: return "alavu";
            case TypeKind::UALAVU: return "ualavu";
            case TypeKind::BOOLIUM: return "boolium";
            case TypeKind::ONRUMILLAI: return "onrumillai";
            case TypeKind::NULL_TYPE: return "verumai";
            case TypeKind::ERROR_TYPE: return "<error>";
            case TypeKind::POINTER:
                return "*" + (elementType ? elementType->toString() : "?");
            case TypeKind::ARRAY:
                return "[" + (elementType ? elementType->toString() : "?") + "; " +
                       std::to_string(arraySize) + "]";
            case TypeKind::STRUCT:
            case TypeKind::ENUM:
            case TypeKind::CLASS:
                return name;
            case TypeKind::FUNCTION: {
                std::string s = "seyal(";
                for (size_t i = 0; i < paramTypes.size(); ++i) {
                    if (i > 0) s += ", ";
                    s += paramTypes[i]->toString();
                }
                s += ") : " + (returnType ? returnType->toString() : "onrumillai");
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
                return elementType && other.elementType && elementType->equals(*other.elementType);
            case TypeKind::ARRAY:
                return arraySize == other.arraySize && elementType && other.elementType &&
                       elementType->equals(*other.elementType);
            case TypeKind::STRUCT:
            case TypeKind::ENUM:
            case TypeKind::CLASS:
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
inline TypePtr uen() { static auto t = makePrim(TypeKind::UEN); return t; }
inline TypePtr thasam() { static auto t = makePrim(TypeKind::THASAM); return t; }
inline TypePtr ezhuthu() { static auto t = makePrim(TypeKind::EZHUTHU); return t; }
inline TypePtr sorgal() { static auto t = makePrim(TypeKind::SORGAL); return t; }
inline TypePtr alavu() { static auto t = makePrim(TypeKind::ALAVU); return t; }
inline TypePtr ualavu() { static auto t = makePrim(TypeKind::UALAVU); return t; }
inline TypePtr boolium() { static auto t = makePrim(TypeKind::BOOLIUM); return t; }
inline TypePtr onrumillai() { static auto t = makePrim(TypeKind::ONRUMILLAI); return t; }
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
} // namespace types

} // namespace iyal
