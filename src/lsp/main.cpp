#include "fmt/Formatter.hpp"
#include "semantics/Frontend.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;

namespace {

// Minimal JSON DOM for LSP JSON-RPC messages
struct JsonVal {
    enum Kind { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } kind = J_NULL;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<JsonVal> arr;
    std::unordered_map<std::string, JsonVal> obj;

    const JsonVal* get(const std::string& k) const {
        if (kind != J_OBJ) return nullptr;
        auto it = obj.find(k);
        return it != obj.end() ? &it->second : nullptr;
    }
    std::string getStr(const std::string& k, const std::string& def = "") const {
        const JsonVal* v = get(k);
        return (v && v->kind == J_STR) ? v->s : def;
    }
    int getInt(const std::string& k, int def = 0) const {
        const JsonVal* v = get(k);
        return (v && v->kind == J_NUM) ? static_cast<int>(v->n) : def;
    }
    bool getBool(const std::string& k, bool def = false) const {
        const JsonVal* v = get(k);
        return (v && v->kind == J_BOOL) ? v->b : def;
    }
};

struct JsonParser {
    const std::string& src;
    size_t pos = 0;

    void skipWs() {
        while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos]))) ++pos;
    }
    std::string parseStr() {
        ++pos; // '"'
        std::string out;
        while (pos < src.size() && src[pos] != '"') {
            char c = src[pos++];
            if (c == '\\' && pos < src.size()) {
                char e = src[pos++];
                switch (e) {
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        if (pos < src.size() && src[pos] == '"') ++pos;
        return out;
    }
    JsonVal parse() {
        skipWs();
        if (pos >= src.size()) return {};
        char c = src[pos];
        if (c == '"') {
            JsonVal v;
            v.kind = JsonVal::J_STR;
            v.s = parseStr();
            return v;
        }
        if (c == '{') {
            ++pos;
            JsonVal v;
            v.kind = JsonVal::J_OBJ;
            skipWs();
            if (pos < src.size() && src[pos] == '}') { ++pos; return v; }
            while (pos < src.size()) {
                skipWs();
                if (pos >= src.size() || src[pos] != '"') break;
                std::string key = parseStr();
                skipWs();
                if (pos < src.size() && src[pos] == ':') ++pos;
                v.obj[std::move(key)] = parse();
                skipWs();
                if (pos < src.size() && src[pos] == ',') { ++pos; continue; }
                if (pos < src.size() && src[pos] == '}') { ++pos; break; }
                break;
            }
            return v;
        }
        if (c == '[') {
            ++pos;
            JsonVal v;
            v.kind = JsonVal::J_ARR;
            skipWs();
            if (pos < src.size() && src[pos] == ']') { ++pos; return v; }
            while (pos < src.size()) {
                v.arr.push_back(parse());
                skipWs();
                if (pos < src.size() && src[pos] == ',') { ++pos; continue; }
                if (pos < src.size() && src[pos] == ']') { ++pos; break; }
                break;
            }
            return v;
        }
        if (c == 't') { pos += 4; JsonVal v; v.kind = JsonVal::J_BOOL; v.b = true; return v; }
        if (c == 'f') { pos += 5; JsonVal v; v.kind = JsonVal::J_BOOL; v.b = false; return v; }
        if (c == 'n') { pos += 4; return {}; }
        size_t start = pos;
        if (src[pos] == '-') ++pos;
        while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])) ||
                                    src[pos] == '.' || src[pos] == 'e' || src[pos] == 'E' ||
                                    src[pos] == '+' || src[pos] == '-')) {
            ++pos;
        }
        JsonVal v;
        v.kind = JsonVal::J_NUM;
        v.n = std::strtod(src.substr(start, pos - start).c_str(), nullptr);
        return v;
    }
};

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

void sendLspMessage(const std::string& json) {
    std::cout << "Content-Length: " << json.size() << "\r\n\r\n" << json << std::flush;
}

bool readLspMessage(std::string& outBody) {
    std::string line;
    size_t contentLength = 0;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
        const std::string hdr = "Content-Length:";
        if (line.rfind(hdr, 0) == 0) {
            contentLength = static_cast<size_t>(std::strtoull(line.c_str() + hdr.size(), nullptr, 10));
        }
    }
    if (!std::cin || contentLength == 0) return false;
    outBody.resize(contentLength);
    std::cin.read(&outBody[0], static_cast<std::streamsize>(contentLength));
    return static_cast<size_t>(std::cin.gcount()) == contentLength;
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string urlDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            int h = hexNibble(in[i + 1]);
            int l = hexNibble(in[i + 2]);
            if (h >= 0 && l >= 0) {
                out.push_back(static_cast<char>((h << 4) | l));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

std::string uriToPath(const std::string& uri) {
    std::string p = urlDecode(uri);
    if (p.rfind("file:///", 0) == 0) {
#ifdef _WIN32
        p = p.substr(8);
#else
        p = p.substr(7);
#endif
    } else if (p.rfind("file://", 0) == 0) {
        p = p.substr(7);
    }
    return p;
}

std::string pathToUri(const std::string& path) {
    std::string norm = fs::path(path).generic_string();
#ifdef _WIN32
    if (norm.size() >= 2 && norm[1] == ':') return "file:///" + norm;
#endif
    return "file://" + norm;
}

struct CursorToken {
    std::string word;
    bool hasBang = false;
    bool hasAt = false;
};

CursorToken tokenAtPosition(const std::string& text, int line0, int char0) {
    CursorToken tok;
    int curLine = 0;
    size_t idx = 0;
    while (idx < text.size() && curLine < line0) {
        if (text[idx] == '\n') ++curLine;
        ++idx;
    }
    size_t lineStart = idx;
    if (text.empty() || lineStart >= text.size()) return tok;
    size_t lineEnd = lineStart;
    while (lineEnd < text.size() && text[lineEnd] != '\n' && text[lineEnd] != '\r') ++lineEnd;
    // Convert UTF-16 `char0` column into UTF-8 byte offset within the line
    size_t target = lineStart;
    int utf16Left = std::max(0, char0);
    while (target < lineEnd && utf16Left > 0) {
        unsigned char c = static_cast<unsigned char>(text[target]);
        size_t cpBytes = 1;
        int cpUnits = 1;
        if ((c & 0x80u) == 0) { cpBytes = 1; cpUnits = 1; }
        else if ((c & 0xE0u) == 0xC0u) { cpBytes = 2; cpUnits = 1; }
        else if ((c & 0xF0u) == 0xE0u) { cpBytes = 3; cpUnits = 1; }
        else if ((c & 0xF8u) == 0xF0u) { cpBytes = 4; cpUnits = 2; }
        if (utf16Left < cpUnits) break;
        target = std::min(lineEnd, target + cpBytes);
        utf16Left -= cpUnits;
    }
    if (target >= text.size()) target = text.size() - 1;
    if (target > lineEnd) target = lineEnd;
    auto isIdent = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };
    if (target < text.size() && text[target] == '!' && target > lineStart && isIdent(text[target - 1])) {
        --target;
    } else if (target < text.size() && text[target] == '@' && target + 1 < lineEnd && isIdent(text[target + 1])) {
        ++target;
    } else if (!isIdent(text[target])) {
        if (target > lineStart && isIdent(text[target - 1])) --target;
        else return tok;
    }
    size_t s = target;
    while (s > lineStart && isIdent(text[s - 1])) --s;
    size_t e = target;
    while (e < text.size() && isIdent(text[e])) ++e;
    tok.word = text.substr(s, e - s);
    tok.hasBang = (e < lineEnd && text[e] == '!');
    tok.hasAt = (s > lineStart && text[s - 1] == '@');
    return tok;
}

std::string wordAtPosition(const std::string& text, int line0, int char0) {
    return tokenAtPosition(text, line0, char0).word;
}

struct DocState {
    std::string text;
    std::string path;
    bool astValidForText = true;
    std::vector<iyal::Token> tokens;
    std::vector<size_t> lineStarts;
    std::unordered_map<std::string, iyal::Symbol> symbols;
    std::shared_ptr<iyal::SemanticAnalyzer> sema;
    std::shared_ptr<iyal::Program> program;
};

inline std::vector<size_t> buildLineStarts(const std::string& text) {
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') starts.push_back(i + 1);
    }
    return starts;
}

inline uint32_t utf8SliceToUtf16Len(const std::string& s) {
    uint32_t units = 0;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if ((c & 0x80u) == 0) { i += 1; units += 1; }
        else if ((c & 0xE0u) == 0xC0u) { i += 2; units += 1; }
        else if ((c & 0xF0u) == 0xE0u) { i += 3; units += 1; }
        else if ((c & 0xF8u) == 0xF0u) { i += 4; units += 2; }
        else { i += 1; units += 1; }
    }
    return units;
}

inline void utf16EndPos(const std::string& text, uint32_t& outLine0, uint32_t& outChar0) {
    outLine0 = 0;
    outChar0 = 0;
    for (size_t i = 0; i < text.size();) {
        char ch = text[i];
        if (ch == '\n') {
            ++outLine0;
            outChar0 = 0;
            ++i;
            continue;
        }
        if (ch == '\r') {
            ++i;
            continue;
        }
        unsigned char uc = static_cast<unsigned char>(ch);
        if ((uc & 0x80u) == 0) { i += 1; outChar0 += 1; }
        else if ((uc & 0xE0u) == 0xC0u) { i += 2; outChar0 += 1; }
        else if ((uc & 0xF0u) == 0xE0u) { i += 3; outChar0 += 1; }
        else if ((uc & 0xF8u) == 0xF0u) { i += 4; outChar0 += 2; }
        else { i += 1; outChar0 += 1; }
    }
}

bool isDocSourceFile(const std::string& locFile, const std::string& docPath) {
    if (locFile.empty() || locFile == "<input>") return true;
    if (docPath.empty()) return false;
    if (locFile == docPath) return true;
    std::error_code ec;
    std::string a = fs::path(locFile).lexically_normal().generic_string();
    std::string b = fs::path(docPath).lexically_normal().generic_string();
#ifdef _WIN32
    auto lowerStr = [](std::string s) {
        for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };
    if (lowerStr(a) == lowerStr(b)) return true;
#else
    if (a == b) return true;
#endif
    return fs::equivalent(fs::path(locFile), fs::path(docPath), ec);
}

uint32_t byteCol1ToUtf16Col0(const std::string& text, uint32_t line1, uint32_t byteCol1) {
    if (line1 == 0 || byteCol1 <= 1) return 0;
    size_t idx = 0;
    uint32_t curLine = 1;
    while (idx < text.size() && curLine < line1) {
        if (text[idx] == '\n') ++curLine;
        ++idx;
    }
    size_t targetByte = static_cast<size_t>(byteCol1 - 1);
    uint32_t utf16 = 0;
    size_t lineByte = 0;
    while (idx < text.size() && text[idx] != '\n' && text[idx] != '\r' && lineByte < targetByte) {
        unsigned char c = static_cast<unsigned char>(text[idx]);
        size_t cpBytes = 1;
        uint32_t cpUnits = 1;
        if ((c & 0x80u) == 0) {
            cpBytes = 1; cpUnits = 1;
        } else if ((c & 0xE0u) == 0xC0u) {
            cpBytes = 2; cpUnits = 1;
        } else if ((c & 0xF0u) == 0xE0u) {
            cpBytes = 3; cpUnits = 1;
        } else if ((c & 0xF8u) == 0xF0u) {
            cpBytes = 4; cpUnits = 2;
        }
        if (lineByte + cpBytes > targetByte) break;
        idx += cpBytes;
        lineByte += cpBytes;
        utf16 += cpUnits;
    }
    return utf16;
}

bool isInsideCommentAt(const std::string& text, uint32_t line1, uint32_t byteCol1) {
    if (line1 == 0 || byteCol1 == 0) return false;
    uint32_t curLine = 1;
    uint32_t curCol = 1;
    bool inStr = false;
    bool inChar = false;
    bool inLineComment = false;
    bool inBlockComment = false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (curLine == line1 && curCol >= byteCol1) {
            return inLineComment || inBlockComment;
        }
        if (curLine > line1) return false;
        char c = text[i];
        char next = (i + 1 < text.size()) ? text[i + 1] : '\0';
        if (c == '\n') {
            if (curLine == line1) return inLineComment || inBlockComment;
            inLineComment = false;
            ++curLine;
            curCol = 1;
            continue;
        }
        if (inLineComment) { ++curCol; continue; }
        if (inBlockComment) {
            if (c == '*' && next == '/') {
                inBlockComment = false;
                ++i;
                curCol += 2;
                continue;
            }
            ++curCol;
            continue;
        }
        if (inStr) {
            if (c == '\\' && i + 1 < text.size()) { ++i; curCol += 2; continue; }
            if (c == '"') inStr = false;
            ++curCol;
            continue;
        }
        if (inChar) {
            if (c == '\\' && i + 1 < text.size()) { ++i; curCol += 2; continue; }
            if (c == '\'') inChar = false;
            ++curCol;
            continue;
        }
        if (c == '/' && next == '/') {
            inLineComment = true;
            ++i;
            curCol += 2;
            continue;
        }
        if (c == '/' && next == '*') {
            inBlockComment = true;
            ++i;
            curCol += 2;
            continue;
        }
        if (c == '"') inStr = true;
        else if (c == '\'') inChar = true;
        ++curCol;
    }
    return inLineComment || inBlockComment;
}

struct ModuleEntry {
    std::string name;
    std::string filePath;
    bool isFfi = false;
};

struct ModuleExportItem {
    std::string name;
    int completionKind; // 3=Func, 7=Class, 22=Struct, 13=Enum, 8=Interface, 21=Const
    std::string detail;
    iyal::SourceLocation loc{};
    std::string doc;
};

std::string typeNodeToDisplay(const iyal::TypeNode* tn) {
    if (!tn) return "inmai";
    if (auto* p = dynamic_cast<const iyal::PrimitiveTypeNode*>(tn)) {
        return iyal::tokenKindToString(p->kind);
    }
    if (auto* n = dynamic_cast<const iyal::NamedTypeNode*>(tn)) {
        std::string s = n->qualifier.empty() ? n->name : (n->qualifier + "." + n->name);
        if (!n->typeArgs.empty()) {
            s += "<";
            for (size_t i = 0; i < n->typeArgs.size(); ++i) {
                if (i > 0) s += ", ";
                s += typeNodeToDisplay(n->typeArgs[i].get());
            }
            s += ">";
        }
        return s;
    }
    if (auto* ptr = dynamic_cast<const iyal::PointerTypeNode*>(tn)) {
        return "*" + typeNodeToDisplay(ptr->pointee.get());
    }
    if (auto* arr = dynamic_cast<const iyal::ArrayTypeNode*>(tn)) {
        return "[" + typeNodeToDisplay(arr->elementType.get()) + "; " + std::to_string(arr->size) + "]";
    }
    if (auto* slc = dynamic_cast<const iyal::SliceTypeNode*>(tn)) {
        return "[" + typeNodeToDisplay(slc->elementType.get()) + "]";
    }
    if (auto* fn = dynamic_cast<const iyal::FuncTypeNode*>(tn)) {
        std::string s = "seyal(";
        for (size_t i = 0; i < fn->paramTypes.size(); ++i) {
            if (i > 0) s += ", ";
            s += typeNodeToDisplay(fn->paramTypes[i].get());
        }
        s += ") : " + typeNodeToDisplay(fn->returnType.get());
        return s;
    }
    if (auto* tup = dynamic_cast<const iyal::TupleTypeNode*>(tn)) {
        std::string s = "(";
        for (size_t i = 0; i < tup->elements.size(); ++i) {
            if (i > 0) s += ", ";
            s += typeNodeToDisplay(tup->elements[i].get());
        }
        s += ")";
        return s;
    }
    return "?";
}

std::string formatDeclSignature(const std::string& prefix,
                                const std::string& name,
                                const std::vector<iyal::Param>& params,
                                const iyal::TypeNode* returnType,
                                bool isVariadic,
                                std::vector<std::string>* outParamLabels = nullptr) {
    if (outParamLabels) outParamLabels->clear();
    std::ostringstream oss;
    oss << prefix << name << "(";
    for (size_t i = 0; i < params.size(); ++i) {
        if (i > 0) oss << ", ";
        std::string pStr = params[i].name + " : " + typeNodeToDisplay(params[i].type.get());
        if (outParamLabels) outParamLabels->push_back(pStr);
        oss << pStr;
    }
    if (isVariadic) {
        if (!params.empty()) oss << ", ";
        oss << "...";
        if (outParamLabels) outParamLabels->push_back("...");
    }
    oss << ") : " << typeNodeToDisplay(returnType);
    return oss.str();
}

std::string formatFuncSignature(const std::string& name, const iyal::FuncDecl* fn) {
    return formatDeclSignature("seyal ", name, fn->params, fn->returnType.get(), false);
}

std::string formatExternSignature(const std::string& name, const iyal::ExternDecl* ext) {
    return formatDeclSignature("veliyil seyal ", name, ext->params, ext->returnType.get(), ext->isVariadic);
}

void discoverWorkspaceManifest(const std::string& filePath,
                               std::vector<std::string>& searchDirs,
                               std::unordered_map<std::string, std::string>& pkgRoots) {
    if (filePath.empty() || filePath == "<input>") return;
    std::error_code ec;
    fs::path dir = fs::weakly_canonical(fs::path(filePath), ec).parent_path();
    if (!dir.empty()) searchDirs.push_back(dir.string());
    for (int depth = 0; depth < 8 && !dir.empty(); ++depth) {
        fs::path toml = dir / "iyal.toml";
        if (fs::exists(toml, ec)) {
            searchDirs.push_back(dir.string());
            if (fs::exists(dir / "src", ec)) searchDirs.push_back((dir / "src").string());
            if (fs::exists(dir / ".iyal-deps", ec)) searchDirs.push_back((dir / ".iyal-deps").string());
            std::ifstream ifs(toml, std::ios::binary);
            std::string line;
            std::string section;
            while (std::getline(ifs, line)) {
                size_t a = line.find_first_not_of(" \t\r\n");
                if (a == std::string::npos || line[a] == '#') continue;
                size_t b = line.find_last_not_of(" \t\r\n");
                std::string clean = line.substr(a, b - a + 1);
                if (clean.front() == '[' && clean.back() == ']') {
                    section = clean.substr(1, clean.size() - 2);
                    continue;
                }
                if (section == "dependencies") {
                    size_t eq = clean.find('=');
                    if (eq == std::string::npos) continue;
                    std::string pkg = clean.substr(0, eq);
                    while (!pkg.empty() && (pkg.back() == ' ' || pkg.back() == '\t')) pkg.pop_back();
                    std::string rhs = clean.substr(eq + 1);
                    if (rhs.find("git") != std::string::npos) {
                        fs::path depDir = dir / ".iyal-deps" / pkg;
                        if (fs::exists(depDir, ec)) {
                            pkgRoots[pkg] = depDir.string();
                            searchDirs.push_back(depDir.string());
                            if (fs::exists(depDir / "src", ec)) searchDirs.push_back((depDir / "src").string());
                        }
                    } else {
                        size_t q1 = rhs.find_first_of("\"'");
                        if (q1 != std::string::npos) {
                            size_t q2 = rhs.find(rhs[q1], q1 + 1);
                            if (q2 != std::string::npos) {
                                std::string rel = rhs.substr(q1 + 1, q2 - q1 - 1);
                                fs::path depDir = fs::weakly_canonical(dir / rel, ec);
                                if (!depDir.empty()) {
                                    pkgRoots[pkg] = depDir.string();
                                    searchDirs.push_back(depDir.string());
                                    if (fs::exists(depDir / "src", ec)) searchDirs.push_back((depDir / "src").string());
                                }
                            }
                        }
                    }
                }
            }
            break;
        }
        fs::path parent = dir.parent_path();
        if (parent == dir) break;
        dir = parent;
    }
}

bool extractMemberChainAt(const std::string& text, int line0, int char0,
                          std::vector<std::string>& outChain, std::string& outTail,
                          bool forCompletionDot) {
    outChain.clear();
    outTail.clear();
    int curLine = 0;
    size_t idx = 0;
    while (idx < text.size() && curLine < line0) {
        if (text[idx] == '\n') ++curLine;
        ++idx;
    }
    size_t lineEnd = idx;
    while (lineEnd < text.size() && text[lineEnd] != '\n' && text[lineEnd] != '\r') ++lineEnd;
    size_t cursor = std::min(lineEnd, idx + static_cast<size_t>(std::max(0, char0)));
    auto isIdent = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };

    size_t pos = cursor;
    if (!forCompletionDot) {
        if (pos < lineEnd && isIdent(text[pos])) {
            while (pos < lineEnd && isIdent(text[pos])) ++pos;
        }
    }
    size_t tailEnd = pos;
    while (pos > idx && isIdent(text[pos - 1])) --pos;
    outTail = text.substr(pos, tailEnd - pos);

    while (pos > idx && text[pos - 1] == '.') {
        --pos; // consume '.'
        while (pos > idx && std::isspace(static_cast<unsigned char>(text[pos - 1]))) --pos;
        // Skip balanced generic arguments `<...>` or call args `()` before '.'
        if (pos > idx && (text[pos - 1] == '>' || text[pos - 1] == ')')) {
            char closeCh = text[pos - 1];
            char openCh = (closeCh == '>') ? '<' : '(';
            int depth = 1;
            --pos;
            while (pos > idx && depth > 0) {
                if (text[pos - 1] == closeCh) ++depth;
                else if (text[pos - 1] == openCh) --depth;
                --pos;
            }
            while (pos > idx && std::isspace(static_cast<unsigned char>(text[pos - 1]))) --pos;
        }
        size_t segEnd = pos;
        while (pos > idx && isIdent(text[pos - 1])) --pos;
        if (pos == segEnd) {
            outChain.clear();
            return false;
        }
        outChain.push_back(text.substr(pos, segEnd - pos));
    }
    if (outChain.empty()) return false;
    std::reverse(outChain.begin(), outChain.end());
    return true;
}

std::string getSourceTextForFile(const std::string& filename,
                                 const std::string& openPath,
                                 const std::string& openText,
                                 iyal::ModuleCache& modCache) {
    if (filename.empty() || filename == "<input>") return openText;
    std::error_code ec;
    if (!openPath.empty() &&
        (filename == openPath || fs::equivalent(fs::path(filename), fs::path(openPath), ec))) {
        return openText;
    }
    if (auto it = modCache.sourceFiles.find(filename); it != modCache.sourceFiles.end()) {
        return it->second;
    }
    fs::path canon = fs::weakly_canonical(fs::path(filename), ec);
    if (!ec && !canon.empty()) {
        if (auto it = modCache.sourceFiles.find(canon.string()); it != modCache.sourceFiles.end()) {
            return it->second;
        }
    }
    std::ifstream ifs(filename, std::ios::binary);
    if (!ifs) return "";
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string content = oss.str();
    modCache.sourceFiles[filename] = content;
    return content;
}

std::string extractLeadingDocComment(const std::string& srcText, uint32_t declLine1) {
    if (srcText.empty() || declLine1 <= 1) return "";
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= srcText.size()) {
        size_t nl = srcText.find('\n', start);
        if (nl == std::string::npos) {
            lines.push_back(srcText.substr(start));
            break;
        }
        std::string l = srcText.substr(start, nl - start);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        lines.push_back(std::move(l));
        start = nl + 1;
    }
    if (declLine1 - 1 > lines.size()) return "";
    std::vector<std::string> docLines;
    int idx = static_cast<int>(declLine1) - 2; // 0-based line immediately above decl
    while (idx >= 0) {
        std::string trimmed = lines[idx];
        size_t a = trimmed.find_first_not_of(" \t");
        if (a == std::string::npos) break;
        trimmed = trimmed.substr(a);
        if (trimmed.rfind("//", 0) == 0) {
            std::string body = trimmed.substr(2);
            if (!body.empty() && body[0] == '/') body = body.substr(1);
            if (!body.empty() && body[0] == ' ') body = body.substr(1);
            docLines.push_back(std::move(body));
            --idx;
            continue;
        }
        if (trimmed[0] == '@' && docLines.empty()) {
            // Skip attribute line directly above declaration when hunting leading doc comments
            --idx;
            continue;
        }
        break;
    }
    if (docLines.empty()) return "";
    std::reverse(docLines.begin(), docLines.end());
    std::ostringstream out;
    for (size_t i = 0; i < docLines.size(); ++i) {
        if (i > 0) out << "\n";
        out << docLines[i];
    }
    return out.str();
}

struct DiagItem {
    uint32_t line = 1;
    uint32_t col = 1;
    size_t len = 1;
    std::string msg;
    int severity = 1;
};

