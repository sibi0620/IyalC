#include "codegen/CodeGen.hpp"
#include "diagnostics/DiagnosticEngine.hpp"
#include "lexer/Lexer.hpp"
#include "parser/Parser.hpp"
#include "semantics/Frontend.hpp"
#include "semantics/ModuleLoader.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace iyal;
namespace fs = std::filesystem;

#define IYAL_ASSERT(cond)                                                                                     \
    do {                                                                                                      \
        if (!(cond)) {                                                                                        \
            std::cerr << "[FAIL] " << __func__ << ": Assertion failed: " << #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                                                             \
            return false;                                                                                     \
        }                                                                                                     \
    } while (0)

#define IYAL_ASSERT_EQ(a, b)                                                                                  \
    do {                                                                                                      \
        if ((a) != (b)) {                                                                                     \
            std::cerr << "[FAIL] " << __func__ << ": Assertion failed: " << #a << " == " << #b << " (" << (a) \
                      << " != " << (b) << ") at " << __FILE__ << ":" << __LINE__ << "\n";                     \
            return false;                                                                                     \
        }                                                                                                     \
    } while (0)

struct CwdGuard {
    fs::path prev;
    CwdGuard() : prev(fs::current_path()) {}
    ~CwdGuard() {
        std::error_code ec;
        fs::current_path(prev, ec);
    }
};

static std::string findBuiltTool(const std::string& name) {
    std::vector<fs::path> candidates;
#ifdef IYAL_BUILD_BIN_DIR
    fs::path buildDir(IYAL_BUILD_BIN_DIR);
#ifdef _WIN32
    candidates.push_back(buildDir / (name + ".exe"));
#else
    candidates.push_back(buildDir / name);
#endif
#endif
    for (const auto& c : candidates) {
        if (fs::exists(c)) return c.string();
    }
    return "";
}

static int runShellCmd(const std::string& cmd) {
    int rc = std::system(cmd.c_str());
#ifdef _WIN32
    return rc;
#else
    if (rc == -1) return -1;
    if (WIFEXITED(rc)) return WEXITSTATUS(rc);
    return rc;
#endif
}

static void writeTextFile(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary);
    ofs << text;
}

