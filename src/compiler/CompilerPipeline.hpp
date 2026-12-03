#pragma once

#include "compiler/CompileOptions.hpp"
#include "semantics/ModuleLoader.hpp"
#include <filesystem>
#include <string>

namespace iyal {

struct StageTimings {
    double lexParseMs = 0.0;
    double moduleResolveMs = 0.0;
    double semaMs = 0.0;
    double codegenMs = 0.0;
    double optMs = 0.0;
    double emitLinkMs = 0.0;
    double totalMs = 0.0;
};

class CompilerPipeline {
public:
    explicit CompilerPipeline(std::filesystem::path exeDir = {});

    int compileOrRunFile(const CompileOptions& opts, ModuleCache* modCache = nullptr);
    int runTestTarget(const std::string& targetPath, CompileOptions baseOpts);
    int runInteractiveRepl();

private:
    std::filesystem::path exeDir_;

    static void printTimings(const StageTimings& t, bool cacheHit);
};

} // namespace iyal
