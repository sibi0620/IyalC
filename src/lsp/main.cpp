#include "semantics/Frontend.hpp"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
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

std::string uriToPath(const std::string& uri) {
    std::string p = uri;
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
};

void discoverWorkspaceManifest(const std::string& filePath,
                               std::vector<std::string>& searchDirs,
                               std::unordered_map<std::string, std::string>& pkgRoots) {
    if (filePath.empty() || filePath == "<input>") return;
    std::error_code ec;
    fs::path dir = fs::weakly_canonical(fs::path(filePath), ec).parent_path();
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

void analyzeAndPublish(const std::string& uri, const std::string& text,
                       std::unordered_map<std::string, DocState>& docs,
                       iyal::ModuleCache& modCache) {
    std::string filePath = uriToPath(uri);
    DocState state;
    state.text = text;
    state.path = filePath;

    std::vector<std::string> extraDirs;
    std::unordered_map<std::string, std::string> pkgRoots;
    discoverWorkspaceManifest(filePath, extraDirs, pkgRoots);

    auto fe = iyal::runFrontendPipeline(
        text, filePath, iyal::buildDefaultSearchDirs({}, extraDirs), &modCache, true, pkgRoots);
    if (!fe.hasErrors && fe.sema) {
        state.symbols = fe.sema->allDeclaredSymbols();
        state.sema = std::shared_ptr<iyal::SemanticAnalyzer>(std::move(fe.sema));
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
        {"thodakkam", "Program entry point (`seyal thodakkam() : en`)"},
        {"vagai", "User-defined type (`kattamaippu` struct, `pattiyal` enum, `vaguppu` class, `oppu` interface)"},
        {"vaguppu", "Class with `pothu:`/`thani:`, `uruvakku()`, `azhi()` destructor, and methods"},
        {"oppu", "Interface / trait contract (`vagai Name oppu { seyal ...; }`)"},
        {"pattiyal", "Enum or tagged union (`vagai Mudivu<T, E> pattiyal { Ok(T), Err(E) }`)"},
        {"edu", "Variable declaration (`edu x := 10;` or `edu maari x : en = 0;`)"},
        {"thiruppu", "Return statement"},
        {"mudivil", "Scope-exit deferred statement"},
        {"azhi", "Automatic RAII destructor method inside a `vaguppu`"},
        {"virivu", "Extension method / operator block for an existing struct or class"},
        {"achidu", "Built-in inline formatter (`achidu(\"x=%\", x)`)"},
        {"achiduVari", "Built-in line formatter with trailing newline (`achiduVari($\"x={x}\")`)"},
        {"kattamaippu", "Product / struct type declaration"},
        {"poruthu", "Pattern / value match with multi-pattern, range, and `@(guard)` arms"},
        {"ovvondraga", "Collection / range iteration (`ovvondraga x ul 0..10 { ... }`)"},
        {"veliyil", "External C/ABI declaration or grouped block"},
        {"sothanai", "Built-in unit test block executed via `iyalc test`"},
        {"urudhi!", "Built-in unit test assertion macro"},
        {"v4f32", "4-lane 32-bit float SIMD vector (`v4f32!(1.0, 2.0, 3.0, 4.0)`)"},
        {"v4f64", "4-lane 64-bit float SIMD vector"},
        {"v4i32", "4-lane 32-bit signed integer SIMD vector"},
        {"sorgal", "Modern length-tracked UTF-8 string `{ data, alavu }`"}
    };
    return docs;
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
                               "\"completionProvider\":{\"triggerCharacters\":[\".\",\":\"]}},"
                               "\"serverInfo\":{\"name\":\"iyal-lsp\",\"version\":\"" IYAL_VERSION "\"}}}";
            sendLspMessage(resp);
        } else if (method == "textDocument/didOpen") {
            if (const JsonVal* params = msg.get("params")) {
                if (const JsonVal* td = params->get("textDocument")) {
                    analyzeAndPublish(td->getStr("uri"), td->getStr("text"), docs, modCache);
                }
            }
        } else if (method == "textDocument/didChange") {
            if (const JsonVal* params = msg.get("params")) {
                const JsonVal* td = params->get("textDocument");
                const JsonVal* changes = params->get("contentChanges");
                if (td && changes && changes->kind == JsonVal::J_ARR && !changes->arr.empty()) {
                    analyzeAndPublish(td->getStr("uri"), changes->arr.back().getStr("text"), docs, modCache);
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
                        std::string word = wordAtPosition(
                            it->second.text, pos->getInt("line"), pos->getInt("character"));
                        if (auto symIt = it->second.symbols.find(word); symIt != it->second.symbols.end()) {
                            content = "```iyal\n" + symIt->second.name + " : " +
                                      (symIt->second.type ? symIt->second.type->toString() : "?") + "\n```";
                        } else if (auto kwIt = keywordDocs().find(word); kwIt != keywordDocs().end()) {
                            content = kwIt->second;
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
                        std::string word = wordAtPosition(
                            it->second.text, pos->getInt("line"), pos->getInt("character"));
                        auto symIt = it->second.symbols.find(word);
                        if (symIt != it->second.symbols.end() && symIt->second.loc.line > 0) {
                            const auto& loc = symIt->second.loc;
                            uint32_t l0 = loc.line - 1;
                            uint32_t c0 = loc.column > 0 ? loc.column - 1 : 0;
                            std::string targetUri = (loc.filename == "<input>" || loc.filename.empty())
                                                        ? td->getStr("uri")
                                                        : pathToUri(loc.filename);
                            locJson = "{\"uri\":\"" + jsonEscape(targetUri) +
                                      "\",\"range\":{\"start\":{\"line\":" + std::to_string(l0) +
                                      ",\"character\":" + std::to_string(c0) +
                                      "},\"end\":{\"line\":" + std::to_string(l0) +
                                      ",\"character\":" + std::to_string(c0 + word.size()) + "}}}";
                        }
                    }
                }
            }
            sendLspMessage("{\"jsonrpc\":\"2.0\",\"id\":" + idJson + ",\"result\":" + locJson + "}");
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
                    if (it != docs.end() && pos) {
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
                                auto emitItem = [&](const std::string& label, int kind, const std::string& detail) {
                                    if (!first) oss << ",";
                                    first = false;
                                    oss << "{\"label\":\"" << jsonEscape(label) << "\",\"kind\":" << kind;
                                    if (!detail.empty()) oss << ",\"detail\":\"" << jsonEscape(detail) << "\"";
                                    oss << "}";
                                };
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
                        for (const auto& kw : keywordDocs()) {
                            if (!first) oss << ",";
                            first = false;
                            oss << "{\"label\":\"" << jsonEscape(kw.first) << "\",\"kind\":14}";
                        }
                        if (it != docs.end()) {
                            for (const auto& sym : it->second.symbols) {
                                if (!first) oss << ",";
                                first = false;
                                int kind = sym.second.isType ? 7 : 6;
                                std::string detail = sym.second.type ? sym.second.type->toString() : "";
                                oss << "{\"label\":\"" << jsonEscape(sym.first) << "\",\"kind\":" << kind;
                                if (!detail.empty()) {
                                    oss << ",\"detail\":\"" << jsonEscape(detail) << "\"";
                                }
                                oss << "}";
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
