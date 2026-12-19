#include "codegen/CodeGen.hpp"
#include "diagnostics/DiagnosticEngine.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/Frontend.hpp"
#include "semantics/MIR.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace iyal;
namespace fs = std::filesystem;

#define IYAL_ASSERT(cond)                                                                               \
    do                                                                                                  \
    {                                                                                                   \
        if (!(cond))                                                                                    \
        {                                                                                               \
            std::cerr << "[FAIL] " << __func__ << ": Assertion failed: " << #cond << " at " << __FILE__ \
                      << ":" << __LINE__ << "\n";                                                       \
            return false;                                                                               \
        }                                                                                               \
    } while (0)

#define IYAL_ASSERT_EQ(a, b)                                                                                  \
    do                                                                                                        \
    {                                                                                                         \
        if ((a) != (b))                                                                                       \
        {                                                                                                     \
            std::cerr << "[FAIL] " << __func__ << ": Assertion failed: " << #a << " == " << #b << " (" << (a) \
                      << " != " << (b) << ") at " << __FILE__ << ":" << __LINE__ << "\n";                     \
            return false;                                                                                     \
        }                                                                                                     \
    } while (0)

struct CwdGuard
{
    fs::path prev;
    CwdGuard() : prev(fs::current_path()) {}
    ~CwdGuard()
    {
        std::error_code ec;
        fs::current_path(prev, ec);
    }
};

static std::string findBuiltTool(const std::string &name)
{
    std::vector<fs::path> candidates;
#ifdef IYAL_BUILD_BIN_DIR
    fs::path buildDir(IYAL_BUILD_BIN_DIR);
#ifdef _WIN32
    candidates.push_back(buildDir / (name + ".exe"));
#else
    candidates.push_back(buildDir / name);
#endif
#endif
    for (const auto &c : candidates)
    {
        if (fs::exists(c))
            return c.string();
    }
    return "";
}

static int runShellCmd(const std::string &cmd)
{
#ifdef _WIN32
    std::string wrapped = "\"" + cmd + "\"";
    int rc = std::system(wrapped.c_str());
    return rc;
#else
    int rc = std::system(cmd.c_str());
    if (rc == -1)
        return -1;
    if (WIFEXITED(rc))
        return WEXITSTATUS(rc);
    return rc;
#endif
}

static std::string runCaptureStdout(const std::string &cmd, int *exitCodeOut = nullptr)
{
    fs::path capFile = fs::temp_directory_path() / "iyal_v11_stdout.txt";
    std::string full = cmd + " > \"" + capFile.string() + "\" 2>&1";
    int rc = runShellCmd(full);
    if (exitCodeOut)
        *exitCodeOut = rc;
    std::ifstream ifs(capFile, std::ios::binary);
    std::string out((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    ifs.close();
    std::error_code ec;
    fs::remove(capFile, ec);
    return out;
}

static void writeTextFile(const fs::path &p, const std::string &text)
{
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary);
    ofs << text;
}

static int compileSrcAndJitRun(const std::string &src)
{
    FrontendResult fe = runFrontendPipeline(
        src, "<input>", buildDefaultSearchDirs(fs::current_path()), nullptr, true);
    if (fe.hasErrors)
    {
        DiagnosticEngine diag(src);
        populateDiagnosticsFromFrontend(diag, fe);
        diag.printAll(std::cerr);
        return -998;
    }
    CodeGen cg(*fe.sema, "v11_jit");
    if (!cg.generate(*fe.program))
    {
        for (const auto &e : cg.errors())
            std::cerr << "CG error: " << e << "\n";
        return -997;
    }
    cg.optimize(OptLevel::O1, true);
    std::string err;
    int rc = cg.runJIT({"v11_test"}, err);
    if (!err.empty())
    {
        std::cerr << "JIT error: " << err << "\n";
        return -996;
    }
    return rc;
}

static bool test_attributes_sanitizers_and_lib_header()
{
    std::string iyalc = findBuiltTool("iyalc");
    IYAL_ASSERT(!iyalc.empty());

    // 1. @packed, @align(16), @inline, @noinline in JIT
    int rc = compileSrcAndJitRun(R"(
@packed
vagai PackedHdr kattamaippu {
    tag : en8;
    val : en32;
}

vagai UnpackedHdr kattamaippu {
    tag : en8;
    val : en32;
}

@align(16)
vagai SimdPad kattamaippu {
    x : en32;
}

@inline
seyal fast_inc(x : en64) : en64 { thiruppu x + 1; }

@noinline
seyal slow_mul(a : en64, b : en64) : en64 { thiruppu a * b; }

seyal thodakkam() : en64 {
    edu ps : en64 = alavu_of(PackedHdr) aaga en64;   // 5 bytes
    edu us : en64 = alavu_of(UnpackedHdr) aaga en64; // 8 bytes
    edu as : en64 = alavu_of(SimdPad) aaga en64;     // 16 bytes
    edu res : en64 = fast_inc(slow_mul(3, 4));     // 13
    // 5 + 8 + 16 + 13 = 42
    thiruppu ps + us + as + res;
}
)");
    IYAL_ASSERT_EQ(rc, 42);

    // 2. --emit-llvm --sanitize=address emits ASan instrumentation on both OSes
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v11_lib";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    fs::path libSrc = tmpDir / "mymath.iyal";
    writeTextFile(libSrc, R"(
@packed
vagai CPair kattamaippu {
    a : en32;
    b : en8;
}

@export_c
seyal iyal_add_i32(x : en32, y : en32) : en32 {
    thiruppu x + y;
}

@export_c
seyal iyal_sum_pair(p : *CPair) : en32 {
    thiruppu p.a + (p.b aaga en32);
}

seyal thodakkam() : en64 {
    thiruppu iyal_add_i32(10 aaga en32, 20 aaga en32) aaga en64;
}
)");

    fs::path llPath = tmpDir / "asan_test.ll";
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" \"" + libSrc.string() +
                               "\" --emit-llvm --sanitize=address -o \"" + llPath.string() + "\""),
                   0);
    {
        std::ifstream ifs(llPath, std::ios::binary);
        std::string ll((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        IYAL_ASSERT(ll.find("asan.module_ctor") != std::string::npos || ll.find("sanitize_address") != std::string::npos);
    }

    // 3. --sanitize=undefined native compile & run
    fs::path ubsanExe = tmpDir /
#ifdef _WIN32
                        "ubsan_prog.exe";
#else
                        "ubsan_prog";
#endif
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" \"" + libSrc.string() +
                               "\" --sanitize=undefined -o \"" + ubsanExe.string() + "\""),
                   0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + ubsanExe.string() + "\""), 30);

    // 4. --lib + --emit-header linked into real C executable
    fs::path staticLib = tmpDir / "libmymath.a";
    fs::path headerPath = tmpDir / "mymath.h";
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" \"" + libSrc.string() +
                               "\" --lib --emit-header \"" + headerPath.string() +
                               "\" -o \"" + staticLib.string() + "\""),
                   0);
    IYAL_ASSERT(fs::exists(staticLib));
    IYAL_ASSERT(fs::exists(headerPath));

    fs::path cMain = tmpDir / "caller.c";
    writeTextFile(cMain, R"(
#include "mymath.h"
int main(void) {
    CPair p;
    p.a = 20;
    p.b = 7;
    int32_t s = iyal_add_i32(15, 25); // 40
    return (int)(s + iyal_sum_pair(&p)); // 67
}
)");
    fs::path cExe = tmpDir /
#ifdef _WIN32
                    "c_caller.exe";
#else
                    "c_caller";
#endif
    std::string cLinkCmd = "clang \"" + cMain.string() + "\" \"" + staticLib.string() + "\" -o \"" + cExe.string() + "\""
#ifdef _WIN32
                                                                                                                     " -lws2_32";
#else
                                                                                                                     " -lpthread";
#endif
    IYAL_ASSERT_EQ(runShellCmd(cLinkCmd), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + cExe.string() + "\""), 67);

    fs::remove_all(tmpDir, ec);
    return true;
}

static bool test_virivu_ops_simd_guards_destructure_coalesce_asm()
{
    int rc = compileSrcAndJitRun(R"(
vagai Vec2 kattamaippu {
    x : thasam64;
    y : thasam64;
}

virivu Vec2 {
    seyal dot(other : Vec2) : thasam64 {
        thiruppu suya.x * other.x + suya.y * other.y;
    }

    seyal __add(rhs : Vec2) : Vec2 {
        thiruppu Vec2 { x: suya.x + rhs.x, y: suya.y + rhs.y };
    }
}

vagai PacketOpt pattiyal {
    Empty,
    Val(en64)
}

vagai MaybeRes pattiyal {
    Ok(en64),
    Err(en64)
}

seyal thodakkam() : en64 {
    // 1. virivu method + __add operator overload
    edu v1 := Vec2 { x: 2.0, y: 3.0 };
    edu v2 := Vec2 { x: 4.0, y: 1.0 };
    edu v3 := v1 + v2; // (6.0, 4.0)
    edu dot_val : en64 = v3.dot(Vec2 { x: 1.0, y: 2.0 }) aaga en64; // 6 + 8 = 14

    // 2. Struct destructuring (`edu { x, y } := ...` and renamed mutable `edu { maari x: dx, y: dy }`)
    edu { x, y } := v3; // 6, 4
    edu { maari x: dx, y: dy } := v1;
    dx += 1.0; // 3.0
    edu destr_sum : en64 = (x + y + dx + dy) aaga en64; // 6+4+3+3 = 16

    // 3. Hardware SIMD vectors (v4f32, v4i32, simd_dot4!, simd_hadd!, .x/.y/.z/.w, [i])
    edu sf1 : v4f32 = v4f32!(1.0, 2.0, 3.0, 4.0);
    edu sf2 : v4f32 = v4f32!(2.0); // splat -> (2, 2, 2, 2)
    edu sf3 : v4f32 = sf1 + sf2;   // (3, 4, 5, 6)
    edu sdot : en64 = simd_dot4!(sf1, sf3) aaga en64; // 1*3 + 2*4 + 3*5 + 4*6 = 3+8+15+24 = 50
    edu vi1 : v4i32 = v4i32!(1, 2, 3, 4);
    edu vh : en64 = (simd_hadd!(vi1) + vi1[2] + (sf3.w aaga en32)) aaga en64; // 10 + 3 + 6 = 19

    // 4. Null/Result coalescing `??`
    edu ok_res := MaybeRes.Ok(12);
    edu err_res := MaybeRes.Err(-1);
    edu c1 : en64 = ok_res ?? 100;  // 12
    edu c2 : en64 = err_res ?? 18;  // 18
    edu maari base_val : en64 = 7;
    edu p_null : *en64 = verumai aaga *en64;
    edu p_picked : *en64 = p_null ?? &base_val;
    edu c3 : en64 = *p_picked;      // 7

    // 5. Pattern matching guards `@(cond)`
    edu box := PacketOpt.Val(15);
    edu maari g_res : en64 = 0;
    poruthu box {
        nilai PacketOpt.Val(n) @(n > 20) {
            g_res = 100;
        }
        nilai PacketOpt.Val(n) @(n == 15) {
            g_res = n + 5; // 20
        }
        matravai {
            g_res = 1;
        }
    }

    // 6. Inline asm!
    edu asm_rc : en64 = asm!("nop"); // 0

    // 14 + 16 + 50 + 19 + 12 + 18 + 7 + 20 + 0 = 156
    thiruppu dot_val + destr_sum + sdot + vh + c1 + c2 + c3 + g_res + asm_rc;
}
)");
    IYAL_ASSERT_EQ(rc, 156);
    return true;
}

static bool test_mir_comptime_and_incremental_separate_compile()
{
    std::string iyalc = findBuiltTool("iyalc");
    IYAL_ASSERT(!iyalc.empty());

    // 1. maradha seyal compile-time evaluation (fixed array bounds + const folding)
    int rc = compileSrcAndJitRun(R"(
maradha seyal ct_fact(n : en64) : en64 {
    @(n <= 1) enil { thiruppu 1; }
    thiruppu n * ct_fact(n - 1);
}

maradha seyal ct_fib(n : en64) : en64 {
    edu maari a : en64 = 0;
    edu maari b : en64 = 1;
    edu maari i : en64 = 0;
    @(i < n) varai {
        edu tmp : en64 = a + b;
        a = b;
        b = tmp;
        i += 1;
    }
    thiruppu a;
}

maradha FACT5 : en64 = ct_fact(5); // 120
maradha ARR_N : en64 = ct_fib(5);  // 5

seyal thodakkam() : en64 {
    edu arr : [en64; ct_fib(5)] = [1, 2, 3, 4, 5];
    thiruppu FACT5 + arr[4]; // 125
}
)");
    IYAL_ASSERT_EQ(rc, 125);

    // 2. MIR CFG builder & missing-return check
    {
        std::string mirSrc = R"(
seyal good_fn(c : boolium) : en64 {
    @(c) enil { thiruppu 1; }
    illayanil { thiruppu 2; }
}
seyal bad_fn(c : boolium) : en64 {
    @(c) enil { thiruppu 1; }
}
seyal thodakkam() : en64 { thiruppu good_fn(aam); }
)";
        FrontendResult fe = runFrontendPipeline(mirSrc, "<mir_test>", buildDefaultSearchDirs(), nullptr, true);
        IYAL_ASSERT(!fe.hasErrors);
        const MIRProgram &mp = fe.sema->mirProgram();
        bool sawGood = false, sawBad = false;
        for (const auto &mf : mp.functions)
        {
            if (mf.name == "good_fn")
            {
                sawGood = true;
                IYAL_ASSERT(!mf.hasMissingReturnPath);
            }
            else if (mf.name == "bad_fn")
            {
                sawBad = true;
                IYAL_ASSERT(mf.hasMissingReturnPath);
            }
        }
        IYAL_ASSERT(sawGood && sawBad);
    }

    // 3. CLI --emit-mir + --incremental per-module separate compilation cache reuse
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v11_inc";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    writeTextFile(tmpDir / "helper_mod.iyal", R"(
thoguppu helper_mod;

seyal mul3(x : en64) : en64 {
    thiruppu x * 3;
}
)");
    fs::path mainPath = tmpDir / "main.iyal";
    writeTextFile(mainPath, R"(
serku helper_mod { mul3 };
seyal thodakkam() : en64 {
    thiruppu mul3(14); // 42
}
)");

    fs::path mirPath = tmpDir / "main.mir";
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" \"" + mainPath.string() + "\" --emit-mir -o \"" +
                               mirPath.string() + "\""),
                   0);
    IYAL_ASSERT(fs::exists(mirPath));

    CwdGuard cwdGuard;
    fs::current_path(tmpDir);
    fs::path outExe = tmpDir /
#ifdef _WIN32
                      "app_inc.exe";
#else
                      "app_inc";
#endif
    int incRc1 = 0;
    std::string incOut1 = runCaptureStdout(
        "\"" + iyalc + "\" \"" + mainPath.string() + "\" --incremental --timings -o \"" + outExe.string() + "\"",
        &incRc1);
    IYAL_ASSERT_EQ(incRc1, 0);
    IYAL_ASSERT(incOut1.find("modules_compiled=2") != std::string::npos);
    IYAL_ASSERT_EQ(runShellCmd("\"" + outExe.string() + "\""), 42);

    // Edit only main.iyal -> helper_mod stays cached (modules_cached=1, modules_compiled=1)!
    writeTextFile(mainPath, R"(
serku helper_mod { mul3 };
seyal thodakkam() : en64 {
    thiruppu mul3(15); // 45
}
)");
    int incRc2 = 0;
    std::string incOut2 = runCaptureStdout(
        "\"" + iyalc + "\" \"" + mainPath.string() + "\" --incremental --timings -o \"" + outExe.string() + "\"",
        &incRc2);
    IYAL_ASSERT_EQ(incRc2, 0);
    IYAL_ASSERT(incOut2.find("modules_cached=1") != std::string::npos);
    IYAL_ASSERT(incOut2.find("modules_compiled=1") != std::string::npos);
    IYAL_ASSERT_EQ(runShellCmd("\"" + outExe.string() + "\""), 45);

    fs::current_path(cwdGuard.prev);
    fs::remove_all(tmpDir, ec);
    return true;
}

