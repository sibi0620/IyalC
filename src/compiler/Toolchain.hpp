#pragma once

#include "compiler/CompileOptions.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace iyal {

class Toolchain {
public:
    static std::filesystem::path makeUniqueTempPath(const std::string& prefix,
                                                    const std::string& ext);

    static std::filesystem::path findRuntimeBridge(const std::string& inputPath,
                                                   const std::filesystem::path& exeDir);

    static bool linkObjects(const std::vector<std::string>& objPaths,
                            const std::string& exeOut,
                            const std::filesystem::path& exeDir,
                            const CompileOptions& opts,
                            std::string& errOut);

    static bool linkExecutable(const std::string& objPath,
                               const std::string& exeOut,
                               const std::filesystem::path& exeDir,
                               const CompileOptions& opts,
                               std::string& errOut);

    static bool packageLibrary(const std::vector<std::string>& objPaths,
                               const std::string& libOut,
                               bool isShared,
                               const std::filesystem::path& exeDir,
                               const CompileOptions& opts,
                               std::string& errOut);
};

} // namespace iyal
