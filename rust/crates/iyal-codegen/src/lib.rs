pub mod cache;
pub mod ir;
pub mod toolchain;

pub use ir::IrGenerator;
pub use toolchain::{compile_and_link_ir, find_clang, find_runtime_c, CompileOptions};

#[cfg(test)]
mod tests {
    use super::*;
    use iyal_ast::ast::resolve_target_os_arch;
    use iyal_lexer::Lexer;
    use iyal_parser::Parser;
    use iyal_sema::{ModuleLoader, SemanticAnalyzer};

    #[test]
    fn emits_and_executes_native_llvm_ir_via_clang() {
        let src = r#"
vagai Pair<A, B> kattamaippu {
    first : A;
    second : B;
}

seyal add_pair<T>(p : Pair<T, T>) : T {
    thiruppu p.first + p.second;
}

seyal thodakkam() : en64 {
    edu p := Pair<en64, en64> { first: 17, second: 25 };
    edu sum := add_pair(p);
    edu msg := format!("sum={}", sum);
    urudhi!(msg == "sum=42");
    urudhi!(type_name!(en64) == "en64");
    urudhi!(field_count!(Pair<en64, en64>) == 2);
    thiruppu sum;
}
"#;
        let mut lex = Lexer::new(src, "e2e.iyal");
        let toks = lex.tokenize_all();
        assert!(!lex.has_errors(), "lex errors: {:?}", lex.errors());
        let mut parser = Parser::new(toks);
        let prog = parser.parse_program();
        assert!(!parser.has_errors(), "parse errors: {:?}", parser.errors());
        let (os, arch) = resolve_target_os_arch("");
        let mut loader = ModuleLoader::new(os.to_string(), arch.to_string());
        let sema = SemanticAnalyzer::new("e2e.iyal".into(), src.into(), "");
        let out = sema.analyze(&prog, "e2e.iyal", &mut loader);
        assert!(!out.has_errors, "sema errors: {:?}", out.diagnostics);

        let ir = IrGenerator::generate(&out, "", false, 2);
        let exe_out = std::env::temp_dir().join(format!("iyal_codegen_test_{}.exe", std::process::id()));
        let opts = CompileOptions {
            opt_level: 2,
            output_path: exe_out.to_string_lossy().to_string(),
            no_cache: true,
            ..Default::default()
        };
        let bin = compile_and_link_ir(&ir, &opts, "e2e").expect("clang compile failed");
        let status = std::process::Command::new(&bin)
            .status()
            .expect("failed running native executable");
        let _ = std::fs::remove_file(&bin);
        assert_eq!(status.code(), Some(42), "IR:\n{}", ir);
    }
}
