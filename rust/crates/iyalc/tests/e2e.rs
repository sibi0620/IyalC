use std::process::Command;

fn write_temp_iyal(name: &str, content: &str) -> std::path::PathBuf {
    let p = std::env::temp_dir().join(format!("iyal_e2e_{}_{}.iyal", name, std::process::id()));
    std::fs::write(&p, content).unwrap();
    p
}

#[test]
fn cli_runs_program_with_generics_loops_classes_and_closures() {
    let exe = env!("CARGO_BIN_EXE_iyalc");
    let src = r#"
vagai Accumulator vaguppu {
    pothu:
        total : en64;
        uruvakku(start : en64) {
            suya.total = start;
        }
        seyal add(n : en64) : inmai {
            suya.total += n;
        }
}

seyal thodakkam() : en64 {
    edu maari acc := Accumulator.new(10);
    edu f := (x : en64) : en64 => x * 2;
    @outer: ovvoru (edu maari i := 0; i < 5; i += 1) {
        @(i == 3) enil { niruthu @outer; }
        acc.add(f(i));
    }
    // 10 + 0 + 2 + 4 = 16
    urudhi!(acc.total == 16);
    edu res := @(acc.total == 16) enil { acc.total + 26 } illayanil { 0 };
    thiruppu res;
}
"#;
    let file = write_temp_iyal("full", src);
    let out = Command::new(exe)
        .arg("run")
        .arg(&file)
        .arg("-O2")
        .arg("--no-cache")
        .output()
        .expect("failed launching iyalc");
    let _ = std::fs::remove_file(&file);
    assert_eq!(
        out.status.code(),
        Some(42),
        "stdout: {}\nstderr: {}",
        String::from_utf8_lossy(&out.stdout),
        String::from_utf8_lossy(&out.stderr)
    );
}

#[test]
fn cli_runs_sothanai_unit_tests_and_emit_mir() {
    let exe = env!("CARGO_BIN_EXE_iyalc");
    let src = r#"
sothanai "arithmetic_and_format" {
    edu s := format!("{} + {} = {}", 2, 3, 2 + 3);
    urudhi!(s == "2 + 3 = 5");
}
seyal thodakkam() : en64 { thiruppu 0; }
"#;
    let file = write_temp_iyal("sothanai", src);
    let mir_out = Command::new(exe)
        .arg("check")
        .arg(&file)
        .arg("--emit-mir")
        .output()
        .expect("failed launching iyalc check");
    assert!(
        mir_out.status.success(),
        "stderr: {}",
        String::from_utf8_lossy(&mir_out.stderr)
    );
    assert!(String::from_utf8_lossy(&mir_out.stdout).contains("fn thodakkam"));

    let test_out = Command::new(exe)
        .arg("test")
        .arg(&file)
        .arg("--no-cache")
        .output()
        .expect("failed launching iyalc test");
    let _ = std::fs::remove_file(&file);
    assert!(
        test_out.status.success(),
        "stdout: {}\nstderr: {}",
        String::from_utf8_lossy(&test_out.stdout),
        String::from_utf8_lossy(&test_out.stderr)
    );
    assert!(String::from_utf8_lossy(&test_out.stdout).contains("TEST PASS: arithmetic_and_format"));
}

#[test]
fn cli_imports_stdlib_pattiyal_and_executes() {
    let exe = env!("CARGO_BIN_EXE_iyalc");
    let manifest_dir = std::path::PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let repo_root = manifest_dir.parent().unwrap().parent().unwrap().parent().unwrap();
    let std_dir = repo_root.join("std");
    let src = r#"
serku pattiyal { Pattiyal };

seyal thodakkam() : en64 {
    edu maari list := Pattiyal<en64>.new(4);
    list.serkkavum(10);
    list.serkkavum(20);
    list.serkkavum(30);
    edu a := list.edukkavum(1);
    edu b := list.neekkuKadaisi();
    urudhi!(a + b == 50);
    thiruppu a + b;
}
"#;
    let file = write_temp_iyal("stdlib_pattiyal", src);
    let out = Command::new(exe)
        .env("IYAL_STD_PATH", &std_dir)
        .arg("run")
        .arg(&file)
        .arg("--no-cache")
        .output()
        .expect("failed launching iyalc with std");
    let _ = std::fs::remove_file(&file);
    assert_eq!(
        out.status.code(),
        Some(50),
        "stdout: {}\nstderr: {}",
        String::from_utf8_lossy(&out.stdout),
        String::from_utf8_lossy(&out.stderr)
    );
}
