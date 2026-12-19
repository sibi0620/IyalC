use iyal_fmt::format_iyal_source;
use std::env;
use std::fs;
use std::process;

fn main() {
    let args: Vec<String> = env::args().skip(1).collect();
    let mut write_in_place = false;
    let mut check_only = false;
    let mut files = Vec::new();

    for a in args {
        match a.as_str() {
            "-v" | "--version" => {
                println!("iyal-fmt {} (rust-port)", env!("CARGO_PKG_VERSION"));
                return;
            }
            "-w" | "--write" => write_in_place = true,
            "--check" => check_only = true,
            "-h" | "--help" => {
                println!("Usage: iyal-fmt [-w|--check] <file.iyal...>");
                return;
            }
            _ => files.push(a),
        }
    }

    if files.is_empty() {
        eprintln!("Usage: iyal-fmt [-w|--check] <file.iyal...>");
        process::exit(1);
    }

    let mut failed = false;
    for path in files {
        let src = match fs::read_to_string(&path) {
            Ok(s) => s,
            Err(e) => {
                eprintln!("iyal-fmt: cannot read '{}': {}", path, e);
                failed = true;
                continue;
            }
        };
        let formatted = format_iyal_source(&src);
        if check_only {
            if formatted != src {
                eprintln!("{}: formatting differs", path);
                failed = true;
            }
        } else if write_in_place {
            if formatted != src {
                if let Err(e) = fs::write(&path, &formatted) {
                    eprintln!("iyal-fmt: cannot write '{}': {}", path, e);
                    failed = true;
                }
            }
        } else {
            print!("{}", formatted);
        }
    }
    if failed {
        process::exit(1);
    }
}
