#include "TestFramework.hpp"
#include "diagnostics/DiagnosticEngine.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/SemanticAnalyzer.hpp"

using namespace iyal;

IYAL_TEST(diag_formats_snippet_caret_and_hint) {
    std::string src =
        "seyal thodakkam() : en64 {\n"
        "    edu x := 10;\n"
        "    x = 20;\n"
        "    thiruppu x;\n"
        "}\n";

    Lexer lex(src, "demo.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(sema.hasErrors());

    DiagnosticEngine engine(src);
    for (const auto& e : sema.errors()) {
        engine.reportError(e.loc, e.message, e.hint);
    }
    std::string out = engine.format(engine.diagnostics()[0]);
    IYAL_ASSERT(out.find("demo.iyal:3:5: pizhai (error):") != std::string::npos);
    IYAL_ASSERT(out.find("3 |     x = 20;") != std::string::npos);
    IYAL_ASSERT(out.find("^") != std::string::npos);
    IYAL_ASSERT(out.find("parindhurai (fix): Declare the variable with 'edu maari'") != std::string::npos);
}

int main() {
    return iyal_test::runAll();
}
