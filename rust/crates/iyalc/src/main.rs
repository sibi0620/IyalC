use std::path::Path;
use std::process::{Command, ExitCode};
use std::time::Instant;

use iyal_ast::ast::resolve_target_os_arch;
use iyal_codegen::{compile_and_link_ir, CompileOptions, IrGenerator};
use iyal_diagnostics::DiagnosticEngine;
use iyal_fmt::format_iyal_source;
use iyal_lexer::Lexer;
use iyal_parser::Parser;
use iyal_sema::mir::dump_mir;
use iyal_sema::{ModuleLoader, SemanticAnalyzer};

const VERSION: &str = "0.18.1 (Rust)";

fn print_usage() {
    println!(
        "iyalc {} - Iyal Programming Language Compiler\n\n\
USAGE:\n  \
  iyalc [command] <input.iyal> [options]\n\n\
COMMANDS:\n  \
  build       Compile to executable/library (default)\n  \
  run         Compile and immediately execute\n  \
  check       Run lexer, parser, and semantic analysis only\n  \
  test        Build and run 'sothanai' unit test blocks\n  \
  fmt         Format Iyal source file in place (use --check to verify)\n\n\
OPTIONS:\n  \
  -o <file>           Output file path\n  \
  -O0 / -O1 / -O2 / -O3  Optimization level\n  \
  -g, --debug         Emit DWARF debug info\n  \
  -c                  Compile only to object file\n  \
  --lib               Build static library\n  \
  --shared            Build shared library\n  \
  --emit-llvm         Emit LLVM IR (.ll)\n  \
  --emit-mir          Dump optimized MIR to stdout\n  \
  --emit-ast          Dump AST summary to stdout\n  \
  --run               Execute after building\n  \
  --test              Run 'sothanai' test blocks\n  \
  --check             Check only (no codegen)\n  \
  --target <triple>   Cross-compilation target triple\n  \
  --sanitize <kind>   Enable sanitizer (e.g. address, undefined)\n  \
  -I <dir>            Add module search path\n  \
  -L <dir>            Add linker library search path\n  \
  -l <lib>            Link external library\n  \
  --timings           Print phase timings\n  \
  --no-cache          Disable build cache\n  \
  -v, --version       Print compiler version\n  \
  -h, --help          Print help\n",
        VERSION
    );
}

struct CliArgs {
    input_file: String,
    check_only: bool,
    run_after: bool,
    test_mode: bool,
    fmt_mode: bool,
    emit_mir: bool,
    emit_ast: bool,
    timings: bool,
    search_paths: Vec<String>,
    run_args: Vec<String>,
    compile: CompileOptions,
}

