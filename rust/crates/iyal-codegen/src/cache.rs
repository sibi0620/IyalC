use std::path::{Path, PathBuf};

pub fn fnv1a_hash(bytes: &[u8]) -> u64 {
    let mut h: u64 = 0xcbf29ce484222325;
    for &b in bytes {
        h ^= b as u64;
        h = h.wrapping_mul(0x100000001b3);
    }
    h
}

pub fn cache_key_hex(
    ir_text: &str,
    opt_level: u8,
    target_triple: &str,
    debug_info: bool,
    sanitize: &str,
    extra_flags: &[String],
) -> String {
    let mut h: u64 = fnv1a_hash(b"iyalc-rust-0.18.1");
    let mix = |acc: u64, data: &[u8]| -> u64 {
        let mut x = acc ^ 0x9e3779b97f4a7c15;
        for &b in data {
            x ^= b as u64;
            x = x.wrapping_mul(0x100000001b3);
        }
        x
    };
    h = mix(h, ir_text.as_bytes());
    h = mix(h, &[opt_level, u8::from(debug_info)]);
    h = mix(h, target_triple.as_bytes());
    h = mix(h, sanitize.as_bytes());
    for f in extra_flags {
        h = mix(h, f.as_bytes());
    }
    format!("{:016x}", h)
}

pub fn default_cache_dir() -> PathBuf {
    if let Ok(home) = std::env::var("LOCALAPPDATA")
        .or_else(|_| std::env::var("XDG_CACHE_HOME"))
        .or_else(|_| std::env::var("HOME"))
    {
        PathBuf::from(home).join(".iyal-cache")
    } else {
        std::env::temp_dir().join("iyal-cache")
    }
}

pub fn write_atomic(dest: &Path, bytes: &[u8]) -> std::io::Result<()> {
    if let Some(p) = dest.parent() {
        std::fs::create_dir_all(p)?;
    }
    let pid = std::process::id();
    let tmp = dest.with_extension(format!("tmp.{}", pid));
    std::fs::write(&tmp, bytes)?;
    if dest.exists() {
        let _ = std::fs::remove_file(dest);
    }
    std::fs::rename(&tmp, dest)
}

pub fn copy_atomic(src: &Path, dest: &Path) -> std::io::Result<()> {
    let bytes = std::fs::read(src)?;
    write_atomic(dest, &bytes)
}
