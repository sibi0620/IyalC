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
    std::string srcPath = (tmpDir / "iyal_m1_entry.iyal").string();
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

    CodeGen cg(sema, "m1_mod");
    IYAL_ASSERT(cg.generate(*prog));
    cg.optimize(OptLevel::O2, true);

    std::string objPath = (tmpDir / "iyal_m1_test.o").string();
    std::string exePath = (tmpDir / "iyal_m1_test.exe").string();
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

IYAL_TEST(m1_generic_pattiyal_and_try_propagation) {
    int rc = compileAndRun(R"(
        serku mudivu { Thervu, Mudivu };

        seyal safe_div(a : en64, b : en64) : Mudivu<en64, en64> {
            @(b == 0) enil {
                thiruppu Mudivu<en64, en64>.Err(99);
            }
            thiruppu Mudivu<en64, en64>.Ok(a / b);
        }

        seyal compute_double(a : en64, b : en64) : Mudivu<en64, en64> {
            edu q := safe_div(a, b)?;
            thiruppu Mudivu<en64, en64>.Ok(q * 2);
        }

        seyal maybe_positive(x : en64) : Thervu<en64> {
            @(x > 0) enil {
                thiruppu Thervu<en64>.Ulladhu(x);
            }
            thiruppu Thervu<en64>.Illai;
        }

        seyal add_if_pos(a : en64, b : en64) : Thervu<en64> {
            edu va := maybe_positive(a)?;
            edu vb := maybe_positive(b)?;
            thiruppu Thervu<en64>.Ulladhu(va + vb);
        }

        seyal thodakkam() : en64 {
            edu maari score : en64 = 0;

            poruthu compute_double(20, 2) {
                nilai Mudivu<en64, en64>.Ok(v) { score += v; } // +20
                nilai Mudivu<en64, en64>.Err(e) { score += e; }
            }
            poruthu compute_double(20, 0) {
                nilai Mudivu<en64, en64>.Ok(v) { score += v; }
                nilai Mudivu<en64, en64>.Err(e) { score += e; } // +99 -> 119
            }
            poruthu add_if_pos(5, 6) {
                nilai Thervu<en64>.Ulladhu(v) { score += v; } // +11 -> 130
                nilai Thervu<en64>.Illai { score += 1; }
            }
            poruthu add_if_pos(5, -1) {
                nilai Thervu<en64>.Ulladhu(v) { score += v; }
                nilai Thervu<en64>.Illai { score += 2; } // +2 -> 132
            }
            thiruppu score;
        }
    )");
    IYAL_ASSERT_EQ(rc, 132);
}

IYAL_TEST(m2_raii_azhi_destructor) {
    int rc = compileAndRun(R"(
        vagai ScopedCounter vaguppu {
            thani:
                ptr : *en64;
                delta : en64;
            pothu:
                uruvakku(p : *en64, d : en64) {
                    suya.ptr = p;
                    suya.delta = d;
                    *suya.ptr += 1;
                }
                azhi() {
                    *suya.ptr += suya.delta;
                }
        }

        seyal helper(out : *en64) : en64 {
            edu c1 := ScopedCounter(out, 10);
            {
                edu c2 := ScopedCounter(out, 20);
                // c2 destroyed at inner block exit (+20)
            }
            // c1 destroyed at return (+10)
            thiruppu *out; // Wait: *out is evaluated BEFORE c1's azhi() runs!
        }

        seyal thodakkam() : en64 {
            edu maari val : en64 = 0;
            edu mid := helper(&val); // 1 + 1 + 20 = 22
            thiruppu mid + val;      // 22 + 32 = 54
        }
    )");
    IYAL_ASSERT_EQ(rc, 54);
}

