#include "codegen/CodeGen.hpp"
#include "diagnostics/DiagnosticEngine.hpp"
#include "semantics/Frontend.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string readFile(const std::string& path, bool& ok) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        ok = false;
        return "";
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    ok = true;
    return oss.str();
}

void printUsage() {
    std::cout << "Usage: iyalc <input.iyal|command> [options]\n"
              << "Commands:\n"
              << "  init [name]       Initialize a new Iyal project (creates iyal.toml)\n"
              << "  build             Build the current project from iyal.toml\n"
              << "  run [-- args...]  Execute the current project from iyal.toml\n"
              << "  test [file|dir]   Discover and run 'sothanai' unit tests\n"
              << "  clean             Remove .iyal-cache and build artifacts in current project\n"
              << "  fmt [args...]     Run iyal-fmt code formatter\n"
              << "Options:\n"
              << "  -o <file>         Output file path\n"
              << "  -l <lib>          Link external C/system library (also '-lfoo')\n"
              << "  -L <dir>          Add library search directory (also '-Ldir')\n"
              << "  --target <triple> Cross-compilation target triple (e.g. x86_64-linux-gnu)\n"
              << "  --emit-llvm       Emit LLVM IR (.ll)\n"
              << "  -c                Emit object file (.o/.obj)\n"
              << "  -g                Emit DWARF debug information\n"
              << "  --run             Execute directly in memory via LLVM ORC JIT\n"
              << "  --test            Compile or execute 'sothanai' test blocks\n"
              << "  --repl            Start an interactive Iyal REPL session\n"
              << "  --cache           Enable incremental object file caching (.iyal-cache)\n"
              << "  --cache-dir <dir> Custom incremental object cache directory\n"
              << "  -O0|-O1|-O2|-O3   Optimization level (default: -O0)\n"
              << "  -h, --help        Show this help\n";
}

uint64_t fnv1aUpdate(uint64_t h, const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= bytes[i];
        h *= 1099511628211ULL;
    }
    return h;
}

std::string computeBuildHash(const std::string& entryPath,
                             const std::string& entrySource,
                             const std::unordered_set<std::string>& loadedFiles,
                             iyal::OptLevel optLevel,
                             bool emitDebug,
                             bool testMode,
                             const std::string& targetTriple) {
    uint64_t h = 14695981039346656037ULL;
    const char* ver = "iyal-0.9.0";
    h = fnv1aUpdate(h, ver, 10);
    int opt = static_cast<int>(optLevel);
    h = fnv1aUpdate(h, &opt, sizeof(opt));
    h = fnv1aUpdate(h, &emitDebug, sizeof(emitDebug));
    h = fnv1aUpdate(h, &testMode, sizeof(testMode));
    h = fnv1aUpdate(h, targetTriple.data(), targetTriple.size());
    h = fnv1aUpdate(h, entryPath.data(), entryPath.size());
    h = fnv1aUpdate(h, entrySource.data(), entrySource.size());

    std::vector<std::string> sorted(loadedFiles.begin(), loadedFiles.end());
    std::sort(sorted.begin(), sorted.end());
    for (const auto& f : sorted) {
        h = fnv1aUpdate(h, f.data(), f.size());
        bool ok = false;
        std::string content = readFile(f, ok);
        if (ok) h = fnv1aUpdate(h, content.data(), content.size());
    }
    std::ostringstream oss;
    oss << std::hex << h;
    return oss.str();
}

