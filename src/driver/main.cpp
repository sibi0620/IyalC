#include "compiler/CompileOptions.hpp"
#include "compiler/CompilerPipeline.hpp"
#include "compiler/ProjectManifest.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

namespace {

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
              << "  --emit-mir        Emit lowered Iyal MIR CFG (.mir)\n"
              << "  -c                Emit object file (.o/.obj)\n"
              << "  --lib             Package static archive (lib<name>.a)\n"
              << "  --shared          Package shared library (.so/.dll)\n"
              << "  --emit-header <h> Emit C/C++ FFI header (.h)\n"
              << "  --sanitize=<list> Enable address and/or undefined sanitizers\n"
              << "  -g                Emit DWARF debug information\n"
              << "  --run             Execute directly in memory via LLVM ORC JIT\n"
              << "  --test            Compile or execute 'sothanai' test blocks\n"
              << "  --repl            Start an interactive Iyal REPL session\n"
              << "  --cache           Enable incremental object file caching (.iyal-cache)\n"
              << "  --incremental     Enable per-module separate compilation (.iyal-cache/mods)\n"
              << "  --cache-dir <dir> Custom incremental object cache directory\n"
              << "  --timings         Print per-stage compilation timings\n"
              << "  -O0|-O1|-O2|-O3   Optimization level (default: -O0)\n"
              << "  -v, --version     Show compiler version\n"
              << "  -h, --help        Show this help\n";
}

int runFormatterForward(int argc, char** argv, const fs::path& exeDir) {
    std::error_code exeEc;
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
    return (std::system(cmd.c_str()) == 0) ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage();
        return 1;
    }

    std::error_code exeEc;
    fs::path exeDir = fs::weakly_canonical(fs::path(argv[0]), exeEc).parent_path();
    iyal::CompilerPipeline pipeline(exeDir);

    iyal::CliSubcommand subcmd = iyal::CliSubcommand::None;
    int startIdx = 1;
    std::string firstArg = argv[1];
    if (firstArg == "init") {
        subcmd = iyal::CliSubcommand::Init;
        startIdx = 2;
    } else if (firstArg == "build") {
        subcmd = iyal::CliSubcommand::Build;
        startIdx = 2;
    } else if (firstArg == "run") {
        subcmd = iyal::CliSubcommand::Run;
        startIdx = 2;
    } else if (firstArg == "test") {
        subcmd = iyal::CliSubcommand::Test;
        startIdx = 2;
    } else if (firstArg == "clean") {
        return iyal::cmdCleanProject();
    } else if (firstArg == "fmt") {
        return runFormatterForward(argc, argv, exeDir);
    }

    iyal::CompileOptions opts;
    bool replMode = false;
    bool explicitOpt = false;
    std::string initName;
    if (subcmd == iyal::CliSubcommand::Test) opts.testMode = true;
    if (subcmd == iyal::CliSubcommand::Run) opts.runJitMode = true;

    for (int i = startIdx; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage();
            return 0;
        } else if (arg == "-v" || arg == "--version") {
            std::cout << "iyalc " << IYAL_VERSION << "\n";
            return 0;
        } else if (arg == "--") {
            for (int j = i + 1; j < argc; ++j) opts.runArgs.push_back(argv[j]);
            break;
        } else if (arg == "--emit-llvm") {
            opts.emitLLVM = true;
        } else if (arg == "--emit-mir") {
            opts.emitMIR = true;
        } else if (arg == "-c") {
            opts.emitObj = true;
        } else if (arg == "--incremental") {
            opts.incrementalModules = true;
            opts.useCache = true;
        } else if (arg == "--lib") {
            opts.emitLib = true;
        } else if (arg == "--shared") {
            opts.emitShared = true;
        } else if (arg == "--emit-header" && i + 1 < argc) {
            opts.emitHeaderPath = argv[++i];
        } else if (arg.rfind("--sanitize=", 0) == 0) {
            std::string list = arg.substr(11);
            if (list.find("address") != std::string::npos || list.find("asan") != std::string::npos) {
                opts.sanitizeAddress = true;
            }
            if (list.find("undefined") != std::string::npos || list.find("ubsan") != std::string::npos) {
                opts.sanitizeUndefined = true;
            }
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
        } else if (arg == "--timings") {
            opts.showTimings = true;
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
            if (subcmd == iyal::CliSubcommand::Init && initName.empty()) {
                initName = arg;
            } else if (subcmd == iyal::CliSubcommand::Run) {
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
        return pipeline.runInteractiveRepl();
    }

    if (subcmd == iyal::CliSubcommand::Init) {
        return iyal::cmdInitProject(initName);
    }

    iyal::IyalManifest manifest;
    std::error_code mEc;
    bool hasManifest = fs::exists(fs::current_path() / "iyal.toml", mEc) &&
                       iyal::loadIyalManifest(fs::current_path() / "iyal.toml", manifest);
    if (hasManifest) {
        iyal::applyManifestToOptions(manifest, opts);
    }

    if (subcmd == iyal::CliSubcommand::Build || subcmd == iyal::CliSubcommand::Run) {
        if (!hasManifest) {
            std::cerr << "Error: could not find 'iyal.toml' in current directory.\n";
            return 1;
        }
        opts.inputPath = (fs::current_path() / manifest.entry).string();
        if (!explicitOpt) {
            opts.optLevel = iyal::parseOptLevelStr(manifest.opt);
        }
        if (subcmd == iyal::CliSubcommand::Build) {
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
        return pipeline.compileOrRunFile(opts);
    }

    if (subcmd == iyal::CliSubcommand::Test) {
        std::string target = opts.inputPath.empty() ? "." : opts.inputPath;
        return pipeline.runTestTarget(target, opts);
    }

    if (opts.inputPath.empty()) {
        std::cerr << "Error: no input file specified.\n";
        return 1;
    }

    if (opts.testMode) {
        return pipeline.runTestTarget(opts.inputPath, opts);
    }

    return pipeline.compileOrRunFile(opts);
}
