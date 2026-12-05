#include "compiler/Toolchain.hpp"

#include <atomic>
#include <cstdlib>
#include <sstream>
#include <vector>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace iyal {

fs::path Toolchain::makeUniqueTempPath(const std::string& prefix, const std::string& ext) {
    static std::atomic<uint64_t> seq{0};
#ifdef _WIN32
    unsigned long pid = static_cast<unsigned long>(_getpid());
#else
    unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    uint64_t n = seq.fetch_add(1, std::memory_order_relaxed);
    std::ostringstream oss;
    oss << prefix << "_" << pid << "_" << n << ext;
    return fs::temp_directory_path() / oss.str();
}

namespace {

void appendCommonLinkFlags(std::string& cmd, const CompileOptions& opts, bool forSharedLib) {
    if (forSharedLib) {
        cmd += " -shared";
#ifndef _WIN32
        cmd += " -fPIC";
#endif
    }
    if (opts.emitDebug) {
        cmd += " -g";
    }
    if (!opts.targetTriple.empty()) {
        cmd += " --target=" + opts.targetTriple;
    }
    std::string sanitizers;
    if (opts.sanitizeAddress) sanitizers = "address";
    if (opts.sanitizeUndefined) {
        if (!sanitizers.empty()) sanitizers += ",";
        sanitizers += "undefined";
    }
    if (!sanitizers.empty()) {
        cmd += " -fsanitize=" + sanitizers;
#ifdef _WIN32
        if (opts.sanitizeUndefined && !opts.sanitizeAddress && opts.targetTriple.empty()) {
            cmd += " -fsanitize-trap=undefined";
        }
#endif
    }
    for (const auto& ldir : opts.libDirs) {
        if (!ldir.empty()) cmd += " -L\"" + ldir + "\"";
    }
    for (const auto& lib : opts.libs) {
        if (lib.empty()) continue;
        if (lib.find('/') != std::string::npos || lib.find('\\') != std::string::npos ||
            (lib.size() > 2 && lib[1] == ':')) {
            cmd += " \"" + lib + "\"";
        } else {
            cmd += " -l" + lib;
        }
    }
}

void appendPlatformSystemLibs(std::string& cmd) {
#ifdef _WIN32
    cmd += " -lws2_32";
#else
    cmd += " -lpthread";
#endif
}

} // namespace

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

bool Toolchain::linkObjects(const std::vector<std::string>& objPaths,
                            const std::string& exeOut,
                            const fs::path& exeDir,
                            const CompileOptions& opts,
                            std::string& errOut) {
    if (objPaths.empty()) {
        errOut = "No object files to link";
        return false;
    }
    std::string linkCmd = "clang";
    for (const auto& obj : objPaths) {
        linkCmd += " \"" + obj + "\"";
    }
    fs::path rtPath = findRuntimeBridge(opts.inputPath, exeDir);
    if (!rtPath.empty()) {
        linkCmd += " \"" + rtPath.string() + "\"";
    }
    appendCommonLinkFlags(linkCmd, opts, false);
    linkCmd += " -o \"" + exeOut + "\"";
    appendPlatformSystemLibs(linkCmd);

    int rc = std::system(linkCmd.c_str());
    if (rc != 0) {
        errOut = "Linker failed (command: " + linkCmd + ")";
        return false;
    }
    return true;
}

bool Toolchain::linkExecutable(const std::string& objPath,
                               const std::string& exeOut,
                               const fs::path& exeDir,
                               const CompileOptions& opts,
                               std::string& errOut) {
    return linkObjects({objPath}, exeOut, exeDir, opts, errOut);
}

bool Toolchain::packageLibrary(const std::vector<std::string>& objPaths,
                               const std::string& libOut,
                               bool isShared,
                               const fs::path& exeDir,
                               const CompileOptions& opts,
                               std::string& errOut) {
    if (objPaths.empty()) {
        errOut = "No object files to package";
        return false;
    }
    fs::path rtPath = findRuntimeBridge(opts.inputPath, exeDir);

    if (isShared) {
        std::string cmd = "clang";
        for (const auto& obj : objPaths) {
            cmd += " \"" + obj + "\"";
        }
        if (!rtPath.empty()) {
            cmd += " \"" + rtPath.string() + "\"";
        }
        appendCommonLinkFlags(cmd, opts, true);
        cmd += " -o \"" + libOut + "\"";
        appendPlatformSystemLibs(cmd);
        int rc = std::system(cmd.c_str());
        if (rc != 0) {
            errOut = "Shared library link failed (command: " + cmd + ")";
            return false;
        }
        return true;
    }

    // Static archive (.a) via llvm-ar / ar
    std::error_code ec;
    fs::remove(libOut, ec);
    std::vector<std::string> archiveObjs = objPaths;
    std::string tmpRtObj;
    if (!rtPath.empty()) {
        tmpRtObj = Toolchain::makeUniqueTempPath("iyal_rt_lib_tmp", ".o").string();
        std::string rtCmd = "clang -c \"" + rtPath.string() + "\"";
        if (!opts.targetTriple.empty()) rtCmd += " --target=" + opts.targetTriple;
#ifndef _WIN32
        rtCmd += " -fPIC";
#endif
        rtCmd += " -o \"" + tmpRtObj + "\"";
        if (std::system(rtCmd.c_str()) == 0) {
            archiveObjs.push_back(tmpRtObj);
        } else {
            tmpRtObj.clear();
        }
    }

    auto tryAr = [&](const std::string& arTool) -> int {
        std::string cmd = arTool + " rcs \"" + libOut + "\"";
        for (const auto& o : archiveObjs) cmd += " \"" + o + "\"";
        return std::system(cmd.c_str());
    };
    int rc = tryAr("llvm-ar");
    if (rc != 0) rc = tryAr("ar");
    if (!tmpRtObj.empty()) fs::remove(tmpRtObj, ec);
    if (rc != 0) {
        errOut = "Static archive creation failed for '" + libOut + "'";
        return false;
    }
    return true;
}

} // namespace iyal
