#include "diagnostics/DiagnosticEngine.hpp"

#include <algorithm>
#include <sstream>

namespace iyal {

DiagnosticEngine::DiagnosticEngine(std::string source) {
    setSource(std::move(source));
}

void DiagnosticEngine::setSource(std::string source) {
    source_ = std::move(source);
    splitLines();
}

void DiagnosticEngine::splitLines() {
    lines_.clear();
    std::istringstream iss(source_);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines_.push_back(line);
    }
}

std::string DiagnosticEngine::getLine(uint32_t lineNum) const {
    if (lineNum == 0 || lineNum > lines_.size()) return "";
    return lines_[lineNum - 1];
}

void DiagnosticEngine::report(const Diagnostic& diag) {
    diags_.push_back(diag);
}

void DiagnosticEngine::reportError(const SourceLocation& loc, const std::string& msg, const std::string& hint) {
    diags_.push_back(Diagnostic{DiagLevel::Error, loc, msg, hint});
}

void DiagnosticEngine::reportWarning(const SourceLocation& loc, const std::string& msg, const std::string& hint) {
    diags_.push_back(Diagnostic{DiagLevel::Warning, loc, msg, hint});
}

bool DiagnosticEngine::hasErrors() const {
    for (const auto& d : diags_) {
        if (d.level == DiagLevel::Error) return true;
    }
    return false;
}

std::string DiagnosticEngine::format(const Diagnostic& diag) const {
    std::ostringstream os;
    const char* lvlStr = (diag.level == DiagLevel::Error)     ? "pizhai (error)"
                         : (diag.level == DiagLevel::Warning) ? "echarikkai (warning)"
                                                              : "kurippu (note)";

    os << diag.loc.filename << ":" << diag.loc.line << ":" << diag.loc.column
       << ": " << lvlStr << ": " << diag.message << "\n";

    std::string lineText = getLine(diag.loc.line);
    if (!lineText.empty()) {
        std::string lineNoStr = std::to_string(diag.loc.line);
        std::string pad(lineNoStr.size(), ' ');

        os << " " << pad << " |\n";
        os << " " << lineNoStr << " | " << lineText << "\n";
        os << " " << pad << " | ";

        size_t colOffset = diag.loc.column > 0 ? diag.loc.column - 1 : 0;
        for (size_t i = 0; i < colOffset && i < lineText.size(); ++i) {
            os << (lineText[i] == '\t' ? '\t' : ' ');
        }
        size_t caretLen = std::max<size_t>(1, diag.loc.length);
        os << "^";
        for (size_t i = 1; i < caretLen; ++i) {
            os << "~";
        }
        os << "\n";
    }

    if (!diag.hint.empty()) {
        os << "   parindhurai (fix): " << diag.hint << "\n";
    }

    return os.str();
}

void DiagnosticEngine::printAll(std::ostream& os) const {
    for (const auto& d : diags_) {
        os << format(d);
    }
}

} // namespace iyal
