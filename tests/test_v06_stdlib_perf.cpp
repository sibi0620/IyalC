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

static int compileFileAndRun(const std::string& src, OptLevel opt = OptLevel::O2, bool linkRt = false) {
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
        seku io { achidu, achidu_en, achidu_uen, achidu_hex, achidu_bool, achidu_thasam, Koappu }
        seku ninaivu { malloc, free }

        seyal thodakkam() : en {
            achidu("Iyal Pure IO:");
            achidu_en(-42);
            achidu_uen(12345);
            achidu_hex(255);
            achidu_bool(aam);
            achidu_thasam(3.14159);

            edu maari f := Koappu("iyal_v06_io_tmp.txt", "w");
            @(!f.thiranthadhaa()) enil { thiruppu 1; }
            edu written := f.ezhuthu_sorgal("Vanakkam");
            f.moodu();

            edu maari rf := Koappu("iyal_v06_io_tmp.txt", "r");
            @(!rf.thiranthadhaa()) enil { thiruppu 2; }
            edu buf := malloc(16);
            mudivil free(buf);
            edu n := rf.padi_bytes(buf, 16);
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
        seku ninaivu { malloc, free, ninaivu_nagarthu, ninaivu_amaippu, ninaivu_oppeedu, KuttaiNinaivu }
        seku pattiyal { Pattiyal, en_nerpaduthu, en_thiraippu, en_kandu, en_koottu }

        seyal thodakkam() : en {
            // Pure-Iyal memcpy/memset/memcmp
            edu b1 := malloc(8);
            edu b2 := malloc(8);
            mudivil { free(b1); free(b2); }
            ninaivu_amaippu(b1, 'Z', 8);
            ninaivu_nagarthu(b2, b1, 8);
            @(ninaivu_oppeedu(b1, b2, 8) != 0) enil { thiruppu 1; }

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

            edu ptr := arr.ulloor_ptr();
            en_nerpaduthu(ptr, arr.alavu_kandu()); // [10, 20, 30]
            @(ptr[0] != 10 || ptr[2] != 30) enil { thiruppu 3; }

            en_thiraippu(ptr, arr.alavu_kandu());  // [30, 20, 10]
            edu idx := en_kandu(ptr, arr.alavu_kandu(), 20); // 1
            edu sum := en_koottu(ptr, arr.alavu_kandu());    // 60

            thiruppu sum + idx; // 61
        }
    )");
    IYAL_ASSERT_EQ(rc, 61);
}

IYAL_TEST(v06_os_and_syscalls) {
    int rc = compileFileAndRun(R"(
        seku os { neram_sec, iyakku_clock, soozhal_ulladha }
        seku syscalls { seyal_id, stdout_ezhuthu }

        seyal thodakkam() : en {
            edu pid := seyal_id();
            edu t := neram_sec();
            edu clk := iyakku_clock();
            edu n := stdout_ezhuthu("syscall ok\n");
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
        seku net { htons_iyal, ntohs_iyal, ipv4_pack, ipv4_parse, ValaiThodarbu }

        seyal thodakkam() : en {
            edu p_be := htons_iyal(8080);
            edu p_host := ntohs_iyal(p_be);
            edu ip1 := ipv4_parse("127.0.0.1");
            edu ip2 := ipv4_pack(127, 0, 0, 1);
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