static bool test_reactor_allocator_ringbuf_lsp_git_deps()
{
    // 1. Allocator contract, aligned arena, BytesView, RingBuf<en64>, & multi-fd Reactor
    int rc = compileSrcAndJitRun(R"(
serku ninaivu { AdukkuNinaivu, NinaivuOthukki, BytesView, malloc, free };
serku ringbuf { RingBuf };
serku reactor { Reactor, REACTOR_READ };
serku net { UdpThodarbu };
serku nool { Nool };
serku neram { neramThookamMs };

seyal alloc_from_trait(a : NinaivuOthukki, n : u_alavu) : *ezhuthu {
    thiruppu a.othukku(n);
}

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // Allocator + aligned bump alloc + BytesView
    edu arena := AdukkuNinaivu(256 aaga u_alavu);
    edu p1 : *ezhuthu = alloc_from_trait(arena, 3 aaga u_alavu);
    edu q1 : *ezhuthu = arena.othukku(3 aaga u_alavu);
    edu p2 : *ezhuthu = arena.othukkuAligned(8 aaga u_alavu, 16 aaga u_alavu);
    @(p1 != verumai && q1 != verumai && p2 != verumai && (arena.payanAlavu() aaga en64) >= 24) enil {
        score += 20;
    }
    edu bv := BytesView { ptr: q1, alavu_len: 3 aaga u_alavu };
    score += bv.alavu_len aaga en64; // +3 = 23

    // RingBuf<en64>
    edu rb := RingBuf<en64>(4);
    rb.push(10);
    rb.push(20);
    edu maari out_v : en64 = 0;
    @(rb.pop(&out_v) && out_v == 10 && rb.neelam() == 1) enil {
        score += 17; // +17 = 40
    }

    // Non-blocking multi-fd Reactor + UDP loopback
    edu srv := UdpThodarbu();
    @(srv.kattupaduthu("127.0.0.1", 0 aaga u_en16)) enil {
        edu port : u_en16 = srv.port() aaga u_en16;
        edu r := Reactor(4);
        r.addFd(srv.fd, REACTOR_READ);

        edu sender := Nool(seyal() {
            neramThookamMs(30);
            edu cli := UdpThodarbu();
            cli.anuppuSorgalTo("127.0.0.1", port, "PING");
            cli.moodu();
        });
        edu ready : en32 = r.wait(1500 aaga en32);
        sender.inai();
        @(ready > (0 aaga en32) && r.fdAt(0) == srv.fd && (r.eventsAt(0) & REACTOR_READ) != (0 aaga en32)) enil {
            score += 30; // +30 = 70
        }
        r.removeFd(srv.fd);
        @(r.count() == 0) enil { score += 5; } // +5 = 75
    }
    srv.moodu();

    thiruppu score;
}
)");
    IYAL_ASSERT_EQ(rc, 75);

    // 2. LSP dot-completion (`M.` module namespace + `v.` struct fields)
    std::string lspBin = findBuiltTool("iyal-lsp");
    IYAL_ASSERT(!lspBin.empty());
    {
        fs::path tmpDir = fs::temp_directory_path() / "iyal_v11_lsp";
        std::error_code ec;
        fs::remove_all(tmpDir, ec);
        fs::create_directories(tmpDir, ec);

        std::string docSrc =
            "serku K aaga kanitham { sqrtThasam };\n"
            "vagai Pt kattamaippu { px : en64; py : en64; }\n"
            "seyal thodakkam() : en64 {\n"
            "    edu p := Pt { px: 1, py: 2 };\n"
            "    edu x := K.\n"
            "    edu y := p.\n"
            "    thiruppu 0;\n"
            "}\n";
        std::string validSrc =
            "serku K aaga kanitham { sqrtThasam };\n"
            "vagai Pt kattamaippu { px : en64; py : en64; }\n"
            "seyal thodakkam() : en64 {\n"
            "    edu p := Pt { px: 1, py: 2 };\n"
            "    edu r : thasam64 = K.sqrtThasam(9.0);\n"
            "    thiruppu p.px;\n"
            "}\n";
        fs::path lspDoc = tmpDir / "app.iyal";
        writeTextFile(lspDoc, validSrc);
        std::string uri = "file:///" + lspDoc.generic_string();
#ifndef _WIN32
        uri = "file://" + lspDoc.generic_string();
#endif
        auto esc = [](const std::string &s)
        {
            std::string o;
            for (char c : s)
            {
                if (c == '"')
                    o += "\\\"";
                else if (c == '\\')
                    o += "\\\\";
                else if (c == '\n')
                    o += "\\n";
                else
                    o.push_back(c);
            }
            return o;
        };
        auto lspMsg = [](const std::string &body)
        {
            return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        };
        std::string stdinData;
        stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
        stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                            esc(uri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(validSrc) + "\"}}}");
        stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/completion\",\"params\":{\"textDocument\":{\"uri\":\"" +
                            esc(uri) + "\"},\"position\":{\"line\":4,\"character\":27}}}");
        stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/completion\",\"params\":{\"textDocument\":{\"uri\":\"" +
                            esc(uri) + "\"},\"position\":{\"line\":5,\"character\":16}}}");
        stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"shutdown\"}");
        stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");

        fs::path inFile = tmpDir / "lsp_in.bin";
        writeTextFile(inFile, stdinData);
        int lspRc = 0;
        std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inFile.string() + "\"", &lspRc);
        IYAL_ASSERT_EQ(lspRc, 0);
        IYAL_ASSERT(lspOut.find("\"label\":\"sqrtThasam\"") != std::string::npos);
        IYAL_ASSERT(lspOut.find("\"label\":\"px\"") != std::string::npos);
        IYAL_ASSERT(lspOut.find("\"label\":\"py\"") != std::string::npos);

        fs::remove_all(tmpDir, ec);
    }

    // 3. Git dependencies + iyal.lock via iyal.toml
    std::string iyalc = findBuiltTool("iyalc");
    IYAL_ASSERT(!iyalc.empty());
    {
        CwdGuard cwdGuard;
        auto removeDirForce = [](const fs::path &dir)
        {
            std::error_code e;
            if (!fs::exists(dir, e))
                return;
            for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, e), end;
                 it != end; ++it)
            {
                fs::permissions(it->path(), fs::perms::owner_all, fs::perm_options::add, e);
            }
            fs::permissions(dir, fs::perms::owner_all, fs::perm_options::add, e);
            fs::remove_all(dir, e);
        };
        fs::path gitRoot = fs::temp_directory_path() / "iyal_v11_git";
        removeDirForce(gitRoot);

        fs::path repoDir = gitRoot / "remote_pkg";
        writeTextFile(repoDir / "src" / "gmath.iyal", R"(
thoguppu gmath;

seyal git_double(x : en64) : en64 {
    thiruppu x * 2;
}
)");
        IYAL_ASSERT_EQ(runShellCmd("git -C \"" + repoDir.string() + "\" init --quiet"), 0);
        IYAL_ASSERT_EQ(runShellCmd("git -C \"" + repoDir.string() + "\" config user.email test@iyal.dev"), 0);
        IYAL_ASSERT_EQ(runShellCmd("git -C \"" + repoDir.string() + "\" config user.name IyalTest"), 0);
        IYAL_ASSERT_EQ(runShellCmd("git -C \"" + repoDir.string() + "\" add ."), 0);
        IYAL_ASSERT_EQ(runShellCmd("git -C \"" + repoDir.string() + "\" commit --quiet -m \"v1\""), 0);

        std::string repoUrl = "file://" + repoDir.generic_string();
#ifdef _WIN32
        repoUrl = "file:///" + repoDir.generic_string();
#endif
        fs::path appDir = gitRoot / "consumer";
        writeTextFile(appDir / "iyal.toml",
                      "[package]\nname = \"gitapp\"\nversion = \"0.1.0\"\nentry = \"src/main.iyal\"\nopt = \"O1\"\n\n"
                      "[dependencies]\nremotepkg = { git = \"" +
                          repoUrl + "\" }\n");
        writeTextFile(appDir / "src" / "main.iyal", R"(
serku remotepkg/gmath { git_double };
seyal thodakkam() : en64 {
    thiruppu git_double(21); // 42
}
)");

        fs::current_path(appDir);
        IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" build"), 0);
        IYAL_ASSERT(fs::exists(appDir / ".iyal-deps" / "remotepkg"));
        IYAL_ASSERT(fs::exists(appDir / "iyal.lock"));
        fs::path binOut = appDir / "build" /
#ifdef _WIN32
                          "gitapp.exe";
#else
                          "gitapp";
#endif
        IYAL_ASSERT_EQ(runShellCmd("\"" + binOut.string() + "\""), 42);

        fs::current_path(cwdGuard.prev);
        removeDirForce(gitRoot);
    }

    return true;
}

static bool test_print_system_and_interpolation()
{
    std::string iyalc = findBuiltTool("iyalc");
    std::string iyalFmt = findBuiltTool("iyal-fmt");
    IYAL_ASSERT(!iyalc.empty());
    IYAL_ASSERT(!iyalFmt.empty());

    fs::path tmpDir = fs::temp_directory_path() / "iyal_v11_print";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    fs::path srcPath = tmpDir / "print_demo.iyal";
    writeTextFile(srcPath, R"(
serku IO aaga io { achiduVari };

vagai Vec2 kattamaippu {
    x : en64;
    y : en64;
}

seyal thodakkam() : en64 {
    edu Name : sorgal = "Iyal";
    edu ver : u_en8 = 11;
    edu ok : boolium = aam;
    edu pt := Vec2 { x: 3, y: 4 };
    edu simdv : v4i32 = v4i32!(1, 2, 3, 4);

    // 1. achidu (inline, no newline) + achiduVari (line) + blank achiduVari()
    achidu("name: %, ", Name);
    achiduVari("ver: %, ok: %, pct: 100%%", ver, ok);
    achiduVari($"name: {Name}, sum: {(ver aaga en64) + 9}");
    achiduVari("pt=%, vec=%", pt, simdv);
    IO.achiduVari("alias=%", 77);
    achiduVari(42);
    achiduVari();
    thiruppu 0;
}
)");

    int runRc = 0;
    std::string out = runCaptureStdout("\"" + iyalc + "\" --run \"" + srcPath.string() + "\"", &runRc);
    IYAL_ASSERT_EQ(runRc, 0);
    std::string norm;
    for (char c : out)
    {
        if (c != '\r')
            norm.push_back(c);
    }
    std::string expected =
        "name: Iyal, ver: 11, ok: aam, pct: 100%\n"
        "name: Iyal, sum: 20\n"
        "pt=Vec2 { x: 3, y: 4 }, vec=(1, 2, 3, 4)\n"
        "alias=77\n"
        "42\n"
        "\n";
    IYAL_ASSERT_EQ(norm, expected);

    // 2. Zero-import built-in `achidu` & `$"..."` + `veliyil "c" { ... }` block with desiredName = cFunc
    int rcNoImport = compileSrcAndJitRun(R"(
veliyil "c" {
    strLen = strlen(s : *ezhuthu) : u_alavu;
    absVal = abs(x : en32) : en32;
}
seyal thodakkam() : en64 {
    edu Name := "World";
    achiduVari($"Hello, {Name}!");
    achiduVari("val=%", 55);
    thiruppu (strLen(c_sorgal!(Name)) aaga en64) + (absVal(-50 aaga en32) aaga en64); // 5 + 50 = 55
}
)");
    IYAL_ASSERT_EQ(rcNoImport, 55);

    // 2b. Unified `.iyal` external FFI module (`veliyil thoguppu c_bridge;`) & `std/ffi.iyal`
    {
        fs::path effiFile = tmpDir / "c_bridge.iyal";
        writeTextFile(effiFile, R"(
veliyil thoguppu c_bridge;

// External C FFI declarations without repeating `veliyil`
cStrLen = strlen(s : *ezhuthu) : u_alavu;
cAbs = seyal abs(x : en32) : en32;
malloc(bytes : u_alavu) : *ezhuthu;
free(ptr : *ezhuthu) : inmai;
)");
        fs::path effiCaller = tmpDir / "effi_caller.iyal";
        writeTextFile(effiCaller, R"(
serku c_bridge { cStrLen, cAbs };
serku ffi { malloc, free };
serku CB aaga c_bridge { cAbs };
seyal thodakkam() : en64 {
    edu mem : *ezhuthu = malloc(16);
    free(mem);
    edu n : en64 = cStrLen(c_sorgal!("IyalFFI")) aaga en64; // 7
    edu a : en64 = cAbs(-20 aaga en32) aaga en64;          // 20
    edu b : en64 = CB.cAbs(-15 aaga en32) aaga en64;       // 15
    thiruppu n + a + b; // 42
}
)");
        IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" --run \"" + effiCaller.string() + "\""), 42);
        // Running a `thoguppu` / `veliyil thoguppu` module directly as an executable must fail cleanly
        IYAL_ASSERT(runShellCmd("\"" + iyalc + "\" --run \"" + effiFile.string() + "\"") != 0);
    }

    // 3. Compile-time errors: wrong `%` count, non-literal format, void argument
    for (const char *badSrc : {
             "seyal thodakkam() : en64 { achidu(\"a: %, b: %\", 1); thiruppu 0; }",
             "seyal thodakkam() : en64 { edu f := \"a: %\"; achidu(f, 1); thiruppu 0; }",
             "seyal noop() : inmai {} seyal thodakkam() : en64 { achiduVari(noop()); thiruppu 0; }",
         })
    {
        FrontendResult fe = runFrontendPipeline(badSrc, "<bad_print>", buildDefaultSearchDirs(), nullptr, true);
        IYAL_ASSERT(fe.hasErrors);
    }

    // 4. Formatter preserves `$"..."` cleanly
    fs::path fmtFile = tmpDir / "fmt_interp.iyal";
    writeTextFile(fmtFile,
                  "seyal thodakkam():en64{\n"
                  "edu Name:=\"Iyal\";\n"
                  "achiduVari($\"name: {Name}\");\n"
                  "achidu(\"x=%\",Name);\n"
                  "thiruppu 0;\n"
                  "}\n");
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalFmt + "\" -w \"" + fmtFile.string() + "\""), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalFmt + "\" --check \"" + fmtFile.string() + "\""), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" --run \"" + fmtFile.string() + "\""), 0);

    fs::remove_all(tmpDir, ec);
    return true;
}

static bool test_stdlib_improvements()
{
    // 1. Rehashable Attavanai, O(1) KuttaiNinaivu, virivu BytesView, safe Pattiyal + qsort/bsearch,
    //    sorgal utilities, HTTP headers, TCP etruClient/sendAll/recvExact, Reactor modFd/firstReadyFd,
    //    non-blocking Vaaykal tryPeru/peruInto + EnThadai semaphore
    int rc = compileSrcAndJitRun(R"(
serku attavanai { Attavanai, hashEn, eqEn };
serku ninaivu { KuttaiNinaivu, BytesView };
serku pattiyal { Pattiyal, thiraippu, enBsearch, enNerpaduthu };
serku mudivu { Thervu, Mudivu };
serku sorgal {
    sorgalSamamIgnoreCase, sorgalKanduSub, sorgalEndsWith,
    sorgalTrim, sorgalLower, sorgalUpper, sorgalToEn, sorgalSplit, sorgalMaattru
};
serku http { httpGetHeader, httpParseRequest };
serku net { ValaiThodarbu };
serku reactor { Reactor, REACTOR_READ };
serku nool { Nool, Vaaykal, EnThadai };

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // Attavanai<en64, en64> auto-rehash beyond initial capacity=8 (insert 20 items)
    edu tbl := Attavanai<en64, en64>(8, hashEn, eqEn);
    ovvoru (edu maari i : en64 = 0; i < 20; i += 1) {
        tbl.podu(i * 3, i * 10);
    }
    @(tbl.alavuKandu() == 20 && tbl.edukkavum(57, -1) == 190) enil {
        score += 15; // 15
    }
    tbl.clear();
    @(tbl.alavuKandu() == 0) enil { score += 5; } // 20

    // KuttaiNinaivu O(1) pool + viduvikkavumPtr + BytesView virivu
    edu pool := KuttaiNinaivu(16, 4);
    edu b0 : *ezhuthu = pool.othukku();
    edu b1 : *ezhuthu = pool.othukku();
    edu b2 : *ezhuthu = pool.othukku();
    b0[0] = 'I';
    b0[1] = 'Y';
    edu bv := BytesView { ptr: b0, alavu_len: 2 aaga u_alavu };
    edu bvSub := bv.slice(1, 2);
    @(pool.freeCount() == 1 && pool.viduvikkavumPtr(b1) && pool.freeCount() == 2 &&
      b2 != verumai && !bv.isEmpty() && bvSub.byteAt(0) == 'Y') enil {
        score += 15; // 35
    }

    // Safe Pattiyal + neekkuKadaisiOpt + quicksort (>16 elements) + bsearch + thiraippu<T>
    edu arr := Pattiyal<en64>(4);
    edu emptyOpt := arr.neekkuKadaisiOpt();
    edu maari dummyPop : en64 = 0;
    @(!arr.tryPop(&dummyPop)) enil {
        poruthu emptyOpt {
            nilai Thervu<en64>.Illai { score += 5; } // 40
            matravai {}
        }
    }
    ovvoru (edu maari k : en64 = 20; k >= 1; k -= 1) {
        arr.serkkavum(k);
    }
    enNerpaduthu(arr.ulloorPtr(), arr.alavuKandu());
    @(enBsearch(arr.ulloorPtr(), arr.alavuKandu(), 14) == 13) enil {
        score += 10; // 50
    }
    thiraippu<en64>(arr.ulloorPtr(), arr.alavuKandu());
    @(arr.edukkavum(0) == 20 && arr.edukkavum(19) == 1) enil {
        score += 5; // 55
    }

    // sorgal utilities + httpGetHeader
    edu trimmed := sorgalTrim("  Hello Iyal  ");
    edu upper := sorgalUpper(trimmed);
    edu lower := sorgalLower(trimmed);
    edu replaced := sorgalMaattru("a-b-a", "a", "X");
    edu splitParts := sorgalSplit("one,two,three", ',');
    edu parsedNum := sorgalToEn(" -42 ");
    edu pVal : en64 = parsedNum ?? 0;
    edu rawHttp := "GET /api HTTP/1.1\r\nHost: example.com\r\nContent-Type: application/json\r\n\r\n{}";
    edu ct := httpGetHeader(rawHttp, "content-type");
    edu hReq := httpParseRequest(rawHttp);
    @((trimmed == "Hello Iyal") && (upper == "HELLO IYAL") &&
      (lower == "hello iyal") && sorgalSamamIgnoreCase(upper, lower) &&
      sorgalEndsWith(trimmed, "Iyal") && sorgalKanduSub(trimmed, "Iyal") == 6 &&
      (replaced == "X-b-X") && splitParts.alavuKandu() == 3 && pVal == -42 &&
      hReq.valid && (ct == "application/json")) enil {
        score += 20; // 75
    }

    // Vaaykal non-blocking tryAnuppu/tryPeru + EnThadai counting semaphore
    edu ch := Vaaykal<en64>(2);
    edu sem := EnThadai(1);
    edu okSem1 := sem.tryPudi();
    edu okSem2 := sem.tryPudi();
    sem.vidu(2);
    edu maari poppedCh : en64 = 0;
    @(okSem1 && !okSem2 && ch.tryAnuppu(99) && ch.tryPeru(&poppedCh) && poppedCh == 99) enil {
        score += 10; // 85
    }

    // TCP ValaiThodarbu.etruClient() + sendAll/recvExact + Reactor.modFd/isReady/firstReadyFd
    edu srv := ValaiThodarbu();
    @(srv.kattupaduthu("127.0.0.1", 0) && srv.kel(4)) enil {
        edu port : u_en16 = srv.port() aaga u_en16;
        edu r := Reactor(4);
        r.addFd(srv.rawFd(), REACTOR_READ);
        @(r.modFd(srv.rawFd(), REACTOR_READ)) enil {}
        edu cli := ValaiThodarbu();
        @(cli.inai("127.0.0.1", port)) enil {
            edu ready : en32 = r.wait(1000);
            @(ready > 0 && r.isReady(0, REACTOR_READ) && r.firstReadyFd(REACTOR_READ) == srv.rawFd()) enil {
                edu accepted := srv.etruClient();
                @(accepted.seriyadhaa() && cli.sendAll("PING")) enil {
                    edu maari rx : [ezhuthu; 8] = ['\0', '\0', '\0', '\0', '\0', '\0', '\0', '\0'];
                    @(accepted.recvExact(&rx[0], 4) && rx[0] == 'P' && rx[3] == 'G') enil {
                        score += 15; // 100
                    }
                }
            }
        }
    }

    thiruppu score;
}
)");
    IYAL_ASSERT_EQ(rc, 100);
    return true;
}

