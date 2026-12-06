#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <cstdio>
#include <filesystem>
#include <string>

using namespace iyal;

static std::string getBinPath(const std::string& name) {
    std::filesystem::path p = std::filesystem::path(IYAL_BUILD_BIN_DIR) /
#ifdef _WIN32
                              (name + ".exe");
#else
                              name;
#endif
    return p.string();
}

static int compileAndRun(const std::string& src, const std::string& cmdArgs = "") {
    auto tmpDir = std::filesystem::temp_directory_path();
    std::string srcPath = (tmpDir / "iyal_v09_entry.iyal").string();
    {
        FILE* f = std::fopen(srcPath.c_str(), "wb");
        IYAL_ASSERT(f != nullptr);
        std::fwrite(src.data(), 1, src.size(), f);
        std::fclose(f);
    }

    Lexer lex(src, srcPath);
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    if (lex.hasErrors()) {
        for (const auto& e : lex.errors()) {
            std::fprintf(stderr, "LEX ERR %u:%u: %s\n", e.loc.line, e.loc.column, e.message.c_str());
        }
    }
    if (parser.hasErrors()) {
        for (const auto& e : parser.errors()) {
            std::fprintf(stderr, "PARSE ERR %u:%u: %s\n", e.loc.line, e.loc.column, e.message.c_str());
        }
    }
    IYAL_ASSERT(!lex.hasErrors());
    IYAL_ASSERT(!parser.hasErrors());

    ModuleLoader loader({std::filesystem::current_path().string()});
    if (!loader.resolveImports(*prog, srcPath)) {
        for (const auto& e : loader.errors()) {
            std::fprintf(stderr, "MOD ERR %s:%u: %s\n", e.loc.filename.c_str(), e.loc.line, e.message.c_str());
        }
        IYAL_ASSERT(false);
    }

    SemanticAnalyzer sema;
    sema.analyze(*prog);
    if (sema.hasErrors()) {
        for (const auto& e : sema.errors()) {
            std::fprintf(stderr, "SEMA ERR %s:%u:%u: %s\n", e.loc.filename.c_str(), e.loc.line, e.loc.column, e.message.c_str());
        }
    }
    IYAL_ASSERT(!sema.hasErrors());

    CodeGen cg(sema, "v09_mod");
    IYAL_ASSERT(cg.generate(*prog));
    cg.optimize(OptLevel::O2, true);

    std::string objPath = (tmpDir / "iyal_v09_test.o").string();
    std::string exePath = (tmpDir /
#ifdef _WIN32
                           "iyal_v09_test.exe"
#else
                           "iyal_v09_test"
#endif
                           ).string();
    std::string err;
    IYAL_ASSERT(cg.emitObjectFile(objPath, err));

    std::string linkCmd = "clang \"" + objPath + "\"";
    auto rtPath = std::filesystem::current_path() / "runtime" / "iyal_rt.c";
    if (!std::filesystem::exists(rtPath)) {
        rtPath = std::filesystem::current_path().parent_path() / "runtime" / "iyal_rt.c";
    }
    if (std::filesystem::exists(rtPath)) {
        linkCmd += " \"" + rtPath.string() + "\"";
    }
    linkCmd += " -o \"" + exePath + "\"";
#ifdef _WIN32
    linkCmd += " -lws2_32";
#else
    linkCmd += " -lpthread";
#endif
    IYAL_ASSERT_EQ(iyal_test::decodeExitCode(std::system(linkCmd.c_str())), 0);
    std::string runCmd = "\"" + exePath + "\"";
    if (!cmdArgs.empty()) runCmd += " " + cmdArgs;
    int rc = iyal_test::runCommandExitCode(runCmd);

    std::filesystem::remove(srcPath);
    std::filesystem::remove(objPath);
    std::filesystem::remove(exePath);
    return rc;
}

