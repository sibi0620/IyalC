#include "compiler/EffiBindgen.hpp"
#include "compiler/CompileOptions.hpp"
#include "compiler/Toolchain.hpp"
#include "lexer/Lexer.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace iyal {

namespace {

// Minimal self-contained JSON value for Clang `-ast-dump=json`
struct JVal {
    enum class Kind { Null, Bool, Int, Str, Arr, Obj };
    Kind kind = Kind::Null;
    bool bVal = false;
    long long iVal = 0;
    std::string sVal;
    std::vector<JVal> arr;
    std::unordered_map<std::string, JVal> obj;

    const JVal* get(const std::string& k) const {
        if (kind != Kind::Obj) return nullptr;
        auto it = obj.find(k);
        return (it == obj.end()) ? nullptr : &it->second;
    }

    std::string str(const std::string& k, const std::string& def = "") const {
        const JVal* v = get(k);
        return (v && v->kind == Kind::Str) ? v->sVal : def;
    }

    bool flag(const std::string& k, bool def = false) const {
        const JVal* v = get(k);
        return (v && v->kind == Kind::Bool) ? v->bVal : def;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : src_(src) {}

    bool parse(JVal& out) {
        skipWs();
        return parseVal(out);
    }

private:
    const std::string& src_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool parseVal(JVal& out) {
        skipWs();
        if (pos_ >= src_.size()) return false;
        char c = src_[pos_];
        if (c == '{') return parseObj(out);
        if (c == '[') return parseArr(out);
        if (c == '"') {
            out = JVal{};
            out.kind = JVal::Kind::Str;
            return parseStr(out.sVal);
        }
        if (c == 't' && src_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out = JVal{};
            out.kind = JVal::Kind::Bool;
            out.bVal = true;
            return true;
        }
        if (c == 'f' && src_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out = JVal{};
            out.kind = JVal::Kind::Bool;
            out.bVal = false;
            return true;
        }
        if (c == 'n' && src_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out = JVal{};
            out.kind = JVal::Kind::Null;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            size_t start = pos_;
            if (src_[pos_] == '-') ++pos_;
            while (pos_ < src_.size() &&
                   (std::isdigit(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '.' ||
                    src_[pos_] == 'e' || src_[pos_] == 'E' || src_[pos_] == '+' || src_[pos_] == '-')) {
                ++pos_;
            }
            out = JVal{};
            out.kind = JVal::Kind::Int;
            try {
                out.iVal = std::stoll(src_.substr(start, pos_ - start));
            } catch (...) {
                out.iVal = 0;
            }
            return true;
        }
        return false;
    }

    bool parseStr(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return true;
            if (c == '\\' && pos_ < src_.size()) {
                char esc = src_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u':
                        if (pos_ + 4 <= src_.size()) pos_ += 4;
                        out.push_back('?');
                        break;
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseArr(JVal& out) {
        ++pos_; // '['
        out = JVal{};
        out.kind = JVal::Kind::Arr;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            JVal elem;
            if (!parseVal(elem)) return false;
            out.arr.push_back(std::move(elem));
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return false;
        }
        return false;
    }

    bool parseObj(JVal& out) {
        ++pos_; // '{'
        out = JVal{};
        out.kind = JVal::Kind::Obj;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            skipWs();
            std::string key;
            if (!parseStr(key)) return false;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            JVal val;
            if (!parseVal(val)) return false;
            out.obj[std::move(key)] = std::move(val);
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return false;
        }
        return false;
    }
};

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string normalizePathForCompare(const std::string& raw) {
    if (raw.empty()) return "";
    std::error_code ec;
    fs::path p = fs::weakly_canonical(fs::path(raw), ec);
    std::string s = (ec ? fs::path(raw) : p).generic_string();
#ifdef _WIN32
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
#endif
    return s;
}

std::string extractClangLocFile(const JVal& node) {
    const JVal* loc = node.get("loc");
    if (!loc || loc->kind != JVal::Kind::Obj) return "";
    std::string f = loc->str("file");
    if (!f.empty()) return f;
    if (const JVal* expLoc = loc->get("expansionLoc")) {
        f = expLoc->str("file");
        if (!f.empty()) return f;
    }
    if (const JVal* spLoc = loc->get("spellingLoc")) {
        f = spLoc->str("file");
        if (!f.empty()) return f;
    }
    return "";
}

std::string sanitizeIyalIdent(const std::string& raw, const std::string& fallback) {
    if (raw.empty()) return fallback;
    Lexer lex(raw, "<bindgen>");
    auto toks = lex.tokenizeAll();
    if (toks.size() >= 2 && toks[0].kind == TokenKind::IDENT && toks[0].lexeme == raw) {
        return raw;
    }
    return raw + "_";
}

std::string snakeToCamel(const std::string& s) {
    std::string out;
    bool upperNext = false;
    for (char ch : s) {
        if (ch == '_') {
            if (!out.empty()) upperNext = true;
            else out.push_back('_');
            continue;
        }
        if (upperNext) {
            out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
            upperNext = false;
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

bool isWindowsLong(const std::string& targetTriple) {
    if (!targetTriple.empty()) {
        return targetTriple.find("windows") != std::string::npos ||
               targetTriple.find("mingw") != std::string::npos ||
               targetTriple.find("msvc") != std::string::npos;
    }
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

struct TypeContext {
    std::unordered_set<std::string> knownStructs;
    std::unordered_set<std::string> knownTypedefs;
    std::unordered_set<std::string> opaqueNames;
    bool longIs32Bit = true;
};

std::string stripCQualifiers(std::string t) {
    t = trim(t);
    static const char* kPrefixes[] = {"const ", "volatile ", "restrict ", "__restrict ",
                                      "_Nullable ", "_Nonnull ", "struct ", "enum "};
    bool changed = true;
    while (changed) {
        changed = false;
        t = trim(t);
        for (const char* p : kPrefixes) {
            size_t len = std::string(p).size();
            if (t.rfind(p, 0) == 0) {
                t = t.substr(len);
                changed = true;
            }
        }
        static const char* kSuffixes[] = {" const", " volatile", " restrict", " __restrict",
                                          " _Nullable", " _Nonnull"};
        for (const char* s : kSuffixes) {
            size_t len = std::string(s).size();
            if (t.size() >= len && t.compare(t.size() - len, len, s) == 0) {
                t = t.substr(0, t.size() - len);
                changed = true;
            }
        }
    }
    return trim(t);
}

std::string mapCTypeToIyal(const std::string& qualType,
                           const std::string& desugaredType,
                           const TypeContext& ctx) {
    std::string t = trim(qualType);
    if (t.empty()) return "inmai";

    // Handle function pointer syntax like `void (*)(int, ...)` cleanly
    if (t.find("(*)") != std::string::npos) {
        return "*ezhuthu";
    }

    // Handle fixed array types like `float [4]` or `int[16]`
    if (!t.empty() && t.back() == ']') {
        size_t lb = t.rfind('[');
        if (lb != std::string::npos) {
            std::string numStr = trim(t.substr(lb + 1, t.size() - lb - 2));
            std::string elemStr = trim(t.substr(0, lb));
            bool allDigits = !numStr.empty() &&
                             std::all_of(numStr.begin(), numStr.end(),
                                         [](unsigned char c) { return std::isdigit(c); });
            if (allDigits && std::stoll(numStr) > 0) {
                return "[" + mapCTypeToIyal(elemStr, "", ctx) + "; " + numStr + "]";
            }
            return "*" + mapCTypeToIyal(elemStr, "", ctx);
        }
    }

    // Strip pointer stars from right while ignoring trailing cv-qualifiers
    int ptrDepth = 0;
    std::string cur = t;
    while (true) {
        cur = stripCQualifiers(cur);
        if (!cur.empty() && cur.back() == '*') {
            ++ptrDepth;
            cur.pop_back();
            continue;
        }
        break;
    }

    auto wrapPtr = [&](std::string inner) {
        for (int i = 0; i < ptrDepth; ++i) inner = "*" + inner;
        return inner;
    };

    if (ptrDepth > 0) {
        if (cur == "void" || cur == "char") return wrapPtr("ezhuthu");
        if (ctx.opaqueNames.count(cur)) return wrapPtr("ezhuthu");
    }

    // Named typedefs / structs
    if (ctx.knownStructs.count(cur) || ctx.knownTypedefs.count(cur)) {
        return wrapPtr(cur);
    }

    // Exact width & primitive scalar C types
    if (cur == "void") return ptrDepth > 0 ? wrapPtr("ezhuthu") : "inmai";
    if (cur == "_Bool" || cur == "bool") return wrapPtr("bool");
    if (cur == "char") return wrapPtr("ezhuthu");
    if (cur == "signed char" || cur == "int8_t") return wrapPtr("en8");
    if (cur == "unsigned char" || cur == "uint8_t") return wrapPtr("u_en8");
    if (cur == "short" || cur == "short int" || cur == "signed short" ||
        cur == "signed short int" || cur == "int16_t") {
        return wrapPtr("en16");
    }
    if (cur == "unsigned short" || cur == "unsigned short int" || cur == "uint16_t") {
        return wrapPtr("u_en16");
    }
    if (cur == "int" || cur == "signed" || cur == "signed int" || cur == "int32_t") {
        return wrapPtr("en32");
    }
    if (cur == "unsigned" || cur == "unsigned int" || cur == "uint32_t") {
        return wrapPtr("u_en32");
    }
    if (cur == "long long" || cur == "long long int" || cur == "signed long long" ||
        cur == "signed long long int" || cur == "int64_t") {
        return wrapPtr("en64");
    }
    if (cur == "unsigned long long" || cur == "unsigned long long int" || cur == "uint64_t") {
        return wrapPtr("u_en64");
    }
    if (cur == "long" || cur == "long int" || cur == "signed long" || cur == "signed long int") {
        return wrapPtr(ctx.longIs32Bit ? "en32" : "en64");
    }
    if (cur == "unsigned long" || cur == "unsigned long int") {
        return wrapPtr(ctx.longIs32Bit ? "u_en32" : "u_en64");
    }
    if (cur == "size_t") return wrapPtr("u_alavu");
    if (cur == "ssize_t" || cur == "ptrdiff_t" || cur == "intptr_t") return wrapPtr("alavu");
    if (cur == "uintptr_t") return wrapPtr("u_alavu");
    if (cur == "float") return wrapPtr("thasam32");
    if (cur == "double" || cur == "long double") return wrapPtr("thasam64");

    if (!desugaredType.empty() && desugaredType != qualType) {
        return mapCTypeToIyal(desugaredType, "", ctx);
    }

    return ptrDepth > 0 ? wrapPtr("ezhuthu") : "*ezhuthu";
}

// Extract C return type string from `qualType` of FunctionDecl (`ret (p1, p2)`)
std::string extractCReturnType(const std::string& fnQualType) {
    int depth = 0;
    size_t openParen = std::string::npos;
    for (size_t i = fnQualType.size(); i > 0; --i) {
        char ch = fnQualType[i - 1];
        if (ch == ')') {
            ++depth;
        } else if (ch == '(') {
            --depth;
            if (depth == 0) {
                openParen = i - 1;
                break;
            }
        }
    }
    if (openParen == std::string::npos) return "int";
    return trim(fnQualType.substr(0, openParen));
}

struct ParsedStruct {
    std::string name;
    bool packed = false;
    std::vector<std::pair<std::string, std::string>> fields; // fieldName, iyalType
};

struct ParsedTypedef {
    std::string name;
    std::string targetIyalType;
};

struct ParsedEnumConst {
    std::string enumName;
    std::string constName;
    long long value = 0;
};

struct ParsedParam {
    std::string name;
    std::string cQualType;
    std::string iyalType;
};

struct ParsedFunc {
    std::string name;
    std::string cRetType;
    std::string iyalRetType;
    std::vector<ParsedParam> params;
    bool isVariadic = false;
    bool isStatic = false;
    bool isInline = false;
};

struct MacroConst {
    std::string name;
    std::string iyalType;
    std::string literalValue;
};

void scanHeaderDefines(const std::string& headerPath,
                       std::vector<MacroConst>& outConsts,
                       std::vector<std::string>& outFuncMacroNames) {
    bool ok = false;
    std::string src = readTextFile(headerPath, ok);
    if (!ok) return;

    std::istringstream iss(src);
    std::string line;
    std::unordered_set<std::string> seen;
    while (std::getline(iss, line)) {
        std::string t = trim(line);
        if (t.rfind("#", 0) != 0) continue;
        t = trim(t.substr(1));
        if (t.rfind("define", 0) != 0) continue;
        if (t.size() <= 6 || !std::isspace(static_cast<unsigned char>(t[6]))) continue;
        std::string rest = trim(t.substr(6));
        size_t idEnd = 0;
        while (idEnd < rest.size() &&
               (std::isalnum(static_cast<unsigned char>(rest[idEnd])) || rest[idEnd] == '_')) {
            ++idEnd;
        }
        if (idEnd == 0) continue;
        std::string name = rest.substr(0, idEnd);
        if (!seen.insert(name).second) continue;

        if (idEnd < rest.size() && rest[idEnd] == '(') {
            outFuncMacroNames.push_back(name);
            continue;
        }

        std::string val = trim(rest.substr(idEnd));
        // Strip trailing line comment
        size_t sl = val.find("//");
        if (sl != std::string::npos) val = trim(val.substr(0, sl));
        size_t bc = val.find("/*");
        if (bc != std::string::npos) val = trim(val.substr(0, bc));
        if (val.size() >= 2 && val.front() == '(' && val.back() == ')') {
            val = trim(val.substr(1, val.size() - 2));
        }
        if (val.empty()) continue;

        // String literal
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
            outConsts.push_back({name, "*ezhuthu", val});
            continue;
        }

        // Simple integer literal (optional leading '-' and optional u/l suffix stripped)
        std::string num = val;
        bool isFloat = false;
        while (!num.empty() &&
               (num.back() == 'u' || num.back() == 'U' || num.back() == 'l' || num.back() == 'L' ||
                num.back() == 'f' || num.back() == 'F')) {
            if (num.back() == 'f' || num.back() == 'F') isFloat = true;
            num.pop_back();
        }
        if (num.empty()) continue;

        if (isFloat || num.find('.') != std::string::npos) {
            bool validFloat = true;
            int dots = 0;
            size_t start = (num[0] == '-') ? 1 : 0;
            if (start >= num.size()) validFloat = false;
            for (size_t i = start; i < num.size() && validFloat; ++i) {
                if (num[i] == '.') ++dots;
                else if (!std::isdigit(static_cast<unsigned char>(num[i]))) validFloat = false;
            }
            if (validFloat && dots <= 1) {
                outConsts.push_back({name, "thasam64", num});
            }
            continue;
        }

        size_t idx = (num[0] == '-') ? 1 : 0;
        bool validInt = idx < num.size();
        if (validInt && num.compare(idx, 2, "0x") == 0) {
            idx += 2;
            validInt = idx < num.size() &&
                       std::all_of(num.begin() + idx, num.end(),
                                   [](unsigned char c) { return std::isxdigit(c); });
        } else if (validInt) {
            validInt = std::all_of(num.begin() + idx, num.end(),
                                   [](unsigned char c) { return std::isdigit(c); });
        }
        if (validInt) {
            outConsts.push_back({name, "en64", num});
        }
    }
}

bool writeTextFileOut(const std::string& path, const std::string& content, std::string& errOut) {
    std::error_code ec;
    fs::path p(path);
    if (!p.parent_path().empty()) fs::create_directories(p.parent_path(), ec);
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) {
        errOut = "Failed to write file: '" + path + "'";
        return false;
    }
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    return true;
}

} // namespace

bool EffiBindgen::generate(const EffiBindgenOptions& opts,
                           EffiBindgenSummary& summaryOut,
                           std::string& errOut) {
    summaryOut = {};
    if (opts.headerPath.empty()) {
        errOut = "No header file specified for 'bindgen'.";
        return false;
    }
    std::error_code ec;
    if (!fs::exists(opts.headerPath, ec)) {
        errOut = "Header file not found: '" + opts.headerPath + "'";
        return false;
    }

    std::string outPath = opts.outputPath;
    if (outPath.empty()) {
        outPath = fs::path(opts.headerPath).stem().string() + ".iyal";
    }
    std::string shimPath = opts.emitShimPath;
    if (shimPath.empty() && !opts.implMacro.empty()) {
        fs::path outP(outPath);
        fs::path shimP = outP.parent_path() / (outP.stem().string() + "_shim.c");
        shimPath = shimP.string();
    }

    fs::path tmpJson = Toolchain::makeUniqueTempPath("iyal_bindgen_ast", ".json");
    fs::path tmpErr = Toolchain::makeUniqueTempPath("iyal_bindgen_err", ".txt");

    std::string clangCmd = "clang -x c -fsyntax-only -Xclang -ast-dump=json";
    if (!opts.targetTriple.empty()) {
        clangCmd += " --target=" + opts.targetTriple;
    }
    for (const auto& inc : opts.includeDirs) {
        if (!inc.empty()) clangCmd += " -I\"" + inc + "\"";
    }
    for (const auto& def : opts.defines) {
        if (!def.empty()) clangCmd += " -D\"" + def + "\"";
    }
    clangCmd += " \"" + opts.headerPath + "\" > \"" + tmpJson.string() + "\" 2> \"" + tmpErr.string() + "\"";
#ifdef _WIN32
    clangCmd = "\"" + clangCmd + "\"";
#endif

    int rc = std::system(clangCmd.c_str());
    bool jsonOk = false;
    std::string jsonText = readTextFile(tmpJson.string(), jsonOk);
    bool errReadOk = false;
    std::string clangErrText = readTextFile(tmpErr.string(), errReadOk);
    fs::remove(tmpJson, ec);
    fs::remove(tmpErr, ec);

    if (rc != 0 || !jsonOk || jsonText.empty()) {
        errOut = "Clang failed to parse C header '" + opts.headerPath + "'";
        if (!clangErrText.empty()) errOut += ":\n" + clangErrText;
        return false;
    }

    JVal root;
    JsonParser jp(jsonText);
    if (!jp.parse(root) || root.kind != JVal::Kind::Obj) {
        errOut = "Failed to parse Clang AST JSON output.";
        return false;
    }
    const JVal* inner = root.get("inner");
    if (!inner || inner->kind != JVal::Kind::Arr) {
        errOut = "Unexpected Clang AST JSON structure (missing top-level declarations).";
        return false;
    }

    std::string targetNorm = normalizePathForCompare(opts.headerPath);
    std::string targetFileName = fs::path(opts.headerPath).filename().string();

    TypeContext typeCtx;
    typeCtx.longIs32Bit = isWindowsLong(opts.targetTriple);

    // Pre-pass: collect structs/typedefs declared in target header (with Clang file inheritance)
    std::string activeFile;
    std::vector<const JVal*> targetNodes;
    std::unordered_map<std::string, std::string> anonRecordNames; // id -> promoted typedef name

    for (const JVal& node : inner->arr) {
        std::string f = extractClangLocFile(node);
        if (!f.empty()) activeFile = normalizePathForCompare(f);

        bool match = opts.includeAllHeaders ||
                     (!activeFile.empty() && activeFile == targetNorm);
        if (!match && !activeFile.empty()) {
            // Fallback filename check if one side wasn't canonicalized
            std::string actName = fs::path(activeFile).filename().string();
#ifdef _WIN32
            std::string tLow = targetFileName;
            std::transform(tLow.begin(), tLow.end(), tLow.begin(), ::tolower);
            if (actName == tLow && opts.headerPath == targetFileName) match = true;
#else
            if (actName == targetFileName && opts.headerPath == targetFileName) match = true;
#endif
        }
        if (match) {
            targetNodes.push_back(&node);
        }
    }

    // Associate `typedef struct { ... } Name;` anonymous RecordDecls with their typedef name
    for (const JVal* node : targetNodes) {
        std::string kind = node->str("kind");
        if (kind == "RecordDecl") {
            std::string name = node->str("name");
            if (!name.empty()) {
                if (node->flag("completeDefinition")) {
                    typeCtx.knownStructs.insert(name);
                    typeCtx.opaqueNames.erase(name);
                } else if (!typeCtx.knownStructs.count(name)) {
                    typeCtx.opaqueNames.insert(name);
                }
            }
        } else if (kind == "TypedefDecl") {
            std::string tdName = node->str("name");
            if (!tdName.empty()) {
                typeCtx.knownTypedefs.insert(tdName);
            }
            if (const JVal* tInner = node->get("inner"); tInner && tInner->kind == JVal::Kind::Arr) {
                for (const JVal& ch : tInner->arr) {
                    if (ch.str("kind") == "ElaboratedType" || ch.str("kind") == "RecordType") {
                        const JVal* d = ch.get("decl");
                        if (!d && ch.get("inner") && !ch.get("inner")->arr.empty()) {
                            d = ch.get("inner")->arr[0].get("decl");
                        }
                        if (d && d->str("kind") == "RecordDecl" && d->str("name").empty()) {
                            std::string recId = d->str("id");
                            if (!recId.empty() && !tdName.empty()) {
                                anonRecordNames[recId] = tdName;
                                typeCtx.knownStructs.insert(tdName);
                            }
                        }
                    }
                }
            }
        }
    }

    std::vector<ParsedStruct> structs;
    std::vector<ParsedTypedef> typedefs;
    std::vector<ParsedEnumConst> enumConsts;
    std::vector<ParsedFunc> funcs;
    std::unordered_set<std::string> emittedStructs;
    std::unordered_set<std::string> emittedFuncs;

    for (const JVal* node : targetNodes) {
        std::string kind = node->str("kind");

        if (kind == "RecordDecl") {
            if (node->str("tagUsed") != "struct" || !node->flag("completeDefinition")) continue;
            std::string name = node->str("name");
            if (name.empty()) {
                auto it = anonRecordNames.find(node->str("id"));
                if (it != anonRecordNames.end()) name = it->second;
            }
            if (name.empty() || !emittedStructs.insert(name).second) continue;

            ParsedStruct ps;
            ps.name = name;
            const JVal* recInner = node->get("inner");
            if (recInner && recInner->kind == JVal::Kind::Arr) {
                for (const JVal& ch : recInner->arr) {
                    std::string ck = ch.str("kind");
                    if (ck == "PackedAttr") ps.packed = true;
                    if (ck != "FieldDecl") continue;
                    std::string fname = sanitizeIyalIdent(ch.str("name"), "field");
                    const JVal* fty = ch.get("type");
                    std::string q = fty ? fty->str("qualType") : "";
                    std::string dq = fty ? fty->str("desugaredQualType") : "";
                    ps.fields.push_back({fname, mapCTypeToIyal(q, dq, typeCtx)});
                }
            }
            if (!ps.fields.empty()) {
                structs.push_back(std::move(ps));
            }
        } else if (kind == "TypedefDecl") {
            std::string name = node->str("name");
            if (name.empty() || emittedStructs.count(name)) continue;
            const JVal* ty = node->get("type");
            std::string q = ty ? ty->str("qualType") : "";
            std::string dq = ty ? ty->str("desugaredQualType") : "";
            std::string stripped = stripCQualifiers(q);
            if (stripped == name) continue; // skip `typedef struct Foo Foo;` self-typedef
            std::string mapped = mapCTypeToIyal(q, dq, typeCtx);
            if (mapped == name) continue;
            typedefs.push_back({name, mapped});
        } else if (kind == "EnumDecl") {
            std::string enumName = node->str("name");
            long long nextVal = 0;
            const JVal* eInner = node->get("inner");
            if (eInner && eInner->kind == JVal::Kind::Arr) {
                for (const JVal& ch : eInner->arr) {
                    if (ch.str("kind") != "EnumConstantDecl") continue;
                    std::string cname = ch.str("name");
                    if (cname.empty()) continue;
                    // Look for explicit ConstantExpr / IntegerLiteral / UnaryOperator inside EnumConstantDecl
                    if (const JVal* cInner = ch.get("inner"); cInner && cInner->kind == JVal::Kind::Arr && !cInner->arr.empty()) {
                        const JVal* valNode = &cInner->arr[0];
                        if (valNode->str("kind") == "ConstantExpr" && valNode->get("value")) {
                            const JVal* v = valNode->get("value");
                            if (v->kind == JVal::Kind::Str) {
                                try {
                                    nextVal = std::stoll(v->sVal);
                                } catch (...) {
                                }
                            } else if (v->kind == JVal::Kind::Int) {
                                nextVal = v->iVal;
                            }
                        }
                    }
                    enumConsts.push_back({enumName, cname, nextVal});
                    ++nextVal;
                }
            }
        } else if (kind == "FunctionDecl") {
            std::string name = node->str("name");
            if (name.empty() || !emittedFuncs.insert(name).second) continue;

            ParsedFunc pf;
            pf.name = name;
            pf.isStatic = (node->str("storageClass") == "static");
            pf.isInline = node->flag("inline");
            pf.isVariadic = node->flag("variadic");

            const JVal* ty = node->get("type");
            std::string fnQual = ty ? ty->str("qualType") : "";
            std::string fnDesug = ty ? ty->str("desugaredQualType") : "";
            if (!pf.isVariadic && fnQual.find("...") != std::string::npos) {
                pf.isVariadic = true;
            }
            pf.cRetType = extractCReturnType(fnQual);
            std::string cRetDesug = fnDesug.empty() ? "" : extractCReturnType(fnDesug);
            pf.iyalRetType = mapCTypeToIyal(pf.cRetType, cRetDesug, typeCtx);

            const JVal* fInner = node->get("inner");
            int paramIdx = 0;
            if (fInner && fInner->kind == JVal::Kind::Arr) {
                for (const JVal& ch : fInner->arr) {
                    if (ch.str("kind") != "ParmVarDecl") continue;
                    ParsedParam pp;
                    pp.name = sanitizeIyalIdent(ch.str("name"), "arg" + std::to_string(paramIdx));
                    const JVal* pty = ch.get("type");
                    pp.cQualType = pty ? pty->str("qualType") : "int";
                    std::string pdq = pty ? pty->str("desugaredQualType") : "";
                    pp.iyalType = mapCTypeToIyal(pp.cQualType, pdq, typeCtx);
                    pf.params.push_back(std::move(pp));
                    ++paramIdx;
                }
            }
            funcs.push_back(std::move(pf));
        }
    }

    std::vector<MacroConst> macroConsts;
    std::vector<std::string> funcMacros;
    scanHeaderDefines(opts.headerPath, macroConsts, funcMacros);

    // Emit unified `.iyal` FFI module (`veliyil thoguppu <name>;`)
    std::string rawModName = fs::path(outPath).stem().string();
    std::string modName = sanitizeIyalIdent(rawModName, "ffi");

    std::ostringstream effi;
    effi << "veliyil thoguppu " << modName << ";\n\n";
    effi << "// Auto-generated by `iyalc bindgen` from " << fs::path(opts.headerPath).filename().string() << "\n";
    if (!opts.libName.empty()) {
        effi << "// Link with: -l" << opts.libName << "\n";
    }
    if (!shimPath.empty()) {
        effi << "// Header-only C shim: pass `--c " << fs::path(shimPath).filename().string()
             << "` (and `-I <header_dir>` if needed) to `iyalc`\n";
    }
    effi << "\n";

    if (!structs.empty()) {
        effi << "// Structs\n";
        for (const auto& s : structs) {
            if (s.packed) effi << "@packed\n";
            effi << "vagai " << s.name << " kattamaippu {\n";
            for (const auto& f : s.fields) {
                effi << "    " << f.first << " : " << f.second << ";\n";
            }
            effi << "}\n\n";
        }
        summaryOut.structCount = structs.size();
    }

    if (!typedefs.empty()) {
        effi << "// Type aliases\n";
        for (const auto& td : typedefs) {
            effi << "vagai " << td.name << " = " << td.targetIyalType << ";\n";
        }
        effi << "\n";
        summaryOut.typedefCount = typedefs.size();
    }

    if (!enumConsts.empty() || !macroConsts.empty()) {
        effi << "// Constants & Enum Values\n";
        std::unordered_set<std::string> usedConsts;
        for (const auto& ecItem : enumConsts) {
            if (usedConsts.insert(ecItem.constName).second) {
                effi << "maradha " << ecItem.constName << " : en32 = " << ecItem.value << ";\n";
                ++summaryOut.enumConstCount;
            }
        }
        for (const auto& mc : macroConsts) {
            if (usedConsts.insert(mc.name).second) {
                effi << "maradha " << mc.name << " : " << mc.iyalType << " = " << mc.literalValue << ";\n";
                ++summaryOut.defineConstCount;
            }
        }
        effi << "\n";
    }

    std::vector<const ParsedFunc*> shimWrappedFuncs;
    bool hasFunctionDecls = false;
    for (const auto& fn : funcs) {
        if (fn.isStatic) {
            if (!shimPath.empty() && !fn.isVariadic) {
                shimWrappedFuncs.push_back(&fn);
                hasFunctionDecls = true;
            } else {
                ++summaryOut.skippedInlineCount;
                continue;
            }
        } else {
            hasFunctionDecls = true;
        }
    }

    if (hasFunctionDecls) {
        effi << "// Functions\n";
        for (const auto& fn : funcs) {
            bool wrappedByShim = fn.isStatic;
            if (wrappedByShim && (shimPath.empty() || fn.isVariadic)) continue;

            std::string linkSym = wrappedByShim ? ("iyal_ffi_" + fn.name) : fn.name;
            std::string iyalName = opts.camelAliases ? snakeToCamel(fn.name) : fn.name;

            if (iyalName != linkSym) {
                effi << iyalName << " = " << linkSym << "(";
            } else {
                effi << fn.name << "(";
            }
            for (size_t i = 0; i < fn.params.size(); ++i) {
                if (i > 0) effi << ", ";
                effi << fn.params[i].name << " : " << fn.params[i].iyalType;
            }
            if (fn.isVariadic) {
                if (!fn.params.empty()) effi << ", ";
                effi << "...";
            }
            effi << ") : " << fn.iyalRetType << ";\n";

            if (wrappedByShim) ++summaryOut.inlineFnCount;
            else ++summaryOut.externFnCount;
        }
    }

    if (!funcMacros.empty()) {
        effi << "\n// Skipped function-like C macros (wrap in a C shim if needed):";
        for (size_t i = 0; i < funcMacros.size(); ++i) {
            effi << (i == 0 ? " " : ", ") << funcMacros[i];
        }
        effi << "\n";
    }

    if (!writeTextFileOut(outPath, effi.str(), errOut)) {
        return false;
    }
    summaryOut.outputPath = outPath;

    // Emit C wrapper shim if requested (or when `--impl` was passed)
    if (!shimPath.empty()) {
        std::ostringstream shim;
        shim << "/* Auto-generated by `iyalc bindgen` for header-only C interop */\n";
        if (!opts.implMacro.empty()) {
            shim << "#define " << opts.implMacro << "\n";
        }
        fs::path absHdr = fs::weakly_canonical(opts.headerPath, ec);
        std::string hdrInclude = (ec ? opts.headerPath : absHdr.generic_string());
        shim << "#include \"" << hdrInclude << "\"\n\n";

        for (const ParsedFunc* fn : shimWrappedFuncs) {
            shim << fn->cRetType << " iyal_ffi_" << fn->name << "(";
            if (fn->params.empty()) {
                shim << "void";
            } else {
                for (size_t i = 0; i < fn->params.size(); ++i) {
                    if (i > 0) shim << ", ";
                    shim << fn->params[i].cQualType << " " << fn->params[i].name;
                }
            }
            shim << ") {\n    ";
            if (stripCQualifiers(fn->cRetType) != "void") shim << "return ";
            shim << fn->name << "(";
            for (size_t i = 0; i < fn->params.size(); ++i) {
                if (i > 0) shim << ", ";
                shim << fn->params[i].name;
            }
            shim << ");\n}\n\n";
        }
        if (!writeTextFileOut(shimPath, shim.str(), errOut)) {
            return false;
        }
        summaryOut.shimPath = shimPath;
    }

    return true;
}

} // namespace iyal