IYAL_TEST(m3_slices_and_bounds) {
    int rc = compileAndRun(R"(
        seyal sum_slice(xs : [en64]) : en64 {
            edu maari acc : en64 = 0;
            ovvondraga x ul xs {
                acc += x;
            }
            thiruppu acc;
        }

        seyal thodakkam() : en64 {
            edu maari arr : [en64; 5] = [10, 20, 30, 40, 50];
            edu whole : [en64] = arr;
            edu mid : [en64] = arr[1..4];   // [20, 30, 40]
            edu tail : [en64] = mid[1..];   // [30, 40]
            edu head : [en64] = arr[..2];   // [10, 20]

            edu maari total : en64 = sum_slice(arr); // 150
            total += whole.alavu aaga en64;          // +5 -> 155
            total += arr.alavu aaga en64;            // +5 -> 160
            total += sum_slice(mid);               // +90 -> 250
            total += sum_slice(tail);              // +70 -> 320
            total += sum_slice(head);              // +30 -> 350

            // Mutate through slice and verify underlying array changed
            tail[0] = 35; // arr[2] becomes 35
            total += arr[2]; // +35 -> 385

            // Pointer slice
            edu p : *en64 = &arr[0];
            edu pslice : [en64] = p[0..2];
            total += pslice[1]; // +20 -> 405

            // String slice
            edu s : sorgal = "iyal";
            edu sub_s : sorgal = s[1..3]; // "ya"
            total += sub_s.alavu aaga en64; // +2 -> 407
            @(sub_s[0] == 'y') enil {
                total += 1;               // +1 -> 408
            }

            thiruppu total - 200;
        }
    )");
    IYAL_ASSERT_EQ(rc, 208);
}

IYAL_TEST(m4_closures_with_captures) {
    int rc = compileAndRun(R"(
        seyal apply_fn(f : seyal(en64) : en64, x : en64) : en64 {
            thiruppu f(x);
        }

        seyal double_it(x : en64) : en64 {
            thiruppu x * 2;
        }

        seyal make_adder(k : en64) : seyal(en64) : en64 {
            thiruppu seyal(x : en64) : en64 => x + k;
        }

        seyal make_counter(start : en64) : seyal() : en64 {
            edu maari count : en64 = start;
            thiruppu seyal() : en64 {
                count += 1;
                thiruppu count;
            };
        }

        vagai Box vaguppu {
            pothu:
                val : en64;
                uruvakku(v : en64) { suya.val = v; }
                seyal make_getter() : seyal(en64) : en64 {
                    thiruppu seyal(delta : en64) : en64 => suya.val + delta;
                }
        }

        seyal thodakkam() : en64 {
            edu factor : en64 = 10;
            edu maari score : en64 = apply_fn(seyal(x : en64) : en64 => x + factor, 5); // 15
            score += apply_fn(double_it, 4);                                       // +8 = 23

            edu add20 := make_adder(20);
            score += add20(7);                                                     // +27 = 50
            score += make_adder(3)(4);                                             // +7 = 57

            edu cnt := make_counter(0);
            score += cnt();                                                        // +1 = 58
            score += cnt();                                                        // +2 = 60
            score += cnt();                                                        // +3 = 63

            edu box := Box(30);
            edu getter := box.make_getter();
            score += getter(2);                                                    // +32 = 95

            thiruppu score;
        }
    )");
    IYAL_ASSERT_EQ(rc, 95);
}

IYAL_TEST(m5_sorgal_concat_interp_and_builder) {
    int rc = compileAndRun(R"(
        serku sorgal { SorgalValar };

        seyal build_label(tag : sorgal, code : en64) : sorgal {
            edu maari sb := SorgalValar();
            sb.serkkavum(tag);
            sb.serkkavumEzhuthu(':');
            sb.serkkavumEn(code);
            thiruppu sb.sorgalAakku();
        }

        seyal thodakkam() : en64 {
            edu maari score : en64 = 0;

            edu a : sorgal = "Iyal";
            edu maari b : sorgal = a + "Lang";
            b += "!";
            @((b == "IyalLang!")) enil { score += 10; } // 10

            edu c := "hi " + "there";
            @(c == "hi there") enil { score += 10; }  // 20

            edu n : en64 = 42;
            edu ok : boolium = aam;
            edu ch : ezhuthu = 'Z';
            edu msg : sorgal = $"n={n}, ok={ok}, ch={ch}, next={n + 1} \{lit\}";
            @(msg == "n=42, ok=aam, ch=Z, next=43 {lit}") enil { score += 25; } // 45

            edu lbl := build_label("ERR", -7);
            @((lbl == "ERR:-7")) enil { score += 20; } // 65

            thiruppu score;
        }
    )");
    IYAL_ASSERT_EQ(rc, 65);
}

