#include "compiler/Toolchain.hpp"

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <iostream>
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

bool isDirectFileArg(const std::string& lib) {
    if (lib.find('/') != std::string::npos || lib.find('\\') != std::string::npos ||
        (lib.size() > 2 && lib[1] == ':')) {
        return true;
    }
    std::string ext = fs::path(lib).extension().string();
    return ext == ".c" || ext == ".cpp" || ext == ".cc" || ext == ".o" || ext == ".obj" ||
           ext == ".a" || ext == ".so" || ext == ".dll" || ext == ".dylib" || ext == ".lib";
}

bool isWindowsTarget(const CompileOptions& opts) {
    if (!opts.targetTriple.empty()) {
        return opts.targetTriple.find("windows") != std::string::npos ||
               opts.targetTriple.find("mingw") != std::string::npos ||
               opts.targetTriple.find("msvc") != std::string::npos;
    }
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

std::string escapeRcPath(const std::string& p) {
    std::string out;
    out.reserve(p.size());
    for (char ch : p) {
        if (ch == '\\') out += "\\\\";
        else out += ch;
    }
    return out;
}

fs::path resolveIconPath(const std::string& iconArg, const fs::path& exeDir) {
    std::error_code ec;
    if (iconArg != "default") {
        fs::path p = fs::weakly_canonical(fs::path(iconArg), ec);
        return fs::exists(p, ec) ? p : fs::path(iconArg);
    }
    std::vector<fs::path> candidates{
        fs::current_path() / "assets" / "iyal.ico",
    };
    if (!exeDir.empty()) {
        candidates.push_back(exeDir / "iyal.ico");
        candidates.push_back(exeDir.parent_path() / "share" / "iyal" / "icons" / "iyal.ico");
        candidates.push_back(exeDir.parent_path() / "assets" / "iyal.ico");
    }
#ifdef IYAL_BUILTIN_SOURCE_DIR
    candidates.push_back(fs::path(IYAL_BUILTIN_SOURCE_DIR) / "assets" / "iyal.ico");
#endif
    for (const auto& c : candidates) {
        if (fs::exists(c, ec)) return c;
    }
    return {};
}

bool compileIconResourceObj(const std::string& iconArg,
                            const fs::path& exeDir,
                            const CompileOptions& opts,
                            std::string& outObj,
                            std::string& outRc,
                            std::string& errOut) {
    fs::path icoPath = resolveIconPath(iconArg, exeDir);
    std::error_code ec;
    if (icoPath.empty() || !fs::exists(icoPath, ec)) {
        errOut = "Icon file not found: '" + iconArg + "'";
        return false;
    }
    fs::path tmpRc = Toolchain::makeUniqueTempPath("iyal_icon", ".rc");
    fs::path tmpObj = Toolchain::makeUniqueTempPath("iyal_icon_res", ".o");
    {
        std::ofstream ofs(tmpRc, std::ios::binary);
        ofs << "1 ICON \"" << escapeRcPath(icoPath.string()) << "\"\n";
    }
    std::vector<std::string> tools{"llvm-windres", "windres", "x86_64-w64-mingw32-windres"};
    int rc = -1;
    for (const auto& tool : tools) {
        std::string cmd = tool + " -i \"" + tmpRc.string() + "\" -o \"" + tmpObj.string() + "\"";
        if (!opts.targetTriple.empty() && tool.find("llvm-windres") != std::string::npos) {
            cmd += " --target=" + opts.targetTriple;
        }
#ifdef _WIN32
        cmd += " >nul 2>nul";
#else
        cmd += " >/dev/null 2>&1";
#endif
        rc = std::system(cmd.c_str());
        if (rc == 0 && fs::exists(tmpObj, ec)) break;
    }
    if (rc != 0 || !fs::exists(tmpObj, ec)) {
        fs::remove(tmpRc, ec);
        fs::remove(tmpObj, ec);
        errOut = "Failed to compile Windows icon resource (ensure llvm-windres or windres is installed)";
        return false;
    }
    outRc = tmpRc.string();
    outObj = tmpObj.string();
    return true;
}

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
    for (const auto& incDir : opts.includeDirs) {
        if (!incDir.empty()) cmd += " -I\"" + incDir + "\"";
    }
    for (const auto& cSrc : opts.cSources) {
        if (!cSrc.empty()) cmd += " \"" + cSrc + "\"";
    }
    for (const auto& ldir : opts.libDirs) {
        if (!ldir.empty()) cmd += " -L\"" + ldir + "\"";
    }
    for (const auto& lib : opts.libs) {
        if (lib.empty()) continue;
        if (isDirectFileArg(lib)) {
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
    std::string tmpIconObj;
    std::string tmpIconRc;
    if (!opts.noIcon && isWindowsTarget(opts)) {
        if (!opts.iconPath.empty()) {
            std::string iconErr;
            if (!compileIconResourceObj(opts.iconPath, exeDir, opts, tmpIconObj, tmpIconRc, iconErr)) {
                errOut = iconErr;
                return false;
            }
            linkCmd += " \"" + tmpIconObj + "\"";
        } else {
            fs::path defIco = resolveIconPath("default", exeDir);
            if (!defIco.empty()) {
                std::string iconErr;
                if (compileIconResourceObj(defIco.string(), exeDir, opts, tmpIconObj, tmpIconRc, iconErr)) {
                    linkCmd += " \"" + tmpIconObj + "\"";
                }
            }
        }
    } else if (!opts.iconPath.empty() && !opts.noIcon) {
        std::cerr << "Note: '--icon' embeds icons in Windows PE executables; ignored for non-Windows target.\n";
    }
    fs::path rtPath = findRuntimeBridge(opts.inputPath, exeDir);
    if (!rtPath.empty()) {
        linkCmd += " \"" + rtPath.string() + "\"";
    }
    appendCommonLinkFlags(linkCmd, opts, false);
    linkCmd += " -o \"" + exeOut + "\"";
    appendPlatformSystemLibs(linkCmd);

    int rc = std::system(linkCmd.c_str());
    std::error_code ec;
    if (!tmpIconRc.empty()) fs::remove(tmpIconRc, ec);
    if (!tmpIconObj.empty()) fs::remove(tmpIconObj, ec);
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
