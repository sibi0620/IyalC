#include "TestFramework.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"

using namespace iyal;

IYAL_TEST(lexer_keywords_and_literals) {
    std::string src = R"(
        seyal thodakkam() : en64 {
            edu maari x : en64 = 32;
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
    IYAL_ASSERT_EQ(tokens[5].kind, TokenKind::KW_EN64);
}

IYAL_TEST(parser_target_program) {
    std::string src = R"(
        seyal thodakkam() : en64 {
            edu maari x : en64 = 32;
            edu y := 2.0;
            edu cond : boolium = aam;
            @(cond) enil {
                x = 1;
            } @(cond) allathu enil {
                x = 2;
            } illayanil {
                x = 3;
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
    IYAL_ASSERT_EQ(fn->body->statements.size(), size_t(8));

    auto* ifStmt = dynamic_cast<IfStmt*>(fn->body->statements[3].get());
    IYAL_ASSERT(ifStmt != nullptr);
    IYAL_ASSERT_EQ(ifStmt->elseIfBranches.size(), size_t(1));
    IYAL_ASSERT(ifStmt->elseBranch != nullptr);

    auto* whileStmt = dynamic_cast<WhileStmt*>(fn->body->statements[4].get());
    IYAL_ASSERT(whileStmt != nullptr);
    auto* doWhileStmt = dynamic_cast<DoWhileStmt*>(fn->body->statements[5].get());
    IYAL_ASSERT(doWhileStmt != nullptr);

    auto* stDecl = dynamic_cast<StructDecl*>(fn->body->statements[6].get());
    IYAL_ASSERT(stDecl != nullptr);
    IYAL_ASSERT_EQ(stDecl->name, std::string("Point"));
    IYAL_ASSERT_EQ(stDecl->fields.size(), size_t(2));
}

IYAL_TEST(parser_dowhile_missing_varai_recovers) {
    std::string src = R"(
        seyal thodakkam() : en64 {
            sei {
                edu x := 1;
            } @(aam)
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

IYAL_TEST(parser_rejects_reserved_keyword_as_import_alias) {
    std::string src = R"(
        serku varai aaga sorgal;
        seyal thodakkam() : en64 { thiruppu 0; }
    )";
    Lexer lex(src, "alias_err.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(parser.hasErrors());
}

IYAL_TEST(parser_class_enum_match) {
    std::string src = R"(
        vagai Color pattiyal { Red, Green, Blue }
        vagai Counter vaguppu {
            thani:
                val : en64;
            pothu:
                uruvakku(v : en64) { suya.val = v; }
                seyal get() : en64 { thiruppu suya.val; }
        }
        seyal test(c : Color) : en64 {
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
