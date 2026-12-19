#pragma once

#include "compiler/CompileOptions.hpp"
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace iyal {

class BuildCache {
public:
    static std::string computeHash(const std::string& entryPath,
                                   const std::string& entrySource,
                                   const std::unordered_set<std::string>& loadedFiles,
                                   const CompileOptions& opts,
                                   const std::unordered_map<std::string, std::string>* loadedSources = nullptr);

    static bool tryRestoreObject(const std::string& cacheDir,
                                 const std::string& hash,
                                 std::string& outObjPath);

    static void storeObject(const std::string& cacheDir,
                            const std::string& hash,
                            const std::string& objPath);
};

} // namespace iyal
