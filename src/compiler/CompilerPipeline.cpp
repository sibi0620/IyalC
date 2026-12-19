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
    if (!diag.hasErrors() && program->isModule &&
        !opts.emitObj && !opts.emitLib && !opts.emitShared &&
        !opts.testMode && !opts.emitLLVM && !opts.emitMIR && !opts.checkOnly) {
        diag.reportError(program->moduleLoc,
                         "Cannot build or run module '" + program->moduleName + "' directly as an executable",
                         "Import it via 'serku' from a program with 'thodakkam', or use '--test' / '-c' / '--lib' / '--shared'");
        diag.printAll(std::cerr);
        return 1;
    }

    ModuleLoader loader(searchDirs, modCache, opts.packageRoots);
    if (!diag.hasErrors()) {
        if (!loader.resolveImports(*program, opts.inputPath, opts.targetTriple)) {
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

    // Stage 3: Incremental Build Cache Check (single-unit cache)
    std::string buildHash;
    std::string cachedObjPath;
    bool cacheHit = false;
    if (opts.useCache && !opts.incrementalModules && !diag.hasErrors() && !opts.emitLLVM &&
        !opts.emitMIR && !opts.runJitMode && !opts.checkOnly && opts.emitHeaderPath.empty()) {
        buildHash = BuildCache::computeHash(opts.inputPath, source, loader.loadedFiles(), opts,
                                            &loader.loadedSources());
        cacheHit = BuildCache::tryRestoreObject(opts.cacheDir, buildHash, cachedObjPath);
    }

    std::vector<std::string> linkObjPaths;
    std::string tmpObj;
    std::unique_ptr<CodeGen> cgPtr;
    size_t cachedModCount = 0;
    size_t compiledModCount = 0;

    if (!cacheHit) {
        // Stage 4: Semantic Analysis & MIR Lowering
        auto ts0 = Clock::now();
        SemanticAnalyzer sema;
        if (!diag.hasErrors()) {
            sema.analyze(*program, &loader.graph(), opts.targetTriple);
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

        if (opts.checkOnly) {
            return 0;
        }

        if (opts.emitMIR) {
            std::string out = opts.outputPath.empty()
                                  ? (fs::path(opts.inputPath).stem().string() + ".mir")
                                  : opts.outputPath;
            std::string err;
            if (!sema.mirProgram().emitToFile(out, err)) {
                std::cerr << "Error writing MIR: " << err << "\n";
                return 1;
            }
            auto tEnd = Clock::now();
            timings.emitLinkMs = elapsedMs(ts1, tEnd);
            timings.totalMs = elapsedMs(totalStart, tEnd);
            if (opts.showTimings) printTimings(timings, false);
            return 0;
        }

        // Stage 5b: Per-Module Incremental Separate Compilation
        if (opts.incrementalModules && !opts.emitLLVM && !opts.emitObj && !opts.runJitMode) {
            std::string modsCacheDir = (fs::path(opts.cacheDir) / "mods").string();
            auto collectTransitiveDeps = [&](const std::string& unitPath, bool isEntry) {
                std::unordered_set<std::string> deps;
                if (isEntry) {
                    for (const auto& u : loader.graph().loadOrder) deps.insert(u);
                    return deps;
                }
                std::vector<std::string> stack;
                if (const ModuleUnit* u = loader.graph().findUnit(unitPath)) {
                    for (const auto& d : u->dependencies) stack.push_back(d);
                }
                while (!stack.empty()) {
                    std::string cur = stack.back();
                    stack.pop_back();
                    if (!deps.insert(cur).second) continue;
                    if (const ModuleUnit* cu = loader.graph().findUnit(cur)) {
                        for (const auto& d : cu->dependencies) stack.push_back(d);
                    }
                }
                return deps;
            };

            std::vector<std::string> units = loader.graph().loadOrder;
            units.push_back(opts.inputPath);

            auto tc0 = Clock::now();
            for (size_t ui = 0; ui < units.size(); ++ui) {
                bool isEntry = (ui + 1 == units.size());
                const std::string& unitPath = units[ui];
                std::string unitSrc = isEntry ? source : "";
                if (!isEntry) {
                    auto sit = loader.loadedSources().find(unitPath);
                    if (sit != loader.loadedSources().end()) {
                        unitSrc = sit->second;
                    } else {
                        bool rok = false;
                        unitSrc = readTextFile(unitPath, rok);
                    }
                }
                auto deps = collectTransitiveDeps(unitPath, isEntry);
                std::string uHash = BuildCache::computeHash(unitPath, unitSrc, deps, opts, &loader.loadedSources());
                std::string modObjPath;
                if (BuildCache::tryRestoreObject(modsCacheDir, uHash, modObjPath)) {
                    ++cachedModCount;
                    linkObjPaths.push_back(modObjPath);
                    continue;
                }

                auto unitCg = std::make_unique<CodeGen>(
                    sema, fs::path(unitPath).stem().string(), opts.targetTriple);
                unitCg->setSanitizers(opts.sanitizeAddress, opts.sanitizeUndefined);
                unitCg->setEmitMain(!(opts.emitLib || opts.emitShared));
                if (unitCg->hasErrors() ||
                    !unitCg->generate(*program, opts.emitDebug, unitPath, isEntry && opts.testMode, unitPath)) {
                    for (const auto& e : unitCg->errors()) {
                        std::cerr << "CodeGen error (" << unitPath << "): " << e << "\n";
                    }
                    return 1;
                }
                auto uc1 = Clock::now();
                unitCg->optimize(opts.optLevel, true);
                auto uc2 = Clock::now();
                timings.optMs += elapsedMs(uc1, uc2);
                if (!opts.emitHeaderPath.empty() && isEntry) {
                    std::string hdrErr;
                    if (!unitCg->emitCHeaderFile(*program, opts.emitHeaderPath, hdrErr)) {
                        std::cerr << "Error writing header: " << hdrErr << "\n";
                        return 1;
                    }
                }
                std::string err;
                std::string tmpModObj = modObjPath + ".tmp";
                if (!unitCg->emitObjectFile(tmpModObj, err)) {
                    std::cerr << "Error writing module object '" << modObjPath << "': " << err << "\n";
                    return 1;
                }
                std::error_code rec;
                fs::rename(tmpModObj, modObjPath, rec);
                if (rec) {
                    std::cerr << "Error finalizing module object '" << modObjPath << "': " << rec.message() << "\n";
                    fs::remove(tmpModObj, rec);
                    return 1;
                }
                ++compiledModCount;
                linkObjPaths.push_back(modObjPath);
            }
            auto tcEnd = Clock::now();
            timings.codegenMs = elapsedMs(tc0, tcEnd);
        } else {
            // Stage 5: Single-Unit LLVM IR Code Generation & Optimization
            auto tc0 = Clock::now();
            cgPtr = std::make_unique<CodeGen>(sema, fs::path(opts.inputPath).stem().string(), opts.targetTriple);
            cgPtr->setSanitizers(opts.sanitizeAddress, opts.sanitizeUndefined);
            cgPtr->setEmitMain(!(opts.emitLib || opts.emitShared));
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

            if (!opts.emitHeaderPath.empty()) {
                std::string hdrErr;
                if (!cgPtr->emitCHeaderFile(*program, opts.emitHeaderPath, hdrErr)) {
                    std::cerr << "Error writing header: " << hdrErr << "\n";
                    return 1;
                }
            }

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

            tmpObj = Toolchain::makeUniqueTempPath(fs::path(opts.inputPath).stem().string() + "_iyal_tmp", ".o").string();
            std::string err;
            if (!cgPtr->emitObjectFile(tmpObj, err)) {
                std::cerr << "Error emitting object file: " << err << "\n";
                return 1;
            }
            if (opts.useCache && !buildHash.empty()) {
                BuildCache::storeObject(opts.cacheDir, buildHash, tmpObj);
            }
            linkObjPaths.push_back(tmpObj);
        }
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
        linkObjPaths.push_back(cachedObjPath);
    }

    // Stage 6d: Package Static/Shared Library or Link Native Executable
    auto tLinkStart = Clock::now();
    std::string linkErr;
    bool linked = false;
    if (opts.emitLib || opts.emitShared) {
        std::string stem = fs::path(opts.inputPath).stem().string();
        std::string libOut = opts.outputPath;
        if (libOut.empty()) {
            if (opts.emitShared) {
#ifdef _WIN32
                libOut = stem + ".dll";
#else
                libOut = "lib" + stem + ".so";
#endif
            } else {
                libOut = "lib" + stem + ".a";
            }
        }
        linked = Toolchain::packageLibrary(linkObjPaths, libOut, opts.emitShared, exeDir_, opts, linkErr);
    } else {
        std::string exeOut = opts.outputPath.empty()
#ifdef _WIN32
                                 ? (fs::path(opts.inputPath).stem().string() + ".exe")
#else
                                 ? fs::path(opts.inputPath).stem().string()
#endif
                                 : opts.outputPath;
        linked = Toolchain::linkObjects(linkObjPaths, exeOut, exeDir_, opts, linkErr);
    }
    if (!tmpObj.empty()) fs::remove(tmpObj);
    auto tEnd = Clock::now();
    timings.emitLinkMs = elapsedMs(tLinkStart, tEnd);
    timings.totalMs = elapsedMs(totalStart, tEnd);
    if (opts.showTimings) {
        if (opts.incrementalModules) {
            std::cerr << "[incremental] modules_cached=" << cachedModCount
                      << ", modules_compiled=" << compiledModCount << "\n";
        }
        printTimings(timings, cacheHit);
    }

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
    std::cout << "Iyal v" << IYAL_VERSION << " Interactive REPL (LLVM ORC JIT). Type ':quit' to exit, ':clear' to reset.\n";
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
                         startsWith("maradha ") || startsWith("serku ") || startsWith("veliyil ") ||
                         startsWith("pothu ") || startsWith("thani ");

        std::string progSrc = accumulatedDefs + "\n";
        if (isTopDecl) {
            progSrc += snippet + "\nseyal thodakkam() : en64 { thiruppu 0; }\n";
        } else {
            std::string trimmed = snippet;
            while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r' || trimmed.back() == ' ')) {
                trimmed.pop_back();
            }
            if (!trimmed.empty() && (trimmed.back() == ';' || trimmed.back() == '}')) {
                progSrc += "seyal thodakkam() : en64 {\n" + snippet + "\nthiruppu 0;\n}\n";
            } else {
                progSrc += "seyal thodakkam() : en64 { thiruppu (" + trimmed + ") aaga en64; }\n";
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
