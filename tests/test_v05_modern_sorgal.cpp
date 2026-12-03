#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <cstdlib>
#include <filesystem>

using namespace iyal;

static int compileAndRun(const std::string& src) {
    auto tmpDir = std::filesystem::temp_directory_path();
    std::string srcPath = (tmpDir / "iyal_v05_entry.iyal").string();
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
    IYAL_ASSERT(loader.resolveImports(*prog, srcPath));

    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(!sema.hasErrors());

    CodeGen cg(sema, "v05_mod");
    IYAL_ASSERT(cg.generate(*prog));
    cg.optimize(OptLevel::O2, true);

    std::string objPath = (tmpDir / "iyal_v05_test.o").string();
    std::string exePath = (tmpDir / "iyal_v05_test.exe").string();
    std::string err;
    IYAL_ASSERT(cg.emitObjectFile(objPath, err));
    IYAL_ASSERT_EQ(iyal_test::decodeExitCode(std::system(("clang \"" + objPath + "\" -o \"" + exePath + "\"").c_str())), 0);
    int rc = iyal_test::runCommandExitCode("\"" + exePath + "\"");

    std::filesystem::remove(srcPath);
    std::filesystem::remove(objPath);
    std::filesystem::remove(exePath);
    return rc;
}

IYAL_TEST(v05_modern_sorgal_and_c_sorgal_macro) {
    int rc = compileAndRun(R"(
        seku sorgal { c_sorgal, sorgal_samam }
        veliyil "C" seyal strlen(s : *ezhuthu) : u_alavu;

        seyal thodakkam() : en {
            edu msg : sorgal = "Vanakkam";
            edu fast_len : en = msg.alavu aaga en; // O(1) -> 8

            // Use c_sorgal! macro to pass as C string (*ezhuthu)
            edu cptr : *ezhuthu = c_sorgal!(msg);
            edu c_len : en = strlen(cptr) aaga en; // 8

            // Convert C string back to modern sorgal with sorgal! macro
            edu wrapped : sorgal = sorgal!(c_sorgal!("Vanakkam"));
            @(sorgal_samam(msg, wrapped)) enil {
                thiruppu fast_len + c_len + (wrapped.alavu aaga en); // 8 + 8 + 8 = 24
            }
            thiruppu 0;
        }
    )");
    IYAL_ASSERT_EQ(rc, 24);
}

int main() {
    return iyal_test::runAll();
}