fn parse_args() -> Result<Option<CliArgs>, String> {
    let raw: Vec<String> = std::env::args().skip(1).collect();
    if raw.is_empty() {
        print_usage();
        return Ok(None);
    }

    let mut args = CliArgs {
        input_file: String::new(),
        check_only: false,
        run_after: false,
        test_mode: false,
        fmt_mode: false,
        emit_mir: false,
        emit_ast: false,
        timings: false,
        search_paths: Vec::new(),
        run_args: Vec::new(),
        compile: CompileOptions::default(),
    };

    let mut i = 0;
    if let Some(first) = raw.first() {
        match first.as_str() {
            "build" => i = 1,
            "run" => {
                args.run_after = true;
                i = 1;
            }
            "check" => {
                args.check_only = true;
                i = 1;
            }
            "test" => {
                args.test_mode = true;
                args.run_after = true;
                i = 1;
            }
            "fmt" => {
                args.fmt_mode = true;
                i = 1;
            }
            "-v" | "--version" => {
                println!("iyalc {}", VERSION);
                return Ok(None);
            }
            "-h" | "--help" => {
                print_usage();
                return Ok(None);
            }
            _ => {}
        }
    }

    while i < raw.len() {
        let a = &raw[i];
        match a.as_str() {
            "-v" | "--version" => {
                println!("iyalc {}", VERSION);
                return Ok(None);
            }
            "-h" | "--help" => {
                print_usage();
                return Ok(None);
            }
            "--" => {
                args.run_args.extend(raw[i + 1..].iter().cloned());
                break;
            }
            "-o" => {
                i += 1;
                if i >= raw.len() {
                    return Err("Missing argument after '-o'".into());
                }
                args.compile.output_path = raw[i].clone();
            }
            "-O0" => args.compile.opt_level = 0,
            "-O1" => args.compile.opt_level = 1,
            "-O2" => args.compile.opt_level = 2,
            "-O3" => args.compile.opt_level = 3,
            "-g" | "--debug" => args.compile.debug_info = true,
            "-c" => args.compile.compile_only = true,
            "--lib" => args.compile.static_lib = true,
            "--shared" => args.compile.shared_lib = true,
            "--emit-llvm" => args.compile.emit_llvm = true,
            "--emit-mir" => args.emit_mir = true,
            "--emit-ast" => args.emit_ast = true,
            "--run" => args.run_after = true,
            "--test" => {
                args.test_mode = true;
                args.run_after = true;
            }
            "--check" => args.check_only = true,
            "--timings" => args.timings = true,
            "--no-cache" => args.compile.no_cache = true,
            "--target" => {
                i += 1;
                if i >= raw.len() {
                    return Err("Missing argument after '--target'".into());
                }
                args.compile.target_triple = raw[i].clone();
            }
            "-I" => {
                i += 1;
                if i >= raw.len() {
                    return Err("Missing argument after '-I'".into());
                }
                args.search_paths.push(raw[i].clone());
            }
            "-L" => {
                i += 1;
                if i >= raw.len() {
                    return Err("Missing argument after '-L'".into());
                }
                args.compile.lib_dirs.push(raw[i].clone());
            }
            "-l" => {
                i += 1;
                if i >= raw.len() {
                    return Err("Missing argument after '-l'".into());
                }
                args.compile.link_libs.push(raw[i].clone());
            }
            s if s.starts_with("--target=") => {
                args.compile.target_triple = s.trim_start_matches("--target=").to_string();
            }
            s if s.starts_with("--sanitize=") => {
                args.compile.sanitize = s.trim_start_matches("--sanitize=").to_string();
            }
            s if s.starts_with("-L") => args.compile.lib_dirs.push(s[2..].to_string()),
            s if s.starts_with("-l") => args.compile.link_libs.push(s[2..].to_string()),
            s if s.starts_with("-I") => args.search_paths.push(s[2..].to_string()),
            s if s.starts_with('-') => return Err(format!("Unknown flag '{}'", s)),
            file => {
                if args.input_file.is_empty() {
                    args.input_file = file.to_string();
                } else {
                    args.run_args.push(file.to_string());
                }
            }
        }
        i += 1;
    }

    if args.input_file.is_empty() {
        return Err("No input '.iyal' file specified".into());
    }
    Ok(Some(args))
}

