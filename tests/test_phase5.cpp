#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/SemanticAnalyzer.hpp"

using namespace iyal;

static std::string compileAndOpt(const std::string& src, OptLevel lvl, bool iyalPasses = true) {
    Lexer lex(src, "opt.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(!sema.hasErrors());

    CodeGen cg(sema, "opt_mod");
    IYAL_ASSERT(cg.generate(*prog));
    cg.optimize(lvl, iyalPasses);
    return cg.emitIRString();
}

IYAL_TEST(opt_o2_folds_constants_and_mem2reg) {
    std::string src = R"(
        seyal compute() : en64 {
            edu a := 10;
            edu b := 20;
            thiruppu a + b;
        }
    )";
    std::string irO0 = compileAndOpt(src, OptLevel::O0, false);
    std::string irO2 = compileAndOpt(src, OptLevel::O2, true);
    IYAL_ASSERT(irO0.find("alloca") != std::string::npos);
    IYAL_ASSERT(irO2.find("ret i64 30") != std::string::npos);
}

IYAL_TEST(opt_iyal_while_loop_pass_runs) {
    std::string src = R"(
        seyal loop_only(n : en64) : en64 {
            edu maari i : en64 = 0;
            @(i < n) varai {
                i = i + 1;
            }
            thiruppu i;
        }
    )";
    std::string irWithIyal = compileAndOpt(src, OptLevel::O2, true);
    IYAL_ASSERT(irWithIyal.find("@loop_only(") != std::string::npos);
}

int main() {
    return iyal_test::runAll();
}
