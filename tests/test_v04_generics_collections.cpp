#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <cstdlib>
#include <filesystem>

using namespace iyal;

static int compileFileAndRun(const std::string& src) {
    auto tmpDir = std::filesystem::temp_directory_path();
    std::string srcPath = (tmpDir / "iyal_v04_entry.iyal").string();
    {
        FILE* f = std::fopen(srcPath.c_str(), "wb");
        IYAL_ASSERT(f != nullptr);
        std::fwrite(src.data(), 1, src.size(), f);
        std::fclose(f);
    }

    Lexer lex(src, srcPath);
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(!lex.hasErrors());
    IYAL_ASSERT(!parser.hasErrors());

    ModuleLoader loader({std::filesystem::current_path().string()});
    if (!loader.resolveImports(*prog, srcPath)) {
        for (const auto& e : loader.errors()) std::cerr << "MOD ERR: " << e.message << "\n";
        IYAL_ASSERT(false);
    }

    SemanticAnalyzer sema;
    sema.analyze(*prog);
    if (sema.hasErrors()) {
        for (const auto& e : sema.errors()) std::cerr << "SEMA ERR: " << e.loc.line << ":" << e.loc.column << " " << e.message << "\n";
        IYAL_ASSERT(false);
    }

    CodeGen cg(sema, "v04_mod");
    if (!cg.generate(*prog)) {
        for (const auto& e : cg.errors()) std::cerr << "CG ERR: " << e << "\n";
        IYAL_ASSERT(false);
    }
    cg.optimize(OptLevel::O2, true);

    std::string objPath = (tmpDir / "iyal_v04_test.o").string();
    std::string exePath = (tmpDir / "iyal_v04_test.exe").string();
    std::string err;
    IYAL_ASSERT(cg.emitObjectFile(objPath, err));
    IYAL_ASSERT_EQ(iyal_test::decodeExitCode(std::system(("clang \"" + objPath + "\" -o \"" + exePath + "\"").c_str())), 0);
    int rc = iyal_test::runCommandExitCode("\"" + exePath + "\"");
    if (rc < 0) std::cerr << "CRASH IR:\n" << cg.emitIRString() << "\n";

    std::filesystem::remove(srcPath);
    std::filesystem::remove(objPath);
    std::filesystem::remove(exePath);
    return rc;
}

IYAL_TEST(v04_stack_memory_arena) {
    int rc = compileFileAndRun(R"(
        seku ninaivu { AdukkuNinaivu }
        seyal thodakkam() : en {
            edu maari arena := AdukkuNinaivu(64);
            mudivil arena.azhikkavum();

            edu p1 := arena.othukku(16);
            edu p2 := arena.othukku(16);
            @(p1 == verumai || p2 == verumai) enil { thiruppu 1; }
            edu used1 : en = arena.payan_alavu() aaga en; // 32

            arena.meettamai();
            edu used2 : en = arena.payan_alavu() aaga en; // 0
            edu rem : en = arena.meedham() aaga en;       // 64

            thiruppu used1 + used2 + rem; // 96
        }
    )");
    IYAL_ASSERT_EQ(rc, 96);
}

IYAL_TEST(v04_generic_stack_adukku) {
    int rc = compileFileAndRun(R"(
        seku adukku { Adukku }

        seyal max_pair<T>(a : T, b : T) : T {
            @(a > b) enil { thiruppu a; }
            thiruppu b;
        }

        seyal thodakkam() : en {
            edu maari st := Adukku<en>(8);
            mudivil st.azhikkavum();

            st.thallu(10);
            st.thallu(25);
            st.thallu(max_pair<en>(7, 15)); // pushes 15

            edu top := st.paar();            // 15
            edu a := st.edu_mel();           // 15
            edu b := st.edu_mel();           // 25
            edu c := st.edu_mel();           // 10

            @(st.kaaliya()) enil {
                thiruppu top + a + b + c;    // 15 + 15 + 25 + 10 = 65
            }
            thiruppu 0;
        }
    )");
    if (rc != 65) std::cerr << "adukku rc=" << rc << "\n";
    IYAL_ASSERT_EQ(rc, 65);
}

IYAL_TEST(v04_generic_multitype_hashtable_attavanai) {
    int rc = compileFileAndRun(R"(
        seku sorgal { sorgal_samam }
        seku attavanai { Attavanai, hash_sorgal, hash_en, eq_en }

        seyal thodakkam() : en {
            // Multi-type hash table 1: <sorgal, en>
            edu maari ages := Attavanai<sorgal, en>(16, hash_sorgal, sorgal_samam);
            mudivil ages.azhikkavum();

            ages.podu("Arun", 20);
            ages.podu("Kavi", 25);
            ages.podu("Arun", 22); // update existing key

            edu k_age := ages.edukkavum("Kavi", 0); // 25
            edu a_age := ages.edukkavum("Arun", 0); // 22
            ages.neekku("Arun");
            edu has_arun := ages.ulladha("Arun");   // illai

            // Multi-type hash table 2: <en, en32>
            edu maari scores := Attavanai<en, en32>(16, hash_en, eq_en);
            mudivil scores.azhikkavum();
            scores.podu(101, 30);
            edu s := scores.edukkavum(101, 0) aaga en; // 30

            @(!has_arun && ages.alavu_kandu() == 1) enil {
                thiruppu k_age + a_age + s; // 25 + 22 + 30 = 77
            }
            thiruppu 0;
        }
    )");
    IYAL_ASSERT_EQ(rc, 77);
}

int main() {
    return iyal_test::runAll();
}
