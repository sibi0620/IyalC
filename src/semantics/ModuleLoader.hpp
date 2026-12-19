#pragma once

#include "ast/AST.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace iyal {

struct ModuleError {
    SourceLocation loc;
    std::string message;
};

struct ExportedSymbol {
    std::string name;
    bool isPublic = true;
    SourceLocation loc;
    std::string originModulePath;
};

struct ModuleUnit {
    std::string canonicalPath;
    std::string logicalName;
    std::unordered_map<std::string, ExportedSymbol> exports;
    std::vector<std::string> dependencies;
};

struct ModuleGraph {
    std::vector<std::string> loadOrder; // Topological order of loaded dependency files
    std::unordered_map<std::string, ModuleUnit> units;
    std::unordered_map<const ImportDecl*, std::string> importTargets;

    const ModuleUnit* findUnit(const std::string& canonicalPath) const {
        auto it = units.find(canonicalPath);
        return it != units.end() ? &it->second : nullptr;
    }

    const ModuleUnit* resolveImportUnit(const ImportDecl* imp) const {
        auto it = importTargets.find(imp);
        if (it == importTargets.end()) return nullptr;
        return findUnit(it->second);
    }

    void clear() {
        loadOrder.clear();
        units.clear();
        importTargets.clear();
    }
};

struct ModuleCache {
    std::unordered_map<std::string, std::string> sourceFiles;
    std::unordered_map<std::string, std::string> resolvedPaths;
    std::unordered_map<std::string, std::shared_ptr<const Program>> parsedModules;
};

class ModuleLoader {
public:
    explicit ModuleLoader(std::vector<std::string> searchDirs = {},
                          ModuleCache* cache = nullptr,
                          std::unordered_map<std::string, std::string> packageRoots = {});

    bool resolveImports(Program& program, const std::string& entryFilePath,
                        const std::string& targetTriple = "");

    const std::vector<ModuleError>& errors() const { return errors_; }
    bool hasErrors() const { return !errors_.empty(); }
    const std::unordered_set<std::string>& loadedFiles() const { return loadedFiles_; }
    const std::unordered_map<std::string, std::string>& loadedSources() const { return loadedSources_; }
    const ModuleGraph& graph() const { return graph_; }
    std::unordered_set<std::string> takeLoadedFiles() { return std::move(loadedFiles_); }
    std::unordered_map<std::string, std::string> takeLoadedSources() { return std::move(loadedSources_); }
    ModuleGraph takeGraph() { return std::move(graph_); }

private:
    enum class VisitState { Visiting, Visited };

    std::vector<std::string> searchDirs_;
    ModuleCache* cache_ = nullptr;
    std::unordered_map<std::string, std::string> packageRoots_;
    std::unordered_set<std::string> loadedFiles_;
    std::unordered_map<std::string, std::string> loadedSources_;
    std::unordered_map<std::string, VisitState> visitStates_;
    std::vector<std::string> loadingStack_;
    ModuleGraph graph_;
    std::vector<ModuleError> errors_;
    std::string targetOs_;
    std::string targetArch_;

    std::string findModuleFile(const ImportDecl& imp, const std::string& baseDir) const;
    bool loadModuleRecursive(const std::string& filePath,
                             const std::string& logicalName,
                             std::vector<std::unique_ptr<Stmt>>& outDecls,
                             const ImportDecl* requester);
    void validateRequestedItems(const ImportDecl* requester, const ModuleUnit& unit);
};

} // namespace iyal