int runRepl() {
    std::cout << "Iyal v0.8.0 Interactive REPL (LLVM ORC JIT). Type ':quit' to exit, ':clear' to reset.\n";
    std::string accumulatedDefs;
    std::string line;
    std::string buffer;
    int braceDepth = 0;

    iyal::ModuleCache replModCache;
    while (true) {
        std::cout << (braceDepth > 0 ? "...> " : "iyal> ") << std::flush;
        if (!std::getline(std::cin, line)) break;
        if (braceDepth == 0) {
            if (line == ":quit" || line == ":exit") break;
            if (line == ":clear") {
                accumulatedDefs.clear();
                std::cout << "(cleared)\n";
                continue;
            }
            if (line.empty()) continue;
        }

        for (char c : line) {
            if (c == '{') braceDepth++;
            else if (c == '}' && braceDepth > 0) braceDepth--;
        }
        buffer += line + "\n";
        if (braceDepth > 0) continue;

        std::string snippet = buffer;
        buffer.clear();

        auto startsWith = [&](const std::string& prefix) {
            size_t pos = snippet.find_first_not_of(" \t\r\n");
            return pos != std::string::npos && snippet.compare(pos, prefix.size(), prefix) == 0;
        };

        bool isTopDecl = startsWith("seyal ") || startsWith("vagai ") || startsWith("edu ") ||
                         startsWith("maradha ") || startsWith("seku ") || startsWith("veliyil ");

        std::string progSrc = accumulatedDefs + "\n";
        if (isTopDecl) {
            progSrc += snippet + "\nseyal thodakkam() : en { thiruppu 0; }\n";
        } else {
            std::string trimmed = snippet;
            while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r' || trimmed.back() == ' ')) {
                trimmed.pop_back();
            }
            if (!trimmed.empty() && (trimmed.back() == ';' || trimmed.back() == '}')) {
                progSrc += "seyal thodakkam() : en {\n" + snippet + "\nthiruppu 0;\n}\n";
            } else {
                progSrc += "seyal thodakkam() : en { thiruppu (" + trimmed + ") aaga en; }\n";
            }
        }

        iyal::DiagnosticEngine diag(progSrc);
        auto fe = iyal::runFrontendPipeline(
            progSrc, (fs::current_path() / "repl.iyal").string(),
            iyal::buildDefaultSearchDirs(), &replModCache, false);
        for (const auto& d : fe.diagnostics) {
            if (!d.isWarning) diag.reportError(d.loc, d.message, d.hint);
        }
        if (diag.hasErrors()) {
            diag.printAll(std::cerr);
            continue;
        }
        iyal::CodeGen cg(*fe.sema, "repl_mod");
        if (!cg.generate(*fe.program)) {
            for (const auto& e : cg.errors()) std::cerr << "CodeGen error: " << e << "\n";
            continue;
        }
        std::string jitErr;
        int rc = cg.runJIT({"iyalc"}, jitErr);
        if (!jitErr.empty()) {
            std::cerr << "JIT error: " << jitErr << "\n";
        } else if (isTopDecl) {
            accumulatedDefs += snippet + "\n";
        } else {
            std::cout << "=> " << rc << "\n";
        }
    }
    return 0;
}

struct CompileOptions {
    std::string inputPath;
    std::string outputPath;
    std::string cacheDir = ".iyal-cache";
    std::string targetTriple;
    bool emitLLVM = false;
    bool emitObj = false;
    bool emitDebug = false;
    bool runJitMode = false;
    bool testMode = false;
    bool useCache = false;
    std::vector<std::string> runArgs;
    std::vector<std::string> extraSearchDirs;
    std::vector<std::string> libDirs;
    std::vector<std::string> libs;
    iyal::OptLevel optLevel = iyal::OptLevel::O0;
};

