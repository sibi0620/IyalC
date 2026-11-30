#pragma once

#include "lexer/Token.hpp"
#include <ostream>
#include <string>
#include <vector>

namespace iyal {

enum class DiagLevel {
    Error,
    Warning,
    Note
};

struct Diagnostic {
    DiagLevel level = DiagLevel::Error;
    SourceLocation loc;
    std::string message;
    std::string hint;
};

class DiagnosticEngine {
public:
    explicit DiagnosticEngine(std::string source = "");

    void setSource(std::string source);
    void report(const Diagnostic& diag);
    void reportError(const SourceLocation& loc, const std::string& msg, const std::string& hint = "");
    void reportWarning(const SourceLocation& loc, const std::string& msg, const std::string& hint = "");

    std::string format(const Diagnostic& diag) const;
    void printAll(std::ostream& os) const;

    const std::vector<Diagnostic>& diagnostics() const { return diags_; }
    bool hasErrors() const;
    void clear() { diags_.clear(); }

private:
    std::string source_;
    std::vector<std::string> lines_;
    std::vector<Diagnostic> diags_;

    void splitLines();
    std::string getLine(uint32_t lineNum) const;
};

} // namespace iyal