std::vector<std::string> collectSearchDirs(const std::string& filePath,
                                             const fs::path& exeDir,
                                             std::unordered_map<std::string, std::string>& pkgRoots) {
    std::vector<std::string> extraDirs;
    discoverWorkspaceManifest(filePath, extraDirs, pkgRoots);
    auto dirs = iyal::buildDefaultSearchDirs(exeDir, extraDirs);
    auto addDirIfExists = [&](const fs::path& p) {
        std::error_code ec;
        if (!p.empty() && fs::exists(p, ec) && fs::is_directory(p, ec)) {
            dirs.push_back(p.string());
        }
    };
    if (const char* stdEnv = std::getenv("IYAL_STD_PATH")) addDirIfExists(fs::path(stdEnv));
    if (const char* srcEnv = std::getenv("IYAL_SOURCE_DIR")) {
        addDirIfExists(fs::path(srcEnv));
        addDirIfExists(fs::path(srcEnv) / "std");
    }
#ifdef IYAL_BUILTIN_SOURCE_DIR
    addDirIfExists(fs::path(IYAL_BUILTIN_SOURCE_DIR));
    addDirIfExists(fs::path(IYAL_BUILTIN_SOURCE_DIR) / "std");
#endif
    if (!exeDir.empty()) {
        addDirIfExists(exeDir / "std");
        addDirIfExists(exeDir.parent_path() / "std");
    }
    return dirs;
}

bool probeModuleHeader(const fs::path& p, bool& outIsFfi) {
    outIsFfi = false;
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return false;
    std::string head(2048, '\0');
    ifs.read(&head[0], static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<size_t>(ifs.gcount()));
    iyal::Lexer lex(head, p.string());
    iyal::Token t1 = lex.nextToken();
    if (t1.kind == iyal::TokenKind::KW_THOGUPPU) return true;
    if (t1.kind == iyal::TokenKind::KW_VELIYIL) {
        iyal::Token t2 = lex.nextToken();
        if (t2.kind == iyal::TokenKind::KW_THOGUPPU) {
            outIsFfi = true;
            return true;
        }
        if (t2.kind == iyal::TokenKind::STRING_LIT &&
            lex.nextToken().kind == iyal::TokenKind::KW_THOGUPPU) {
            outIsFfi = true;
            return true;
        }
    }
    return false;
}

std::vector<ModuleEntry> listAvailableModules(const std::vector<std::string>& searchDirs) {
    std::vector<ModuleEntry> out;
    std::unordered_set<std::string> seen;
    auto scanDir = [&](const fs::path& dir) {
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (entry.path().extension() != ".iyal") continue;
            bool isFfi = false;
            if (!probeModuleHeader(entry.path(), isFfi)) continue;
            std::string stem = entry.path().stem().string();
            if (seen.insert(stem).second) {
                out.push_back({stem, entry.path().string(), isFfi});
            }
        }
    };
    for (const auto& d : searchDirs) {
        scanDir(fs::path(d));
        scanDir(fs::path(d) / "std");
    }
    std::sort(out.begin(), out.end(), [](const ModuleEntry& a, const ModuleEntry& b) {
        return a.name < b.name;
    });
    return out;
}

std::vector<ModuleExportItem> listModuleExports(const std::string& modName,
                                                const std::vector<std::string>& searchDirs,
                                                iyal::ModuleCache& modCache,
                                                std::string* outFilePath = nullptr) {
    std::vector<ModuleExportItem> exports;
    auto mods = listAvailableModules(searchDirs);
    std::string targetFile;
    for (const auto& m : mods) {
        if (m.name == modName) {
            targetFile = m.filePath;
            break;
        }
    }
    if (targetFile.empty()) {
        // Also support sub-module paths such as `engine/math/vec` or `engine/physics`
        for (const auto& d : searchDirs) {
            std::error_code ec;
            for (const fs::path& cand : {fs::path(d) / (modName + ".iyal"),
                                         fs::path(d) / modName / "mod.iyal",
                                         fs::path(d) / modName / "index.iyal",
                                         fs::path(d) / "std" / (modName + ".iyal")}) {
                bool isFfi = false;
                if (fs::exists(cand, ec) && fs::is_regular_file(cand, ec) && probeModuleHeader(cand, isFfi)) {
                    targetFile = cand.string();
                    break;
                }
            }
            if (!targetFile.empty()) break;
        }
    }
    if (targetFile.empty()) return exports;
    if (outFilePath) *outFilePath = targetFile;

    std::shared_ptr<const iyal::Program> prog;
    if (auto it = modCache.parsedModules.find(targetFile); it != modCache.parsedModules.end()) {
        prog = it->second;
    } else {
        std::ifstream ifs(targetFile, std::ios::binary);
        if (!ifs) return exports;
        std::ostringstream oss;
        oss << ifs.rdbuf();
        std::string srcText = oss.str();
        modCache.sourceFiles[targetFile] = srcText;
        iyal::Lexer lex(srcText, targetFile);
        auto tokens = lex.tokenizeAll();
        iyal::Parser parser(std::move(tokens));
        auto parsed = parser.parseProgram();
        if (!parser.hasErrors()) {
            prog = std::shared_ptr<const iyal::Program>(std::move(parsed));
            modCache.parsedModules[targetFile] = prog;
        } else {
            for (const auto& s : parsed->declarations) {
                if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(s.get())) {
                    if (fn->isPublic && fn->name != "thodakkam") {
                        exports.push_back({fn->name, 3, formatFuncSignature(fn->name, fn), fn->loc, ""});
                    }
                }
            }
            return exports;
        }
    }

    if (!prog) return exports;
    std::string modSrc;
    if (auto srcIt = modCache.sourceFiles.find(targetFile); srcIt != modCache.sourceFiles.end()) {
        modSrc = srcIt->second;
    }
    for (const auto& s : prog->declarations) {
        if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(s.get())) {
            if (fn->isPublic && fn->name != "thodakkam") {
                exports.push_back({fn->name, 3, formatFuncSignature(fn->name, fn), fn->loc,
                                   extractLeadingDocComment(modSrc, fn->loc.line)});
            }
        } else if (auto* ext = dynamic_cast<const iyal::ExternDecl*>(s.get())) {
            if (ext->isPublic) {
                exports.push_back({ext->name, 3, formatExternSignature(ext->name, ext), ext->loc,
                                   extractLeadingDocComment(modSrc, ext->loc.line)});
            }
        } else if (auto* st = dynamic_cast<const iyal::StructDecl*>(s.get())) {
            if (st->isPublic) {
                exports.push_back({st->name, 22, "vagai " + st->name + " kattamaippu", st->loc,
                                   extractLeadingDocComment(modSrc, st->loc.line)});
            }
        } else if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(s.get())) {
            if (cls->isPublic) {
                exports.push_back({cls->name, 7, "vagai " + cls->name + " vaguppu", cls->loc,
                                   extractLeadingDocComment(modSrc, cls->loc.line)});
            }
        } else if (auto* en = dynamic_cast<const iyal::EnumDecl*>(s.get())) {
            if (en->isPublic) {
                exports.push_back({en->name, 13, "vagai " + en->name + " pattiyal", en->loc,
                                   extractLeadingDocComment(modSrc, en->loc.line)});
            }
        } else if (auto* iface = dynamic_cast<const iyal::InterfaceDecl*>(s.get())) {
            if (iface->isPublic) {
                exports.push_back({iface->name, 8, "vagai " + iface->name + " oppu", iface->loc,
                                   extractLeadingDocComment(modSrc, iface->loc.line)});
            }
        } else if (auto* vd = dynamic_cast<const iyal::VarDeclStmt*>(s.get())) {
            if (vd->isPublic) {
                std::string tStr = vd->typeAnnotation ? typeNodeToDisplay(vd->typeAnnotation.get()) : "maradha";
                exports.push_back({vd->name, 21, vd->name + " : " + tStr, vd->loc,
                                   extractLeadingDocComment(modSrc, vd->loc.line)});
            }
        }
    }
    if (modName == "io") {
        exports.push_back({"achidu", 3, "Built-in inline formatter", {}, ""});
        exports.push_back({"achiduVari", 3, "Built-in line formatter", {}, ""});
    }
    return exports;
}

std::string linePrefixAt(const std::string& text, int line0, int char0, std::string* outFullLine = nullptr) {
    int curLine = 0;
    size_t idx = 0;
    while (idx < text.size() && curLine < line0) {
        if (text[idx] == '\n') ++curLine;
        ++idx;
    }
    size_t lineEnd = idx;
    while (lineEnd < text.size() && text[lineEnd] != '\n' && text[lineEnd] != '\r') ++lineEnd;
    if (outFullLine) *outFullLine = text.substr(idx, lineEnd - idx);
    size_t cursor = idx + static_cast<size_t>(std::max(0, char0));
    if (cursor > lineEnd) cursor = lineEnd;
    return text.substr(idx, cursor - idx);
}

bool extractImportHeaderInfo(const std::string& text, std::string& outModName, size_t& outAfterModPos,
                             std::string* outAlias = nullptr) {
    if (outAlias) outAlias->clear();
    size_t i = 0;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    for (const char* vis : {"pothu", "thani"}) {
        size_t len = std::strlen(vis);
        if (text.compare(i, len, vis) == 0 && i + len < text.size() &&
            std::isspace(static_cast<unsigned char>(text[i + len]))) {
            i += len;
            while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
            break;
        }
    }
    if (text.compare(i, 5, "serku") != 0 ||
        (i + 5 < text.size() && !std::isspace(static_cast<unsigned char>(text[i + 5])))) {
        return false;
    }
    i += 5;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;

    auto readModWord = [&](size_t& pos, bool allowPath) {
        size_t start = pos;
        while (pos < text.size() &&
               (std::isalnum(static_cast<unsigned char>(text[pos])) || text[pos] == '_' ||
                (allowPath && (text[pos] == '.' || text[pos] == '/')))) {
            ++pos;
        }
        std::string w = text.substr(start, pos - start);
        if (allowPath) {
            for (char& ch : w) {
                if (ch == '.') ch = '/';
            }
        }
        return w;
    };

    std::string firstWord = readModWord(i, true);
    size_t j = i;
    while (j < text.size() && std::isspace(static_cast<unsigned char>(text[j]))) ++j;
    if (!firstWord.empty() && text.compare(j, 4, "aaga") == 0 &&
        j + 4 < text.size() && std::isspace(static_cast<unsigned char>(text[j + 4]))) {
        j += 4;
        while (j < text.size() && std::isspace(static_cast<unsigned char>(text[j]))) ++j;
        if (outAlias) *outAlias = firstWord;
        outModName = readModWord(j, true);
        outAfterModPos = j;
    } else {
        outModName = std::move(firstWord);
        outAfterModPos = i;
    }
    return true;
}

bool parseImportLineContext(const std::string& lineText, std::string& outModName, bool& outInBraces, bool& outTypingMod) {
    size_t afterMod = 0;
    if (!extractImportHeaderInfo(lineText, outModName, afterMod)) {
        return false;
    }
    size_t bracePos = lineText.find('{', afterMod);
    size_t closePos = lineText.find('}', afterMod);
    if (bracePos != std::string::npos && closePos == std::string::npos) {
        outInBraces = !outModName.empty();
        outTypingMod = false;
        return true;
    }
    if (bracePos == std::string::npos && closePos == std::string::npos) {
        outInBraces = false;
        outTypingMod = true;
        return true;
    }
    outInBraces = false;
    outTypingMod = false;
    return false;
}

std::string extractImportModFromFullLine(const std::string& fullLine, std::string* outAlias = nullptr) {
    std::string modName;
    size_t afterMod = 0;
    return extractImportHeaderInfo(fullLine, modName, afterMod, outAlias) ? modName : "";
}

void analyzeAndPublish(const std::string& uri, const std::string& text,
                       std::unordered_map<std::string, DocState>& docs,
                       iyal::ModuleCache& modCache,
                       const fs::path& exeDir) {
    std::string filePath = uriToPath(uri);
    modCache.sourceFiles.erase(filePath);
    modCache.parsedModules.erase(filePath);
    {
        std::error_code ec;
        fs::path canon = fs::weakly_canonical(fs::path(filePath), ec);
        if (!ec && !canon.empty()) {
            modCache.sourceFiles.erase(canon.string());
            modCache.parsedModules.erase(canon.string());
        }
    }
    DocState prevState;
    if (auto existing = docs.find(uri); existing != docs.end()) {
        prevState = existing->second;
    }

    DocState state;
    state.text = text;
    state.path = filePath;
    state.lineStarts = buildLineStarts(text);
    {
        iyal::Lexer cacheLex(text, filePath.empty() ? "<input>" : filePath);
        state.tokens = cacheLex.tokenizeAll();
    }

    std::unordered_map<std::string, std::string> pkgRoots;
    auto searchDirs = collectSearchDirs(filePath, exeDir, pkgRoots);

    auto fe = iyal::runFrontendPipeline(
        text, filePath, searchDirs, &modCache, true, pkgRoots);
    bool hasFreshSema = (fe.sema && (!fe.hasErrors || !fe.sema->allDeclaredSymbols().empty()));
    if (hasFreshSema) {
        state.symbols = fe.sema->allDeclaredSymbols();
        state.sema = std::shared_ptr<iyal::SemanticAnalyzer>(std::move(fe.sema));
    } else {
        state.symbols = std::move(prevState.symbols);
        state.sema = std::move(prevState.sema);
    }
    bool hasFreshProg = (fe.program && (fe.program->isModule || !fe.program->declarations.empty() || !fe.hasErrors));
    if (hasFreshProg) {
        state.program = std::shared_ptr<iyal::Program>(std::move(fe.program));
        state.astValidForText = hasFreshSema;
    } else {
        state.program = std::move(prevState.program);
        state.astValidForText = false;
    }

    std::vector<DiagItem> diags;
    diags.reserve(fe.diagnostics.size());
    for (const auto& d : fe.diagnostics) {
        diags.push_back({d.loc.line, d.loc.column, d.loc.length, d.message, d.isWarning ? 2 : 1});
    }
    docs[uri] = std::move(state);
    const std::string& storedText = docs[uri].text;

    std::ostringstream oss;
    oss << "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\""
        << jsonEscape(uri) << "\",\"diagnostics\":[";
    for (size_t i = 0; i < diags.size(); ++i) {
        if (i > 0) oss << ",";
        uint32_t l0 = diags[i].line > 0 ? diags[i].line - 1 : 0;
        uint32_t c0 = diags[i].line > 0
                          ? byteCol1ToUtf16Col0(storedText, diags[i].line, diags[i].col)
                          : (diags[i].col > 0 ? diags[i].col - 1 : 0);
        uint32_t c1 = (diags[i].line > 0 && diags[i].len > 0)
                          ? byteCol1ToUtf16Col0(storedText, diags[i].line, diags[i].col + diags[i].len)
                          : (c0 + 1);
        if (c1 <= c0) c1 = c0 + 1;
        oss << "{\"range\":{\"start\":{\"line\":" << l0 << ",\"character\":" << c0
            << "},\"end\":{\"line\":" << l0 << ",\"character\":" << c1
            << "}},\"severity\":" << diags[i].severity << ",\"source\":\"iyalc\",\"message\":\""
            << jsonEscape(diags[i].msg) << "\"}";
    }
    oss << "]}}";
    sendLspMessage(oss.str());
}

const std::unordered_map<std::string, std::string>& keywordDocs() {
    static const std::unordered_map<std::string, std::string> docs = {
        {"seyal", "Function declaration (`seyal name(params) : retType { ... }`)"},
        {"thodakkam", "Program entry point (`seyal thodakkam() : en64`)"},
        {"vagai", "User-defined type (`kattamaippu` struct, `pattiyal` enum, `vaguppu` class, `oppu` interface)"},
        {"vaguppu", "Class with `pothu:`/`thani:`, `uruvakku()`, `azhi()` destructor, and methods"},
        {"oppu", "Interface / trait contract (`vagai Name oppu { seyal ...; }`)"},
        {"pattiyal", "Enum or tagged union (`vagai Mudivu<T, E> pattiyal { Ok(T), Err(E) }`)"},
        {"edu", "Variable declaration (`edu x := 10;` or `edu maari x : en64 = 0;`)"},
        {"thiruppu", "Return statement"},
        {"mudivil", "Scope-exit deferred statement"},
        {"azhi", "Automatic RAII destructor method inside a `vaguppu`"},
        {"virivu", "Extension method / operator block for an existing struct or class"},
        {"achidu", "Built-in inline formatter (`achidu(\"x=%\", x)`)"},
        {"achiduVari", "Built-in line formatter with trailing newline (`achiduVari($\"x={x}\")`)"},
        {"kattamaippu", "Product / struct type declaration"},
        {"poruthu", "Pattern / value match with multi-pattern, range, and `@(guard)` arms"},
        {"ovvondraga", "Collection / range iteration (`ovvondraga x ul 0..10 { ... }`)"},
        {"veliyil", "External C/ABI declaration, grouped block, or FFI module (`veliyil thoguppu name;`)"},
        {"thoguppu", "Module declaration (`thoguppu name;` or `veliyil thoguppu name;`)"},
        {"sothanai", "Built-in unit test block executed via `iyalc test`"},
        {"urudhi!", "Built-in unit test assertion macro"},
        {"v4f32", "4-lane 32-bit float SIMD vector (`v4f32!(1.0, 2.0, 3.0, 4.0)`)"},
        {"v4f64", "4-lane 64-bit float SIMD vector"},
        {"v4i32", "4-lane 32-bit signed integer SIMD vector"},
        {"sorgal", "Modern length-tracked UTF-8 string `{ data, alavu }`"},
        {"en8", "Signed 8-bit integer (`i8`)"},
        {"en16", "Signed 16-bit integer (`i16`)"},
        {"en32", "Signed 32-bit integer (`i32`)"},
        {"en64", "Signed 64-bit integer (`i64`)"},
        {"u_en8", "Unsigned 8-bit integer (`u8`)"},
        {"u_en16", "Unsigned 16-bit integer (`u16`)"},
        {"u_en32", "Unsigned 32-bit integer (`u32`)"},
        {"u_en64", "Unsigned 64-bit integer (`u64`)"},
        {"thasam32", "32-bit IEEE-754 floating-point (`float`)"},
        {"thasam64", "64-bit IEEE-754 floating-point (`double`)"},
        {"ezhuthu", "8-bit UTF-8 byte / ASCII character (`i8`)"},
        {"boolium", "Boolean (`aam` / `illai`)"},
        {"alavu", "Pointer-sized signed integer (`isize`)"},
        {"u_alavu", "Pointer-sized unsigned integer (`usize` / `size_t`)"},
        {"inmai", "Unit / void return type"},
        {"aam", "Boolean `true` literal"},
        {"illai", "Boolean `false` literal"},
        {"verumai", "Null pointer literal (`*T`)"},
        {"maradha", "Compile-time constant binding or comptime function (`maradha seyal`)"},
        {"maari", "Mutable variable modifier (`edu maari x := 0;`)"},
        {"enil", "Conditional branch (`@(cond) enil { ... }`)"},
        {"allathu", "Chained else-if (`@(cond) allathu enil { ... }`)"},
        {"illayanil", "Else fallback branch"},
        {"varai", "While / do-while loop (`@(cond) varai { ... }`)"},
        {"sei", "Do-while loop body (`sei { ... } @(cond) varai`)"},
        {"ovvoru", "C-style for loop (`ovvoru (init; cond; step) { ... }`)"},
        {"thodaru", "Continue to next loop iteration"},
        {"niruthu", "Break out of innermost loop"},
        {"nilai", "Pattern arm inside `poruthu`"},
        {"matravai", "Default fallback arm inside `poruthu`"},
        {"serku", "Module import (`serku mod { sym1, alias aaga sym2 };`)"},
        {"suya", "Current instance pointer (`*Self`) inside `vaguppu` / `virivu`"},
        {"aaga", "Explicit type cast (`expr aaga TargetType`)"},
        {"alavu_of", "Compile-time byte size (`alavu_of(Type) -> u_alavu`)"},
        {"pothu", "Public member visibility inside `vaguppu`"},
        {"thani", "Private member visibility inside `vaguppu`"},
        {"uruvakku", "Class constructor inside `vaguppu`"},
        {"ul", "Collection separator inside `ovvondraga x ul seq`"},
        {"c_sorgal!", "Convert Iyal `sorgal` to C `*ezhuthu` pointer"},
        {"sorgal!", "Wrap null-terminated `*ezhuthu` C string into Iyal `sorgal`"},
        {"bit_ctpop!", "Population count (set bits) intrinsic"},
        {"bit_clz!", "Count leading zero bits intrinsic"},
        {"bit_ctz!", "Count trailing zero bits intrinsic"},
        {"bit_bswap32!", "32-bit endian byte swap intrinsic"},
        {"bit_bswap64!", "64-bit endian byte swap intrinsic"},
        {"atomic_load!", "Atomic sequential-consistent load (`atomic_load!(ptr)`)"},
        {"atomic_store!", "Atomic sequential-consistent store (`atomic_store!(ptr, val)`)"},
        {"atomic_add!", "Atomic fetch-and-add (`atomic_add!(ptr, delta)`)"},
        {"atomic_cas!", "Atomic compare-and-swap (`atomic_cas!(ptr, expected, desired)`)"},
        {"simd_dot4!", "4-lane SIMD dot product (`simd_dot4!(a, b)`)"},
        {"simd_hadd!", "4-lane SIMD horizontal sum (`simd_hadd!(v)`)"},
        {"asm!", "Inline AT&T assembly expression (`asm!(template [, constraints [, operands...]]) -> en64`)"},
        {"asm_intel!", "Inline Intel-syntax assembly expression (`asm_intel!(template [, constraints [, operands...]]) -> en64`)"},
        {"asm_global!", "Module/file-level raw assembly block (`asm_global!(\"...\");`)"},
        {"@naked", "Function attribute emitting a prologue/epilogue-free naked function for raw `asm!`/`asm_intel!`"},
        {"syscall!", "Direct OS kernel syscall intrinsic on Linux x86_64/aarch64 (`syscall!(nr, a0..a5) -> en64`)"},
        {"volatile_load!", "Volatile MMIO/register read (`volatile_load!(ptr : *T) -> T`)"},
        {"volatile_store!", "Volatile MMIO/register write (`volatile_store!(ptr : *T, val : T)`)"},
        {"memory_fence!", "Full sequentially-consistent hardware & compiler memory barrier (`memory_fence!()`)"},
        {"cpu_pause!", "CPU spin-wait backoff hint (`pause` on x86, `yield` on aarch64)"},
        {"ptr_add!", "Typed pointer GEP offset (`ptr_add!(ptr : *T, offset : en64) -> *T`)"},
        {"ptr_diff!", "Typed element distance between two pointers (`ptr_diff!(a : *T, b : *T) -> alavu`)"},
        {"target_os!", "Target operating system string literal (`\"windows\"`, `\"linux\"`, `\"macos\"`)"},
        {"target_arch!", "Target CPU architecture string literal (`\"x86_64\"`, `\"aarch64\"`)"},
        {"@packed", "Struct/class layout attribute: pack fields without alignment padding"},
        {"@inline", "Function hint attribute: prefer inlining into callers"},
        {"@noinline", "Function hint attribute: prevent inlining into callers"},
        {"@export_c", "Export symbol with unmangled C ABI linkage"},
        {"@align", "Alignment attribute (`@align(16)`) specifying byte alignment"},
        {"@target", "Conditional compilation OS filter (`@target(\"linux\")` or `@target(\"windows,macos\")`)"},
        {"@target_arch", "Conditional compilation CPU arch filter (`@target_arch(\"x86_64\")` or `@target_arch(\"aarch64\")`)"},
        {"Kootam", "Generic open-addressing hash set (`std/kootam`): `Kootam<T>(cap, hashFn, eqFn)`"},
        {"format!", "Allocate a formatted `sorgal` from `%` format string and arguments: `format!(\"x=%, y=%\", x, y)`"},
        {"type_name!", "Compile-time type name string literal (`sorgal`) for a type or expression: `type_name!(en64)`"},
        {"field_count!", "Compile-time field count (`u_alavu`) for a struct/class type or expression: `field_count!(Point)`"},
        {"mudivil?", "Error-only defer statement: executes cleanup only when returning an error (`Mudivu.Thavaru` / `Thervu.Illai`) or propagating via `?`"}
    };
    return docs;
}

struct LocalBinding {
    std::string name;
    iyal::TypePtr type;
    std::string typeDisplay;
    iyal::SourceLocation loc;
    bool isParam = false;
    bool isMutable = false;
    bool isConst = false;
};

struct EnclosingScopeInfo {
    std::string selfTypeName;
    std::vector<LocalBinding> locals;
};