IYAL_TEST(v09_ffi_c_callbacks_and_cli_flags) {
    // 1. Named Iyal function + inline captureless lambda passed directly as C callback pointers to qsort
    int rc = compileAndRun(R"(
        veliyil "C" seyal qsort(base : *en64, nmemb : u_alavu, size : u_alavu,
                                compar : seyal(*en64, *en64) : en32) : inmai;

        seyal cmp_asc(a : *en64, b : *en64) : en32 {
            edu va : en64 = *a;
            edu vb : en64 = *b;
            @(va < vb) enil { thiruppu -1 aaga en32; }
            @(va > vb) enil { thiruppu 1 aaga en32; }
            thiruppu 0 aaga en32;
        }

        seyal thodakkam() : en64 {
            edu maari score : en64 = 0;

            edu maari arr : [en64; 5] = [42, 7, 99, 1, 18];
            qsort(&arr[0], 5, alavu_of(en64), cmp_asc);
            @(arr[0] == 1 && arr[1] == 7 && arr[2] == 18 && arr[3] == 42 && arr[4] == 99) enil {
                score += 20;
            }

            edu maari desc : [en64; 4] = [10, 40, 20, 30];
            qsort(&desc[0], 4, alavu_of(en64), seyal(a : *en64, b : *en64) : en32 {
                edu va : en64 = *a;
                edu vb : en64 = *b;
                @(va > vb) enil { thiruppu -1 aaga en32; }
                @(va < vb) enil { thiruppu 1 aaga en32; }
                thiruppu 0 aaga en32;
            });
            @(desc[0] == 40 && desc[1] == 30 && desc[2] == 20 && desc[3] == 10) enil {
                score += 20;
            }

            thiruppu score; // Expect 40
        }
    )");
    IYAL_ASSERT_EQ(rc, 40);

    // 2. Verify --target cross-compilation IR emission & iyal.toml libs / clean / fmt subcommands
    namespace fs = std::filesystem;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v09_cli_proj";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir / "src", ec);

    auto writeText = [](const fs::path& p, const std::string& s) {
        FILE* f = std::fopen(p.string().c_str(), "wb");
        IYAL_ASSERT(f != nullptr);
        std::fwrite(s.data(), 1, s.size(), f);
        std::fclose(f);
    };

    writeText(tmpDir / "iyal.toml", R"(
[package]
name = "v09demo"
version = "0.9.0"
entry = "src/main.iyal"
opt = "O2"
libs = []
lib_dirs = ["."]
)");
    writeText(tmpDir / "src" / "main.iyal",
              "seyal thodakkam() : en64 {\n"
              "    thiruppu 12;\n"
              "}\n");

    std::string iyalc = getBinPath("iyalc");
    fs::path llOut = tmpDir / "cross.ll";
    IYAL_ASSERT_EQ(iyal_test::runCommandExitCode(
        "\"" + iyalc + "\" --emit-llvm --target=x86_64-pc-linux-gnu \"" +
        (tmpDir / "src" / "main.iyal").string() + "\" -o \"" + llOut.string() + "\""), 0);

    FILE* lf = std::fopen(llOut.string().c_str(), "rb");
    IYAL_ASSERT(lf != nullptr);
    std::string irText;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), lf)) > 0) irText.append(buf, n);
    std::fclose(lf);
    IYAL_ASSERT(irText.find("x86_64-pc-linux-gnu") != std::string::npos);

    fs::path origCwd = fs::current_path();
    struct CwdGuard {
        fs::path orig;
        ~CwdGuard() {
            std::error_code e;
            fs::current_path(orig, e);
        }
    } cwdGuard{origCwd};
    fs::current_path(tmpDir);
    IYAL_ASSERT_EQ(iyal_test::runCommandExitCode("\"" + iyalc + "\" fmt --check src/main.iyal"), 0);
    IYAL_ASSERT_EQ(iyal_test::runCommandExitCode("\"" + iyalc + "\" build"), 0);
    IYAL_ASSERT(fs::exists(tmpDir / "build"));
    IYAL_ASSERT_EQ(iyal_test::runCommandExitCode("\"" + iyalc + "\" clean"), 0);
    IYAL_ASSERT(!fs::exists(tmpDir / "build"));
    IYAL_ASSERT(!fs::exists(tmpDir / ".iyal-cache"));
    fs::current_path(origCwd);
    fs::remove_all(tmpDir, ec);
}

