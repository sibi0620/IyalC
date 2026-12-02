#pragma once

#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace iyal {

struct FrontendDiagnostic {
    bool isWarning = false;
    SourceLocation loc;
    std::string message;
    std::string hint;
};

struct FrontendResult {
    std::unique_ptr<Program> program;
    std::unique_ptr<SemanticAnalyzer> sema;
    std::unordered_set<std::string> loadedFiles;
    std::vector<FrontendDiagnostic> diagnostics;
    bool hasErrors = false;
};

inline std::vector<std::string> buildDefaultSearchDirs(
    const std::filesystem::path& exeDir = {},
    const std::vector<std::string>& extraDirs = {}) {
    std::vector<std::string> dirs{std::filesystem::current_path().string()};
    for (const auto& d : extraDirs) {
        if (!d.empty()) dirs.push_back(d);
    }
    if (!exeDir.empty()) {
        dirs.push_back(exeDir.string());
        dirs.push_back(exeDir.parent_path().string());
    }
    return dirs;
}

inline FrontendResult runFrontendPipeline(const std::string& source,
                                          const std::string& filename,
                                          const std::vector<std::string>& searchDirs,
                                          ModuleCache* moduleCache = nullptr,
                                          bool filterMainFileWarnings = true) {
    FrontendResult res;

    Lexer lexer(source, filename);
    auto tokens = lexer.tokenizeAll();
    for (const auto& e : lexer.errors()) {
        res.diagnostics.push_back({false, e.loc, e.message, ""});
        res.hasErrors = true;
    }

    Parser parser(std::move(tokens));
    res.program = parser.parseProgram();
    for (const auto& e : parser.errors()) {
        res.diagnostics.push_back({false, e.loc, e.message, e.hint});
        res.hasErrors = true;
    }

    ModuleLoader loader(searchDirs, moduleCache);
    if (!res.hasErrors) {
        if (!loader.resolveImports(*res.program, filename)) {
            for (const auto& e : loader.errors()) {
                res.diagnostics.push_back({false, e.loc, e.message, ""});
                res.hasErrors = true;
            }
        }
        res.loadedFiles = loader.loadedFiles();
    }

    res.sema = std::make_unique<SemanticAnalyzer>();
    if (!res.hasErrors) {
        res.sema->analyze(*res.program);
        for (const auto& e : res.sema->errors()) {
            res.diagnostics.push_back({false, e.loc, e.message, e.hint});
            res.hasErrors = true;
        }
        for (const auto& w : res.sema->warnings()) {
            if (!filterMainFileWarnings || w.loc.filename == filename || w.loc.filename == "<input>") {
                res.diagnostics.push_back({true, w.loc, w.message, w.hint});
            }
        }
    }

    return res;
}

} // namespace iyal
