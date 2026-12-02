#include "TestFramework.hpp"
#include "codegen/CodeGen.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <cstdlib>
#include <filesystem>

using namespace iyal;

static int compileAndRun(const std::string& src, const std::string& cmdArgs = "") {
    auto tmpDir = std::filesystem::temp_directory_path();
    std::string srcPath = (tmpDir / "iyal_v08_entry.iyal").string();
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
        for (const auto& e : lex.errors()) std::fprintf(stderr, "LEX ERR %u:%u: %s\n", e.loc.line, e.loc.column, e.message.c_str());
    }
    if (parser.hasErrors()) {
        for (const auto& e : parser.errors()) std::fprintf(stderr, "PARSE ERR %u:%u: %s\n", e.loc.line, e.loc.column, e.message.c_str());
    }
    IYAL_ASSERT(!lex.hasErrors());
    IYAL_ASSERT(!parser.hasErrors());

    ModuleLoader loader({std::filesystem::current_path().string()});
    if (!loader.resolveImports(*prog, srcPath)) {
        for (const auto& e : loader.errors()) std::fprintf(stderr, "MOD ERR %s:%u: %s\n", e.loc.filename.c_str(), e.loc.line, e.message.c_str());
        IYAL_ASSERT(false);
    }

    SemanticAnalyzer sema;
    sema.analyze(*prog);
    if (sema.hasErrors()) {
        for (const auto& e : sema.errors()) std::fprintf(stderr, "SEMA ERR %s:%u:%u: %s\n", e.loc.filename.c_str(), e.loc.line, e.loc.column, e.message.c_str());
    }
    IYAL_ASSERT(!sema.hasErrors());

    CodeGen cg(sema, "v08_mod");
    IYAL_ASSERT(cg.generate(*prog));
    cg.optimize(OptLevel::O2, true);

    std::string objPath = (tmpDir / "iyal_v08_test.o").string();
    std::string exePath = (tmpDir / "iyal_v08_test.exe").string();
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

IYAL_TEST(mA_stdlib_math_path_fs_http) {
    int rc = compileAndRun(R"(
        seku sorgal { sorgal_samam }
        seku kanitham { abs_en, clamp_en, pow_en, sqrt_thasam, cos_thasam, Xorshift64 }
        seku path { path_join, path_filename, path_parent, path_ext }
        seku fs { fs_ezhuthu_sorgal, fs_padi_sorgal, fs_ulladha, fs_azhi }
        seku mudivu { Mudivu }
        seku http { http_parse_request, http_format_response, http_parse_response }

        seyal thodakkam() : en {
            edu maari score : en = 0;

            // 1. std/kanitham
            @(abs_en(-12) == 12 && clamp_en(50, 0, 10) == 10 && pow_en(2, 5) == 32) enil {
                score += 15;
            }
            edu sq : thasam = sqrt_thasam(25.0);
            edu cs : thasam = cos_thasam(0.0);
            @(sq > 4.99 && sq < 5.01 && cs > 0.99 && cs < 1.01) enil {
                score += 15;
            }
            edu maari rng := Xorshift64(12345);
            edu r1 : en = rng.varambu(100);
            @(r1 >= 0 && r1 < 100) enil {
                score += 5;
            }

            // 2. std/path
            edu p : sorgal = path_join("a/b", "file.iyal");
            @(sorgal_samam(p, "a/b/file.iyal") &&
              sorgal_samam(path_filename(p), "file.iyal") &&
              sorgal_samam(path_parent(p), "a/b") &&
              sorgal_samam(path_ext(p), ".iyal")) enil {
                score += 20;
            }

            // 3. std/fs (write, read, exists, remove)
            edu tmpf : sorgal = "iyal_fs_probe.txt";
            poruthu fs_ezhuthu_sorgal(tmpf, "vanakkam") {
                nilai Mudivu<boolium, en>.Ok(ok) {
                    @(ok && fs_ulladha(tmpf)) enil { score += 10; }
                }
                nilai Mudivu<boolium, en>.Err(e) {}
            }
            poruthu fs_padi_sorgal(tmpf) {
                nilai Mudivu<sorgal, en>.Ok(txt) {
                    @(sorgal_samam(txt, "vanakkam")) enil { score += 10; }
                }
                nilai Mudivu<sorgal, en>.Err(e) {}
            }
            @(fs_azhi(tmpf) && !fs_ulladha(tmpf)) enil {
                score += 5;
            }

            // 4. std/http
            edu req := http_parse_request("GET /api/v1 HTTP/1.1\r\nHost: localhost\r\n\r\nhi");
            @(req.valid && sorgal_samam(req.method, "GET") &&
              sorgal_samam(req.path, "/api/v1") && sorgal_samam(req.body, "hi")) enil {
                score += 10;
            }
            edu raw_resp : sorgal = http_format_response(200, "OK", "text/plain", "pong");
            edu resp := http_parse_response(raw_resp);
            @(resp.valid && resp.status == 200 && sorgal_samam(resp.body, "pong")) enil {
                score += 10;
            }

            thiruppu score; // 15+15+5+20+10+10+5+10+10 = 100
        }
    )");
    IYAL_ASSERT_EQ(rc, 100);
}

