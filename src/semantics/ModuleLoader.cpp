#include "semantics/ModuleLoader.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/ASTCloner.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace iyal {

namespace {

struct DeclMeta {
    std::string name;
    bool isPublic = true;
    SourceLocation loc;
};

DeclMeta getDeclMeta(const Stmt* s) {
    if (auto* fn = dynamic_cast<const FuncDecl*>(s)) return {fn->name, fn->isPublic, fn->loc};
    if (auto* ext = dynamic_cast<const ExternDecl*>(s)) return {ext->name, ext->isPublic, ext->loc};
    if (auto* st = dynamic_cast<const StructDecl*>(s)) return {st->name, st->isPublic, st->loc};
    if (auto* en = dynamic_cast<const EnumDecl*>(s)) return {en->name, en->isPublic, en->loc};
    if (auto* cls = dynamic_cast<const ClassDecl*>(s)) return {cls->name, cls->isPublic, cls->loc};
    if (auto* ifc = dynamic_cast<const InterfaceDecl*>(s)) return {ifc->name, ifc->isPublic, ifc->loc};
    if (auto* al = dynamic_cast<const TypeAliasDecl*>(s)) return {al->name, al->isPublic, al->loc};
    if (auto* vd = dynamic_cast<const VarDeclStmt*>(s)) return {vd->name, vd->isPublic, vd->loc};
    return {};
}

bool shouldKeepImportDecl(const ImportDecl* imp) {
    if (!imp) return false;
    if (!imp->alias.empty()) return true;
    for (const auto& spec : imp->itemSpecs) {
        if (!spec.alias.empty()) return true;
    }
    return false;
}

std::string importDisplayName(const ImportDecl* imp) {
    if (!imp) return "";
    if (!imp->libName.empty()) return imp->libName;
    return imp->path;
}

std::string formatCycleChain(const std::vector<std::string>& stack, const std::string& target) {
    std::ostringstream oss;
    size_t start = 0;
    for (size_t i = 0; i < stack.size(); ++i) {
        if (stack[i] == target) {
            start = i;
            break;
        }
    }
    for (size_t i = start; i < stack.size(); ++i) {
        oss << fs::path(stack[i]).filename().string() << " -> ";
    }
    oss << fs::path(target).filename().string();
    return oss.str();
}

void pushModuleCandidates(std::vector<fs::path>& candidates,
                          const fs::path& root,
                          const std::string& libRel,
                          bool includeStdSubdir) {
    if (root.empty()) return;
    candidates.push_back(root / (libRel + ".iyal"));
    candidates.push_back(root / libRel / "mod.iyal");
    candidates.push_back(root / libRel / "index.iyal");
    if (includeStdSubdir) {
        candidates.push_back(root / "std" / (libRel + ".iyal"));
        candidates.push_back(root / "std" / libRel / "mod.iyal");
    }
}

} // namespace

ModuleLoader::ModuleLoader(std::vector<std::string> searchDirs,
                           ModuleCache* cache,
                           std::unordered_map<std::string, std::string> packageRoots)
    : searchDirs_(std::move(searchDirs)),
      cache_(cache),
      packageRoots_(std::move(packageRoots)) {}

