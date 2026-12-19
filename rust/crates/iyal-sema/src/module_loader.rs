use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};
use iyal_ast::ast::{stmt_matches_target, Program, Stmt};
use iyal_ast::token::SourceLocation;
use iyal_lexer::Lexer;
use iyal_parser::Parser;

#[derive(Clone, Debug)]
pub struct LoadedModule {
    pub name: String,
    pub file_path: String,
    pub source: String,
    pub program: Program,
    pub exports: HashSet<String>,
    pub all_symbols: HashSet<String>,
    pub reexports: Vec<String>,
    pub loaded: bool,
}

pub struct ModuleLoader {
    pub stdlib_root: String,
    pub search_paths: Vec<String>,
    pub target_os: String,
    pub target_arch: String,
    pub cache: HashMap<String, LoadedModule>,
    pub loading_stack: Vec<String>,
    pub load_order: Vec<String>,
    pub errors: Vec<(SourceLocation, String)>,
    pub loaded_files: Vec<(String, String)>,
}

impl ModuleLoader {
    pub fn new(target_os: String, target_arch: String) -> Self {
        let mut loader = Self {
            stdlib_root: String::new(),
            search_paths: Vec::new(),
            target_os,
            target_arch,
            cache: HashMap::new(),
            loading_stack: Vec::new(),
            load_order: Vec::new(),
            errors: Vec::new(),
            loaded_files: Vec::new(),
        };
        loader.discover_stdlib();
        loader
    }

    pub fn discover_stdlib(&mut self) {
        if let Ok(env_std) = std::env::var("IYAL_STD_PATH") {
            let p = Path::new(&env_std);
            if p.is_dir() {
                self.stdlib_root = normalize_path(p);
                return;
            }
        }
        let mut candidates: Vec<PathBuf> = Vec::new();
        if let Ok(exe) = std::env::current_exe() {
            if let Some(dir) = exe.parent() {
                candidates.push(dir.join("std"));
                candidates.push(dir.join("..").join("std"));
                candidates.push(dir.join("..").join("..").join("std"));
                candidates.push(dir.join("..").join("..").join("..").join("std"));
            }
        }
        if let Ok(cwd) = std::env::current_dir() {
            candidates.push(cwd.join("std"));
            candidates.push(cwd.join("..").join("std"));
            candidates.push(cwd.join("..").join("..").join("std"));
        }
        for c in candidates {
            if c.is_dir() {
                self.stdlib_root = normalize_path(&c);
                return;
            }
        }
    }

    pub fn resolve_module_path(
        &self,
        import_path: &str,
        is_string_path: bool,
        from_file: &str,
    ) -> Option<String> {
        let rel = import_path.replace('.', std::path::MAIN_SEPARATOR_STR);
        if is_string_path || import_path.contains('/') || import_path.contains('\\') || import_path.ends_with(".iyal") {
            let raw = Path::new(import_path);
            if raw.is_absolute() && raw.is_file() {
                return Some(normalize_path(raw));
            }
            if !from_file.is_empty() {
                if let Some(parent) = Path::new(from_file).parent() {
                    let cand1 = parent.join(import_path);
                    if cand1.is_file() {
                        return Some(normalize_path(&cand1));
                    }
                    let cand2 = parent.join(format!("{import_path}.iyal"));
                    if cand2.is_file() {
                        return Some(normalize_path(&cand2));
                    }
                }
            }
        }

        // Check relative to current file
        if !from_file.is_empty() {
            if let Some(parent) = Path::new(from_file).parent() {
                for cand in [
                    parent.join(format!("{rel}.iyal")),
                    parent.join(&rel).join("mod.iyal"),
                ] {
                    if cand.is_file() {
                        return Some(normalize_path(&cand));
                    }
                }
            }
        }

        // Check user search paths
        for sp in &self.search_paths {
            let base = Path::new(sp);
            for cand in [
                base.join(format!("{rel}.iyal")),
                base.join(&rel).join("mod.iyal"),
            ] {
                if cand.is_file() {
                    return Some(normalize_path(&cand));
                }
            }
        }

        // Check stdlib root
        if !self.stdlib_root.is_empty() {
            let base = Path::new(&self.stdlib_root);
            for cand in [
                base.join(format!("{rel}.iyal")),
                base.join(&rel).join("mod.iyal"),
            ] {
                if cand.is_file() {
                    return Some(normalize_path(&cand));
                }
            }
        }

        None
    }

