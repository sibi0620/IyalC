#include "codegen/CodeGen.hpp"
#include "diagnostics/DiagnosticEngine.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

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
    std::cout << "Usage: iyalc <input.iyal> [options]\n"
              << "Options:\n"
              << "  -o <file>         Output file path\n"
              << "  --emit-llvm       Emit LLVM IR (.ll)\n"
              << "  -c                Emit object file (.o/.obj)\n"
              << "  -g                Emit DWARF debug information\n"
              << "  --run             Execute directly in memory via LLVM ORC JIT\n"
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
                             bool emitDebug) {
    uint64_t h = 14695981039346656037ULL;
    const char* ver = "iyal-0.7.0";
    h = fnv1aUpdate(h, ver, 10);
    int opt = static_cast<int>(optLevel);
    h = fnv1aUpdate(h, &opt, sizeof(opt));
    h = fnv1aUpdate(h, &emitDebug, sizeof(emitDebug));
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
    std::cout << "Iyal v0.7.0 Interactive REPL (LLVM ORC JIT). Type ':quit' to exit, ':clear' to reset.\n";
    std::string accumulatedDefs;
    std::string line;
    std::string buffer;
    int braceDepth = 0;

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
        iyal::Lexer lexer(progSrc, "<repl>");
        auto tokens = lexer.tokenizeAll();
        for (const auto& e : lexer.errors()) diag.reportError(e.loc, e.message);
        iyal::Parser parser(std::move(tokens));
        auto prog = parser.parseProgram();
        for (const auto& e : parser.errors()) diag.reportError(e.loc, e.message, e.hint);
        if (!diag.hasErrors()) {
            iyal::ModuleLoader loader({fs::current_path().string()});
            if (!loader.resolveImports(*prog, (fs::current_path() / "repl.iyal").string())) {
                for (const auto& e : loader.errors()) diag.reportError(e.loc, e.message);
            }
        }
        iyal::SemanticAnalyzer sema;
        if (!diag.hasErrors()) {
            sema.analyze(*prog);
            for (const auto& e : sema.errors()) diag.reportError(e.loc, e.message, e.hint);
        }
        if (diag.hasErrors()) {
            diag.printAll(std::cerr);
            continue;
        }
        iyal::CodeGen cg(sema, "repl_mod");
        if (!cg.generate(*prog)) {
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

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage();
        return 1;
    }

    std::string inputPath;
    std::string outputPath;
    std::string cacheDir = ".iyal-cache";
    bool emitLLVM = false;
    bool emitObj = false;
    bool emitDebug = false;
    bool runJitMode = false;
    bool replMode = false;
    bool useCache = false;
    std::vector<std::string> runArgs;
    iyal::OptLevel optLevel = iyal::OptLevel::O0;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage();
            return 0;
        } else if (arg == "--") {
            for (int j = i + 1; j < argc; ++j) runArgs.push_back(argv[j]);
            break;
        } else if (arg == "--emit-llvm") {
            emitLLVM = true;
        } else if (arg == "-c") {
            emitObj = true;
        } else if (arg == "-g") {
            emitDebug = true;
        } else if (arg == "--run") {
            runJitMode = true;
        } else if (arg == "--repl") {
            replMode = true;
        } else if (arg == "--cache") {
            useCache = true;
        } else if (arg == "--cache-dir" && i + 1 < argc) {
            useCache = true;
            cacheDir = argv[++i];
        } else if (arg == "-O0") {
            optLevel = iyal::OptLevel::O0;
        } else if (arg == "-O1") {
            optLevel = iyal::OptLevel::O1;
        } else if (arg == "-O2") {
            optLevel = iyal::OptLevel::O2;
        } else if (arg == "-O3") {
            optLevel = iyal::OptLevel::O3;
        } else if (arg == "-o" && i + 1 < argc) {
            outputPath = argv[++i];
        } else if (arg[0] != '-') {
            if (inputPath.empty()) inputPath = arg;
            else runArgs.push_back(arg);
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
    }

    if (replMode) {
        return runRepl();
    }

    if (inputPath.empty()) {
        std::cerr << "Error: no input file specified.\n";
        return 1;
    }

    bool ok = false;
    std::string source = readFile(inputPath, ok);
    if (!ok) {
        std::cerr << "Error: failed to read '" << inputPath << "'\n";
        return 1;
    }

    iyal::DiagnosticEngine diag(source);

    iyal::Lexer lexer(source, inputPath);
    auto tokens = lexer.tokenizeAll();
    for (const auto& e : lexer.errors()) {
        diag.reportError(e.loc, e.message);
    }

    iyal::Parser parser(std::move(tokens));
    auto program = parser.parseProgram();
    for (const auto& e : parser.errors()) {
        diag.reportError(e.loc, e.message, e.hint);
    }

    std::error_code exeEc;
    fs::path exeDir = fs::weakly_canonical(fs::path(argv[0]), exeEc).parent_path();
    std::vector<std::string> stdSearchDirs{fs::current_path().string()};
    if (!exeDir.empty()) {
        stdSearchDirs.push_back(exeDir.string());
        stdSearchDirs.push_back(exeDir.parent_path().string());
    }

    iyal::ModuleLoader loader(stdSearchDirs);
    if (!diag.hasErrors()) {
        if (!loader.resolveImports(*program, inputPath)) {
            for (const auto& e : loader.errors()) {
                diag.reportError(e.loc, e.message);
            }
        }
    }

    std::string cachedObjPath;
    bool cacheHit = false;
    if (useCache && !diag.hasErrors() && !emitLLVM && !runJitMode) {
        std::string h = computeBuildHash(inputPath, source, loader.loadedFiles(), optLevel, emitDebug);
        std::error_code ec;
        fs::create_directories(cacheDir, ec);
        cachedObjPath = (fs::path(cacheDir) / (h + ".o")).string();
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
        }

        if (diag.hasErrors()) {
            diag.printAll(std::cerr);
            return 1;
        }

        cgPtr = std::make_unique<iyal::CodeGen>(sema, fs::path(inputPath).stem().string());
        if (!cgPtr->generate(*program, emitDebug, inputPath)) {
            for (const auto& e : cgPtr->errors()) {
                std::cerr << "CodeGen error: " << e << "\n";
            }
            return 1;
        }

        cgPtr->optimize(optLevel, true);

        if (runJitMode) {
            std::vector<std::string> jitArgs{inputPath};
            jitArgs.insert(jitArgs.end(), runArgs.begin(), runArgs.end());
            std::string jitErr;
            int rc = cgPtr->runJIT(jitArgs, jitErr);
            if (!jitErr.empty()) {
                std::cerr << "JIT error: " << jitErr << "\n";
                return 1;
            }
            return rc;
        }

        if (emitLLVM) {
            std::string out = outputPath.empty() ? (fs::path(inputPath).stem().string() + ".ll") : outputPath;
            std::string err;
            if (!cgPtr->emitIRFile(out, err)) {
                std::cerr << "Error writing IR: " << err << "\n";
                return 1;
            }
            return 0;
        }

        if (emitObj) {
            std::string out = outputPath.empty() ? (fs::path(inputPath).stem().string() + ".o") : outputPath;
            std::string err;
            if (!cgPtr->emitObjectFile(out, err)) {
                std::cerr << "Error writing object file: " << err << "\n";
                return 1;
            }
            if (useCache && !cachedObjPath.empty()) {
                std::error_code ec;
                fs::copy_file(out, cachedObjPath, fs::copy_options::overwrite_existing, ec);
            }
            return 0;
        }

        tmpObj = (fs::temp_directory_path() / (fs::path(inputPath).stem().string() + "_iyal_tmp.o")).string();
        std::string err;
        if (!cgPtr->emitObjectFile(tmpObj, err)) {
            std::cerr << "Error emitting object file: " << err << "\n";
            return 1;
        }
        if (useCache && !cachedObjPath.empty()) {
            std::error_code ec;
            fs::copy_file(tmpObj, cachedObjPath, fs::copy_options::overwrite_existing, ec);
        }
        objToLink = tmpObj;
    } else {
        if (emitObj) {
            std::string out = outputPath.empty() ? (fs::path(inputPath).stem().string() + ".o") : outputPath;
            std::error_code ec;
            fs::copy_file(cachedObjPath, out, fs::copy_options::overwrite_existing, ec);
            return ec ? 1 : 0;
        }
        objToLink = cachedObjPath;
    }

    // Link native executable
    std::string exeOut = outputPath.empty()
#ifdef _WIN32
                             ? (fs::path(inputPath).stem().string() + ".exe")
#else
                             ? fs::path(inputPath).stem().string()
#endif
                             : outputPath;

    std::string linkCmd = "clang \"" + objToLink + "\"";
    std::error_code rtEc;
    fs::path canonInDir = fs::weakly_canonical(fs::path(inputPath), rtEc).parent_path();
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
    if (emitDebug) {
        linkCmd += " -g";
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
