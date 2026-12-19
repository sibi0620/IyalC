use std::path::{Path, PathBuf};
use std::process::Command;

#[derive(Clone, Debug)]
pub struct CompileOptions {
    pub opt_level: u8,
    pub target_triple: String,
    pub debug_info: bool,
    pub sanitize: String,
    pub emit_llvm: bool,
    pub compile_only: bool,
    pub static_lib: bool,
    pub shared_lib: bool,
    pub output_path: String,
    pub link_libs: Vec<String>,
    pub lib_dirs: Vec<String>,
    pub no_cache: bool,
    pub verbose: bool,
}

impl Default for CompileOptions {
    fn default() -> Self {
        Self {
            opt_level: 0,
            target_triple: String::new(),
            debug_info: false,
            sanitize: String::new(),
            emit_llvm: false,
            compile_only: false,
            static_lib: false,
            shared_lib: false,
            output_path: String::new(),
            link_libs: Vec::new(),
            lib_dirs: Vec::new(),
            no_cache: false,
            verbose: false,
        }
    }
}

pub fn find_clang() -> Result<String, String> {
    if let Ok(env_c) = std::env::var("IYAL_CLANG").or_else(|_| std::env::var("CC")) {
        if !env_c.is_empty() && Path::new(&env_c).exists() {
            return Ok(env_c);
        }
    }
    let candidates = if cfg!(windows) {
        vec![
            "clang.exe",
            "clang",
            "C:/ThirdParty-Tools/msys2/ucrt64/bin/clang.exe",
            "C:/Program Files/LLVM/bin/clang.exe",
            "C:/msys64/ucrt64/bin/clang.exe",
        ]
    } else {
        vec!["clang", "/usr/bin/clang", "/usr/local/bin/clang"]
    };
    for cand in candidates {
        if Path::new(cand).is_absolute() {
            if Path::new(cand).exists() {
                return Ok(cand.to_string());
            }
        } else if Command::new(cand).arg("--version").output().is_ok() {
            return Ok(cand.to_string());
        }
    }
    Err("Could not find 'clang' compiler toolchain on PATH or standard LLVM locations".into())
}

pub fn find_ar() -> Result<String, String> {
    let candidates = if cfg!(windows) {
        vec![
            "llvm-ar.exe",
            "ar.exe",
            "C:/ThirdParty-Tools/msys2/ucrt64/bin/llvm-ar.exe",
            "C:/ThirdParty-Tools/msys2/ucrt64/bin/ar.exe",
            "C:/Program Files/LLVM/bin/llvm-ar.exe",
        ]
    } else {
        vec!["llvm-ar", "ar", "/usr/bin/llvm-ar", "/usr/bin/ar"]
    };
    for cand in candidates {
        if Path::new(cand).is_absolute() {
            if Path::new(cand).exists() {
                return Ok(cand.to_string());
            }
        } else if Command::new(cand).arg("--version").output().is_ok() {
            return Ok(cand.to_string());
        }
    }
    Err("Could not find archiver ('llvm-ar' or 'ar')".into())
}

pub fn find_runtime_c() -> Option<PathBuf> {
    if let Ok(p) = std::env::var("IYAL_RUNTIME_PATH") {
        let pb = PathBuf::from(p);
        if pb.is_file() {
            return Some(pb);
        }
    }
    let mut cands = Vec::new();
    if let Ok(exe) = std::env::current_exe() {
        if let Some(d) = exe.parent() {
            cands.push(d.join("runtime").join("iyal_rt.c"));
            cands.push(d.join("..").join("runtime").join("iyal_rt.c"));
            cands.push(d.join("..").join("..").join("runtime").join("iyal_rt.c"));
            cands.push(d.join("..").join("..").join("..").join("runtime").join("iyal_rt.c"));
            cands.push(d.join("..").join("..").join("..").join("..").join("runtime").join("iyal_rt.c"));
        }
    }
    if let Ok(cwd) = std::env::current_dir() {
        cands.push(cwd.join("runtime").join("iyal_rt.c"));
        cands.push(cwd.join("..").join("runtime").join("iyal_rt.c"));
        cands.push(cwd.join("..").join("..").join("runtime").join("iyal_rt.c"));
    }
    cands.into_iter().find(|p| p.is_file())
}

pub fn is_windows_target(target_triple: &str) -> bool {
    if target_triple.is_empty() {
        cfg!(windows)
    } else {
        let l = target_triple.to_ascii_lowercase();
        l.contains("windows") || l.contains("mingw") || l.contains("msvc")
    }
}

