#include "compiler/ProjectManifest.hpp"
#include "compiler/Toolchain.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;

namespace iyal
{

    namespace
    {

        std::vector<std::string> parseTomlStringArray(const std::string &val)
        {
            std::vector<std::string> out;
            if (val.size() < 2 || val.front() != '[' || val.back() != ']')
                return out;
            std::string inner = val.substr(1, val.size() - 2);
            size_t i = 0;
            while (i < inner.size())
            {
                while (i < inner.size() && (inner[i] == ' ' || inner[i] == '\t' || inner[i] == ','))
                    ++i;
                if (i >= inner.size())
                    break;
                if (inner[i] == '"' || inner[i] == '\'')
                {
                    char q = inner[i++];
                    size_t start = i;
                    while (i < inner.size() && inner[i] != q)
                        ++i;
                    if (i > start)
                        out.push_back(inner.substr(start, i - start));
                    if (i < inner.size())
                        ++i;
                }
                else
                {
                    size_t start = i;
                    while (i < inner.size() && inner[i] != ',')
                        ++i;
                    std::string tok = inner.substr(start, i - start);
                    if (!tok.empty())
                        out.push_back(tok);
                }
            }
            return out;
        }

        std::string trimAscii(const std::string &s)
        {
            size_t a = 0;
            while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
                ++a;
            size_t b = s.size();
            while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
                --b;
            return s.substr(a, b - a);
        }

        std::string stripTomlComment(const std::string &s)
        {
            bool inQuote = false;
            for (size_t i = 0; i < s.size(); ++i)
            {
                if (s[i] == '"' && (i == 0 || s[i - 1] != '\\'))
                {
                    inQuote = !inQuote;
                }
                else if (s[i] == '#' && !inQuote)
                {
                    return s.substr(0, i);
                }
            }
            return s;
        }