IYAL_TEST(m6_oppu_interfaces_defaults_named_args) {
    int rc = compileAndRun(R"(
        vagai Scorable oppu {
            seyal score_val() : en64;
        }

        vagai Player vaguppu : Scorable {
            thani:
                pts : en64;
            pothu:
                uruvakku(pts : en64 = 10) {
                    suya.pts = pts;
                }
                seyal score_val() : en64 {
                    thiruppu suya.pts;
                }
        }

        vagai Cfg vaguppu {
            pothu:
                a : en64;
                b : en64;
                c : en64;
                uruvakku(a : en64 = 1, b : en64 = 2, c : en64 = 3) {
                    suya.a = a;
                    suya.b = b;
                    suya.c = c;
                }
        }

        seyal bonus<T : Scorable>(item : T, mult : en64 = 2, extra : en64 = 5) : en64 {
            thiruppu item.score_val() * mult + extra;
        }

        seyal weighted(x : en64, y : en64 = 10, z : en64 = 1) : en64 {
            thiruppu x * 10 + y - z;
        }

        seyal thodakkam() : en64 {
            edu p1 := Player();                 // default pts = 10
            edu p2 := Player(pts: 7);           // named ctor arg
            edu maari res : en64 = 0;
            res += bonus<Player>(p1);           // 10 * 2 + 5 = 25
            res += bonus<Player>(p2, extra: 1); // 7 * 2 + 1 = 15 -> 40

            res += weighted(2);                 // 2*10 + 10 - 1 = 29 -> 69
            res += weighted(z: 4, x: 1);        // 1*10 + 10 - 4 = 16 -> 85

            edu cfg := Cfg(c: 7, a: 2);         // a=2, b=2, c=7
            res += cfg.a + cfg.b + cfg.c;       // +11 -> 96
            thiruppu res;
        }
    )");
    IYAL_ASSERT_EQ(rc, 96);

    // Negative semantic checks: missing interface method & constraint violation
    {
        std::string badSrc = R"(
            vagai Printable oppu { seyal fmt() : en64; }
            vagai NoImpl vaguppu { pothu: uruvakku() {} }
            seyal show<T : Printable>(x : T) : en64 { thiruppu x.fmt(); }
            seyal thodakkam() : en64 {
                edu n := NoImpl();
                thiruppu show<NoImpl>(n);
            }
        )";
        Lexer lex(badSrc, "bad_m6.iyal");
        Parser parser(lex.tokenizeAll());
        auto prog = parser.parseProgram();
        IYAL_ASSERT(!lex.hasErrors());
        IYAL_ASSERT(!parser.hasErrors());
        SemanticAnalyzer sema;
        sema.analyze(*prog);
        IYAL_ASSERT(sema.hasErrors());
    }
}