const iyal::Program* findAstProgramForFile(const std::string& filename,
                                           const DocState& openDoc,
                                           const iyal::ModuleCache& modCache) {
    if (filename.empty() || filename == "<input>") return openDoc.program.get();
    std::error_code ec;
    if (!openDoc.path.empty() &&
        (filename == openDoc.path || fs::equivalent(fs::path(filename), fs::path(openDoc.path), ec))) {
        return openDoc.program.get();
    }
    if (auto it = modCache.parsedModules.find(filename); it != modCache.parsedModules.end()) {
        return it->second.get();
    }
    fs::path canon = fs::weakly_canonical(fs::path(filename), ec);
    if (!ec && !canon.empty()) {
        if (auto it = modCache.parsedModules.find(canon.string()); it != modCache.parsedModules.end()) {
            return it->second.get();
        }
    }
    return nullptr;
}

std::string resolveTypeStr(const iyal::TypePtr& ty, const iyal::TypeNode* fallbackNode) {
    if (ty && ty->kind != iyal::TypeKind::ERROR_TYPE) return ty->toString();
    return fallbackNode ? typeNodeToDisplay(fallbackNode) : "?";
}

void collectLocalsInStmt(const iyal::Stmt* stmt, uint32_t maxLine1,
                         const iyal::SemanticAnalyzer* sema,
                         std::vector<LocalBinding>& out) {
    if (!stmt || stmt->loc.line > maxLine1) return;
    if (auto* blk = dynamic_cast<const iyal::BlockStmt*>(stmt)) {
        for (const auto& s : blk->statements) collectLocalsInStmt(s.get(), maxLine1, sema, out);
        return;
    }
    if (auto* vd = dynamic_cast<const iyal::VarDeclStmt*>(stmt)) {
        iyal::TypePtr vt = sema ? sema->getVarType(vd) : nullptr;
        if (!vt && sema && vd->typeAnnotation) vt = sema->lookupTypeNode(vd->typeAnnotation.get());
        out.push_back({vd->name, vt, resolveTypeStr(vt, vd->typeAnnotation.get()),
                       vd->loc, false, vd->isMutable, vd->isConst});
        return;
    }
    if (auto* dd = dynamic_cast<const iyal::DestructureDeclStmt*>(stmt)) {
        iyal::TypePtr initTy = sema ? sema->getDestructureInitType(dd) : nullptr;
        for (size_t i = 0; i < dd->bindings.size(); ++i) {
            if (dd->bindings[i].localName == "_") continue;
            iyal::TypePtr bt;
            if (initTy && initTy->kind == iyal::TypeKind::TUPLE && i < initTy->tupleElements.size()) {
                bt = initTy->tupleElements[i];
            } else if (initTy) {
                for (const auto& f : initTy->fields) {
                    if (f.name == dd->bindings[i].fieldName) { bt = f.type; break; }
                }
            }
            out.push_back({dd->bindings[i].localName, bt, bt ? bt->toString() : "?",
                           dd->bindings[i].loc, false, dd->bindings[i].isMutable, false});
        }
        return;
    }
    if (auto* ifs = dynamic_cast<const iyal::IfStmt*>(stmt)) {
        collectLocalsInStmt(ifs->ifBranch.body.get(), maxLine1, sema, out);
        for (const auto& eb : ifs->elseIfBranches) collectLocalsInStmt(eb.body.get(), maxLine1, sema, out);
        collectLocalsInStmt(ifs->elseBranch.get(), maxLine1, sema, out);
    } else if (auto* ws = dynamic_cast<const iyal::WhileStmt*>(stmt)) {
        collectLocalsInStmt(ws->body.get(), maxLine1, sema, out);
    } else if (auto* dws = dynamic_cast<const iyal::DoWhileStmt*>(stmt)) {
        collectLocalsInStmt(dws->body.get(), maxLine1, sema, out);
    } else if (auto* fs = dynamic_cast<const iyal::ForStmt*>(stmt)) {
        collectLocalsInStmt(fs->init.get(), maxLine1, sema, out);
        collectLocalsInStmt(fs->body.get(), maxLine1, sema, out);
    } else if (auto* fes = dynamic_cast<const iyal::ForeachStmt*>(stmt)) {
        iyal::TypePtr elemTy;
        if (fes->rangeEnd) {
            elemTy = sema ? sema->getExprType(fes->collection.get()) : nullptr;
        } else if (sema) {
            iyal::TypePtr colTy = sema->getExprType(fes->collection.get());
            if (colTy && (colTy->kind == iyal::TypeKind::ARRAY || colTy->kind == iyal::TypeKind::SLICE ||
                          colTy->kind == iyal::TypeKind::POINTER)) {
                elemTy = colTy->elementType;
            } else if (colTy && colTy->kind == iyal::TypeKind::SORGAL) {
                elemTy = iyal::types::makePrim(iyal::TypeKind::EZHUTHU);
            } else if (colTy) {
                iyal::TypePtr clsTy = (colTy->kind == iyal::TypeKind::POINTER && colTy->elementType) ? colTy->elementType : colTy;
                if (clsTy && (clsTy->kind == iyal::TypeKind::CLASS || clsTy->kind == iyal::TypeKind::STRUCT) &&
                    clsTy->methods.count("edukkavum")) {
                    const auto& gfn = clsTy->methods.at("edukkavum").funcType;
                    if (gfn) elemTy = gfn->returnType;
                }
            }
        }
        if (fes->varNames.empty()) {
            if (!fes->varName.empty() && fes->varName != "_") {
                out.push_back({fes->varName, elemTy, elemTy ? elemTy->toString() : "en64",
                               fes->loc, false, false, false});
            }
        } else if (elemTy && elemTy->kind == iyal::TypeKind::TUPLE &&
                   fes->varNames.size() == elemTy->tupleElements.size()) {
            for (size_t i = 0; i < fes->varNames.size(); ++i) {
                if (fes->varNames[i] == "_") continue;
                iyal::SourceLocation vl = (i < fes->varLocs.size()) ? fes->varLocs[i] : fes->loc;
                out.push_back({fes->varNames[i], elemTy->tupleElements[i], elemTy->tupleElements[i]->toString(),
                               vl, false, false, false});
            }
        } else if (fes->varNames.size() == 2) {
            iyal::SourceLocation l0 = (!fes->varLocs.empty()) ? fes->varLocs[0] : fes->loc;
            iyal::SourceLocation l1 = (fes->varLocs.size() > 1) ? fes->varLocs[1] : fes->loc;
            if (fes->varNames[0] != "_") {
                out.push_back({fes->varNames[0], iyal::types::en64(), "en64", l0, false, false, false});
            }
            if (fes->varNames[1] != "_") {
                out.push_back({fes->varNames[1], elemTy, elemTy ? elemTy->toString() : "?", l1, false, false, false});
            }
        }
        collectLocalsInStmt(fes->body.get(), maxLine1, sema, out);
    } else if (auto* ms = dynamic_cast<const iyal::MatchStmt*>(stmt)) {
        for (const auto& arm : ms->arms) {
            if (arm.loc.line <= maxLine1) {
                if (!arm.bindingName.empty()) {
                    out.push_back({arm.bindingName, nullptr, "?", arm.loc, false, false, false});
                }
                collectLocalsInStmt(arm.body.get(), maxLine1, sema, out);
            }
        }
        collectLocalsInStmt(ms->defaultArm.get(), maxLine1, sema, out);
    } else if (auto* ds = dynamic_cast<const iyal::DeferStmt*>(stmt)) {
        collectLocalsInStmt(ds->action.get(), maxLine1, sema, out);
    }
}

EnclosingScopeInfo findEnclosingScope(const iyal::Program* prog, uint32_t line1,
                                      const iyal::SemanticAnalyzer* sema) {
    EnclosingScopeInfo info;
    if (!prog) return info;

    auto addFuncParamsAndLocals = [&](const std::vector<iyal::Param>& params,
                                      const iyal::BlockStmt* body) {
        for (const auto& p : params) {
            iyal::TypePtr pt = (sema && p.type) ? sema->lookupTypeNode(p.type.get()) : nullptr;
            info.locals.push_back({p.name, pt, resolveTypeStr(pt, p.type.get()),
                                   p.loc, true, false, false});
        }
        collectLocalsInStmt(body, line1, sema, info.locals);
    };

    const iyal::Stmt* bestDecl = nullptr;
    for (const auto& d : prog->declarations) {
        if (d->loc.line > 0 && d->loc.line <= line1) bestDecl = d.get();
    }
    if (!bestDecl) return info;

    if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(bestDecl)) {
        addFuncParamsAndLocals(fn->params, fn->body.get());
    } else if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(bestDecl)) {
        info.selfTypeName = cls->name;
        uint32_t bestSubLine = 0;
        const iyal::FuncDecl* bestMethod = nullptr;
        const iyal::ConstructorDecl* bestCtor = nullptr;
        bool inDtor = false;
        for (const auto& c : cls->constructors) {
            if (c.loc.line > 0 && c.loc.line <= line1 && c.loc.line >= bestSubLine) {
                bestSubLine = c.loc.line; bestCtor = &c; bestMethod = nullptr; inDtor = false;
            }
        }
        for (const auto& m : cls->methods) {
            if (m->loc.line > 0 && m->loc.line <= line1 && m->loc.line >= bestSubLine) {
                bestSubLine = m->loc.line; bestMethod = m.get(); bestCtor = nullptr; inDtor = false;
            }
        }
        if (cls->destructorLoc.line > 0 && cls->destructorLoc.line <= line1 && cls->destructorLoc.line >= bestSubLine) {
            bestMethod = nullptr; bestCtor = nullptr; inDtor = true;
        }
        if (bestMethod) addFuncParamsAndLocals(bestMethod->params, bestMethod->body.get());
        else if (bestCtor) addFuncParamsAndLocals(bestCtor->params, bestCtor->body.get());
        else if (inDtor) collectLocalsInStmt(cls->destructor.get(), line1, sema, info.locals);
    } else if (auto* extb = dynamic_cast<const iyal::ExtBlockDecl*>(bestDecl)) {
        info.selfTypeName = extb->targetName;
        const iyal::FuncDecl* bestMethod = nullptr;
        for (const auto& m : extb->methods) {
            if (m->loc.line > 0 && m->loc.line <= line1) bestMethod = m.get();
        }
        if (bestMethod) addFuncParamsAndLocals(bestMethod->params, bestMethod->body.get());
    }
    return info;
}

std::string formatFuncHeaderDecl(const iyal::FuncDecl* fn) {
    if (!fn) return "";
    std::ostringstream oss;
    if (fn->isInline) oss << "@inline ";
    if (fn->isNoInline) oss << "@noinline ";
    if (fn->isExportC) oss << "@export_c ";
    if (!fn->isPublic) oss << "thani ";
    if (fn->isConst) oss << "maradha ";
    oss << "seyal " << fn->name;
    if (!fn->typeParams.empty()) {
        oss << "<";
        for (size_t i = 0; i < fn->typeParams.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << fn->typeParams[i];
        }
        oss << ">";
    }
    oss << "(";
    for (size_t i = 0; i < fn->params.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << fn->params[i].name << " : " << typeNodeToDisplay(fn->params[i].type.get());
    }
    oss << ") : " << typeNodeToDisplay(fn->returnType.get());
    return oss.str();
}

std::string formatStructOrClassPreview(const iyal::Stmt* decl) {
    std::ostringstream oss;
    if (auto* st = dynamic_cast<const iyal::StructDecl*>(decl)) {
        if (st->isPacked) oss << "@packed\n";
        oss << "vagai " << st->name << " kattamaippu {";
        size_t limit = std::min<size_t>(st->fields.size(), 8);
        for (size_t i = 0; i < limit; ++i) {
            oss << "\n    " << st->fields[i].name << " : " << typeNodeToDisplay(st->fields[i].type.get()) << ";";
        }
        if (st->fields.size() > limit) oss << "\n    // ... +" << (st->fields.size() - limit) << " fields";
        oss << "\n}";
    } else if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(decl)) {
        oss << "vagai " << cls->name << " vaguppu {";
        size_t fl = std::min<size_t>(cls->fields.size(), 5);
        for (size_t i = 0; i < fl; ++i) {
            oss << "\n    " << (cls->fields[i].isPublic ? "pothu " : "thani ")
                << cls->fields[i].name << " : " << typeNodeToDisplay(cls->fields[i].type.get()) << ";";
        }
        size_t ml = std::min<size_t>(cls->methods.size(), 5);
        for (size_t i = 0; i < ml; ++i) {
            oss << "\n    " << formatFuncHeaderDecl(cls->methods[i].get()) << ";";
        }
        if (cls->fields.size() > fl || cls->methods.size() > ml) oss << "\n    // ...";
        oss << "\n}";
    } else if (auto* en = dynamic_cast<const iyal::EnumDecl*>(decl)) {
        oss << "vagai " << en->name << " pattiyal {";
        size_t limit = std::min<size_t>(en->variants.size(), 10);
        for (size_t i = 0; i < limit; ++i) {
            oss << "\n    " << en->variants[i].name;
            if (en->variants[i].payloadType) {
                oss << "(" << typeNodeToDisplay(en->variants[i].payloadType.get()) << ")";
            }
            if (i + 1 < en->variants.size()) oss << ",";
        }
        if (en->variants.size() > limit) oss << "\n    // ...";
        oss << "\n}";
    } else if (auto* ifc = dynamic_cast<const iyal::InterfaceDecl*>(decl)) {
        oss << "vagai " << ifc->name << " oppu {";
        size_t ml = std::min<size_t>(ifc->methods.size(), 6);
        for (size_t i = 0; i < ml; ++i) {
            oss << "\n    " << formatFuncHeaderDecl(ifc->methods[i].get()) << ";";
        }
        oss << "\n}";
    } else if (auto* ta = dynamic_cast<const iyal::TypeAliasDecl*>(decl)) {
        oss << "vagai " << ta->name << " = " << typeNodeToDisplay(ta->targetType.get()) << ";";
    }
    return oss.str();
}

std::string formatFileLocationFooter(const std::string& declFile, uint32_t declLine, const std::string& openPath) {
    if (declFile.empty() || declFile == "<input>") return "";
    std::error_code ec;
    bool sameFile = (!openPath.empty() &&
                     (declFile == openPath || fs::equivalent(fs::path(declFile), fs::path(openPath), ec)));
    if (sameFile) return "";
    return "Defined in `" + fs::path(declFile).filename().string() + ":" + std::to_string(declLine) + "`";
}

iyal::TypePtr resolveReceiverChain(const std::vector<std::string>& chain,
                                   const DocState& doc,
                                   const EnclosingScopeInfo& scope,
                                   const iyal::ModuleCache& modCache) {
    if (chain.empty()) return nullptr;
    iyal::TypePtr cur;
    const std::string& head = chain[0];
    if (head == "suya" && !scope.selfTypeName.empty() && doc.sema) {
        cur = doc.sema->lookupType(scope.selfTypeName);
    }
    if (!cur) {
        for (auto it = scope.locals.rbegin(); it != scope.locals.rend(); ++it) {
            if (it->name == head && it->type) { cur = it->type; break; }
        }
    }
    if (!cur) {
        if (auto symIt = doc.symbols.find(head); symIt != doc.symbols.end() && symIt->second.type) {
            cur = symIt->second.type;
        }
    }
    if (!cur && doc.sema) {
        cur = doc.sema->lookupType(head);
        if (!cur) cur = doc.sema->lookupValueType(head);
    }

    for (size_t i = 1; i < chain.size() && cur; ++i) {
        while (cur && cur->kind == iyal::TypeKind::POINTER) cur = cur->elementType;
        if (!cur) break;
        const std::string& seg = chain[i];
        iyal::TypePtr next;
        if (cur->kind == iyal::TypeKind::MODULE && doc.sema) {
            for (const auto& kv : doc.sema->getModuleMembers(cur.get())) {
                if (kv.first == seg) { next = kv.second.type; break; }
            }
        } else if (cur->kind == iyal::TypeKind::SORGAL) {
            if (seg == "alavu") next = iyal::types::makePrim(iyal::TypeKind::UALAVU);
            else if (seg == "ptr") next = iyal::types::pointer(iyal::types::makePrim(iyal::TypeKind::EZHUTHU));
        } else if (cur->kind == iyal::TypeKind::ARRAY || cur->kind == iyal::TypeKind::SLICE) {
            if (seg == "alavu") next = iyal::types::makePrim(iyal::TypeKind::UALAVU);
        }
        if (!next) {
            for (const auto& f : cur->fields) {
                if (f.name == seg) { next = f.type; break; }
            }
        }
        if (!next) {
            if (auto mIt = cur->methods.find(seg); mIt != cur->methods.end() && mIt->second.funcType) {
                next = mIt->second.funcType->returnType ? mIt->second.funcType->returnType : mIt->second.funcType;
            }
        }
        cur = next;
    }
    if (cur && cur->kind == iyal::TypeKind::POINTER) cur = cur->elementType;
    (void)modCache;
    return cur;
}

std::string buildRichDeclHover(const std::string& symName,
                               const iyal::TypePtr& symType,
                               const iyal::SourceLocation& symLoc,
                               const DocState& doc,
                               iyal::ModuleCache& modCache) {
    std::string baseSig = symName + " : " + (symType ? symType->toString() : "?");
    std::string codeBody = baseSig;
    const iyal::Program* srcProg = findAstProgramForFile(symLoc.filename, doc, modCache);
    if (srcProg && symLoc.line > 0) {
        for (const auto& d : srcProg->declarations) {
            if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(d.get());
                fn && fn->name == symName && fn->loc.line == symLoc.line) {
                std::string rich = formatFuncHeaderDecl(fn);
                if (!rich.empty()) codeBody += "\n" + rich;
                break;
            }
            if (auto* ext = dynamic_cast<const iyal::ExternDecl*>(d.get());
                ext && ext->name == symName && ext->loc.line == symLoc.line) {
                codeBody += "\n" + formatExternSignature(ext->name, ext);
                break;
            }
            if (auto* st = dynamic_cast<const iyal::StructDecl*>(d.get());
                st && st->name == symName && st->loc.line == symLoc.line) {
                codeBody += "\n" + formatStructOrClassPreview(st);
                break;
            }
            if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(d.get());
                cls && cls->name == symName && cls->loc.line == symLoc.line) {
                codeBody += "\n" + formatStructOrClassPreview(cls);
                break;
            }
            if (auto* en = dynamic_cast<const iyal::EnumDecl*>(d.get());
                en && en->name == symName && en->loc.line == symLoc.line) {
                codeBody += "\n" + formatStructOrClassPreview(en);
                break;
            }
            if (auto* ifc = dynamic_cast<const iyal::InterfaceDecl*>(d.get());
                ifc && ifc->name == symName && ifc->loc.line == symLoc.line) {
                codeBody += "\n" + formatStructOrClassPreview(ifc);
                break;
            }
            if (auto* ta = dynamic_cast<const iyal::TypeAliasDecl*>(d.get());
                ta && ta->name == symName && ta->loc.line == symLoc.line) {
                codeBody += "\n" + formatStructOrClassPreview(ta);
                break;
            }
        }
    }

    std::string out = "```iyal\n" + codeBody + "\n```";
    std::string srcText = getSourceTextForFile(symLoc.filename, doc.path, doc.text, modCache);
    std::string docComment = extractLeadingDocComment(srcText, symLoc.line);
    if (!docComment.empty()) out += "\n\n" + docComment;
    std::string locFooter = formatFileLocationFooter(symLoc.filename, symLoc.line, doc.path);
    if (!locFooter.empty()) out += "\n\n" + locFooter;
    return out;
}

const char* typeKindLabel(iyal::TypeKind k) {
    switch (k) {
        case iyal::TypeKind::STRUCT: return "kattamaippu";
        case iyal::TypeKind::CLASS: return "vaguppu";
        case iyal::TypeKind::INTERFACE: return "oppu";
        case iyal::TypeKind::ENUM: return "pattiyal";
        default: return "type";
    }
}

void findMemberDefInAst(const iyal::Program* prog, const std::string& ownerName,
                        const std::string& memberName, bool wantMethod,
                        iyal::SourceLocation& outLoc) {
    if (!prog) return;
    for (const auto& d : prog->declarations) {
        if (auto* st = dynamic_cast<const iyal::StructDecl*>(d.get()); st && st->name == ownerName) {
            for (const auto& f : st->fields) {
                if (f.name == memberName) { outLoc = f.loc; return; }
            }
        } else if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(d.get()); cls && cls->name == ownerName) {
            if (!wantMethod) {
                for (const auto& f : cls->fields) {
                    if (f.name == memberName) { outLoc = f.loc; return; }
                }
            }
            for (const auto& m : cls->methods) {
                if (m->name == memberName) { outLoc = m->loc; return; }
            }
        } else if (auto* en = dynamic_cast<const iyal::EnumDecl*>(d.get()); en && en->name == ownerName) {
            for (const auto& v : en->variants) {
                if (v.name == memberName) { outLoc = v.loc; return; }
            }
        } else if (auto* ifc = dynamic_cast<const iyal::InterfaceDecl*>(d.get()); ifc && ifc->name == ownerName) {
            for (const auto& m : ifc->methods) {
                if (m->name == memberName) { outLoc = m->loc; return; }
            }
        } else if (auto* extb = dynamic_cast<const iyal::ExtBlockDecl*>(d.get()); extb && extb->targetName == ownerName) {
            for (const auto& m : extb->methods) {
                if (m->name == memberName) { outLoc = m->loc; return; }
            }
        }
    }
}

std::string lspRangeJson(uint32_t line1, uint32_t col1, uint32_t len) {
    uint32_t l0 = line1 > 0 ? line1 - 1 : 0;
    uint32_t c0 = col1 > 0 ? col1 - 1 : 0;
    return "{\"start\":{\"line\":" + std::to_string(l0) +
           ",\"character\":" + std::to_string(c0) +
           "},\"end\":{\"line\":" + std::to_string(l0) +
           ",\"character\":" + std::to_string(c0 + std::max<uint32_t>(1, len)) + "}}";
}

