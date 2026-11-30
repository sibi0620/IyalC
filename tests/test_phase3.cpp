#include "TestFramework.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/SemanticAnalyzer.hpp"

using namespace iyal;

static std::unique_ptr<Program> parseSource(const std::string& src) {
    Lexer lex(src, "test.iyal");
    Parser parser(lex.tokenizeAll());
    IYAL_ASSERT(!lex.hasErrors());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(!parser.hasErrors());
    return prog;
}

IYAL_TEST(sema_target_program_valid) {
    auto prog = parseSource(R"(
        seyal thodakkam() : en {
            edu maari x : en = 32;
            edu y := 2.0;
            edu cond : boolium = aam;
            @(cond) enil {
                x = 10;
            } ^(x > 5) allathu enil {
                x = 20;
            } illayanil {
                x = 30;
            }
            @(x > 0) varai {
                x = x - 1;
            }
            sei {
                x = x + 1;
            } @(x < 2) varai
            vagai Point kattamaippu {
                px : en;
                py : thasam;
            }
            edu p := Point { px: x, py: y };
            thiruppu p.px;
        }
    )");
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(!sema.hasErrors());
}

IYAL_TEST(sema_mutability_and_const_enforcement) {
    auto prog = parseSource(R"(
        seyal thodakkam() : en {
            edu a := 10;
            maradha b : en = 20;
            a = 15;
            b = 25;
            thiruppu a;
        }
    )");
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(sema.hasErrors());
    IYAL_ASSERT_EQ(sema.errors().size(), size_t(2));
}

IYAL_TEST(sema_type_mismatch_and_condition_check) {
    auto prog = parseSource(R"(
        seyal thodakkam() : en {
            edu x : en = 2.5;
            @(42) enil {
                niruthu;
            }
            thiruppu 0;
        }
    )");
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(sema.hasErrors());
    IYAL_ASSERT_EQ(sema.errors().size(), size_t(3)); // init mismatch, non-bool cond, break outside loop
}

IYAL_TEST(sema_private_class_access_rejected) {
    auto prog = parseSource(R"(
        vagai Secret vaguppu {
            thani:
                pin : en;
            pothu:
                uruvakku(p : en) { suya.pin = p; }
                seyal getPin() : en { thiruppu suya.pin; }
        }
        seyal thodakkam() : en {
            edu s := Secret(1234);
            thiruppu s.pin;
        }
    )");
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(sema.hasErrors());
}

int main() {
    return iyal_test::runAll();
}
