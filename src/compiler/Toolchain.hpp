#pragma once

#include "compiler/CompileOptions.hpp"
#include <filesystem>
#include <string>

namespace iyal {

class Toolchain {
public:
    static std::filesystem::path findRuntimeBridge(const std::string& inputPath,
                                                   const std::filesystem::path& exeDir);

    static bool linkExecutable(const std::string& objPath,
                               const std::string& exeOut,
                               const std::filesystem::path& exeDir,
                               const CompileOptions& opts,
                               std::string& errOut);
};

} // namespace iyal