IYAL_TEST(mB_warnings_const_eval_and_trait_objects) {
    // 1. Dynamic trait objects (oppu vtables) + compile-time maradha const-eval array sizes
    int rc = compileAndRun(R"(
        vagai Scorable oppu {
            seyal score_val(bonus : en) : en;
        }

        vagai Alpha vaguppu : Scorable {
            thani:
                v : en;
            pothu:
                uruvakku(v : en) { suya.v = v; }
                seyal score_val(bonus : en) : en { thiruppu suya.v + bonus; }
        }

        vagai Beta vaguppu : Scorable {
            thani:
                v : en;
            pothu:
                uruvakku(v : en) { suya.v = v; }
                seyal score_val(bonus : en) : en { thiruppu suya.v * 2 + bonus; }
        }

        maradha BASE_N : en = 2 * 2;

        seyal eval_one(s : Scorable, b : en) : en {
            thiruppu s.score_val(b);
        }

        seyal sum_all(items : [Scorable]) : en {
            edu maari acc : en = 0;
            ovvondraga it ul items {
                acc += it.score_val(1);
            }
            thiruppu acc;
        }

        seyal thodakkam() : en {
            maradha ARR_SZ : en = BASE_N + 1;
            edu arr : [en; ARR_SZ] = [1, 2, 3, 4, 5];

            edu maari total : en = arr[4];                 // 5
            total += eval_one(Alpha(10), 2);               // +12 = 17
            total += eval_one(Beta(10), 3);                // +23 = 40

            edu mixed : [Scorable; 2] = [Alpha(20), Beta(15)];
            total += sum_all(mixed);                       // +(21 + 31) = 92
            thiruppu total;
        }
    )");
    IYAL_ASSERT_EQ(rc, 92);

    // 2. Exhaustiveness, unused-variable, and unreachable-statement warnings
    std::string warnSrc = R"(
        vagai Color pattiyal { Red, Green, Blue }
        seyal test_warn(c : Color) : en {
            edu unused_x : en = 99;
            poruthu c {
                nilai Color.Red { thiruppu 1; }
                nilai Color.Green { thiruppu 2; }
            }
            thiruppu 0;
            edu dead_after_ret : en = 123;
        }
    )";
    Lexer lex(warnSrc, "warn_probe.iyal");
    Parser parser(lex.tokenizeAll());
    auto prog = parser.parseProgram();
    IYAL_ASSERT(!lex.hasErrors() && !parser.hasErrors());
    SemanticAnalyzer sema;
    sema.analyze(*prog);
    IYAL_ASSERT(!sema.hasErrors());

    bool hasNonExhaustive = false;
    bool hasUnused = false;
    bool hasUnreachable = false;
    for (const auto& w : sema.warnings()) {
        if (w.message.find("Non-exhaustive") != std::string::npos &&
            w.message.find("Blue") != std::string::npos) {
            hasNonExhaustive = true;
        }
        if (w.message.find("Unused variable 'unused_x'") != std::string::npos) {
            hasUnused = true;
        }
        if (w.message.find("Unreachable statement") != std::string::npos) {
            hasUnreachable = true;
        }
    }
    IYAL_ASSERT(hasNonExhaustive);
    IYAL_ASSERT(hasUnused);
    IYAL_ASSERT(hasUnreachable);
}

static int runShellCmd(const std::string& cmd) {
    return iyal_test::runCommandExitCode(cmd);
}