IYAL_TEST(v09_game_timer_math_atomics_and_intrinsics) {
    int rc = compileAndRun(R"(
        serku neram { neramNs, neramUnixMs, neramThookamMs, NeramAlavai };
        serku kanitham {
            Vec2, Vec3, Vec4, Mat4, vec2Len, vec3Cross, vec3Norm,
            mat4Translate, mat4MulVec4, atan2Thasam, lerpThasam,
            absThasam, bitCount, bitClz, bitCtz, bswap32, bswap64
        };
        serku atomics { AtomicEn };
        serku nool { Nool };

        seyal thodakkam() : en64 {
            edu maari score : en64 = 0;

            // 1. Monotonic clock & stopwatch
            edu timer := NeramAlavai();
            edu t0 := neramNs();
            neramThookamMs(12);
            edu dt := timer.td();
            edu t1 := neramNs();
            @(t1 > t0 && dt > 0.001 && neramUnixMs() > 1700000000000) enil {
                score += 20;
            }

            // 2. Vector, matrix, & trig math
            edu vlen := vec2Len(Vec2 { x: 3.0, y: 4.0 });
            edu cross := vec3Cross(Vec3 { x: 1.0, y: 0.0, z: 0.0 }, Vec3 { x: 0.0, y: 1.0, z: 0.0 });
            edu xf := mat4MulVec4(mat4Translate(10.0, 20.0, 30.0), Vec4 { x: 1.0, y: 2.0, z: 3.0, w: 1.0 });
            edu ang := atan2Thasam(1.0, 1.0); // ~0.785398
            edu mid := lerpThasam(10.0, 20.0, 0.25);
            @(absThasam(vlen - 5.0) < 0.001 && absThasam(cross.z - 1.0) < 0.001 &&
              absThasam(xf.x - 11.0) < 0.001 && absThasam(xf.y - 22.0) < 0.001 &&
              absThasam(ang - 0.785398) < 0.001 && absThasam(mid - 12.5) < 0.001) enil {
                score += 20;
            }

            // 3. Hardware bit intrinsics
            edu pop := bitCount(0b10110101); // 5 bits
            edu tz  := bitCtz(8);            // 3 trailing zeros
            edu lz  := bitClz(1);            // 63 leading zeros
            edu sw32 := bswap32(0x12345678);
            edu sw64 := bswap64(0x0102030405060708);
            @(pop == 5 && tz == 3 && lz == 63 && sw32 == 0x78563412 &&
              sw64 == 0x0807060504030201) enil {
                score += 20;
            }

            // 4. Multi-threaded hardware atomics (fetchAdd & cas)
            edu maari counter := AtomicEn(0);
            edu raw_p : *en64 = counter.rawPtr();
            edu tA := Nool(seyal() {
                edu maari i : en64 = 0;
                @(i < 500) varai {
                    atomic_add!(raw_p, 1);
                    i += 1;
                }
            });
            edu tB := Nool(seyal() {
                edu maari i : en64 = 0;
                @(i < 500) varai {
                    atomic_add!(raw_p, 1);
                    i += 1;
                }
            });
            tA.inai();
            tB.inai();

            edu swapped_ok := counter.cas(1000, 1234);
            edu swapped_fail := counter.cas(1000, 9999);
            @(swapped_ok && !swapped_fail && counter.load() == 1234) enil {
                score += 20;
            }

            thiruppu score; // Expect 80
        }
    )");
    IYAL_ASSERT_EQ(rc, 80);
}

IYAL_TEST(v09_networking_udp_dns_poll_and_packet) {
    int rc = compileAndRun(R"(
        serku net { UdpThodarbu, netResolveIpv4, ipv4Parse };
        serku packet { PacketBuf };
        serku ninaivu { malloc, free };

        seyal thodakkam() : en64 {
            edu maari score : en64 = 0;

            // 1. DNS resolve ("127.0.0.1" / "localhost")
            edu ip1 := netResolveIpv4("127.0.0.1");
            edu ip2 := ipv4Parse("127.0.0.1");
            @(ip1 == ip2 && ip1 != 0) enil {
                score += 20;
            }

            // 2. UDP loopback server bound to ephemeral port + Binary PacketBuf round-trip + pollRead
            edu srv := UdpThodarbu();
            edu cli := UdpThodarbu();
            @(srv.seriyadhaa() && cli.seriyadhaa() && srv.kattupaduthu("127.0.0.1", 0)) enil {
                edu port : u_en16 = srv.port() aaga u_en16;
                @(port > 0) enil { score += 20; }

                // Poll before packet arrives -> timeout 0 (0ms)
                @(srv.pollRead(0) == 0) enil { score += 10; }

                edu out_pkt := PacketBuf(128);
                out_pkt.writeU16Be(0xCAFE);
                out_pkt.writeU32Be(987654321);
                out_pkt.writeU64Be(0x0102030405060708);
                out_pkt.writeSorgal("IyalNet");

                edu sent := cli.anuppuTo("127.0.0.1", port, out_pkt.dataPtr(), out_pkt.neelam() aaga en32);
                @(sent == (out_pkt.neelam() aaga en32)) enil { score += 20; }

                @(srv.pollRead(1000) == 1) enil {
                    edu rx : *ezhuthu = malloc(256);
                    mudivil free(rx);
                    edu maari peer_ip : u_en32 = 0;
                    edu maari peer_port : u_en16 = 0;
                    edu recvd := srv.peruFrom(rx, 256, &peer_ip, &peer_port);
                    @(recvd == sent && peer_port > 0) enil {
                        edu in_pkt := PacketBuf(128);
                        in_pkt.fromBytes(rx, recvd aaga en64);
                        edu magic := in_pkt.readU16Be();
                        edu id := in_pkt.readU32Be();
                        edu seq := in_pkt.readU64Be();
                        edu tag := in_pkt.readSorgal();
                        @(in_pkt.seriyadhaa() && magic == 0xCAFE && id == 987654321 &&
                          seq == 0x0102030405060708 && (tag == "IyalNet") &&
                          in_pkt.meedham() == 0) enil {
                            score += 30;
                        }
                    }
                }
            }

            thiruppu score; // Expect 100
        }
    )");
    IYAL_ASSERT_EQ(rc, 100);
}