bool resolveMemberAccess(const DocState& doc, const std::string& docUri,
                         const std::vector<std::string>& chain, const std::string& member,
                         const EnclosingScopeInfo& scope,
                         iyal::ModuleCache& modCache,
                         std::string& outHoverMd, std::string& outDefLocJson) {
    outHoverMd.clear();
    outDefLocJson.clear();
    if (chain.empty() || member.empty()) return false;
    iyal::TypePtr baseTy = resolveReceiverChain(chain, doc, scope, modCache);
    if (!baseTy) return false;

    auto findMemberLocAcrossAst = [&](const std::string& owner, bool isMethod) -> iyal::SourceLocation {
        iyal::SourceLocation loc;
        findMemberDefInAst(doc.program.get(), owner, member, isMethod, loc);
        if (loc.line > 0) return loc;
        for (const auto& kv : modCache.parsedModules) {
            findMemberDefInAst(kv.second.get(), owner, member, isMethod, loc);
            if (loc.line > 0) return loc;
        }
        return loc;
    };

    auto makeDefJson = [&](const iyal::SourceLocation& loc) -> std::string {
        if (loc.line == 0) return "";
        std::string targetUri = (loc.filename == "<input>" || loc.filename.empty())
                                    ? docUri
                                    : pathToUri(loc.filename);
        return "{\"uri\":\"" + jsonEscape(targetUri) +
               "\",\"range\":" + lspRangeJson(loc.line, loc.column, member.size()) + "}";
    };

    if (baseTy->kind == iyal::TypeKind::MODULE && doc.sema) {
        for (const auto& kv : doc.sema->getModuleMembers(baseTy.get())) {
            if (kv.first == member) {
                outHoverMd = buildRichDeclHover(kv.first, kv.second.type, kv.second.loc, doc, modCache);
                outDefLocJson = makeDefJson(kv.second.loc);
                return true;
            }
        }
    }

    if (baseTy->kind == iyal::TypeKind::SORGAL) {
        if (member == "alavu") {
            outHoverMd = "```iyal\nsorgal.alavu : u_alavu\n```\n\nByte length of UTF-8 `sorgal` string.";
            return true;
        }
        if (member == "ptr") {
            outHoverMd = "```iyal\nsorgal.ptr : *ezhuthu\n```\n\nPointer to underlying UTF-8 byte buffer.";
            return true;
        }
    } else if ((baseTy->kind == iyal::TypeKind::ARRAY || baseTy->kind == iyal::TypeKind::SLICE) && member == "alavu") {
        std::string kindNote = (baseTy->kind == iyal::TypeKind::ARRAY)
                                   ? ("Fixed element count (`" + std::to_string(baseTy->arraySize) + "`)")
                                   : "Slice length (`u_alavu`)";
        outHoverMd = "```iyal\n" + baseTy->toString() + ".alavu : u_alavu\n```\n\n" + kindNote;
        return true;
    }

    for (const auto& f : baseTy->fields) {
        if (f.name == member) {
            std::string ft = f.type ? f.type->toString() : "?";
            outHoverMd = "```iyal\n" + baseTy->name + "." + member + " : " + ft + "\n```\n\nField on `" +
                         std::string(typeKindLabel(baseTy->kind)) + " " + baseTy->name + "`";
            iyal::SourceLocation loc = findMemberLocAcrossAst(baseTy->name, false);
            if (loc.line > 0) {
                std::string docStr = extractLeadingDocComment(
                    getSourceTextForFile(loc.filename, doc.path, doc.text, modCache), loc.line);
                if (!docStr.empty()) outHoverMd += "\n\n" + docStr;
                std::string foot = formatFileLocationFooter(loc.filename, loc.line, doc.path);
                if (!foot.empty()) outHoverMd += "\n\n" + foot;
                outDefLocJson = makeDefJson(loc);
            }
            return true;
        }
    }

    if (auto mIt = baseTy->methods.find(member); mIt != baseTy->methods.end()) {
        std::string mt = mIt->second.funcType ? mIt->second.funcType->toString() : "?";
        std::string codeBlock = baseTy->name + "." + member + " : " + mt;
        iyal::SourceLocation loc = findMemberLocAcrossAst(baseTy->name, true);
        if (loc.line > 0) {
            if (const iyal::Program* mp = findAstProgramForFile(loc.filename, doc, modCache)) {
                for (const auto& d : mp->declarations) {
                    if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(d.get()); cls && cls->name == baseTy->name) {
                        for (const auto& m : cls->methods) {
                            if (m->name == member) { codeBlock += "\n" + formatFuncHeaderDecl(m.get()); break; }
                        }
                    } else if (auto* extb = dynamic_cast<const iyal::ExtBlockDecl*>(d.get()); extb && extb->targetName == baseTy->name) {
                        for (const auto& m : extb->methods) {
                            if (m->name == member) { codeBlock += "\n" + formatFuncHeaderDecl(m.get()); break; }
                        }
                    } else if (auto* ifc = dynamic_cast<const iyal::InterfaceDecl*>(d.get()); ifc && ifc->name == baseTy->name) {
                        for (const auto& m : ifc->methods) {
                            if (m->name == member) { codeBlock += "\n" + formatFuncHeaderDecl(m.get()); break; }
                        }
                    }
                }
            }
        }
        outHoverMd = "```iyal\n" + codeBlock + "\n```\n\nMethod on `" +
                     std::string(typeKindLabel(baseTy->kind)) + " " + baseTy->name + "`";
        if (loc.line > 0) {
            std::string docStr = extractLeadingDocComment(
                getSourceTextForFile(loc.filename, doc.path, doc.text, modCache), loc.line);
            if (!docStr.empty()) outHoverMd += "\n\n" + docStr;
            std::string foot = formatFileLocationFooter(loc.filename, loc.line, doc.path);
            if (!foot.empty()) outHoverMd += "\n\n" + foot;
            outDefLocJson = makeDefJson(loc);
        }
        return true;
    }

    if (auto evIt = baseTy->enumVariants.find(member); evIt != baseTy->enumVariants.end()) {
        std::string payloadStr;
        if (auto pIt = baseTy->enumPayloads.find(member); pIt != baseTy->enumPayloads.end() && pIt->second) {
            payloadStr = "(" + pIt->second->toString() + ")";
        }
        outHoverMd = "```iyal\n" + baseTy->name + "." + member + payloadStr + "\n```\n\nEnum variant of `pattiyal " +
                     baseTy->name + "` (tag = `" + std::to_string(evIt->second) + "`)";
        iyal::SourceLocation loc = findMemberLocAcrossAst(baseTy->name, false);
        if (loc.line > 0) {
            std::string foot = formatFileLocationFooter(loc.filename, loc.line, doc.path);
            if (!foot.empty()) outHoverMd += "\n\n" + foot;
            outDefLocJson = makeDefJson(loc);
        }
        return true;
    }
    return false;
}

bool findCallContextAt(const std::string& text, int line0, int char0,
                       std::string& outCallee, std::vector<std::string>& outReceiverChain, int& outArgIndex) {
    outCallee.clear();
    outReceiverChain.clear();
    outArgIndex = 0;

    int curLine = 0;
    size_t idx = 0;
    while (idx < text.size() && curLine < line0) {
        if (text[idx] == '\n') ++curLine;
        ++idx;
    }
    size_t cursor = std::min(text.size(), idx + static_cast<size_t>(std::max(0, char0)));
    if (cursor == 0) return false;

    int parenDepth = 0;
    int bracketDepth = 0;
    int braceDepth = 0;
    size_t openParenPos = std::string::npos;
    for (size_t i = cursor; i > 0; --i) {
        char c = text[i - 1];
        if (c == '"') {
            --i;
            while (i > 0) {
                if (text[i - 1] == '"' && (i < 2 || text[i - 2] != '\\')) break;
                --i;
            }
            continue;
        }
        if (c == ')') ++parenDepth;
        else if (c == ']') ++bracketDepth;
        else if (c == '}') ++braceDepth;
        else if (c == '[') {
            if (bracketDepth > 0) --bracketDepth;
        } else if (c == '{') {
            if (braceDepth > 0) --braceDepth;
        } else if (c == ',') {
            if (parenDepth == 0 && bracketDepth == 0 && braceDepth == 0) ++outArgIndex;
        } else if (c == '(') {
            if (parenDepth == 0 && bracketDepth == 0 && braceDepth == 0) {
                openParenPos = i - 1;
                break;
            }
            if (parenDepth > 0) --parenDepth;
        }
    }
    if (openParenPos == std::string::npos) return false;

    auto isIdent = [](char ch) {
        return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_';
    };
    size_t pos = openParenPos;
    while (pos > 0 && std::isspace(static_cast<unsigned char>(text[pos - 1]))) --pos;
    bool hasBang = false;
    if (pos > 0 && text[pos - 1] == '!') {
        hasBang = true;
        --pos;
    }
    size_t calleeEnd = pos;
    while (pos > 0 && isIdent(text[pos - 1])) --pos;
    if (pos == calleeEnd) return false;
    outCallee = text.substr(pos, calleeEnd - pos);
    if (hasBang) outCallee.push_back('!');

    while (!hasBang && pos > 0) {
        size_t tmp = pos;
        while (tmp > 0 && std::isspace(static_cast<unsigned char>(text[tmp - 1]))) --tmp;
        if (tmp == 0 || text[tmp - 1] != '.') break;
        --tmp;
        while (tmp > 0 && std::isspace(static_cast<unsigned char>(text[tmp - 1]))) --tmp;
        size_t recvEnd = tmp;
        while (tmp > 0 && isIdent(text[tmp - 1])) --tmp;
        if (tmp == recvEnd) break;
        outReceiverChain.push_back(text.substr(tmp, recvEnd - tmp));
        pos = tmp;
    }
    std::reverse(outReceiverChain.begin(), outReceiverChain.end());
    return true;
}

std::string formatTypeSignatureHelp(const std::string& fnName,
                                    const iyal::TypePtr& fnTy,
                                    std::vector<std::string>& outParamLabels) {
    outParamLabels.clear();
    if (!fnTy || fnTy->kind != iyal::TypeKind::FUNCTION) return "";
    std::ostringstream oss;
    oss << fnName << "(";
    for (size_t i = 0; i < fnTy->paramTypes.size(); ++i) {
        if (i > 0) oss << ", ";
        std::string pName = (i < fnTy->paramNames.size() && !fnTy->paramNames[i].empty())
                                ? fnTy->paramNames[i]
                                : ("arg" + std::to_string(i));
        std::string pTy = fnTy->paramTypes[i] ? fnTy->paramTypes[i]->toString() : "?";
        std::string pStr = pName + " : " + pTy;
        outParamLabels.push_back(pStr);
        oss << pStr;
    }
    if (fnTy->isVariadic) {
        if (!fnTy->paramTypes.empty()) oss << ", ";
        oss << "...";
        outParamLabels.push_back("...");
    }
    oss << ") : " << (fnTy->returnType ? fnTy->returnType->toString() : "inmai");
    return oss.str();
}

bool sameFilePath(const std::string& a, const std::string& b) {
    if (a == b) return true;
    if (a.empty() || b.empty()) return false;
    std::error_code ec;
    if (fs::equivalent(fs::path(a), fs::path(b), ec)) return true;
    return fs::path(a).lexically_normal().generic_string() == fs::path(b).lexically_normal().generic_string();
}

bool isValidIdentName(const std::string& name) {
    if (name.empty()) return false;
    iyal::Lexer lex(name, "<ident>");
    auto toks = lex.tokenizeAll();
    return toks.size() == 2 && toks[0].kind == iyal::TokenKind::IDENT &&
           toks[0].lexeme == name && toks[1].kind == iyal::TokenKind::END_OF_FILE;
}

iyal::SourceLocation findIdentTokenLoc(const std::vector<iyal::Token>& tokens,
                                         const std::string& name,
                                         uint32_t minLine,
                                         uint32_t minCol = 1,
                                         uint32_t maxLine = 0xFFFFFFFFu,
                                         bool skipMemberOrType = false) {
    for (size_t i = 0; i < tokens.size(); ++i) {
        const auto& t = tokens[i];
        if (t.loc.line < minLine) continue;
        if (t.loc.line > maxLine) break;
        if (t.loc.line == minLine && t.loc.column < minCol) continue;
        if (t.kind == iyal::TokenKind::IDENT && t.lexeme == name) {
            if (skipMemberOrType && i > 0) {
                iyal::TokenKind prev = tokens[i - 1].kind;
                if (prev == iyal::TokenKind::DOT || prev == iyal::TokenKind::COLON) continue;
            }
            return t.loc;
        }
    }
    return {};
}

void findEnclosingDeclSpan(const iyal::Program* prog, uint32_t line1,
                           uint32_t& outStartLine, uint32_t& outEndLine) {
    outStartLine = 1;
    outEndLine = 0xFFFFFFFFu;
    if (!prog) return;
    int bestIdx = -1;
    for (size_t i = 0; i < prog->declarations.size(); ++i) {
        uint32_t dl = prog->declarations[i]->loc.line;
        if (dl > 0 && dl <= line1) bestIdx = static_cast<int>(i);
    }
    if (bestIdx < 0) return;
    const iyal::Stmt* bestDecl = prog->declarations[static_cast<size_t>(bestIdx)].get();
    outStartLine = bestDecl->loc.line;
    for (size_t i = static_cast<size_t>(bestIdx) + 1; i < prog->declarations.size(); ++i) {
        uint32_t nl = prog->declarations[i]->loc.line;
        if (nl > outStartLine) {
            outEndLine = nl - 1;
            break;
        }
    }

    auto narrowToMemberList = [&](const std::vector<uint32_t>& starts) {
        std::vector<uint32_t> sorted = starts;
        std::sort(sorted.begin(), sorted.end());
        uint32_t chosenStart = outStartLine;
        uint32_t chosenEnd = outEndLine;
        for (size_t i = 0; i < sorted.size(); ++i) {
            if (sorted[i] > 0 && sorted[i] <= line1) {
                chosenStart = sorted[i];
                chosenEnd = (i + 1 < sorted.size()) ? (sorted[i + 1] - 1) : outEndLine;
            }
        }
        outStartLine = chosenStart;
        outEndLine = chosenEnd;
    };

    if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(bestDecl)) {
        std::vector<uint32_t> starts;
        for (const auto& c : cls->constructors) starts.push_back(c.loc.line);
        for (const auto& m : cls->methods) starts.push_back(m->loc.line);
        if (cls->destructorLoc.line > 0) starts.push_back(cls->destructorLoc.line);
        narrowToMemberList(starts);
    } else if (auto* extb = dynamic_cast<const iyal::ExtBlockDecl*>(bestDecl)) {
        std::vector<uint32_t> starts;
        for (const auto& m : extb->methods) starts.push_back(m->loc.line);
        narrowToMemberList(starts);
    }
}

enum class SymbolTargetKind { None, Local, Member, TopLevel };

struct ResolvedTarget {
    SymbolTargetKind kind = SymbolTargetKind::None;
    std::string name;
    std::string ownerType;
    std::string declUri;
    std::string declPath;
    iyal::SourceLocation declLoc;
    uint32_t scopeStartLine = 0;
    uint32_t scopeEndLine = 0;
    iyal::SourceLocation cursorTokLoc;
};

iyal::SourceLocation tokenLocAtCursor(const std::vector<iyal::Token>& tokens, int line0, int char0,
                                      const std::string& word) {
    uint32_t targetLine = static_cast<uint32_t>(std::max(0, line0) + 1);
    uint32_t targetCol = static_cast<uint32_t>(std::max(0, char0) + 1);
    for (const auto& t : tokens) {
        if (t.loc.line != targetLine) continue;
        if (t.kind == iyal::TokenKind::IDENT && t.lexeme == word) {
            uint32_t len = static_cast<uint32_t>(std::max<size_t>(1, t.lexeme.size()));
            if (targetCol >= t.loc.column && targetCol <= t.loc.column + len) {
                return t.loc;
            }
        }
    }
    return {};
}

ResolvedTarget resolveTargetAtCursor(const DocState& doc, const std::string& docUri,
                                     int line0, int char0,
                                     iyal::ModuleCache& modCache,
                                     const fs::path& exeDir) {
    ResolvedTarget out;
    CursorToken ctok = tokenAtPosition(doc.text, line0, char0);
    if (ctok.word.empty() || ctok.hasBang || ctok.hasAt || !isValidIdentName(ctok.word)) {
        return out;
    }

    iyal::Lexer docLex(doc.text, doc.path.empty() ? "<input>" : doc.path);
    auto docTokens = docLex.tokenizeAll();
    iyal::SourceLocation curTokLoc = tokenLocAtCursor(docTokens, line0, char0, ctok.word);
    if (curTokLoc.line == 0) return out;

    const std::string& word = ctok.word;
    uint32_t line1 = static_cast<uint32_t>(line0 + 1);
    EnclosingScopeInfo scope = findEnclosingScope(doc.program.get(), line1, doc.sema.get());

    auto makeUriAndPath = [&](const iyal::SourceLocation& loc, std::string& outUri, std::string& outPath) {
        if (loc.filename.empty() || loc.filename == "<input>") {
            outUri = docUri;
            outPath = doc.path;
        } else {
            outUri = pathToUri(loc.filename);
            outPath = loc.filename;
        }
    };

    auto snapLocToIdent = [&](const std::string& filePath, iyal::SourceLocation rawLoc) -> iyal::SourceLocation {
        if (rawLoc.line == 0) return rawLoc;
        std::string txt = getSourceTextForFile(filePath, doc.path, doc.text, modCache);
        if (txt.empty()) return rawLoc;
        iyal::Lexer l(txt, filePath);
        auto toks = l.tokenizeAll();
        iyal::SourceLocation found = findIdentTokenLoc(toks, word, rawLoc.line);
        return found.line > 0 ? found : rawLoc;
    };

    // 1. Dot-member access (`obj.member`, `suya.field`, `Enum.Variant`, `Mod.sym`)
    {
        std::vector<std::string> chain;
        std::string tail;
        if (extractMemberChainAt(doc.text, line0, char0, chain, tail, false) && !tail.empty()) {
            iyal::TypePtr baseTy = resolveReceiverChain(chain, doc, scope, modCache);
            if (baseTy) {
                if (baseTy->kind == iyal::TypeKind::MODULE && doc.sema) {
                    for (const auto& kv : doc.sema->getModuleMembers(baseTy.get())) {
                        if (kv.first == tail && kv.second.loc.line > 0) {
                            out.kind = SymbolTargetKind::TopLevel;
                            out.name = tail;
                            makeUriAndPath(kv.second.loc, out.declUri, out.declPath);
                            out.declLoc = snapLocToIdent(out.declPath, kv.second.loc);
                            out.cursorTokLoc = curTokLoc;
                            return out;
                        }
                    }
                    return out;
                }
                if (!baseTy->name.empty()) {
                    bool isMethod = baseTy->methods.count(tail) > 0;
                    iyal::SourceLocation mloc;
                    findMemberDefInAst(doc.program.get(), baseTy->name, tail, isMethod, mloc);
                    if (mloc.line == 0) {
                        for (const auto& kv : modCache.parsedModules) {
                            findMemberDefInAst(kv.second.get(), baseTy->name, tail, isMethod, mloc);
                            if (mloc.line > 0) break;
                        }
                    }
                    if (mloc.line > 0) {
                        out.kind = SymbolTargetKind::Member;
                        out.name = tail;
                        out.ownerType = baseTy->name;
                        makeUriAndPath(mloc, out.declUri, out.declPath);
                        out.declLoc = snapLocToIdent(out.declPath, mloc);
                        out.cursorTokLoc = curTokLoc;
                        return out;
                    }
                }
            }
            return out;
        }
    }

    // 2. Member declaration directly inside StructDecl / ClassDecl / EnumDecl / InterfaceDecl / ExtBlockDecl
    if (doc.program) {
        for (const auto& d : doc.program->declarations) {
            if (auto* st = dynamic_cast<const iyal::StructDecl*>(d.get())) {
                for (const auto& f : st->fields) {
                    if (f.loc.line == line1 && f.name == word) {
                        out.kind = SymbolTargetKind::Member;
                        out.name = word;
                        out.ownerType = st->name;
                        out.declUri = docUri;
                        out.declPath = doc.path;
                        out.declLoc = snapLocToIdent(doc.path, f.loc);
                        out.cursorTokLoc = curTokLoc;
                        return out;
                    }
                }
            } else if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(d.get())) {
                for (const auto& f : cls->fields) {
                    if (f.loc.line == line1 && f.name == word) {
                        out.kind = SymbolTargetKind::Member;
                        out.name = word;
                        out.ownerType = cls->name;
                        out.declUri = docUri;
                        out.declPath = doc.path;
                        out.declLoc = snapLocToIdent(doc.path, f.loc);
                        out.cursorTokLoc = curTokLoc;
                        return out;
                    }
                }
                for (const auto& m : cls->methods) {
                    if (m->loc.line == line1 && m->name == word) {
                        out.kind = SymbolTargetKind::Member;
                        out.name = word;
                        out.ownerType = cls->name;
                        out.declUri = docUri;
                        out.declPath = doc.path;
                        out.declLoc = snapLocToIdent(doc.path, m->loc);
                        out.cursorTokLoc = curTokLoc;
                        return out;
                    }
                }
            } else if (auto* en = dynamic_cast<const iyal::EnumDecl*>(d.get())) {
                for (const auto& v : en->variants) {
                    if (v.loc.line == line1 && v.name == word) {
                        out.kind = SymbolTargetKind::Member;
                        out.name = word;
                        out.ownerType = en->name;
                        out.declUri = docUri;
                        out.declPath = doc.path;
                        out.declLoc = snapLocToIdent(doc.path, v.loc);
                        out.cursorTokLoc = curTokLoc;
                        return out;
                    }
                }
            } else if (auto* ifc = dynamic_cast<const iyal::InterfaceDecl*>(d.get())) {
                for (const auto& m : ifc->methods) {
                    if (m->loc.line == line1 && m->name == word) {
                        out.kind = SymbolTargetKind::Member;
                        out.name = word;
                        out.ownerType = ifc->name;
                        out.declUri = docUri;
                        out.declPath = doc.path;
                        out.declLoc = snapLocToIdent(doc.path, m->loc);
                        out.cursorTokLoc = curTokLoc;
                        return out;
                    }
                }
            } else if (auto* extb = dynamic_cast<const iyal::ExtBlockDecl*>(d.get())) {
                for (const auto& m : extb->methods) {
                    if (m->loc.line == line1 && m->name == word) {
                        out.kind = SymbolTargetKind::Member;
                        out.name = word;
                        out.ownerType = extb->targetName;
                        out.declUri = docUri;
                        out.declPath = doc.path;
                        out.declLoc = snapLocToIdent(doc.path, m->loc);
                        out.cursorTokLoc = curTokLoc;
                        return out;
                    }
                }
            }
        }
    }

    // 3. Local variable / parameter inside enclosing scope
    for (auto lit = scope.locals.rbegin(); lit != scope.locals.rend(); ++lit) {
        if (lit->name == word && lit->loc.line > 0) {
            uint32_t sLine = 1, eLine = 0xFFFFFFFFu;
            findEnclosingDeclSpan(doc.program.get(), line1, sLine, eLine);
            out.kind = SymbolTargetKind::Local;
            out.name = word;
            makeUriAndPath(lit->loc, out.declUri, out.declPath);
            out.declLoc = snapLocToIdent(out.declPath, lit->loc);
            out.scopeStartLine = sLine;
            out.scopeEndLine = eLine;
            out.cursorTokLoc = curTokLoc;
            return out;
        }
    }

    // 4. Import header symbol (`serku mod { sym }`)
    {
        std::string fullLine;
        linePrefixAt(doc.text, line0, char0, &fullLine);
        std::string importAlias;
        std::string importMod = extractImportModFromFullLine(fullLine, &importAlias);
        if (!importMod.empty()) {
            std::unordered_map<std::string, std::string> pkgRoots;
            auto dirs = collectSearchDirs(doc.path, exeDir, pkgRoots);
            std::string modFilePath;
            auto exports = listModuleExports(importMod, dirs, modCache, &modFilePath);
            if (!modFilePath.empty()) {
                for (const auto& ex : exports) {
                    if (ex.name == word && ex.loc.line > 0) {
                        out.kind = SymbolTargetKind::TopLevel;
                        out.name = word;
                        makeUriAndPath(ex.loc, out.declUri, out.declPath);
                        out.declLoc = snapLocToIdent(out.declPath, ex.loc);
                        out.cursorTokLoc = curTokLoc;
                        return out;
                    }
                }
            }
        }
    }

    // 5. Top-level / imported symbol in semantic table
    if (auto symIt = doc.symbols.find(word); symIt != doc.symbols.end() && symIt->second.loc.line > 0) {
        out.kind = SymbolTargetKind::TopLevel;
        out.name = word;
        makeUriAndPath(symIt->second.loc, out.declUri, out.declPath);
        out.declLoc = snapLocToIdent(out.declPath, symIt->second.loc);
        out.cursorTokLoc = curTokLoc;
        return out;
    }

    return out;
}

struct FileOccurrence {
    std::string uri;
    iyal::SourceLocation loc;
};

bool isBuiltinStdPath(const std::string& filePath, const fs::path& exeDir) {
    if (filePath.empty()) return false;
    std::string norm = fs::path(filePath).lexically_normal().generic_string();
    auto hasSubdir = [&](const fs::path& base) {
        if (base.empty()) return false;
        std::string b = (base / "std").lexically_normal().generic_string();
        return norm.rfind(b, 0) == 0;
    };
#ifdef IYAL_BUILTIN_SOURCE_DIR
    if (hasSubdir(fs::path(IYAL_BUILTIN_SOURCE_DIR))) return true;
#endif
    if (!exeDir.empty() && (hasSubdir(exeDir) || hasSubdir(exeDir.parent_path()))) return true;
    return false;
}

