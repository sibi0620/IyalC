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
        seku mudivu { Thervu, Mudivu }

        seyal safe_div(a : en, b : en) : Mudivu<en, en> {
            @(b == 0) enil {
                thiruppu Mudivu<en, en>.Err(99);
            }
            thiruppu Mudivu<en, en>.Ok(a / b);
        }

        seyal compute_double(a : en, b : en) : Mudivu<en, en> {
            edu q := safe_div(a, b)?;
            thiruppu Mudivu<en, en>.Ok(q * 2);
        }

        seyal maybe_positive(x : en) : Thervu<en> {
            @(x > 0) enil {
                thiruppu Thervu<en>.Ulladhu(x);
            }
            thiruppu Thervu<en>.Illai;
        }

        seyal add_if_pos(a : en, b : en) : Thervu<en> {
            edu va := maybe_positive(a)?;
            edu vb := maybe_positive(b)?;
            thiruppu Thervu<en>.Ulladhu(va + vb);
        }

        seyal thodakkam() : en {
            edu maari score : en = 0;

            poruthu compute_double(20, 2) {
                nilai Mudivu<en, en>.Ok(v) { score += v; } // +20
                nilai Mudivu<en, en>.Err(e) { score += e; }
            }
            poruthu compute_double(20, 0) {
                nilai Mudivu<en, en>.Ok(v) { score += v; }
                nilai Mudivu<en, en>.Err(e) { score += e; } // +99 -> 119
            }
            poruthu add_if_pos(5, 6) {
                nilai Thervu<en>.Ulladhu(v) { score += v; } // +11 -> 130
                nilai Thervu<en>.Illai { score += 1; }
            }
            poruthu add_if_pos(5, -1) {
                nilai Thervu<en>.Ulladhu(v) { score += v; }
                nilai Thervu<en>.Illai { score += 2; } // +2 -> 132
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
                ptr : *en;
                delta : en;
            pothu:
                uruvakku(p : *en, d : en) {
                    suya.ptr = p;
                    suya.delta = d;
                    *suya.ptr += 1;
                }
                azhi() {
                    *suya.ptr += suya.delta;
                }
        }

        seyal helper(out : *en) : en {
            edu c1 := ScopedCounter(out, 10);
            {
                edu c2 := ScopedCounter(out, 20);
                // c2 destroyed at inner block exit (+20)
            }
            // c1 destroyed at return (+10)
            thiruppu *out; // Wait: *out is evaluated BEFORE c1's azhi() runs!
        }

        seyal thodakkam() : en {
            edu maari val : en = 0;
            edu mid := helper(&val); // 1 + 1 + 20 = 22
            thiruppu mid + val;      // 22 + 32 = 54
        }
    )");
    IYAL_ASSERT_EQ(rc, 54);
}

