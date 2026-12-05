#pragma once

#include "compiler/CompileOptions.hpp"
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace iyal {

struct IyalManifest {
    std::string name = "app";
    std::string version = "0.1.0";
    std::string entry = "src/main.iyal";
    std::string opt = "O0";
    std::string output;
    std::string target;
    std::string icon;
    std::vector<std::string> searchDirs;
    std::unordered_map<std::string, std::string> packageRoots;
    std::vector<std::string> includeDirs;
    std::vector<std::string> cSources;
    std::vector<std::string> libDirs;
    std::vector<std::string> libs;
};

bool loadIyalManifest(const std::filesystem::path& manifestPath, IyalManifest& out);
void applyManifestToOptions(const IyalManifest& manifest, CompileOptions& opts);
int cmdInitProject(const std::string& targetName);
int cmdCleanProject();

} // namespace iyal