    pub fn load_module(
        &mut self,
        import_path: &str,
        is_string_path: bool,
        from_file: &str,
        loc: &SourceLocation,
    ) -> Option<String> {
        let Some(resolved) = self.resolve_module_path(import_path, is_string_path, from_file) else {
            self.errors.push((
                loc.clone(),
                format!("Module '{}' not found (imported from '{}')", import_path, from_file),
            ));
            return None;
        };

        if let Some(existing) = self.cache.get(&resolved) {
            if existing.loaded {
                return Some(resolved);
            }
        }

        if self.loading_stack.iter().any(|p| p == &resolved) {
            let mut chain = self.loading_stack.join(" -> ");
            chain.push_str(" -> ");
            chain.push_str(&resolved);
            self.errors.push((
                loc.clone(),
                format!("Circular module import detected: {}", chain),
            ));
            return None;
        }

        let source = match std::fs::read_to_string(&resolved) {
            Ok(s) => s,
            Err(e) => {
                self.errors.push((
                    loc.clone(),
                    format!("Failed to read module '{}': {}", resolved, e),
                ));
                return None;
            }
        };

        self.loading_stack.push(resolved.clone());

        let mut lexer = Lexer::new(&source, resolved.clone());
        let tokens = lexer.tokenize_all();
        for le in lexer.errors() {
            self.errors.push((le.loc.clone(), le.message.clone()));
        }

        let mut parser = Parser::new(tokens);
        let program = parser.parse_program();
        for pe in parser.errors() {
            self.errors.push((pe.loc.clone(), pe.message.clone()));
        }

        let mod_name = if !program.module_name.is_empty() {
            program.module_name.clone()
        } else {
            Path::new(&resolved)
                .file_stem()
                .and_then(|s| s.to_str())
                .unwrap_or(import_path)
                .to_string()
        };

        let mut exports = HashSet::new();
        let mut all_symbols = HashSet::new();
        let mut reexports = Vec::new();

        for decl in &program.declarations {
            if !stmt_matches_target(decl, &self.target_os, &self.target_arch) {
                continue;
            }
            match decl {
                Stmt::Import(imp) => {
                    if let Some(sub_key) = self.load_module(&imp.path, imp.is_string_path, &resolved, &imp.loc) {
                        if imp.is_reexport {
                            reexports.push(sub_key);
                        }
                    }
                }
                Stmt::Func(f) => {
                    all_symbols.insert(f.name.clone());
                    if f.is_public {
                        exports.insert(f.name.clone());
                    }
                }
                Stmt::Struct(s) => {
                    all_symbols.insert(s.name.clone());
                    if s.is_public {
                        exports.insert(s.name.clone());
                    }
                }
                Stmt::Enum(e) => {
                    all_symbols.insert(e.name.clone());
                    if e.is_public {
                        exports.insert(e.name.clone());
                    }
                }
                Stmt::Class(c) => {
                    all_symbols.insert(c.name.clone());
                    if c.is_public {
                        exports.insert(c.name.clone());
                    }
                }
                Stmt::Interface(i) => {
                    all_symbols.insert(i.name.clone());
                    if i.is_public {
                        exports.insert(i.name.clone());
                    }
                }
                Stmt::TypeAlias(t) => {
                    all_symbols.insert(t.name.clone());
                    if t.is_public {
                        exports.insert(t.name.clone());
                    }
                }
                Stmt::Extern(ex) => {
                    all_symbols.insert(ex.name.clone());
                    if ex.is_public || program.is_extern_module {
                        exports.insert(ex.name.clone());
                    }
                }
                Stmt::VarDecl(v) => {
                    all_symbols.insert(v.name.clone());
                    if v.is_public {
                        exports.insert(v.name.clone());
                    }
                }
                _ => {}
            }
        }

        // Propagate reexports
        for sub_key in &reexports {
            if let Some(sub) = self.cache.get(sub_key) {
                for sym in &sub.exports {
                    exports.insert(sym.clone());
                    all_symbols.insert(sym.clone());
                }
            }
        }

        self.loading_stack.pop();
        self.loaded_files.push((resolved.clone(), source.clone()));
        self.load_order.push(resolved.clone());
        self.cache.insert(
            resolved.clone(),
            LoadedModule {
                name: mod_name,
                file_path: resolved.clone(),
                source,
                program,
                exports,
                all_symbols,
                reexports,
                loaded: true,
            },
        );
        Some(resolved)
    }

    pub fn ordered_modules(&self) -> Vec<&LoadedModule> {
        self.load_order
            .iter()
            .filter_map(|k| self.cache.get(k))
            .collect()
    }
}

pub fn normalize_path(path: &Path) -> String {
    match std::fs::canonicalize(path) {
        Ok(p) => {
            let s = p.to_string_lossy().to_string();
            #[cfg(windows)]
            {
                if let Some(stripped) = s.strip_prefix(r"\\?\") {
                    return stripped.replace('\\', "/");
                }
            }
            s.replace('\\', "/")
        }
        Err(_) => path.to_string_lossy().replace('\\', "/"),
    }
}
