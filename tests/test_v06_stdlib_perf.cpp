#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>

using namespace iyal;

static int compileFileAndRun(const std::string& src, OptLevel opt = OptLevel::O2, bool linkRt = true) {
    auto tmpDir = std::filesystem::temp_directory_path();
    std::string srcPath = (tmpDir / "iyal_v06_entry.iyal").string();
    {
        FILE* f = std::fopen(srcPath.c_str(), "wb");
        IYAL_ASSERT(f != nullptr);
        std::fwrite(src.data(), 1, src.size(), f);
        std::fclose(f);
    }

    Lexer lex(src, srcPath);
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    if (lex.hasErrors() || parser.hasErrors()) {
        for (const auto& e : lex.errors()) std::cerr << "LEX: " << e.message << "\n";
        for (const auto& e : parser.errors()) std::cerr << "PARSE: " << e.loc.line << ":" << e.loc.column << " " << e.message << "\n";
        IYAL_ASSERT(false);
    }

    ModuleLoader loader({std::filesystem::current_path().string()});
    if (!loader.resolveImports(*prog, srcPath)) {
        for (const auto& e : loader.errors()) std::cerr << "MOD: " << e.loc.line << ":" << e.loc.column << " " << e.message << "\n";
        IYAL_ASSERT(false);
    }

    SemanticAnalyzer sema;
    sema.analyze(*prog);
    if (sema.hasErrors()) {
        for (const auto& e : sema.errors()) std::cerr << "SEMA: " << e.loc.line << ":" << e.loc.column << " " << e.message << "\n";
        IYAL_ASSERT(false);
    }

    CodeGen cg(sema, "v06_mod");
    if (!cg.generate(*prog)) {
        for (const auto& e : cg.errors()) std::cerr << "CG: " << e << "\n";
        IYAL_ASSERT(false);
    }
    cg.optimize(opt, true);

    std::string objPath = (tmpDir / "iyal_v06_test.o").string();
    std::string exePath = (tmpDir / "iyal_v06_test.exe").string();
    std::string err;
    IYAL_ASSERT(cg.emitObjectFile(objPath, err));

    std::string cmd = "clang \"" + objPath + "\"";
    if (linkRt) {
        cmd += " \"" + (std::filesystem::current_path() / "runtime" / "iyal_rt.c").string() + "\"";
    }
    cmd += " -o \"" + exePath + "\"";
#ifdef _WIN32
    if (linkRt) cmd += " -lws2_32";
#endif
    IYAL_ASSERT_EQ(iyal_test::decodeExitCode(std::system(cmd.c_str())), 0);
    int rc = iyal_test::runCommandExitCode("\"" + exePath + "\"");

    std::filesystem::remove(srcPath);
    std::filesystem::remove(objPath);
    std::filesystem::remove(exePath);
    return rc;
}

IYAL_TEST(v06_pure_iyal_io_and_koappu_file) {
    int rc = compileFileAndRun(R"(
        seku io { achidu, achiduEn, achiduUen, achiduHex, achiduBool, achiduThasam, Koappu }
        seku ninaivu { malloc, free }

        seyal thodakkam() : en {
            achidu("Iyal Pure IO:");
            achiduEn(-42);
            achiduUen(12345);
            achiduHex(255);
            achiduBool(aam);
            achiduThasam(3.14159);

            edu maari f := Koappu("iyal_v06_io_tmp.txt", "w");
            @(!f.thiranthadhaa()) enil { thiruppu 1; }
            edu written := f.ezhuthuSorgal("Vanakkam");
            f.moodu();

            edu maari rf := Koappu("iyal_v06_io_tmp.txt", "r");
            @(!rf.thiranthadhaa()) enil { thiruppu 2; }
            edu buf := malloc(16);
            mudivil free(buf);
            edu n := rf.padiBytes(buf, 16);
            rf.moodu();

            @(written == 8 && n == 8 && buf[0] == 'V') enil {
                thiruppu 42;
            }
            thiruppu 0;
        }
    )");
    std::filesystem::remove("iyal_v06_io_tmp.txt");
    IYAL_ASSERT_EQ(rc, 42);
}