std::string ModuleLoader::findModuleFile(const ImportDecl& imp, const std::string& baseDir) const {
    std::string cacheKey;
    if (cache_) {
        cacheKey = baseDir + '\n' +
                   (!imp.path.empty() ? ("P:" + imp.path) : ("L:" + imp.libName));
        if (auto it = cache_->resolvedPaths.find(cacheKey); it != cache_->resolvedPaths.end()) {
            return it->second;
        }
    }

    std::vector<fs::path> candidates;
    if (!imp.path.empty()) {
        candidates.push_back(fs::path(baseDir) / imp.path);
        candidates.push_back(fs::path(baseDir).parent_path() / imp.path);
        candidates.push_back(fs::path(imp.path));
        for (const auto& dir : searchDirs_) {
            if (!dir.empty()) candidates.push_back(fs::path(dir) / imp.path);
        }
        if (const char* envSrc = std::getenv("IYAL_SOURCE_DIR")) {
            if (*envSrc) candidates.push_back(fs::path(envSrc) / imp.path);
        }
#ifdef IYAL_BUILTIN_SOURCE_DIR
        candidates.push_back(fs::path(IYAL_BUILTIN_SOURCE_DIR) / imp.path);
#endif
    } else {
        fs::path libFs(imp.libName);
        std::string libStr = libFs.generic_string();

        // Check declared package roots first (`pkg/submod` or `pkg`)
        if (!packageRoots_.empty()) {
            size_t slashPos = libStr.find('/');
            std::string pkgName = (slashPos == std::string::npos) ? libStr : libStr.substr(0, slashPos);
            auto pkgIt = packageRoots_.find(pkgName);
            if (pkgIt != packageRoots_.end()) {
                fs::path pkgRoot(pkgIt->second);
                if (slashPos == std::string::npos) {
                    pushModuleCandidates(candidates, pkgRoot / "src", pkgName, false);
                    candidates.push_back(pkgRoot / "src" / "lib.iyal");
                    candidates.push_back(pkgRoot / "src" / "main.iyal");
                    pushModuleCandidates(candidates, pkgRoot, pkgName, false);
                } else {
                    std::string subMod = libStr.substr(slashPos + 1);
                    pushModuleCandidates(candidates, pkgRoot / "src", subMod, false);
                    pushModuleCandidates(candidates, pkgRoot, subMod, false);
                }
            }
        }

        pushModuleCandidates(candidates, fs::path(baseDir), libStr, true);
        pushModuleCandidates(candidates, fs::path(baseDir).parent_path(), libStr, true);
        pushModuleCandidates(candidates, fs::path("."), libStr, true);

        auto addSearchDir = [&](const char* dirStr) {
            if (!dirStr || !*dirStr) return;
            pushModuleCandidates(candidates, fs::path(dirStr), libStr, true);
        };
        for (const auto& dir : searchDirs_) {
            addSearchDir(dir.c_str());
        }
        addSearchDir(std::getenv("IYAL_STD_PATH"));
        addSearchDir(std::getenv("IYAL_SOURCE_DIR"));
#ifdef IYAL_BUILTIN_SOURCE_DIR
        addSearchDir(IYAL_BUILTIN_SOURCE_DIR);
#endif
    }

    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::exists(c, ec) && fs::is_regular_file(c, ec)) {
            std::error_code canonEc;
            fs::path canon = fs::canonical(c, canonEc);
            std::string found = canonEc ? fs::weakly_canonical(c, ec).string() : canon.string();
            if (cache_) cache_->resolvedPaths[cacheKey] = found;
            return found;
        }
    }
    return "";
}

void ModuleLoader::validateRequestedItems(const ImportDecl* requester, const ModuleUnit& unit) {
    if (!requester) return;
    auto checkOne = [&](const std::string& itemName, const SourceLocation& loc) {
        auto it = unit.exports.find(itemName);
        if (it == unit.exports.end()) {
            errors_.push_back({loc,
                               "Module '" + importDisplayName(requester) + "' does not export '" + itemName + "'"});
            return;
        }
        if (!it->second.isPublic) {
            errors_.push_back({loc,
                               "Cannot import private ('thani') symbol '" + itemName + "' from module '" +
                                   importDisplayName(requester) + "'"});
        }
    };

    if (!requester->itemSpecs.empty()) {
        for (const auto& spec : requester->itemSpecs) {
            checkOne(spec.name, spec.loc.line > 0 ? spec.loc : requester->loc);
        }
    } else if (!requester->items.empty()) {
        for (const auto& item : requester->items) {
            checkOne(item, requester->loc);
        }
    }
}

