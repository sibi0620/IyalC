#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <cstdlib>
#include <filesystem>

using namespace iyal;

static std::string compileToIR(const std::string& src) {
    Lexer lex(src, "test.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(!lex.hasErrors());
    IYAL_ASSERT(!parser.hasErrors());

    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(!sema.hasErrors());

    CodeGen cg(sema, "test_mod");
    IYAL_ASSERT(cg.generate(*prog));
    return cg.emitIRString();
}

IYAL_TEST(codegen_target_program_ir) {
    std::string ir = compileToIR(R"(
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
            } sei {
                x = x + 42;
            } @(x > 0) varai
            vagai Point kattamaippu {
                px : en;
                py : thasam;
            }
            edu p := Point { px: x, py: y };
            thiruppu p.px;
        }
    )");
    IYAL_ASSERT(ir.find("define i64 @__iyal_thodakkam()") != std::string::npos);
    IYAL_ASSERT(ir.find("define i32 @main()") != std::string::npos);
    IYAL_ASSERT(ir.find("varai.sei") != std::string::npos);
    IYAL_ASSERT(ir.find("%Point = type { i64, double }") != std::string::npos);
}

IYAL_TEST(codegen_enum_and_match) {
    std::string ir = compileToIR(R"(
        vagai State pattiyal { Idle, Running, Done }
        seyal check(s : State) : en {
            poruthu s {
                nilai State.Idle { thiruppu 10; }
                nilai State.Running { thiruppu 20; }
                matravai { thiruppu 30; }
            }
            thiruppu 0;
        }
    )");
    IYAL_ASSERT(ir.find("define i64 @check(i64") != std::string::npos);
    IYAL_ASSERT(ir.find("poruthu.merge") != std::string::npos);
}

IYAL_TEST(codegen_emit_object_file) {
    std::string src = R"(
        seyal thodakkam() : en {
            edu maari sum : en = 0;
            edu maari i : en = 1;
            @(i <= 5) varai {
                sum = sum + i;
                i = i + 1;
            } sei {
                sum = sum + 10;
            } @(i <= 5) varai
            thiruppu sum;
        }
    )";
    Lexer lex(src, "obj.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    CodeGen cg(sema, "obj_mod");
    IYAL_ASSERT(cg.generate(*prog));

    std::string objPath = (std::filesystem::temp_directory_path() / "iyal_test_phase4.o").string();
    std::string err;
    bool ok = cg.emitObjectFile(objPath, err);
    IYAL_ASSERT(ok);
    IYAL_ASSERT(std::filesystem::exists(objPath));
    std::filesystem::remove(objPath);
}

int main() {
    return iyal_test::runAll();
}
