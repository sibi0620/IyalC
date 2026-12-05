#pragma once

#include <string>
#include <vector>

namespace iyal {

struct EffiBindgenOptions {
    std::string headerPath;
    std::string outputPath;
    std::string emitShimPath;
    std::string implMacro;
    std::string libName;
    std::string targetTriple;
    std::vector<std::string> includeDirs;
    std::vector<std::string> defines;
    bool includeAllHeaders = false;
    bool camelAliases = false;
};

struct EffiBindgenSummary {
    std::string outputPath;
    std::string shimPath;
    size_t structCount = 0;
    size_t typedefCount = 0;
    size_t enumConstCount = 0;
    size_t defineConstCount = 0;
    size_t externFnCount = 0;
    size_t inlineFnCount = 0;
    size_t skippedInlineCount = 0;
};

class EffiBindgen {
public:
    static bool generate(const EffiBindgenOptions& opts,
                         EffiBindgenSummary& summaryOut,
                         std::string& errOut);
};

} // namespace iyal