std::vector<FileOccurrence> collectReferencesForTarget(
    const ResolvedTarget& target,
    const std::unordered_map<std::string, DocState>& docs,
    iyal::ModuleCache& modCache,
    const fs::path& exeDir,
    bool includeDeclaration,
    bool forRename) {
    std::vector<FileOccurrence> results;
    if (target.kind == SymbolTargetKind::None) return results;

    struct FileEntry {
        std::string uri;
        std::string path;
        std::string text;
        const DocState* docPtr = nullptr;
        const iyal::Program* progPtr = nullptr;
    };
    std::vector<FileEntry> files;

    if (target.kind == SymbolTargetKind::Local) {
        for (const auto& kv : docs) {
            if (kv.first == target.declUri || sameFilePath(kv.second.path, target.declPath)) {
                files.push_back({kv.first, kv.second.path, kv.second.text, &kv.second, kv.second.program.get()});
                break;
            }
        }
    } else {
        for (const auto& kv : docs) {
            files.push_back({kv.first, kv.second.path, kv.second.text, &kv.second, kv.second.program.get()});
        }
        for (const auto& kv : modCache.sourceFiles) {
            if (forRename && isBuiltinStdPath(kv.first, exeDir)) continue;
            bool alreadyOpen = false;
            for (const auto& f : files) {
                if (sameFilePath(f.path, kv.first)) { alreadyOpen = true; break; }
            }
            if (!alreadyOpen) {
                const iyal::Program* mp = nullptr;
                if (auto pit = modCache.parsedModules.find(kv.first); pit != modCache.parsedModules.end()) {
                    mp = pit->second.get();
                }
                files.push_back({pathToUri(kv.first), kv.first, kv.second, nullptr, mp});
            }
        }
    }

    auto isSameLoc = [&](const std::string& uri, const std::string& path, uint32_t line1, uint32_t col1) {
        if (line1 != target.declLoc.line) return false;
        if (target.declLoc.column > 0 && col1 != target.declLoc.column) return false;
        return uri == target.declUri || sameFilePath(path, target.declPath);
    };

    for (const auto& f : files) {
        iyal::Lexer lex(f.text, f.path.empty() ? "<input>" : f.path);
        auto tokens = lex.tokenizeAll();
        bool isDeclFile = (f.uri == target.declUri || sameFilePath(f.path, target.declPath));

        if (target.kind == SymbolTargetKind::TopLevel && !isDeclFile) {
            if (!f.docPtr) continue;
            // Check whether this open doc actually knows about target.declLoc (via import or module member)
            bool fileKnowsTarget = false;
            if (auto symIt = f.docPtr->symbols.find(target.name); symIt != f.docPtr->symbols.end()) {
                if (symIt->second.loc.line == target.declLoc.line &&
                    sameFilePath(symIt->second.loc.filename, target.declPath)) {
                    fileKnowsTarget = true;
                }
            }
            if (!fileKnowsTarget && f.docPtr->sema) {
                for (const auto& sym : f.docPtr->symbols) {
                    if (sym.second.type && sym.second.type->kind == iyal::TypeKind::MODULE) {
                        for (const auto& kv : f.docPtr->sema->getModuleMembers(sym.second.type.get())) {
                            if (kv.first == target.name && kv.second.loc.line == target.declLoc.line &&
                                sameFilePath(kv.second.loc.filename, target.declPath)) {
                                fileKnowsTarget = true;
                                break;
                            }
                        }
                    }
                    if (fileKnowsTarget) break;
                }
            }
            if (!fileKnowsTarget) continue;
        }

        for (size_t i = 0; i < tokens.size(); ++i) {
            const auto& t = tokens[i];
            if (t.kind != iyal::TokenKind::IDENT || t.lexeme != target.name) continue;
            if (i + 1 < tokens.size() && tokens[i + 1].kind == iyal::TokenKind::BANG) continue;

            bool isDotRhs = (i > 0 && tokens[i - 1].kind == iyal::TokenKind::DOT);
            bool atDecl = isSameLoc(f.uri, f.path, t.loc.line, t.loc.column);
            if (atDecl && !includeDeclaration && !forRename) continue;

            if (target.kind == SymbolTargetKind::Local) {
                if (t.loc.line < target.scopeStartLine || t.loc.line > target.scopeEndLine) continue;
                if (isDotRhs) continue;
                // Avoid struct field init `Point { x: 1 }` when renaming local `x`
                if (i > 0 && (tokens[i - 1].kind == iyal::TokenKind::LBRACE || tokens[i - 1].kind == iyal::TokenKind::COMMA) &&
                    i + 1 < tokens.size() && tokens[i + 1].kind == iyal::TokenKind::COLON) {
                    int braceBal = 0;
                    bool isDestructureBrace = false;
                    for (size_t k = i; k > 0; --k) {
                        if (tokens[k - 1].kind == iyal::TokenKind::RBRACE) ++braceBal;
                        else if (tokens[k - 1].kind == iyal::TokenKind::LBRACE) {
                            if (braceBal == 0) {
                                isDestructureBrace = (k >= 2 && tokens[k - 2].kind == iyal::TokenKind::KW_EDU);
                                break;
                            }
                            --braceBal;
                        }
                    }
                    if (!isDestructureBrace) continue;
                }
                if (f.docPtr) {
                    EnclosingScopeInfo sc = findEnclosingScope(f.progPtr, t.loc.line, f.docPtr->sema.get());
                    uint32_t boundLine = 0;
                    for (auto lit = sc.locals.rbegin(); lit != sc.locals.rend(); ++lit) {
                        if (lit->name == target.name) {
                            iyal::SourceLocation bLoc = findIdentTokenLoc(tokens, target.name, lit->loc.line);
                            boundLine = bLoc.line > 0 ? bLoc.line : lit->loc.line;
                            break;
                        }
                    }
                    if (boundLine > 0 && boundLine != target.declLoc.line) continue;
                }
                results.push_back({f.uri, t.loc});
            } else if (target.kind == SymbolTargetKind::Member) {
                if (atDecl) {
                    results.push_back({f.uri, t.loc});
                    continue;
                }
                if (isDotRhs && f.docPtr) {
                    int line0 = static_cast<int>(t.loc.line) - 1;
                    int char0 = static_cast<int>(t.loc.column) - 1;
                    std::vector<std::string> chain;
                    std::string tail;
                    if (extractMemberChainAt(f.text, line0, char0, chain, tail, false) && !tail.empty()) {
                        EnclosingScopeInfo sc = findEnclosingScope(f.progPtr, t.loc.line, f.docPtr->sema.get());
                        iyal::TypePtr baseTy = resolveReceiverChain(chain, *f.docPtr, sc, modCache);
                        if (baseTy && baseTy->name == target.ownerType) {
                            results.push_back({f.uri, t.loc});
                        }
                    }
                }
            } else if (target.kind == SymbolTargetKind::TopLevel) {
                if (atDecl) {
                    results.push_back({f.uri, t.loc});
                    continue;
                }
                if (isDotRhs) {
                    if (f.docPtr && f.docPtr->sema) {
                        int line0 = static_cast<int>(t.loc.line) - 1;
                        int char0 = static_cast<int>(t.loc.column) - 1;
                        std::vector<std::string> chain;
                        std::string tail;
                        if (extractMemberChainAt(f.text, line0, char0, chain, tail, false) && !tail.empty()) {
                            EnclosingScopeInfo sc = findEnclosingScope(f.progPtr, t.loc.line, f.docPtr->sema.get());
                            iyal::TypePtr baseTy = resolveReceiverChain(chain, *f.docPtr, sc, modCache);
                            if (baseTy && baseTy->kind == iyal::TypeKind::MODULE) {
                                for (const auto& kv : f.docPtr->sema->getModuleMembers(baseTy.get())) {
                                    if (kv.first == target.name && kv.second.loc.line == target.declLoc.line &&
                                        sameFilePath(kv.second.loc.filename, target.declPath)) {
                                        results.push_back({f.uri, t.loc});
                                        break;
                                    }
                                }
                            }
                        }
                    }
                    continue;
                }
                if (f.docPtr) {
                    EnclosingScopeInfo sc = findEnclosingScope(f.progPtr, t.loc.line, f.docPtr->sema.get());
                    bool shadowedByLocal = false;
                    for (const auto& lb : sc.locals) {
                        if (lb.name == target.name) { shadowedByLocal = true; break; }
                    }
                    if (shadowedByLocal) continue;
                }
                results.push_back({f.uri, t.loc});
            }
        }
    }
    return results;
}

iyal::SourceLocation exprStartLoc(const iyal::Expr* e) {
    if (!e) return {};
    if (auto* b = dynamic_cast<const iyal::BinaryExpr*>(e)) return exprStartLoc(b->lhs.get());
    if (auto* u = dynamic_cast<const iyal::UnaryExpr*>(e)) return u->loc;
    if (auto* c = dynamic_cast<const iyal::CastExpr*>(e)) return exprStartLoc(c->expr.get());
    if (auto* call = dynamic_cast<const iyal::CallExpr*>(e)) {
        iyal::SourceLocation cl = exprStartLoc(call->callee.get());
        return cl.line > 0 ? cl : call->loc;
    }
    if (auto* m = dynamic_cast<const iyal::MemberExpr*>(e)) return exprStartLoc(m->object.get());
    if (auto* idx = dynamic_cast<const iyal::IndexExpr*>(e)) return exprStartLoc(idx->array.get());
    if (auto* sl = dynamic_cast<const iyal::SliceExpr*>(e)) return exprStartLoc(sl->target.get());
    if (auto* tr = dynamic_cast<const iyal::TryExpr*>(e)) return exprStartLoc(tr->expr.get());
    if (auto* tn = dynamic_cast<const iyal::TernaryExpr*>(e)) return exprStartLoc(tn->cond.get());
    return e->loc;
}

struct InlayHintItem {
    uint32_t line1 = 1;
    uint32_t col1 = 1;
    std::string label;
    int kind = 1; // 1 = Type, 2 = Parameter
    bool paddingLeft = false;
    bool paddingRight = false;
};

void collectInlayHints(const DocState& doc,
                       iyal::ModuleCache& modCache,
                       uint32_t rangeStartLine1,
                       uint32_t rangeEndLine1,
                       std::vector<InlayHintItem>& out) {
    if (!doc.program || !doc.sema || !doc.astValidForText) return;
    iyal::Lexer lex(doc.text, doc.path.empty() ? "<input>" : doc.path);
    auto tokens = lex.tokenizeAll();

    auto emitHint = [&](uint32_t line1, uint32_t col1, const std::string& label,
                        int kind, bool padLeft, bool padRight) {
        if (line1 == 0 || col1 == 0) return;
        if (isInsideCommentAt(doc.text, line1, col1)) return;
        out.push_back({line1, col1, label, kind, padLeft, padRight});
    };

    auto inRange = [&](uint32_t l1) {
        return l1 >= rangeStartLine1 && l1 <= rangeEndLine1;
    };

    auto resolveCallParamNames = [&](const iyal::CallExpr* call) -> std::vector<std::string> {
        std::vector<std::string> names;
        auto fillFromParams = [&](const std::vector<iyal::Param>& ps) {
            for (const auto& p : ps) names.push_back(p.name);
        };
        if (auto* id = dynamic_cast<const iyal::IdentExpr*>(call->callee.get())) {
            auto findInProg = [&](const iyal::Program* p) -> bool {
                if (!p) return false;
                for (const auto& d : p->declarations) {
                    if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(d.get()); fn && fn->name == id->name) {
                        fillFromParams(fn->params);
                        return true;
                    }
                    if (auto* ext = dynamic_cast<const iyal::ExternDecl*>(d.get()); ext && ext->name == id->name) {
                        fillFromParams(ext->params);
                        return true;
                    }
                    if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(d.get());
                        cls && cls->name == id->name && !cls->constructors.empty()) {
                        fillFromParams(cls->constructors.front().params);
                        return true;
                    }
                }
                return false;
            };
            if (!findInProg(doc.program.get())) {
                if (auto sIt = doc.symbols.find(id->name); sIt != doc.symbols.end() && sIt->second.loc.line > 0) {
                    const iyal::Program* mp = findAstProgramForFile(sIt->second.loc.filename, doc, modCache);
                    findInProg(mp);
                }
            }
        } else if (auto* mem = dynamic_cast<const iyal::MemberExpr*>(call->callee.get())) {
            iyal::TypePtr recvTy = doc.sema->getExprType(mem->object.get());
            while (recvTy && recvTy->kind == iyal::TypeKind::POINTER) recvTy = recvTy->elementType;
            if (recvTy && recvTy->kind == iyal::TypeKind::MODULE) {
                for (const auto& kv : doc.sema->getModuleMembers(recvTy.get())) {
                    if (kv.first == mem->member && kv.second.loc.line > 0) {
                        if (const iyal::Program* mp = findAstProgramForFile(kv.second.loc.filename, doc, modCache)) {
                            for (const auto& d : mp->declarations) {
                                if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(d.get()); fn && fn->name == mem->member) {
                                    fillFromParams(fn->params);
                                    break;
                                }
                                if (auto* ext = dynamic_cast<const iyal::ExternDecl*>(d.get()); ext && ext->name == mem->member) {
                                    fillFromParams(ext->params);
                                    break;
                                }
                            }
                        }
                        break;
                    }
                }
            } else if (recvTy && !recvTy->name.empty()) {
                auto searchMethods = [&](const iyal::Program* p) -> bool {
                    if (!p) return false;
                    for (const auto& d : p->declarations) {
                        if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(d.get()); cls && cls->name == recvTy->name) {
                            for (const auto& m : cls->methods) {
                                if (m->name == mem->member) { fillFromParams(m->params); return true; }
                            }
                        } else if (auto* extb = dynamic_cast<const iyal::ExtBlockDecl*>(d.get()); extb && extb->targetName == recvTy->name) {
                            for (const auto& m : extb->methods) {
                                if (m->name == mem->member) { fillFromParams(m->params); return true; }
                            }
                        } else if (auto* ifc = dynamic_cast<const iyal::InterfaceDecl*>(d.get()); ifc && ifc->name == recvTy->name) {
                            for (const auto& m : ifc->methods) {
                                if (m->name == mem->member) { fillFromParams(m->params); return true; }
                            }
                        }
                    }
                    return false;
                };
                if (!searchMethods(doc.program.get())) {
                    for (const auto& kv : modCache.parsedModules) {
                        if (searchMethods(kv.second.get())) break;
                    }
                }
            }
        }
        return names;
    };

    std::function<void(const iyal::Expr*)> visitExpr = [&](const iyal::Expr* e) {
        if (!e) return;
        if (auto* call = dynamic_cast<const iyal::CallExpr*>(e)) {
            visitExpr(call->callee.get());
            iyal::SourceLocation calleeStart = exprStartLoc(call->callee.get());
            auto pNames = resolveCallParamNames(call);
            for (size_t i = 0; i < call->args.size(); ++i) {
                visitExpr(call->args[i].get());
                if (i >= pNames.size() || pNames[i].empty()) continue;
                if (i < call->argNames.size() && !call->argNames[i].empty()) continue;
                if (auto* argId = dynamic_cast<const iyal::IdentExpr*>(call->args[i].get());
                    argId && argId->name == pNames[i]) {
                    continue;
                }
                iyal::SourceLocation aLoc = exprStartLoc(call->args[i].get());
                if (aLoc.line == 0 || !inRange(aLoc.line) || !isDocSourceFile(aLoc.filename, doc.path)) continue;
                // Skip piped first argument in `x |> f(...)` where arg precedes callee
                if (calleeStart.line > 0 &&
                    (aLoc.line < calleeStart.line ||
                     (aLoc.line == calleeStart.line && aLoc.column < calleeStart.column))) {
                    continue;
                }
                emitHint(aLoc.line, aLoc.column, pNames[i] + ":", 2, false, true);
            }
        } else if (auto* bin = dynamic_cast<const iyal::BinaryExpr*>(e)) {
            visitExpr(bin->lhs.get());
            visitExpr(bin->rhs.get());
        } else if (auto* un = dynamic_cast<const iyal::UnaryExpr*>(e)) {
            visitExpr(un->operand.get());
        } else if (auto* ca = dynamic_cast<const iyal::CastExpr*>(e)) {
            visitExpr(ca->expr.get());
        } else if (auto* mem = dynamic_cast<const iyal::MemberExpr*>(e)) {
            visitExpr(mem->object.get());
        } else if (auto* idx = dynamic_cast<const iyal::IndexExpr*>(e)) {
            visitExpr(idx->array.get());
            visitExpr(idx->index.get());
        } else if (auto* sl = dynamic_cast<const iyal::SliceExpr*>(e)) {
            visitExpr(sl->target.get());
            visitExpr(sl->start.get());
            visitExpr(sl->end.get());
        } else if (auto* stl = dynamic_cast<const iyal::StructLitExpr*>(e)) {
            for (const auto& f : stl->fields) visitExpr(f.value.get());
        } else if (auto* arr = dynamic_cast<const iyal::ArrayLitExpr*>(e)) {
            for (const auto& el : arr->elements) visitExpr(el.get());
        } else if (auto* tup = dynamic_cast<const iyal::TupleLitExpr*>(e)) {
            for (const auto& el : tup->elements) visitExpr(el.get());
        } else if (auto* mc = dynamic_cast<const iyal::MacroCallExpr*>(e)) {
            for (const auto& a : mc->args) visitExpr(a.get());
        } else if (auto* tr = dynamic_cast<const iyal::TryExpr*>(e)) {
            visitExpr(tr->expr.get());
        } else if (auto* tn = dynamic_cast<const iyal::TernaryExpr*>(e)) {
            visitExpr(tn->cond.get());
            visitExpr(tn->thenExpr.get());
            visitExpr(tn->elseExpr.get());
        }
    };

    std::function<void(const iyal::Stmt*)> visitStmt = [&](const iyal::Stmt* s) {
        if (!s) return;
        if (auto* blk = dynamic_cast<const iyal::BlockStmt*>(s)) {
            for (const auto& sub : blk->statements) visitStmt(sub.get());
        } else if (auto* vd = dynamic_cast<const iyal::VarDeclStmt*>(s)) {
            if (!vd->typeAnnotation && inRange(vd->loc.line) && isDocSourceFile(vd->loc.filename, doc.path)) {
                iyal::TypePtr vt = doc.sema->getVarType(vd);
                if (vt && vt->kind != iyal::TypeKind::ERROR_TYPE) {
                    iyal::SourceLocation idLoc = findIdentTokenLoc(
                        tokens, vd->name, vd->loc.line, vd->loc.column, vd->loc.line + 2, true);
                    if (idLoc.line > 0) {
                        emitHint(idLoc.line,
                                 idLoc.column + static_cast<uint32_t>(vd->name.size()),
                                 ": " + vt->toString(),
                                 1,
                                 false,
                                 false);
                    }
                }
            }
            visitExpr(vd->initializer.get());
        } else if (auto* dd = dynamic_cast<const iyal::DestructureDeclStmt*>(s)) {
            if (isDocSourceFile(dd->loc.filename, doc.path)) {
                iyal::TypePtr initTy = doc.sema->getDestructureInitType(dd);
                if (initTy && initTy->kind != iyal::TypeKind::ERROR_TYPE) {
                    for (size_t i = 0; i < dd->bindings.size(); ++i) {
                        const auto& b = dd->bindings[i];
                        if (b.localName == "_" || !inRange(b.loc.line)) continue;
                        iyal::TypePtr bt;
                        if (initTy->kind == iyal::TypeKind::TUPLE && i < initTy->tupleElements.size()) {
                            bt = initTy->tupleElements[i];
                        } else {
                            for (const auto& f : initTy->fields) {
                                if (f.name == b.fieldName) { bt = f.type; break; }
                            }
                        }
                        if (bt && bt->kind != iyal::TypeKind::ERROR_TYPE) {
                            iyal::SourceLocation idLoc = findIdentTokenLoc(
                                tokens, b.localName, b.loc.line, b.loc.column, b.loc.line + 2, true);
                            if (idLoc.line > 0) {
                                emitHint(idLoc.line,
                                         idLoc.column + static_cast<uint32_t>(b.localName.size()),
                                         ": " + bt->toString(),
                                         1,
                                         false,
                                         false);
                            }
                        }
                    }
                }
            }
            visitExpr(dd->initializer.get());
        } else if (auto* fes = dynamic_cast<const iyal::ForeachStmt*>(s)) {
            if (inRange(fes->loc.line) && isDocSourceFile(fes->loc.filename, doc.path)) {
                iyal::TypePtr elemTy;
                if (fes->rangeEnd) {
                    elemTy = doc.sema->getExprType(fes->collection.get());
                } else {
                    iyal::TypePtr colTy = doc.sema->getExprType(fes->collection.get());
                    if (colTy && (colTy->kind == iyal::TypeKind::ARRAY || colTy->kind == iyal::TypeKind::SLICE ||
                                  colTy->kind == iyal::TypeKind::POINTER)) {
                        elemTy = colTy->elementType;
                    } else if (colTy && colTy->kind == iyal::TypeKind::SORGAL) {
                        elemTy = iyal::types::makePrim(iyal::TypeKind::EZHUTHU);
                    } else if (colTy) {
                        iyal::TypePtr clsTy = (colTy->kind == iyal::TypeKind::POINTER && colTy->elementType) ? colTy->elementType : colTy;
                        if (clsTy && (clsTy->kind == iyal::TypeKind::CLASS || clsTy->kind == iyal::TypeKind::STRUCT) &&
                            clsTy->methods.count("edukkavum")) {
                            const auto& gfn = clsTy->methods.at("edukkavum").funcType;
                            if (gfn) elemTy = gfn->returnType;
                        }
                    }
                }
                auto emitForeachVarHint = [&](const std::string& vn, const iyal::SourceLocation& vl, const iyal::TypePtr& vt) {
                    if (vn.empty() || vn == "_" || !vt || vt->kind == iyal::TypeKind::ERROR_TYPE) return;
                    uint32_t startL = vl.line > 0 ? vl.line : fes->loc.line;
                    iyal::SourceLocation idLoc = findIdentTokenLoc(
                        tokens, vn, startL, vl.column, startL + 1, true);
                    if (idLoc.line > 0) {
                        emitHint(idLoc.line,
                                 idLoc.column + static_cast<uint32_t>(vn.size()),
                                 ": " + vt->toString(),
                                 1,
                                 false,
                                 false);
                    }
                };
                if (fes->varNames.empty()) {
                    emitForeachVarHint(fes->varName, fes->loc, elemTy);
                } else if (elemTy && elemTy->kind == iyal::TypeKind::TUPLE &&
                           fes->varNames.size() == elemTy->tupleElements.size()) {
                    for (size_t i = 0; i < fes->varNames.size(); ++i) {
                        iyal::SourceLocation vl = (i < fes->varLocs.size()) ? fes->varLocs[i] : fes->loc;
                        emitForeachVarHint(fes->varNames[i], vl, elemTy->tupleElements[i]);
                    }
                } else if (fes->varNames.size() == 2) {
                    iyal::SourceLocation l0 = (!fes->varLocs.empty()) ? fes->varLocs[0] : fes->loc;
                    iyal::SourceLocation l1 = (fes->varLocs.size() > 1) ? fes->varLocs[1] : fes->loc;
                    emitForeachVarHint(fes->varNames[0], l0, iyal::types::en64());
                    emitForeachVarHint(fes->varNames[1], l1, elemTy);
                }
            }
            visitExpr(fes->collection.get());
            visitExpr(fes->rangeEnd.get());
            visitStmt(fes->body.get());
        } else if (auto* ifs = dynamic_cast<const iyal::IfStmt*>(s)) {
            visitExpr(ifs->ifBranch.condition.get());
            visitStmt(ifs->ifBranch.body.get());
            for (const auto& eb : ifs->elseIfBranches) {
                visitExpr(eb.condition.get());
                visitStmt(eb.body.get());
            }
            visitStmt(ifs->elseBranch.get());
        } else if (auto* ws = dynamic_cast<const iyal::WhileStmt*>(s)) {
            visitExpr(ws->condition.get());
            visitStmt(ws->body.get());
        } else if (auto* dws = dynamic_cast<const iyal::DoWhileStmt*>(s)) {
            visitStmt(dws->body.get());
            visitExpr(dws->condition.get());
        } else if (auto* fs = dynamic_cast<const iyal::ForStmt*>(s)) {
            visitStmt(fs->init.get());
            visitExpr(fs->condition.get());
            visitStmt(fs->step.get());
            visitStmt(fs->body.get());
        } else if (auto* ms = dynamic_cast<const iyal::MatchStmt*>(s)) {
            visitExpr(ms->scrutinee.get());
            for (const auto& arm : ms->arms) {
                visitExpr(arm.guard.get());
                visitStmt(arm.body.get());
            }
            visitStmt(ms->defaultArm.get());
        } else if (auto* ds = dynamic_cast<const iyal::DeferStmt*>(s)) {
            visitStmt(ds->action.get());
        } else if (auto* rs = dynamic_cast<const iyal::ReturnStmt*>(s)) {
            visitExpr(rs->value.get());
        } else if (auto* es = dynamic_cast<const iyal::ExprStmt*>(s)) {
            visitExpr(es->expr.get());
        } else if (auto* as = dynamic_cast<const iyal::AssignStmt*>(s)) {
            visitExpr(as->target.get());
            visitExpr(as->value.get());
        }
    };

    for (const auto& d : doc.program->declarations) {
        if (!isDocSourceFile(d->loc.filename, doc.path)) continue;
        if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(d.get())) {
            visitStmt(fn->body.get());
        } else if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(d.get())) {
            for (const auto& c : cls->constructors) visitStmt(c.body.get());
            for (const auto& m : cls->methods) visitStmt(m->body.get());
            visitStmt(cls->destructor.get());
        } else if (auto* extb = dynamic_cast<const iyal::ExtBlockDecl*>(d.get())) {
            for (const auto& m : extb->methods) visitStmt(m->body.get());
        } else if (auto* td = dynamic_cast<const iyal::TestDecl*>(d.get())) {
            visitStmt(td->body.get());
        }
    }
}