bool ModuleLoader::loadModuleRecursive(const std::string& filePath,
                                       const std::string& logicalName,
                                       std::vector<std::unique_ptr<Stmt>>& outDecls,
                                       const ImportDecl* requester) {
    // Deduplicate paths that refer to the same physical file (e.g. mixed-case on Windows/WSL drvfs)
    std::string canonicalKey = filePath;
    if (!visitStates_.count(canonicalKey)) {
        std::error_code eqEc;
        for (const auto& kv : visitStates_) {
            if (fs::equivalent(fs::path(kv.first), fs::path(filePath), eqEc) && !eqEc) {
                canonicalKey = kv.first;
                break;
            }
        }
    }
    if (auto visIt = visitStates_.find(canonicalKey); visIt != visitStates_.end()) {
        if (visIt->second == VisitState::Visiting) {
            errors_.push_back({requester ? requester->loc : SourceLocation{},
                               "Circular module import detected: " + formatCycleChain(loadingStack_, canonicalKey)});
            return false;
        }
        // Already loaded cleanly; still validate requester's selective/visibility items
        if (const ModuleUnit* unit = graph_.findUnit(canonicalKey)) {
            validateRequestedItems(requester, *unit);
        }
        return !hasErrors();
    }

    visitStates_[filePath] = VisitState::Visiting;
    loadingStack_.push_back(filePath);
    loadedFiles_.insert(filePath);

    std::string sourceText;
    bool foundInCache = false;
    if (cache_) {
        if (auto it = cache_->sourceFiles.find(filePath); it != cache_->sourceFiles.end()) {
            sourceText = it->second;
            foundInCache = true;
        }
    }
    if (!foundInCache) {
        std::ifstream ifs(filePath, std::ios::binary | std::ios::ate);
        if (!ifs) {
            errors_.push_back({requester ? requester->loc : SourceLocation{},
                               "Could not open module file '" + filePath + "'"});
            loadingStack_.pop_back();
            visitStates_[filePath] = VisitState::Visited;
            return false;
        }
        std::streamsize sz = ifs.tellg();
        if (sz > 0) {
            sourceText.resize(static_cast<size_t>(sz));
            ifs.seekg(0, std::ios::beg);
            ifs.read(&sourceText[0], sz);
        }
        if (cache_) cache_->sourceFiles[filePath] = sourceText;
    }
    loadedSources_[filePath] = sourceText;

    std::unique_ptr<Program> modProg;
    if (cache_) {
        if (auto cachedIt = cache_->parsedModules.find(filePath); cachedIt != cache_->parsedModules.end()) {
            modProg = ASTCloner({}, true).cloneProgram(*cachedIt->second);
        }
    }
    if (!modProg) {
        Lexer lex(sourceText, filePath);
        auto tokens = lex.tokenizeAll();
        if (lex.hasErrors()) {
            for (const auto& e : lex.errors()) {
                errors_.push_back({e.loc, e.message});
            }
            loadingStack_.pop_back();
            visitStates_[filePath] = VisitState::Visited;
            return false;
        }

        Parser parser(std::move(tokens));
        modProg = parser.parseProgram();
        if (parser.hasErrors()) {
            for (const auto& e : parser.errors()) {
                errors_.push_back({e.loc, e.message});
            }
            loadingStack_.pop_back();
            visitStates_[filePath] = VisitState::Visited;
            return false;
        }
        if (!modProg->isModule) {
            errors_.push_back({requester ? requester->loc : SourceLocation{},
                               "Cannot import '" + importDisplayName(requester) + "' (" +
                                   fs::path(filePath).filename().string() +
                                   "): missing 'thoguppu <name>;' or 'veliyil thoguppu <name>;' module header"});
            loadingStack_.pop_back();
            visitStates_[filePath] = VisitState::Visited;
            return false;
        }
        if (cache_) {
            cache_->parsedModules[filePath] = ASTCloner({}, true).cloneProgram(*modProg);
        }
    }

    ModuleUnit unit;
    unit.canonicalPath = filePath;
    unit.logicalName = !logicalName.empty() ? logicalName : fs::path(filePath).stem().string();
    if (unit.logicalName == "sorgal" || fs::path(filePath).filename() == "sorgal.iyal") {
        unit.exports["c_sorgal"] = ExportedSymbol{"c_sorgal", true, {}, filePath};
        unit.exports["sorgal"] = ExportedSymbol{"sorgal", true, {}, filePath};
    }
    if (unit.logicalName == "io" || fs::path(filePath).filename() == "io.iyal") {
        unit.exports["achidu"] = ExportedSymbol{"achidu", true, {}, filePath};
        unit.exports["achiduVari"] = ExportedSymbol{"achiduVari", true, {}, filePath};
    }

    // Collect local exports before resolving child imports
    for (const auto& d : modProg->declarations) {
        if (!stmtMatchesTarget(d.get(), targetOs_, targetArch_)) continue;
        DeclMeta meta = getDeclMeta(d.get());
        if (!meta.name.empty()) {
            unit.exports[meta.name] = ExportedSymbol{meta.name, meta.isPublic, meta.loc, filePath};
        }
    }

    std::string modDir = fs::path(filePath).parent_path().string();
    for (auto& d : modProg->declarations) {
        if (!stmtMatchesTarget(d.get(), targetOs_, targetArch_)) continue;
        if (auto* subImp = dynamic_cast<ImportDecl*>(d.get())) {
            std::string subName = importDisplayName(subImp);
            std::string subPath = findModuleFile(*subImp, modDir);
            if (subPath.empty()) {
                errors_.push_back({subImp->loc, "Could not find imported module '" + subName + "'"});
                loadingStack_.pop_back();
                visitStates_[filePath] = VisitState::Visited;
                return false;
            }
            graph_.importTargets[subImp] = subPath;
            unit.dependencies.push_back(subPath);
            if (!loadModuleRecursive(subPath, subName, outDecls, subImp)) {
                loadingStack_.pop_back();
                visitStates_[filePath] = VisitState::Visited;
                return false;
            }
            // Propagate `pothu seku ...` re-exports into this module's export table
            if (subImp->isReexport) {
                if (const ModuleUnit* subUnit = graph_.findUnit(subPath)) {
                    if (subImp->itemSpecs.empty() && subImp->items.empty()) {
                        for (const auto& [symName, symInfo] : subUnit->exports) {
                            if (symInfo.isPublic && unit.exports.find(symName) == unit.exports.end()) {
                                unit.exports[symName] = symInfo;
                            }
                        }
                    } else if (!subImp->itemSpecs.empty()) {
                        for (const auto& spec : subImp->itemSpecs) {
                            auto sit = subUnit->exports.find(spec.name);
                            if (sit != subUnit->exports.end() && sit->second.isPublic) {
                                std::string outName = spec.alias.empty() ? spec.name : spec.alias;
                                ExportedSymbol reSym = sit->second;
                                reSym.name = outName;
                                unit.exports[outName] = std::move(reSym);
                            }
                        }
                    } else {
                        for (const auto& item : subImp->items) {
                            auto sit = subUnit->exports.find(item);
                            if (sit != subUnit->exports.end() && sit->second.isPublic) {
                                unit.exports[item] = sit->second;
                            }
                        }
                    }
                }
            }
            if (shouldKeepImportDecl(subImp)) {
                outDecls.push_back(std::move(d));
            } else {
                graph_.importTargets.erase(subImp);
            }
        } else if (dynamic_cast<TestDecl*>(d.get())) {
            // Skip unit test blocks inside imported dependency modules
        } else {
            outDecls.push_back(std::move(d));
        }
    }

    loadingStack_.pop_back();
    visitStates_[filePath] = VisitState::Visited;
    graph_.loadOrder.push_back(filePath);
    auto [insertedIt, _] = graph_.units.emplace(filePath, std::move(unit));

    validateRequestedItems(requester, insertedIt->second);
    return !hasErrors();
}

