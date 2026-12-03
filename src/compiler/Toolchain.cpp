#include "compiler/Toolchain.hpp"

#include <cstdlib>
#include <vector>

namespace fs = std::filesystem;

namespace iyal {

fs::path Toolchain::findRuntimeBridge(const std::string& inputPath, const fs::path& exeDir) {
    std::error_code ec;
    fs::path canonInDir = fs::weakly_canonical(fs::path(inputPath), ec).parent_path();
    std::vector<fs::path> candidates{
        canonInDir / "runtime" / "iyal_rt.c",
        canonInDir.parent_path() / "runtime" / "iyal_rt.c",
        fs::current_path() / "runtime" / "iyal_rt.c",
        fs::current_path().parent_path() / "runtime" / "iyal_rt.c",
    };
    if (!exeDir.empty()) {
        candidates.push_back(exeDir / "runtime" / "iyal_rt.c");
        candidates.push_back(exeDir.parent_path() / "runtime" / "iyal_rt.c");
    }
    if (const char* envSrc = std::getenv("IYAL_SOURCE_DIR")) {
        if (*envSrc) candidates.push_back(fs::path(envSrc) / "runtime" / "iyal_rt.c");
    }
    if (const char* envStd = std::getenv("IYAL_STD_PATH")) {
        if (*envStd) {
            candidates.push_back(fs::path(envStd) / "runtime" / "iyal_rt.c");
            candidates.push_back(fs::path(envStd).parent_path() / "runtime" / "iyal_rt.c");
        }
    }
#ifdef IYAL_BUILTIN_SOURCE_DIR
    candidates.push_back(fs::path(IYAL_BUILTIN_SOURCE_DIR) / "runtime" / "iyal_rt.c");
#endif

    for (const auto& c : candidates) {
        if (!c.empty() && fs::exists(c, ec)) {
            return c;
        }
    }
    return {};
}

bool Toolchain::linkExecutable(const std::string& objPath,
                               const std::string& exeOut,
                               const fs::path& exeDir,
                               const CompileOptions& opts,
                               std::string& errOut) {
    std::string linkCmd = "clang \"" + objPath + "\"";
    fs::path rtPath = findRuntimeBridge(opts.inputPath, exeDir);
    if (!rtPath.empty()) {
        linkCmd += " \"" + rtPath.string() + "\"";
    }
    if (opts.emitDebug) {
        linkCmd += " -g";
    }
    if (!opts.targetTriple.empty()) {
        linkCmd += " --target=" + opts.targetTriple;
    }
    for (const auto& ldir : opts.libDirs) {
        if (!ldir.empty()) linkCmd += " -L\"" + ldir + "\"";
    }
    for (const auto& lib : opts.libs) {
        if (lib.empty()) continue;
        if (lib.find('/') != std::string::npos || lib.find('\\') != std::string::npos ||
            (lib.size() > 2 && lib[1] == ':')) {
            linkCmd += " \"" + lib + "\"";
        } else {
            linkCmd += " -l" + lib;
        }
    }
    linkCmd += " -o \"" + exeOut + "\"";
#ifdef _WIN32
    linkCmd += " -lws2_32";
#else
    linkCmd += " -lpthread";
#endif

    int rc = std::system(linkCmd.c_str());
    if (rc != 0) {
        errOut = "Linker failed (command: " + linkCmd + ")";
        return false;
    }
    return true;
}

} // namespace iyal
