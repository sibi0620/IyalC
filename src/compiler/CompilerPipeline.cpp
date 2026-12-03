#include "compiler/CompilerPipeline.hpp"

#include "codegen/CodeGen.hpp"
#include "compiler/BuildCache.hpp"
#include "compiler/Toolchain.hpp"
#include "diagnostics/DiagnosticEngine.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/Frontend.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <vector>

namespace fs = std::filesystem;

namespace iyal {

namespace {

using Clock = std::chrono::steady_clock;

double elapsedMs(Clock::time_point t0, Clock::time_point t1) {
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

bool fileHasSothanaiTests(const std::string& path) {
    bool ok = false;
    std::string src = readTextFile(path, ok);
    if (!ok || src.find("sothanai") == std::string::npos) return false;
    Lexer lex(src, path);
    auto toks = lex.tokenizeAll();
    for (const auto& t : toks) {
        if (t.kind == TokenKind::KW_SOTHANAI) return true;
    }
    return false;
}

} // namespace

CompilerPipeline::CompilerPipeline(fs::path exeDir) : exeDir_(std::move(exeDir)) {}

void CompilerPipeline::printTimings(const StageTimings& t, bool cacheHit) {
    std::cerr << "[timings] lex+parse=" << t.lexParseMs << "ms"
              << ", modules=" << t.moduleResolveMs << "ms";
    if (cacheHit) {
        std::cerr << ", cache=HIT";
    } else {
        std::cerr << ", sema=" << t.semaMs << "ms"
                  << ", codegen=" << t.codegenMs << "ms"
                  << ", opt=" << t.optMs << "ms";
    }
    std::cerr << ", emit/link=" << t.emitLinkMs << "ms"
              << ", total=" << t.totalMs << "ms\n";
}

int CompilerPipeline::compileOrRunFile(const CompileOptions& opts, ModuleCache* modCache) {
    StageTimings timings;
    auto totalStart = Clock::now();

    bool ok = false;
    std::string source = readTextFile(opts.inputPath, ok);
    if (!ok) {
        std::cerr << "Error: failed to read '" << opts.inputPath << "'\n";
        return 1;
    }

    DiagnosticEngine diag(source);
    diag.registerSource(opts.inputPath, source);
    auto searchDirs = buildDefaultSearchDirs(exeDir_, opts.extraSearchDirs);

    // Stage 1: Lex & Parse
    auto t0 = Clock::now();
    Lexer lexer(source, opts.inputPath);
    auto tokens = lexer.tokenizeAll();
    for (const auto& e : lexer.errors()) {
        diag.reportError(e.loc, e.message);
    }

    Parser parser(std::move(tokens));
    auto program = parser.parseProgram();
    for (const auto& e : parser.errors()) {
        diag.reportError(e.loc, e.message, e.hint);
    }
    auto t1 = Clock::now();
    timings.lexParseMs = elapsedMs(t0, t1);

    // Stage 2: Module Graph Resolution & Source Registration
    ModuleLoader loader(searchDirs, modCache, opts.packageRoots);
    if (!diag.hasErrors()) {
        if (!loader.resolveImports(*program, opts.inputPath)) {
            for (const auto& e : loader.errors()) {
                diag.reportError(e.loc, e.message);
            }
        }
        for (const auto& [modPath, modSrc] : loader.loadedSources()) {
            diag.registerSource(modPath, modSrc);
        }
    }
    auto t2 = Clock::now();
    timings.moduleResolveMs = elapsedMs(t1, t2);

    // Stage 3: Incremental Build Cache Check
    std::string buildHash;
    std::string cachedObjPath;
    bool cacheHit = false;
    if (opts.useCache && !diag.hasErrors() && !opts.emitLLVM && !opts.runJitMode) {
        buildHash = BuildCache::computeHash(opts.inputPath, source, loader.loadedFiles(), opts);
        cacheHit = BuildCache::tryRestoreObject(opts.cacheDir, buildHash, cachedObjPath);
    }

    std::string objToLink;
    std::string tmpObj;
    std::unique_ptr<CodeGen> cgPtr;

    if (!cacheHit) {
        // Stage 4: Semantic Analysis
        auto ts0 = Clock::now();
        SemanticAnalyzer sema;
        if (!diag.hasErrors()) {
            sema.analyze(*program, &loader.graph());
            for (const auto& e : sema.errors()) {
                diag.reportError(e.loc, e.message, e.hint);
            }
            for (const auto& w : sema.warnings()) {
                if (w.loc.filename == opts.inputPath || w.loc.filename == "<input>") {
                    diag.reportWarning(w.loc, w.message, w.hint);
                }
            }
        }
        auto ts1 = Clock::now();
        timings.semaMs = elapsedMs(ts0, ts1);

        if (diag.hasErrors()) {
            diag.printAll(std::cerr);
            return 1;
        }
        if (!diag.diagnostics().empty()) {
            diag.printAll(std::cerr);
        }

        // Stage 5: LLVM IR Code Generation & Optimization
        auto tc0 = Clock::now();
        cgPtr = std::make_unique<CodeGen>(sema, fs::path(opts.inputPath).stem().string(), opts.targetTriple);
        if (cgPtr->hasErrors() || !cgPtr->generate(*program, opts.emitDebug, opts.inputPath, opts.testMode)) {
            for (const auto& e : cgPtr->errors()) {
                std::cerr << "CodeGen error: " << e << "\n";
            }
            return 1;
        }
        auto tc1 = Clock::now();
        timings.codegenMs = elapsedMs(tc0, tc1);

        cgPtr->optimize(opts.optLevel, true);
        auto tc2 = Clock::now();
        timings.optMs = elapsedMs(tc1, tc2);

        // Stage 6a: In-Memory ORC JIT Execution
        if (opts.runJitMode) {
            std::vector<std::string> jitArgs{opts.inputPath};
            jitArgs.insert(jitArgs.end(), opts.runArgs.begin(), opts.runArgs.end());
            std::string jitErr;
            int rc = cgPtr->runJIT(jitArgs, jitErr, opts.libs);
            auto tEnd = Clock::now();
            timings.emitLinkMs = elapsedMs(tc2, tEnd);
            timings.totalMs = elapsedMs(totalStart, tEnd);
            if (opts.showTimings) printTimings(timings, false);
            if (!jitErr.empty()) {
                std::cerr << "JIT error: " << jitErr << "\n";
                return 1;
            }
            return rc;
        }

        // Stage 6b: Emit LLVM IR
        if (opts.emitLLVM) {
            std::string out = opts.outputPath.empty()
                                  ? (fs::path(opts.inputPath).stem().string() + ".ll")
                                  : opts.outputPath;
            std::string err;
            if (!cgPtr->emitIRFile(out, err)) {
                std::cerr << "Error writing IR: " << err << "\n";
                return 1;
            }
            auto tEnd = Clock::now();
            timings.emitLinkMs = elapsedMs(tc2, tEnd);
            timings.totalMs = elapsedMs(totalStart, tEnd);
            if (opts.showTimings) printTimings(timings, false);
            return 0;
        }

        // Stage 6c: Emit Object File
        if (opts.emitObj) {
            std::string out = opts.outputPath.empty()
                                  ? (fs::path(opts.inputPath).stem().string() + ".o")
                                  : opts.outputPath;
            std::string err;
            if (!cgPtr->emitObjectFile(out, err)) {
                std::cerr << "Error writing object file: " << err << "\n";
                return 1;
            }
            if (opts.useCache && !buildHash.empty()) {
                BuildCache::storeObject(opts.cacheDir, buildHash, out);
            }
            auto tEnd = Clock::now();
            timings.emitLinkMs = elapsedMs(tc2, tEnd);
            timings.totalMs = elapsedMs(totalStart, tEnd);
            if (opts.showTimings) printTimings(timings, false);
            return 0;
        }

        tmpObj = (fs::temp_directory_path() / (fs::path(opts.inputPath).stem().string() + "_iyal_tmp.o")).string();
        std::string err;
        if (!cgPtr->emitObjectFile(tmpObj, err)) {
            std::cerr << "Error emitting object file: " << err << "\n";
            return 1;
        }
        if (opts.useCache && !buildHash.empty()) {
            BuildCache::storeObject(opts.cacheDir, buildHash, tmpObj);
        }
        objToLink = tmpObj;
    } else {
        if (diag.hasErrors()) {
            diag.printAll(std::cerr);
            return 1;
        }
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

    // Stage 6d: Native Linking
    auto tLinkStart = Clock::now();
    std::string exeOut = opts.outputPath.empty()
#ifdef _WIN32
                             ? (fs::path(opts.inputPath).stem().string() + ".exe")
#else
                             ? fs::path(opts.inputPath).stem().string()
#endif
                             : opts.outputPath;

    std::string linkErr;
    bool linked = Toolchain::linkExecutable(objToLink, exeOut, exeDir_, opts, linkErr);
    if (!tmpObj.empty()) fs::remove(tmpObj);
    auto tEnd = Clock::now();
    timings.emitLinkMs = elapsedMs(tLinkStart, tEnd);
    timings.totalMs = elapsedMs(totalStart, tEnd);
    if (opts.showTimings) printTimings(timings, cacheHit);

    if (!linked) {
        std::cerr << linkErr << "\n";
        return 1;
    }
    return 0;
}

int CompilerPipeline::runTestTarget(const std::string& targetPath, CompileOptions baseOpts) {
    ModuleCache sharedModCache;
    std::error_code ec;
    fs::path p(targetPath);
    if (fs::is_regular_file(p, ec)) {
        baseOpts.inputPath = targetPath;
        baseOpts.testMode = true;
        if (!baseOpts.emitLLVM && !baseOpts.emitObj && baseOpts.outputPath.empty()) {
            baseOpts.runJitMode = true;
        }
        return compileOrRunFile(baseOpts, &sharedModCache);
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
        if (compileOrRunFile(fileOpts, &sharedModCache) != 0) {
            ++failedFiles;
        }
    }
    if (failedFiles > 0) {
        std::cerr << failedFiles << " test file(s) failed.\n";
        return 1;
    }
    return 0;
}

int CompilerPipeline::runInteractiveRepl() {
    std::cout << "Iyal v0.9.0 Interactive REPL (LLVM ORC JIT). Type ':quit' to exit, ':clear' to reset.\n";
    std::string accumulatedDefs;
    std::string line;
    std::string buffer;
    int braceDepth = 0;

    ModuleCache replModCache;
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
                         startsWith("maradha ") || startsWith("seku ") || startsWith("veliyil ") ||
                         startsWith("pothu ") || startsWith("thani ");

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

        DiagnosticEngine diag(progSrc);
        auto fe = runFrontendPipeline(
            progSrc, (fs::current_path() / "repl.iyal").string(),
            buildDefaultSearchDirs(exeDir_), &replModCache, false);
        populateDiagnosticsFromFrontend(diag, fe);
        if (diag.hasErrors()) {
            diag.printAll(std::cerr);
            continue;
        }
        CodeGen cg(*fe.sema, "repl_mod");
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

} // namespace iyal