struct TextSpan0 {
    int startLine = 0;
    int startChar = 0;
    int endLine = 0;
    int endChar = 0;
};

std::vector<TextSpan0> collectBraceSpans(const std::string& text) {
    struct BraceStart { int line; int col; };
    std::vector<BraceStart> stack;
    std::vector<TextSpan0> out;
    int line = 0;
    int col = 0;
    bool inStr = false;
    bool inChar = false;
    bool inLineComment = false;
    bool inBlockComment = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        char next = (i + 1 < text.size()) ? text[i + 1] : '\0';
        if (c == '\n') {
            inLineComment = false;
            ++line;
            col = 0;
            continue;
        }
        if (inLineComment) { ++col; continue; }
        if (inBlockComment) {
            if (c == '*' && next == '/') { inBlockComment = false; ++i; col += 2; continue; }
            ++col;
            continue;
        }
        if (inStr) {
            if (c == '\\' && i + 1 < text.size()) { ++i; col += 2; continue; }
            if (c == '"') inStr = false;
            ++col;
            continue;
        }
        if (inChar) {
            if (c == '\\' && i + 1 < text.size()) { ++i; col += 2; continue; }
            if (c == '\'') inChar = false;
            ++col;
            continue;
        }
        if (c == '/' && next == '/') { inLineComment = true; ++i; col += 2; continue; }
        if (c == '/' && next == '*') { inBlockComment = true; ++i; col += 2; continue; }
        if (c == '"') { inStr = true; ++col; continue; }
        if (c == '\'') { inChar = true; ++col; continue; }
        if (c == '{') {
            stack.push_back({line, col});
        } else if (c == '}' && !stack.empty()) {
            BraceStart open = stack.back();
            stack.pop_back();
            out.push_back({open.line, open.col, line, col + 1});
        }
        ++col;
    }
    return out;
}

std::string collectFoldingRangesJson(const std::string& text) {
    std::ostringstream oss;
    oss << "[";
    bool first = true;
    auto emitFold = [&](int startLine, int endLine, const char* kind) {
        if (endLine <= startLine) return;
        if (!first) oss << ",";
        first = false;
        oss << "{\"startLine\":" << startLine << ",\"endLine\":" << endLine;
        if (kind) oss << ",\"kind\":\"" << kind << "\"";
        oss << "}";
    };

    for (const auto& sp : collectBraceSpans(text)) {
        emitFold(sp.startLine, sp.endLine, "region");
    }

    // Multi-line /* ... */ comments and consecutive import runs
    int line = 0;
    int blockStart = -1;
    int importStart = -1;
    int importEnd = -1;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string ln = text.substr(pos, eol - pos);
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        size_t ns = ln.find_first_not_of(" \t");
        std::string trimmed = (ns == std::string::npos) ? "" : ln.substr(ns);
        bool isImport = (trimmed.rfind("serku ", 0) == 0 || trimmed.rfind("pothu serku ", 0) == 0);
        if (isImport) {
            if (importStart < 0) importStart = line;
            importEnd = line;
        } else {
            if (importStart >= 0 && importEnd > importStart) emitFold(importStart, importEnd, "imports");
            importStart = -1;
            importEnd = -1;
        }
        if (blockStart < 0 && trimmed.find("/*") != std::string::npos && trimmed.find("*/") == std::string::npos) {
            blockStart = line;
        } else if (blockStart >= 0 && ln.find("*/") != std::string::npos) {
            emitFold(blockStart, line, "comment");
            blockStart = -1;
        }
        if (eol == text.size()) break;
        pos = eol + 1;
        ++line;
    }
    if (importStart >= 0 && importEnd > importStart) emitFold(importStart, importEnd, "imports");
    oss << "]";
    return oss.str();
}

std::string collectSelectionRangesJson(const std::string& text, const std::vector<std::pair<int, int>>& positions) {
    std::vector<int> lineLengths;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        size_t len = eol - pos;
        if (len > 0 && text[pos + len - 1] == '\r') --len;
        lineLengths.push_back(static_cast<int>(len));
        if (eol == text.size()) break;
        pos = eol + 1;
    }
    if (lineLengths.empty()) lineLengths.push_back(0);
    int lastLine = static_cast<int>(lineLengths.size()) - 1;
    TextSpan0 docSpan{0, 0, lastLine, lineLengths[lastLine]};
    auto braceSpans = collectBraceSpans(text);

    auto spanContains = [](const TextSpan0& outer, const TextSpan0& inner) {
        bool afterStart = (inner.startLine > outer.startLine) ||
                          (inner.startLine == outer.startLine && inner.startChar >= outer.startChar);
        bool beforeEnd = (inner.endLine < outer.endLine) ||
                         (inner.endLine == outer.endLine && inner.endChar <= outer.endChar);
        bool strictlyLarger = (inner.startLine != outer.startLine || inner.startChar != outer.startChar ||
                               inner.endLine != outer.endLine || inner.endChar != outer.endChar);
        return afterStart && beforeEnd && strictlyLarger;
    };
    auto spanContainsPos = [](const TextSpan0& sp, int l0, int c0) {
        if (l0 < sp.startLine || l0 > sp.endLine) return false;
        if (l0 == sp.startLine && c0 < sp.startChar) return false;
        if (l0 == sp.endLine && c0 > sp.endChar) return false;
        return true;
    };
    auto spanJson = [](const TextSpan0& sp) {
        return "{\"start\":{\"line\":" + std::to_string(sp.startLine) +
               ",\"character\":" + std::to_string(sp.startChar) +
               "},\"end\":{\"line\":" + std::to_string(sp.endLine) +
               ",\"character\":" + std::to_string(sp.endChar) + "}}";
    };

    std::ostringstream oss;
    oss << "[";
    for (size_t pi = 0; pi < positions.size(); ++pi) {
        if (pi > 0) oss << ",";
        int l0 = std::max(0, std::min(positions[pi].first, lastLine));
        int c0 = std::max(0, std::min(positions[pi].second, lineLengths[l0]));
        std::vector<TextSpan0> chain;

        // 1. Word token under cursor
        size_t lineOff = 0;
        for (int li = 0; li < l0; ++li) {
            size_t nl = text.find('\n', lineOff);
            lineOff = (nl == std::string::npos) ? text.size() : nl + 1;
        }
        int ll = lineLengths[l0];
        auto isWord = [](char ch) {
            unsigned char u = static_cast<unsigned char>(ch);
            return std::isalnum(u) || ch == '_';
        };
        int wc = std::min(c0, std::max(0, ll - 1));
        if (ll > 0 && isWord(text[lineOff + wc])) {
            int s = wc, e = wc + 1;
            while (s > 0 && isWord(text[lineOff + s - 1])) --s;
            while (e < ll && isWord(text[lineOff + e])) ++e;
            chain.push_back({l0, s, l0, e});
        }
        // 2. Non-whitespace line content
        if (ll > 0) {
            int trimS = 0;
            while (trimS < ll && (text[lineOff + trimS] == ' ' || text[lineOff + trimS] == '\t')) ++trimS;
            if (trimS < ll) chain.push_back({l0, trimS, l0, ll});
        }
        // 3. Enclosing brace scopes (innermost to outermost)
        std::vector<TextSpan0> containing;
        for (const auto& sp : braceSpans) {
            if (spanContainsPos(sp, l0, c0)) containing.push_back(sp);
        }
        std::sort(containing.begin(), containing.end(), [](const TextSpan0& a, const TextSpan0& b) {
            int linesA = a.endLine - a.startLine;
            int linesB = b.endLine - b.startLine;
            if (linesA != linesB) return linesA < linesB;
            return (a.endChar - a.startChar) < (b.endChar - b.startChar);
        });
        for (const auto& sp : containing) {
            if (chain.empty() || spanContains(sp, chain.back())) chain.push_back(sp);
        }
        if (chain.empty() || spanContains(docSpan, chain.back())) chain.push_back(docSpan);

        std::string cur;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            if (cur.empty()) {
                cur = "{\"range\":" + spanJson(*it) + "}";
            } else {
                cur = "{\"range\":" + spanJson(*it) + ",\"parent\":" + cur + "}";
            }
        }
        oss << cur;
    }
    oss << "]";
    return oss.str();
}

bool isWriteOccurrence(const std::string& text, uint32_t line1, uint32_t col1, size_t len, bool isDecl) {
    if (isDecl) return true;
    size_t idx = 0;
    uint32_t curLine = 1;
    while (idx < text.size() && curLine < line1) {
        if (text[idx] == '\n') ++curLine;
        ++idx;
    }
    size_t start = idx + (col1 > 0 ? col1 - 1 : 0);
    size_t p = start + len;
    while (p < text.size() && (text[p] == ' ' || text[p] == '\t')) ++p;
    if (p < text.size()) {
        if (text[p] == '=' && (p + 1 >= text.size() || text[p + 1] != '=')) return true;
        if ((text[p] == '+' || text[p] == '-' || text[p] == '*' || text[p] == '/' || text[p] == '%') &&
            p + 1 < text.size() && text[p + 1] == '=') {
            return true;
        }
    }
    return false;
}

std::string collectSemanticTokensDataJson(const DocState& doc) {
    const std::vector<iyal::Token>* tokPtr = &doc.tokens;
    std::vector<iyal::Token> fallbackTokens;
    if (tokPtr->empty() && !doc.text.empty()) {
        iyal::Lexer lex(doc.text, doc.path.empty() ? "<input>" : doc.path);
        fallbackTokens = lex.tokenizeAll();
        tokPtr = &fallbackTokens;
    }
    const auto& tokens = *tokPtr;
    std::ostringstream oss;
    oss << "[";
    bool first = true;
    int prevLine0 = 0;
    int prevChar0 = 0;

    auto emitTok = [&](uint32_t line1, uint32_t col1, uint32_t len, int tokType, int tokMods) {
        if (line1 == 0 || col1 == 0 || len == 0) return;
        int l0 = static_cast<int>(line1 - 1);
        int c0 = static_cast<int>(byteCol1ToUtf16Col0(doc.text, line1, col1));
        if (l0 < prevLine0 || (l0 == prevLine0 && c0 < prevChar0)) return;
        int dl = l0 - prevLine0;
        int dc = (dl == 0) ? (c0 - prevChar0) : c0;
        if (!first) oss << ",";
        first = false;
        oss << dl << "," << dc << "," << len << "," << tokType << "," << tokMods;
        prevLine0 = l0;
        prevChar0 = c0;
    };

    for (size_t i = 0; i < tokens.size(); ++i) {
        const auto& t = tokens[i];
        if (t.kind == iyal::TokenKind::END_OF_FILE) break;
        if (t.lexeme.find('\n') != std::string::npos || t.lexeme.find('\r') != std::string::npos) continue;
        uint32_t len = utf8SliceToUtf16Len(t.lexeme);
        if (len == 0) continue;

        int tokType = -1;
        int tokMods = 0;
        switch (t.kind) {
            case iyal::TokenKind::KW_EN8:
            case iyal::TokenKind::KW_EN16:
            case iyal::TokenKind::KW_EN32:
            case iyal::TokenKind::KW_EN64:
            case iyal::TokenKind::KW_UEN8:
            case iyal::TokenKind::KW_UEN16:
            case iyal::TokenKind::KW_UEN32:
            case iyal::TokenKind::KW_UEN64:
            case iyal::TokenKind::KW_THASAM32:
            case iyal::TokenKind::KW_THASAM64:
            case iyal::TokenKind::KW_EZHUTHU:
            case iyal::TokenKind::KW_SORGAL:
            case iyal::TokenKind::KW_ALAVU:
            case iyal::TokenKind::KW_UALAVU:
            case iyal::TokenKind::KW_INMAI:
            case iyal::TokenKind::KW_BOOLIUM:
            case iyal::TokenKind::KW_V4F32:
            case iyal::TokenKind::KW_V4F64:
            case iyal::TokenKind::KW_V4I32:
                tokType = 1; // type
                break;
            case iyal::TokenKind::INT_LIT:
            case iyal::TokenKind::FLOAT_LIT:
                tokType = 10; // number
                break;
            case iyal::TokenKind::CHAR_LIT:
            case iyal::TokenKind::STRING_LIT:
            case iyal::TokenKind::INTERP_START:
            case iyal::TokenKind::INTERP_MID:
            case iyal::TokenKind::INTERP_END:
                tokType = 11; // string
                break;
            case iyal::TokenKind::IDENT: {
                bool afterAt = (i > 0 && tokens[i - 1].kind == iyal::TokenKind::AT);
                bool beforeBang = (i + 1 < tokens.size() && tokens[i + 1].kind == iyal::TokenKind::BANG &&
                                   tokens[i + 1].loc.line == t.loc.line &&
                                   tokens[i + 1].loc.column == t.loc.column + len);
                bool afterDot = (i > 0 && tokens[i - 1].kind == iyal::TokenKind::DOT);
                bool beforeParen = (i + 1 < tokens.size() && tokens[i + 1].kind == iyal::TokenKind::LPAREN);
                bool afterDeclKw = (i > 0 && (tokens[i - 1].kind == iyal::TokenKind::KW_SEYAL ||
                                              tokens[i - 1].kind == iyal::TokenKind::KW_VAGAI ||
                                              tokens[i - 1].kind == iyal::TokenKind::KW_EDU ||
                                              tokens[i - 1].kind == iyal::TokenKind::KW_MAARI ||
                                              tokens[i - 1].kind == iyal::TokenKind::KW_MARADHA));
                if (afterDeclKw) tokMods |= 1; // declaration
                if (afterAt || beforeBang) {
                    tokType = 9; // macro
                } else if (afterDot) {
                    tokType = beforeParen ? 5 : 8; // method : property
                } else {
                    iyal::TypePtr ty = doc.sema ? doc.sema->lookupType(t.lexeme) : nullptr;
                    if (ty) {
                        tokType = (ty->kind == iyal::TypeKind::ENUM) ? 3 : 2; // enum : class
                    } else {
                        auto sit = doc.symbols.find(t.lexeme);
                        if (sit != doc.symbols.end()) {
                            if (sit->second.type && sit->second.type->kind == iyal::TypeKind::FUNCTION) tokType = 4; // function
                            else {
                                tokType = 7; // variable
                                if (sit->second.isConst) tokMods |= 2; // readonly
                            }
                        } else if (beforeParen) {
                            tokType = 4; // function
                        } else {
                            tokType = 7; // variable
                        }
                    }
                }
                break;
            }
            default:
                if (t.kind >= iyal::TokenKind::KW_SEYAL && t.kind <= iyal::TokenKind::KW_V4I32) {
                    tokType = 0; // keyword
                }
                break;
        }
        if (tokType >= 0) emitTok(t.loc.line, t.loc.column, len, tokType, tokMods);
    }
    oss << "]";
    return oss.str();
}

} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--version" || a == "-v") {
            std::cout << "iyal-lsp " << IYAL_VERSION << "\n";
            return 0;
        }
    }

    std::error_code exeEc;
    fs::path exeDir = (argc > 0 && argv[0]) ? fs::weakly_canonical(fs::path(argv[0]), exeEc).parent_path() : fs::path{};