static int compileFileAndJitRun(const std::string& entryPath,
                                const std::vector<std::string>& searchDirs,
                                ModuleCache* modCache = nullptr) {
    std::ifstream ifs(entryPath, std::ios::binary);
    if (!ifs) return -999;
    std::string src((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());

    FrontendResult fe = runFrontendPipeline(src, entryPath, searchDirs, modCache, true);
    if (fe.hasErrors) {
        DiagnosticEngine diag(src);
        diag.registerSource(entryPath, src);
        populateDiagnosticsFromFrontend(diag, fe);
        diag.printAll(std::cerr);
        return -998;
    }

    CodeGen cg(*fe.sema, "v10_mod");
    if (!cg.generate(*fe.program)) {
        for (const auto& e : cg.errors()) std::cerr << "CG error: " << e << "\n";
        return -997;
    }
    cg.optimize(OptLevel::O1, true);
    std::string err;
    int rc = cg.runJIT({"v10_test"}, err);
    if (!err.empty()) {
        std::cerr << "JIT error: " << err << "\n";
        return -996;
    }
    return rc;
}

static bool test_hierarchical_reexport_namespace_and_aliases() {
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v10_imports";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    writeTextFile(tmpDir / "engine" / "math" / "vec.iyal", R"(
thoguppu vec;

maradha SCALE : en64 = 10;

vagai Vec2i kattamaippu {
    x : en64;
    y : en64;
}

seyal vec_add(a : Vec2i, b : Vec2i) : Vec2i {
    thiruppu Vec2i { x: a.x + b.x, y: a.y + b.y };
}
)");

    writeTextFile(tmpDir / "engine" / "physics" / "mod.iyal", R"(
thoguppu physics;

pothu serku engine/math/vec { Vec2i };

seyal step_pos(p : Vec2i) : Vec2i {
    thiruppu Vec2i { x: p.x + 2, y: p.y + 3 };
}
)");

    writeTextFile(tmpDir / "utils" / "helper.iyal", R"(
thoguppu helper;

thani seyal secret_mul(v : en64) : en64 {
    thiruppu v * 7;
}

seyal public_mul(v : en64) : en64 {
    thiruppu secret_mul(v);
}
)");

    fs::path mainPath = tmpDir / "main.iyal";
    writeTextFile(mainPath, R"(
serku V aaga engine.math.vec;
serku engine/physics { phys_step aaga step_pos, Vi aaga Vec2i };
serku "utils/helper.iyal" { public_mul };
serku K aaga kanitham { Vec2, vec2Dot, Xorshift64, sq aaga sqrtThasam };

seyal thodakkam() : en64 {
    // 1. Whole-module namespace + qualified type + qualified struct literal + qualified const
    edu a : V.Vec2i = V.Vec2i { x: 2, y: 3 };
    edu b := V.vec_add(a, V.Vec2i { x: 1, y: 4 });
    // b.x = 3, b.y = 7, V.SCALE = 10 -> 20
    edu s1 : en64 = b.x + b.y + V.SCALE;

    // 2. Re-export + per-item aliases (phys_step, Vi)
    edu p2 : Vi = phys_step(Vi { x: 5, y: 6 }); // (7, 9) -> 16
    edu s2 : en64 = p2.x + p2.y;

    // 3. Relative path string inside `seku "..."`
    edu s3 : en64 = public_mul(3); // 21

    // 4. Module alias with struct (`K.Vec2`), class (`K.Xorshift64`), & per-item alias (`K.sq`)
    edu kv : K.Vec2 = K.Vec2 { x: 3.0, y: 4.0 };
    edu len2 : en64 = K.vec2Dot(kv, kv) aaga en64; // 25
    edu rt : en64 = K.sq(16.0) aaga en64;            // 4
    edu rng : K.Xorshift64 = K.Xorshift64(42 aaga u_en64);
    edu rval : en64 = rng.varambu(10); // in [0, 9]

    // Wait for predictable offset: 20 + 16 + 21 + 25 + 4 = 86 (assert rng >= 0)
    @(rval < 0 || rval >= 10) enil { thiruppu 1; }
    thiruppu s1 + s2 + s3 + len2 + rt;
}
)");

    ModuleCache sharedCache;
    std::vector<std::string> searchDirs{tmpDir.string(), fs::current_path().string()};
    int rc1 = compileFileAndJitRun(mainPath.string(), searchDirs, &sharedCache);
    IYAL_ASSERT_EQ(rc1, 86);

    // Second compile reuses cached parsedModules AST cleanly
    IYAL_ASSERT(!sharedCache.parsedModules.empty());
    int rc2 = compileFileAndJitRun(mainPath.string(), searchDirs, &sharedCache);
    IYAL_ASSERT_EQ(rc2, 86);

    fs::remove_all(tmpDir, ec);
    return true;
}

static bool test_cycle_detection_visibility_and_multifile_diag() {
    fs::path tmpDir = fs::temp_directory_path() / "iyal_v10_diag_cycle";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    // Subtest A: Circular import A -> B -> A detected cleanly
    writeTextFile(tmpDir / "cyc_a.iyal", "thoguppu cyc_a;\nserku cyc_b { b_fn };\nseyal a_fn() : en64 { thiruppu 1; }\n");
    writeTextFile(tmpDir / "cyc_b.iyal", "thoguppu cyc_b;\nserku cyc_a { a_fn };\nseyal b_fn() : en64 { thiruppu 2; }\n");
    fs::path cycMain = tmpDir / "cyc_main.iyal";
    std::string cycSrc = "serku cyc_a { a_fn };\nseyal thodakkam() : en64 { thiruppu a_fn(); }\n";
    writeTextFile(cycMain, cycSrc);

    FrontendResult cycFe = runFrontendPipeline(cycSrc, cycMain.string(), {tmpDir.string()}, nullptr, true);
    IYAL_ASSERT(cycFe.hasErrors);
    bool foundCycleMsg = false;
    for (const auto& d : cycFe.diagnostics) {
        if (d.message.find("Circular module import detected") != std::string::npos) {
            foundCycleMsg = true;
            break;
        }
    }
    IYAL_ASSERT(foundCycleMsg);

    // Subtest B: Importing a `thani` (private) top-level symbol is rejected
    writeTextFile(tmpDir / "priv_mod.iyal", R"(
thoguppu priv_mod;
thani seyal hidden_helper() : en64 { thiruppu 99; }
seyal visible_fn() : en64 { thiruppu hidden_helper(); }
)");
    fs::path privMain = tmpDir / "priv_main.iyal";
    std::string privSrc = "serku priv_mod { hidden_helper };\nseyal thodakkam() : en64 { thiruppu hidden_helper(); }\n";
    writeTextFile(privMain, privSrc);

    FrontendResult privFe = runFrontendPipeline(privSrc, privMain.string(), {tmpDir.string()}, nullptr, true);
    IYAL_ASSERT(privFe.hasErrors);
    bool foundPrivMsg = false;
    for (const auto& d : privFe.diagnostics) {
        if (d.message.find("thani") != std::string::npos) {
            foundPrivMsg = true;
            break;
        }
    }
    IYAL_ASSERT(foundPrivMsg);

    // Subtest C: Multi-file DiagnosticEngine formats snippet from imported module source
    writeTextFile(tmpDir / "bad_mod.iyal", "thoguppu bad_mod;\nseyal oops() : en64 {\n    thiruppu unknown_symbol_xyz;\n}\n");
    fs::path badMain = tmpDir / "bad_main.iyal";
    std::string badSrc = "serku bad_mod;\nseyal thodakkam() : en64 { thiruppu oops(); }\n";
    writeTextFile(badMain, badSrc);

    FrontendResult badFe = runFrontendPipeline(badSrc, badMain.string(), {tmpDir.string()}, nullptr, true);
    IYAL_ASSERT(badFe.hasErrors);
    DiagnosticEngine diag(badSrc);
    diag.registerSource(badMain.string(), badSrc);
    populateDiagnosticsFromFrontend(diag, badFe);
    IYAL_ASSERT(!diag.diagnostics().empty());
    std::string formatted = diag.format(diag.diagnostics().front());
    IYAL_ASSERT(formatted.find("unknown_symbol_xyz") != std::string::npos);

    // Subtest D: Importing a normal entry file without `thoguppu` is rejected, and `thodakkam` inside a module is rejected
    writeTextFile(tmpDir / "plain_prog.iyal", "seyal f() : en64 { thiruppu 1; }\nseyal thodakkam() : en64 { thiruppu f(); }\n");
    std::string impPlainSrc = "serku plain_prog { f };\nseyal thodakkam() : en64 { thiruppu f(); }\n";
    FrontendResult plainFe = runFrontendPipeline(impPlainSrc, (tmpDir / "imp_plain.iyal").string(), {tmpDir.string()}, nullptr, true);
    IYAL_ASSERT(plainFe.hasErrors);
    bool foundMissingHeader = false;
    for (const auto& d : plainFe.diagnostics) {
        if (d.message.find("thoguppu") != std::string::npos) {
            foundMissingHeader = true;
            break;
        }
    }
    IYAL_ASSERT(foundMissingHeader);

    std::string modWithMain = "thoguppu broken_mod;\nseyal thodakkam() : en64 { thiruppu 0; }\n";
    FrontendResult modMainFe = runFrontendPipeline(modWithMain, (tmpDir / "broken_mod.iyal").string(), {tmpDir.string()}, nullptr, true);
    IYAL_ASSERT(modMainFe.hasErrors);

    fs::remove_all(tmpDir, ec);
    return true;
}

static bool test_manifest_package_imports_and_pipeline_cli() {
    CwdGuard cwdGuard;
    std::string iyalc = findBuiltTool("iyalc");
    IYAL_ASSERT(!iyalc.empty());

    fs::path rootDir = fs::temp_directory_path() / "iyal_v10_pkg";
    std::error_code ec;
    fs::remove_all(rootDir, ec);

    // Dependency package `mycodec`
    writeTextFile(rootDir / "mycodec" / "src" / "codec.iyal", R"(
thoguppu codec;

seyal encode_val(x : en64) : en64 {
    thiruppu x * 3 + 5;
}
)");

    // Consumer app using `seku mycodec/codec { encode_val }`
    fs::path appDir = rootDir / "app";
    writeTextFile(appDir / "iyal.toml", R"(
[package]
name = "v10app"
version = "0.1.0"
entry = "src/main.iyal"
opt = "O2"

[dependencies]
mycodec = { path = "../mycodec" }
)");
    writeTextFile(appDir / "src" / "main.iyal", R"(
serku mycodec/codec { encode_val };

seyal thodakkam() : en64 {
    thiruppu encode_val(15); // 50
}
)");

    fs::current_path(appDir);
    std::string buildCmd = "\"" + iyalc + "\" build --timings";
    IYAL_ASSERT_EQ(runShellCmd(buildCmd), 0);

    // Second build exercises incremental BuildCache hit
    IYAL_ASSERT_EQ(runShellCmd(buildCmd), 0);

    fs::path exePath = appDir / "build" /
#ifdef _WIN32
                       "v10app.exe";
#else
                       "v10app";
#endif
    IYAL_ASSERT(fs::exists(exePath));
    IYAL_ASSERT_EQ(runShellCmd("\"" + exePath.string() + "\""), 50);

    fs::current_path(cwdGuard.prev);
    fs::remove_all(rootDir, ec);
    return true;
}

int main() {
    std::vector<std::pair<std::string, bool (*)()>> tests = {
        {"v10_hierarchical_reexport_namespace_and_aliases", test_hierarchical_reexport_namespace_and_aliases},
        {"v10_cycle_detection_visibility_and_multifile_diag", test_cycle_detection_visibility_and_multifile_diag},
        {"v10_manifest_package_imports_and_pipeline_cli", test_manifest_package_imports_and_pipeline_cli},
    };

    int passed = 0;
    for (const auto& t : tests) {
        if (t.second()) {
            std::cout << "[PASS] " << t.first << "\n";
            ++passed;
        }
    }
    std::cout << "Summary: " << passed << " passed, " << (tests.size() - passed) << " failed.\n";
    return passed == static_cast<int>(tests.size()) ? 0 : 1;
}
