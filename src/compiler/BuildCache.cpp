#include "compiler/BuildCache.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace iyal {

namespace {

uint64_t fnv1aUpdate(uint64_t h, const void* data, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= bytes[i];
        h *= 1099511628211ULL;
    }
    return h;
}

void fnv1aStr(uint64_t& h, const std::string& s) {
    h = fnv1aUpdate(h, s.data(), s.size());
    const char sep = '\0';
    h = fnv1aUpdate(h, &sep, 1);
}

} // namespace

OptLevel parseOptLevelStr(const std::string& optStr) {
    if (optStr == "O1" || optStr == "-O1") return OptLevel::O1;
    if (optStr == "O2" || optStr == "-O2") return OptLevel::O2;
    if (optStr == "O3" || optStr == "-O3") return OptLevel::O3;
    return OptLevel::O0;
}

std::string readTextFile(const std::string& path, bool& ok) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        ok = false;
        return "";
    }
    std::string content;
    std::streamsize sz = ifs.tellg();
    if (sz > 0) {
        content.resize(static_cast<size_t>(sz));
        ifs.seekg(0, std::ios::beg);
        ifs.read(&content[0], sz);
    }
    ok = true;
    return content;
}

std::string BuildCache::computeHash(const std::string& entryPath,
                                    const std::string& entrySource,
                                    const std::unordered_set<std::string>& loadedFiles,
                                    const CompileOptions& opts,
                                    const std::unordered_map<std::string, std::string>* loadedSources) {
    uint64_t h = 14695981039346656037ULL;
    fnv1aStr(h, std::string("iyal-") + IYAL_VERSION);
    int opt = static_cast<int>(opts.optLevel);
    h = fnv1aUpdate(h, &opt, sizeof(opt));
    h = fnv1aUpdate(h, &opts.emitDebug, sizeof(opts.emitDebug));
    h = fnv1aUpdate(h, &opts.testMode, sizeof(opts.testMode));
    h = fnv1aUpdate(h, &opts.emitLib, sizeof(opts.emitLib));
    h = fnv1aUpdate(h, &opts.emitShared, sizeof(opts.emitShared));
    h = fnv1aUpdate(h, &opts.freestanding, sizeof(opts.freestanding));
    h = fnv1aUpdate(h, &opts.sanitizeAddress, sizeof(opts.sanitizeAddress));
    h = fnv1aUpdate(h, &opts.sanitizeUndefined, sizeof(opts.sanitizeUndefined));
    fnv1aStr(h, opts.targetTriple);
    fnv1aStr(h, entryPath);
    fnv1aStr(h, entrySource);

    std::vector<std::string> sorted(loadedFiles.begin(), loadedFiles.end());
    std::sort(sorted.begin(), sorted.end());
    for (const auto& f : sorted) {
        fnv1aStr(h, f);
        if (loadedSources) {
            if (auto it = loadedSources->find(f); it != loadedSources->end()) {
                fnv1aStr(h, it->second);
                continue;
            }
        }
        bool ok = false;
        std::string content = readTextFile(f, ok);
        if (ok) fnv1aStr(h, content);
    }

    std::ostringstream oss;
    oss << std::hex << h;
    return oss.str();
}

bool BuildCache::tryRestoreObject(const std::string& cacheDir,
                                  const std::string& hash,
                                  std::string& outObjPath) {
    std::error_code ec;
    fs::create_directories(cacheDir, ec);
    outObjPath = (fs::path(cacheDir) / (hash + ".o")).string();
    return fs::exists(outObjPath, ec);
}

void BuildCache::storeObject(const std::string& cacheDir,
                             const std::string& hash,
                             const std::string& objPath) {
    if (cacheDir.empty() || hash.empty() || objPath.empty()) return;
    std::error_code ec;
    fs::create_directories(cacheDir, ec);
    fs::path dst = fs::path(cacheDir) / (hash + ".o");
    fs::path tmp = fs::path(cacheDir) / (hash + ".o.tmp");
    if (fs::copy_file(objPath, tmp, fs::copy_options::overwrite_existing, ec)) {
        fs::rename(tmp, dst, ec);
        if (ec) fs::remove(tmp, ec);
    }
}

} // namespace iyal
