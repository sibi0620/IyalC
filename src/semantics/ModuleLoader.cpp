#include "semantics/ModuleLoader.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace iyal {

namespace {
std::string getDeclName(const Stmt* s) {
    if (auto* fn = dynamic_cast<const FuncDecl*>(s)) return fn->name;
    if (auto* ext = dynamic_cast<const ExternDecl*>(s)) return ext->name;
    if (auto* st = dynamic_cast<const StructDecl*>(s)) return st->name;
    if (auto* en = dynamic_cast<const EnumDecl*>(s)) return en->name;
    if (auto* cls = dynamic_cast<const ClassDecl*>(s)) return cls->name;
    if (auto* al = dynamic_cast<const TypeAliasDecl*>(s)) return al->name;
    return "";
}
} // namespace

ModuleLoader::ModuleLoader(std::vector<std::string> searchDirs, ModuleCache* cache)
    : searchDirs_(std::move(searchDirs)), cache_(cache) {}

std::string ModuleLoader::findModuleFile(const ImportDecl& imp, const std::string& baseDir) const {
    std::string cacheKey;
    if (cache_) {
        cacheKey = baseDir + '\n' + (!imp.path.empty() ? ("P:" + imp.path) : ("L:" + std::string(imp.isDollarLib ? "$" : "") + imp.libName));
        if (auto it = cache_->resolvedPaths.find(cacheKey); it != cache_->resolvedPaths.end()) {
            return it->second;
        }
    }
    std::vector<fs::path> candidates;
    if (!imp.path.empty()) {
        candidates.push_back(fs::path(baseDir) / imp.path);
        candidates.push_back(fs::path(baseDir).parent_path() / imp.path);
        candidates.push_back(fs::path(imp.path));
    } else {
        std::string rel = imp.libName + ".iyal";
        std::string stdRel = (fs::path("std") / rel).string();
        if (imp.isDollarLib) {
            candidates.push_back(fs::path(baseDir) / stdRel);
            candidates.push_back(fs::path(baseDir).parent_path() / stdRel);
            candidates.push_back(fs::path(stdRel));
        } else {
            candidates.push_back(fs::path(baseDir) / rel);
            candidates.push_back(fs::path(baseDir) / stdRel);
            candidates.push_back(fs::path(baseDir).parent_path() / stdRel);
            candidates.push_back(fs::path(stdRel));
            candidates.push_back(fs::path(rel));
        }
    }
    auto addSearchDir = [&](const char* dirStr) {
        if (!dirStr || !*dirStr) return;
        if (!imp.path.empty()) {
            candidates.push_back(fs::path(dirStr) / imp.path);
        } else {
            candidates.push_back(fs::path(dirStr) / (imp.libName + ".iyal"));
            candidates.push_back(fs::path(dirStr) / "std" / (imp.libName + ".iyal"));
        }
    };

    for (const auto& dir : searchDirs_) {
        addSearchDir(dir.c_str());
    }
    addSearchDir(std::getenv("IYAL_STD_PATH"));
    addSearchDir(std::getenv("IYAL_SOURCE_DIR"));
#ifdef IYAL_BUILTIN_SOURCE_DIR
    addSearchDir(IYAL_BUILTIN_SOURCE_DIR);
#endif

    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::exists(c, ec) && fs::is_regular_file(c, ec)) {
            std::string found = fs::weakly_canonical(c, ec).string();
            if (cache_) cache_->resolvedPaths[cacheKey] = found;
            return found;
        }
    }
    return "";
}

bool ModuleLoader::loadModuleRecursive(const std::string& filePath,
                                       std::vector<std::unique_ptr<Stmt>>& outDecls,
                                       const ImportDecl* requester) {
    if (loadedFiles_.count(filePath)) {
        return true; // already loaded into program
    }
    loadedFiles_.insert(filePath);

    std::string sourceText;
    if (cache_) {
        if (auto it = cache_->sourceFiles.find(filePath); it != cache_->sourceFiles.end()) {
            sourceText = it->second;
        }
    }
    if (sourceText.empty()) {
        std::ifstream ifs(filePath, std::ios::binary);
        if (!ifs) {
            errors_.push_back({requester ? requester->loc : SourceLocation{},
                               "Could not open module file '" + filePath + "'"});
            return false;
        }
        std::ostringstream oss;
        oss << ifs.rdbuf();
        sourceText = oss.str();
        if (cache_) cache_->sourceFiles[filePath] = sourceText;
    }

    Lexer lex(std::move(sourceText), filePath);
    auto tokens = lex.tokenizeAll();
    if (lex.hasErrors()) {
        for (const auto& e : lex.errors()) {
            errors_.push_back({e.loc, e.message});
        }
        return false;
    }

    Parser parser(std::move(tokens));
    auto modProg = parser.parseProgram();
    if (parser.hasErrors()) {
        for (const auto& e : parser.errors()) {
            errors_.push_back({e.loc, e.message});
        }
        return false;
    }

    // Validate requested items exist in this module
    if (requester && !requester->items.empty()) {
        std::unordered_set<std::string> exported;
        if (requester->libName == "sorgal") {
            exported.insert("c_sorgal");
            exported.insert("sorgal");
        }
        for (const auto& d : modProg->declarations) {
            std::string n = getDeclName(d.get());
            if (!n.empty()) exported.insert(n);
        }
        for (const auto& item : requester->items) {
            if (!exported.count(item)) {
                errors_.push_back({requester->loc,
                                   "Module '" + requester->libName + "' does not export '" + item + "'"});
            }
        }
    }

    std::string modDir = fs::path(filePath).parent_path().string();
    for (auto& d : modProg->declarations) {
        if (auto* subImp = dynamic_cast<ImportDecl*>(d.get())) {
            std::string subPath = findModuleFile(*subImp, modDir);
            if (subPath.empty()) {
                errors_.push_back({subImp->loc, "Could not find imported module"});
                return false;
            }
            if (!loadModuleRecursive(subPath, outDecls, subImp)) return false;
            if (!subImp->alias.empty()) {
                outDecls.push_back(std::move(d));
            }
        } else if (dynamic_cast<TestDecl*>(d.get())) {
            // Skip unit test blocks inside imported dependency modules
        } else {
            outDecls.push_back(std::move(d));
        }
    }
    return !hasErrors();
}

bool ModuleLoader::resolveImports(Program& program, const std::string& entryFilePath) {
    errors_.clear();
    loadedFiles_.clear();
    std::error_code ec;
    fs::path canonEntryPath = fs::weakly_canonical(entryFilePath, ec);
    std::string canonEntry = canonEntryPath.string();
    if (!canonEntry.empty()) loadedFiles_.insert(canonEntry);

    std::string baseDir = (canonEntryPath.empty() ? fs::current_path() : canonEntryPath).parent_path().string();
    std::vector<std::unique_ptr<Stmt>> merged;

    for (auto& decl : program.declarations) {
        if (auto* imp = dynamic_cast<ImportDecl*>(decl.get())) {
            std::string modPath = findModuleFile(*imp, baseDir);
            if (modPath.empty()) {
                std::string name = !imp->path.empty() ? imp->path : imp->libName;
                errors_.push_back({imp->loc, "Could not find imported module '" + name + "'"});
                continue;
            }
            loadModuleRecursive(modPath, merged, imp);
            // Keep aliased ImportDecl so SemanticAnalyzer binds the alias
            if (!imp->alias.empty()) {
                merged.push_back(std::move(decl));
            }
        } else {
            merged.push_back(std::move(decl));
        }
    }

    program.declarations = std::move(merged);
    return !hasErrors();
}

} // namespace iyal
