#include "compiler/ProjectManifest.hpp"

#include <fstream>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;

namespace iyal {

namespace {

std::vector<std::string> parseTomlStringArray(const std::string& val) {
    std::vector<std::string> out;
    if (val.size() < 2 || val.front() != '[' || val.back() != ']') return out;
    std::string inner = val.substr(1, val.size() - 2);
    size_t i = 0;
    while (i < inner.size()) {
        while (i < inner.size() && (inner[i] == ' ' || inner[i] == '\t' || inner[i] == ',')) ++i;
        if (i >= inner.size()) break;
        if (inner[i] == '"' || inner[i] == '\'') {
            char q = inner[i++];
            size_t start = i;
            while (i < inner.size() && inner[i] != q) ++i;
            if (i > start) out.push_back(inner.substr(start, i - start));
            if (i < inner.size()) ++i;
        } else {
            size_t start = i;
            while (i < inner.size() && inner[i] != ',') ++i;
            std::string tok = inner.substr(start, i - start);
            if (!tok.empty()) out.push_back(tok);
        }
    }
    return out;
}

std::string trimAscii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::string stripTomlComment(const std::string& s) {
    bool inQuote = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"' && (i == 0 || s[i - 1] != '\\')) {
            inQuote = !inQuote;
        } else if (s[i] == '#' && !inQuote) {
            return s.substr(0, i);
        }
    }
    return s;
}

std::string unquoteToml(const std::string& raw) {
    std::string t = trimAscii(raw);
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') ||
                          (t.front() == '\'' && t.back() == '\''))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

} // namespace

bool loadIyalManifest(const fs::path& manifestPath, IyalManifest& out) {
    bool ok = false;
    std::string content = readTextFile(manifestPath.string(), ok);
    if (!ok) return false;

    std::error_code rootEc;
    fs::path rootDir = fs::weakly_canonical(manifestPath, rootEc);
    if (rootEc) rootDir = manifestPath;
    rootDir = rootDir.parent_path();

    out.searchDirs.push_back(rootDir.string());
    if (fs::exists(rootDir / "src", rootEc)) {
        out.searchDirs.push_back((rootDir / "src").string());
    }

    auto appendLibDirs = [&](const std::string& val) {
        for (auto& ld : parseTomlStringArray(val)) {
            std::error_code ec;
            fs::path r = fs::weakly_canonical(rootDir / ld, ec);
            out.libDirs.push_back((ec ? (rootDir / ld) : r).string());
        }
    };

    std::istringstream iss(content);
    std::string line;
    std::string section;
    while (std::getline(iss, line)) {
        std::string clean = trimAscii(stripTomlComment(line));
        if (clean.empty()) continue;
        if (clean.front() == '[' && clean.back() == ']') {
            section = trimAscii(clean.substr(1, clean.size() - 2));
            continue;
        }
        size_t eq = clean.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trimAscii(clean.substr(0, eq));
        std::string val = trimAscii(clean.substr(eq + 1));

        if (section == "package") {
            std::string uval = unquoteToml(val);
            if (key == "name" && !uval.empty()) out.name = uval;
            else if (key == "version" && !uval.empty()) out.version = uval;
            else if (key == "entry" && !uval.empty()) out.entry = uval;
            else if (key == "opt" && !uval.empty()) out.opt = uval;
            else if (key == "output" && !uval.empty()) out.output = uval;
            else if (key == "target" && !uval.empty()) out.target = uval;
            else if (key == "libs") {
                for (auto& l : parseTomlStringArray(val)) out.libs.push_back(std::move(l));
            } else if (key == "lib_dirs") {
                appendLibDirs(val);
            }
        } else if (section == "link") {
            if (key == "libs") {
                for (auto& l : parseTomlStringArray(val)) out.libs.push_back(std::move(l));
            } else if (key == "lib_dirs") {
                appendLibDirs(val);
            }
        } else if (section == "dependencies") {
            std::string depPath;
            if (!val.empty() && val.front() == '{') {
                size_t pPos = val.find("path");
                if (pPos != std::string::npos) {
                    size_t peq = val.find('=', pPos);
                    if (peq != std::string::npos) {
                        size_t q1 = val.find_first_of("\"'", peq + 1);
                        if (q1 != std::string::npos) {
                            char qch = val[q1];
                            size_t q2 = val.find(qch, q1 + 1);
                            if (q2 != std::string::npos) depPath = val.substr(q1 + 1, q2 - q1 - 1);
                        }
                    }
                }
            } else {
                depPath = unquoteToml(val);
            }
            if (!depPath.empty()) {
                std::error_code ec;
                fs::path resolved = fs::weakly_canonical(rootDir / depPath, ec);
                if (ec) resolved = rootDir / depPath;
                out.searchDirs.push_back(resolved.string());
                if (fs::exists(resolved / "src", ec)) {
                    out.searchDirs.push_back((resolved / "src").string());
                }
                if (!key.empty()) {
                    out.packageRoots[key] = resolved.string();
                }
            }
        }
    }

    if (!out.name.empty()) {
        out.packageRoots.emplace(out.name, rootDir.string());
    }
    return true;
}