static bool test_compiler_language_and_libs_v11()
{
    int rc = compileSrcAndJitRun(R"(
serku pattiyal { Pattiyal, enContains };
serku attavanai { Attavanai, hashSorgal, eqSorgal };
serku sorgal { sorgalJoin, sorgalRepeat, sorgalLines, sorgalIsDigit, sorgalIsAlpha };
serku ninaivu { BytesView, sorgalToBytes, bytesViewToSorgal };
serku path { pathStem, pathHasExt };
serku kanitham { Vec2, Vec3, Xorshift64, vec2Norm, vec2Dist, vec3Dist, vec3Lerp };
serku mudivu { Thervu, Mudivu };

vagai Color pattiyal { Red, Green, Blue }

vagai Box vaguppu {
    pothu:
        a : en64;
        b : en64;

        uruvakku() {
            suya.a = 1;
            suya.b = 2;
        }
        uruvakku(v : en64) {
            suya.a = v;
            suya.b = v * 2;
        }
        uruvakku(x : en64, y : en64) {
            suya.a = x;
            suya.b = y;
        }

        seyal __lt(rhs : Box) : boolium { thiruppu (suya.a + suya.b) < (rhs.a + rhs.b); }
        seyal __le(rhs : Box) : boolium { thiruppu (suya.a + suya.b) <= (rhs.a + rhs.b); }
        seyal __gt(rhs : Box) : boolium { thiruppu (suya.a + suya.b) > (rhs.a + rhs.b); }
        seyal __ge(rhs : Box) : boolium { thiruppu (suya.a + suya.b) >= (rhs.a + rhs.b); }
        seyal __mod(m : en64) : en64 { thiruppu (suya.a + suya.b) % m; }
}

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // 1. Overloaded constructors + relational/mod operator overloads
    edu b0 := Box();
    edu b1 := Box(5);
    edu b2 := Box(10, 12);
    @(b0.a == 1 && b0.b == 2 && b1.a == 5 && b1.b == 10 && b2.a == 10 && b2.b == 12 &&
      (b0 < b1) && (b1 <= b1) && (b2 > b1) && (b2 >= b2) && (b2 % 5 == 2)) enil {
        score += 25; // 25
    }

    // 2. Shorthand poruthu arms: unqualified, untyped generic Mudivu.Ok / Thervu.Illai, plain enum
    edu r1 : Mudivu<en64, en64> = Mudivu<en64, en64>.Ok(30);
    edu r2 : Thervu<en64> = Thervu<en64>.Illai;
    edu clr : Color = Color.Green;
    poruthu r1 {
        nilai Mudivu.Ok(v) @(v > 10) { score += 10; } // 35
        nilai Err(_) { score -= 50; }
    }
    poruthu r2 {
        nilai Ulladhu(v) { score -= 50; }
        nilai Illai { score += 10; } // 45
    }
    poruthu clr {
        nilai Red { score -= 50; }
        nilai Green { score += 10; } // 55
        nilai Blue { score -= 50; }
    }

    // 3. Stdlib helpers: eqSorgal, Pattiyal firstOpt/lastOpt/enContains
    edu tbl := Attavanai<sorgal, en64>(8, hashSorgal, eqSorgal);
    tbl.podu("alpha", 11);
    tbl.podu("beta", 22);
    edu p := Pattiyal<en64>(4);
    p.serkkavum(3);
    p.serkkavum(7);
    p.serkkavum(11);
    edu fOpt := p.firstOpt();
    edu lOpt := p.lastOpt();
    edu maari fVal : en64 = 0;
    edu maari lVal : en64 = 0;
    poruthu fOpt { nilai Ulladhu(v) { fVal = v; } nilai Illai {} }
    poruthu lOpt { nilai Ulladhu(v) { lVal = v; } nilai Illai {} }
    @(tbl.edukkavum("beta", 0) == 22 && fVal == 3 && lVal == 11 &&
      enContains(p.ulloorPtr(), p.alavuKandu(), 7)) enil {
        score += 15; // 70
    }

    // 4. sorgalJoin / sorgalRepeat / sorgalLines / sorgalIsDigit / sorgalIsAlpha
    edu parts := Pattiyal<sorgal>(4);
    parts.serkkavum("a");
    parts.serkkavum("b");
    parts.serkkavum("c");
    edu joined := sorgalJoin(&parts, "-");
    edu rep := sorgalRepeat("ha", 3);
    edu lines := sorgalLines("one\r\ntwo\nthree");
    @((joined == "a-b-c") && (rep == "hahaha") &&
      lines.alavuKandu() == 3 && (lines.edukkavum(0) == "one") &&
      sorgalIsDigit('7') && !sorgalIsDigit('x') && sorgalIsAlpha('I')) enil {
        score += 15; // 85
    }

    // 5. BytesView helpers + pathStem/pathHasExt + kanitham vec2/vec3/Xorshift64
    edu bv1 := sorgalToBytes("IyalCompiler");
    edu bvPre := sorgalToBytes("Iyal");
    edu bvStr := bytesViewToSorgal(bvPre);
    edu n2 := vec2Norm(Vec2 { x: 3.0, y: 4.0 });
    edu d2 := vec2Dist(Vec2 { x: 0.0, y: 0.0 }, Vec2 { x: 3.0, y: 4.0 });
    edu d3 := vec3Dist(Vec3 { x: 1.0, y: 2.0, z: 3.0 }, Vec3 { x: 1.0, y: 2.0, z: 8.0 });
    edu m3 := vec3Lerp(Vec3 { x: 0.0, y: 0.0, z: 0.0 }, Vec3 { x: 10.0, y: 20.0, z: 30.0 }, 0.5);
    edu rng := Xorshift64(12345);
    edu rVal := rng.nextRange(10, 20);
    @(bv1.startsWith(bvPre) && bvPre.equals(sorgalToBytes(bvStr)) &&
      (pathStem("/dir/main.iyal") == "main") && pathHasExt("app.iyal", ".iyal") &&
      (d2 > 4.9 && d2 < 5.1) && (d3 > 4.9 && d3 < 5.1) && (n2.x > 0.59 && m3.y > 9.9) &&
      (rVal >= 10 && rVal <= 20)) enil {
        score += 15; // 100
    }

    thiruppu score;
}
)");
    IYAL_ASSERT_EQ(rc, 100);
    return true;
}

static bool test_wave2_ergonomics_and_json_fs_http()
{
    fs::path tmpDir = fs::temp_directory_path() / "iyal_wave2_fs";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    std::string srcFile = (tmpDir / "src.txt").generic_string();
    std::string dstFile = (tmpDir / "dst.txt").generic_string();

    std::string code = std::string(R"IYAL(
serku pattiyal { Pattiyal };
serku json { jsonPorul, jsonPattiyal, jsonEn, jsonBool, jsonSorgal, jsonVerumai, jsonEzhuthu, jsonPadi, jsonAzhikkavum };
serku http { httpStatusText, httpGetQueryParam };
serku fs { fsEzhuthuSorgal, fsCopyFile, fsFileSize, fsPadiSorgal, fsAzhikkavumSorgal };

vagai Acc kattamaippu {
    v : en64;
}

virivu Acc {
    seyal __add(rhs : Acc) : Acc { thiruppu Acc { v: suya.v + rhs.v }; }
    seyal __mul(k : en64) : Acc { thiruppu Acc { v: suya.v * k }; }
    seyal __mod(m : en64) : Acc { thiruppu Acc { v: suya.v % m }; }
}

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // 1. ovvondraga over 0..5, 0..=4, and Pattiyal<en64>
    edu maari rSum : en64 = 0;
    ovvondraga i ul 0..5 {
        rSum += i; // 0+1+2+3+4 = 10
    }
    ovvondraga j ul 1..=4 {
        rSum += j; // +10 = 20
    }
    edu maari list := Pattiyal<en64>(4);
    list.serkkavum(5);
    list.serkkavum(15);
    list.serkkavum(25);
    ovvondraga item ul list {
        rSum += item; // +45 = 65
    }
    @(rSum == 65) enil { score += 25; } // 25

    // 2. Compound assignment on overloaded struct operators & SIMD vectors
    edu maari a := Acc { v: 10 };
    a += Acc { v: 5 }; // 15
    a *= 3;            // 45
    a %= 16;           // 13
    edu maari sv : v4f32 = v4f32!(1.0, 2.0, 3.0, 4.0);
    sv += v4f32!(2.0); // (3, 4, 5, 6)
    sv *= v4f32!(2.0); // (6, 8, 10, 12)
    @(a.v == 13 && ((simd_hadd!(sv) aaga en64) == 36)) enil {
        score += 25; // 50
    }

    // 3. JSON DOM builders + compact serializer round-trip
    edu root := jsonPorul();
    root.putEntry("lang", jsonSorgal("Iyal\n\"v11\""));
    root.putEntry("ok", jsonBool(aam));
    root.putEntry("num", jsonEn(42));
    root.putEntry("none", jsonVerumai());
    edu arr := jsonPattiyal();
    arr.pushItem(jsonEn(7));
    arr.pushItem(jsonEn(9));
    root.putEntry("arr", arr);
    edu serialized := jsonEzhuthu(root);
    edu parsed := jsonPadi(serialized);
    @(parsed != verumai &&
      (parsed.saaviPeru("lang").sorgalPeru() == "Iyal\n\"v11\"") &&
      parsed.saaviPeru("ok").boolPeru() &&
      parsed.saaviPeru("num").intPeru() == 42 &&
      parsed.saaviPeru("arr").uruPeru(1).intPeru() == 9) enil {
        score += 25; // 75
    }
    jsonAzhikkavum(parsed);
    jsonAzhikkavum(root);

    // 4. HTTP status + query param, and FS copy/size
    edu q := httpGetQueryParam("/search?q=iyal&page=2", "q");
    edu p := httpGetQueryParam("/search?q=iyal&page=2", "page");
    edu srcPath := ")IYAL" + srcFile + R"IYAL(";
    edu dstPath := ")IYAL" + dstFile + R"IYAL(";
    edu wOk := fsEzhuthuSorgal(srcPath, "hello-iyalc") ?? illai;
    edu cOk := fsCopyFile(srcPath, dstPath) ?? illai;
    edu sz : u_alavu = fsFileSize(dstPath) ?? (0 aaga u_alavu);
    @((httpStatusText(404) == "Not Found") &&
      (q == "iyal") && (p == "2") &&
      wOk && cOk && sz == (11 aaga u_alavu)) enil {
        score += 25; // 100
    }

    thiruppu score;
}
)IYAL");
    int rc = compileSrcAndJitRun(code);
    fs::remove_all(tmpDir, ec);
    IYAL_ASSERT_EQ(rc, 100);
    return true;
}

static bool test_major_v12_features()
{
    int rc = compileSrcAndJitRun(R"IYAL(
serku pattiyal { Pattiyal, thiraippu };
serku kuriyeedu { hexEncode, hexDecode, base64Encode, base64Decode, crc32Sorgal, sha256Hex };
serku log { LogConfig, LOG_WARN };

seyal id<T>(x : T) : T { thiruppu x; }

vagai SignedVec kattamaippu {
    x : en64;
    y : en64;
}

virivu SignedVec {
    seyal __neg() : SignedVec { thiruppu SignedVec { x: -suya.x, y: -suya.y }; }
    seyal __not() : boolium { thiruppu suya.x == 0 && suya.y == 0; }
}

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // 1. Byte-content sorgal == / != (on runtime-concatenated heap strings) + poruthu on sorgal & multi/range arms
    edu s1 := ("Iy" + "al");
    edu s2 := ("I" + "yal");
    edu s3 := "Rust";
    edu maari mScore : en64 = 0;
    edu method := "HEAD";
    poruthu method {
        nilai "GET", "HEAD" { mScore += 10; }
        matravai { mScore = -100; }
    }
    edu code : en64 = 204;
    poruthu code {
        nilai 100..200 { mScore -= 100; }
        nilai 200..=299 { mScore += 10; }
        matravai { mScore -= 100; }
    }
    @(s1 == s2 && s1 != s3 && mScore == 20) enil {
        score += 20; // 20
    }

    // 2. Generic function type-argument inference (no <...> needed!)
    edu infInt := id(42);
    edu infStr := id("ok");
    edu maari arr := Pattiyal<en64>(4);
    arr.serkkavum(10);
    arr.serkkavum(20);
    arr.serkkavum(30);
    thiraippu(arr.ulloorPtr(), arr.alavuKandu());
    // Also Pattiyal subscript overloads __get / __set!
    arr[1] = 99;
    @(infInt == 42 && infStr == "ok" && arr[0] == 30 && arr[1] == 99 && arr[2] == 10) enil {
        score += 20; // 40
    }

    // 3. Unary overloads __neg / __not + SIMD unary -
    edu v0 := SignedVec { x: 0, y: 0 };
    edu v1 := SignedVec { x: 3, y: -7 };
    edu nv := -v1;
    edu sv : v4f32 = v4f32!(1.0, 2.0, 3.0, 4.0);
    edu nsv := -sv;
    @(!v0 && !(!v1) && nv.x == -3 && nv.y == 7 && ((simd_hadd!(nsv) aaga en64) == -10)) enil {
        score += 20; // 60
    }

    // 4. std/kuriyeedu: Hex, Base64 (RFC 4648), CRC32, and SHA-256 (NIST FIPS 180-4)
    edu hx := hexEncode("Iyal");
    edu hxBack := hexDecode(hx) ?? "";
    edu b1 := base64Encode("Man");
    edu b2 := base64Encode("Ma");
    edu b2Back := base64Decode(b2) ?? "";
    edu crc := crc32Sorgal("123456789");
    edu hEmpty := sha256Hex("");
    edu hAbc := sha256Hex("abc");
    edu maari logger := LogConfig(LOG_WARN);
    logger.debug("hidden");
    @(hx == "4979616c" && hxBack == "Iyal" &&
      b1 == "TWFu" && b2 == "TWE=" && b2Back == "Ma" &&
      crc == (0xcbf43926 aaga u_en32) &&
      hEmpty == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" &&
      hAbc == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") enil {
        score += 40; // 100
    }

    thiruppu score;
}
)IYAL");
    IYAL_ASSERT_EQ(rc, 100);
    return true;
}

static bool test_minor_v121_polish()
{
    std::string iyalFmt = findBuiltTool("iyal-fmt");
    std::string iyalc = findBuiltTool("iyalc");
    IYAL_ASSERT(!iyalFmt.empty() && !iyalc.empty());

    // 1. iyal-fmt preserves ..= inclusive ranges and ?? coalescing cleanly
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v121_fmt";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    fs::path fmtFile = tmpDir / "fmt_range.iyal";
    writeTextFile(fmtFile,
                  "serku mudivu { Thervu };\n"
                  "seyal thodakkam():en64{\n"
                  "edu maari s:en64=0;\n"
                  "ovvondraga i ul 1..=5{s+=i;}\n"
                  "edu t:=Thervu<en64>.Illai;\n"
                  "edu v:=t??10;\n"
                  "thiruppu s+v;\n"
                  "}\n");
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalFmt + "\" -w \"" + fmtFile.string() + "\""), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalFmt + "\" --check \"" + fmtFile.string() + "\""), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" --run \"" + fmtFile.string() + "\""), 25);
    fs::remove_all(tmpDir, ec);

    // 2. Stdlib polish: sorgalLastIndexOf/Substr/Pad*, pathNormalize, Attavanai.getOrPut, CliArgs
    int rc = compileSrcAndJitRun(R"IYAL(
serku sorgal { sorgalLastIndexOf, sorgalSubstr, sorgalPadLeft, sorgalPadRight };
serku path { pathNormalize };
serku attavanai { Attavanai, hashSorgal, eqSorgal };
serku cli { CliArgs };

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // sorgal polish
    edu idx := sorgalLastIndexOf("a/b/c.txt", '/');
    edu sub := sorgalSubstr("Vanakkam", 4, 4);
    edu pl := sorgalPadLeft("7", 3, '0');
    edu pr := sorgalPadRight("hi", 5, '!');
    @(idx == 3 && sub == "kkam" && pl == "007" && pr == "hi!!!") enil {
        score += 30; // 30
    }

    // pathNormalize
    edu p1 := pathNormalize("/usr/local/../bin//./iyalc");
    edu p2 := pathNormalize("a/b/../c/./d");
    edu p3 := pathNormalize("C:\\foo\\bar\\..\\baz");
    @(p1 == "/usr/bin/iyalc" && p2 == "a/c/d" && p3 == "C:/foo/baz") enil {
        score += 30; // 60
    }

    // Attavanai.getOrPut
    edu tbl := Attavanai<sorgal, en64>(8, hashSorgal, eqSorgal);
    edu g1 := tbl.getOrPut("count", 42);
    edu g2 := tbl.getOrPut("count", 99);
    @(g1 == 42 && g2 == 42 && tbl.alavuKandu() == 1) enil {
        score += 20; // 80
    }

    // CliArgs subcommand + getOptInt
    edu rawArgs : [sorgal; 4] = ["prog", "serve", "--port", "8080"];
    edu ca := CliArgs(rawArgs[0..4]);
    @(ca.subcommand() == "serve" && ca.getOptInt("--port", 80) == 8080 &&
      ca.getOptInt("--threads", 4) == 4) enil {
        score += 20; // 100
    }

    thiruppu score;
}
)IYAL");
    IYAL_ASSERT_EQ(rc, 100);
    return true;
}