bool ModuleLoader::resolveImports(Program& program, const std::string& entryFilePath,
                                  const std::string& targetTriple) {
    errors_.clear();
    loadedFiles_.clear();
    loadedSources_.clear();
    visitStates_.clear();
    loadingStack_.clear();
    graph_.clear();
    resolveTargetOsAndArch(targetTriple, targetOs_, targetArch_);

    std::error_code ec;
    fs::path canonEntryPath = fs::weakly_canonical(entryFilePath, ec);
    std::string canonEntry = canonEntryPath.string();
    if (!canonEntry.empty()) {
        loadedFiles_.insert(canonEntry);
        visitStates_[canonEntry] = VisitState::Visiting;
        loadingStack_.push_back(canonEntry);
    }

    std::string baseDir = (canonEntryPath.empty() ? fs::current_path() : canonEntryPath).parent_path().string();
    std::vector<std::unique_ptr<Stmt>> merged;

    for (auto& decl : program.declarations) {
        if (!stmtMatchesTarget(decl.get(), targetOs_, targetArch_)) {
            continue;
        }
        if (auto* imp = dynamic_cast<ImportDecl*>(decl.get())) {
            std::string name = importDisplayName(imp);
            std::string modPath = findModuleFile(*imp, baseDir);
            if (modPath.empty()) {
                errors_.push_back({imp->loc, "Could not find imported module '" + name + "'"});
                continue;
            }
            graph_.importTargets[imp] = modPath;
            loadModuleRecursive(modPath, name, merged, imp);
            if (shouldKeepImportDecl(imp)) {
                merged.push_back(std::move(decl));
            } else {
                graph_.importTargets.erase(imp);
            }
        } else {
            merged.push_back(std::move(decl));
        }
    }

    if (!canonEntry.empty()) {
        if (!loadingStack_.empty()) loadingStack_.pop_back();
        visitStates_[canonEntry] = VisitState::Visited;
    }

    program.declarations = std::move(merged);
    return !hasErrors();
}

} // namespace iyal