IYAL_TEST(v06_pure_iyal_memory_and_arrays) {
    int rc = compileFileAndRun(R"(
        seku ninaivu { malloc, free, ninaivuNagarthu, ninaivuAmaippu, ninaivuOppeedu, KuttaiNinaivu }
        seku pattiyal { Pattiyal, enNerpaduthu, enThiraippu, enKandu, enKoottu }

        seyal thodakkam() : en {
            // Pure-Iyal memcpy/memset/memcmp
            edu b1 := malloc(8);
            edu b2 := malloc(8);
            mudivil { free(b1); free(b2); }
            ninaivuAmaippu(b1, 'Z', 8);
            ninaivuNagarthu(b2, b1, 8);
            @(ninaivuOppeedu(b1, b2, 8) != 0) enil { thiruppu 1; }

            // Pool allocator
            edu maari pool := KuttaiNinaivu(16, 4);
            mudivil pool.azhikkavum();
            edu p0 := pool.othukku();
            @(p0 == verumai) enil { thiruppu 2; }
            pool.viduvikkavum(0);

            // Auto-resizing generic Pattiyal<en> (starts cap=2, grows to 4)
            edu maari arr := Pattiyal<en>(2);
            mudivil arr.azhikkavum();
            arr.serkkavum(30);
            arr.serkkavum(10);
            arr.serkkavum(20);

            edu ptr := arr.ulloorPtr();
            enNerpaduthu(ptr, arr.alavuKandu()); // [10, 20, 30]
            @(ptr[0] != 10 || ptr[2] != 30) enil { thiruppu 3; }

            enThiraippu(ptr, arr.alavuKandu());  // [30, 20, 10]
            edu idx := enKandu(ptr, arr.alavuKandu(), 20); // 1
            edu sum := enKoottu(ptr, arr.alavuKandu());    // 60

            thiruppu sum + idx; // 61
        }
    )");
    IYAL_ASSERT_EQ(rc, 61);
}

IYAL_TEST(v06_os_and_syscalls) {
    int rc = compileFileAndRun(R"(
        seku os { neramSec, iyakkuClock, soozhalUlladha }
        seku syscalls { seyalId, stdoutEzhuthu }

        seyal thodakkam() : en {
            edu pid := seyalId();
            edu t := neramSec();
            edu clk := iyakkuClock();
            edu n := stdoutEzhuthu("syscall ok\n");
            @(pid > 0 && t > 0 && clk >= 0 && n == 11) enil {
                thiruppu 55;
            }
            thiruppu 0;
        }
    )");
    IYAL_ASSERT_EQ(rc, 55);
}

IYAL_TEST(v06_networking_ipv4_and_tcp_socket) {
    int rc = compileFileAndRun(R"(
        seku net { htonsIyal, ntohsIyal, ipv4Pack, ipv4Parse, ValaiThodarbu }

        seyal thodakkam() : en {
            edu p_be := htonsIyal(8080);
            edu p_host := ntohsIyal(p_be);
            edu ip1 := ipv4Parse("127.0.0.1");
            edu ip2 := ipv4Pack(127, 0, 0, 1);
            @(p_host != 8080 || ip1 != ip2) enil { thiruppu 1; }

            edu maari sock := ValaiThodarbu();
            mudivil sock.moodu();
            @(!sock.seriyadhaa()) enil { thiruppu 2; }

            // Bind ephemeral port 0 on 127.0.0.1 and listen
            @(sock.kattupaduthu("127.0.0.1", 0) && sock.kel(4)) enil {
                thiruppu 77;
            }
            thiruppu 3;
        }
    )", OptLevel::O2, true);
    IYAL_ASSERT_EQ(rc, 77);
}

int main() {
    return iyal_test::runAll();
}