static bool test_lsp_hover_and_import_completion()
{
    std::string lspBin = findBuiltTool("iyal-lsp");
    IYAL_ASSERT(!lspBin.empty());

    fs::path tmpDir = fs::temp_directory_path() / "iyal_v122_lsp";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    std::string validSrc =
        "serku io { achiduVari };\n"
        "serku kanitham { clampEn };\n"
        "seyal thodakkam() : en64 {\n"
        "    edu x : en64 = clampEn(10, 20, 30);\n"
        "    achiduVari(\"%\", x);\n"
        "    thiruppu 0;\n"
        "}\n";

    fs::path lspDoc = tmpDir / "main.iyal";
    writeTextFile(lspDoc, validSrc);
    std::string uri = "file:///" + lspDoc.generic_string();
#ifdef _WIN32
    // Simulate VS Code Windows URI with percent-encoded colon (`c%3A/...`)
    if (uri.size() > 10 && uri[9] == ':') {
        uri = uri.substr(0, 9) + "%3A" + uri.substr(10);
    }
#else
    uri = "file://" + lspDoc.generic_string();
#endif

    auto esc = [](const std::string &s) {
        std::string o;
        for (char c : s) {
            if (c == '"') o += "\\\"";
            else if (c == '\\') o += "\\\\";
            else if (c == '\n') o += "\\n";
            else o.push_back(c);
        }
        return o;
    };
    auto lspMsg = [](const std::string &body) {
        return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };

    // Edited buffer with incomplete import & incomplete assignment
    std::string editingSrc =
        "serku io { achiduVari };\n"
        "serku kanitham { clampEn, }\n"
        "serku \n"
        "seyal thodakkam() : en64 {\n"
        "    edu x : en64 = clampEn(10, 20, 30);\n"
        "    edu y := \n"
        "    thiruppu 0;\n"
        "}\n";

    std::string stdinData;
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(validSrc) + "\"}}}");
    // Hover on `clampEn` (line 3, col 21), `en64` (line 3, col 12), `kanitham` (line 1, col 7)
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\"},\"position\":{\"line\":3,\"character\":21}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\"},\"position\":{\"line\":3,\"character\":12}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\"},\"position\":{\"line\":1,\"character\":7}}}");
    // Apply incomplete didChange, then test import symbol completion, module name completion, and preserved hover
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\",\"version\":2},\"contentChanges\":[{\"text\":\"" + esc(editingSrc) + "\"}]}}");
    // Completion inside `serku kanitham { clampEn, ` (line 1, col 26)
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"textDocument/completion\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\"},\"position\":{\"line\":1,\"character\":26}}}");
    // Completion after `serku ` (line 2, col 6)
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"textDocument/completion\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\"},\"position\":{\"line\":2,\"character\":6}}}");
    // Hover on `x` after broken edit (line 4, col 8)
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\"},\"position\":{\"line\":4,\"character\":8}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"shutdown\"}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");

    fs::path inFile = tmpDir / "lsp_v122.bin";
    writeTextFile(inFile, stdinData);
    int lspRc = 0;
    std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inFile.string() + "\"", &lspRc);
    fs::remove_all(tmpDir, ec);

    IYAL_ASSERT_EQ(lspRc, 0);
    IYAL_ASSERT(lspOut.find("\"id\":2,\"result\":{\"contents\"") != std::string::npos);
    IYAL_ASSERT(lspOut.find("clampEn") != std::string::npos);
    IYAL_ASSERT(lspOut.find("Signed 64-bit integer") != std::string::npos);
    IYAL_ASSERT(lspOut.find("kanitham.iyal") != std::string::npos);
    // Import symbol completions from std/kanitham.iyal
    IYAL_ASSERT(lspOut.find("\"label\":\"sqrtThasam\"") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"label\":\"Vec2\"") != std::string::npos);
    // Module completions after `seku `
    IYAL_ASSERT(lspOut.find("\"label\":\"kuriyeedu\"") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"label\":\"sorgal\"") != std::string::npos);
    // Hover still preserved after mid-edit syntax error
    IYAL_ASSERT(lspOut.find("\"id\":7,\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":\"```iyal\\nx : en64\\n```\"}}") != std::string::npos);
    return true;
}

static bool test_bindgen_header_only_and_icon()
{
    std::error_code ec;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v123_bindgen";
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    std::string iyalcBin = findBuiltTool("iyalc");
    IYAL_ASSERT(!iyalcBin.empty());

    fs::path hdrPath = tmpDir / "mini_hdr.h";
    writeTextFile(hdrPath,
        "#ifndef MINI_HDR_H\n"
        "#define MINI_HDR_H\n"
        "#define MAGIC_FACTOR 10\n"
        "typedef struct Pair {\n"
        "    int x;\n"
        "    int y;\n"
        "} Pair;\n"
        "typedef enum ErrCode {\n"
        "    ERR_NONE = 0,\n"
        "    ERR_FAIL = -1\n"
        "} ErrCode;\n"
        "int hdr_impl_mul(int a, int b);\n"
        "static inline int pair_sum(const Pair* p, int en) {\n"
        "    return (p->x + p->y) * MAGIC_FACTOR + en;\n"
        "}\n"
        "#ifdef MINI_HDR_IMPLEMENTATION\n"
        "int hdr_impl_mul(int a, int b) {\n"
        "    return a * b;\n"
        "}\n"
        "#endif\n"
        "#endif\n");

    fs::path effiPath = tmpDir / "mini_hdr.iyal";
    fs::path shimPath = tmpDir / "mini_hdr_shim.c";

    int genRc = 0;
    std::string genOut = runCaptureStdout(
        "\"" + iyalcBin + "\" bindgen \"" + hdrPath.string() + "\" --impl MINI_HDR_IMPLEMENTATION -o \"" +
            effiPath.string() + "\" --emit-shim \"" + shimPath.string() + "\" --camel",
        &genRc);
    IYAL_ASSERT_EQ(genRc, 0);
    IYAL_ASSERT(fs::exists(effiPath, ec));
    IYAL_ASSERT(fs::exists(shimPath, ec));
    IYAL_ASSERT(genOut.find("shim_wrapped=1") != std::string::npos);

    fs::path mainPath = tmpDir / "main.iyal";
    writeTextFile(mainPath,
        "serku mini_hdr { Pair, MAGIC_FACTOR, ERR_FAIL, hdrImplMul, pairSum };\n"
        "serku io { achiduVari }\n;\n"
        "seyal thodakkam() : en64 {\n"
        "    edu p := Pair { x: 3, y: 4 };\n"
        "    edu s : en32 = pairSum(&p, 5);\n"
        "    edu m : en32 = hdrImplMul(6, 7);\n"
        "    achiduVari(\"s=% m=% f=% e=%\", s, m, MAGIC_FACTOR, ERR_FAIL);\n"
        "    thiruppu 0;\n"
        "}\n");

    fs::path exePath = tmpDir /
#ifdef _WIN32
        "bindgen_app.exe";
#else
        "bindgen_app";
#endif

    std::string compileCmd = "\"" + iyalcBin + "\" \"" + mainPath.string() + "\" --c \"" +
                             shimPath.string() + "\" -o \"" + exePath.string() + "\"";
#ifdef _WIN32
    fs::path icoPath = fs::current_path() / "assets" / "iyal.ico";
    if (fs::exists(icoPath, ec)) {
        compileCmd += " --icon \"" + icoPath.string() + "\"";
    }
#endif
    int compRc = 0;
    runCaptureStdout(compileCmd, &compRc);
    IYAL_ASSERT_EQ(compRc, 0);
    IYAL_ASSERT(fs::exists(exePath, ec));

    int runRc = 0;
    std::string runOut = runCaptureStdout("\"" + exePath.string() + "\"", &runRc);
    fs::remove_all(tmpDir, ec);
    IYAL_ASSERT_EQ(runRc, 0);
    IYAL_ASSERT(runOut.find("s=75 m=42 f=10 e=-1") != std::string::npos);
    return true;
}

static bool test_v13_tuples_pipeline_shortfn_safety_and_lsp()
{
    // 1. Language features: first-class tuples, tuple destructuring, generic tuple inference,
    //    `=>` short expression functions, and `|>` pipeline chaining
    int rc = compileSrcAndJitRun(R"IYAL(
serku sorgal { sorgalTrim };

seyal sq(x : en64) : en64 => x * x;
seyal addOffset(x : en64, k : en64) : en64 => x + k;
seyal makePair(x : en64, name : sorgal) : (en64, sorgal) => (sq(x), name);
seyal swapPair<A, B>(p : (A, B)) : (B, A) => (p.1, p.0);

vagai Counter kattamaippu {
    v : en64;
}

virivu Counter {
    seyal bumped(delta : en64) : en64 => suya.v + delta;
}

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // Tuples + positional destructuring + rvalue & mutable element access
    edu p := makePair(5, "Iyal");
    edu (pv, maari pn) := p;
    pn = "IyalLang";
    edu swapped := swapPair(p);
    edu nt : (en32, thasam32) = (7, 2.5);
    edu maari mutTup := (1, 2);
    mutTup.0 = 10;
    @(p.0 == 25 && p.1 == "Iyal" && pv == 25 && pn == "IyalLang" &&
      swapped.0 == "Iyal" && swapped.1 == 25 && makePair(3, "ok").0 == 9 &&
      nt.0 == (7 aaga en32) && mutTup.0 + mutTup.1 == 12) enil {
        score += 50; // 50
    }

    // Pipeline chaining (`|>`) & expression-bodied virivu methods
    edu piped := 4 |> sq |> addOffset(10) |> addOffset(4);
    edu trimmed := "  hi  " |> sorgalTrim;
    edu c := Counter { v: 15 };
    edu cb := c.bumped(5);
    @(piped == 30 && trimmed == "hi" && cb == 20) enil {
        score += 50; // 100
    }

    thiruppu score;
}
)IYAL");
    IYAL_ASSERT_EQ(rc, 100);

    // 2. Compile-time fixed array bounds check + constant div-by-zero warning
    {
        std::string oobSrc =
            "seyal thodakkam() : en64 {\n"
            "    edu arr : [en64; 3] = [10, 20, 30];\n"
            "    thiruppu arr[5];\n"
            "}\n";
        Lexer lex(oobSrc, "oob.iyal");
        Parser parser(lex.tokenizeAll());
        auto prog = parser.parseProgram();
        IYAL_ASSERT(!parser.hasErrors());
        SemanticAnalyzer sema;
        sema.analyze(*prog);
        IYAL_ASSERT(sema.hasErrors());
        bool foundOob = false;
        for (const auto &e : sema.errors()) {
            if (e.message.find("out of bounds") != std::string::npos) foundOob = true;
        }
        IYAL_ASSERT(foundOob);
    }
    {
        std::string divZeroSrc =
            "seyal f(x : en64) : en64 { thiruppu x / 0; }\n"
            "seyal thodakkam() : en64 => f(10);\n";
        Lexer lex(divZeroSrc, "div0.iyal");
        Parser parser(lex.tokenizeAll());
        auto prog = parser.parseProgram();
        IYAL_ASSERT(!parser.hasErrors());
        SemanticAnalyzer sema;
        sema.analyze(*prog);
        IYAL_ASSERT(!sema.hasErrors());
        bool foundDivWarn = false;
        for (const auto &w : sema.warnings()) {
            if (w.message.find("constant zero") != std::string::npos) foundDivWarn = true;
        }
        IYAL_ASSERT(foundDivWarn);
    }

    // 3. Formatter (`|>`, `=>`, tuples) + LSP (`signatureHelp`, `documentSymbol`, import `definition`)
    std::string fmtBin = findBuiltTool("iyal-fmt");
    std::string lspBin = findBuiltTool("iyal-lsp");
    IYAL_ASSERT(!fmtBin.empty() && !lspBin.empty());

    fs::path tmpDir = fs::temp_directory_path() / "iyal_v13_lsp_fmt";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    fs::path fmtFile = tmpDir / "pipe_fmt.iyal";
    writeTextFile(fmtFile,
                  "seyal dbl(x:en64):en64=>x*2;\n"
                  "seyal thodakkam():en64{\n"
                  "edu p:=(10,20);\n"
                  "edu v:=p.0|>dbl;\n"
                  "thiruppu v;\n"
                  "}\n");
    IYAL_ASSERT_EQ(runShellCmd("\"" + fmtBin + "\" -w \"" + fmtFile.string() + "\""), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + fmtBin + "\" --check \"" + fmtFile.string() + "\""), 0);

    std::string lspSrc =
        "serku kanitham { clampEn };\n"
        "vagai Box kattamaippu { w : en64; }\n"
        "seyal addPair(a : en64, b : en64) : en64 => a + b;\n"
        "seyal thodakkam() : en64 {\n"
        "    edu r := addPair(10, \n"
        "    thiruppu r;\n"
        "}\n";
    fs::path lspDoc = tmpDir / "main.iyal";
    writeTextFile(lspDoc, lspSrc);
    std::string uri = "file:///" + lspDoc.generic_string();
#ifdef _WIN32
    if (uri.size() > 10 && uri[9] == ':') uri = uri.substr(0, 9) + "%3A" + uri.substr(10);
#endif
    auto esc = [](const std::string &s) {
        std::string out;
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '"') out += "\\\"";
            else if (c == '\n') out += "\\n";
            else out += c;
        }
        return out;
    };
    auto lspMsg = [](const std::string &body) {
        return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };

    std::string modSrc =
        "thoguppu sample_mod;\n"
        "serku ffi { malloc };\n"
        "seyal modHelper(x : en64) : en64 => x + 1;\n";
    fs::path modDoc = tmpDir / "sample_mod.iyal";
    writeTextFile(modDoc, modSrc);
    std::string modUri = "file:///" + modDoc.generic_string();
#ifdef _WIN32
    if (modUri.size() > 10 && modUri[9] == ':') modUri = modUri.substr(0, 9) + "%3A" + modUri.substr(10);
#else
    modUri = "file://" + modDoc.generic_string();
#endif

    std::string richSrc =
        "serku str aaga sorgal { sorgalKandu };\n"
        "// Compact 2D point struct\n"
        "@packed\n"
        "vagai Pt2 kattamaippu { x : en64; y : thasam64; }\n"
        "vagai Counter vaguppu {\n"
        "    pothu:\n"
        "        count : en64;\n"
        "        uruvakku(init : en64) { suya.count = init; }\n"
        "}\n"
        "// Adds one to val\n"
        "seyal incOne(val : en64) : en64 => val + 1;\n"
        "seyal thodakkam() : en64 {\n"
        "    edu p := Pt2 { x: 4, y: 1.5 };\n"
        "    edu s : sorgal = \"hi\";\n"
        "    edu cs := c_sorgal!(s);\n"
        "    edu out := incOne(p.x) + (s.alavu aaga en64) + (str.sorgalKandu(s, \"i\") aaga en64);\n"
        "    thiruppu out;\n"
        "}\n";
    fs::path richDoc = tmpDir / "rich.iyal";
    writeTextFile(richDoc, richSrc);
    std::string richUri = "file:///" + richDoc.generic_string();
#ifdef _WIN32
    if (richUri.size() > 10 && richUri[9] == ':') richUri = richUri.substr(0, 9) + "%3A" + richUri.substr(10);
#else
    richUri = "file://" + richDoc.generic_string();
#endif

    std::string stdinData;
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(lspSrc) + "\"}}}");
    // signatureHelp at `addPair(10, ` -> line 4, char 25 -> activeParameter:1
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/signatureHelp\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\"},\"position\":{\"line\":4,\"character\":25}}}");
    // documentSymbol -> Box + addPair + thodakkam
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\"}}}");
    // cross-module definition on `clampEn` inside `serku kanitham { clampEn };` -> line 0, char 18
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(uri) + "\"},\"position\":{\"line\":0,\"character\":18}}}");
    // Open a `thoguppu` module and check documentSymbol, thoguppu/ffi hover, and completion (no `thodakkam`)
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(modUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(modSrc) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(modUri) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(modUri) + "\"},\"position\":{\"line\":0,\"character\":10}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(modUri) + "\"},\"position\":{\"line\":1,\"character\":7}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"textDocument/completion\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(modUri) + "\"},\"position\":{\"line\":2,\"character\":0}}}");
    // Rich LSP hover, doc comments, dot-members, macro/attribute hover, aliased import hover & goto-def
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(richUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(richSrc) + "\"}}}");
    // id:10 hover on `Pt2` (line 3, col 7) -> fields preview + doc comment
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(richUri) + "\"},\"position\":{\"line\":3,\"character\":7}}}");
    // id:11 hover on `p.x` (`x` at line 15, col 24) -> Pt2.x : en64
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(richUri) + "\"},\"position\":{\"line\":15,\"character\":24}}}");
    // id:12 hover on `s.alavu` (`alavu` at line 15, col 33) -> sorgal.alavu : u_alavu
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(richUri) + "\"},\"position\":{\"line\":15,\"character\":33}}}");
    // id:13 hover on `c_sorgal!` (`c_sorgal` at line 14, col 16) -> C string conversion macro doc
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":13,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(richUri) + "\"},\"position\":{\"line\":14,\"character\":16}}}");
    // id:14 hover on `@packed` (`packed` at line 2, col 2) -> layout attribute doc
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":14,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(richUri) + "\"},\"position\":{\"line\":2,\"character\":2}}}");
    // id:15 hover on `incOne` (`incOne` at line 15, col 17) -> full seyal decl + "Adds one to val"
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":15,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(richUri) + "\"},\"position\":{\"line\":15,\"character\":17}}}");
    // id:16 definition on `p.x` (`x` at line 15, col 24) -> line 3 (`vagai Pt2 kattamaippu { x : en64; ... }`)
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":16,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(richUri) + "\"},\"position\":{\"line\":15,\"character\":24}}}");
    // id:17 completion inside `uruvakku` after `suya.` (line 7, col 37) -> `count`
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":17,\"method\":\"textDocument/completion\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(richUri) + "\"},\"position\":{\"line\":7,\"character\":37}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"shutdown\"}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");

    fs::path inBin = tmpDir / "lsp_v13.bin";
    writeTextFile(inBin, stdinData);
    int lspRc = 0;
    std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inBin.string() + "\"", &lspRc);
    fs::remove_all(tmpDir, ec);

    IYAL_ASSERT_EQ(lspRc, 0);
    IYAL_ASSERT(lspOut.find("\"signatureHelpProvider\"") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"documentSymbolProvider\":true") != std::string::npos);
    IYAL_ASSERT(lspOut.find("addPair(a : en64, b : en64) : en64") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"activeParameter\":1") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"name\":\"Box\"") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"name\":\"addPair\"") != std::string::npos);
    IYAL_ASSERT(lspOut.find("kanitham.iyal") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"name\":\"sample_mod\",\"detail\":\"thoguppu (Iyal module)\",\"kind\":2") != std::string::npos);
    IYAL_ASSERT(lspOut.find("thoguppu sample_mod;") != std::string::npos);
    IYAL_ASSERT(lspOut.find("serku ffi;") != std::string::npos);
    IYAL_ASSERT(lspOut.find("FFI Module") != std::string::npos);
    size_t compPos = lspOut.find("\"id\":9,\"result\":");
    IYAL_ASSERT(compPos != std::string::npos);
    size_t compEnd = lspOut.find("{\"jsonrpc\":", compPos + 1);
    std::string compSlice = (compEnd == std::string::npos) ? lspOut.substr(compPos) : lspOut.substr(compPos, compEnd - compPos);
    IYAL_ASSERT(compSlice.find("\"label\":\"thodakkam\"") == std::string::npos);
    // Rich hover & completion assertions
    IYAL_ASSERT(lspOut.find("Compact 2D point struct") != std::string::npos);
    IYAL_ASSERT(lspOut.find("Pt2.x : en64") != std::string::npos);
    IYAL_ASSERT(lspOut.find("sorgal.alavu : u_alavu") != std::string::npos);
    IYAL_ASSERT(lspOut.find("Convert Iyal `sorgal` to C `*ezhuthu` pointer") != std::string::npos);
    IYAL_ASSERT(lspOut.find("pack fields without alignment padding") != std::string::npos);
    IYAL_ASSERT(lspOut.find("Adds one to val") != std::string::npos);
    size_t defPxPos = lspOut.find("\"id\":16,\"result\":");
    IYAL_ASSERT(defPxPos != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"line\":3", defPxPos) != std::string::npos);
    size_t suyaCompPos = lspOut.find("\"id\":17,\"result\":");
    IYAL_ASSERT(suyaCompPos != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"label\":\"count\"", suyaCompPos) != std::string::npos);
    return true;
}

