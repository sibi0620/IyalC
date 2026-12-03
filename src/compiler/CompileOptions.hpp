#pragma once

#include "codegen/CodeGen.hpp"
#include <string>
#include <unordered_map>
#include <vector>

namespace iyal {

enum class CliSubcommand {
    None,
    Init,
    Build,
    Run,
    Test,
    Clean,
    Fmt
};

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
    bool showTimings = false;
    std::vector<std::string> runArgs;
    std::vector<std::string> extraSearchDirs;
    std::unordered_map<std::string, std::string> packageRoots;
    std::vector<std::string> libDirs;
    std::vector<std::string> libs;
    OptLevel optLevel = OptLevel::O0;
};

OptLevel parseOptLevelStr(const std::string& optStr);
std::string readTextFile(const std::string& path, bool& ok);

} // namespace iyal