IYAL_TEST(m3_slices_and_bounds) {
    int rc = compileAndRun(R"(
        seyal sum_slice(xs : [en]) : en {
            edu maari acc : en = 0;
            ovvondraga x ul xs {
                acc += x;
            }
            thiruppu acc;
        }

        seyal thodakkam() : en {
            edu maari arr : [en; 5] = [10, 20, 30, 40, 50];
            edu whole : [en] = arr;
            edu mid : [en] = arr[1..4];   // [20, 30, 40]
            edu tail : [en] = mid[1..];   // [30, 40]
            edu head : [en] = arr[..2];   // [10, 20]

            edu maari total : en = sum_slice(arr); // 150
            total += whole.alavu aaga en;          // +5 -> 155
            total += arr.alavu aaga en;            // +5 -> 160
            total += sum_slice(mid);               // +90 -> 250
            total += sum_slice(tail);              // +70 -> 320
            total += sum_slice(head);              // +30 -> 350

            // Mutate through slice and verify underlying array changed
            tail[0] = 35; // arr[2] becomes 35
            total += arr[2]; // +35 -> 385

            // Pointer slice
            edu p : *en = &arr[0];
            edu pslice : [en] = p[0..2];
            total += pslice[1]; // +20 -> 405

            // String slice
            edu s : sorgal = "iyal";
            edu sub_s : sorgal = s[1..3]; // "ya"
            total += sub_s.alavu aaga en; // +2 -> 407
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
        seyal apply_fn(f : seyal(en) : en, x : en) : en {
            thiruppu f(x);
        }

        seyal double_it(x : en) : en {
            thiruppu x * 2;
        }

        seyal make_adder(k : en) : seyal(en) : en {
            thiruppu seyal(x : en) : en => x + k;
        }

        seyal make_counter(start : en) : seyal() : en {
            edu maari count : en = start;
            thiruppu seyal() : en {
                count += 1;
                thiruppu count;
            };
        }

        vagai Box vaguppu {
            pothu:
                val : en;
                uruvakku(v : en) { suya.val = v; }
                seyal make_getter() : seyal(en) : en {
                    thiruppu seyal(delta : en) : en => suya.val + delta;
                }
        }

        seyal thodakkam() : en {
            edu factor : en = 10;
            edu maari score : en = apply_fn(seyal(x : en) : en => x + factor, 5); // 15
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
        seku sorgal { sorgal_samam, sorgal_ser, SorgalValar }

        seyal build_label(tag : sorgal, code : en) : sorgal {
            edu maari sb := SorgalValar();
            sb.serkkavum(tag);
            sb.serkkavum_ezhuthu(':');
            sb.serkkavum_en(code);
            thiruppu sb.sorgal_aakku();
        }

        seyal thodakkam() : en {
            edu maari score : en = 0;

            edu a : sorgal = "Iyal";
            edu maari b : sorgal = a + "Lang";
            b += "!";
            @(sorgal_samam(b, "IyalLang!")) enil { score += 10; } // 10

            edu c := sorgal_ser("hi ", "there");
            @(sorgal_samam(c, "hi there")) enil { score += 10; }  // 20

            edu n : en = 42;
            edu ok : boolium = aam;
            edu ch : ezhuthu = 'Z';
            edu msg : sorgal = "n={n}, ok={ok}, ch={ch}, next={n + 1} \{lit\}";
            @(sorgal_samam(msg, "n=42, ok=aam, ch=Z, next=43 \{lit\}")) enil { score += 25; } // 45

            edu lbl := build_label("ERR", -7);
            @(sorgal_samam(lbl, "ERR:-7")) enil { score += 20; } // 65

            thiruppu score;
        }
    )");
    IYAL_ASSERT_EQ(rc, 65);
}

IYAL_TEST(m6_oppu_interfaces_defaults_named_args) {
    int rc = compileAndRun(R"(
        vagai Scorable oppu {
            seyal score_val() : en;
        }

        vagai Player vaguppu : Scorable {
            thani:
                pts : en;
            pothu:
                uruvakku(pts : en = 10) {
                    suya.pts = pts;
                }
                seyal score_val() : en {
                    thiruppu suya.pts;
                }
        }

        vagai Cfg vaguppu {
            pothu:
                a : en;
                b : en;
                c : en;
                uruvakku(a : en = 1, b : en = 2, c : en = 3) {
                    suya.a = a;
                    suya.b = b;
                    suya.c = c;
                }
        }

        seyal bonus<T : Scorable>(item : T, mult : en = 2, extra : en = 5) : en {
            thiruppu item.score_val() * mult + extra;
        }

        seyal weighted(x : en, y : en = 10, z : en = 1) : en {
            thiruppu x * 10 + y - z;
        }

        seyal thodakkam() : en {
            edu p1 := Player();                 // default pts = 10
            edu p2 := Player(pts: 7);           // named ctor arg
            edu maari res : en = 0;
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
            vagai Printable oppu { seyal fmt() : en; }
            vagai NoImpl vaguppu { pothu: uruvakku() {} }
            seyal show<T : Printable>(x : T) : en { thiruppu x.fmt(); }
            seyal thodakkam() : en {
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
        seku sorgal { sorgal_samam }
        seku nool { Nool, Thadai, Vaaykal }
        seku json { json_padi, json_azhikkavum, JsonVagai }

        seyal thodakkam(args : [sorgal]) : en {
            edu maari score : en = 0;

            // 1. CLI args
            @(args.alavu == 3 && sorgal_samam(args[1], "alpha") && sorgal_samam(args[2], "beta")) enil {
                score += 20;
            }

            // 2. Thread + Mutex + Bounded Channel
            edu maari shared_sum : en = 0;
            edu maari mu := Thadai();
            edu maari ch := Vaaykal<en>(4);

            edu mu_ptr : *Thadai = &mu;
            edu ch_ptr : *Vaaykal<en> = &ch;
            edu sum_ptr : *en = &shared_sum;

            {
                edu t1 := Nool(seyal() : inmai {
                    edu maari i : en = 1;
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

            edu maari chan_total : en = 0;
            edu maari k : en = 0;
            @(k < 4) varai {
                chan_total += ch.peru();
                k += 1;
            }
            @(shared_sum == 10 && chan_total == 100) enil {
                score += 30;
            }

            // 3. Pure-Iyal JSON parser & DOM
            edu root := json_padi("\{ \"name\": \"Iyal\", \"ver\": 7, \"ok\": true, \"nums\": [5, 10, 15] \}");
            @(root != verumai && root.vagai_kandu() == JsonVagai.J_PORUL) enil {
                @(sorgal_samam(root.saavi_peru("name").sorgal_peru(), "Iyal")) enil { score += 10; }
                @(root.saavi_peru("ver").int_peru() == 7) enil { score += 10; }
                @(root.saavi_peru("ok").bool_peru()) enil { score += 10; }
                edu nums := root.saavi_peru("nums");
                @(nums.alavu_kandu() == 3) enil {
                    score += nums.uru_peru(2).int_peru(); // +15
                }
            }
            json_azhikkavum(root);

            thiruppu score; // 20 + 30 + 10 + 10 + 10 + 15 = 95
        }
    )", "alpha beta");
    IYAL_ASSERT_EQ(rc, 95);
}

IYAL_TEST(m8_jit_dwarf_cache_and_lsp) {
    auto tmpDir = std::filesystem::temp_directory_path();
    std::string jitSrc = R"(
        seku sorgal { sorgal_samam }
        seyal add(a : en, b : en = 10) : en { thiruppu a + b; }
        seyal thodakkam(args : [sorgal]) : en {
            edu maari res : en = add(30); // 40
            @(args.alavu >= 2 && sorgal_samam(args[1], "jit_ok")) enil {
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
            std::string prog = "seyal thodakkam() : en { thiruppu 77; }\n";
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
        std::string m2 = "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"file:///tmp/test.iyal\",\"languageId\":\"iyal\",\"version\":1,\"text\":\"seyal my_fn(x : en) : en { thiruppu x + 1; }\"}}}";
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
        IYAL_ASSERT(out.find("my_fn : seyal(en) : en") != std::string::npos);
        std::filesystem::remove(inFile);
        std::filesystem::remove(outFile);
    }
}

int main() {
    return iyal_test::runAll();
}