#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    std::unordered_map<std::string, DocState> docs;
    iyal::ModuleCache modCache;
    bool shutdownRequested = false;

    std::string body;
    while (readLspMessage(body)) {
        JsonParser jp{body};
        JsonVal msg = jp.parse();
        std::string method = msg.getStr("method");
        const JsonVal* idVal = msg.get("id");
        std::string idJson;
        if (idVal) {
            if (idVal->kind == JsonVal::J_NUM) idJson = std::to_string(static_cast<long long>(idVal->n));
            else if (idVal->kind == JsonVal::J_STR) idJson = "\"" + jsonEscape(idVal->s) + "\"";
        }

        if (method == "initialize") {
            std::string resp = "{\"jsonrpc\":\"2.0\",\"id\":" + idJson +
                               ",\"result\":{\"capabilities\":{\"textDocumentSync\":1,"
                               "\"hoverProvider\":true,\"definitionProvider\":true,"
                               "\"typeDefinitionProvider\":true,"
                               "\"referencesProvider\":true,"
                               "\"renameProvider\":{\"prepareProvider\":true},"
                               "\"inlayHintProvider\":true,"
                               "\"codeLensProvider\":{\"resolveProvider\":false},"
                               "\"linkedEditingRangeProvider\":true,"
                               "\"documentFormattingProvider\":true,"
                               "\"workspaceSymbolProvider\":true,"
                               "\"codeActionProvider\":true,"
                               "\"documentHighlightProvider\":true,"
                               "\"foldingRangeProvider\":true,"
                               "\"selectionRangeProvider\":true,"
                               "\"semanticTokensProvider\":{\"legend\":{\"tokenTypes\":["
                               "\"keyword\",\"type\",\"class\",\"enum\",\"function\",\"method\","
                               "\"parameter\",\"variable\",\"property\",\"macro\",\"number\",\"string\",\"comment\",\"operator\"],"
                               "\"tokenModifiers\":[\"declaration\",\"readonly\",\"static\"]},\"full\":true},"
                               "\"documentSymbolProvider\":true,"
                               "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
                               "\"completionProvider\":{\"triggerCharacters\":[\".\",\":\",\" \",\"{\",\",\"]}},"
                               "\"serverInfo\":{\"name\":\"iyal-lsp\",\"version\":\"" IYAL_VERSION "\"}}}";
            sendLspMessage(resp);
        } else if (method == "textDocument/didOpen") {
            if (const JsonVal* params = msg.get("params")) {
                if (const JsonVal* td = params->get("textDocument")) {
                    analyzeAndPublish(td->getStr("uri"), td->getStr("text"), docs, modCache, exeDir);
                }
            }
        } else if (method == "textDocument/didChange") {
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* changes = params->get("contentChanges");
                if (td && changes && changes->kind == JsonVal::J_ARR && !changes->arr.empty()) {
                    analyzeAndPublish(td->getStr("uri"), changes->arr.back().getStr("text"), docs, modCache, exeDir);
                }
            }
        } else if (method == "textDocument/didSave") {
            if (const JsonVal* params = msg.get("params")) {
                if (const JsonVal* td = params->get("textDocument")) {
                    std::string uri = td->getStr("uri");
                    std::string fPath = uriToPath(uri);
                    modCache.parsedModules.erase(fPath);
                    modCache.sourceFiles.erase(fPath);
                    std::error_code ec;
                    fs::path canon = fs::weakly_canonical(fs::path(fPath), ec);
                    if (!ec && !canon.empty()) {
                        modCache.parsedModules.erase(canon.string());
                        modCache.sourceFiles.erase(canon.string());
                    }
                    if (auto it = docs.find(uri); it != docs.end()) {
                        analyzeAndPublish(uri, it->second.text, docs, modCache, exeDir);
                    }
                }
            }
        } else if (method == "textDocument/didClose") {
            if (const JsonVal* params = msg.get("params")) {
                if (const JsonVal* td = params->get("textDocument")) {
                    docs.erase(td->getStr("uri"));
                }
            }
        } else if (method == "textDocument/hover" && !idJson.empty()) {
            std::string content;
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td && pos) {
                    std::string docUri = td->getStr("uri");
                    auto it = docs.find(docUri);
                    if (it != docs.end()) {
                        int line0 = pos->getInt("line");
                        int char0 = pos->getInt("character");
                        CursorToken tok = tokenAtPosition(it->second.text, line0, char0);
                        const std::string& word = tok.word;
                        std::string fullLine;
                        linePrefixAt(it->second.text, line0, char0, &fullLine);
                        std::string importAlias;
                        std::string importMod = extractImportModFromFullLine(fullLine, &importAlias);
                        EnclosingScopeInfo scope = findEnclosingScope(
                            it->second.program.get(), static_cast<uint32_t>(line0 + 1), it->second.sema.get());

                        if (tok.hasBang && !word.empty()) {
                            if (auto kwIt = keywordDocs().find(word + "!"); kwIt != keywordDocs().end()) {
                                content = kwIt->second;
                            }
                        } else if (tok.hasAt && !word.empty()) {
                            if (auto kwIt = keywordDocs().find("@" + word); kwIt != keywordDocs().end()) {
                                content = kwIt->second;
                            }
                        }

                        if (content.empty() && it->second.program && it->second.program->isModule &&
                            !word.empty() && word == it->second.program->moduleName &&
                            line0 + 1 == static_cast<int>(it->second.program->moduleLoc.line)) {
                            std::string hdr = (it->second.program->isFfiModule ? "veliyil thoguppu " : "thoguppu ") +
                                              it->second.program->moduleName + ";";
                            content = "```iyal\n" + hdr + "\n```\n\n" +
                                      (it->second.program->isFfiModule ? "C FFI Module" : "Iyal Module");
                            std::string modDoc = extractLeadingDocComment(
                                it->second.text, it->second.program->moduleLoc.line);
                            if (!modDoc.empty()) content += "\n\n" + modDoc;
                        }

                        // 1. Check dot-member access (`pt.px`, `sb.sorgalAakku()`, `suya.field`, `Enum.Var`, `mod.sym`)
                        if (content.empty() && !word.empty()) {
                            std::vector<std::string> chain;
                            std::string tail;
                            if (extractMemberChainAt(it->second.text, line0, char0, chain, tail, false) &&
                                !tail.empty()) {
                                std::string memberHover, unusedDef;
                                if (resolveMemberAccess(it->second, docUri, chain, tail, scope,
                                                        modCache, memberHover, unusedDef)) {
                                    content = memberHover;
                                }
                            }
                        }

                        // 2. Check enclosing function parameters & local variables (respecting shadowing)
                        if (content.empty() && !word.empty()) {
                            for (auto lit = scope.locals.rbegin(); lit != scope.locals.rend(); ++lit) {
                                if (lit->name == word) {
                                    content = "```iyal\n" + lit->name + " : " + lit->typeDisplay + "\n```";
                                    std::string docStr = extractLeadingDocComment(it->second.text, lit->loc.line);
                                    if (!docStr.empty()) content += "\n\n" + docStr;
                                    break;
                                }
                            }
                        }

                        // 3. `suya` inside vaguppu / virivu
                        if (content.empty() && word == "suya" && !scope.selfTypeName.empty()) {
                            content = "```iyal\nsuya : *" + scope.selfTypeName + "\n```\n\nCurrent instance pointer inside `" +
                                      scope.selfTypeName + "`";
                        }

                        // 4. Import header hover (`serku [alias aaga] module { ... }`)
                        if (content.empty() && !importMod.empty() && !word.empty()) {
                            std::unordered_map<std::string, std::string> pkgRoots;
                            auto dirs = collectSearchDirs(it->second.path, exeDir, pkgRoots);
                            std::string modFilePath;
                            auto exports = listModuleExports(importMod, dirs, modCache, &modFilePath);
                            std::string modBaseName = fs::path(importMod).filename().string();
                            if ((word == importMod || word == modBaseName || (!importAlias.empty() && word == importAlias)) &&
                                !modFilePath.empty()) {
                                bool isFfiMod = false;
                                probeModuleHeader(fs::path(modFilePath), isFfiMod);
                                std::string stmtPreview = !importAlias.empty()
                                    ? ("serku " + importAlias + " aaga " + importMod + ";")
                                    : ("serku " + importMod + ";");
                                content = "```iyal\n" + stmtPreview + "\n```\n\n" +
                                          std::string(isFfiMod ? "FFI Module `" : "Module `") +
                                          fs::path(modFilePath).filename().string() + "` (" +
                                          std::to_string(exports.size()) + " exports)";
                                std::string modSrc = getSourceTextForFile(modFilePath, it->second.path, it->second.text, modCache);
                                if (const iyal::Program* mp = findAstProgramForFile(modFilePath, it->second, modCache)) {
                                    std::string mdoc = extractLeadingDocComment(modSrc, mp->moduleLoc.line);
                                    if (!mdoc.empty()) content += "\n\n" + mdoc;
                                }
                                if (!exports.empty()) {
                                    content += "\n\nExports: ";
                                    size_t limit = std::min<size_t>(exports.size(), 6);
                                    for (size_t i = 0; i < limit; ++i) {
                                        if (i > 0) content += ", ";
                                        content += "`" + exports[i].name + "`";
                                    }
                                    if (exports.size() > limit) {
                                        content += " (+" + std::to_string(exports.size() - limit) + " more)";
                                    }
                                }
                            } else {
                                for (const auto& ex : exports) {
                                    if (ex.name == word) {
                                        content = "```iyal\n" + ex.detail + "\n```\n\nFrom module `" + importMod + "`";
                                        if (!ex.doc.empty()) content += "\n\n" + ex.doc;
                                        break;
                                    }
                                }
                            }
                        }

                        // 5. Semantic symbol table (top-level functions, types, globals, imported aliases)
                        if (content.empty()) {
                            if (auto symIt = it->second.symbols.find(word); symIt != it->second.symbols.end()) {
                                content = buildRichDeclHover(
                                    symIt->second.name, symIt->second.type, symIt->second.loc, it->second, modCache);
                            }
                        }

                        // 6. Language keywords, primitives & builtins
                        if (content.empty()) {
                            if (auto kwIt = keywordDocs().find(word); kwIt != keywordDocs().end()) {
                                content = kwIt->second;
                            } else if (auto kwBang = keywordDocs().find(word + "!"); kwBang != keywordDocs().end()) {
                                // Only match `!` fallback if `!` wasn't already checked via tok.hasBang
                            }
                        }
                    }
                }
            }
            if (content.empty()) {
                sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":null}");
            } else {
                sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson +
                               ",\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":\"" +
                               jsonEscape(content) + "\"}}}");
            }
        } else if (method == "textDocument/definition" && !idJson.empty()) {
            std::string locJson = "null";
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td && pos) {
                    std::string docUri = td->getStr("uri");
                    auto it = docs.find(docUri);
                    if (it != docs.end()) {
                        int line0 = pos->getInt("line");
                        int char0 = pos->getInt("character");
                        std::string word = wordAtPosition(it->second.text, line0, char0);
                        EnclosingScopeInfo scope = findEnclosingScope(
                            it->second.program.get(), static_cast<uint32_t>(line0 + 1), it->second.sema.get());

                        // 1. Dot-member definition (`pt.px`, `obj.method()`, `mod.sym`, `Enum.Variant`)
                        if (!word.empty()) {
                            std::vector<std::string> chain;
                            std::string tail;
                            if (extractMemberChainAt(it->second.text, line0, char0, chain, tail, false) &&
                                !tail.empty()) {
                                std::string unusedHover, defJson;
                                if (resolveMemberAccess(it->second, docUri, chain, tail, scope,
                                                        modCache, unusedHover, defJson) && !defJson.empty()) {
                                    locJson = defJson;
                                }
                            }
                        }

                        // 2. Local variable / parameter inside enclosing function
                        if (locJson == "null" && !word.empty()) {
                            for (auto lit = scope.locals.rbegin(); lit != scope.locals.rend(); ++lit) {
                                if (lit->name == word && lit->loc.line > 0) {
                                    std::string targetUri = (lit->loc.filename == "<input>" || lit->loc.filename.empty())
                                                                ? docUri
                                                                : pathToUri(lit->loc.filename);
                                    locJson = "{\"uri\":\"" + jsonEscape(targetUri) +
                                              "\",\"range\":" + lspRangeJson(lit->loc.line, lit->loc.column, word.size()) + "}";
                                    break;
                                }
                            }
                        }

                        // 3. Global / imported symbols
                        if (locJson == "null") {
                            auto symIt = it->second.symbols.find(word);
                            if (symIt != it->second.symbols.end() && symIt->second.loc.line > 0) {
                                const auto& loc = symIt->second.loc;
                                std::string targetUri = (loc.filename == "<input>" || loc.filename.empty())
                                                            ? docUri
                                                            : pathToUri(loc.filename);
                                locJson = "{\"uri\":\"" + jsonEscape(targetUri) +
                                          "\",\"range\":" + lspRangeJson(loc.line, loc.column, word.size()) + "}";
                            } else if (!word.empty()) {
                                std::string fullLine;
                                linePrefixAt(it->second.text, line0, char0, &fullLine);
                                std::string importAlias;
                                std::string importMod = extractImportModFromFullLine(fullLine, &importAlias);
                                if (!importMod.empty()) {
                                    std::unordered_map<std::string, std::string> pkgRoots;
                                    auto dirs = collectSearchDirs(it->second.path, exeDir, pkgRoots);
                                    std::string modFilePath;
                                    auto exports = listModuleExports(importMod, dirs, modCache, &modFilePath);
                                    std::string modBaseName = fs::path(importMod).filename().string();
                                    if (!modFilePath.empty()) {
                                        if (word == importMod || word == modBaseName ||
                                            (!importAlias.empty() && word == importAlias)) {
                                            locJson = "{\"uri\":\"" + jsonEscape(pathToUri(modFilePath)) +
                                                      "\",\"range\":" + lspRangeJson(1, 1, 1) + "}";
                                        } else {
                                            for (const auto& ex : exports) {
                                                if (ex.name == word && ex.loc.line > 0) {
                                                    locJson = "{\"uri\":\"" + jsonEscape(pathToUri(modFilePath)) +
                                                              "\",\"range\":" + lspRangeJson(ex.loc.line, ex.loc.column, word.size()) + "}";
                                                    break;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + locJson + "}");
        } else if (method == "textDocument/signatureHelp" && !idJson.empty()) {
            std::string sigResult = "null";
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td && pos) {
                    auto it = docs.find(td->getStr("uri"));
                    if (it != docs.end()) {
                        int line0 = pos->getInt("line");
                        int char0 = pos->getInt("character");
                        std::string callee;
                        std::vector<std::string> receiverChain;
                        int argIdx = 0;
                        if (findCallContextAt(it->second.text, line0, char0, callee, receiverChain, argIdx)) {
                            iyal::TypePtr fnTy;
                            iyal::SourceLocation declLoc;
                            std::string label;
                            std::string sigDoc;
                            std::vector<std::string> paramLabels;
                            EnclosingScopeInfo scope = findEnclosingScope(
                                it->second.program.get(), static_cast<uint32_t>(line0 + 1), it->second.sema.get());

                            if (!receiverChain.empty()) {
                                iyal::TypePtr baseTy = resolveReceiverChain(receiverChain, it->second, scope, modCache);
                                if (baseTy && baseTy->kind == iyal::TypeKind::MODULE && it->second.sema) {
                                    for (const auto& kv : it->second.sema->getModuleMembers(baseTy.get())) {
                                        if (kv.first == callee) {
                                            fnTy = kv.second.type;
                                            declLoc = kv.second.loc;
                                            break;
                                        }
                                    }
                                } else if (baseTy) {
                                    if (auto mIt = baseTy->methods.find(callee); mIt != baseTy->methods.end()) {
                                        fnTy = mIt->second.funcType;
                                        findMemberDefInAst(it->second.program.get(), baseTy->name, callee, true, declLoc);
                                        if (declLoc.line == 0) {
                                            for (const auto& kv : modCache.parsedModules) {
                                                findMemberDefInAst(kv.second.get(), baseTy->name, callee, true, declLoc);
                                                if (declLoc.line > 0) break;
                                            }
                                        }
                                    }
                                }
                            } else {
                                if (auto sIt = it->second.symbols.find(callee); sIt != it->second.symbols.end()) {
                                    declLoc = sIt->second.loc;
                                    if (sIt->second.type && sIt->second.type->kind == iyal::TypeKind::FUNCTION) {
                                        fnTy = sIt->second.type;
                                    } else if (sIt->second.type && sIt->second.type->kind == iyal::TypeKind::CLASS &&
                                               !sIt->second.type->constructorTypes.empty()) {
                                        fnTy = sIt->second.type->constructorTypes.front();
                                    }
                                }
                            }
                            if (fnTy && fnTy->kind == iyal::TypeKind::FUNCTION) {
                                label = formatTypeSignatureHelp(callee, fnTy, paramLabels);
                            } else if (receiverChain.empty() && it->second.program) {
                                for (const auto& s : it->second.program->declarations) {
                            if (!isDocSourceFile(s->loc.filename, it->second.path)) continue;
                                    if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(s.get());
                                        fn && fn->name == callee) {
                                        label = formatDeclSignature("", callee, fn->params, fn->returnType.get(), false, &paramLabels);
                                        declLoc = fn->loc;
                                        break;
                                    }
                                    if (auto* ext = dynamic_cast<const iyal::ExternDecl*>(s.get());
                                        ext && ext->name == callee) {
                                        label = formatDeclSignature("", callee, ext->params, ext->returnType.get(), ext->isVariadic, &paramLabels);
                                        declLoc = ext->loc;
                                        break;
                                    }
                                }
                            }
                            if (declLoc.line > 0) {
                                sigDoc = extractLeadingDocComment(
                                    getSourceTextForFile(declLoc.filename, it->second.path, it->second.text, modCache),
                                    declLoc.line);
                            }
                            if (label.empty() && (callee == "achidu" || callee == "achiduVari")) {
                                label = callee + "(format : sorgal, ...) : inmai";
                                paramLabels = {"format : sorgal", "..."};
                            } else if (label.empty() && !callee.empty() && callee.back() == '!') {
                                if (callee == "urudhi!") { label = "urudhi!(condition : boolium) : inmai"; paramLabels = {"condition : boolium"}; }
                                else if (callee == "c_sorgal!") { label = "c_sorgal!(s : sorgal) : *ezhuthu"; paramLabels = {"s : sorgal"}; }
                                else if (callee == "sorgal!") { label = "sorgal!(cstr : *ezhuthu) : sorgal"; paramLabels = {"cstr : *ezhuthu"}; }
                                else if (callee == "atomic_load!") { label = "atomic_load!(ptr : *en64) : en64"; paramLabels = {"ptr : *en64"}; }
                                else if (callee == "atomic_store!") { label = "atomic_store!(ptr : *en64, val : en64) : inmai"; paramLabels = {"ptr : *en64", "val : en64"}; }
                                else if (callee == "atomic_add!") { label = "atomic_add!(ptr : *en64, delta : en64) : en64"; paramLabels = {"ptr : *en64", "delta : en64"}; }
                                else if (callee == "atomic_cas!") { label = "atomic_cas!(ptr : *en64, expected : en64, desired : en64) : boolium"; paramLabels = {"ptr : *en64", "expected : en64", "desired : en64"}; }
                                else if (callee == "simd_dot4!") { label = "simd_dot4!(a : v4f32, b : v4f32) : thasam32"; paramLabels = {"a : v4f32", "b : v4f32"}; }
                                else if (callee == "simd_hadd!") { label = "simd_hadd!(v : v4f32) : thasam32"; paramLabels = {"v : v4f32"}; }
                                else if (callee == "asm!") { label = "asm!(template : sorgal, constraints : sorgal, ...) : en64"; paramLabels = {"template : sorgal", "constraints : sorgal", "..."}; }
                                else if (callee == "asm_intel!") { label = "asm_intel!(template : sorgal, constraints : sorgal, ...) : en64"; paramLabels = {"template : sorgal", "constraints : sorgal", "..."}; }
                                else if (callee == "asm_global!") { label = "asm_global!(code : sorgal) : inmai"; paramLabels = {"code : sorgal"}; }
                                else if (callee == "syscall!") { label = "syscall!(nr : en64, ...) : en64"; paramLabels = {"nr : en64", "..."}; }
                                else if (callee == "volatile_load!") { label = "volatile_load!(ptr : *T) : T"; paramLabels = {"ptr : *T"}; }
                                else if (callee == "volatile_store!") { label = "volatile_store!(ptr : *T, val : T) : inmai"; paramLabels = {"ptr : *T", "val : T"}; }
                                else if (callee == "memory_fence!") { label = "memory_fence!() : inmai"; }
                                else if (callee == "cpu_pause!") { label = "cpu_pause!() : inmai"; }
                                else if (callee == "ptr_add!") { label = "ptr_add!(ptr : *T, offset : en64) : *T"; paramLabels = {"ptr : *T", "offset : en64"}; }
                                else if (callee == "ptr_diff!") { label = "ptr_diff!(a : *T, b : *T) : alavu"; paramLabels = {"a : *T", "b : *T"}; }
                                else if (callee == "target_os!") { label = "target_os!() : sorgal"; }
                                else if (callee == "target_arch!") { label = "target_arch!() : sorgal"; }
                                else if (callee == "format!") { label = "format!(fmt : sorgal, ...) : sorgal"; paramLabels = {"fmt : sorgal", "..."}; }
                                else if (callee == "type_name!") { label = "type_name!(TypeOrExpr) : sorgal"; paramLabels = {"TypeOrExpr"}; }
                                else if (callee == "field_count!") { label = "field_count!(TypeOrExpr) : u_alavu"; paramLabels = {"TypeOrExpr"}; }
                                if (auto kwIt = keywordDocs().find(callee); kwIt != keywordDocs().end()) sigDoc = kwIt->second;
                            }
                            if (!label.empty()) {
                                int clampedArg = paramLabels.empty()
                                                     ? 0
                                                     : std::min(argIdx, static_cast<int>(paramLabels.size()) - 1);
                                std::ostringstream soss;
                                soss << "{\"signatures\":[{\"label\":\"" << jsonEscape(label) << "\"";
                                if (!sigDoc.empty()) {
                                    soss << ",\"documentation\":{\"kind\":\"markdown\",\"value\":\"" << jsonEscape(sigDoc) << "\"}";
                                }
                                soss << ",\"parameters\":[";
                                for (size_t i = 0; i < paramLabels.size(); ++i) {
                                    if (i > 0) soss << ",";
                                    soss << "{\"label\":\"" << jsonEscape(paramLabels[i]) << "\"}";
                                }
                                soss << "]}],\"activeSignature\":0,\"activeParameter\":" << clampedArg << "}";
                                sigResult = soss.str();
                            }
                        }
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + sigResult + "}");
        } else if (method == "textDocument/documentSymbol" && !idJson.empty()) {
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << idJson << ",\"result\":[";
            bool firstSym = true;
            if (const JsonVal* params = msg.get("params")) {
                if (const JsonVal* td = params->get("textDocument")) {
                    auto it = docs.find(td->getStr("uri"));
                    if (it != docs.end() && it->second.program) {
                        auto emitSym = [&](auto& selfRef, const std::string& name, const std::string& detail,
                                           int kind, const iyal::SourceLocation& loc,
                                           const std::function<void()>& emitChildren) -> void {
                            if (name.empty() || loc.line == 0) return;
                            (void)selfRef;
                            std::string r = lspRangeJson(loc.line, loc.column, name.size());
                            oss << "{\"name\":\"" << jsonEscape(name) << "\"";
                            if (!detail.empty()) oss << ",\"detail\":\"" << jsonEscape(detail) << "\"";
                            oss << ",\"kind\":" << kind << ",\"range\":" << r << ",\"selectionRange\":" << r;
                            if (emitChildren) {
                                oss << ",\"children\":[";
                                emitChildren();
                                oss << "]";
                            }
                            oss << "}";
                        };
                        if (it->second.program->isModule && !it->second.program->moduleName.empty() &&
                            it->second.program->moduleLoc.line > 0) {
                            firstSym = false;
                            int modKind = it->second.program->isFfiModule ? 11 : 2;
                            std::string modDetail = it->second.program->isFfiModule ? "veliyil thoguppu (FFI module)"
                                                                                    : "thoguppu (Iyal module)";
                            emitSym(emitSym, it->second.program->moduleName, modDetail, modKind,
                                    it->second.program->moduleLoc, nullptr);
                        }
                        for (const auto& s : it->second.program->declarations) {
                            if (!isDocSourceFile(s->loc.filename, it->second.path)) continue;
                            auto nextComma = [&](bool& flag) {
                                if (!flag) oss << ",";
                                flag = false;
                            };
                            if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(s.get())) {
                                nextComma(firstSym);
                                emitSym(emitSym, fn->name, formatFuncSignature(fn->name, fn), 12, fn->loc, nullptr);
                            } else if (auto* ext = dynamic_cast<const iyal::ExternDecl*>(s.get())) {
                                nextComma(firstSym);
                                emitSym(emitSym, ext->name, formatExternSignature(ext->name, ext), 12, ext->loc, nullptr);
                            } else if (auto* st = dynamic_cast<const iyal::StructDecl*>(s.get())) {
                                nextComma(firstSym);
                                emitSym(emitSym, st->name, "kattamaippu", 23, st->loc, [&]() {
                                    bool fc = true;
                                    for (const auto& f : st->fields) {
                                        if (f.loc.line == 0) continue;
                                        if (!fc) oss << ",";
                                        fc = false;
                                        emitSym(emitSym, f.name, typeNodeToDisplay(f.type.get()), 8, f.loc, nullptr);
                                    }
                                });
                            } else if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(s.get())) {
                                nextComma(firstSym);
                                emitSym(emitSym, cls->name, "vaguppu", 5, cls->loc, [&]() {
                                    bool fc = true;
                                    for (const auto& f : cls->fields) {
                                        if (f.loc.line == 0) continue;
                                        if (!fc) oss << ",";
                                        fc = false;
                                        emitSym(emitSym, f.name, typeNodeToDisplay(f.type.get()), 8, f.loc, nullptr);
                                    }
                                    for (const auto& m : cls->methods) {
                                        if (m->loc.line == 0) continue;
                                        if (!fc) oss << ",";
                                        fc = false;
                                        emitSym(emitSym, m->name, formatFuncSignature(m->name, m.get()), 6, m->loc, nullptr);
                                    }
                                });
                            } else if (auto* en = dynamic_cast<const iyal::EnumDecl*>(s.get())) {
                                nextComma(firstSym);
                                emitSym(emitSym, en->name, "pattiyal", 10, en->loc, [&]() {
                                    bool fc = true;
                                    for (const auto& v : en->variants) {
                                        if (v.loc.line == 0) continue;
                                        if (!fc) oss << ",";
                                        fc = false;
                                        emitSym(emitSym, v.name, v.payloadType ? typeNodeToDisplay(v.payloadType.get()) : "", 22, v.loc, nullptr);
                                    }
                                });
                            } else if (auto* ifc = dynamic_cast<const iyal::InterfaceDecl*>(s.get())) {
                                nextComma(firstSym);
                                emitSym(emitSym, ifc->name, "oppu", 11, ifc->loc, [&]() {
                                    bool fc = true;
                                    for (const auto& m : ifc->methods) {
                                        if (m->loc.line == 0) continue;
                                        if (!fc) oss << ",";
                                        fc = false;
                                        emitSym(emitSym, m->name, formatFuncSignature(m->name, m.get()), 6, m->loc, nullptr);
                                    }
                                });
                            } else if (auto* extb = dynamic_cast<const iyal::ExtBlockDecl*>(s.get())) {
                                nextComma(firstSym);
                                emitSym(emitSym, "virivu " + extb->targetName, "virivu", 5, extb->loc, [&]() {
                                    bool fc = true;
                                    for (const auto& m : extb->methods) {
                                        if (m->loc.line == 0) continue;
                                        if (!fc) oss << ",";
                                        fc = false;
                                        emitSym(emitSym, m->name, formatFuncSignature(m->name, m.get()), 6, m->loc, nullptr);
                                    }
                                });
                            } else if (auto* ta = dynamic_cast<const iyal::TypeAliasDecl*>(s.get())) {
                                nextComma(firstSym);
                                emitSym(emitSym, ta->name, typeNodeToDisplay(ta->targetType.get()), 26, ta->loc, nullptr);
                            } else if (auto* vd = dynamic_cast<const iyal::VarDeclStmt*>(s.get())) {
                                nextComma(firstSym);
                                std::string dt = vd->typeAnnotation ? typeNodeToDisplay(vd->typeAnnotation.get())
                                                                    : (vd->isConst ? "maradha" : "edu");
                                emitSym(emitSym, vd->name, dt, vd->isConst ? 14 : 13, vd->loc, nullptr);
                            }
                        }
                    }
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "textDocument/completion" && !idJson.empty()) {
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << idJson << ",\"result\":[";
            bool first = true;
            bool handledDot = false;
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td) {
                    auto it = docs.find(td->getStr("uri"));
                    auto emitItem = [&](const std::string& label, int kind, const std::string& detail,
                                        const std::string& doc = "") {
                        if (!first) oss << ",";
                        first = false;
                        oss << "{\"label\":\"" << jsonEscape(label) << "\",\"kind\":" << kind;
                        if (!detail.empty()) oss << ",\"detail\":\"" << jsonEscape(detail) << "\"";
                        if (!doc.empty()) {
                            oss << ",\"documentation\":{\"kind\":\"markdown\",\"value\":\"" << jsonEscape(doc) << "\"}";
                        }
                        oss << "}";
                    };
                    if (it != docs.end() && pos) {
                        int line0 = pos->getInt("line");
                        int char0 = pos->getInt("character");
                        std::string linePref = linePrefixAt(it->second.text, line0, char0);
                        std::string importMod;
                        bool inBraces = false;
                        bool typingMod = false;
                        if (parseImportLineContext(linePref, importMod, inBraces, typingMod)) {
                            std::unordered_map<std::string, std::string> pkgRoots;
                            auto dirs = collectSearchDirs(it->second.path, exeDir, pkgRoots);
                            if (inBraces) {
                                handledDot = true;
                                auto exports = listModuleExports(importMod, dirs, modCache);
                                for (const auto& ex : exports) {
                                    emitItem(ex.name, ex.completionKind, ex.detail, ex.doc);
                                }
                            } else if (typingMod) {
                                handledDot = true;
                                for (const auto& m : listAvailableModules(dirs)) {
                                    emitItem(m.name, m.isFfi ? 8 : 9, m.isFfi ? "Iyal FFI module" : "Iyal module");
                                }
                            }
                        }
                    }
                    if (!handledDot && it != docs.end() && pos) {
                        int line0 = pos->getInt("line");
                        int char0 = pos->getInt("character");
                        std::vector<std::string> chain;
                        std::string tail;
                        if (extractMemberChainAt(it->second.text, line0, char0, chain, tail, true) && !chain.empty()) {
                            EnclosingScopeInfo scope = findEnclosingScope(
                                it->second.program.get(), static_cast<uint32_t>(line0 + 1), it->second.sema.get());
                            iyal::TypePtr baseTy = resolveReceiverChain(chain, it->second, scope, modCache);
                            if (baseTy) {
                                handledDot = true;
                                if (baseTy->kind == iyal::TypeKind::MODULE && it->second.sema) {
                                    for (const auto& kv : it->second.sema->getModuleMembers(baseTy.get())) {
                                        int kind = kv.second.isType ? 7
                                                 : (kv.second.type && kv.second.type->kind == iyal::TypeKind::FUNCTION ? 3 : 21);
                                        std::string d = extractLeadingDocComment(
                                            getSourceTextForFile(kv.second.loc.filename, it->second.path, it->second.text, modCache),
                                            kv.second.loc.line);
                                        emitItem(kv.first, kind, kv.second.type ? kv.second.type->toString() : "", d);
                                    }
                                } else if (baseTy->kind == iyal::TypeKind::SORGAL) {
                                    emitItem("alavu", 5, "u_alavu", "Byte length of UTF-8 `sorgal` string");
                                    emitItem("ptr", 5, "*ezhuthu", "Pointer to underlying UTF-8 bytes");
                                } else {
                                    if (baseTy->kind == iyal::TypeKind::ARRAY || baseTy->kind == iyal::TypeKind::SLICE) {
                                        emitItem("alavu", 5, "u_alavu", "Element count");
                                    }
                                    for (const auto& f : baseTy->fields) {
                                        emitItem(f.name, 5, f.type ? f.type->toString() : "");
                                    }
                                    for (const auto& m : baseTy->methods) {
                                        emitItem(m.first, 2, m.second.funcType ? m.second.funcType->toString() : "");
                                    }
                                    for (const auto& ev : baseTy->enumVariants) {
                                        emitItem(ev.first, 20, baseTy->name);
                                    }
                                }
                            }
                        }
                    }
                    if (!handledDot) {
                        bool isModDoc = (it != docs.end() && it->second.program && it->second.program->isModule);
                        for (const auto& kw : keywordDocs()) {
                            if (isModDoc && kw.first == "thodakkam") continue;
                            emitItem(kw.first, 14, kw.second);
                        }
                        if (it != docs.end()) {
                            std::unordered_set<std::string> emitted;
                            if (pos) {
                                EnclosingScopeInfo scope = findEnclosingScope(
                                    it->second.program.get(),
                                    static_cast<uint32_t>(pos->getInt("line") + 1),
                                    it->second.sema.get());
                                for (auto lit = scope.locals.rbegin(); lit != scope.locals.rend(); ++lit) {
                                    if (emitted.insert(lit->name).second) {
                                        emitItem(lit->name, 6, lit->typeDisplay);
                                    }
                                }
                            }
                            for (const auto& sym : it->second.symbols) {
                                if (sym.first == "thodakkam") continue;
                                if (!emitted.insert(sym.first).second) continue;
                                int kind = sym.second.isType ? 7
                                         : (sym.second.type && sym.second.type->kind == iyal::TypeKind::FUNCTION ? 3 : 6);
                                std::string detail = sym.second.type ? sym.second.type->toString() : "";
                                std::string d = extractLeadingDocComment(
                                    getSourceTextForFile(sym.second.loc.filename, it->second.path, it->second.text, modCache),
                                    sym.second.loc.line);
                                emitItem(sym.first, kind, detail, d);
                            }
                        }
                    }
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "textDocument/references" && !idJson.empty()) {
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << idJson << ",\"result\":[";
            bool firstRef = true;
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                const JsonVal* ctx = params->get("context");
                bool includeDecl = ctx ? ctx->getBool("includeDeclaration", true) : true;
                if (td && pos) {
                    std::string docUri = td->getStr("uri");
                    auto it = docs.find(docUri);
                    if (it != docs.end()) {
                        ResolvedTarget tgt = resolveTargetAtCursor(
                            it->second, docUri, pos->getInt("line"), pos->getInt("character"), modCache, exeDir);
                        auto occs = collectReferencesForTarget(tgt, docs, modCache, exeDir, includeDecl, false);
                        for (const auto& o : occs) {
                            if (!firstRef) oss << ",";
                            firstRef = false;
                            oss << "{\"uri\":\"" << jsonEscape(o.uri)
                                << "\",\"range\":" << lspRangeJson(o.loc.line, o.loc.column, tgt.name.size()) << "}";
                        }
                    }
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "textDocument/prepareRename" && !idJson.empty()) {
            std::string resultJson = "null";
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td && pos) {
                    std::string docUri = td->getStr("uri");
                    auto it = docs.find(docUri);
                    if (it != docs.end()) {
                        ResolvedTarget tgt = resolveTargetAtCursor(
                            it->second, docUri, pos->getInt("line"), pos->getInt("character"), modCache, exeDir);
                        if (tgt.kind != SymbolTargetKind::None && tgt.cursorTokLoc.line > 0) {
                            resultJson = "{\"range\":" +
                                         lspRangeJson(tgt.cursorTokLoc.line, tgt.cursorTokLoc.column, tgt.name.size()) +
                                         ",\"placeholder\":\"" + jsonEscape(tgt.name) + "\"}";
                        }
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + resultJson + "}");
        } else if (method == "textDocument/rename" && !idJson.empty()) {
            std::string resultJson = "null";
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                std::string newName = params->getStr("newName");
                if (td && pos && isValidIdentName(newName)) {
                    std::string docUri = td->getStr("uri");
                    auto it = docs.find(docUri);
                    if (it != docs.end()) {
                        ResolvedTarget tgt = resolveTargetAtCursor(
                            it->second, docUri, pos->getInt("line"), pos->getInt("character"), modCache, exeDir);
                        if (tgt.kind != SymbolTargetKind::None) {
                            auto occs = collectReferencesForTarget(tgt, docs, modCache, exeDir, true, true);
                            std::unordered_map<std::string, std::vector<iyal::SourceLocation>> byUri;
                            std::vector<std::string> uriOrder;
                            for (const auto& o : occs) {
                                if (byUri.find(o.uri) == byUri.end()) uriOrder.push_back(o.uri);
                                byUri[o.uri].push_back(o.loc);
                            }
                            std::ostringstream woss;
                            woss << "{\"changes\":{";
                            for (size_t ui = 0; ui < uriOrder.size(); ++ui) {
                                if (ui > 0) woss << ",";
                                const std::string& u = uriOrder[ui];
                                woss << "\"" << jsonEscape(u) << "\":[";
                                const auto& locs = byUri[u];
                                for (size_t li = 0; li < locs.size(); ++li) {
                                    if (li > 0) woss << ",";
                                    woss << "{\"range\":"
                                         << lspRangeJson(locs[li].line, locs[li].column, tgt.name.size())
                                         << ",\"newText\":\"" << jsonEscape(newName) << "\"}";
                                }
                                woss << "]";
                            }
                            woss << "}}";
                            resultJson = woss.str();
                        }
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + resultJson + "}");
        } else if (method == "textDocument/inlayHint" && !idJson.empty()) {
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << idJson << ",\"result\":[";
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                if (td) {
                    auto it = docs.find(td->getStr("uri"));
                    if (it != docs.end()) {
                        uint32_t sLine1 = 1;
                        uint32_t eLine1 = 0xFFFFFFFFu;
                        if (const JsonVal* rng = params->get("range")) {
                            if (const JsonVal* st = rng->get("start")) sLine1 = static_cast<uint32_t>(st->getInt("line") + 1);
                            if (const JsonVal* en = rng->get("end")) eLine1 = static_cast<uint32_t>(en->getInt("line") + 1);
                        }
                        std::vector<InlayHintItem> hints;
                        collectInlayHints(it->second, modCache, sLine1, eLine1, hints);
                        for (size_t i = 0; i < hints.size(); ++i) {
                            if (i > 0) oss << ",";
                            uint32_t l0 = hints[i].line1 > 0 ? hints[i].line1 - 1 : 0;
                            uint32_t c0 = byteCol1ToUtf16Col0(it->second.text, hints[i].line1, hints[i].col1);
                            oss << "{\"position\":{\"line\":" << l0 << ",\"character\":" << c0
                                << "},\"label\":\"" << jsonEscape(hints[i].label)
                                << "\",\"kind\":" << hints[i].kind
                                << ",\"paddingLeft\":" << (hints[i].paddingLeft ? "true" : "false")
                                << ",\"paddingRight\":" << (hints[i].paddingRight ? "true" : "false") << "}";
                        }
                    }
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "textDocument/formatting" && !idJson.empty()) {
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << idJson << ",\"result\":[";
            if (const JsonVal* params = msg.get("params")) {
                if (const JsonVal* td = params->get("textDocument")) {
                    auto it = docs.find(td->getStr("uri"));
                    if (it != docs.end()) {
                        const std::string& orig = it->second.text;
                        std::string formatted = iyal::formatIyalSource(orig);
                        if (formatted != orig) {
                            uint32_t endLine0 = 0;
                            uint32_t endChar0 = 0;
                            utf16EndPos(orig, endLine0, endChar0);
                            oss << "{\"range\":{\"start\":{\"line\":0,\"character\":0},"
                                << "\"end\":{\"line\":" << endLine0 << ",\"character\":" << endChar0 << "}},"
                                << "\"newText\":\"" << jsonEscape(formatted) << "\"}";
                        }
                    }
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "workspace/symbol" && !idJson.empty()) {
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << idJson << ",\"result\":[";
            std::string queryLower;
            if (const JsonVal* params = msg.get("params")) {
                queryLower = params->getStr("query");
                for (char& ch : queryLower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            auto matchesQuery = [&](const std::string& name) {
                if (queryLower.empty()) return true;
                std::string nl = name;
                for (char& ch : nl) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                return nl.find(queryLower) != std::string::npos;
            };
            bool firstWs = true;
            size_t emittedCount = 0;
            auto emitWsSym = [&](const std::string& name, int kind, const std::string& container,
                                 const std::string& uri, uint32_t line1, uint32_t col1) {
                if (emittedCount >= 200 || name.empty() || !matchesQuery(name)) return;
                if (!firstWs) oss << ",";
                firstWs = false;
                ++emittedCount;
                oss << "{\"name\":\"" << jsonEscape(name) << "\",\"kind\":" << kind;
                if (!container.empty()) oss << ",\"containerName\":\"" << jsonEscape(container) << "\"";
                oss << ",\"location\":{\"uri\":\"" << jsonEscape(uri) << "\",\"range\":"
                    << lspRangeJson(line1, col1, name.size()) << "}}";
            };
            auto collectFromProg = [&](const iyal::Program* prog, const std::string& uri) {
                if (!prog) return;
                std::string modContainer = prog->moduleName;
                for (const auto& s : prog->declarations) {
                    if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(s.get())) {
                        emitWsSym(fn->name, 12, modContainer, uri, fn->loc.line, fn->loc.column);
                    } else if (auto* ext = dynamic_cast<const iyal::ExternDecl*>(s.get())) {
                        emitWsSym(ext->name, 12, modContainer, uri, ext->loc.line, ext->loc.column);
                    } else if (auto* st = dynamic_cast<const iyal::StructDecl*>(s.get())) {
                        emitWsSym(st->name, 23, modContainer, uri, st->loc.line, st->loc.column);
                    } else if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(s.get())) {
                        emitWsSym(cls->name, 5, modContainer, uri, cls->loc.line, cls->loc.column);
                        for (const auto& m : cls->methods) {
                            emitWsSym(m->name, 6, cls->name, uri, m->loc.line, m->loc.column);
                        }
                    } else if (auto* en = dynamic_cast<const iyal::EnumDecl*>(s.get())) {
                        emitWsSym(en->name, 10, modContainer, uri, en->loc.line, en->loc.column);
                    } else if (auto* ifc = dynamic_cast<const iyal::InterfaceDecl*>(s.get())) {
                        emitWsSym(ifc->name, 11, modContainer, uri, ifc->loc.line, ifc->loc.column);
                    } else if (auto* ta = dynamic_cast<const iyal::TypeAliasDecl*>(s.get())) {
                        emitWsSym(ta->name, 26, modContainer, uri, ta->loc.line, ta->loc.column);
                    } else if (auto* vd = dynamic_cast<const iyal::VarDeclStmt*>(s.get())) {
                        emitWsSym(vd->name, vd->isConst ? 14 : 13, modContainer, uri, vd->loc.line, vd->loc.column);
                    } else if (auto* extb = dynamic_cast<const iyal::ExtBlockDecl*>(s.get())) {
                        for (const auto& m : extb->methods) {
                            emitWsSym(m->name, 6, extb->targetName, uri, m->loc.line, m->loc.column);
                        }
                    }
                }
            };
            for (const auto& kv : docs) {
                collectFromProg(kv.second.program.get(), kv.first);
            }
            for (const auto& kv : modCache.parsedModules) {
                if (isBuiltinStdPath(kv.first, exeDir)) continue;
                bool alreadyOpen = false;
                for (const auto& dkv : docs) {
                    if (sameFilePath(dkv.second.path, kv.first)) { alreadyOpen = true; break; }
                }
                if (!alreadyOpen) {
                    collectFromProg(kv.second.get(), pathToUri(kv.first));
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "textDocument/codeAction" && !idJson.empty()) {
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << idJson << ",\"result\":[";
            bool firstAct = true;
            auto emitAction = [&](const std::string& title, const std::string& kind,
                                  const std::string& docUri, uint32_t sLine0, uint32_t sChar0,
                                  uint32_t eLine0, uint32_t eChar0, const std::string& newText) {
                if (!firstAct) oss << ",";
                firstAct = false;
                oss << "{\"title\":\"" << jsonEscape(title) << "\",\"kind\":\"" << jsonEscape(kind)
                    << "\",\"edit\":{\"changes\":{\"" << jsonEscape(docUri) << "\":[{\"range\":"
                    << "{\"start\":{\"line\":" << sLine0 << ",\"character\":" << sChar0
                    << "},\"end\":{\"line\":" << eLine0 << ",\"character\":" << eChar0 << "}},"
                    << "\"newText\":\"" << jsonEscape(newText) << "\"}]}}}";
            };
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* ctx = params->get("context");
                if (td) {
                    std::string docUri = td->getStr("uri");
                    auto it = docs.find(docUri);
                    if (it != docs.end()) {
                        const auto& tokens = it->second.tokens;
                        if (ctx) {
                            if (const JsonVal* diagsArr = ctx->get("diagnostics");
                                diagsArr && diagsArr->kind == JsonVal::J_ARR) {
                                for (const auto& d : diagsArr->arr) {
                                    std::string dmsg = d.getStr("message");
                                    const JsonVal* rng = d.get("range");
                                    const JsonVal* st = rng ? rng->get("start") : nullptr;
                                    if (!st) continue;
                                    uint32_t dLine1 = static_cast<uint32_t>(st->getInt("line") + 1);

                                    // 1. Unused variable '<name>' -> prefix with '_'
                                    const std::string unusedPref = "Unused variable '";
                                    if (dmsg.rfind(unusedPref, 0) == 0) {
                                        size_t endQ = dmsg.find('\'', unusedPref.size());
                                        if (endQ != std::string::npos) {
                                            std::string varName = dmsg.substr(unusedPref.size(), endQ - unusedPref.size());
                                            if (!varName.empty() && varName[0] != '_') {
                                                iyal::SourceLocation idLoc = findIdentTokenLoc(tokens, varName, dLine1);
                                                if (idLoc.line > 0) {
                                                    emitAction("Prefix '" + varName + "' with '_'", "quickfix",
                                                               docUri, idLoc.line - 1, idLoc.column - 1,
                                                               idLoc.line - 1, idLoc.column - 1, "_");
                                                }
                                            }
                                        }
                                    }

                                    // 2. Immutable 'edu' variable '<name>' -> change 'edu' to 'edu maari'
                                    const std::string immutPref = "Cannot assign to immutable 'edu' variable '";
                                    if (dmsg.rfind(immutPref, 0) == 0) {
                                        size_t endQ = dmsg.find('\'', immutPref.size());
                                        if (endQ != std::string::npos) {
                                            std::string varName = dmsg.substr(immutPref.size(), endQ - immutPref.size());
                                            EnclosingScopeInfo sc = findEnclosingScope(
                                                it->second.program.get(), dLine1, it->second.sema.get());
                                            for (auto lit = sc.locals.rbegin(); lit != sc.locals.rend(); ++lit) {
                                                if (lit->name == varName && lit->loc.line > 0) {
                                                    for (const auto& t : tokens) {
                                                        if (t.loc.line == lit->loc.line &&
                                                            t.kind == iyal::TokenKind::KW_EDU) {
                                                            emitAction("Make '" + varName + "' mutable ('edu maari')",
                                                                       "quickfix", docUri, t.loc.line - 1, t.loc.column - 1,
                                                                       t.loc.line - 1, t.loc.column - 1 + 3, "edu maari");
                                                            break;
                                                        }
                                                    }
                                                    break;
                                                }
                                            }
                                        }
                                    }

                                    // 3. Non-exhaustive 'poruthu' match -> insert 'matravai {}' fallback
                                    if (dmsg.rfind("Non-exhaustive 'poruthu' match", 0) == 0) {
                                        int depth = 0;
                                        bool sawOpen = false;
                                        for (const auto& t : tokens) {
                                            if (t.loc.line < dLine1) continue;
                                            if (t.kind == iyal::TokenKind::LBRACE) {
                                                ++depth;
                                                sawOpen = true;
                                            } else if (t.kind == iyal::TokenKind::RBRACE && sawOpen) {
                                                --depth;
                                                if (depth == 0) {
                                                    emitAction("Add 'matravai { }' fallback arm", "quickfix",
                                                               docUri, t.loc.line - 1, t.loc.column - 1,
                                                               t.loc.line - 1, t.loc.column - 1,
                                                               "    matravai { }\n    ");
                                                    break;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // 4. Offer 'Format document' when source differs from iyal::formatIyalSource
                        std::string formatted = iyal::formatIyalSource(it->second.text);
                        if (formatted != it->second.text) {
                            uint32_t endLine0 = 0;
                            uint32_t endChar0 = 0;
                            utf16EndPos(it->second.text, endLine0, endChar0);
                            emitAction("Format document with iyal-fmt", "source.format",
                                       docUri, 0, 0, endLine0, endChar0, formatted);
                        }
                    }
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "textDocument/documentHighlight" && !idJson.empty()) {
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << idJson << ",\"result\":[";
            bool firstHl = true;
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td && pos) {
                    std::string docUri = td->getStr("uri");
                    auto it = docs.find(docUri);
                    if (it != docs.end()) {
                        ResolvedTarget tgt = resolveTargetAtCursor(
                            it->second, docUri, pos->getInt("line"), pos->getInt("character"), modCache, exeDir);
                        auto occs = collectReferencesForTarget(tgt, docs, modCache, exeDir, true, false);
                        for (const auto& o : occs) {
                            if (o.uri != docUri) continue;
                            bool isDecl = (tgt.declLoc.line == o.loc.line && tgt.declLoc.column == o.loc.column);
                            int hlKind = isWriteOccurrence(it->second.text, o.loc.line, o.loc.column, tgt.name.size(), isDecl) ? 3 : 2;
                            if (!firstHl) oss << ",";
                            firstHl = false;
                            oss << "{\"range\":" << lspRangeJson(o.loc.line, o.loc.column, tgt.name.size())
                                << ",\"kind\":" << hlKind << "}";
                        }
                    }
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "textDocument/foldingRange" && !idJson.empty()) {
            std::string resultJson = "[]";
            if (const JsonVal* params = msg.get("params")) {
                if (const JsonVal* td = params->get("textDocument")) {
                    if (auto it = docs.find(td->getStr("uri")); it != docs.end()) {
                        resultJson = collectFoldingRangesJson(it->second.text);
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + resultJson + "}");
        } else if (method == "textDocument/selectionRange" && !idJson.empty()) {
            std::string resultJson = "[]";
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* positions = params->get("positions");
                if (td && positions && positions->kind == JsonVal::J_ARR) {
                    if (auto it = docs.find(td->getStr("uri")); it != docs.end()) {
                        std::vector<std::pair<int, int>> pts;
                        for (const auto& pv : positions->arr) {
                            pts.emplace_back(pv.getInt("line"), pv.getInt("character"));
                        }
                        resultJson = collectSelectionRangesJson(it->second.text, pts);
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + resultJson + "}");
        } else if (method == "textDocument/semanticTokens/full" && !idJson.empty()) {
            std::string dataJson = "[]";
            if (const JsonVal* params = msg.get("params")) {
                if (const JsonVal* td = params->get("textDocument")) {
                    if (auto it = docs.find(td->getStr("uri")); it != docs.end()) {
                        dataJson = collectSemanticTokensDataJson(it->second);
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":{\"data\":" + dataJson + "}}");
        } else if (method == "textDocument/typeDefinition" && !idJson.empty()) {
            std::string locJson = "null";
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td && pos) {
                    std::string docUri = td->getStr("uri");
                    auto it = docs.find(docUri);
                    if (it != docs.end()) {
                        int line0 = pos->getInt("line");
                        int char0 = pos->getInt("character");
                        std::string word = wordAtPosition(it->second.text, line0, char0);
                        EnclosingScopeInfo scope = findEnclosingScope(
                            it->second.program.get(), static_cast<uint32_t>(line0 + 1), it->second.sema.get());

                        iyal::TypePtr valTy;
                        std::vector<std::string> chain;
                        std::string tail;
                        if (!word.empty() &&
                            extractMemberChainAt(it->second.text, line0, char0, chain, tail, false) &&
                            !tail.empty()) {
                            iyal::TypePtr baseTy = resolveReceiverChain(chain, it->second, scope, modCache);
                            while (baseTy && baseTy->kind == iyal::TypeKind::POINTER) {
                                baseTy = baseTy->elementType;
                            }
                            if (baseTy) {
                                if (baseTy->kind == iyal::TypeKind::MODULE && it->second.sema) {
                                    for (const auto& [mName, mSym] : it->second.sema->getModuleMembers(baseTy.get())) {
                                        if (mName == tail) {
                                            valTy = mSym.type;
                                            break;
                                        }
                                    }
                                } else if (baseTy->fieldIndex.count(tail)) {
                                    valTy = baseTy->fields[baseTy->fieldIndex.at(tail)].type;
                                } else if (baseTy->methods.count(tail)) {
                                    const auto& ft = baseTy->methods.at(tail).funcType;
                                    valTy = (ft && ft->returnType) ? ft->returnType : ft;
                                } else if (baseTy->enumPayloads.count(tail)) {
                                    valTy = baseTy->enumPayloads.at(tail);
                                } else if (baseTy->enumVariants.count(tail)) {
                                    valTy = baseTy;
                                }
                            }
                        }
                        if (!valTy && !word.empty()) {
                            for (auto lit = scope.locals.rbegin(); lit != scope.locals.rend(); ++lit) {
                                if (lit->name == word) {
                                    valTy = lit->type;
                                    break;
                                }
                            }
                        }
                        if (!valTy && !word.empty()) {
                            auto symIt = it->second.symbols.find(word);
                            if (symIt != it->second.symbols.end()) {
                                const auto& st = symIt->second.type;
                                if (st && st->kind == iyal::TypeKind::FUNCTION && !symIt->second.isType && st->returnType) {
                                    valTy = st->returnType;
                                } else {
                                    valTy = st;
                                }
                            }
                        }
                        while (valTy && (valTy->kind == iyal::TypeKind::POINTER ||
                                         valTy->kind == iyal::TypeKind::SLICE ||
                                         valTy->kind == iyal::TypeKind::ARRAY)) {
                            valTy = valTy->elementType;
                        }
                        if (valTy && (valTy->kind == iyal::TypeKind::STRUCT ||
                                      valTy->kind == iyal::TypeKind::CLASS ||
                                      valTy->kind == iyal::TypeKind::ENUM ||
                                      valTy->kind == iyal::TypeKind::INTERFACE)) {
                            std::string typeName = valTy->name;
                            size_t manglePos = typeName.find("__");
                            if (manglePos != std::string::npos) {
                                typeName = typeName.substr(0, manglePos);
                            }
                            auto tIt = it->second.symbols.find(typeName);
                            if (tIt != it->second.symbols.end() && tIt->second.loc.line > 0) {
                                const auto& tloc = tIt->second.loc;
                                std::string targetUri = (tloc.filename == "<input>" || tloc.filename.empty())
                                                            ? docUri
                                                            : pathToUri(tloc.filename);
                                locJson = "{\"uri\":\"" + jsonEscape(targetUri) +
                                          "\",\"range\":" + lspRangeJson(tloc.line, tloc.column, typeName.size()) + "}";
                            }
                        }
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + locJson + "}");
        } else if (method == "textDocument/codeLens" && !idJson.empty()) {
            std::ostringstream oss;
            oss << "{\"jsonrpc\":\"2.0\",\"id\":" << idJson << ",\"result\":[";
            bool firstLens = true;
            if (const JsonVal* params = msg.get("params")) {
                if (const JsonVal* td = params->get("textDocument")) {
                    std::string docUri = td->getStr("uri");
                    if (auto it = docs.find(docUri); it != docs.end() && it->second.program) {
                        for (const auto& s : it->second.program->declarations) {
                            if (!isDocSourceFile(s->loc.filename, it->second.path)) continue;
                            if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(s.get())) {
                                if (fn->name == "thodakkam" && fn->loc.line > 0) {
                                    if (!firstLens) oss << ",";
                                    firstLens = false;
                                    oss << "{\"range\":" << lspRangeJson(fn->loc.line, fn->loc.column, fn->name.size())
                                        << ",\"command\":{\"title\":\"\\u25b6 Run Iyal\",\"command\":\"iyal.runFile\","
                                        << "\"arguments\":[\"" << jsonEscape(docUri) << "\"]}}";
                                }
                            } else if (auto* testD = dynamic_cast<const iyal::TestDecl*>(s.get())) {
                                if (testD->loc.line > 0) {
                                    if (!firstLens) oss << ",";
                                    firstLens = false;
                                    oss << "{\"range\":" << lspRangeJson(testD->loc.line, testD->loc.column, 8)
                                        << ",\"command\":{\"title\":\"\\u25b6 Run Test: " << jsonEscape(testD->name)
                                        << "\",\"command\":\"iyal.testFile\","
                                        << "\"arguments\":[\"" << jsonEscape(docUri) << "\"]}}";
                                }
                            }
                        }
                    }
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "textDocument/linkedEditingRange" && !idJson.empty()) {
            std::string resultJson = "null";
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td && pos) {
                    std::string docUri = td->getStr("uri");
                    auto it = docs.find(docUri);
                    if (it != docs.end()) {
                        ResolvedTarget tgt = resolveTargetAtCursor(
                            it->second, docUri, pos->getInt("line"), pos->getInt("character"), modCache, exeDir);
                        if (tgt.kind == SymbolTargetKind::Local && !tgt.name.empty()) {
                            auto occs = collectReferencesForTarget(tgt, docs, modCache, exeDir, true, true);
                            std::ostringstream rangesOss;
                            rangesOss << "[";
                            bool firstR = true;
                            for (const auto& o : occs) {
                                if (o.uri != docUri) continue;
                                if (!firstR) rangesOss << ",";
                                firstR = false;
                                rangesOss << lspRangeJson(o.loc.line, o.loc.column, tgt.name.size());
                            }
                            rangesOss << "]";
                            if (!firstR) {
                                resultJson = "{\"ranges\":" + rangesOss.str() +
                                             ",\"wordPattern\":\"[A-Za-z_][A-Za-z0-9_]*\"}";
                            }
                        }
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + resultJson + "}");
        } else if (method == "shutdown" && !idJson.empty()) {
            shutdownRequested = true;
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":null}");
        } else if (method == "exit") {
            return shutdownRequested ? 0 : 1;
        }
    }
    return 0;
}
