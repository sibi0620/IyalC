#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <cstdlib>
#include <filesystem>

using namespace iyal;

static int compileAndRun(const std::string& src) {
    Lexer lex(src, "v03.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(!lex.hasErrors());
    IYAL_ASSERT(!parser.hasErrors());

    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(!sema.hasErrors());

    CodeGen cg(sema, "v03_mod");
    IYAL_ASSERT(cg.generate(*prog));
    cg.optimize(OptLevel::O2, true);

    auto tmpDir = std::filesystem::temp_directory_path();
    std::string objPath = (tmpDir / "iyal_v03_test.o").string();
    std::string exePath = (tmpDir / "iyal_v03_test.exe").string();
    std::string err;
    IYAL_ASSERT(cg.emitObjectFile(objPath, err));
    IYAL_ASSERT_EQ(iyal_test::decodeExitCode(std::system(("clang \"" + objPath + "\" -o \"" + exePath + "\"").c_str())), 0);
    int rc = iyal_test::runCommandExitCode("\"" + exePath + "\"");
    std::filesystem::remove(objPath);
    std::filesystem::remove(exePath);
    return rc;
}

IYAL_TEST(v03_arrays_compound_bitwise_globals_foreach_str) {
    int rc = compileAndRun(R"(
        maradha BASE : en64 = 10;

        seyal thodakkam() : en64 {
            edu maari acc : en64 = BASE;
            acc += 5;      // 15
            acc -= 3;      // 12
            acc *= 2;      // 24
            acc /= 4;      // 6

            edu bits := (1 << 3) | (3 & 1); // 8 | 1 = 9
            acc += bits;   // 15

            edu arr := [2, 4, 6];
            ovvondraga v ul arr {
                acc += v;  // +12 -> 27
            }

            edu s := "abc";
            ovvondraga ch ul s {
                @(ch == 'b') enil {
                    acc += 3; // +3 -> 30
                }
            }

            // Short-circuit && check (second expr would divide by zero if evaluated!)
            edu zero := 0;
            @(zero != 0 && (10 / zero) == 1) enil {
                acc += 100;
            }

            thiruppu acc;
        }
    )");
    IYAL_ASSERT_EQ(rc, 30);
}

IYAL_TEST(v03_mudivil_defer_and_alavu_of) {
    int rc = compileAndRun(R"(
        seyal compute(out : *en64) : en64 {
            mudivil { *out += 10; }
            mudivil { *out *= 2; }
            *out = 5;
            // LIFO: first *out *= 2 -> 10, then *out += 10 -> 20
            thiruppu (alavu_of(en32) aaga en64); // 4
        }

        seyal thodakkam() : en64 {
            edu maari v : en64 = 0;
            edu sz := compute(&v);
            thiruppu v + sz; // 20 + 4 = 24
        }
    )");
    IYAL_ASSERT_EQ(rc, 24);
}

IYAL_TEST(v03_lambdas_and_tagged_unions) {
    int rc = compileAndRun(R"(
        vagai Result pattiyal {
            Ok(en64),
            Err(en64)
        }

        seyal apply(f : seyal(en64) : en64, x : en64) : en64 {
            thiruppu f(x);
        }

        seyal safe_div(a : en64, b : en64) : Result {
            @(b == 0) enil {
                thiruppu Result.Err(-1);
            }
            thiruppu Result.Ok(a / b);
        }

        seyal thodakkam() : en64 {
            edu dbl := seyal(n : en64) : en64 => n * 2;
            edu res := safe_div(40, 2);
            poruthu res {
                nilai Result.Ok(val) {
                    thiruppu apply(dbl, val); // 40
                }
                nilai Result.Err(code) {
                    thiruppu 99;
                }
            }
            thiruppu 0;
        }
    )");
    IYAL_ASSERT_EQ(rc, 40);
}

int main() {
    return iyal_test::runAll();
}