fn main() -> ExitCode {
    let args = match parse_args() {
        Ok(Some(a)) => a,
        Ok(None) => return ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("iyalc: {}", e);
            return ExitCode::FAILURE;
        }
    };

    let t0 = Instant::now();
    let src = match std::fs::read_to_string(&args.input_file) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("iyalc: cannot read '{}': {}", args.input_file, e);
            return ExitCode::FAILURE;
        }
    };

    if args.fmt_mode {
        let formatted = format_iyal_source(&src);
        if args.check_only {
            if formatted != src {
                eprintln!("Needs formatting: {}", args.input_file);
                return ExitCode::FAILURE;
            }
            return ExitCode::SUCCESS;
        }
        if let Err(e) = std::fs::write(&args.input_file, formatted) {
            eprintln!("iyalc: failed writing formatted file: {}", e);
            return ExitCode::FAILURE;
        }
        return ExitCode::SUCCESS;
    }

    let mut diag = DiagnosticEngine::new(&args.input_file, &src);

    let t_lex = Instant::now();
    let mut lexer = Lexer::new(&src, &args.input_file);
    let tokens = lexer.tokenize_all();
    let d_lex = t_lex.elapsed();
    for le in lexer.errors() {
        diag.report_error(le.loc.clone(), &le.message, "");
    }

    let t_parse = Instant::now();
    let mut parser = Parser::new(tokens);
    let program = parser.parse_program();
    let d_parse = t_parse.elapsed();
    for pe in parser.errors() {
        diag.report_error(pe.loc.clone(), &pe.message, &pe.hint);
    }

    if args.emit_ast {
        println!("AST declarations: {}", program.declarations.len());
    }

    if diag.has_errors() {
        diag.print_all(&mut std::io::stderr());
        return ExitCode::FAILURE;
    }

    let t_sema = Instant::now();
    let (os, arch) = resolve_target_os_arch(&args.compile.target_triple);
    let mut loader = ModuleLoader::new(os.to_string(), arch.to_string());
    loader.search_paths.extend(args.search_paths.clone());
    if let Some(parent) = Path::new(&args.input_file).parent() {
        loader.search_paths.push(parent.to_string_lossy().to_string());
    }

    let sema = SemanticAnalyzer::new(args.input_file.clone(), src.clone(), &args.compile.target_triple);
    let out = sema.analyze(&program, &args.input_file, &mut loader);
    let d_sema = t_sema.elapsed();

    for (path, fsrc) in &out.loaded_sources {
        diag.register_source(path, fsrc);
    }
    for d in &out.diagnostics {
        if d.is_warning {
            diag.report_warning(d.loc.clone(), &d.message, &d.hint);
        } else {
            diag.report_error(d.loc.clone(), &d.message, &d.hint);
        }
    }
    if diag.has_errors() {
        diag.print_all(&mut std::io::stderr());
        return ExitCode::FAILURE;
    }

    if args.emit_mir {
        print!("{}", dump_mir(&out.mir));
    }

    if args.check_only {
        if args.timings {
            print_timings(d_lex, d_parse, d_sema, std::time::Duration::ZERO, t0.elapsed());
        }
        return ExitCode::SUCCESS;
    }

    let t_cg = Instant::now();
    let ir = IrGenerator::generate(&out, &args.compile.target_triple, args.test_mode, args.compile.opt_level);
    let stem = Path::new(&args.input_file)
        .file_stem()
        .and_then(|s| s.to_str())
        .unwrap_or("out");

    let mut comp_opts = args.compile.clone();
    let is_temp_run = args.run_after && comp_opts.output_path.is_empty() && !comp_opts.emit_llvm;
    if is_temp_run {
        let ext = if cfg!(windows) { ".exe" } else { "" };
        comp_opts.output_path = std::env::temp_dir()
            .join(format!("iyal_run_{}_{}{}", stem, std::process::id(), ext))
            .to_string_lossy()
            .to_string();
    }

    let out_artifact = match compile_and_link_ir(&ir, &comp_opts, stem) {
        Ok(p) => p,
        Err(e) => {
            eprintln!("iyalc: {}", e);
            return ExitCode::FAILURE;
        }
    };
    let d_cg = t_cg.elapsed();

    if args.timings {
        print_timings(d_lex, d_parse, d_sema, d_cg, t0.elapsed());
    }

    if args.run_after && !comp_opts.emit_llvm && !comp_opts.compile_only {
        let status = Command::new(&out_artifact).args(&args.run_args).status();
        if is_temp_run {
            let _ = std::fs::remove_file(&out_artifact);
        }
        match status {
            Ok(st) => {
                let code = st.code().unwrap_or(1);
                if code == 0 {
                    ExitCode::SUCCESS
                } else {
                    ExitCode::from(code as u8)
                }
            }
            Err(e) => {
                eprintln!("iyalc: failed executing output: {}", e);
                ExitCode::FAILURE
            }
        }
    } else {
        ExitCode::SUCCESS
    }
}

fn print_timings(
    lex: std::time::Duration,
    parse: std::time::Duration,
    sema: std::time::Duration,
    cg: std::time::Duration,
    total: std::time::Duration,
) {
    eprintln!(
        "[timings] lex={:.2}ms parse={:.2}ms sema={:.2}ms codegen+link={:.2}ms total={:.2}ms",
        lex.as_secs_f64() * 1000.0,
        parse.as_secs_f64() * 1000.0,
        sema.as_secs_f64() * 1000.0,
        cg.as_secs_f64() * 1000.0,
        total.as_secs_f64() * 1000.0
    );
}
