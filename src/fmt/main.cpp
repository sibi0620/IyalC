#include <algorithm>
#include <cctype>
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

enum class LexState {
    Normal,
    LineComment,
    BlockComment,
    StringLit,
    CharLit
};

bool isAssignLikePair(char a, char b) {
    return (a == ':' && b == '=') ||
           (a == '=' && b == '>') ||
           (a == '=' && b == '=') ||
           (a == '!' && b == '=') ||
           (a == '<' && b == '=') ||
           (a == '>' && b == '=') ||
           (a == '&' && b == '&') ||
           (a == '|' && b == '|') ||
           (a == '|' && b == '>') ||
           (a == '+' && b == '=') ||
           (a == '-' && b == '=') ||
           (a == '*' && b == '=') ||
           (a == '/' && b == '=') ||
           (a == '%' && b == '=');
}

std::string formatCodeSegment(const std::string& raw) {
    std::string out;
    out.reserve(raw.size() + 16);

    auto popTrailingSpace = [&]() {
        while (!out.empty() && out.back() == ' ') out.pop_back();
    };
    auto ensureSpaceBeforeIfCode = [&]() {
        if (!out.empty() && out.back() != ' ' && out.back() != '(' &&
            out.back() != '[' && out.back() != ',' && out.back() != '{') {
            out.push_back(' ');
        }
    };

    bool pendingSpace = false;
    for (size_t i = 0; i < raw.size(); ++i) {
        char c = raw[i];
        if (c == ' ' || c == '\t') {
            if (!out.empty()) pendingSpace = true;
            continue;
        }

        if (c == '.' && i + 2 < raw.size() && raw[i + 1] == '.' && raw[i + 2] == '=') {
            popTrailingSpace();
            out += "..=";
            pendingSpace = false;
            i += 2;
            continue;
        }

        if (c == '?' && i + 1 < raw.size() && raw[i + 1] == '?') {
            ensureSpaceBeforeIfCode();
            out += "?? ";
            pendingSpace = false;
            ++i;
            continue;
        }

        if (i + 1 < raw.size() && isAssignLikePair(c, raw[i + 1])) {
            ensureSpaceBeforeIfCode();
            out.push_back(c);
            out.push_back(raw[i + 1]);
            out.push_back(' ');
            pendingSpace = false;
            ++i;
            continue;
        }

        if (c == '=' && (i == 0 || (raw[i - 1] != '!' && raw[i - 1] != '<' && raw[i - 1] != '>' && raw[i - 1] != ':'))) {
            ensureSpaceBeforeIfCode();
            out.push_back('=');
            out.push_back(' ');
            pendingSpace = false;
            continue;
        }

        if (c == ',' || c == ';') {
            popTrailingSpace();
            out.push_back(c);
            out.push_back(' ');
            pendingSpace = false;
            continue;
        }

        if (c == ':' && (i + 1 >= raw.size() || raw[i + 1] != '=')) {
            if (pendingSpace && !out.empty() && out.back() != ' ') out.push_back(' ');
            out.push_back(':');
            out.push_back(' ');
            pendingSpace = false;
            continue;
        }

        if (c == ')' || c == ']') {
            popTrailingSpace();
            out.push_back(c);
            pendingSpace = false;
            continue;
        }

        if (c == '(' || c == '[' || c == '.') {
            if (pendingSpace && (c == '(' || c == '[')) {
                if (!out.empty()) {
                    char prev = out.back();
                    bool keepSpace = (prev == ',' || prev == '=' || prev == ':' ||
                                      prev == '>' || prev == '&' || prev == '|');
                    if (!keepSpace) {
                        // Keep space after keyword like 'enil (', 'varai (', 'poruthu ('
                        auto endsWithWord = [&](const std::string& w) {
                            if (out.size() < w.size()) return false;
                            size_t pos = out.size() - w.size();
                            if (pos > 0 && (std::isalnum(static_cast<unsigned char>(out[pos - 1])) || out[pos - 1] == '_')) {
                                return false;
                            }
                            return out.compare(pos, w.size(), w) == 0;
                        };
                        if (endsWithWord("enil") || endsWithWord("varai") ||
                            endsWithWord("ovvoru") || endsWithWord("poruthu") ||
                            endsWithWord("thiruppu") || endsWithWord("seyal") ||
                            endsWithWord("allathu") || endsWithWord("ul")) {
                            keepSpace = true;
                        }
                    }
                    if (keepSpace && out.back() != ' ') out.push_back(' ');
                }
            }
            out.push_back(c);
            pendingSpace = false;
            continue;
        }

        if (c == '{') {
            ensureSpaceBeforeIfCode();
            out.push_back('{');
            pendingSpace = true;
            continue;
        }

        if (c == '}') {
            if (!out.empty() && out.back() == '{') {
                // Keep `{}` compact
            } else if (pendingSpace && !out.empty() && out.back() != ' ' && out.back() != '{') {
                out.push_back(' ');
            }
            out.push_back('}');
            pendingSpace = true;
            continue;
        }

        if (pendingSpace && !out.empty() && out.back() != ' ' &&
            out.back() != '(' && out.back() != '[' && out.back() != '.') {
            out.push_back(' ');
        }
        out.push_back(c);
        pendingSpace = false;
    }

    popTrailingSpace();
    return out;
}