void applyManifestToOptions(const IyalManifest& manifest, CompileOptions& opts) {
    opts.extraSearchDirs.insert(opts.extraSearchDirs.end(),
                                manifest.searchDirs.begin(), manifest.searchDirs.end());
    for (const auto& kv : manifest.packageRoots) {
        opts.packageRoots.emplace(kv.first, kv.second);
    }
    opts.libDirs.insert(opts.libDirs.end(), manifest.libDirs.begin(), manifest.libDirs.end());
    opts.libs.insert(opts.libs.end(), manifest.libs.begin(), manifest.libs.end());
    if (opts.targetTriple.empty() && !manifest.target.empty()) {
        opts.targetTriple = manifest.target;
    }
}

int cmdInitProject(const std::string& targetName) {
    std::error_code ec;
    fs::path projDir = (targetName.empty() || targetName == ".")
                           ? fs::current_path()
                           : (fs::current_path() / targetName);
    std::string pkgName = (targetName.empty() || targetName == ".")
                              ? fs::current_path().filename().string()
                              : fs::path(targetName).filename().string();
    if (pkgName.empty()) pkgName = "iyal_app";

    fs::path manifestPath = projDir / "iyal.toml";
    if (fs::exists(manifestPath, ec)) {
        std::cerr << "Error: '" << manifestPath.string() << "' already exists.\n";
        return 1;
    }

    fs::create_directories(projDir / "src", ec);
    if (ec) {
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
        ofs << "seku io { achidu }\n\n"
            << "seyal thodakkam() : en {\n"
            << "    achidu(\"Vanakkam from " << pkgName << "!\\n\");\n"
            << "    thiruppu 0;\n"
            << "}\n\n"
            << "sothanai \"basic sanity\" {\n"
            << "    urudhi!(1 + 1 == 2);\n"
            << "}\n";
    }
    if (!fs::exists(projDir / ".gitignore", ec)) {
        std::ofstream ofs(projDir / ".gitignore", std::ios::binary);
        ofs << "build/\n.iyal-cache/\n*.o\n*.obj\n*.ll\n*.exe\n";
    }

    std::cout << "Initialized Iyal project '" << pkgName << "' in " << projDir.string() << "\n";
    return 0;
}

int cmdCleanProject() {
    std::error_code ec;
    fs::remove_all(fs::current_path() / ".iyal-cache", ec);
    if (fs::exists(fs::current_path() / "iyal.toml", ec)) {
        fs::remove_all(fs::current_path() / "build", ec);
    }
    std::cout << "Cleaned Iyal build cache.\n";
    return 0;
}

} // namespace iyal
