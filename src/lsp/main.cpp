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

std::string wordAtPosition(const std::string& text, int line0, int char0) {
    int curLine = 0;
    size_t idx = 0;
    while (idx < text.size() && curLine < line0) {
        if (text[idx] == '\n') ++curLine;
        ++idx;
    }
    size_t lineStart = idx;
    size_t target = lineStart + static_cast<size_t>(char0);
    if (target >= text.size()) target = text.empty() ? 0 : text.size() - 1;
    auto isIdent = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };
    if (text.empty() || !isIdent(text[target])) {
        if (target > lineStart && isIdent(text[target - 1])) --target;
        else return "";
    }
    size_t s = target;
    while (s > lineStart && isIdent(text[s - 1])) --s;
    size_t e = target;
    while (e < text.size() && isIdent(text[e])) ++e;
    return text.substr(s, e - s);
}

struct DocState {
    std::string text;
    std::string path;
    std::unordered_map<std::string, iyal::Symbol> symbols;
    std::shared_ptr<iyal::SemanticAnalyzer> sema;
    std::shared_ptr<iyal::Program> program;
};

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

std::string dotPrefixBeforeCursor(const std::string& text, int line0, int char0) {
    int curLine = 0;
    size_t idx = 0;
    while (idx < text.size() && curLine < line0) {
        if (text[idx] == '\n') ++curLine;
        ++idx;
    }
    size_t cursor = idx + static_cast<size_t>(std::max(0, char0));
    if (cursor > text.size()) cursor = text.size();
    auto isIdent = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };
    // Skip any partially typed member identifier
    size_t pos = cursor;
    while (pos > idx && isIdent(text[pos - 1])) --pos;
    if (pos == idx || text[pos - 1] != '.') return "";
    size_t dotPos = pos - 1;
    size_t endBase = dotPos;
    size_t startBase = endBase;
    while (startBase > idx && isIdent(text[startBase - 1])) --startBase;
    if (startBase == endBase) return "";
    return text.substr(startBase, endBase - startBase);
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
                        exports.push_back({fn->name, 3, formatFuncSignature(fn->name, fn), fn->loc});
                    }
                }
            }
            return exports;
        }
    }

    if (!prog) return exports;
    for (const auto& s : prog->declarations) {
        if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(s.get())) {
            if (fn->isPublic && fn->name != "thodakkam") {
                exports.push_back({fn->name, 3, formatFuncSignature(fn->name, fn), fn->loc});
            }
        } else if (auto* ext = dynamic_cast<const iyal::ExternDecl*>(s.get())) {
            if (ext->isPublic) {
                exports.push_back({ext->name, 3, formatExternSignature(ext->name, ext), ext->loc});
            }
        } else if (auto* st = dynamic_cast<const iyal::StructDecl*>(s.get())) {
            if (st->isPublic) exports.push_back({st->name, 22, "vagai " + st->name + " kattamaippu", st->loc});
        } else if (auto* cls = dynamic_cast<const iyal::ClassDecl*>(s.get())) {
            if (cls->isPublic) exports.push_back({cls->name, 7, "vagai " + cls->name + " vaguppu", cls->loc});
        } else if (auto* en = dynamic_cast<const iyal::EnumDecl*>(s.get())) {
            if (en->isPublic) exports.push_back({en->name, 13, "vagai " + en->name + " pattiyal", en->loc});
        } else if (auto* iface = dynamic_cast<const iyal::InterfaceDecl*>(s.get())) {
            if (iface->isPublic) exports.push_back({iface->name, 8, "vagai " + iface->name + " oppu", iface->loc});
        } else if (auto* vd = dynamic_cast<const iyal::VarDeclStmt*>(s.get())) {
            if (vd->isPublic) {
                std::string tStr = vd->typeAnnotation ? typeNodeToDisplay(vd->typeAnnotation.get()) : "maradha";
                exports.push_back({vd->name, 21, vd->name + " : " + tStr, vd->loc});
            }
        }
    }
    if (modName == "io") {
        exports.push_back({"achidu", 3, "Built-in inline formatter", {}});
        exports.push_back({"achiduVari", 3, "Built-in line formatter", {}});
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

bool extractImportHeaderInfo(const std::string& text, std::string& outModName, size_t& outAfterModPos) {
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

std::string extractImportModFromFullLine(const std::string& fullLine) {
    std::string modName;
    size_t afterMod = 0;
    return extractImportHeaderInfo(fullLine, modName, afterMod) ? modName : "";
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

    std::unordered_map<std::string, std::string> pkgRoots;
    auto searchDirs = collectSearchDirs(filePath, exeDir, pkgRoots);

    auto fe = iyal::runFrontendPipeline(
        text, filePath, searchDirs, &modCache, true, pkgRoots);
    if (fe.sema && !fe.sema->allDeclaredSymbols().empty()) {
        state.symbols = fe.sema->allDeclaredSymbols();
        state.sema = std::shared_ptr<iyal::SemanticAnalyzer>(std::move(fe.sema));
    } else {
        state.symbols = std::move(prevState.symbols);
        state.sema = std::move(prevState.sema);
    }
    if (fe.program && (fe.program->isModule || !fe.program->declarations.empty())) {
        state.program = std::shared_ptr<iyal::Program>(std::move(fe.program));
    } else {
        state.program = std::move(prevState.program);
    }

    std::vector<DiagItem> diags;
    diags.reserve(fe.diagnostics.size());
    for (const auto& d : fe.diagnostics) {
        diags.push_back({d.loc.line, d.loc.column, d.loc.length, d.message, d.isWarning ? 2 : 1});
    }
    docs[uri] = std::move(state);

    std::ostringstream oss;
    oss << "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\""
        << jsonEscape(uri) << "\",\"diagnostics\":[";
    for (size_t i = 0; i < diags.size(); ++i) {
        if (i > 0) oss << ",";
        uint32_t l0 = diags[i].line > 0 ? diags[i].line - 1 : 0;
        uint32_t c0 = diags[i].col > 0 ? diags[i].col - 1 : 0;
        size_t c1 = c0 + (diags[i].len > 0 ? diags[i].len : 1);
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
        {"sutri", "Infinite loop (`sutri { ... }`)"},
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
        {"asm!", "Inline assembly block (`asm!(\"nop\")`)"}
    };
    return docs;
}

bool findCallContextAt(const std::string& text, int line0, int char0,
                       std::string& outCallee, std::string& outReceiver, int& outArgIndex) {
    outCallee.clear();
    outReceiver.clear();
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
            // Walk back out of string literal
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
    size_t calleeEnd = pos;
    while (pos > 0 && isIdent(text[pos - 1])) --pos;
    if (pos == calleeEnd) return false;
    outCallee = text.substr(pos, calleeEnd - pos);

    while (pos > 0 && std::isspace(static_cast<unsigned char>(text[pos - 1]))) --pos;
    if (pos > 0 && text[pos - 1] == '.') {
        --pos;
        while (pos > 0 && std::isspace(static_cast<unsigned char>(text[pos - 1]))) --pos;
        size_t recvEnd = pos;
        while (pos > 0 && isIdent(text[pos - 1])) --pos;
        if (pos < recvEnd) outReceiver = text.substr(pos, recvEnd - pos);
    }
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

std::string lspRangeJson(uint32_t line1, uint32_t col1, uint32_t len) {
    uint32_t l0 = line1 > 0 ? line1 - 1 : 0;
    uint32_t c0 = col1 > 0 ? col1 - 1 : 0;
    return "{\"start\":{\"line\":" + std::to_string(l0) +
           ",\"character\":" + std::to_string(c0) +
           "},\"end\":{\"line\":" + std::to_string(l0) +
           ",\"character\":" + std::to_string(c0 + std::max<uint32_t>(1, len)) + "}}";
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
        } else if (method == "textDocument/hover" && !idJson.empty()) {
            std::string content;
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td && pos) {
                    auto it = docs.find(td->getStr("uri"));
                    if (it != docs.end()) {
                        int line0 = pos->getInt("line");
                        int char0 = pos->getInt("character");
                        std::string word = wordAtPosition(it->second.text, line0, char0);
                        std::string fullLine;
                        linePrefixAt(it->second.text, line0, char0, &fullLine);
                        std::string importMod = extractImportModFromFullLine(fullLine);

                        if (it->second.program && it->second.program->isModule &&
                            !word.empty() && word == it->second.program->moduleName &&
                            line0 + 1 == static_cast<int>(it->second.program->moduleLoc.line)) {
                            std::string hdr = (it->second.program->isFfiModule ? "veliyil thoguppu " : "thoguppu ") +
                                              it->second.program->moduleName + ";";
                            content = "```iyal\n" + hdr + "\n```\n\n" +
                                      (it->second.program->isFfiModule ? "C FFI Module" : "Iyal Module");
                        } else if (auto symIt = it->second.symbols.find(word); symIt != it->second.symbols.end()) {
                            std::string sig = symIt->second.name + " : " +
                                              (symIt->second.type ? symIt->second.type->toString() : "?");
                            content = "```iyal\n" + sig + "\n```";
                            if (!symIt->second.loc.filename.empty() && symIt->second.loc.filename != "<input>") {
                                std::error_code ec;
                                bool sameFile = fs::equivalent(fs::path(symIt->second.loc.filename),
                                                               fs::path(it->second.path), ec);
                                if (ec) {
                                    sameFile = (symIt->second.loc.filename == it->second.path);
                                }
                                if (!sameFile) {
                                    content += "\n\nDefined in `" +
                                               fs::path(symIt->second.loc.filename).filename().string() +
                                               ":" + std::to_string(symIt->second.loc.line) + "`";
                                }
                            }
                        } else if (!importMod.empty() && !word.empty()) {
                            std::unordered_map<std::string, std::string> pkgRoots;
                            auto dirs = collectSearchDirs(it->second.path, exeDir, pkgRoots);
                            std::string modFilePath;
                            auto exports = listModuleExports(importMod, dirs, modCache, &modFilePath);
                            if (word == importMod && !modFilePath.empty()) {
                                bool isFfiMod = false;
                                probeModuleHeader(fs::path(modFilePath), isFfiMod);
                                content = "```iyal\nserku " + importMod + ";\n```\n\n" +
                                          std::string(isFfiMod ? "FFI Module `" : "Module `") +
                                          fs::path(modFilePath).filename().string() + "` (" +
                                          std::to_string(exports.size()) + " exports)";
                            } else {
                                for (const auto& ex : exports) {
                                    if (ex.name == word) {
                                        content = "```iyal\n" + ex.detail + "\n```\n\nFrom module `" + importMod + "`";
                                        break;
                                    }
                                }
                            }
                        }
                        if (content.empty()) {
                            if (auto kwIt = keywordDocs().find(word); kwIt != keywordDocs().end()) {
                                content = kwIt->second;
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
                    auto it = docs.find(td->getStr("uri"));
                    if (it != docs.end()) {
                        int line0 = pos->getInt("line");
                        int char0 = pos->getInt("character");
                        std::string word = wordAtPosition(it->second.text, line0, char0);
                        auto symIt = it->second.symbols.find(word);
                        if (symIt != it->second.symbols.end() && symIt->second.loc.line > 0) {
                            const auto& loc = symIt->second.loc;
                            std::string targetUri = (loc.filename == "<input>" || loc.filename.empty())
                                                        ? td->getStr("uri")
                                                        : pathToUri(loc.filename);
                            locJson = "{\"uri\":\"" + jsonEscape(targetUri) +
                                      "\",\"range\":" + lspRangeJson(loc.line, loc.column, word.size()) + "}";
                        } else if (!word.empty()) {
                            std::string fullLine;
                            linePrefixAt(it->second.text, line0, char0, &fullLine);
                            std::string importMod = extractImportModFromFullLine(fullLine);
                            if (!importMod.empty()) {
                                std::unordered_map<std::string, std::string> pkgRoots;
                                auto dirs = collectSearchDirs(it->second.path, exeDir, pkgRoots);
                                std::string modFilePath;
                                auto exports = listModuleExports(importMod, dirs, modCache, &modFilePath);
                                if (!modFilePath.empty()) {
                                    if (word == importMod) {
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
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + locJson + "}");
        } else if (method == "textDocument/signatureHelp" && !idJson.empty()) {
            std::string sigResult = "null";
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* pos = params->get("position");
                if (td && pos) {
                    auto it = docs.find(td->getStr("uri"));
                    if (it != docs.end()) {
                        std::string callee, receiver;
                        int argIdx = 0;
                        if (findCallContextAt(it->second.text, pos->getInt("line"), pos->getInt("character"),
                                              callee, receiver, argIdx)) {
                            iyal::TypePtr fnTy;
                            std::string label;
                            std::vector<std::string> paramLabels;
                            if (!receiver.empty()) {
                                auto rIt = it->second.symbols.find(receiver);
                                iyal::TypePtr baseTy;
                                if (rIt != it->second.symbols.end() && rIt->second.type) baseTy = rIt->second.type;
                                else if (it->second.sema) baseTy = it->second.sema->lookupValueType(receiver);
                                if (baseTy && baseTy->kind == iyal::TypeKind::POINTER) baseTy = baseTy->elementType;
                                if (baseTy && baseTy->kind == iyal::TypeKind::MODULE && it->second.sema) {
                                    for (const auto& kv : it->second.sema->getModuleMembers(baseTy.get())) {
                                        if (kv.first == callee) {
                                            fnTy = kv.second.type;
                                            break;
                                        }
                                    }
                                } else if (baseTy) {
                                    if (auto mIt = baseTy->methods.find(callee); mIt != baseTy->methods.end()) {
                                        fnTy = mIt->second.funcType;
                                    }
                                }
                            } else {
                                if (auto sIt = it->second.symbols.find(callee); sIt != it->second.symbols.end()) {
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
                            } else if (receiver.empty() && it->second.program) {
                                for (const auto& s : it->second.program->declarations) {
                                    if (auto* fn = dynamic_cast<const iyal::FuncDecl*>(s.get());
                                        fn && fn->name == callee) {
                                        label = formatDeclSignature("", callee, fn->params, fn->returnType.get(), false, &paramLabels);
                                        break;
                                    }
                                    if (auto* ext = dynamic_cast<const iyal::ExternDecl*>(s.get());
                                        ext && ext->name == callee) {
                                        label = formatDeclSignature("", callee, ext->params, ext->returnType.get(), ext->isVariadic, &paramLabels);
                                        break;
                                    }
                                }
                            }
                            if (label.empty() && (callee == "achidu" || callee == "achiduVari")) {
                                label = callee + "(format : sorgal, ...) : inmai";
                                paramLabels = {"format : sorgal", "..."};
                            }
                            if (!label.empty()) {
                                int clampedArg = paramLabels.empty()
                                                     ? 0
                                                     : std::min(argIdx, static_cast<int>(paramLabels.size()) - 1);
                                std::ostringstream soss;
                                soss << "{\"signatures\":[{\"label\":\"" << jsonEscape(label)
                                     << "\",\"parameters\":[";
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
                    auto emitItem = [&](const std::string& label, int kind, const std::string& detail) {
                        if (!first) oss << ",";
                        first = false;
                        oss << "{\"label\":\"" << jsonEscape(label) << "\",\"kind\":" << kind;
                        if (!detail.empty()) oss << ",\"detail\":\"" << jsonEscape(detail) << "\"";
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
                                    emitItem(ex.name, ex.completionKind, ex.detail);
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
                        std::string prefix = dotPrefixBeforeCursor(
                            it->second.text, pos->getInt("line"), pos->getInt("character"));
                        if (!prefix.empty()) {
                            auto symIt = it->second.symbols.find(prefix);
                            iyal::TypePtr baseTy;
                            if (symIt != it->second.symbols.end() && symIt->second.type) {
                                baseTy = symIt->second.type;
                            } else if (it->second.sema) {
                                baseTy = it->second.sema->lookupType(prefix);
                                if (!baseTy) baseTy = it->second.sema->lookupValueType(prefix);
                            }
                            if (baseTy && baseTy->kind == iyal::TypeKind::POINTER) {
                                baseTy = baseTy->elementType;
                            }
                            if (baseTy) {
                                handledDot = true;
                                if (baseTy->kind == iyal::TypeKind::MODULE && it->second.sema) {
                                    for (const auto& kv : it->second.sema->getModuleMembers(baseTy.get())) {
                                        int kind = kv.second.isType ? 7
                                                 : (kv.second.type && kv.second.type->kind == iyal::TypeKind::FUNCTION ? 3 : 21);
                                        emitItem(kv.first, kind, kv.second.type ? kv.second.type->toString() : "");
                                    }
                                } else {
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
                            for (const auto& sym : it->second.symbols) {
                                if (sym.first == "thodakkam") continue;
                                int kind = sym.second.isType ? 7
                                         : (sym.second.type && sym.second.type->kind == iyal::TypeKind::FUNCTION ? 3 : 6);
                                std::string detail = sym.second.type ? sym.second.type->toString() : "";
                                emitItem(sym.first, kind, detail);
                            }
                        }
                    }
                }
            }
            oss << "]}";
            sendLspMessage(oss.str());
        } else if (method == "shutdown" && !idJson.empty()) {
            shutdownRequested = true;
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":null}");
        } else if (method == "exit") {
            return shutdownRequested ? 0 : 1;
        }
    }
    return 0;
}
