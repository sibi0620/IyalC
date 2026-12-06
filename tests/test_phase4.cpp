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
                x = x + 42;
            } @(x < 1) varai
            vagai Point kattamaippu {
                px : en64;
                py : thasam64;
            }
            edu p := Point { px: x, py: y };
            thiruppu p.px;
        }
    )");
    IYAL_ASSERT(ir.find("define i64 @__iyal_thodakkam()") != std::string::npos);
    IYAL_ASSERT(ir.find("define i32 @main()") != std::string::npos);
    IYAL_ASSERT(ir.find("varai.cond") != std::string::npos);
    IYAL_ASSERT(ir.find("sei.cond") != std::string::npos);
    IYAL_ASSERT(ir.find("%Point = type { i64, double }") != std::string::npos);
}

IYAL_TEST(codegen_enum_and_match) {
    std::string ir = compileToIR(R"(
        vagai State pattiyal { Idle, Running, Done }
        seyal check(s : State) : en64 {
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
        seyal thodakkam() : en64 {
            edu maari sum : en64 = 0;
            edu maari i : en64 = 1;
            @(i <= 5) varai {
                sum = sum + i;
                i = i + 1;
            }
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

IYAL_TEST(codegen_sized_int_float_and_inmai) {
    std::string ir = compileToIR(R"(
        seyal helper(a : en8, b : en16, c : en32, d : en64,
                     u1 : u_en8, u2 : u_en16, u3 : u_en32, u4 : u_en64,
                     f1 : thasam32, f2 : thasam64) : inmai {
            edu x : en32 = 123;
            edu y : thasam32 = 1.5;
            edu z : en8 = x aaga en8;
            thiruppu;
        }
        seyal thodakkam() : en64 {
            edu a : en8 = 1;
            edu b : en16 = 2;
            edu c : en32 = 3;
            edu d : en64 = 4;
            edu u1 : u_en8 = 5;
            edu u2 : u_en16 = 6;
            edu u3 : u_en32 = 7;
            edu u4 : u_en64 = 8;
            edu f1 : thasam32 = 1.25;
            edu f2 : thasam64 = 2.5;
            helper(a, b, c, d, u1, u2, u3, u4, f1, f2);
            thiruppu 0;
        }
    )");
    IYAL_ASSERT(ir.find("define void @helper(i8 %a, i16 %b, i32 %c, i64 %d, i8 %u1, i16 %u2, i32 %u3, i64 %u4, float %f1, double %f2)") != std::string::npos);
    IYAL_ASSERT(ir.find("alloca i32") != std::string::npos);
    IYAL_ASSERT(ir.find("alloca float") != std::string::npos);
}

int main() {
    return iyal_test::runAll();
}