int compileOrRunFile(const CompileOptions& opts, const fs::path& exeDir,
                     iyal::ModuleCache* modCache = nullptr) {
    bool ok = false;
    std::string source = readFile(opts.inputPath, ok);
    if (!ok) {
        std::cerr << "Error: failed to read '" << opts.inputPath << "'\n";
        return 1;
    }

    iyal::DiagnosticEngine diag(source);
    auto searchDirs = iyal::buildDefaultSearchDirs(exeDir, opts.extraSearchDirs);

    iyal::Lexer lexer(source, opts.inputPath);
    auto tokens = lexer.tokenizeAll();
    for (const auto& e : lexer.errors()) {
        diag.reportError(e.loc, e.message);
    }

    iyal::Parser parser(std::move(tokens));
    auto program = parser.parseProgram();
    for (const auto& e : parser.errors()) {
        diag.reportError(e.loc, e.message, e.hint);
    }

    iyal::ModuleLoader loader(searchDirs, modCache);
    if (!diag.hasErrors()) {
        if (!loader.resolveImports(*program, opts.inputPath)) {
            for (const auto& e : loader.errors()) {
                diag.reportError(e.loc, e.message);
            }
        }
    }

    std::string cachedObjPath;
    bool cacheHit = false;
    if (opts.useCache && !diag.hasErrors() && !opts.emitLLVM && !opts.runJitMode) {
        std::string h = computeBuildHash(opts.inputPath, source, loader.loadedFiles(),
                                         opts.optLevel, opts.emitDebug, opts.testMode, opts.targetTriple);
        std::error_code ec;
        fs::create_directories(opts.cacheDir, ec);
        cachedObjPath = (fs::path(opts.cacheDir) / (h + ".o")).string();
        if (fs::exists(cachedObjPath, ec)) {
            cacheHit = true;
        }
    }

    std::string objToLink;
    std::string tmpObj;
    std::unique_ptr<iyal::CodeGen> cgPtr;

    if (!cacheHit) {
        iyal::SemanticAnalyzer sema;
        if (!diag.hasErrors()) {
            sema.analyze(*program);
            for (const auto& e : sema.errors()) {
                diag.reportError(e.loc, e.message, e.hint);
            }
            for (const auto& w : sema.warnings()) {
                if (w.loc.filename == opts.inputPath || w.loc.filename == "<input>") {
                    diag.reportWarning(w.loc, w.message, w.hint);
                }
            }
        }

        if (diag.hasErrors()) {
            diag.printAll(std::cerr);
            return 1;
        }
        if (!diag.diagnostics().empty()) {
            diag.printAll(std::cerr);
        }

        cgPtr = std::make_unique<iyal::CodeGen>(sema, fs::path(opts.inputPath).stem().string(), opts.targetTriple);
        if (cgPtr->hasErrors() || !cgPtr->generate(*program, opts.emitDebug, opts.inputPath, opts.testMode)) {
            for (const auto& e : cgPtr->errors()) {
                std::cerr << "CodeGen error: " << e << "\n";
            }
            return 1;
        }

        cgPtr->optimize(opts.optLevel, true);

        if (opts.runJitMode) {
            std::vector<std::string> jitArgs{opts.inputPath};
            jitArgs.insert(jitArgs.end(), opts.runArgs.begin(), opts.runArgs.end());
            std::string jitErr;
            int rc = cgPtr->runJIT(jitArgs, jitErr, opts.libs);
            if (!jitErr.empty()) {
                std::cerr << "JIT error: " << jitErr << "\n";
                return 1;
            }
            return rc;
        }

        if (opts.emitLLVM) {
            std::string out = opts.outputPath.empty()
                                  ? (fs::path(opts.inputPath).stem().string() + ".ll")
                                  : opts.outputPath;
            std::string err;
            if (!cgPtr->emitIRFile(out, err)) {
                std::cerr << "Error writing IR: " << err << "\n";
                return 1;
            }
            return 0;
        }

        if (opts.emitObj) {
            std::string out = opts.outputPath.empty()
                                  ? (fs::path(opts.inputPath).stem().string() + ".o")
                                  : opts.outputPath;
            std::string err;
            if (!cgPtr->emitObjectFile(out, err)) {
                std::cerr << "Error writing object file: " << err << "\n";
                return 1;
            }
            if (opts.useCache && !cachedObjPath.empty()) {
                std::error_code ec;
                fs::copy_file(out, cachedObjPath, fs::copy_options::overwrite_existing, ec);
            }
            return 0;
        }

        tmpObj = (fs::temp_directory_path() / (fs::path(opts.inputPath).stem().string() + "_iyal_tmp.o")).string();
        std::string err;
        if (!cgPtr->emitObjectFile(tmpObj, err)) {
            std::cerr << "Error emitting object file: " << err << "\n";
            return 1;
        }
        if (opts.useCache && !cachedObjPath.empty()) {
            std::error_code ec;
            fs::copy_file(tmpObj, cachedObjPath, fs::copy_options::overwrite_existing, ec);
        }
        objToLink = tmpObj;
    } else {
        if (opts.emitObj) {
            std::string out = opts.outputPath.empty()
                                  ? (fs::path(opts.inputPath).stem().string() + ".o")
                                  : opts.outputPath;
            std::error_code ec;
            fs::copy_file(cachedObjPath, out, fs::copy_options::overwrite_existing, ec);
            return ec ? 1 : 0;
        }
        objToLink = cachedObjPath;
    }

    // Link native executable
    std::string exeOut = opts.outputPath.empty()
#ifdef _WIN32
                             ? (fs::path(opts.inputPath).stem().string() + ".exe")
#else
                             ? fs::path(opts.inputPath).stem().string()
#endif
                             : opts.outputPath;

    std::string linkCmd = "clang \"" + objToLink + "\"";
    std::error_code rtEc;
    fs::path canonInDir = fs::weakly_canonical(fs::path(opts.inputPath), rtEc).parent_path();
    std::vector<fs::path> rtCandidates{
        canonInDir / "runtime" / "iyal_rt.c",
        canonInDir.parent_path() / "runtime" / "iyal_rt.c",
        fs::current_path() / "runtime" / "iyal_rt.c",
        fs::current_path().parent_path() / "runtime" / "iyal_rt.c",
    };
    if (!exeDir.empty()) {
        rtCandidates.push_back(exeDir / "runtime" / "iyal_rt.c");
        rtCandidates.push_back(exeDir.parent_path() / "runtime" / "iyal_rt.c");
    }
    if (const char* envSrc = std::getenv("IYAL_SOURCE_DIR")) {
        if (*envSrc) rtCandidates.push_back(fs::path(envSrc) / "runtime" / "iyal_rt.c");
    }
    if (const char* envStd = std::getenv("IYAL_STD_PATH")) {
        if (*envStd) {
            rtCandidates.push_back(fs::path(envStd) / "runtime" / "iyal_rt.c");
            rtCandidates.push_back(fs::path(envStd).parent_path() / "runtime" / "iyal_rt.c");
        }
    }
#ifdef IYAL_BUILTIN_SOURCE_DIR
    rtCandidates.push_back(fs::path(IYAL_BUILTIN_SOURCE_DIR) / "runtime" / "iyal_rt.c");
#endif
    fs::path rtPath;
    for (const auto& c : rtCandidates) {
        if (!c.empty() && fs::exists(c, rtEc)) {
            rtPath = c;
            break;
        }
    }
    if (!rtPath.empty()) {
        linkCmd += " \"" + rtPath.string() + "\"";
    }
    if (opts.emitDebug) {
        linkCmd += " -g";
    }
    if (!opts.targetTriple.empty()) {
        linkCmd += " --target=" + opts.targetTriple;
    }
    for (const auto& ldir : opts.libDirs) {
        if (!ldir.empty()) linkCmd += " -L\"" + ldir + "\"";
    }
    for (const auto& lib : opts.libs) {
        if (!lib.empty()) {
            if (lib.find('/') != std::string::npos || lib.find('\\') != std::string::npos ||
                (lib.size() > 2 && lib[1] == ':')) {
                linkCmd += " \"" + lib + "\"";
            } else {
                linkCmd += " -l" + lib;
            }
        }
    }
    linkCmd += " -o \"" + exeOut + "\"";
#ifdef _WIN32
    linkCmd += " -lws2_32";
#else
    linkCmd += " -lpthread";
#endif
    int rc = std::system(linkCmd.c_str());
    if (!tmpObj.empty()) fs::remove(tmpObj);
    if (rc != 0) {
        std::cerr << "Linker failed (command: " << linkCmd << ")\n";
        return 1;
    }

    return 0;
}