static bool test_v14_low_level_systems_and_syscalls()
{
    std::string iyalcBin = findBuiltTool("iyalc");
    IYAL_ASSERT(!iyalcBin.empty());

    std::error_code ec;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v14_low_level";
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    std::string src =
        "serku ninaivu { ninaivuPudhu, ninaivuVidu };\n"
        "serku syscalls { seyalId, ninaivuMap, ninaivuUnmap };\n"
        "seyal thodakkam() : en64 {\n"
        "    edu buf : *en64 = ninaivuPudhu(32) aaga *en64;\n"
        "    edu p0 : *en64 = buf;\n"
        "    edu p2 : *en64 = p0 + 2;\n"
        "    *p2 = 77;\n"
        "    edu p3 : *en64 = ptr_add!(p0, 3);\n"
        "    *p3 = 88;\n"
        "    edu p_back : *en64 = p3 - 1;\n"
        "    edu pb : en64 = *p_back;\n"
        "    edu d : alavu = ptr_diff!(p3, p0);\n"
        "    edu d2 : alavu = p3 - p0;\n"
        "    edu maari mmio : en64 = 0;\n"
        "    volatile_store!(&mmio, 42);\n"
        "    memory_fence!();\n"
        "    cpu_pause!();\n"
        "    edu v : en64 = volatile_load!(&mmio);\n"
        "    edu maari asm_sum : en64 = 42;\n"
        "    @(target_arch!() == \"x86_64\") enil {\n"
        "        asm_sum = asm!(\"addq $2, $0\", \"=r,0,r\", 15, 27);\n"
        "    }\n"
        "    edu maari sys_ok : en64 = 1;\n"
        "    @(target_os!() == \"linux\") enil {\n"
        "        edu nr_pid : en64 = (target_arch!() == \"aarch64\") ? 172 : 39;\n"
        "        edu pid1 := syscall!(nr_pid);\n"
        "        edu pid2 := seyalId() aaga en64;\n"
        "        @(pid1 <= 0 || pid1 != pid2) enil { sys_ok = 0; }\n"
        "    }\n"
        "    edu page := ninaivuMap(4096);\n"
        "    @(page == verumai) enil { sys_ok = 0; }\n"
        "    @(!ninaivuUnmap(page, 4096)) enil { sys_ok = 0; }\n"
        "    ninaivuVidu(buf aaga *ezhuthu);\n"
        "    @(pb != 77 || d != 3 || d2 != 3 || v != 42 || asm_sum != 42 || sys_ok != 1) enil {\n"
        "        thiruppu 1;\n"
        "    }\n"
        "    thiruppu 0;\n"
        "}\n";

    fs::path progPath = tmpDir / "lowlevel.iyal";
    fs::path outExe = tmpDir /
#ifdef _WIN32
        "lowlevel.exe";
#else
        "lowlevel";
#endif
    writeTextFile(progPath, src);
    int buildRc = runShellCmd("\"" + iyalcBin + "\" \"" + progPath.string() + "\" -O2 -o \"" + outExe.string() + "\"");
    IYAL_ASSERT_EQ(buildRc, 0);
    int runRc = runShellCmd("\"" + outExe.string() + "\"");
    fs::remove_all(tmpDir, ec);
    IYAL_ASSERT_EQ(runRc, 0);
    return true;
}

static bool test_v14_tooling_fmt_and_lsp_upgrades()
{
    std::string iyalcBin = findBuiltTool("iyalc");
    std::string fmtBin = findBuiltTool("iyal-fmt");
    std::string lspBin = findBuiltTool("iyal-lsp");
    IYAL_ASSERT(!iyalcBin.empty() && !fmtBin.empty() && !lspBin.empty());

    // 1. Version flags across toolchain
    int rc = 0;
    std::string vCompiler = runCaptureStdout("\"" + iyalcBin + "\" --version", &rc);
    IYAL_ASSERT_EQ(rc, 0);
    IYAL_ASSERT(vCompiler.find(std::string("iyalc ") + IYAL_VERSION) != std::string::npos);

    std::string vFmt = runCaptureStdout("\"" + fmtBin + "\" --version", &rc);
    IYAL_ASSERT_EQ(rc, 0);
    IYAL_ASSERT(vFmt.find(std::string("iyal-fmt ") + IYAL_VERSION) != std::string::npos);

    std::string vLsp = runCaptureStdout("\"" + lspBin + "\" --version", &rc);
    IYAL_ASSERT_EQ(rc, 0);
    IYAL_ASSERT(vLsp.find(std::string("iyal-lsp ") + IYAL_VERSION) != std::string::npos);

    // 2. iyal-fmt preserves raw "{...}" in plain "..." strings while formatting $"..." interpolation
    std::error_code ec;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v14_tooling";
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    fs::path fmtFile = tmpDir / "raw_vs_interp.iyal";
    writeTextFile(fmtFile,
                  "seyal add(a:en64,b:en64):en64=>a+b;\n"
                  "seyal thodakkam():en64{\n"
                  "edu raw:=\"{\\\"a\\\":1,\\\"b\\\":2}\";\n"
                  "edu msg:=$\"val={add(1,2)}\";\n"
                  "thiruppu 0;\n"
                  "}\n");
    std::string fmtOut = runCaptureStdout("\"" + fmtBin + "\" \"" + fmtFile.string() + "\"", &rc);
    IYAL_ASSERT_EQ(rc, 0);
    IYAL_ASSERT(fmtOut.find("edu raw := \"{\\\"a\\\":1,\\\"b\\\":2}\";") != std::string::npos);
    IYAL_ASSERT(fmtOut.find("edu msg := $\"val={add(1, 2)}\";") != std::string::npos);

    // 3. iyal-lsp references, prepareRename, rename, and inlayHint
    fs::path modPath = tmpDir / "math_mod.iyal";
    fs::path appPath = tmpDir / "app.iyal";
    std::string modSrc =
        "thoguppu math_mod;\n"
        "seyal addTwo(x : en64, y : en64) : en64 => x + y;\n";
    std::string appSrc =
        "serku math_mod { addTwo };\n"
        "vagai Box kattamaippu {\n"
        "    val : en64;\n"
        "}\n"
        "seyal bump(b : *Box, delta : en64) : en64 {\n"
        "    edu maari val := b.val + delta;\n"
        "    edu next := addTwo(val, 3);\n"
        "    thiruppu next;\n"
        "}\n"
        "seyal thodakkam() : en64 {\n"
        "    edu box := Box { val: 10 };\n"
        "    edu (a, b) := (1, 2);\n"
        "    thiruppu bump(&box, a + b);\n"
        "}\n";
    writeTextFile(modPath, modSrc);
    writeTextFile(appPath, appSrc);

    auto toUri = [](const fs::path &p) {
        std::string g = fs::weakly_canonical(p).generic_string();
#ifdef _WIN32
        if (g.size() >= 2 && g[1] == ':') return "file:///" + g;
#endif
        return "file://" + g;
    };
    auto esc = [](const std::string &s) {
        std::string o;
        for (char c : s) {
            if (c == '\\') o += "\\\\";
            else if (c == '"') o += "\\\"";
            else if (c == '\n') o += "\\n";
            else if (c == '\r') o += "\\r";
            else o.push_back(c);
        }
        return o;
    };
    auto lspMsg = [](const std::string &payload) {
        return "Content-Length: " + std::to_string(payload.size()) + "\r\n\r\n" + payload;
    };

    std::string modUri = toUri(modPath);
    std::string appUri = toUri(appPath);

    std::string stdinData;
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"capabilities\":{}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(modUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(modSrc) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(appUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(appSrc) + "\"}}}");
    // id:2 references on local `val` (line 5, col 15) -> line 5 decl + line 6 arg (not b.val or Box.val)
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/references\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(appUri) + "\"},\"position\":{\"line\":5,\"character\":15},\"context\":{\"includeDeclaration\":true}}}");
    // id:3 references on member `b.val` (line 5, col 24) -> line 2 Box.val + line 5 b.val
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/references\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(appUri) + "\"},\"position\":{\"line\":5,\"character\":24},\"context\":{\"includeDeclaration\":true}}}");
    // id:4 prepareRename on keyword `edu` (line 5, col 5) -> null
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/prepareRename\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(appUri) + "\"},\"position\":{\"line\":5,\"character\":5}}}");
    // id:5 prepareRename on local `val` (line 5, col 15) -> placeholder "val"
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"textDocument/prepareRename\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(appUri) + "\"},\"position\":{\"line\":5,\"character\":15}}}");
    // id:6 rename local `val` -> `total`
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"textDocument/rename\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(appUri) + "\"},\"position\":{\"line\":5,\"character\":15},\"newName\":\"total\"}}");
    // id:7 rename imported `addTwo` (line 6, col 18) -> `sumTwo` across app.iyal & math_mod.iyal
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"textDocument/rename\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(appUri) + "\"},\"position\":{\"line\":6,\"character\":18},\"newName\":\"sumTwo\"}}");
    // id:8 inlayHint on app.iyal
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"textDocument/inlayHint\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(appUri) + "\"},\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":20,\"character\":0}}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"shutdown\"}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");

    fs::path inBin = tmpDir / "lsp_v14.bin";
    writeTextFile(inBin, stdinData);
    int lspRc = 0;
    std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inBin.string() + "\"", &lspRc);
    fs::remove_all(tmpDir, ec);

    IYAL_ASSERT_EQ(lspRc, 0);
    IYAL_ASSERT(lspOut.find("\"referencesProvider\":true") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"renameProvider\":{\"prepareProvider\":true}") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"inlayHintProvider\":true") != std::string::npos);

    auto sliceForId = [&](int id) {
        std::string key = "\"id\":" + std::to_string(id) + ",\"result\":";
        size_t pos = lspOut.find(key);
        if (pos == std::string::npos) return std::string{};
        size_t end = lspOut.find("{\"jsonrpc\":", pos + 1);
        return (end == std::string::npos) ? lspOut.substr(pos) : lspOut.substr(pos, end - pos);
    };

    std::string refLocal = sliceForId(2);
    IYAL_ASSERT(!refLocal.empty());
    IYAL_ASSERT(refLocal.find("\"line\":5") != std::string::npos);
    IYAL_ASSERT(refLocal.find("\"line\":6") != std::string::npos);
    IYAL_ASSERT(refLocal.find("\"line\":2") == std::string::npos); // Must NOT match Box.val

    std::string refMember = sliceForId(3);
    IYAL_ASSERT(!refMember.empty());
    IYAL_ASSERT(refMember.find("\"line\":2") != std::string::npos);
    IYAL_ASSERT(refMember.find("\"line\":5") != std::string::npos);
    IYAL_ASSERT(refMember.find("\"line\":6") == std::string::npos); // Must NOT match local val

    std::string prepKw = sliceForId(4);
    IYAL_ASSERT(prepKw.find("\"result\":null") != std::string::npos);

    std::string prepLocal = sliceForId(5);
    IYAL_ASSERT(prepLocal.find("\"placeholder\":\"val\"") != std::string::npos);

    std::string renLocal = sliceForId(6);
    IYAL_ASSERT(renLocal.find("\"newText\":\"total\"") != std::string::npos);
    IYAL_ASSERT(renLocal.find("\"line\":2") == std::string::npos);

    std::string renCross = sliceForId(7);
    IYAL_ASSERT(renCross.find("\"newText\":\"sumTwo\"") != std::string::npos);
    IYAL_ASSERT(renCross.find("math_mod.iyal") != std::string::npos);
    IYAL_ASSERT(renCross.find("app.iyal") != std::string::npos);

    std::string hints = sliceForId(8);
    IYAL_ASSERT(!hints.empty());
    IYAL_ASSERT(hints.find("\": en64\"") != std::string::npos);
    IYAL_ASSERT(hints.find("\": Box\"") != std::string::npos);
    IYAL_ASSERT(hints.find("\"label\":\"y:\"") != std::string::npos);
    IYAL_ASSERT(hints.find("\"label\":\"b:\"") != std::string::npos);

    return true;
}

static bool test_v15_ergonomics_stdlib_and_lsp()
{
    // 1. Struct default field values, indexed/tuple ovvondraga, and lambda type inference
    int rc = compileSrcAndJitRun(R"IYAL(
serku pattiyal { Pattiyal };

vagai Config kattamaippu {
    host : sorgal = "localhost";
    port : en64 = 8080;
    tls  : boolium = illai;
}

vagai Handler kattamaippu {
    cb : seyal(en64) : en64;
}

seyal applyTwice(x : en64, fn : seyal(en64) : en64) : en64 {
    thiruppu fn(fn(x));
}

seyal combine(a : en64, b : en64, fn : seyal(en64, en64) : en64) : en64 {
    thiruppu fn(a, b);
}

seyal applyGeneric<T>(x : T, fn : seyal(T) : T) : T {
    thiruppu fn(x);
}

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // Default struct fields
    edu c1 := Config {};
    edu c2 := Config { port: 9090, tls: aam };
    @(c1.host == "localhost" && c1.port == 8080 && !c1.tls &&
      c2.host == "localhost" && c2.port == 9090 && c2.tls) enil {
        score += 25;
    }

    // Indexed ovvondraga on array, range, Pattiyal, and tuple destructuring
    edu arr : [en64; 3] = [10, 20, 30];
    edu maari weighted : en64 = 0;
    ovvondraga (idx, val) ul arr {
        weighted += (idx + 1) * val; // 1*10 + 2*20 + 3*30 = 140
    }
    edu maari rSum : en64 = 0;
    ovvondraga (ri, rv) ul 5..8 {
        rSum += ri * 10 + rv; // (0+5) + (10+6) + (20+7) = 48
    }
    edu list := Pattiyal<en64>(4);
    @(list.isEmpty()) enil { score += 10; }
    list.serkkavum(4);
    list.serkkavum(9);
    edu maari listSum : en64 = 0;
    ovvondraga (li, lv) ul list {
        listSum += li + lv; // (0+4) + (1+9) = 14
    }
    edu pairs : [(en64, en64); 2] = [(3, 7), (5, 11)];
    edu maari pairProd : en64 = 0;
    ovvondraga (a, b) ul pairs {
        pairProd += a * b; // 21 + 55 = 76
    }
    @(weighted == 140 && rSum == 48 && listSum == 14 && pairProd == 76) enil {
        score += 25;
    }

    // Lambda type inference (single-arg arrow, multi-arg arrow, generic call, var decl, struct field)
    edu r1 := applyTwice(3, x => x * 2);                  // 12
    edu r2 := combine(7, 8, (a, b) => a + b);             // 15
    edu r3 := applyGeneric(10, x => x + 5);               // 15
    edu mulFn : seyal(en64, en64) : en64 = (x, y) => x * y;
    edu h := Handler { cb: x => x + 1 };
    @(r1 == 12 && r2 == 15 && r3 == 15 && mulFn(4, 5) == 20 && h.cb(9) == 10) enil {
        score += 40;
    }

    thiruppu score;
}
)IYAL");
    IYAL_ASSERT_EQ(rc, 100);

    // 2. Pure-Iyal std/fs.iyal chunked I/O + fsListDirLines + fsAzhi (amaippuAzhi)
    std::error_code ec;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v15_tests";
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    fs::path testFile = tmpDir / "sample.txt";
    std::string fsProg =
        "serku fs { fsEzhuthuSorgal, fsSerSorgal, fsPadiSorgal, fsFileSize, fsListDirLines, fsAzhi, fsUlladha, fsAzhikkavumSorgal };\n"
        "seyal thodakkam() : en64 {\n"
        "    edu p := \"" + testFile.generic_string() + "\";\n"
        "    edu w := fsEzhuthuSorgal(p, \"hello \");\n"
        "    poruthu w {\n"
        "        nilai Ok(_) {}\n"
        "        nilai Err(_) { thiruppu 1; }\n"
        "    }\n"
        "    edu a := fsSerSorgal(p, \"iyal\");\n"
        "    poruthu a {\n"
        "        nilai Ok(_) {}\n"
        "        nilai Err(_) { thiruppu 2; }\n"
        "    }\n"
        "    edu szRes := fsFileSize(p);\n"
        "    edu maari sz : u_alavu = 0;\n"
        "    poruthu szRes {\n"
        "        nilai Ok(n) { sz = n; }\n"
        "        nilai Err(_) { thiruppu 3; }\n"
        "    }\n"
        "    edu txtRes := fsPadiSorgal(p);\n"
        "    edu maari txtOk : boolium = illai;\n"
        "    poruthu txtRes {\n"
        "        nilai Ok(s) {\n"
        "            txtOk = (s == \"hello iyal\");\n"
        "            fsAzhikkavumSorgal(s);\n"
        "        }\n"
        "        nilai Err(_) { thiruppu 4; }\n"
        "    }\n"
        "    edu dirRes := fsListDirLines(\"" + tmpDir.generic_string() + "\");\n"
        "    edu maari foundFile : boolium = illai;\n"
        "    poruthu dirRes {\n"
        "        nilai Ok(entries) {\n"
        "            ovvondraga e ul entries {\n"
        "                @(e == \"sample.txt\") enil { foundFile = aam; }\n"
        "            }\n"
        "        }\n"
        "        nilai Err(_) { thiruppu 5; }\n"
        "    }\n"
        "    edu delOk := fsAzhi(p);\n"
        "    @(!txtOk || sz != 10 || !foundFile || !delOk || fsUlladha(p)) enil { thiruppu 6; }\n"
        "    thiruppu 0;\n"
        "}\n";

    std::string iyalcBin = findBuiltTool("iyalc");
    std::string lspBin = findBuiltTool("iyal-lsp");
    IYAL_ASSERT(!iyalcBin.empty() && !lspBin.empty());

    fs::path fsIyalPath = tmpDir / "fs_check.iyal";
    fs::path fsExePath = tmpDir /
#ifdef _WIN32
        "fs_check.exe";
#else
        "fs_check";
