#include "codegen/CodeGen.hpp"
#include "diagnostics/DiagnosticEngine.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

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
              << "  -o <file>       Output file path\n"
              << "  --emit-llvm     Emit LLVM IR (.ll)\n"
              << "  -c              Emit object file (.o/.obj)\n"
              << "  -O0|-O1|-O2|-O3 Optimization level (default: -O0)\n"
              << "  -h, --help      Show this help\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage();
        return 1;
    }

    std::string inputPath;
    std::string outputPath;
    bool emitLLVM = false;
    bool emitObj = false;
    iyal::OptLevel optLevel = iyal::OptLevel::O0;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage();
            return 0;
        } else if (arg == "--emit-llvm") {
            emitLLVM = true;
        } else if (arg == "-c") {
            emitObj = true;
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
            inputPath = arg;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        }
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

    if (!diag.hasErrors()) {
        iyal::ModuleLoader loader;
        if (!loader.resolveImports(*program, inputPath)) {
            for (const auto& e : loader.errors()) {
                diag.reportError(e.loc, e.message);
            }
        }
    }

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

    iyal::CodeGen cg(sema, fs::path(inputPath).stem().string());
    if (!cg.generate(*program)) {
        for (const auto& e : cg.errors()) {
            std::cerr << "CodeGen error: " << e << "\n";
        }
        return 1;
    }

    cg.optimize(optLevel, true);

    if (emitLLVM) {
        std::string out = outputPath.empty() ? (fs::path(inputPath).stem().string() + ".ll") : outputPath;
        std::string err;
        if (!cg.emitIRFile(out, err)) {
            std::cerr << "Error writing IR: " << err << "\n";
            return 1;
        }
        return 0;
    }

    if (emitObj) {
        std::string out = outputPath.empty() ? (fs::path(inputPath).stem().string() + ".o") : outputPath;
        std::string err;
        if (!cg.emitObjectFile(out, err)) {
            std::cerr << "Error writing object file: " << err << "\n";
            return 1;
        }
        return 0;
    }

    // Emit temporary object file and link native executable
    std::string exeOut = outputPath.empty()
#ifdef _WIN32
                             ? (fs::path(inputPath).stem().string() + ".exe")
#else
                             ? fs::path(inputPath).stem().string()
#endif
                             : outputPath;
    std::string tmpObj = (fs::temp_directory_path() / (fs::path(inputPath).stem().string() + "_iyal_tmp.o")).string();
    std::string err;
    if (!cg.emitObjectFile(tmpObj, err)) {
        std::cerr << "Error emitting object file: " << err << "\n";
        return 1;
    }

    std::string linkCmd = "clang \"" + tmpObj + "\"";
    fs::path rtPath = fs::path(inputPath).parent_path() / "runtime" / "iyal_rt.c";
    if (!fs::exists(rtPath)) rtPath = fs::path(inputPath).parent_path().parent_path() / "runtime" / "iyal_rt.c";
    if (!fs::exists(rtPath)) rtPath = fs::path("runtime") / "iyal_rt.c";
    if (fs::exists(rtPath)) {
        linkCmd += " \"" + rtPath.string() + "\"";
    }
    linkCmd += " -o \"" + exeOut + "\"";
#ifdef _WIN32
    linkCmd += " -lws2_32";
#endif
    int rc = std::system(linkCmd.c_str());
    fs::remove(tmpObj);
    if (rc != 0) {
        std::cerr << "Linker failed (command: " << linkCmd << ")\n";
        return 1;
    }

    return 0;
}