std::string formatIyalSource(const std::string& input) {
    // Normalize line endings first
    std::vector<std::string> rawLines;
    std::string cur;
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '\r') {
            if (i + 1 < input.size() && input[i + 1] == '\n') ++i;
            rawLines.push_back(cur);
            cur.clear();
        } else if (input[i] == '\n') {
            rawLines.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(input[i]);
        }
    }
    rawLines.push_back(cur);

    std::vector<std::string> outLines;
    int braceDepth = 0;
    LexState state = LexState::Normal;
    bool inInterpString = false;
    std::vector<int> interpBraceStack;

    for (const std::string& line : rawLines) {
        // Trim trailing whitespace
        size_t endPos = line.size();
        while (endPos > 0 && (line[endPos - 1] == ' ' || line[endPos - 1] == '\t')) {
            --endPos;
        }
        std::string trimmedRight = line.substr(0, endPos);

        if (state == LexState::BlockComment) {
            outLines.push_back(trimmedRight);
            for (size_t i = 0; i < trimmedRight.size(); ++i) {
                if (trimmedRight[i] == '*' && i + 1 < trimmedRight.size() && trimmedRight[i + 1] == '/') {
                    state = LexState::Normal;
                    ++i;
                }
            }
            continue;
        }

        if (state == LexState::StringLit) {
            // Raw multi-line string continuation: preserve verbatim
            outLines.push_back(trimmedRight);
            for (size_t i = 0; i < trimmedRight.size(); ++i) {
                char c = trimmedRight[i];
                if (c == '\\') {
                    ++i;
                    continue;
                }
                if (c == '{' && inInterpString) {
                    interpBraceStack.push_back(1);
                    state = LexState::Normal;
                    break;
                }
                if (c == '"') {
                    inInterpString = false;
                    state = LexState::Normal;
                    break;
                }
            }
            continue;
        }

        // Trim leading whitespace in normal mode
        size_t startPos = 0;
        while (startPos < trimmedRight.size() &&
               (trimmedRight[startPos] == ' ' || trimmedRight[startPos] == '\t')) {
            ++startPos;
        }
        std::string codeLine = trimmedRight.substr(startPos);

        if (codeLine.empty()) {
            if (!outLines.empty() && !outLines.back().empty()) {
                outLines.emplace_back("");
            }
            continue;
        }

        // Count leading closing braces on this line
        int leadingClose = 0;
        for (size_t i = 0; i < codeLine.size(); ++i) {
            if (codeLine[i] == '}') {
                ++leadingClose;
            } else if (codeLine[i] == ' ' || codeLine[i] == '\t') {
                continue;
            } else {
                break;
            }
        }
        int lineIndent = std::max(0, braceDepth - leadingClose);

        // Scan line segments (Normal code vs comments/strings) updating braceDepth and state
        std::string formattedBody;
        std::string normalAccum;
        auto flushNormal = [&]() {
            if (!normalAccum.empty()) {
                std::string seg = formatCodeSegment(normalAccum);
                if (!formattedBody.empty() && !seg.empty() && formattedBody.back() != ' ' &&
                    formattedBody.back() != '"' && formattedBody.back() != '\'' &&
                    seg.front() != ',' && seg.front() != ';' && seg.front() != ')' &&
                    seg.front() != ']' && seg.front() != '.') {
                    // Preserve single space if original normalAccum started with space
                    if (normalAccum.front() == ' ' || normalAccum.front() == '\t') {
                        formattedBody.push_back(' ');
                    }
                }
                formattedBody += seg;
                bool endsWithEqOrColon = !seg.empty() && (seg.back() == '=' || seg.back() == ':' || seg.back() == ',');
                if ((normalAccum.back() == ' ' || normalAccum.back() == '\t' || endsWithEqOrColon) &&
                    !formattedBody.empty() && formattedBody.back() != ' ') {
                    formattedBody.push_back(' ');
                }
                normalAccum.clear();
            }
        };

        for (size_t i = 0; i < codeLine.size(); ++i) {
            char c = codeLine[i];
            if (state == LexState::Normal) {
                if (c == '/' && i + 1 < codeLine.size() && codeLine[i + 1] == '/') {
                    flushNormal();
                    while (!formattedBody.empty() && formattedBody.back() == ' ') {
                        formattedBody.pop_back();
                    }
                    if (!formattedBody.empty()) formattedBody.push_back(' ');
                    formattedBody += codeLine.substr(i);
                    break;
                }
                if (c == '/' && i + 1 < codeLine.size() && codeLine[i + 1] == '*') {
                    flushNormal();
                    if (!formattedBody.empty() && formattedBody.back() != ' ') {
                        formattedBody.push_back(' ');
                    }
                    size_t closePos = codeLine.find("*/", i + 2);
                    if (closePos != std::string::npos) {
                        formattedBody += codeLine.substr(i, closePos - i + 2);
                        i = closePos + 1;
                    } else {
                        formattedBody += codeLine.substr(i);
                        state = LexState::BlockComment;
                        break;
                    }
                    continue;
                }
                if (c == '$' && i + 1 < codeLine.size() && codeLine[i + 1] == '"') {
                    flushNormal();
                    formattedBody += "$\"";
                    ++i;
                    inInterpString = true;
                    state = LexState::StringLit;
                    continue;
                }
                if (c == '"') {
                    flushNormal();
                    formattedBody.push_back('"');
                    inInterpString = false;
                    state = LexState::StringLit;
                    continue;
                }
                if (c == '\'') {
                    flushNormal();
                    formattedBody.push_back('\'');
                    ++i;
                    while (i < codeLine.size()) {
                        formattedBody.push_back(codeLine[i]);
                        if (codeLine[i] == '\\' && i + 1 < codeLine.size()) {
                            formattedBody.push_back(codeLine[++i]);
                        } else if (codeLine[i] == '\'') {
                            break;
                        }
                        ++i;
                    }
                    continue;
                }

                if (c == '{') {
                    if (!interpBraceStack.empty()) {
                        interpBraceStack.back()++;
                    } else {
                        ++braceDepth;
                    }
                } else if (c == '}') {
                    if (!interpBraceStack.empty()) {
                        interpBraceStack.back()--;
                        if (interpBraceStack.back() == 0) {
                            interpBraceStack.pop_back();
                            flushNormal();
                            formattedBody.push_back('}');
                            state = LexState::StringLit;
                            continue;
                        }
                    } else {
                        braceDepth = std::max(0, braceDepth - 1);
                    }
                }
                normalAccum.push_back(c);
            } else if (state == LexState::StringLit) {
                formattedBody.push_back(c);
                if (c == '\\' && i + 1 < codeLine.size()) {
                    formattedBody.push_back(codeLine[++i]);
                } else if (c == '{' && inInterpString) {
                    interpBraceStack.push_back(1);
                    state = LexState::Normal;
                } else if (c == '"') {
                    inInterpString = false;
                    state = LexState::Normal;
                }
            }
        }
        flushNormal();
        while (!formattedBody.empty() && formattedBody.back() == ' ') {
            formattedBody.pop_back();
        }

        outLines.push_back(std::string(static_cast<size_t>(lineIndent) * 4, ' ') + formattedBody);
    }

    while (!outLines.empty() && outLines.back().empty()) {
        outLines.pop_back();
    }

    std::string result;
    for (const auto& l : outLines) {
        result += l;
        result.push_back('\n');
    }
    return result;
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
        std::string formatted = formatIyalSource(src);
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
