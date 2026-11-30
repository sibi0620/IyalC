#include "TestFramework.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"

using namespace iyal;

IYAL_TEST(lexer_keywords_and_literals) {
    std::string src = R"(
        seyal thodakkam() : en {
            edu maari x : en = 32;
            edu y := 2.0;
            maradha flag : boolium = aam;
            edu c : ezhuthu = 'A';
            edu s : sorgal = "Vanakkam\n";
            thiruppu 0;
        }
    )";
    Lexer lex(src, "test.iyal");
    auto tokens = lex.tokenizeAll();
    IYAL_ASSERT(!lex.hasErrors());
    IYAL_ASSERT_EQ(tokens[0].kind, TokenKind::KW_SEYAL);
    IYAL_ASSERT_EQ(tokens[1].kind, TokenKind::KW_THODAKKAM);
    IYAL_ASSERT_EQ(tokens[2].kind, TokenKind::LPAREN);
    IYAL_ASSERT_EQ(tokens[3].kind, TokenKind::RPAREN);
    IYAL_ASSERT_EQ(tokens[4].kind, TokenKind::COLON);
    IYAL_ASSERT_EQ(tokens[5].kind, TokenKind::KW_EN);
}

IYAL_TEST(parser_target_program) {
    std::string src = R"(
        seyal thodakkam() : en {
            edu maari x : en = 32;
            edu y := 2.0;
            edu cond : boolium = aam;
            @(cond) enil {
                x = 1;
            } ^(cond) allathu enil {
                x = 2;
            } illayanil {
                x = 3;
            }
            @(x > 0) varai {
                x = x - 1;
            } sei {
                x = 0;
            } @(x > 0) varai
            vagai Point kattamaippu {
                px : en;
                py : thasam;
            }
            thiruppu x;
        }
    )";
    Lexer lex(src, "target.iyal");
    auto tokens = lex.tokenizeAll();
    IYAL_ASSERT(!lex.hasErrors());

    Parser parser(std::move(tokens));
    auto prog = parser.parseProgram();
    IYAL_ASSERT(!parser.hasErrors());
    IYAL_ASSERT_EQ(prog->declarations.size(), size_t(1));

    auto* fn = dynamic_cast<FuncDecl*>(prog->declarations[0].get());
    IYAL_ASSERT(fn != nullptr);
    IYAL_ASSERT_EQ(fn->name, std::string("thodakkam"));
    IYAL_ASSERT_EQ(fn->body->statements.size(), size_t(7));

    auto* ifStmt = dynamic_cast<IfStmt*>(fn->body->statements[3].get());
    IYAL_ASSERT(ifStmt != nullptr);
    IYAL_ASSERT_EQ(ifStmt->elseIfBranches.size(), size_t(1));
    IYAL_ASSERT(ifStmt->elseBranch != nullptr);

    auto* whileSei = dynamic_cast<WhileSeiStmt*>(fn->body->statements[4].get());
    IYAL_ASSERT(whileSei != nullptr);
    IYAL_ASSERT(whileSei->seiBody != nullptr);
    IYAL_ASSERT(whileSei->closingCondition != nullptr);

    auto* stDecl = dynamic_cast<StructDecl*>(fn->body->statements[5].get());
    IYAL_ASSERT(stDecl != nullptr);
    IYAL_ASSERT_EQ(stDecl->name, std::string("Point"));
    IYAL_ASSERT_EQ(stDecl->fields.size(), size_t(2));
}

IYAL_TEST(parser_while_missing_sei_recovers) {
    std::string src = R"(
        seyal thodakkam() : en {
            @(aam) varai {
                edu x := 1;
            }
            edu ok := 42;
            thiruppu ok;
        }
    )";
    Lexer lex(src, "err.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(parser.hasErrors());
    IYAL_ASSERT(prog != nullptr);
    IYAL_ASSERT_EQ(prog->declarations.size(), size_t(1));
}

IYAL_TEST(parser_class_enum_match) {
    std::string src = R"(
        vagai Color pattiyal { Red, Green, Blue }
        vagai Counter vaguppu {
            thani:
                val : en;
            pothu:
                uruvakku(v : en) { suya.val = v; }
                seyal get() : en { thiruppu suya.val; }
        }
        seyal test(c : Color) : en {
            poruthu c {
                nilai Color.Red { thiruppu 1; }
                matravai { thiruppu 0; }
            }
        }
    )";
    Lexer lex(src, "oop.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(!parser.hasErrors());
    IYAL_ASSERT_EQ(prog->declarations.size(), size_t(3));
}

int main() {
    return iyal_test::runAll();
}
