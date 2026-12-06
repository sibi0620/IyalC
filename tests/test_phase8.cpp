#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace iyal;

IYAL_TEST(ffi_extern_c_variadic_and_native_exec) {
    std::string src = R"(
        veliyil "C" seyal printf(fmt : sorgal, ...) : en64;
        veliyil "C" seyal strlen(s : sorgal) : u_alavu;

        seyal thodakkam() : en64 {
            edu msg : sorgal = "Vanakkam Iyal";
            edu len := strlen(msg);
            printf("Length: %lld\n", len);
            thiruppu len aaga en64;
        }
    )";

    Lexer lex(src, "ffi.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(!lex.hasErrors());
    IYAL_ASSERT(!parser.hasErrors());

    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(!sema.hasErrors());

    CodeGen cg(sema, "ffi_mod");
    IYAL_ASSERT(cg.generate(*prog));

    std::string ir = cg.emitIRString();
    IYAL_ASSERT(ir.find("declare i64 @printf(ptr, ...)") != std::string::npos);
    IYAL_ASSERT(ir.find("declare i64 @strlen(ptr)") != std::string::npos);

    // Emit object, link with clang, and execute to verify native end-to-end execution!
    auto tmpDir = std::filesystem::temp_directory_path();
    std::string objPath = (tmpDir / "iyal_ffi_test.o").string();
    std::string exePath = (tmpDir / "iyal_ffi_test.exe").string();
    std::string err;
    IYAL_ASSERT(cg.emitObjectFile(objPath, err));

    std::string linkCmd = "clang \"" + objPath + "\" -o \"" + exePath + "\"";
    int linkRc = iyal_test::decodeExitCode(std::system(linkCmd.c_str()));
    IYAL_ASSERT_EQ(linkRc, 0);

    int runRc = iyal_test::runCommandExitCode("\"" + exePath + "\"");
    // "Vanakkam Iyal" has length 13 -> thodakkam returns 13
    IYAL_ASSERT_EQ(runRc, 13);

    std::filesystem::remove(objPath);
    std::filesystem::remove(exePath);
}

int main() {
    return iyal_test::runAll();
}