bool fileHasSothanaiTests(const std::string& path) {
    bool ok = false;
    std::string src = readFile(path, ok);
    if (!ok || src.find("sothanai") == std::string::npos) return false;
    iyal::Lexer lex(src, path);
    auto toks = lex.tokenizeAll();
    for (const auto& t : toks) {
        if (t.kind == iyal::TokenKind::KW_SOTHANAI) return true;
    }
    return false;
}

int runTestTarget(const std::string& targetPath, CompileOptions baseOpts, const fs::path& exeDir) {
    iyal::ModuleCache sharedModCache;
    std::error_code ec;
    fs::path p(targetPath);
    if (fs::is_regular_file(p, ec)) {
        baseOpts.inputPath = targetPath;
        baseOpts.testMode = true;
        if (!baseOpts.emitLLVM && !baseOpts.emitObj && baseOpts.outputPath.empty()) {
            baseOpts.runJitMode = true;
        }
        return compileOrRunFile(baseOpts, exeDir, &sharedModCache);
    }

    if (!fs::is_directory(p, ec)) {
        std::cerr << "Error: test path not found: '" << targetPath << "'\n";
        return 1;
    }

    std::vector<fs::path> testFiles;
    for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec; it.increment(ec)) {
        if (it->is_directory(ec)) {
            auto name = it->path().filename().string();
            if (name == ".git" || name == "build" || name == ".iyal-cache" || name == "CMakeFiles") {
                it.disable_recursion_pending();
            }
        } else if (it->is_regular_file(ec) && it->path().extension() == ".iyal") {
            if (fileHasSothanaiTests(it->path().string())) {
                testFiles.push_back(it->path());
            }
        }
    }
    std::sort(testFiles.begin(), testFiles.end());

    if (testFiles.empty()) {
        std::cout << "No 'sothanai' unit tests found in '" << targetPath << "'.\n";
        return 0;
    }

    int failedFiles = 0;
    for (const auto& tf : testFiles) {
        std::cout << "=== Testing " << tf.string() << " ===\n";
        CompileOptions fileOpts = baseOpts;
        fileOpts.inputPath = tf.string();
        fileOpts.testMode = true;
        fileOpts.runJitMode = true;
        if (compileOrRunFile(fileOpts, exeDir, &sharedModCache) != 0) {
            ++failedFiles;
        }
    }
    if (failedFiles > 0) {
        std::cerr << failedFiles << " test file(s) failed.\n";
        return 1;
    }
    return 0;
}

