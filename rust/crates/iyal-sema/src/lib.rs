pub mod ast_cloner;
pub mod mir;
pub mod module_loader;
pub mod output;
pub mod sema;
pub mod types;

pub use module_loader::ModuleLoader;
pub use output::*;
pub use sema::SemanticAnalyzer;
pub use types::*;

#[cfg(test)]
mod tests {
    use super::*;
    use iyal_ast::ast::resolve_target_os_arch;
    use iyal_lexer::Lexer;
    use iyal_parser::Parser;

    fn analyze_src(src: &str) -> SemaOutput {
        let mut lex = Lexer::new(src, "test.iyal");
        let toks = lex.tokenize_all();
        assert!(!lex.has_errors(), "lex errors: {:?}", lex.errors());
        let mut parser = Parser::new(toks);
        let prog = parser.parse_program();
        assert!(!parser.has_errors(), "parse errors: {:?}", parser.errors());
        let (os, arch) = resolve_target_os_arch("");
        let mut loader = ModuleLoader::new(os.to_string(), arch.to_string());
        let sema = SemanticAnalyzer::new("test.iyal".to_string(), src.to_string(), "");
        sema.analyze(&prog, "test.iyal", &mut loader)
    }

    #[test]
    fn analyzes_basic_program_and_generics() {
        let out = analyze_src(
            r#"
vagai Pair<A, B> kattamaippu {
    first : A;
    second : B;
}
seyal id<T>(x : T) : T { thiruppu x; }
seyal thodakkam() : en64 {
    edu p := Pair<en64, sorgal> { first: 10, second: "hi" };
    edu n := id(p.first);
    thiruppu n;
}
"#,
        );
        assert!(!out.has_errors, "sema errors: {:?}", out.diagnostics);
        assert!(out.structs.contains_key("Pair__en64__sorgal"));
        assert!(out.funcs.contains_key("id__en64"));
        assert!(!out.mir.functions.is_empty());
    }

    #[test]
    fn detects_immutable_assignment_and_let_else_irrefutable() {
        let out1 = analyze_src(
            r#"
seyal thodakkam() : en64 {
    edu x := 5;
    x = 6;
    thiruppu x;
}
"#,
        );
        assert!(out1.has_errors);

        let out2 = analyze_src(
            r#"
seyal thodakkam() : en64 {
    edu y := 42;
    edu z = y illayanil { thiruppu 0; };
    thiruppu z;
}
"#,
        );
        assert!(out2.has_errors);
    }

    #[test]
    fn analyzes_labeled_loops_closures_and_value_blocks() {
        let out = analyze_src(
            r#"
seyal thodakkam() : en64 {
    edu maari total : en64 = 0;
    @outer: ovvoru (edu maari i := 0; i < 4; i += 1) {
        @(i == 2) enil { niruthu @outer; }
        total += i;
    }
    edu f := (x : en64) : en64 => x + total;
    edu v := @(total > 0) enil { 10 } illayanil { 20 };
    thiruppu f(v);
}
"#,
        );
        assert!(!out.has_errors, "sema errors: {:?}", out.diagnostics);
        assert_eq!(out.lambda_list.len(), 1);
    }
}
