#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace iyal {

namespace detail {

enum class FmtLexState {
    Normal,
    LineComment,
    BlockComment,
    StringLit,
    TripleStringLit,
    RawStringLit,
    RawTripleStringLit,
    CharLit
};

inline bool isAssignLikePair(char a, char b) {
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

inline std::string formatCodeSegment(const std::string& raw) {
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

} // namespace detail

inline std::string formatIyalSource(const std::string& input) {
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
    detail::FmtLexState state = detail::FmtLexState::Normal;
    struct ActiveFmtString {
        bool isTriple = false;
        bool isInterp = false;
        bool isRaw = false;
    };
    std::vector<ActiveFmtString> strStack;
    std::vector<int> interpBraceStack;

    auto isIdentChar = [](char ch) -> bool {
        return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_';
    };

    for (const std::string& line : rawLines) {
        size_t endPos = line.size();
        while (endPos > 0 && (line[endPos - 1] == ' ' || line[endPos - 1] == '\t')) {
            --endPos;
        }
        std::string trimmedRight = line.substr(0, endPos);

        // Single-line strings cannot span lines in Iyal; recover cleanly if previous line left one open.
        if (state == detail::FmtLexState::RawStringLit || state == detail::FmtLexState::StringLit) {
            if (!strStack.empty()) strStack.pop_back();
            state = detail::FmtLexState::Normal;
        }

        bool startedNormal = (state == detail::FmtLexState::Normal);
        std::string codeLine;
        int lineIndent = 0;

        if (startedNormal) {
            size_t startPos = 0;
            while (startPos < trimmedRight.size() &&
                   (trimmedRight[startPos] == ' ' || trimmedRight[startPos] == '\t')) {
                ++startPos;
            }
            codeLine = trimmedRight.substr(startPos);
            if (codeLine.empty()) {
                if (!outLines.empty() && !outLines.back().empty()) {
                    outLines.emplace_back("");
                }
                continue;
            }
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
            int topLevelClose = interpBraceStack.empty()
                                    ? leadingClose
                                    : std::max(0, leadingClose - interpBraceStack.back());
            lineIndent = std::max(0, braceDepth - topLevelClose);
        } else {
            codeLine = trimmedRight;
        }

        std::string formattedBody;
        std::string normalAccum;
        auto flushNormal = [&]() {
            if (!normalAccum.empty()) {
                std::string seg = detail::formatCodeSegment(normalAccum);
                if (!formattedBody.empty() && !seg.empty() && formattedBody.back() != ' ' &&
                    seg.front() != ',' && seg.front() != ';' && seg.front() != ')' &&
                    seg.front() != ']' && seg.front() != '.') {
                    bool afterQuote = (formattedBody.back() == '"' || formattedBody.back() == '\'');
                    bool startsWithOp = (seg.front() == '=' || seg.front() == '!' || seg.front() == '<' ||
                                         seg.front() == '>' || seg.front() == '+' || seg.front() == '-' ||
                                         seg.front() == '*' || seg.front() == '/' || seg.front() == '%' ||
                                         seg.front() == '&' || seg.front() == '|' || seg.front() == '^');
                    if (normalAccum.front() == ' ' || normalAccum.front() == '\t' ||
                        (afterQuote && startsWithOp)) {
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

        auto resumeStringOrNormal = [&]() {
            if (strStack.empty()) {
                state = detail::FmtLexState::Normal;
            } else if (strStack.back().isRaw) {
                state = strStack.back().isTriple ? detail::FmtLexState::RawTripleStringLit
                                                 : detail::FmtLexState::RawStringLit;
            } else {
                state = strStack.back().isTriple ? detail::FmtLexState::TripleStringLit
                                                 : detail::FmtLexState::StringLit;
            }
        };

        for (size_t i = 0; i < codeLine.size(); ++i) {
            char c = codeLine[i];
            if (state == detail::FmtLexState::BlockComment) {
                formattedBody.push_back(c);
                if (c == '*' && i + 1 < codeLine.size() && codeLine[i + 1] == '/') {
                    formattedBody.push_back('/');
                    ++i;
                    state = detail::FmtLexState::Normal;
                }
                continue;
            }
            if (state == detail::FmtLexState::RawStringLit) {
                formattedBody.push_back(c);
                if (c == '"') {
                    if (!strStack.empty()) strStack.pop_back();
                    state = detail::FmtLexState::Normal;
                }
                continue;
            }
            if (state == detail::FmtLexState::RawTripleStringLit) {
                formattedBody.push_back(c);
                if (c == '"' && i + 2 < codeLine.size() &&
                    codeLine[i + 1] == '"' && codeLine[i + 2] == '"') {
                    formattedBody.push_back('"');
                    formattedBody.push_back('"');
                    i += 2;
                    if (!strStack.empty()) strStack.pop_back();
                    state = detail::FmtLexState::Normal;
                }
                continue;
            }
            if (state == detail::FmtLexState::TripleStringLit) {
                bool isInterp = !strStack.empty() && strStack.back().isInterp;
                formattedBody.push_back(c);
                if (c == '\\' && i + 1 < codeLine.size()) {
                    formattedBody.push_back(codeLine[++i]);
                } else if (c == '{' && isInterp) {
                    interpBraceStack.push_back(1);
                    state = detail::FmtLexState::Normal;
                } else if (c == '"' && i + 2 < codeLine.size() &&
                           codeLine[i + 1] == '"' && codeLine[i + 2] == '"') {
                    formattedBody.push_back('"');
                    formattedBody.push_back('"');
                    i += 2;
                    if (!strStack.empty()) strStack.pop_back();
                    state = detail::FmtLexState::Normal;
                }
                continue;
            }
            if (state == detail::FmtLexState::StringLit) {
                bool isInterp = !strStack.empty() && strStack.back().isInterp;
                formattedBody.push_back(c);
                if (c == '\\' && i + 1 < codeLine.size()) {
                    formattedBody.push_back(codeLine[++i]);
                } else if (c == '{' && isInterp) {
                    interpBraceStack.push_back(1);
                    state = detail::FmtLexState::Normal;
                } else if (c == '"') {
                    if (!strStack.empty()) strStack.pop_back();
                    state = detail::FmtLexState::Normal;
                }
                continue;
            }

            // Normal code state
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
                    state = detail::FmtLexState::BlockComment;
                    break;
                }
                continue;
            }
            bool atWordBoundary = (i == 0 || !isIdentChar(codeLine[i - 1]));
            if (atWordBoundary && c == 'r' && i + 3 < codeLine.size() &&
                codeLine[i + 1] == '"' && codeLine[i + 2] == '"' && codeLine[i + 3] == '"') {
                flushNormal();
                formattedBody += "r\"\"\"";
                i += 3;
                strStack.push_back({true, false, true});
                state = detail::FmtLexState::RawTripleStringLit;
                continue;
            }
            if (atWordBoundary && c == 'r' && i + 1 < codeLine.size() && codeLine[i + 1] == '"') {
                flushNormal();
                formattedBody += "r\"";
                ++i;
                strStack.push_back({false, false, true});
                state = detail::FmtLexState::RawStringLit;
                continue;
            }
            if (c == '$' && i + 3 < codeLine.size() &&
                codeLine[i + 1] == '"' && codeLine[i + 2] == '"' && codeLine[i + 3] == '"') {
                flushNormal();
                formattedBody += "$\"\"\"";
                i += 3;
                strStack.push_back({true, true, false});
                state = detail::FmtLexState::TripleStringLit;
                continue;
            }
            if (c == '$' && i + 1 < codeLine.size() && codeLine[i + 1] == '"') {
                flushNormal();
                formattedBody += "$\"";
                ++i;
                strStack.push_back({false, true, false});
                state = detail::FmtLexState::StringLit;
                continue;
            }
            if (c == '"' && i + 2 < codeLine.size() &&
                codeLine[i + 1] == '"' && codeLine[i + 2] == '"') {
                flushNormal();
                formattedBody += "\"\"\"";
                i += 2;
                strStack.push_back({true, false, false});
                state = detail::FmtLexState::TripleStringLit;
                continue;
            }
            if (c == '"') {
                flushNormal();
                formattedBody.push_back('"');
                strStack.push_back({false, false, false});
                state = detail::FmtLexState::StringLit;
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
                        resumeStringOrNormal();
                        continue;
                    }
                } else {
                    braceDepth = std::max(0, braceDepth - 1);
                }
            }
            normalAccum.push_back(c);
        }
        flushNormal();
        if (state == detail::FmtLexState::Normal) {
            while (!formattedBody.empty() && formattedBody.back() == ' ') {
                formattedBody.pop_back();
            }
        }

        outLines.push_back((startedNormal ? std::string(static_cast<size_t>(lineIndent) * 4, ' ') : std::string()) +
                           formattedBody);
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

} // namespace iyal