struct IyalManifest {
    std::string name = "app";
    std::string version = "0.1.0";
    std::string entry = "src/main.iyal";
    std::string opt = "O0";
    std::string output;
    std::string target;
    std::vector<std::string> searchDirs;
    std::vector<std::string> libDirs;
    std::vector<std::string> libs;
};

std::vector<std::string> parseTomlStringArray(const std::string& val) {
    std::vector<std::string> out;
    if (val.size() < 2 || val.front() != '[' || val.back() != ']') return out;
    std::string inner = val.substr(1, val.size() - 2);
    size_t i = 0;
    while (i < inner.size()) {
        while (i < inner.size() && (inner[i] == ' ' || inner[i] == '\t' || inner[i] == ',')) ++i;
        if (i >= inner.size()) break;
        if (inner[i] == '"' || inner[i] == '\'') {
            char q = inner[i++];
            size_t start = i;
            while (i < inner.size() && inner[i] != q) ++i;
            if (i > start) out.push_back(inner.substr(start, i - start));
            if (i < inner.size()) ++i;
        } else {
            size_t start = i;
            while (i < inner.size() && inner[i] != ',') ++i;
            std::string tok = inner.substr(start, i - start);
            if (!tok.empty()) out.push_back(tok);
        }
    }
    return out;
}

std::string trimAscii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::string stripTomlComment(const std::string& s) {
    bool inQuote = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"' && (i == 0 || s[i - 1] != '\\')) {
            inQuote = !inQuote;
        } else if (s[i] == '#' && !inQuote) {
            return s.substr(0, i);
        }
    }
    return s;
}

std::string unquoteToml(const std::string& raw) {
    std::string t = trimAscii(raw);
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') ||
                          (t.front() == '\'' && t.back() == '\''))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