IYAL_TEST(v09_app_os_mmap_cli_and_lsp_completion) {
    int rc = compileAndRun(R"(
        serku os { soozhalAmaippu, soozhalMadhippu, nadappuIdam, kattalaiVeliyidu };
        serku syscalls { ninaivuMap, ninaivuUnmap };
        serku cli { CliArgs };
        serku sorgal { sorgalUlladha };

        seyal thodakkam(args : [sorgal]) : en64 {
            edu maari score : en64 = 0;

            // 1. Virtual memory mmap / VirtualAlloc
            edu page := ninaivuMap(4096);
            @(page != verumai) enil {
                page[0] = 'I';
                page[1] = 'Y';
                @(page[0] == 'I' && page[1] == 'Y') enil { score += 25; }
                @(ninaivuUnmap(page, 4096)) enil { score += 10; }
            }

            // 2. Environment write/read, cwd, & captured subprocess stdout
            @(soozhalAmaippu("IYAL_V09_ENV", "VanakkamEnv") &&
              (soozhalMadhippu("IYAL_V09_ENV") == "VanakkamEnv") &&
              nadappuIdam().alavu > 0) enil {
                score += 20;
            }

            edu res := kattalaiVeliyidu("echo IyalSubprocOk");
            @(res.exit_code == 0 && sorgalUlladha(res.stdout, "IyalSubprocOk")) enil {
                score += 20;
            }

            // 3. CLI flag & positional parser
            edu parser := CliArgs(args);
            @(parser.hasFlag("--verbose") &&
              (parser.getOpt("--mode", "none") == "release") &&
              (parser.getOpt("--port", "8080") == "9090") &&
              parser.posCount() == 2 &&
              (parser.posAt(0) == "input.iyal") &&
              (parser.posAt(1) == "out.bin")) enil {
                score += 25;
            }

            thiruppu score; // Expect 100
        }
    )", "--verbose --mode=release --port 9090 input.iyal out.bin");
    IYAL_ASSERT_EQ(rc, 100);

    // 4. Verify LSP textDocument/completion includes type detail
    std::string lspBin = getBinPath("iyal-lsp");
    IYAL_ASSERT(!lspBin.empty());
    auto tmpDir = std::filesystem::temp_directory_path();
    std::string inFile = (tmpDir / "iyal_v09_lsp_in.txt").string();
    std::string outFile = (tmpDir / "iyal_v09_lsp_out.txt").string();
    auto frame = [](const std::string& body) {
        return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };
    std::string payload =
        frame(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})") +
        frame(R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///tmp/comp.iyal","languageId":"iyal","version":1,"text":"seyal helper_fn(n : en64) : boolium { thiruppu n > 0; }"}}})") +
        frame(R"({"jsonrpc":"2.0","id":2,"method":"textDocument/completion","params":{"textDocument":{"uri":"file:///tmp/comp.iyal"},"position":{"line":0,"character":0}}})") +
        frame(R"({"jsonrpc":"2.0","id":3,"method":"shutdown","params":null})") +
        frame(R"({"jsonrpc":"2.0","method":"exit","params":null})");
    {
        FILE* f = std::fopen(inFile.c_str(), "wb");
        IYAL_ASSERT(f != nullptr);
        std::fwrite(payload.data(), 1, payload.size(), f);
        std::fclose(f);
    }
    IYAL_ASSERT_EQ(iyal_test::runCommandExitCode("\"" + lspBin + "\" < \"" + inFile + "\" > \"" + outFile + "\""), 0);
    FILE* rf = std::fopen(outFile.c_str(), "rb");
    IYAL_ASSERT(rf != nullptr);
    std::string out;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), rf)) > 0) out.append(buf, n);
    std::fclose(rf);
    IYAL_ASSERT(out.find("helper_fn") != std::string::npos);
    IYAL_ASSERT(out.find("seyal(en64) : boolium") != std::string::npos);
    std::filesystem::remove(inFile);
    std::filesystem::remove(outFile);
}

int main() {
    return iyal_test::runAll();
}