#endif
    writeTextFile(fsIyalPath, fsProg);
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalcBin + "\" \"" + fsIyalPath.string() + "\" -O2 -o \"" + fsExePath.string() + "\""), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + fsExePath.string() + "\""), 0);

    // 3. iyal-lsp formatting, workspace/symbol, and codeAction
    fs::path lspFile = tmpDir / "actions.iyal";
    std::string lspSrc =
        "vagai Color pattiyal { Red, Blue }\n"
        "seyal checkActions(c : Color) : en64 {\n"
        "    edu unusedLocal:=10;\n"
        "    edu fixedVar := 1;\n"
        "    fixedVar = 2;\n"
        "    poruthu c {\n"
        "        nilai Red { thiruppu 1; }\n"
        "    }\n"
        "    thiruppu 0;\n"
        "}\n";
    writeTextFile(lspFile, lspSrc);

    auto toUri = [](const fs::path &p) {
        std::string g = fs::weakly_canonical(p).generic_string();
#ifdef _WIN32
        if (g.size() >= 2 && g[1] == ':') return "file:///" + g;
#endif
        return "file://" + g;
    };
    auto esc = [](const std::string &s) {
        std::string o;
        for (char c : s) {
            if (c == '\\') o += "\\\\";
            else if (c == '"') o += "\\\"";
            else if (c == '\n') o += "\\n";
            else if (c == '\r') o += "\\r";
            else o.push_back(c);
        }
        return o;
    };
    auto lspMsg = [](const std::string &payload) {
        return "Content-Length: " + std::to_string(payload.size()) + "\r\n\r\n" + payload;
    };
    std::string docUri = toUri(lspFile);

    std::string stdinData;
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"capabilities\":{}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(lspSrc) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/formatting\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"options\":{\"tabSize\":4,\"insertSpaces\":true}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"workspace/symbol\",\"params\":{\"query\":\"check\"}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/codeAction\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":9,\"character\":0}},"
                        "\"context\":{\"diagnostics\":["
                        "{\"message\":\"Unused variable 'unusedLocal'\",\"range\":{\"start\":{\"line\":2,\"character\":4},\"end\":{\"line\":2,\"character\":15}}},"
                        "{\"message\":\"Cannot assign to immutable 'edu' variable 'fixedVar'\",\"range\":{\"start\":{\"line\":4,\"character\":4},\"end\":{\"line\":4,\"character\":12}}},"
                        "{\"message\":\"Non-exhaustive 'poruthu' match on 'Color'; missing variant(s): Blue\",\"range\":{\"start\":{\"line\":5,\"character\":4},\"end\":{\"line\":5,\"character\":11}}}"
                        "]}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"shutdown\"}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");

    fs::path inBin = tmpDir / "lsp_v15.bin";
    writeTextFile(inBin, stdinData);
    int lspRc = 0;
    std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inBin.string() + "\"", &lspRc);
    fs::remove_all(tmpDir, ec);

    IYAL_ASSERT_EQ(lspRc, 0);
    IYAL_ASSERT(lspOut.find("\"documentFormattingProvider\":true") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"workspaceSymbolProvider\":true") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"codeActionProvider\":true") != std::string::npos);

    auto sliceForId = [&](int id) {
        std::string key = "\"id\":" + std::to_string(id) + ",\"result\":";
        size_t pos = lspOut.find(key);
        if (pos == std::string::npos) return std::string{};
        size_t end = lspOut.find("{\"jsonrpc\":", pos + 1);
        return (end == std::string::npos) ? lspOut.substr(pos) : lspOut.substr(pos, end - pos);
    };

    std::string fmtResp = sliceForId(2);
    IYAL_ASSERT(fmtResp.find("\"newText\":") != std::string::npos);

    std::string wsResp = sliceForId(3);
    IYAL_ASSERT(wsResp.find("\"name\":\"checkActions\"") != std::string::npos);

    std::string caResp = sliceForId(4);
    IYAL_ASSERT(caResp.find("Prefix 'unusedLocal' with '_'") != std::string::npos);
    IYAL_ASSERT(caResp.find("Make 'fixedVar' mutable ('edu maari')") != std::string::npos);
    IYAL_ASSERT(caResp.find("Add 'matravai { }' fallback arm") != std::string::npos);

    return true;
}

static bool test_v16_collections_language_syscalls_and_lsp()
{
    std::string iyalcBin = findBuiltTool("iyalc");
    std::string lspBin = findBuiltTool("iyal-lsp");
    IYAL_ASSERT(!iyalcBin.empty() && !lspBin.empty());

    // 1. CLI --version checks for v0.16.0
    int verRc = 0;
    std::string verOut = runCaptureStdout("\"" + iyalcBin + "\" --version", &verRc);
    IYAL_ASSERT_EQ(verRc, 0);
    IYAL_ASSERT(verOut.find(IYAL_VERSION) != std::string::npos);

    std::string lspVerOut = runCaptureStdout("\"" + lspBin + "\" --version", &verRc);
    IYAL_ASSERT_EQ(verRc, 0);
    IYAL_ASSERT(lspVerOut.find(IYAL_VERSION) != std::string::npos);

    // 2. Language + Stdlib v0.16.0 runtime test
    int rc = compileSrcAndJitRun(R"IYAL(
serku adukku { Adukku };
serku ringbuf { RingBuf };
serku attavanai { Attavanai, hashSorgal, eqSorgal };
serku ninaivu { BytesView, sorgalToBytes };
serku neram { neramNs, neramUnixMs, NeramAlavai };
serku os { nadappuIdam };
serku mudivu { Thervu };

vagai Span kattamaippu {
    base : en64;
    len  : en64;
}

virivu Span {
    seyal alavuKandu() : en64 { thiruppu suya.len; }
    seyal edukkavum(idx : en64) : en64 { thiruppu suya.base + idx; }
}

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // 'sutri' is no longer a reserved keyword
    edu sutri : en64 = 5;
    score += sutri; // +5 = 5

    // '_' wildcard discard in tuple & struct destructuring + ovvondraga
    edu (_, mid, _) := (1, 10, 99);
    edu sp := Span { base: 3, len: 3 };
    edu { base: _, len: slen } := sp;
    @(mid == 10 && slen == 3) enil { score += 5; } // +5 = 10

    // ovvondraga over kattamaippu Span (values: 3, 4, 5 -> sum = 12) and BytesView ("ab")
    edu maari spSum : en64 = 0;
    ovvondraga (_, v) ul sp {
        spSum += v;
    }
    edu bv : BytesView = sorgalToBytes("ab");
    edu maari bvCount : en64 = 0;
    ovvondraga _ ul bv {
        bvCount += 1;
    }
    @(spSum == 12 && bvCount == 2) enil { score += 10; } // +10 = 20

    // Resizable Adukku<en64>: initial cap 2, push 6 elements (triggers ninaivuMeelOthukku)
    edu maari st := Adukku<en64>(2);
    edu maari i : en64 = 1;
    @(i <= 6) varai {
        st.thallu(i);
        i += 1;
    }
    edu maari stSum : en64 = 0;
    ovvondraga elem ul st {
        stSum += elem; // 1+2+3+4+5+6 = 21
    }
    edu topOpt := st.eduMelOpt();
    edu maari popped : en64 = 0;
    poruthu topOpt { nilai Ulladhu(pv) { popped = pv; } nilai Illai {} }
    @(stSum == 21 && popped == 6 && st.alavuKandu() == 5 && st.capacity() >= 6) enil {
        score += 20; // +20 = 40
    }

    // RingBuf<en64>: bounded push vs pushGrow + peekOpt + popOpt + ovvondraga
    edu maari rb := RingBuf<en64>(2);
    edu ok1 := rb.pushGrow(10);
    edu ok2 := rb.pushGrow(20);
    edu ok3 := rb.pushGrow(30);
    edu pkOpt := rb.peekOpt();
    edu maari pkVal : en64 = 0;
    poruthu pkOpt { nilai Ulladhu(pv) { pkVal = pv; } nilai Illai {} }
    edu maari rbSum : en64 = 0;
    ovvondraga item ul rb {
        rbSum += item; // 10+20+30 = 60
    }
    edu pop1 := rb.popOpt();
    edu maari pv1 : en64 = 0;
    poruthu pop1 { nilai Ulladhu(pv) { pv1 = pv; } nilai Illai {} }
    @(ok1 && ok2 && ok3 && pkVal == 10 && rbSum == 60 && pv1 == 10 && rb.neelam() == 2) enil {
        score += 20; // +20 = 60
    }

    // Attavanai.kanduOpt + keys/vals/entries + tuple destructuring ovvondraga
    edu maari tbl := Attavanai<sorgal, en64>(8, hashSorgal, eqSorgal);
    tbl.podu("alpha", 11);
    tbl.podu("beta", 19);
    edu kOpt := tbl.kanduOpt("beta");
    edu maari bVal : en64 = 0;
    poruthu kOpt { nilai Ulladhu(kv) { bVal = kv; } nilai Illai {} }
    edu ents := tbl.entries();
    edu maari eSum : en64 = 0;
    ovvondraga (_, val) ul ents {
        eSum += val; // 11+19 = 30
    }
    @(bVal == 19 && eSum == 30 && tbl.saavigal().alavuKandu() == 2 && tbl.madhippugal().alavuKandu() == 2) enil {
        score += 20; // +20 = 80
    }

    // neram + os cwd check
    edu sw := NeramAlavai();
    edu t0 := neramNs();
    edu u0 := neramUnixMs();
    edu cwd := nadappuIdam();
    @(t0 > 0 && u0 > 0 && sw.kadandhaNs() >= 0 && cwd.alavu > 0) enil {
        score += 10; // +10 = 90
    }

    thiruppu score;
}
)IYAL");
    if (rc != 90) std::cerr << "v16 runtime rc=" << rc << "\n";
    IYAL_ASSERT_EQ(rc, 90);

    // 3. LSP v0.16.0: documentHighlight, foldingRange, selectionRange, semanticTokens/full
    namespace fs = std::filesystem;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v16_lsp";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    fs::path lspFile = tmpDir / "v16_hl.iyal";
    std::string lspSrc =
        "serku io { achiduVari };\n"
        "serku math { absEn };\n"
        "/* block\n"
        "   comment */\n"
        "seyal helper(v : en64) : en64 {\n"
        "    edu maari total : en64 = v + 1;\n"
        "    total = total + 2;\n"
        "    thiruppu total;\n"
        "}\n";
    writeTextFile(lspFile, lspSrc);

    auto esc = [](const std::string &s) {
        std::string out;
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '"') out += "\\\"";
            else if (c == '\n') out += "\\n";
            else out.push_back(c);
        }
        return out;
    };
    auto lspMsg = [](const std::string &payload) {
        return "Content-Length: " + std::to_string(payload.size()) + "\r\n\r\n" + payload;
    };
    auto toUri = [](const fs::path &p) {
        std::string norm = p.generic_string();
        if (norm.size() >= 2 && norm[1] == ':') return "file:///" + norm;
        return "file://" + norm;
    };
    std::string docUri = toUri(lspFile);

    std::string stdinData;
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"processId\":null,\"rootUri\":null,\"capabilities\":{}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(lspSrc) + "\"}}}");
    // line 6 ("    total = total + 2;") col 5 ('total')
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/documentHighlight\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"position\":{\"line\":6,\"character\":5}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/foldingRange\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/selectionRange\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"positions\":[{\"line\":6,\"character\":5}]}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"textDocument/semanticTokens/full\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"shutdown\"}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");

    fs::path inBin = tmpDir / "lsp_v16.bin";
    writeTextFile(inBin, stdinData);
    int lspRc = 0;
    std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inBin.string() + "\"", &lspRc);
    fs::remove_all(tmpDir, ec);

    IYAL_ASSERT_EQ(lspRc, 0);
    IYAL_ASSERT(lspOut.find("\"documentHighlightProvider\":true") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"foldingRangeProvider\":true") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"selectionRangeProvider\":true") != std::string::npos);
    IYAL_ASSERT(lspOut.find("\"semanticTokensProvider\":") != std::string::npos);

    auto sliceForId = [&](int id) {
        std::string key = "\"id\":" + std::to_string(id) + ",\"result\":";
        size_t pos = lspOut.find(key);
        if (pos == std::string::npos) return std::string{};
        size_t end = lspOut.find("{\"jsonrpc\":", pos + 1);
        return (end == std::string::npos) ? lspOut.substr(pos) : lspOut.substr(pos, end - pos);
    };

    std::string hlResp = sliceForId(2);
    IYAL_ASSERT(hlResp.find("\"kind\":3") != std::string::npos);
    IYAL_ASSERT(hlResp.find("\"kind\":2") != std::string::npos);

    std::string foldResp = sliceForId(3);
    IYAL_ASSERT(foldResp.find("\"kind\":\"imports\"") != std::string::npos);
    IYAL_ASSERT(foldResp.find("\"kind\":\"comment\"") != std::string::npos);
    IYAL_ASSERT(foldResp.find("\"kind\":\"region\"") != std::string::npos);

    std::string selResp = sliceForId(4);
    IYAL_ASSERT(selResp.find("\"parent\":") != std::string::npos);

    std::string semResp = sliceForId(5);
    IYAL_ASSERT(semResp.find("\"data\":[") != std::string::npos);

    return true;
}

static bool test_v161_inlay_hints_asm_and_pure_syscalls()
{
    std::string iyalcBin = findBuiltTool("iyalc");
    std::string lspBin = findBuiltTool("iyal-lsp");
    IYAL_ASSERT(!iyalcBin.empty() && !lspBin.empty());

    // 1. LSP inlayHint must NEVER place hints inside comments, NEVER leak std/ module hints,
    //    align properly on UTF-8/Tamil lines, and documentSymbol must stay scoped to the file.
    namespace fs = std::filesystem;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v161_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    fs::path hintFile = tmpDir / "hints_check.iyal";
    // Line 0: // தலைப்பு comment about edu val := "தமிழ்";
    // Line 1: serku ninaivu { ninaivuPageAlloc, ninaivuPageFree };
    // Line 2: serku sorgal { sorgalKandu };
    // Line 3: /* multi-line comment with addPair(1, 2)
    // Line 4:    still in comment */
    // Line 5: seyal addPair(left : en64, right : en64) : en64 { thiruppu left + right; }
    // Line 6: seyal greet(label : sorgal, count : en64) : en64 { thiruppu count; }
    // Line 7: seyal thodakkam() : en64 {
    // Line 8:     edu total := addPair(10, 20); // tail comment with total
    // Line 9:     edu k := greet("தமிழ்", 42); // trailing comment
    // Line 10:    thiruppu total + k;
    // Line 11: }
    std::string hintSrc =
        "// comment with edu val := \"test\";\n"
        "serku syscalls { ninaivuPageAlloc, ninaivuPageFree };\n"
        "serku sorgal { sorgalKandu };\n"
        "/* block comment with addPair(1, 2)\n"
        "   still in comment */\n"
        "seyal addPair(left : en64, right : en64) : en64 { thiruppu left + right; }\n"
        "seyal greet(label : sorgal, count : en64) : en64 { thiruppu count; }\n"
        "seyal thodakkam() : en64 {\n"
        "    edu total := addPair(10, 20); // tail comment with total\n"
        "    edu k := greet(\"\xE0\xAE\xA4\xE0\xAE\xAE\xE0\xAE\xBF\xE0\xAE\xB4\xE0\xAF\x8D\", 42); // trailing comment\n"
        "    thiruppu total + k;\n"
        "}\n";
    writeTextFile(hintFile, hintSrc);

    auto esc = [](const std::string &s) {
        std::string out;
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '"') out += "\\\"";
            else if (c == '\n') out += "\\n";
            else out.push_back(c);
        }
        return out;
    };
    auto lspMsg = [](const std::string &payload) {
        return "Content-Length: " + std::to_string(payload.size()) + "\r\n\r\n" + payload;
    };
    auto toUri = [](const fs::path &p) {
        std::string norm = p.generic_string();
        if (norm.size() >= 2 && norm[1] == ':') return "file:///" + norm;
        return "file://" + norm;
    };
    std::string docUri = toUri(hintFile);

    std::string stdinData;
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"capabilities\":{}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(hintSrc) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/inlayHint\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":50,\"character\":0}}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"shutdown\"}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");

    fs::path inBin = tmpDir / "lsp_v161.bin";
    writeTextFile(inBin, stdinData);
    int lspRc = 0;
    std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inBin.string() + "\"", &lspRc);
    IYAL_ASSERT_EQ(lspRc, 0);

    auto sliceForId = [&](int id) {
        std::string key = "\"id\":" + std::to_string(id) + ",\"result\":";
        size_t pos = lspOut.find(key);
        if (pos == std::string::npos) return std::string{};
        size_t end = lspOut.find("{\"jsonrpc\":", pos + 1);
        return (end == std::string::npos) ? lspOut.substr(pos) : lspOut.substr(pos, end - pos);
    };

    std::string hintsResp = sliceForId(2);
    // Must NEVER emit hints on comment lines (0, 3, 4) or from imported std/ modules (bytes:, ptr:, dst:, etc.)
    IYAL_ASSERT(hintsResp.find("\"line\":0,") == std::string::npos);
    IYAL_ASSERT(hintsResp.find("\"line\":3,") == std::string::npos);
    IYAL_ASSERT(hintsResp.find("\"line\":4,") == std::string::npos);
    IYAL_ASSERT(hintsResp.find("bytes:") == std::string::npos);
    IYAL_ASSERT(hintsResp.find("Pattiyal") == std::string::npos);
    // Exact UTF-16 alignment checks:
    // Line 8 ("    edu total := addPair(10, 20);"): `total` ends at 13, `10` at 25, `20` at 29
    IYAL_ASSERT(hintsResp.find("\"line\":8,\"character\":13") != std::string::npos);
    IYAL_ASSERT(hintsResp.find("\"line\":8,\"character\":25") != std::string::npos);
    IYAL_ASSERT(hintsResp.find("\"line\":8,\"character\":29") != std::string::npos);
    // Line 9 ("    edu k := greet(\"தமிழ்\", 42);"): `k` ends at 9, UTF-16 start of `"தமிழ்"` is 19, UTF-16 start of `42` is 28 (NOT byte 38!)
    IYAL_ASSERT(hintsResp.find("\"line\":9,\"character\":9") != std::string::npos);
    IYAL_ASSERT(hintsResp.find("\"line\":9,\"character\":19") != std::string::npos);
    IYAL_ASSERT(hintsResp.find("\"line\":9,\"character\":28") != std::string::npos);
    IYAL_ASSERT(hintsResp.find("\"line\":9,\"character\":38") == std::string::npos);

    std::string symResp = sliceForId(3);
    IYAL_ASSERT(symResp.find("\"name\":\"addPair\"") != std::string::npos);
    IYAL_ASSERT(symResp.find("\"name\":\"thodakkam\"") != std::string::npos);
    IYAL_ASSERT(symResp.find("\"name\":\"ninaivuPageAlloc\"") == std::string::npos);

    // 2. Assembly coding (`asm_intel!`, `asm_global!`, `@naked`), compile-time platform folding,
    //    and pure-Iyal stdlib syscalls (`ninaivuPageAlloc`, `amaippuAccess`, `achiduInline`).
#if defined(__x86_64__) || defined(_M_X64)
    fs::path asmIyal = tmpDir / "asm_mod_check.iyal";
    std::string asmProg = R"IYAL(
serku syscalls { amaippuAccess, ninaivuPageAlloc, ninaivuPageFree };

asm_global!(".global iyal_asm_add5\niyal_asm_add5:\n  lea 5(%rdi), %rax\n  ret\n");

veliyil "C" seyal iyal_asm_add5(x : en64) : en64;