IYAL_TEST(m7_concurrency_cli_args_and_json) {
    int rc = compileAndRun(R"(
        serku nool { Nool, Thadai, Vaaykal };
        serku json { jsonPadi, jsonAzhikkavum, JsonVagai };

        seyal thodakkam(args : [sorgal]) : en64 {
            edu maari score : en64 = 0;

            // 1. CLI args
            @(args.alavu == 3 && (args[1] == "alpha") && (args[2] == "beta")) enil {
                score += 20;
            }

            // 2. Thread + Mutex + Bounded Channel
            edu maari shared_sum : en64 = 0;
            edu maari mu := Thadai();
            edu maari ch := Vaaykal<en64>(4);

            edu mu_ptr : *Thadai = &mu;
            edu ch_ptr : *Vaaykal<en64> = &ch;
            edu sum_ptr : *en64 = &shared_sum;

            {
                edu t1 := Nool(seyal() : inmai {
                    edu maari i : en64 = 1;
                    @(i <= 4) varai {
                        ch_ptr.anuppu(i * 10);
                        mu_ptr.poottu();
                        *sum_ptr += i;
                        mu_ptr.thira();
                        i += 1;
                    }
                });
                // t1 auto-joined by azhi() at block exit (adds 1+2+3+4=10 to shared_sum, pushes 10,20,30,40)
            }

            edu maari chan_total : en64 = 0;
            edu maari k : en64 = 0;
            @(k < 4) varai {
                chan_total += ch.peru();
                k += 1;
            }
            @(shared_sum == 10 && chan_total == 100) enil {
                score += 30;
            }

            // 3. Pure-Iyal JSON parser & DOM
            edu root := jsonPadi("{ \"name\": \"Iyal\", \"ver\": 7, \"ok\": true, \"nums\": [5, 10, 15] }");
            @(root != verumai && root.vagaiKandu() == JsonVagai.J_PORUL) enil {
                @((root.saaviPeru("name").sorgalPeru() == "Iyal")) enil { score += 10; }
                @(root.saaviPeru("ver").intPeru() == 7) enil { score += 10; }
                @(root.saaviPeru("ok").boolPeru()) enil { score += 10; }
                edu nums := root.saaviPeru("nums");
                @(nums.alavuKandu() == 3) enil {
                    score += nums.uruPeru(2).intPeru(); // +15
                }
            }
            jsonAzhikkavum(root);

            thiruppu score; // 20 + 30 + 10 + 10 + 10 + 15 = 95
        }
    )", "alpha beta");
    IYAL_ASSERT_EQ(rc, 95);
}

