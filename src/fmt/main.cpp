#include "fmt/Formatter.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

bool readFile(const std::string& path, std::string& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    out = oss.str();
    return true;
}

bool writeFile(const std::string& path, const std::string& content) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(ofs);
}

void printUsage() {
    std::cout << "Usage: iyal-fmt [options] <file-or-dir...>\n"
              << "Options:\n"
              << "  -w, --write   Rewrite formatted files in place\n"
              << "  --check       Exit with non-zero status if any file needs formatting\n"
              << "  -v, --version Show formatter version\n"
              << "  -h, --help    Show this help\n";
}

void collectIyalFiles(const fs::path& p, std::vector<fs::path>& out) {
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) {
        out.push_back(p);
        return;
    }
    if (fs::is_directory(p, ec)) {
        for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end;
             it != end && !ec; it.increment(ec)) {
            if (it->is_directory(ec)) {
                auto name = it->path().filename().string();
                if (name == ".git" || name == "build" || name == ".iyal-cache") {
                    it.disable_recursion_pending();
                }
            } else if (it->is_regular_file(ec) && it->path().extension() == ".iyal") {
                out.push_back(it->path());
            }
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    bool writeInPlace = false;
    bool checkOnly = false;
    std::vector<std::string> targets;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage();
            return 0;
        } else if (arg == "-v" || arg == "--version") {
            std::cout << "iyal-fmt " << IYAL_VERSION << "\n";
            return 0;
        } else if (arg == "-w" || arg == "--write") {
            writeInPlace = true;
        } else if (arg == "--check") {
            checkOnly = true;
        } else if (arg[0] == '-' && arg.size() > 1) {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        } else {
            targets.push_back(arg);
        }
    }

    if (targets.empty()) {
        printUsage();
        return 1;
    }

    std::vector<fs::path> files;
    for (const auto& t : targets) {
        collectIyalFiles(fs::path(t), files);
    }
    std::sort(files.begin(), files.end());

    if (files.empty()) {
        std::cerr << "No .iyal files found.\n";
        return 1;
    }

    bool needsFmt = false;
    for (const auto& f : files) {
        std::string src;
        if (!readFile(f.string(), src)) {
            std::cerr << "Failed to read: " << f.string() << "\n";
            return 1;
        }
        std::string formatted = iyal::formatIyalSource(src);
        bool changed = (formatted != src);
        if (checkOnly) {
            if (changed) {
                std::cout << "Needs formatting: " << f.string() << "\n";
                needsFmt = true;
            }
        } else if (writeInPlace) {
            if (changed && !writeFile(f.string(), formatted)) {
                std::cerr << "Failed to write: " << f.string() << "\n";
                return 1;
            }
        } else {
            std::cout << formatted;
        }
    }

    return (checkOnly && needsFmt) ? 1 : 0;
}