pub fn compile_and_link_ir(
    ir_text: &str,
    opts: &CompileOptions,
    stem_name: &str,
) -> Result<PathBuf, String> {
    let clang = find_clang()?;
    let tmp_dir = std::env::temp_dir().join("iyal_build");
    std::fs::create_dir_all(&tmp_dir).map_err(|e| format!("Failed creating temp build dir: {}", e))?;

    let unique = format!("{}_{}", stem_name, std::process::id());
    let ll_path = tmp_dir.join(format!("{}.ll", unique));
    std::fs::write(&ll_path, ir_text.as_bytes())
        .map_err(|e| format!("Failed writing LLVM IR '{}': {}", ll_path.display(), e))?;

    if opts.emit_llvm {
        let out = if opts.output_path.is_empty() {
            PathBuf::from(format!("{}.ll", stem_name))
        } else {
            PathBuf::from(&opts.output_path)
        };
        std::fs::write(&out, ir_text.as_bytes())
            .map_err(|e| format!("Failed writing '{}': {}", out.display(), e))?;
        let _ = std::fs::remove_file(&ll_path);
        return Ok(out);
    }

    let obj_ext = if is_windows_target(&opts.target_triple) { "obj" } else { "o" };
    let obj_path = if opts.compile_only && !opts.output_path.is_empty() {
        PathBuf::from(&opts.output_path)
    } else {
        tmp_dir.join(format!("{}.{}", unique, obj_ext))
    };

    // Check build cache for object file
    let mut cache_hit = false;
    let cache_obj = crate::cache::default_cache_dir().join(format!(
        "{}.{}",
        crate::cache::cache_key_hex(
            ir_text,
            opts.opt_level,
            &opts.target_triple,
            opts.debug_info,
            &opts.sanitize,
            &[]
        ),
        obj_ext
    ));
    if !opts.no_cache && cache_obj.is_file() {
        if crate::cache::copy_atomic(&cache_obj, &obj_path).is_ok() {
            cache_hit = true;
        }
    }

    if !cache_hit {
        let mut cmd = Command::new(&clang);
        cmd.arg("-c").arg(&ll_path).arg("-o").arg(&obj_path);
        cmd.arg(format!("-O{}", opts.opt_level.min(3)));
        cmd.arg("-Wno-override-module");
        if !opts.target_triple.is_empty() {
            cmd.arg("--target").arg(&opts.target_triple);
        }
        if opts.debug_info {
            cmd.arg("-g");
        }
        if !opts.sanitize.is_empty() {
            cmd.arg(format!("-fsanitize={}", opts.sanitize));
        }
        if !is_windows_target(&opts.target_triple) && opts.shared_lib {
            cmd.arg("-fPIC");
        }
        let out = cmd.output().map_err(|e| format!("Failed invoking clang: {}", e))?;
        if !out.status.success() {
            let stderr = String::from_utf8_lossy(&out.stderr);
            return Err(format!(
                "clang LLVM IR compilation failed:\n{}\n(IR saved at {})",
                stderr,
                ll_path.display()
            ));
        }
        if !opts.no_cache {
            let _ = crate::cache::copy_atomic(&obj_path, &cache_obj);
        }
    }

    let _ = std::fs::remove_file(&ll_path);

    if opts.compile_only {
        return Ok(obj_path);
    }

    if opts.static_lib {
        let ar = find_ar()?;
        let out_lib = if opts.output_path.is_empty() {
            if is_windows_target(&opts.target_triple) {
                PathBuf::from(format!("{}.lib", stem_name))
            } else {
                PathBuf::from(format!("lib{}.a", stem_name))
            }
        } else {
            PathBuf::from(&opts.output_path)
        };
        let _ = std::fs::remove_file(&out_lib);
        let status = Command::new(&ar)
            .arg("rcs")
            .arg(&out_lib)
            .arg(&obj_path)
            .output()
            .map_err(|e| format!("Failed invoking archiver: {}", e))?;
        let _ = std::fs::remove_file(&obj_path);
        if !status.status.success() {
            return Err(format!("Archiver failed: {}", String::from_utf8_lossy(&status.stderr)));
        }
        return Ok(out_lib);
    }

    let is_win = is_windows_target(&opts.target_triple);
    let out_bin = if opts.output_path.is_empty() {
        if opts.shared_lib {
            if is_win { PathBuf::from(format!("{}.dll", stem_name)) } else { PathBuf::from(format!("lib{}.so", stem_name)) }
        } else if is_win {
            PathBuf::from(format!("{}.exe", stem_name))
        } else {
            PathBuf::from(stem_name)
        }
    } else {
        PathBuf::from(&opts.output_path)
    };

    let mut link = Command::new(&clang);
    link.arg(&obj_path);
    if !opts.shared_lib {
        if let Some(rt_c) = find_runtime_c() {
            link.arg(&rt_c);
        }
    } else {
        link.arg("-shared");
    }
    link.arg("-o").arg(&out_bin);
    link.arg(format!("-O{}", opts.opt_level.min(3)));
    if !opts.target_triple.is_empty() {
        link.arg("--target").arg(&opts.target_triple);
    }
    if opts.debug_info {
        link.arg("-g");
    }
    if !opts.sanitize.is_empty() {
        link.arg(format!("-fsanitize={}", opts.sanitize));
    }
    for d in &opts.lib_dirs {
        link.arg(format!("-L{}", d));
    }
    for l in &opts.link_libs {
        link.arg(format!("-l{}", l));
    }
    if is_win {
        link.arg("-lws2_32").arg("-ladvapi32");
    } else {
        link.arg("-lpthread").arg("-ldl").arg("-lm");
    }

    let link_out = link.output().map_err(|e| format!("Failed invoking clang linker: {}", e))?;
    let _ = std::fs::remove_file(&obj_path);
    if !link_out.status.success() {
        return Err(format!(
            "clang linking failed:\n{}",
            String::from_utf8_lossy(&link_out.stderr)
        ));
    }

    Ok(out_bin)
}