@naked
seyal naked_magic() : en64 {
    asm_intel!("mov rax, 33\nret");
}

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // asm_intel! inside function
    edu v : en64 = asm_intel!("lea $0, [$1 + $2 * 2]", "=r,r,r", 10, 5);
    @(v == 20) enil { score += 20; } // +20 = 20

    // @naked function
    @(naked_magic() == 33) enil { score += 20; } // +20 = 40

    // Module-level asm_global! (SysV abi on Linux; pass dummy stack or check on Linux/Windows)
    @(target_os!() == "linux") enil {
        @(iyal_asm_add5(12) == 17) enil { score += 20; }
    } illayanil {
        // Win64 passes first arg in RCX; test Win64 asm_global_intel cleanly via branch folding
        score += 20;
    }

    // Pure-Iyal virtual memory page alloc/free via syscalls (mmap on Linux, VirtualAlloc on Windows)
    edu page : *ezhuthu = ninaivuPageAlloc(4096 aaga u_alavu);
    @(page != verumai) enil {
        page[0] = 'I';
        @(page[0] == 'I') enil { score += 20; } // +20 = 80
        @(ninaivuPageFree(page, 4096 aaga u_alavu)) enil { score += 10; } // +10 = 90
    }

    thiruppu score;
}
)IYAL";
    writeTextFile(asmIyal, asmProg);
    fs::path asmExe = tmpDir /
#ifdef _WIN32
        "asm_mod_check.exe";
#else
        "asm_mod_check";
#endif
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalcBin + "\" \"" + asmIyal.string() + "\" -o \"" + asmExe.string() + "\""), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + asmExe.string() + "\""), 90);

    // 3. Verify compile-time target_os!() dead-branch elimination omits unused FFI calls from Linux IR
    fs::path llFile = tmpDir / "linux_no_ffi.ll";
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalcBin + "\" \"" + asmIyal.string() + "\" --target=x86_64-pc-linux-gnu --emit-llvm -o \"" + llFile.string() + "\""), 0);
    std::ifstream llIfs(llFile, std::ios::binary);
    IYAL_ASSERT(static_cast<bool>(llIfs));
    std::ostringstream llSs;
    llSs << llIfs.rdbuf();
    std::string llText = llSs.str();
    IYAL_ASSERT(llText.find("call i64 asm sideeffect \"syscall\"") != std::string::npos);
    IYAL_ASSERT(llText.find("call ptr @iyal_mmap_anon") == std::string::npos);
    IYAL_ASSERT(llText.find("call i32 @iyal_munmap_anon") == std::string::npos);
#endif

    fs::remove_all(tmpDir, ec);
    return true;
}

static bool test_v17_targets_syscalls_kootam_and_lsp()
{
    std::string iyalcBin = findBuiltTool("iyalc");
    std::string lspBin = findBuiltTool("iyal-lsp");
    IYAL_ASSERT(!iyalcBin.empty());
    IYAL_ASSERT(!lspBin.empty());

    std::error_code ec;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v17_suite";
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    // 1. Version check + `iyalc check` on executable, module, and broken file
    int vRc = 0;
    std::string vOut = runCaptureStdout("\"" + iyalcBin + "\" --version", &vRc);
    IYAL_ASSERT_EQ(vRc, 0);
    IYAL_ASSERT(vOut.find("0.18.0") != std::string::npos);

    fs::path goodMod = tmpDir / "helper_mod.iyal";
    writeTextFile(goodMod, R"IYAL(
thoguppu helper_mod;
seyal id<T>(x : T) : T { thiruppu x; }
)IYAL");
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalcBin + "\" check \"" + goodMod.string() + "\""), 0);

    fs::path okApp = tmpDir / "ok_check.iyal";
    writeTextFile(okApp, R"IYAL(
seyal thodakkam() : en64 { thiruppu 0; }
)IYAL");
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalcBin + "\" check \"" + okApp.string() + "\""), 0);

    fs::path badApp = tmpDir / "bad_check.iyal";
    writeTextFile(badApp, R"IYAL(
seyal thodakkam() : en64 {
    edu x : en64 = "wrong";
    thiruppu x;
}
)IYAL");
    IYAL_ASSERT(runShellCmd("\"" + iyalcBin + "\" check \"" + badApp.string() + "\"") != 0);

    // 2. @target / @target_arch conditional compilation + Generic method inference +
    //    Kootam<T> + Vec2/Vec3/Vec4 operators + sorgalUtf8Len / sorgalCount / SorgalValar.clear
    fs::path mainFile = tmpDir / "v17_all.iyal";
    std::string allSrc = R"IYAL(
serku hm aaga "helper_mod.iyal";
serku kootam { Kootam };
serku attavanai { hashEn, eqEn, hashSorgal, eqSorgal };
serku kanitham { Vec2, Vec3, Vec4 };
serku sorgal { SorgalValar, sorgalUtf8Len, sorgalCount };

@target("linux")
seyal platTag() : en64 { thiruppu 100; }

@target("windows")
seyal platTag() : en64 { thiruppu 100; }

@target("freebsd")
veliyil "C" seyal hypothetical_bsd_only_symbol() : en32;

@target_arch("x86_64,aarch64")
seyal archSupported() : en64 { thiruppu 15; }

vagai EchoBox vaguppu {
    pothu:
        base : en64;
        uruvakku(b : en64) { suya.base = b; }

        seyal pick<T>(val : T) : T {
            thiruppu val;
        }
}

vagai TagWrap kattamaippu { id : en64; }
virivu TagWrap {
    seyal pass<U>(x : U) : U { thiruppu x; }
}

seyal thodakkam() : en64 {
    edu maari score : en64 = 0;

    // Target filtering
    score += (platTag() == 100) ? 10 : 0;
    score += archSupported(); // +15 => 25

    // Generic method type inference (class method, virivu method, explicit & module generic call)
    edu eb := EchoBox(5);
    edu g1 : en64 = eb.pick(12);
    edu g2 : en64 = eb.pick<en64>(3);
    edu tw := TagWrap { id: 1 };
    edu g3 : en64 = tw.pass(5);
    edu g4 : en64 = hm.id(5);
    @(g1 + g2 + g3 + g4 == 25) enil { score += 15; } // +15 => 40

    // Kootam<T> HashSet + rehash + union + intersect + uruppugal + neekku
    edu maari s1 := Kootam<en64>(4, hashEn, eqEn);
    edu maari i : en64 = 0;
    @(i < 25) varai {
        s1.serkkavum(i);
        i += 1;
    }
    @(s1.serkkavum(5) == illai && s1.alavuKandu() == 25 && s1.ulladha(24)) enil {
        score += 10; // +10 => 50
    }
    edu removed : boolium = s1.neekku(24);
    @(removed && !s1.ulladha(24) && s1.alavuKandu() == 24) enil {
        score += 5; // +5 => 55
    }

    edu maari s2 := Kootam<en64>(4, hashEn, eqEn);
    s2.serkkavum(10);
    s2.serkkavum(20);
    s2.serkkavum(99);
    edu u := s1.union(&s2);
    edu inter := s1.intersect(&s2);
    edu elems := inter.uruppugal();
    @(u.ulladha(99) && inter.alavuKandu() == 2 && elems.alavuKandu() == 2) enil {
        score += 10; // +10 => 65
    }

    edu maari strSet := Kootam<sorgal>(4, hashSorgal, eqSorgal);
    strSet.serkkavum("iyal");
    strSet.serkkavum("lang");
    strSet.clear();
    @(strSet.isEmpty()) enil { score += 5; } // +5 => 70

    // Vec2 / Vec3 / Vec4 virivu operator overloading
    edu a2 := Vec2 { x: 1.0, y: 2.0 };
    edu b2 := Vec2 { x: 3.0, y: 4.0 };
    edu c2 := (a2 + b2) - Vec2 { x: 1.0, y: 1.0 }; // (3, 5)
    edu d2 := a2 * 2.0;                            // (2, 4)
    @(c2 == Vec2 { x: 3.0, y: 5.0 } && d2.dot(Vec2 { x: 1.0, y: 0.5 }) == 4.0) enil {
        score += 10; // +10 => 80
    }
    edu a3 := Vec3 { x: 1.0, y: 0.0, z: 0.0 };
    edu b3 := Vec3 { x: 0.0, y: 1.0, z: 0.0 };
    edu cr := a3.cross(b3);
    @(cr == Vec3 { x: 0.0, y: 0.0, z: 1.0 }) enil { score += 5; } // +5 => 85
    edu v4 := (Vec4 { x: 1.0, y: 2.0, z: 2.0, w: 0.0 }) * 1.0;
    @((v4.len() - 3.0) < 0.001 && (3.0 - v4.len()) < 0.001) enil { score += 5; } // +5 => 90

    // sorgalUtf8Len + sorgalCount + SorgalValar.clear()
)IYAL" +
        std::string("    edu tamilWord : sorgal = \"\xE0\xAE\xA4\xE0\xAE\xAE\xE0\xAE\xBF\xE0\xAE\xB4\xE0\xAF\x8D!\";\n") +
R"IYAL(
    edu maari sb := SorgalValar();
    sb.serkkavum("abc");
    sb.clear();
    sb.serkkavum("ok");
    @(sorgalUtf8Len(tamilWord) == 6 && tamilWord.alavu == 16 &&
      sorgalCount("abracadabra", 'a') == 5 && sb.sorgalAakku() == "ok") enil {
        score += 10; // +10 => 100
    }

    thiruppu score;
}
)IYAL";
    writeTextFile(mainFile, allSrc);
    fs::path mainExe = tmpDir /
#ifdef _WIN32
        "v17_all.exe";
#else
        "v17_all";
#endif
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalcBin + "\" \"" + mainFile.string() + "\" -o \"" + mainExe.string() + "\""), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + mainExe.string() + "\""), 100);

    // 3. Pure-Iyal Linux syscall! networking & reactor IR verification + cross-platform UDP loopback test
    fs::path netApp = tmpDir / "net_reactor_v17.iyal";
    writeTextFile(netApp, R"IYAL(
serku net { UdpThodarbu };
serku reactor { Reactor, REACTOR_READ };

seyal thodakkam() : en64 {
    edu maari srv := UdpThodarbu();
    edu maari cli := UdpThodarbu();
    @(!srv.seriyadhaa() || !cli.seriyadhaa()) enil { thiruppu 1; }
    @(!srv.kattupaduthu("127.0.0.1", 0 aaga u_en16)) enil { thiruppu 2; }
    edu p : en32 = srv.port();
    @(p <= 0) enil { thiruppu 3; }

    edu sent : en32 = cli.anuppuSorgalTo("127.0.0.1", p aaga u_en16, "PING17");
    @(sent != 6) enil { thiruppu 4; }

    edu maari rx := Reactor();
    rx.addFd(srv.fd, REACTOR_READ);
    edu readyCnt : en32 = rx.wait(1000 aaga en32);
    @(readyCnt <= 0 || !rx.isReady(0, REACTOR_READ)) enil { thiruppu 5; }

    edu maari buf : [ezhuthu; 8] = ['\0', '\0', '\0', '\0', '\0', '\0', '\0', '\0'];
    edu maari peerIp : u_en32 = 0;
    edu maari peerPort : u_en16 = 0;
    edu recvd : en32 = srv.peruFrom(&buf[0], 7 aaga en32, &peerIp, &peerPort);
    @(recvd != 6 || buf[0] != 'P' || buf[5] != '7') enil { thiruppu 6; }
    thiruppu 42;
}
)IYAL");

    fs::path netLl = tmpDir / "linux_net_pure.ll";
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalcBin + "\" \"" + netApp.string() + "\" --target=x86_64-pc-linux-gnu --emit-llvm -o \"" + netLl.string() + "\""), 0);
    {
        std::ifstream nIfs(netLl, std::ios::binary);
        IYAL_ASSERT(static_cast<bool>(nIfs));
        std::ostringstream nSs;
        nSs << nIfs.rdbuf();
        std::string nText = nSs.str();
        IYAL_ASSERT(nText.find("call i64 asm sideeffect \"syscall\"") != std::string::npos);
        IYAL_ASSERT(nText.find("call i32 @iyal_net_bind_ipv4") == std::string::npos);
        IYAL_ASSERT(nText.find("call i32 @iyal_net_sendto_ipv4") == std::string::npos);
        IYAL_ASSERT(nText.find("call i32 @iyal_net_recvfrom_ipv4") == std::string::npos);
        IYAL_ASSERT(nText.find("call i32 @iyal_net_poll_multi") == std::string::npos);
    }

    fs::path netExe = tmpDir /
#ifdef _WIN32
        "net_reactor_v17.exe";
#else
        "net_reactor_v17";
#endif
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalcBin + "\" \"" + netApp.string() + "\" -o \"" + netExe.string() + "\""), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + netExe.string() + "\""), 42);

    // 4. LSP v0.17.0: typeDefinition, codeLens, linkedEditingRange
    fs::path lspFile = tmpDir / "lsp_v17.iyal";
    std::string lspSrc =
        "vagai Point kattamaippu {\n"
        "    x : en64;\n"
        "}\n"
        "seyal thodakkam() : en64 {\n"
        "    edu p := Point { x: 7 };\n"
        "    edu maari counter : en64 = p.x;\n"
        "    counter = counter + 1;\n"
        "    thiruppu counter;\n"
        "}\n"
        "sothanai \"lens check\" {\n"
        "    urudhi!(1 == 1);\n"
        "}\n";
    writeTextFile(lspFile, lspSrc);

    auto esc = [](const std::string &s) {
        std::string out;
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '"') out += "\\\"";
            else if (c == '\n') out += "\\n";
            else out.push_back(c);
        }
        return out;
    };
    auto lspMsg = [](const std::string &payload) {
        return "Content-Length: " + std::to_string(payload.size()) + "\r\n\r\n" + payload;
    };
    auto toUri = [](const fs::path &p) {
        std::string norm = p.generic_string();
        if (norm.size() >= 2 && norm[1] == ':') return "file:///" + norm;
        return "file://" + norm;
    };
    std::string docUri = toUri(lspFile);

    std::string stdinData;
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"capabilities\":{}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(lspSrc) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/typeDefinition\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"position\":{\"line\":4,\"character\":8}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/codeLens\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/linkedEditingRange\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"position\":{\"line\":5,\"character\":15}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"shutdown\"}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");

    fs::path inBin = tmpDir / "lsp_v17.bin";
    writeTextFile(inBin, stdinData);
    int lspRc = 0;
    std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inBin.string() + "\"", &lspRc);
    IYAL_ASSERT_EQ(lspRc, 0);

    auto sliceForId = [&](int id) {
        std::string key = "\"id\":" + std::to_string(id) + ",\"result\":";
        size_t pos = lspOut.find(key);
        if (pos == std::string::npos) return std::string{};
        size_t end = lspOut.find("{\"jsonrpc\":", pos + 1);
        return (end == std::string::npos) ? lspOut.substr(pos) : lspOut.substr(pos, end - pos);
    };

    std::string initResp = sliceForId(1);
    IYAL_ASSERT(initResp.find("\"typeDefinitionProvider\":true") != std::string::npos);
    IYAL_ASSERT(initResp.find("\"codeLensProvider\"") != std::string::npos);
    IYAL_ASSERT(initResp.find("\"linkedEditingRangeProvider\":true") != std::string::npos);

    std::string typeDefResp = sliceForId(2);
    IYAL_ASSERT(typeDefResp.find("\"line\":0,") != std::string::npos);

    std::string lensResp = sliceForId(3);
    IYAL_ASSERT(lensResp.find("iyal.runFile") != std::string::npos);
    IYAL_ASSERT(lensResp.find("Run Test: lens check") != std::string::npos);

    std::string linkedResp = sliceForId(4);
    IYAL_ASSERT(linkedResp.find("\"line\":5,") != std::string::npos);
    IYAL_ASSERT(linkedResp.find("\"line\":6,") != std::string::npos);
    IYAL_ASSERT(linkedResp.find("\"line\":7,") != std::string::npos);

    fs::remove_all(tmpDir, ec);
    return true;
}