bool parseIyalManifest(const fs::path& manifestPath, IyalManifest& out) {
    bool ok = false;
    std::string content = readFile(manifestPath.string(), ok);
    if (!ok) return false;

    fs::path rootDir = fs::weakly_canonical(manifestPath).parent_path();
    out.searchDirs.push_back(rootDir.string());
    if (fs::exists(rootDir / "src")) {
        out.searchDirs.push_back((rootDir / "src").string());
    }

    std::istringstream iss(content);
    std::string line;
    std::string section;
    while (std::getline(iss, line)) {
        std::string clean = trimAscii(stripTomlComment(line));
        if (clean.empty()) continue;
        if (clean.front() == '[' && clean.back() == ']') {
            section = trimAscii(clean.substr(1, clean.size() - 2));
            continue;
        }
        size_t eq = clean.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trimAscii(clean.substr(0, eq));
        std::string val = trimAscii(clean.substr(eq + 1));

        if (section == "package") {
            std::string uval = unquoteToml(val);
            if (key == "name" && !uval.empty()) out.name = uval;
            else if (key == "version" && !uval.empty()) out.version = uval;
            else if (key == "entry" && !uval.empty()) out.entry = uval;
            else if (key == "opt" && !uval.empty()) out.opt = uval;
            else if (key == "output" && !uval.empty()) out.output = uval;
            else if (key == "target" && !uval.empty()) out.target = uval;
            else if (key == "libs") {
                for (auto& l : parseTomlStringArray(val)) out.libs.push_back(std::move(l));
            } else if (key == "lib_dirs") {
                for (auto& ld : parseTomlStringArray(val)) {
                    std::error_code ec;
                    fs::path r = fs::weakly_canonical(rootDir / ld, ec);
                    out.libDirs.push_back((ec ? (rootDir / ld) : r).string());
                }
            }
        } else if (section == "link") {
            if (key == "libs") {
                for (auto& l : parseTomlStringArray(val)) out.libs.push_back(std::move(l));
            } else if (key == "lib_dirs") {
                for (auto& ld : parseTomlStringArray(val)) {
                    std::error_code ec;
                    fs::path r = fs::weakly_canonical(rootDir / ld, ec);
                    out.libDirs.push_back((ec ? (rootDir / ld) : r).string());
                }
            }
        } else if (section == "dependencies") {
            std::string depPath;
            if (!val.empty() && val.front() == '{') {
                size_t pPos = val.find("path");
                if (pPos != std::string::npos) {
                    size_t peq = val.find('=', pPos);
                    if (peq != std::string::npos) {
                        size_t q1 = val.find_first_of("\"'", peq + 1);
                        if (q1 != std::string::npos) {
                            char qch = val[q1];
                            size_t q2 = val.find(qch, q1 + 1);
                            if (q2 != std::string::npos) depPath = val.substr(q1 + 1, q2 - q1 - 1);
                        }
                    }
                }
            } else {
                depPath = unquoteToml(val);
            }
            if (!depPath.empty()) {
                std::error_code ec;
                fs::path resolved = fs::weakly_canonical(rootDir / depPath, ec);
                if (ec) resolved = rootDir / depPath;
                out.searchDirs.push_back(resolved.string());
                if (fs::exists(resolved / "src", ec)) {
                    out.searchDirs.push_back((resolved / "src").string());
                }
            }
        }
    }
    return true;
}

int cmdInitProject(const std::string& targetName) {
    std::error_code ec;
    fs::path projDir = (targetName.empty() || targetName == ".")
                           ? fs::current_path()
                           : (fs::current_path() / targetName);
    std::string pkgName = (targetName.empty() || targetName == ".")
                              ? fs::current_path().filename().string()
                              : fs::path(targetName).filename().string();
    if (pkgName.empty()) pkgName = "iyal_app";

    fs::path manifestPath = projDir / "iyal.toml";
    if (fs::exists(manifestPath, ec)) {
        std::cerr << "Error: '" << manifestPath.string() << "' already exists.\n";
        return 1;
    }

    fs::create_directories(projDir / "src", ec);
    if (ec) {
        std::cerr << "Error creating project directory: " << ec.message() << "\n";
        return 1;
    }

    {
        std::ofstream ofs(manifestPath, std::ios::binary);
        ofs << "[package]\n"
            << "name = \"" << pkgName << "\"\n"
            << "version = \"0.1.0\"\n"
            << "entry = \"src/main.iyal\"\n"
            << "opt = \"O2\"\n\n"
            << "[dependencies]\n";
    }
    {
        std::ofstream ofs(projDir / "src" / "main.iyal", std::ios::binary);
        ofs << "seku io { achidu }\n\n"
            << "seyal thodakkam() : en {\n"
            << "    achidu(\"Vanakkam from " << pkgName << "!\\n\");\n"
            << "    thiruppu 0;\n"
            << "}\n\n"
            << "sothanai \"basic sanity\" {\n"
            << "    urudhi!(1 + 1 == 2);\n"
            << "}\n";
    }
    if (!fs::exists(projDir / ".gitignore", ec)) {
        std::ofstream ofs(projDir / ".gitignore", std::ios::binary);
        ofs << "build/\n.iyal-cache/\n*.o\n*.obj\n*.ll\n*.exe\n";
    }

    std::cout << "Initialized Iyal project '" << pkgName << "' in " << projDir.string() << "\n";
    return 0;
}