        std::string unquoteToml(const std::string &raw)
        {
            std::string t = trimAscii(raw);
            if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') ||
                                  (t.front() == '\'' && t.back() == '\'')))
            {
                return t.substr(1, t.size() - 2);
            }
            return t;
        }

        std::string extractInlineTomlField(const std::string &tableStr, const std::string &field)
        {
            size_t pos = tableStr.find(field);
            while (pos != std::string::npos)
            {
                bool leftOk = (pos == 0 || (!std::isalnum(static_cast<unsigned char>(tableStr[pos - 1])) &&
                                            tableStr[pos - 1] != '_'));
                size_t after = pos + field.size();
                bool rightOk = (after < tableStr.size() &&
                                !std::isalnum(static_cast<unsigned char>(tableStr[after])) &&
                                tableStr[after] != '_');
                if (leftOk && rightOk)
                {
                    size_t eq = tableStr.find('=', after);
                    if (eq != std::string::npos)
                    {
                        size_t q1 = tableStr.find_first_of("\"'", eq + 1);
                        if (q1 != std::string::npos)
                        {
                            char qch = tableStr[q1];
                            size_t q2 = tableStr.find(qch, q1 + 1);
                            if (q2 != std::string::npos)
                                return tableStr.substr(q1 + 1, q2 - q1 - 1);
                        }
                    }
                }
                pos = tableStr.find(field, pos + 1);
            }
            return "";
        }

        struct LockEntry
        {
            std::string url;
            std::string rev;
        };

        std::unordered_map<std::string, LockEntry> loadLockFile(const fs::path &lockPath)
        {
            std::unordered_map<std::string, LockEntry> locks;
            bool ok = false;
            std::string content = readTextFile(lockPath.string(), ok);
            if (!ok)
                return locks;
            std::istringstream iss(content);
            std::string line;
            std::string curPkg;
            while (std::getline(iss, line))
            {
                std::string c = trimAscii(stripTomlComment(line));
                if (c.empty())
                    continue;
                if (c.rfind("[[package]]", 0) == 0)
                {
                    curPkg.clear();
                    continue;
                }
                size_t eq = c.find('=');
                if (eq == std::string::npos)
                    continue;
                std::string k = trimAscii(c.substr(0, eq));
                std::string v = unquoteToml(c.substr(eq + 1));
                if (k == "name")
                    curPkg = v;
                else if (k == "git" && !curPkg.empty())
                    locks[curPkg].url = v;
                else if (k == "rev" && !curPkg.empty())
                    locks[curPkg].rev = v;
            }
            return locks;
        }

        void writeLockFile(const fs::path &lockPath, const std::unordered_map<std::string, LockEntry> &locks)
        {
            if (locks.empty())
                return;
            std::ofstream ofs(lockPath, std::ios::binary);
            if (!ofs)
                return;
            ofs << "# Auto-generated by iyalc — do not edit manually\n";
            for (const auto &kv : locks)
            {
                ofs << "\n[[package]]\n"
                    << "name = \"" << kv.first << "\"\n"
                    << "git = \"" << kv.second.url << "\"\n"
                    << "rev = \"" << kv.second.rev << "\"\n";
            }
        }

        std::string resolveGitRevHead(const fs::path &repoDir)
        {
            fs::path tmpFile = Toolchain::makeUniqueTempPath("iyal_git_head", ".txt");
            std::string cmd = "git -C \"" + repoDir.string() + "\" rev-parse HEAD > \"" + tmpFile.string() + "\"";
            if (std::system(cmd.c_str()) != 0)
                return "";
            bool ok = false;
            std::string sha = trimAscii(readTextFile(tmpFile.string(), ok));
            std::error_code ec;
            fs::remove(tmpFile, ec);
            return sha;
        }

    } // namespace

    bool loadIyalManifest(const fs::path &manifestPath, IyalManifest &out)
    {
        bool ok = false;
        std::string content = readTextFile(manifestPath.string(), ok);
        if (!ok)
            return false;

        std::error_code rootEc;
        fs::path rootDir = fs::weakly_canonical(manifestPath, rootEc);
        if (rootEc)
            rootDir = manifestPath;
        rootDir = rootDir.parent_path();

        out.searchDirs.push_back(rootDir.string());
        if (fs::exists(rootDir / "src", rootEc))
        {
            out.searchDirs.push_back((rootDir / "src").string());
        }

        fs::path lockPath = rootDir / "iyal.lock";
        auto lockEntries = loadLockFile(lockPath);
        bool lockModified = false;

        auto appendRelPaths = [&](const std::string &val, std::vector<std::string> &dst)
        {
            for (auto &ld : parseTomlStringArray(val))
            {
                std::error_code ec;
                fs::path r = fs::weakly_canonical(rootDir / ld, ec);
                dst.push_back((ec ? (rootDir / ld) : r).string());
            }
        };

        std::istringstream iss(content);
        std::string line;
        std::string section;
        while (std::getline(iss, line))
        {
            std::string clean = trimAscii(stripTomlComment(line));
            if (clean.empty())
                continue;
            if (clean.front() == '[' && clean.back() == ']')
            {
                section = trimAscii(clean.substr(1, clean.size() - 2));
                continue;
            }
            size_t eq = clean.find('=');
            if (eq == std::string::npos)
                continue;
            std::string key = trimAscii(clean.substr(0, eq));
            std::string val = trimAscii(clean.substr(eq + 1));

            if (section == "package")
            {
                std::string uval = unquoteToml(val);
                if (key == "name" && !uval.empty())
                    out.name = uval;
                else if (key == "version" && !uval.empty())
                    out.version = uval;
                else if (key == "entry" && !uval.empty())
                    out.entry = uval;
                else if (key == "opt" && !uval.empty())
                    out.opt = uval;
                else if (key == "output" && !uval.empty())
                    out.output = uval;
                else if (key == "target" && !uval.empty())
                    out.target = uval;
                else if (key == "icon" && !uval.empty())
                {
                    std::error_code ec;
                    fs::path r = fs::weakly_canonical(rootDir / uval, ec);
                    out.icon = (ec ? (rootDir / uval) : r).string();
                }
                else if (key == "libs")
                {
                    for (auto &l : parseTomlStringArray(val))
                        out.libs.push_back(std::move(l));
                }
                else if (key == "lib_dirs")
                {
                    appendRelPaths(val, out.libDirs);
                }
                else if (key == "include_dirs")
                {
                    appendRelPaths(val, out.includeDirs);
                }
                else if (key == "c_sources")
                {
                    appendRelPaths(val, out.cSources);
                }
            }
            else if (section == "link")
            {
                if (key == "libs")
                {
                    for (auto &l : parseTomlStringArray(val))
                        out.libs.push_back(std::move(l));
                }
                else if (key == "lib_dirs")
                {
                    appendRelPaths(val, out.libDirs);
                }
                else if (key == "include_dirs")
                {
                    appendRelPaths(val, out.includeDirs);
                }
                else if (key == "c_sources")
                {
                    appendRelPaths(val, out.cSources);
                }
            }
            else if (section == "dependencies")
            {
                std::string depPath;
                std::string gitUrl;
                std::string gitRef;
                if (!val.empty() && val.front() == '{')
                {
                    depPath = extractInlineTomlField(val, "path");
                    gitUrl = extractInlineTomlField(val, "git");
                    gitRef = extractInlineTomlField(val, "rev");
                    if (gitRef.empty())
                        gitRef = extractInlineTomlField(val, "tag");
                    if (gitRef.empty())
                        gitRef = extractInlineTomlField(val, "branch");
                }
                else
                {
                    depPath = unquoteToml(val);
                }

                if (!gitUrl.empty() && !key.empty())
                {
                    std::error_code ec;
                    fs::path depsDir = rootDir / ".iyal-deps";
                    fs::create_directories(depsDir, ec);
                    fs::path destDir = depsDir / key;
                    std::string targetRef = !gitRef.empty() ? gitRef
                                                            : (lockEntries.count(key) ? lockEntries[key].rev : "");
                    if (!fs::exists(destDir / ".git", ec))
                    {
                        std::string cloneCmd = "git -c protocol.file.allow=always clone --quiet \"" +
                                               gitUrl + "\" \"" + destDir.string() + "\"";
                        if (std::system(cloneCmd.c_str()) == 0 && !targetRef.empty())
                        {
                            std::string coCmd = "git -C \"" + destDir.string() + "\" checkout --quiet \"" +
                                                targetRef + "\"";
                            std::system(coCmd.c_str());
                        }
                    }
                    else if (!targetRef.empty())
                    {
                        std::string curSha = resolveGitRevHead(destDir);
                        if (curSha != targetRef)
                        {
                            std::string coCmd = "git -C \"" + destDir.string() + "\" checkout --quiet \"" +
                                                targetRef + "\"";
                            std::system(coCmd.c_str());
                        }
                    }
                    if (fs::exists(destDir, ec))
                    {
                        std::string resolvedSha = resolveGitRevHead(destDir);
                        if (!resolvedSha.empty() &&
                            (!lockEntries.count(key) || lockEntries[key].rev != resolvedSha ||
                             lockEntries[key].url != gitUrl))
                        {
                            lockEntries[key] = LockEntry{gitUrl, resolvedSha};
                            lockModified = true;
                        }
                        out.searchDirs.push_back(destDir.string());
                        if (fs::exists(destDir / "src", ec))
                        {
                            out.searchDirs.push_back((destDir / "src").string());
                        }
                        out.packageRoots[key] = destDir.string();
                    }
                }
                else if (!depPath.empty())
                {
                    std::error_code ec;
                    fs::path resolved = fs::weakly_canonical(rootDir / depPath, ec);
                    if (ec)
                        resolved = rootDir / depPath;
                    out.searchDirs.push_back(resolved.string());
                    if (fs::exists(resolved / "src", ec))
                    {
                        out.searchDirs.push_back((resolved / "src").string());
                    }
                    if (!key.empty())
                    {
                        out.packageRoots[key] = resolved.string();
                    }
                }
            }
        }

        if (lockModified)
        {
            writeLockFile(lockPath, lockEntries);
        }

        if (!out.name.empty())
        {
            out.packageRoots.emplace(out.name, rootDir.string());
        }
        return true;
    }

    void applyManifestToOptions(const IyalManifest &manifest, CompileOptions &opts)
    {
        opts.extraSearchDirs.insert(opts.extraSearchDirs.end(),
                                    manifest.searchDirs.begin(), manifest.searchDirs.end());
        for (const auto &kv : manifest.packageRoots)
        {
            opts.packageRoots.emplace(kv.first, kv.second);
        }
        opts.includeDirs.insert(opts.includeDirs.end(), manifest.includeDirs.begin(), manifest.includeDirs.end());
        opts.cSources.insert(opts.cSources.end(), manifest.cSources.begin(), manifest.cSources.end());
        opts.libDirs.insert(opts.libDirs.end(), manifest.libDirs.begin(), manifest.libDirs.end());
        opts.libs.insert(opts.libs.end(), manifest.libs.begin(), manifest.libs.end());
        if (opts.targetTriple.empty() && !manifest.target.empty())
        {
            opts.targetTriple = manifest.target;
        }
        if (opts.iconPath.empty() && !manifest.icon.empty())
        {
            opts.iconPath = manifest.icon;
        }
    }

    int cmdInitProject(const std::string &targetName)
    {
        std::error_code ec;
        fs::path projDir = (targetName.empty() || targetName == ".")
                               ? fs::current_path()
                               : (fs::current_path() / targetName);
        std::string pkgName = (targetName.empty() || targetName == ".")
                                  ? fs::current_path().filename().string()
                                  : fs::path(targetName).filename().string();
        if (pkgName.empty())
            pkgName = "iyal_app";

        fs::path manifestPath = projDir / "iyal.toml";
        if (fs::exists(manifestPath, ec))
        {
            std::cerr << "Error: '" << manifestPath.string() << "' already exists.\n";
            return 1;
        }

        fs::create_directories(projDir / "src", ec);
        if (ec)
        {
            std::cerr << "Error creating project directory: " << ec.message() << "\n";
            return 1;
        }

        {
            std::ofstream ofs(manifestPath, std::ios::binary);
            ofs << "[package]\n"
                << "name = \"" << pkgName << "\"\n"
                << "version = \"0.1.0\"\n"
                << "entry = \"src/main.iyal\"\n"
                << "opt = \"O2\"\n\n"
                << "[dependencies]\n";
        }
        {
            std::ofstream ofs(projDir / "src" / "main.iyal", std::ios::binary);
            ofs << "serku io { achiduVari };\n\n"
                << "seyal thodakkam() : en64 {\n"
                << "    achiduVari(\"Vanakkam from " << pkgName << "!\");\n"
                << "    thiruppu 0;\n"
                << "}\n\n"
                << "sothanai \"basic sanity\" {\n"
                << "    urudhi!(1 + 1 == 2);\n"
                << "}\n";
        }
        if (!fs::exists(projDir / ".gitignore", ec))
        {
            std::ofstream ofs(projDir / ".gitignore", std::ios::binary);
            ofs << "build/\n.iyal-cache/\n*.o\n*.obj\n*.ll\n*.exe\n";
        }

        std::cout << "Initialized Iyal project '" << pkgName << "' in " << projDir.string() << "\n";
        return 0;
    }

    int cmdCleanProject()
    {
        std::error_code ec;
        fs::remove_all(fs::current_path() / ".iyal-cache", ec);
        if (fs::exists(fs::current_path() / "iyal.toml", ec))
        {
            fs::remove_all(fs::current_path() / "build", ec);
        }
        std::cout << "Cleaned Iyal build cache.\n";
        return 0;
    }

} // namespace iyal