static std::string getToolPath(const std::string& name) {
    std::filesystem::path p = std::filesystem::path(IYAL_BUILD_BIN_DIR) /
#ifdef _WIN32
                              (name + ".exe");
#else
                              name;
#endif
    return p.string();
}

IYAL_TEST(mC_sothanai_test_runner_and_fmt) {
    namespace fs = std::filesystem;
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v08_mc_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir / "sub", ec);

    auto writeText = [](const fs::path& p, const std::string& text) {
        FILE* f = std::fopen(p.string().c_str(), "wb");
        IYAL_ASSERT(f != nullptr);
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    };

    // 1. Passing unit tests discovered across subdirectories
    writeText(tmpDir / "sub" / "math_spec.iyal", R"(
seku kanitham { abs_en, pow_en }

sothanai "kanitham abs & pow" {
    urudhi!(abs_en(-12) == 12);
    urudhi!(pow_en(2, 5) == 32);
}

sothanai "thodakkam alongside sothanai" {
    edu x : en = 9;
    urudhi!(x * x == 81);
}
)");

    writeText(tmpDir / "app_spec.iyal", R"(
seyal add(a : en, b : en) : en {
    thiruppu a + b;
}

seyal thodakkam() : en {
    thiruppu add(20, 22);
}

sothanai "app helper" {
    urudhi!(add(10, 5) == 15);
}
)");

    std::string iyalc = getToolPath("iyalc");
    std::string iyalFmt = getToolPath("iyal-fmt");

    // Run directory discovery test runner
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" test \"" + tmpDir.string() + "\""), 0);

    // Run normal thodakkam in app_spec.iyal -> exit 42
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" --run \"" + (tmpDir / "app_spec.iyal").string() + "\""), 42);

    // 2. Failing unit test returns non-zero
    fs::path failFile = tmpDir / "fail_case.iyaltmp"; // outside dir discovery until renamed
    writeText(failFile, R"(
sothanai "failing assertion" {
    urudhi!(1 == 2);
}
)");
    IYAL_ASSERT(runShellCmd("\"" + iyalc + "\" --test \"" + failFile.string() + "\"") != 0);

    // 3. Formatter checks & idempotency
    fs::path uglyFile = tmpDir / "ugly.iyal";
    writeText(uglyFile,
              "\n\n"
              "// keep header comment\n"
              "seyal helper( a:en,b:en ):en{\n"
              "\t   edu  _name:sorgal=\"{a} \\{braces\\}\";\n"
              "^(a==b)enil{\n"
              "thiruppu 7;\n"
              "}illayanil{\n"
              "thiruppu a+b; // inline comment\n"
              "}\n"
              "}\n\n\n"
              "seyal thodakkam():en{\n"
              "thiruppu helper( 3,4 );\n"
              "}\n\n");

    // --check fails on unformatted input
    IYAL_ASSERT(runShellCmd("\"" + iyalFmt + "\" --check \"" + uglyFile.string() + "\"") != 0);
    // -w formats in place
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalFmt + "\" -w \"" + uglyFile.string() + "\""), 0);
    // --check passes afterward (idempotent!)
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalFmt + "\" --check \"" + uglyFile.string() + "\""), 0);
    // Formatted code still compiles & runs identically (3 + 4 = 7)
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" --run \"" + uglyFile.string() + "\""), 7);

    fs::remove_all(tmpDir, ec);
}

IYAL_TEST(mD_project_manifest_tool) {
    namespace fs = std::filesystem;
    fs::path tmpRoot = fs::temp_directory_path() / "iyal_v08_md_proj";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot / "mydep" / "src", ec);

    auto writeText = [](const fs::path& p, const std::string& text) {
        FILE* f = std::fopen(p.string().c_str(), "wb");
        IYAL_ASSERT(f != nullptr);
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    };

    writeText(tmpRoot / "mydep" / "src" / "mydep.iyal", R"(
seyal triple(x : en) : en {
    thiruppu x * 3;
}
)");

    std::string iyalc = getToolPath("iyalc");
    fs::path origCwd = fs::current_path();
    struct CwdGuard {
        fs::path orig;
        ~CwdGuard() {
            std::error_code e;
            fs::current_path(orig, e);
        }
    } cwdGuard{origCwd};

    fs::current_path(tmpRoot);
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" init myapp"), 0);
    IYAL_ASSERT(fs::exists(tmpRoot / "myapp" / "iyal.toml"));
    IYAL_ASSERT(fs::exists(tmpRoot / "myapp" / "src" / "main.iyal"));

    // Wire local dependency in iyal.toml and main.iyal
    writeText(tmpRoot / "myapp" / "iyal.toml", R"(
[package]
name = "myapp"
version = "0.1.0"
entry = "src/main.iyal"
opt = "O2"

[dependencies]
mydep = { path = "../mydep" }
)");

    writeText(tmpRoot / "myapp" / "src" / "main.iyal", R"(
seku mydep { triple }

seyal thodakkam() : en {
    thiruppu triple(14);
}

sothanai "dependency test" {
    urudhi!(triple(5) == 15);
}
)");

    fs::current_path(tmpRoot / "myapp");
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" test"), 0);
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" run"), 42);
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" build"), 0);

    fs::path builtBin = tmpRoot / "myapp" / "build" /