iyal::OptLevel parseOptLevelStr(const std::string& optStr) {
    if (optStr == "O1" || optStr == "-O1") return iyal::OptLevel::O1;
    if (optStr == "O2" || optStr == "-O2") return iyal::OptLevel::O2;
    if (optStr == "O3" || optStr == "-O3") return iyal::OptLevel::O3;
    return iyal::OptLevel::O0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage();
        return 1;
    }

    std::error_code exeEc;
    fs::path exeDir = fs::weakly_canonical(fs::path(argv[0]), exeEc).parent_path();

    enum class Subcmd { None, Init, Build, Run, Test, Clean, Fmt };
    Subcmd subcmd = Subcmd::None;
    int startIdx = 1;
    std::string firstArg = argv[1];
    if (firstArg == "init") {
        subcmd = Subcmd::Init;
        startIdx = 2;
    } else if (firstArg == "build") {
        subcmd = Subcmd::Build;
        startIdx = 2;
    } else if (firstArg == "run") {
        subcmd = Subcmd::Run;
        startIdx = 2;
    } else if (firstArg == "test") {
        subcmd = Subcmd::Test;
        startIdx = 2;
    } else if (firstArg == "clean") {
        std::error_code ec;
        fs::remove_all(fs::current_path() / ".iyal-cache", ec);
        if (fs::exists(fs::current_path() / "iyal.toml", ec)) {
            fs::remove_all(fs::current_path() / "build", ec);
        }
        std::cout << "Cleaned Iyal build cache.\n";
        return 0;
    } else if (firstArg == "fmt") {
        fs::path fmtBin = exeDir /
#ifdef _WIN32
                          "iyal-fmt.exe";
#else
                          "iyal-fmt";
#endif
        std::string cmd = fs::exists(fmtBin, exeEc) ? ("\"" + fmtBin.string() + "\"") : "iyal-fmt";
        for (int i = 2; i < argc; ++i) {
            cmd += " \"" + std::string(argv[i]) + "\"";
        }
#ifdef _WIN32
        cmd = "\"" + cmd + "\"";
#endif
        int frc = std::system(cmd.c_str());
        return (frc == 0) ? 0 : 1;
    }

    CompileOptions opts;
    bool replMode = false;
    bool explicitOpt = false;
    std::string initName;
    if (subcmd == Subcmd::Test) opts.testMode = true;
    if (subcmd == Subcmd::Run) opts.runJitMode = true;

    for (int i = startIdx; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage();
            return 0;
        } else if (arg == "--") {
            for (int j = i + 1; j < argc; ++j) opts.runArgs.push_back(argv[j]);
            break;
        } else if (arg == "--emit-llvm") {
            opts.emitLLVM = true;
        } else if (arg == "-c") {
            opts.emitObj = true;
        } else if (arg == "-g") {
            opts.emitDebug = true;
        } else if (arg == "--run") {
            opts.runJitMode = true;
        } else if (arg == "--test") {
            opts.testMode = true;
        } else if (arg == "--repl") {
            replMode = true;
        } else if (arg == "--cache") {
            opts.useCache = true;
        } else if (arg == "--cache-dir" && i + 1 < argc) {
            opts.useCache = true;
            opts.cacheDir = argv[++i];
        } else if (arg == "-O0") {
            opts.optLevel = iyal::OptLevel::O0;
            explicitOpt = true;
        } else if (arg == "-O1") {
            opts.optLevel = iyal::OptLevel::O1;
            explicitOpt = true;
        } else if (arg == "-O2") {
            opts.optLevel = iyal::OptLevel::O2;
            explicitOpt = true;
        } else if (arg == "-O3") {
            opts.optLevel = iyal::OptLevel::O3;
            explicitOpt = true;
        } else if (arg == "--target" && i + 1 < argc) {
            opts.targetTriple = argv[++i];
        } else if (arg.rfind("--target=", 0) == 0) {
            opts.targetTriple = arg.substr(9);
        } else if (arg == "-l" && i + 1 < argc) {
            opts.libs.push_back(argv[++i]);
        } else if (arg.rfind("-l", 0) == 0 && arg.size() > 2) {
            opts.libs.push_back(arg.substr(2));
        } else if (arg == "-L" && i + 1 < argc) {
            opts.libDirs.push_back(argv[++i]);
        } else if (arg.rfind("-L", 0) == 0 && arg.size() > 2) {
            opts.libDirs.push_back(arg.substr(2));
        } else if (arg == "-o" && i + 1 < argc) {
            opts.outputPath = argv[++i];
        } else if (arg[0] != '-') {
            if (subcmd == Subcmd::Init && initName.empty()) {
                initName = arg;
            } else if (subcmd == Subcmd::Run) {
                opts.runArgs.push_back(arg);
            } else if (opts.inputPath.empty()) {
                opts.inputPath = arg;
            } else {
                opts.runArgs.push_back(arg);
            }
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
    }

    if (replMode) {
        return runRepl();
    }

    if (subcmd == Subcmd::Init) {
        return cmdInitProject(initName);
    }

    IyalManifest manifest;
    std::error_code mEc;
    bool hasManifest = fs::exists(fs::current_path() / "iyal.toml", mEc) &&
                       parseIyalManifest(fs::current_path() / "iyal.toml", manifest);
    if (hasManifest) {
        opts.extraSearchDirs.insert(opts.extraSearchDirs.end(),
                                    manifest.searchDirs.begin(), manifest.searchDirs.end());
        opts.libDirs.insert(opts.libDirs.end(), manifest.libDirs.begin(), manifest.libDirs.end());
        opts.libs.insert(opts.libs.end(), manifest.libs.begin(), manifest.libs.end());
        if (opts.targetTriple.empty() && !manifest.target.empty()) {
            opts.targetTriple = manifest.target;
        }
    }

    if (subcmd == Subcmd::Build || subcmd == Subcmd::Run) {
        if (!hasManifest) {
            std::cerr << "Error: could not find 'iyal.toml' in current directory.\n";
            return 1;
        }
        opts.inputPath = (fs::current_path() / manifest.entry).string();
        if (!explicitOpt) {
            opts.optLevel = parseOptLevelStr(manifest.opt);
        }
        if (subcmd == Subcmd::Build) {
            opts.useCache = true;
            if (opts.outputPath.empty()) {
                if (!manifest.output.empty()) {
                    opts.outputPath = (fs::current_path() / manifest.output).string();
                } else {
                    std::string binName = manifest.name;
#ifdef _WIN32
                    binName += ".exe";
#endif
                    opts.outputPath = (fs::current_path() / "build" / binName).string();
                }
            }
            if (!opts.emitLLVM && !opts.emitObj) {
                fs::path outParent = fs::path(opts.outputPath).parent_path();
                if (!outParent.empty()) fs::create_directories(outParent, mEc);
            }
        }
        return compileOrRunFile(opts, exeDir);
    }

    if (subcmd == Subcmd::Test) {
        std::string target = opts.inputPath.empty() ? "." : opts.inputPath;
        return runTestTarget(target, opts, exeDir);
    }

    if (opts.inputPath.empty()) {
        std::cerr << "Error: no input file specified.\n";
        return 1;
    }

    if (opts.testMode) {
        return runTestTarget(opts.inputPath, opts, exeDir);
    }

    return compileOrRunFile(opts, exeDir);
}