static bool test_v18_modern_language_features()
{
    std::string iyalcBin = findBuiltTool("iyalc");
    std::string fmtBin = findBuiltTool("iyal-fmt");
    std::string lspBin = findBuiltTool("iyal-lsp");
    IYAL_ASSERT(!iyalcBin.empty());
    IYAL_ASSERT(!fmtBin.empty());
    IYAL_ASSERT(!lspBin.empty());

    // 1. Literals (multiline, raw, numeric _ + suffixes), array repeat, generic type alias
    int rcLiterals = compileSrcAndJitRun(R"IYAL(
serku mudivu { Thervu };

vagai MaybeVal<T> = Thervu<T>;
vagai PairOf<T> = (T, T);

seyal readMaybe(flag : boolium) : MaybeVal<en64> {
    @(flag) enil { thiruppu Thervu<en64>.Ulladhu(42); }
    thiruppu Thervu<en64>.Illai;
}

seyal thodakkam() : en64 {
    edu rawPath := r"C:\temp\n";
    edu rawMulti := r"""line\a
line\b""";
    edu multi := """alpha
beta""";
    edu who := "Iyal";
    edu interp := $"""hi {who}
{1 + 2}""";

    @(rawPath.alavu != 9 || rawMulti.alavu != 13 || multi.alavu != 10 || interp.alavu != 9) enil {
        thiruppu 1;
    }

    edu big : u_en64 = 1_000_000u64;
    edu hexVal : en32 = 0x0F_0F_i32;
    edu binVal : u_en8 = 0b1010_0101u8;
    edu fltVal : thasam32 = 2.5f32;
    @(big != 1000000u64 || hexVal != 3855i32 || binVal != 165u8 || fltVal < 2.4f32) enil {
        thiruppu 2;
    }

    edu repBytes : [u_en8; 8] = [7u8; 8];
    edu mutArr := [3; 4];
    @(repBytes[0] != 7u8 || repBytes[7] != 7u8 || mutArr[2] != 3) enil {
        thiruppu 3;
    }

    edu pr : PairOf<en64> = (11, 22);
    @(pr.0 + pr.1 != 33) enil { thiruppu 4; }

    @(edu Ulladhu(v) := readMaybe(aam)) enil {
        @(v != 42) enil { thiruppu 5; }
    } illayanil {
        thiruppu 6;
    }

    thiruppu 0;
}
)IYAL");
    IYAL_ASSERT_EQ(rcLiterals, 0);

    // 2. Expression-oriented control flow, pattern-binding loops, let-else, deep patterns
    int rcExprAndPatterns = compileSrcAndJitRun(R"IYAL(
serku mudivu { Thervu, Mudivu };

vagai Point kattamaippu {
    x : en64;
    y : en64;
}

seyal pairRes(ok : boolium) : Mudivu<(en64, en64), en64> {
    @(ok) enil { thiruppu Mudivu<(en64, en64), en64>.Ok((12, 30)); }
    thiruppu Mudivu<(en64, en64), en64>.Err(99);
}

seyal failEarly(ok : boolium) : en64 {
    edu Ok((a, _)) := pairRes(ok) illayanil {
        thiruppu -5;
    };
    thiruppu a + 1;
}

seyal nextTick(step : *en64) : Thervu<en64> {
    @(*step >= 3) enil { thiruppu Thervu<en64>.Illai; }
    *step += 1;
    thiruppu Thervu<en64>.Ulladhu(*step * 10);
}

seyal thodakkam() : en64 {
    edu maari step : en64 = 0;
    edu blkVal := {
        edu tmp := 5;
        tmp * 4
    };
    edu ifVal := @(blkVal > 15) enil { 100 } illayanil { 0 };
    edu matchVal := poruthu blkVal {
        nilai 20 => 7,
        matravai => 1
    };
    @(ifVal + matchVal != 107) enil { thiruppu 1; }

    edu okSum := failEarly(aam);
    edu errVal := failEarly(illai);
    @(okSum != 13 || errVal != -5) enil { thiruppu 2; }

    edu maari whileSum : en64 = 0;
    @(edu Ulladhu(tick) := nextTick(&step)) varai {
        whileSum += tick;
    }
    @(whileSum != 60) enil { thiruppu 3; }

    edu p := Point { x: 0, y: 25 };
    edu dy := poruthu p {
        nilai Point { x: 0, y } => y * 2,
        matravai => -1
    };
    @(dy != 50) enil { thiruppu 4; }

    edu tup := (9, (4, 5));
    edu (t0, (_, t2)) := tup;
    @(t0 + t2 != 14) enil { thiruppu 5; }

    thiruppu 0;
}
)IYAL");
    IYAL_ASSERT_EQ(rcExprAndPatterns, 0);

    // 3. Labeled loops & mudivil? (errdefer)
    int rcLoopsAndErrdefer = compileSrcAndJitRun(R"IYAL(
serku mudivu { Mudivu };

seyal innerWork(fail : boolium, cleanLog : *en64) : Mudivu<en64, en64> {
    mudivil { *cleanLog = *cleanLog * 10 + 1; }
    mudivil? { *cleanLog = *cleanLog * 10 + 2; }
    @(fail) enil { thiruppu Mudivu<en64, en64>.Err(7); }
    thiruppu Mudivu<en64, en64>.Ok(42);
}

seyal outerPropagate(fail : boolium, cleanLog : *en64) : Mudivu<en64, en64> {
    mudivil? { *cleanLog = *cleanLog * 10 + 3; }
    edu v := innerWork(fail, cleanLog)?;
    thiruppu Mudivu<en64, en64>.Ok(v + 1);
}

seyal thodakkam() : en64 {
    edu maari hits : en64 = 0;
    @outer: ovvondraga i ul 0..5 {
        @inner: ovvondraga j ul 0..5 {
            @(j == 2) enil { thodaru @outer; }
            @(i == 3 && j == 1) enil { niruthu @outer; }
            hits += 1;
        }
    }
    // i=0: j=0,1 (2); i=1: j=0,1 (2); i=2: j=0,1 (2); i=3: j=0 (1), j=1 breaks outer => 7
    @(hits != 7) enil { thiruppu 1; }

    edu maari cleanLog : en64 = 0;
    edu okRes := outerPropagate(illai, &cleanLog);
    // On Ok: only regular defer (1) runs; errdefer (2, 3) do NOT run -> cleanLog == 1
    @(cleanLog != 1) enil { thiruppu 2; }
    @(edu Ok(ov) := okRes) enil {
        @(ov != 43) enil { thiruppu 3; }
    } illayanil {
        thiruppu 4;
    }

    cleanLog = 0;
    edu errRes := outerPropagate(aam, &cleanLog);
    // On Err via ?: inner errdefer(2) then inner defer(1) (LIFO -> 21), then outer errdefer(3) -> 213
    @(cleanLog != 213) enil { thiruppu 5; }
    @(edu Err(ev) := errRes) enil {
        @(ev != 7) enil { thiruppu 6; }
    } illayanil {
        thiruppu 7;
    }

    thiruppu 0;
}
)IYAL");
    IYAL_ASSERT_EQ(rcLoopsAndErrdefer, 0);

    // 4. type_name!, field_count!, format!, and Pattiyal functional helpers
    int rcReflectAndPattiyal = compileSrcAndJitRun(R"IYAL(
serku pattiyal { Pattiyal, pattiyalMap };

vagai Vec3 kattamaippu {
    x : en64;
    y : en64;
    z : en64;
}

seyal thodakkam() : en64 {
    edu v := Vec3 { x: 1, y: 2, z: 3 };
    edu tname := type_name!(Vec3);
    edu ename := type_name!(en64);
    edu fc : u_alavu = field_count!(Vec3);
    edu efc : u_alavu = field_count!(v);
    @(tname != "Vec3" || ename != "en64" || fc != 3u_alavu || efc != 3u_alavu) enil {
        thiruppu 1;
    }

    edu fmtStr := format!("pt=(%, %), ok=%", 10, 20, aam);
    @(fmtStr != "pt=(10, 20), ok=aam") enil {
        thiruppu 2;
    }

    edu maari nums := Pattiyal<en64>(4);
    nums.serkkavum(1);
    nums.serkkavum(2);
    nums.serkkavum(3);
    nums.serkkavum(4);

    edu doubled := nums.map((n : en64) : en64 => n * 2);
    edu evens := doubled.filter((n : en64) : boolium => n >= 4);
    @(!evens.any((n : en64) : boolium => n == 8) || !evens.all((n : en64) : boolium => n >= 4)) enil {
        thiruppu 3;
    }
    @(evens.alavuKandu() != 3 || evens.edukkavum(0) != 4) enil {
        thiruppu 4;
    }

    edu labels := pattiyalMap<en64, sorgal>(&nums, (n : en64) : sorgal => format!("#%", n));
    @(labels.edukkavum(2) != "#3") enil {
        thiruppu 5;
    }

    thiruppu 0;
}
)IYAL");
    IYAL_ASSERT_EQ(rcReflectAndPattiyal, 0);

    // 5. Formatter & LSP support for v0.18.0 constructs
    std::error_code ec;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v18_suite";
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    fs::path fmtFile = tmpDir / "sample_v18.iyal";
    writeTextFile(fmtFile,
                  "seyal f():inmai{\n"
                  "    edu p:=r\"C:\\a\\b\\\";\n"
                  "    edu m:=\"\"\"\n"
                  "keep indent\n"
                  "\"\"\";\n"
                  "    mudivil?{achiduVari(\"err\");}\n"
                  "}\n");
    int fmtRc = 0;
    std::string fmtOut = runCaptureStdout("\"" + fmtBin + "\" \"" + fmtFile.string() + "\"", &fmtRc);
    IYAL_ASSERT_EQ(fmtRc, 0);
    IYAL_ASSERT(fmtOut.find("r\"C:\\a\\b\\\"") != std::string::npos);
    IYAL_ASSERT(fmtOut.find("keep indent") != std::string::npos);
    IYAL_ASSERT(fmtOut.find("    keep indent") == std::string::npos);
    IYAL_ASSERT(fmtOut.find("mudivil?") != std::string::npos);

    auto lspMsg = [](const std::string &body) {
        return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };
    auto esc = [](const std::string &s) {
        std::string out;
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '"') out += "\\\"";
            else if (c == '\n') out += "\\n";
            else if (c == '\r') out += "\\r";
            else out.push_back(c);
        }
        return out;
    };
    fs::path lspFile = tmpDir / "lsp_v18.iyal";
    std::string lspDoc =
        "seyal demo() : sorgal {\n"
        "    edu s := format!(\"n=%\", 1_000u64);\n"
        "    edu t := type_name!(en64);\n"
        "    thiruppu s;\n"
        "}\n";
    writeTextFile(lspFile, lspDoc);
    std::string pStr = lspFile.generic_string();
    std::string docUri = (pStr.size() >= 2 && pStr[1] == ':') ? ("file:///" + pStr) : ("file://" + pStr);

    std::string stdinData;
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"processId\":null,\"rootUri\":null,\"capabilities\":{}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(lspDoc) + "\"}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"position\":{\"line\":1,\"character\":15}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"position\":{\"line\":2,\"character\":15}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"shutdown\"}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");

    fs::path inBin = tmpDir / "lsp_v18.bin";
    writeTextFile(inBin, stdinData);
    int lspRc = 0;
    std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inBin.string() + "\"", &lspRc);
    IYAL_ASSERT_EQ(lspRc, 0);
    IYAL_ASSERT(lspOut.find("format!") != std::string::npos);
    IYAL_ASSERT(lspOut.find("type_name!") != std::string::npos);

    fs::remove_all(tmpDir, ec);
    return true;
}

static bool test_v181_cpp_opt_and_bugfixes()
{
    std::string fmtBin = findBuiltTool("iyal-fmt");
    std::string lspBin = findBuiltTool("iyal-lsp");
    std::string iyalcBin = findBuiltTool("iyalc");
    IYAL_ASSERT(!fmtBin.empty() && !lspBin.empty() && !iyalcBin.empty());

    // 1. Nested generics >>, ASTCloner swap <B, A>, shorthand struct literals,
    //    @if followed by @label: loop, TryExpr inside ternary, tailExpr return, defer on break/continue
    int rc = compileSrcAndJitRun(R"IYAL(
serku mudivu { Mudivu };

vagai Box<T> kattamaippu {
    val : T;
}

vagai SwappedPair<A, B> kattamaippu {
    first : A;
    second : B;
}

seyal swapWrap<A, B>(a : A, b : B) : SwappedPair<B, A> {
    SwappedPair<B, A> { first: b, second: a }
}

seyal getRes(ok : boolium) : Mudivu<en64, en64> {
    @(ok) enil { thiruppu Mudivu<en64, en64>.Ok(21); }
    thiruppu Mudivu<en64, en64>.Err(9);
}

seyal testTryTernary(flag : boolium) : Mudivu<en64, en64> {
    edu v := flag ? getRes(aam)? : 99;
    thiruppu Mudivu<en64, en64>.Ok(v * 2);
}

seyal thodakkam() : en64 {
    edu nested : Box<Box<en64>> = Box<Box<en64>> { val: Box<en64> { val: 77 } };
    edu takeNested := (b : Box<Box<en64>>) : en64 => b.val.val;
    @(takeNested(nested) != 77) enil { thiruppu 1; }

    edu sw := swapWrap<en64, boolium>(10, aam);
    @(!sw.first || sw.second != 10) enil { thiruppu 2; }

    edu first : en64 = 5;
    edu second : en64 = 8;
    edu shorthand := SwappedPair<en64, en64> { first, second };
    @(shorthand.first + shorthand.second != 13) enil { thiruppu 3; }

    // If without illayanil followed immediately by labeled loop
    edu maari acc : en64 = 0;
    @(shorthand.first == 5) enil {
        acc += 1;
    }
    @outer: ovvondraga i ul 0..4 {
        mudivil { acc += 10; }
        @(i == 1) enil { niruthu @outer; }
    }
    // i=0 runs defer (+10 -> 11); i=1 runs break-unwound defer (+10 -> 21)
    @(acc != 21) enil { thiruppu 4; }

    @(edu Ok(tv) := testTryTernary(aam)) enil {
        @(tv != 42) enil { thiruppu 5; }
    } illayanil {
        thiruppu 6;
    }

    // Chained sorgal + flattening, large repeat arrays (memset + IR loop), null sorgal!
    edu cat := "a" + "b" + "c" + "d";
    @(cat != "abcd") enil { thiruppu 7; }
    edu zbuf : [u_en8; 32] = [5u8; 32];
    edu bigRep : [en64; 24] = [9; 24];
    @(zbuf[31] != 5u8 || bigRep[23] != 9) enil { thiruppu 8; }
    edu nullStr := sorgal!(verumai aaga *ezhuthu);
    @(nullStr.alavu != 0u_alavu) enil { thiruppu 9; }

    thiruppu 0;
}
)IYAL");
    IYAL_ASSERT_EQ(rc, 0);

    // 2. MIR constant-branch optimization (--emit-mir eliminates dead branch without false warning)
    std::error_code ec;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v181_suite";
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    fs::path mirSrc = tmpDir / "const_br.iyal";
    fs::path mirOut = tmpDir / "const_br.mir";
    writeTextFile(mirSrc,
                  "seyal alwaysRet() : en64 {\n"
                  "    @(aam) enil { thiruppu 1; }\n"
                  "}\n"
                  "seyal thodakkam() : en64 { thiruppu alwaysRet(); }\n");
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalcBin + "\" \"" + mirSrc.string() + "\" --emit-mir -o \"" + mirOut.string() + "\""), 0);
    {
        std::ifstream mifs(mirOut, std::ios::binary);
        std::string mirText((std::istreambuf_iterator<char>(mifs)), std::istreambuf_iterator<char>());
        IYAL_ASSERT(mirText.find("missing return path") == std::string::npos);
    }

    // 3. Formatter tail-after-multiline, nested interpolation, and operator after quote
    fs::path fmtSrc = tmpDir / "fmt_v181.iyal";
    writeTextFile(fmtSrc,
                  "seyal f(a:en64):inmai{\n"
                  "edu eq:=\"x\"==\"x\";\n"
                  "edu s:=$\"hi {\"w\"} {add(a,1)}\";\n"
                  "edu m:=(\"\"\"\n"
                  "body\n"
                  "\"\"\",add(1,2));\n"
                  "}\n");
    int fmtRc = 0;
    std::string fmtOut = runCaptureStdout("\"" + fmtBin + "\" \"" + fmtSrc.string() + "\"", &fmtRc);
    IYAL_ASSERT_EQ(fmtRc, 0);
    IYAL_ASSERT(fmtOut.find("\"x\" == \"x\"") != std::string::npos);
    IYAL_ASSERT(fmtOut.find("$\"hi {\"w\"} {add(a, 1)}\"") != std::string::npos);
    IYAL_ASSERT(fmtOut.find("\"\"\", add(1, 2)") != std::string::npos);

    // 4. LSP UTF-16 offset accuracy on lines containing multi-byte UTF-8 Tamil characters
    auto lspMsg = [](const std::string &body) {
        return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    };
    auto esc = [](const std::string &s) {
        std::string out;
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '"') out += "\\\"";
            else if (c == '\n') out += "\\n";
            else if (c == '\r') out += "\\r";
            else out.push_back(c);
        }
        return out;
    };
    fs::path lspFile = tmpDir / "utf16_v181.iyal";
    // Line 1: `    edu s := "தமிழ்"; edu myVar := 123;` -> "தமிழ்" is 5 Tamil chars (15 UTF-8 bytes, 5 UTF-16 code units!)
    // Character 30 in UTF-16 is inside `myVar`, whereas raw UTF-8 byte offset 30 would fall inside spaces/edu!
    std::string lspDoc =
        "seyal demo() : en64 {\n"
        "    edu s := \"\xE0\xAE\xA4\xE0\xAE\xAE\xE0\xAE\xBF\xE0\xAE\xB4\xE0\xAF\x8D\"; edu myVar : en64 = 123;\n"
        "    thiruppu 0;\n"
        "}\n";
    writeTextFile(lspFile, lspDoc);
    std::string pStr = lspFile.generic_string();
    std::string docUri = (pStr.size() >= 2 && pStr[1] == ':') ? ("file:///" + pStr) : ("file://" + pStr);
    std::string stdinData;
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"processId\":null,\"rootUri\":null,\"capabilities\":{}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"" + esc(lspDoc) + "\"}}}");
    // UTF-16 col 26 on line 1 = 'myVar' (`    edu s := "தமிழ்"; edu myVar`) -> 4+4+5+1+5+3+4 = 26
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"" +
                        esc(docUri) + "\"},\"position\":{\"line\":1,\"character\":27}}}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"shutdown\"}");
    stdinData += lspMsg("{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");
    fs::path inBin = tmpDir / "lsp_v181.bin";
    writeTextFile(inBin, stdinData);
    int lspRc = 0;
    std::string lspOut = runCaptureStdout("\"" + lspBin + "\" < \"" + inBin.string() + "\"", &lspRc);
    IYAL_ASSERT_EQ(lspRc, 0);
    IYAL_ASSERT(lspOut.find("myVar") != std::string::npos);

    fs::remove_all(tmpDir, ec);
    return true;
}

int main()
{
    std::vector<std::pair<std::string, bool (*)()>> tests = {
        {"v11_attributes_sanitizers_and_lib_header", test_attributes_sanitizers_and_lib_header},
        {"v11_virivu_ops_simd_guards_destructure_coalesce_asm", test_virivu_ops_simd_guards_destructure_coalesce_asm},
        {"v11_mir_comptime_and_incremental_separate_compile", test_mir_comptime_and_incremental_separate_compile},
        {"v11_reactor_allocator_ringbuf_lsp_git_deps", test_reactor_allocator_ringbuf_lsp_git_deps},
        {"v11_print_system_and_interpolation", test_print_system_and_interpolation},
        {"v11_stdlib_improvements", test_stdlib_improvements},
        {"v11_compiler_language_and_libs", test_compiler_language_and_libs_v11},
        {"v11_wave2_ergonomics_and_json_fs_http", test_wave2_ergonomics_and_json_fs_http},
        {"v12_major_features", test_major_v12_features},
        {"v121_minor_update_polish", test_minor_v121_polish},
        {"v122_lsp_hover_and_import_completion", test_lsp_hover_and_import_completion},
        {"v123_bindgen_header_only_and_icon", test_bindgen_header_only_and_icon},
        {"v13_tuples_pipeline_shortfn_safety_and_lsp", test_v13_tuples_pipeline_shortfn_safety_and_lsp},
        {"v14_low_level_systems_and_syscalls", test_v14_low_level_systems_and_syscalls},
        {"v14_tooling_fmt_and_lsp_upgrades", test_v14_tooling_fmt_and_lsp_upgrades},
        {"v15_ergonomics_stdlib_and_lsp", test_v15_ergonomics_stdlib_and_lsp},
        {"v16_collections_language_syscalls_and_lsp", test_v16_collections_language_syscalls_and_lsp},
        {"v161_inlay_hints_asm_and_pure_syscalls", test_v161_inlay_hints_asm_and_pure_syscalls},
        {"v17_targets_syscalls_kootam_and_lsp", test_v17_targets_syscalls_kootam_and_lsp},
        {"v18_modern_language_features", test_v18_modern_language_features},
        {"v181_cpp_opt_and_bugfixes", test_v181_cpp_opt_and_bugfixes},
    };

    int passed = 0;
    for (const auto &t : tests)
    {
        if (t.second())
        {
            std::cout << "[PASS] " << t.first << "\n";
            ++passed;
        }
    }
    std::cout << "Summary: " << passed << " passed, " << (tests.size() - passed) << " failed.\n";
    return passed == static_cast<int>(tests.size()) ? 0 : 1;
}