#ifdef _WIN32
                        "myapp.exe";
#else
                        "myapp";
#endif
    IYAL_ASSERT(fs::exists(builtBin));
    IYAL_ASSERT_EQ(runShellCmd("\"" + builtBin.string() + "\""), 42);
    // Second build exercises .iyal-cache
    IYAL_ASSERT_EQ(runShellCmd("\"" + iyalc + "\" build"), 0);

    fs::current_path(origCwd);
    fs::remove_all(tmpRoot, ec);
}

IYAL_TEST(mE_ternary_if) {
    int rc = compileAndRun(R"(
        seku sorgal { sorgal_samam }

        vagai EvalResult pattiyal {
            Ok(en),
            Err(en)
        }

        vagai Pet oppu {
            seyal speak() : en;
        }

        vagai Dog vaguppu : Pet {
            pothu:
                uruvakku() {}
                seyal speak() : en { thiruppu 11; }
        }

        vagai Cat vaguppu : Pet {
            pothu:
                uruvakku() {}
                seyal speak() : en { thiruppu 19; }
        }

        maradha ARR_SZ : en = (10 > 3) ? 3 : 7;

        seyal bump(cnt : *en, val : en) : en {
            *cnt = *cnt + 1;
            thiruppu val;
        }

        seyal test_try_plus_ternary(okFlag : boolium) : EvalResult {
            edu base := okFlag ? EvalResult.Ok(5) : EvalResult.Err(99);
            // Postfix '?' mixed with ternary expressions & '-' operator
            edu v1 : en = base? - 2; // 3
            edu v2 : en = (v1 == 3) ? base? : 0; // 5
            edu v3 : en = base? > 4 ? 10 : 20; // 10
            thiruppu EvalResult.Ok(v1 + v2 + v3); // 18
        }

        seyal thodakkam() : en {
            edu maari score : en = 0;

            // Basic + nested ternary (right-associative)
            edu x : en = -5;
            edu sign : en = x > 0 ? 1 : x < 0 ? -1 : 0;
            @(sign == -1) enil { score = score + 10; }

            // Short-circuit check: else branch must NOT run when cond is true
            edu maari callsA : en = 0;
            edu maari callsB : en = 0;
            edu chosen : en = aam ? bump(&callsA, 7) : bump(&callsB, 99);
            @(chosen == 7 && callsA == 1 && callsB == 0) enil { score = score + 10; }

            // Compile-time const-eval ternary for fixed array size
            edu fixedArr : [en; ARR_SZ] = [4, 5, 6];
            @(fixedArr[2] == 6) enil { score = score + 10; }

            // String branches & trait object unification
            edu label : sorgal = (2 + 2 == 4) ? "yes" : "no";
            @(sorgal_samam(label, "yes")) enil { score = score + 10; }

            edu pet : Pet = illai ? Dog() : Cat();
            @(pet.speak() == 19) enil { score = score + 10; }

            // Postfix try '?' interop
            edu res := test_try_plus_ternary(aam);
            poruthu res {
                nilai EvalResult.Ok(v) {
                    @(v == 18) enil { score = score + 10; }
                }
                nilai EvalResult.Err(_e) {}
            }

            // Inside print/expression arguments cleanly
            edu mx : en = (12 > 20) ? 12 : 20;
            @(mx == 20) enil { score = score + 10; }

            thiruppu score; // Expect 70
        }
    )");
    IYAL_ASSERT_EQ(rc, 70);
}

int main() {
    return iyal_test::runAll();
}
