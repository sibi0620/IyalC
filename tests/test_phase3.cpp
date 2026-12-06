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
        seyal thodakkam() : en64 {
            edu maari x : en64 = 32;
            edu y := 2.0;
            edu cond : boolium = aam;
            @(cond) enil {
                x = 10;
            } @(x > 5) allathu enil {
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
                px : en64;
                py : thasam64;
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
        seyal thodakkam() : en64 {
            edu a := 10;
            maradha b : en64 = 20;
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
        seyal thodakkam() : en64 {
            edu x : en64 = 2.5;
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
                pin : en64;
            pothu:
                uruvakku(p : en64) { suya.pin = p; }
                seyal getPin() : en64 { thiruppu suya.pin; }
        }
        seyal thodakkam() : en64 {
            edu s := Secret(1234);
            thiruppu s.pin;
        }
    )");
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(sema.hasErrors());
}

IYAL_TEST(sema_ternary_expression_types_and_const_eval) {
    auto okProg = parseSource(R"(
        maradha PICK : en64 = (3 > 1) ? 4 : 8;
        seyal choose(flag : boolium, a : en64, b : en64) : en64 {
            edu arr : [en64; PICK] = [1, 2, 3, 4];
            thiruppu flag ? a + arr[0] : (b > 0 ? b : -1);
        }
    )");
    SemanticAnalyzer okSema;
    okSema.analyze(*okProg);
    IYAL_ASSERT(!okSema.hasErrors());

    auto badProg = parseSource(R"(
        seyal bad(n : en64) : en64 {
            edu a := n ? 1 : 2;
            edu b := (n > 0) ? 1 : "nope";
            thiruppu a;
        }
    )");
    SemanticAnalyzer badSema;
    badSema.analyze(*badProg);
    IYAL_ASSERT(badSema.hasErrors());
    IYAL_ASSERT_EQ(badSema.errors().size(), size_t(2));
}

int main() {
    return iyal_test::runAll();
}
