#pragma once

#include "ast/AST.hpp"
#include <string>
#include <unordered_set>
#include <vector>

namespace iyal {

struct ModuleError {
    SourceLocation loc;
    std::string message;
};

class ModuleLoader {
public:
    explicit ModuleLoader(std::vector<std::string> searchDirs = {});

    bool resolveImports(Program& program, const std::string& entryFilePath);

    const std::vector<ModuleError>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }
    const std::unordered_set<std::string>& loadedFiles() const { return loadedFiles_; }

private:
    std::vector<std::string> searchDirs_;
    std::unordered_set<std::string> loadedFiles_;
    std::vector<ModuleError> errors_;

    std::string findModuleFile(const ImportDecl& imp, const std::string& baseDir) const;
    bool loadModuleRecursive(const std::string& filePath,
                             std::vector<std::unique_ptr<Stmt>>& outDecls,
                             const ImportDecl* requester);
};

} // namespace iyal
