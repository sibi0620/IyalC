#pragma once

#include "ast/AST.hpp"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace iyal {

struct ModuleError {
    SourceLocation loc;
    std::string message;
};

struct ModuleCache {
    std::unordered_map<std::string, std::string> sourceFiles;
    std::unordered_map<std::string, std::string> resolvedPaths;
};

class ModuleLoader {
public:
    explicit ModuleLoader(std::vector<std::string> searchDirs = {}, ModuleCache* cache = nullptr);

    bool resolveImports(Program& program, const std::string& entryFilePath);

    const std::vector<ModuleError>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }
    const std::unordered_set<std::string>& loadedFiles() const { return loadedFiles_; }

private:
    std::vector<std::string> searchDirs_;
    ModuleCache* cache_ = nullptr;
    std::unordered_set<std::string> loadedFiles_;
    std::vector<ModuleError> errors_;

    std::string findModuleFile(const ImportDecl& imp, const std::string& baseDir) const;
    bool loadModuleRecursive(const std::string& filePath,
                             std::vector<std::unique_ptr<Stmt>>& outDecls,
                             const ImportDecl* requester);
};

} // namespace iyal