IYAL_TEST(m8_jit_dwarf_cache_and_lsp) {
    auto tmpDir = std::filesystem::temp_directory_path();
    std::string jitSrc = R"(
        seyal add(a : en64, b : en64 = 10) : en64 { thiruppu a + b; }
        seyal thodakkam(args : [sorgal]) : en64 {
            edu maari res : en64 = add(30); // 40
            @(args.alavu >= 2 && (args[1] == "jit_ok")) enil {
                res += 2;
            }
            thiruppu res;
        }
    )";

    // 1. DWARF -g IR & object generation + ORC JIT execution
    {
        std::string srcPath = (tmpDir / "iyal_m8_jit.iyal").string();
        Lexer lex(jitSrc, srcPath);
        Parser parser(lex.tokenizeAll());
        auto prog = parser.parseProgram();
        IYAL_ASSERT(!lex.hasErrors() && !parser.hasErrors());
        ModuleLoader loader({std::filesystem::current_path().string()});
        IYAL_ASSERT(loader.resolveImports(*prog, srcPath));
        SemanticAnalyzer sema;
        sema.analyze(*prog);
        IYAL_ASSERT(!sema.hasErrors());

        CodeGen cgDwarf(sema, "m8_dwarf");
        IYAL_ASSERT(cgDwarf.generate(*prog, true, srcPath));
        std::string ir = cgDwarf.emitIRString();
        IYAL_ASSERT(ir.find("!DICompileUnit") != std::string::npos);
        IYAL_ASSERT(ir.find("!DISubprogram") != std::string::npos);
        std::string dbgObj = (tmpDir / "iyal_m8_dbg.o").string();
        std::string err;
        IYAL_ASSERT(cgDwarf.emitObjectFile(dbgObj, err));
        std::filesystem::remove(dbgObj);

        CodeGen cgJit(sema, "m8_jit");
        IYAL_ASSERT(cgJit.generate(*prog));
        cgJit.optimize(OptLevel::O2, true);
        std::string jitErr;
        int jitRc = cgJit.runJIT({"iyal_m8", "jit_ok"}, jitErr);
        IYAL_ASSERT(jitErr.empty());
        IYAL_ASSERT_EQ(jitRc, 42);
    }

    // Locate built iyalc and iyal-lsp binaries (cwd is repo root in CTest, build/ holds binaries)
    auto findBin = [](const std::string& name) -> std::string {
#ifdef _WIN32
        std::string exe = name + ".exe";
#else
        std::string exe = name;
#endif
#ifdef IYAL_BUILD_BIN_DIR
        if (std::filesystem::exists(std::filesystem::path(IYAL_BUILD_BIN_DIR) / exe)) {
            return (std::filesystem::path(IYAL_BUILD_BIN_DIR) / exe).string();
        }
#endif
        for (const auto& p : {
                 std::filesystem::current_path() / "build" / exe,
                 std::filesystem::current_path() / exe,
             }) {
            if (std::filesystem::exists(p)) return p.string();
        }
        return "";
    };

    std::string iyalcBin = findBin("iyalc");
    IYAL_ASSERT(!iyalcBin.empty());
    {
        std::string fPath = (tmpDir / "iyal_m8_cli.iyal").string();
        std::string cDir = (tmpDir / "iyal_m8_cache").string();
        std::string outObj = (tmpDir / "iyal_m8_cli.o").string();
        std::filesystem::remove_all(cDir);
        {
            FILE* f = std::fopen(fPath.c_str(), "wb");
            IYAL_ASSERT(f != nullptr);
            std::string prog = "seyal thodakkam() : en64 { thiruppu 77; }\n";
            std::fwrite(prog.data(), 1, prog.size(), f);
            std::fclose(f);
        }
        int runRc = iyal_test::runCommandExitCode("\"" + iyalcBin + "\" --run \"" + fPath + "\"");
        IYAL_ASSERT_EQ(runRc, 77);

        // Incremental cache miss -> populates cache, then second run hits cache
        std::string cacheCmd = "\"" + iyalcBin + "\" -c \"" + fPath + "\" -O2 -g --cache-dir \"" +
                               cDir + "\" -o \"" + outObj + "\"";
        IYAL_ASSERT_EQ(iyal_test::runCommandExitCode(cacheCmd), 0);
        size_t cacheCount = 0;
        for (const auto& entry : std::filesystem::directory_iterator(cDir)) {
            if (entry.path().extension() == ".o") ++cacheCount;
        }
        IYAL_ASSERT_EQ(cacheCount, static_cast<size_t>(1));
        IYAL_ASSERT_EQ(iyal_test::runCommandExitCode(cacheCmd), 0);
        std::filesystem::remove(fPath);
        std::filesystem::remove(outObj);
        std::filesystem::remove_all(cDir);
    }

    // 3. iyal-lsp JSON-RPC round-trip
    std::string lspBin = findBin("iyal-lsp");
    IYAL_ASSERT(!lspBin.empty());
    {
        std::string inFile = (tmpDir / "iyal_lsp_in.txt").string();
        std::string outFile = (tmpDir / "iyal_lsp_out.txt").string();
        auto frame = [](const std::string& body) {
            return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        };
        std::string m1 = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}";
        std::string m2 = "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"file:///tmp/test.iyal\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"seyal my_fn(x : en64) : en64 { thiruppu x + 1; }\"}}}";
        std::string m3 = "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"file:///tmp/test.iyal\"},\"position\":{\"line\":0,\"character\":7}}}";
        std::string m4 = "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"shutdown\",\"params\":null}";
        std::string m5 = "{\"jsonrpc\":\"2.0\",\"method\":\"exit\",\"params\":null}";
        std::string payload = frame(m1) + frame(m2) + frame(m3) + frame(m4) + frame(m5);
        {
            FILE* f = std::fopen(inFile.c_str(), "wb");
            IYAL_ASSERT(f != nullptr);
            std::fwrite(payload.data(), 1, payload.size(), f);
            std::fclose(f);
        }
        int lspRc = iyal_test::runCommandExitCode("\"" + lspBin + "\" < \"" + inFile + "\" > \"" + outFile + "\"");
        IYAL_ASSERT_EQ(lspRc, 0);
        FILE* rf = std::fopen(outFile.c_str(), "rb");
        IYAL_ASSERT(rf != nullptr);
        std::string out;
        char buf[4096];
        size_t n = 0;
        while ((n = std::fread(buf, 1, sizeof(buf), rf)) > 0) out.append(buf, n);
        std::fclose(rf);
        IYAL_ASSERT(out.find("hoverProvider") != std::string::npos);
        IYAL_ASSERT(out.find("publishDiagnostics") != std::string::npos);
        IYAL_ASSERT(out.find("my_fn : seyal(en64) : en64") != std::string::npos);
        std::filesystem::remove(inFile);
        std::filesystem::remove(outFile);
    }
}

int main() {
    return iyal_test::runAll();
}
