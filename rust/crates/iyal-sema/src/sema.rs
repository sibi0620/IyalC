use std::collections::{HashMap, HashSet, VecDeque};
use iyal_ast::ast::*;
use iyal_ast::token::{SourceLocation, TokenKind};
use iyal_diagnostics::DiagnosticEngine;
use crate::ast_cloner::AstCloner;
use crate::mir::MirBuilder;
use crate::module_loader::ModuleLoader;
use crate::output::*;
use crate::types::*;

#[allow(dead_code)]
#[derive(Clone, Debug)]
struct VarBinding {
    name: String,
    ty: IyalType,
    is_mutable: bool,
    is_const: bool,
    const_val: Option<ConstValue>,
    def_loc: SourceLocation,
}

#[derive(Clone, Debug)]
struct LoopScope {
    label: String,
}

#[derive(Clone, Debug)]
enum PendingBody {
    Func { canonical: String, decl: FuncDecl },
    ClassMethod { class_key: String, fn_name: String, decl: FuncDecl },
    ClassCtor { class_key: String, ctor_idx: usize, ctor: ConstructorDecl },
    ClassDtor { class_key: String, body: BlockStmt },
}

pub struct SemanticAnalyzer {
    pub diag: DiagnosticEngine,
    pub target_os: String,
    pub target_arch: String,
    pub output: SemaOutput,

    scopes: Vec<HashMap<String, VarBinding>>,
    current_scope_tag: String,
    current_return_type: Option<IyalType>,
    current_this_type: Option<IyalType>,
    loop_stack: Vec<LoopScope>,
    in_defer: bool,
    lambda_counter: usize,

    generic_funcs: HashMap<String, FuncDecl>,
    generic_structs: HashMap<String, StructDecl>,
    generic_enums: HashMap<String, EnumDecl>,
    generic_classes: HashMap<String, ClassDecl>,
    generic_aliases: HashMap<String, TypeAliasDecl>,
    concrete_aliases: HashMap<String, TypeNode>,
    alias_resolving: HashSet<String>,

    generic_ext_blocks: HashMap<String, Vec<FuncDecl>>,
    module_aliases: HashMap<String, HashSet<String>>,
    imported_explicit_names: HashMap<String, String>,

    pending_bodies: VecDeque<PendingBody>,
    analyzed_bodies: HashSet<String>,
}

impl SemanticAnalyzer {
    pub fn new(main_file: String, main_source: String, target_triple: &str) -> Self {
        let (os, arch) = resolve_target_os_arch(target_triple);
        let diag = DiagnosticEngine::new(&main_file, &main_source);
        Self {
            diag,
            target_os: os.to_string(),
            target_arch: arch.to_string(),
            output: SemaOutput::default(),
            scopes: vec![HashMap::new()],
            current_scope_tag: "__global__".to_string(),
            current_return_type: None,
            current_this_type: None,
            loop_stack: Vec::new(),
            in_defer: false,
            lambda_counter: 0,
            generic_funcs: HashMap::new(),
            generic_structs: HashMap::new(),
            generic_enums: HashMap::new(),
            generic_classes: HashMap::new(),
            generic_aliases: HashMap::new(),
            concrete_aliases: HashMap::new(),
            alias_resolving: HashSet::new(),
            generic_ext_blocks: HashMap::new(),
            module_aliases: HashMap::new(),
            imported_explicit_names: HashMap::new(),
            pending_bodies: VecDeque::new(),
            analyzed_bodies: HashSet::new(),
        }
    }

    fn report_error(&mut self, loc: &SourceLocation, msg: &str, hint: &str) {
        self.diag.report_error(loc.clone(), msg, hint);
    }

    pub fn analyze(mut self, program: &Program, main_file: &str, loader: &mut ModuleLoader) -> SemaOutput {
        // 1. Load all imported modules transitively starting from main program
        for decl in &program.declarations {
            if !stmt_matches_target(decl, &self.target_os, &self.target_arch) {
                continue;
            }
            if let Stmt::Import(imp) = decl {
                self.process_import(imp, main_file, loader, true);
            }
        }

        // Register all module sources for diagnostics & LSP
        for (path, src) in &loader.loaded_files {
            self.diag.register_source(path, src);
            self.output.loaded_sources.push((path.clone(), src.clone()));
        }
        for (loc, msg) in &loader.errors {
            self.report_error(loc, msg, "");
        }

        // Collect filtered top-level declarations across loaded modules + main program
        let mut all_stmts: Vec<Stmt> = Vec::new();
        for m in loader.ordered_modules() {
            let alias = m.name.clone();
            self.output.imported_modules.insert(alias.clone());
            self.module_aliases.entry(alias).or_default().extend(m.exports.iter().cloned());
            for d in &m.program.declarations {
                if stmt_matches_target(d, &self.target_os, &self.target_arch) {
                    if let Stmt::Import(imp) = d {
                        self.process_import_aliases_only(imp, &m.file_path, loader);
                    } else {
                        all_stmts.push(d.clone());
                    }
                }
            }
        }
        for d in &program.declarations {
            if stmt_matches_target(d, &self.target_os, &self.target_arch) && !matches!(d, Stmt::Import(_)) {
                all_stmts.push(d.clone());
            }
        }

        // Pass 1: Register TypeAliases, Struct/Enum/Class/Interface/ExtBlock templates & stubs
        for stmt in &all_stmts {
            self.register_type_decl(stmt);
        }

        // Pass 2: Resolve concrete Struct/Enum/Class/Interface fields & method signatures
        for stmt in &all_stmts {
            self.resolve_type_details(stmt);
        }

        // Pass 3: Register concrete Functions, Externs, ExtBlock methods, Tests, GlobalAsms, Globals
        for stmt in &all_stmts {
            self.register_callable_or_global(stmt);
        }

        // Pass 4: Check globals initializers
        for v in self.output.global_decls.clone() {
            self.current_scope_tag = "__global__".to_string();
            let ty = self.check_expr(&v.initializer);
            let ann = v.type_annotation.as_ref().map(|t| self.resolve_type_node(t));
            let final_ty = ann.unwrap_or_else(|| if ty.is_unknown() { IyalType::I64 } else { ty.clone() });
            let cv = self.eval_const_expr(&v.initializer);
            self.output.globals.insert(v.name.clone(), (final_ty.clone(), v.is_const, cv.clone()));
            if let Some(binding) = self.scopes[0].get_mut(&v.name) {
                binding.ty = final_ty;
                binding.const_val = cv;
            }
        }

        // Pass 5: Check all concrete function/method/ctor/dtor/test bodies + instantiated generics fixed point
        while let Some(item) = self.pending_bodies.pop_front() {
            self.check_pending_body(item);
        }

        // Check `sothanai` tests
        for (idx, (_name, body)) in self.output.tests.clone().iter().enumerate() {
            self.current_scope_tag = format!("__test_{}", idx);
            self.current_return_type = Some(IyalType::Void);
            self.current_this_type = None;
            self.push_scope();
            self.check_block(body);
            self.pop_scope();
        }

        // Build MIR module from all concrete/instantiated functions & classes
        let mut extra_funcs: Vec<FuncDecl> = self.output.func_decls.values().cloned().collect();
        for c in self.output.class_decls.values() {
            for m in &c.methods {
                let mut mf = m.clone();
                mf.name = format!("{}::{}", c.name, m.name);
                extra_funcs.push(mf);
            }
        }
        let mut mir_prog = Program::default();
        mir_prog.declarations = Vec::new();
        self.output.mir = MirBuilder::build_module(&mir_prog, &extra_funcs);

        self.output.diagnostics = self.diag.diagnostics().to_vec();
        self.output.has_errors = self.diag.has_errors();
        self.output
    }

    fn process_import(&mut self, imp: &ImportDecl, from_file: &str, loader: &mut ModuleLoader, is_main: bool) {
        if let Some(key) = loader.load_module(&imp.path, imp.is_string_path, from_file, &imp.loc) {
            if let Some(m) = loader.cache.get(&key).cloned() {
                let alias = if !imp.alias.is_empty() {
                    imp.alias.clone()
                } else {
                    m.name.clone()
                };
                self.module_aliases.entry(alias).or_default().extend(m.exports.iter().cloned());
                for spec in &imp.item_specs {
                    if !m.exports.contains(&spec.name) {
                        if m.all_symbols.contains(&spec.name) {
                            if is_main {
                                self.report_error(
                                    &spec.loc,
                                    &format!("Symbol '{}' in module '{}' is private (not marked 'pothu')", spec.name, m.name),
                                    "Add 'pothu' visibility modifier to export this symbol.",
                                );
                            }
                        } else if is_main {
                            self.report_error(
                                &spec.loc,
                                &format!("Symbol '{}' not found in module '{}'", spec.name, m.name),
                                "",
                            );
                        }
                    } else if !spec.alias.is_empty() {
                        self.imported_explicit_names.insert(spec.alias.clone(), spec.name.clone());
                    }
                }
            }
        }
    }

    fn process_import_aliases_only(&mut self, imp: &ImportDecl, from_file: &str, loader: &ModuleLoader) {
        if let Some(resolved) = loader.resolve_module_path(&imp.path, imp.is_string_path, from_file) {
            if let Some(m) = loader.cache.get(&resolved) {
                let alias = if !imp.alias.is_empty() { imp.alias.clone() } else { m.name.clone() };
                self.module_aliases.entry(alias).or_default().extend(m.exports.iter().cloned());
            }
        }
    }

    fn record_def(&mut self, name: &str, kind: &str, detail: &str, loc: &SourceLocation, is_public: bool) {
        self.output.symbol_defs.push(SymbolDefInfo {
            name: name.to_string(),
            kind: kind.to_string(),
            detail: detail.to_string(),
            loc: loc.clone(),
            is_public,
        });
    }

    fn register_type_decl(&mut self, stmt: &Stmt) {
        match stmt {
            Stmt::TypeAlias(t) => {
                if !t.type_params.is_empty() {
                    self.generic_aliases.insert(t.name.clone(), t.clone());
                } else {
                    self.concrete_aliases.insert(t.name.clone(), t.target_type.clone());
                }
                self.record_def(&t.name, "type_alias", &format!("vagai {}", t.name), &t.loc, t.is_public);
            }
            Stmt::Struct(s) => {
                if !s.type_params.is_empty() {
                    self.generic_structs.insert(s.name.clone(), s.clone());
                } else {
                    self.output.structs.entry(s.name.clone()).or_insert_with(|| StructInfo {
                        name: s.name.clone(),
                        fields: Vec::new(),
                        is_packed: s.is_packed,
                        alignment: s.alignment,
                        is_public: s.is_public,
                        type_args: Vec::new(),
                    });
                }
                self.record_def(&s.name, "struct", &format!("vagai {} kattamaippu", s.name), &s.loc, s.is_public);
            }
            Stmt::Enum(e) => {
                if !e.type_params.is_empty() {
                    self.generic_enums.insert(e.name.clone(), e.clone());
                } else {
                    self.output.enums.entry(e.name.clone()).or_insert_with(|| EnumInfo {
                        name: e.name.clone(),
                        variants: Vec::new(),
                        is_tagged_union: false,
                        is_public: e.is_public,
                        type_args: Vec::new(),
                    });
                }
                self.record_def(&e.name, "enum", &format!("vagai {} pattiyal", e.name), &e.loc, e.is_public);
            }
            Stmt::Class(c) => {
                if !c.type_params.is_empty() {
                    self.generic_classes.insert(c.name.clone(), c.clone());
                } else {
                    self.output.classes.entry(c.name.clone()).or_insert_with(|| ClassInfo {
                        name: c.name.clone(),
                        fields: Vec::new(),
                        methods: Vec::new(),
                        has_destructor: c.has_destructor,
                        interfaces: c.interfaces.clone(),
                        is_packed: c.is_packed,
                        alignment: c.alignment,
                        is_public: c.is_public,
                        type_args: Vec::new(),
                    });
                    self.output.class_decls.insert(c.name.clone(), c.clone());
                }
                self.record_def(&c.name, "class", &format!("vaguppu {}", c.name), &c.loc, c.is_public);
            }
            Stmt::Interface(i) => {
                self.output.interfaces.insert(
                    i.name.clone(),
                    InterfaceInfo { name: i.name.clone(), methods: Vec::new(), is_public: i.is_public },
                );
                self.record_def(&i.name, "interface", &format!("thoguppu {}", i.name), &i.loc, i.is_public);
            }
            _ => {}
        }
    }

    fn resolve_type_details(&mut self, stmt: &Stmt) {
        match stmt {
            Stmt::Struct(s) if s.type_params.is_empty() => {
                let info = self.build_struct_info(s, Vec::new());
                self.output.structs.insert(s.name.clone(), info);
            }
            Stmt::Enum(e) if e.type_params.is_empty() => {
                let info = self.build_enum_info(e, Vec::new());
                self.output.enums.insert(e.name.clone(), info);
            }
            Stmt::Class(c) if c.type_params.is_empty() => {
                let info = self.build_class_info(c, Vec::new());
                self.output.classes.insert(c.name.clone(), info);
                self.verify_class_interfaces(&c.name, &c.loc);
                for (ci, ctor) in c.constructors.iter().enumerate() {
                    self.pending_bodies.push_back(PendingBody::ClassCtor {
                        class_key: c.name.clone(),
                        ctor_idx: ci,
                        ctor: ctor.clone(),
                    });
                }
                if c.has_destructor {
                    if let Some(d) = &c.destructor {
                        self.pending_bodies.push_back(PendingBody::ClassDtor {
                            class_key: c.name.clone(),
                            body: d.clone(),
                        });
                    }
                }
                for m in &c.methods {
                    if m.type_params.is_empty() {
                        let fn_name = format!("{}::{}", c.name, m.name);
                        self.pending_bodies.push_back(PendingBody::ClassMethod {
                            class_key: c.name.clone(),
                            fn_name,
                            decl: m.clone(),
                        });
                    }
                }
            }
            Stmt::Interface(i) => {
                let mut ms = Vec::new();
                for m in &i.methods {
                    let sig = self.method_sig_from_decl(m);
                    ms.push(sig);
                }
                if let Some(ii) = self.output.interfaces.get_mut(&i.name) {
                    ii.methods = ms;
                }
            }
            _ => {}
        }
    }

    fn build_struct_info(&mut self, s: &StructDecl, type_args: Vec<IyalType>) -> StructInfo {
        let mut fields = Vec::new();
        for f in &s.fields {
            fields.push(ResolvedField {
                name: f.name.clone(),
                field_type: self.resolve_type_node(&f.field_type),
                is_public: f.is_public,
                has_default: f.default_value.is_some(),
                default_expr: f.default_value.clone(),
            });
        }
        StructInfo {
            name: s.name.clone(),
            fields,
            is_packed: s.is_packed,
            alignment: s.alignment,
            is_public: s.is_public,
            type_args,
        }
    }

    fn build_enum_info(&mut self, e: &EnumDecl, type_args: Vec<IyalType>) -> EnumInfo {
        let mut variants = Vec::new();
        let mut next_val = 0i64;
        let mut is_tagged_union = false;
        for v in &e.variants {
            let val = if v.has_value { v.explicit_value } else { next_val };
            next_val = val + 1;
            let payload = v.payload_type.as_ref().map(|pt| {
                is_tagged_union = true;
                self.resolve_type_node(pt)
            });
            variants.push(ResolvedVariant { name: v.name.clone(), value: val, payload_type: payload });
        }
        EnumInfo {
            name: e.name.clone(),
            variants,
            is_tagged_union,
            is_public: e.is_public,
            type_args,
        }
    }

    fn build_class_info(&mut self, c: &ClassDecl, type_args: Vec<IyalType>) -> ClassInfo {
        let mut fields = Vec::new();
        for f in &c.fields {
            fields.push(ResolvedField {
                name: f.name.clone(),
                field_type: self.resolve_type_node(&f.field_type),
                is_public: f.is_public,
                has_default: f.default_value.is_some(),
                default_expr: f.default_value.clone(),
            });
        }
        let mut methods = Vec::new();
        for m in &c.methods {
            methods.push(self.method_sig_from_decl(m));
        }
        ClassInfo {
            name: c.name.clone(),
            fields,
            methods,
            has_destructor: c.has_destructor,
            interfaces: c.interfaces.clone(),
            is_packed: c.is_packed,
            alignment: c.alignment,
            is_public: c.is_public,
            type_args,
        }
    }

    fn method_sig_from_decl(&mut self, m: &FuncDecl) -> MethodSig {
        let param_types: Vec<IyalType> = m.params.iter().map(|p| self.resolve_type_node(&p.param_type)).collect();
        let param_names: Vec<String> = m.params.iter().map(|p| p.name.clone()).collect();
        let default_count = m.params.iter().filter(|p| p.default_value.is_some()).count();
        let ret = m.return_type.as_ref().map(|r| self.resolve_type_node(r)).unwrap_or(IyalType::Void);
        MethodSig {
            name: m.name.clone(),
            func_type: IyalType::Function { params: param_types, return_type: Box::new(ret) },
            is_public: m.is_public,
            param_names,
            default_count,
            decl: m.clone(),
        }
    }

    fn verify_class_interfaces(&mut self, class_key: &str, loc: &SourceLocation) {
        let Some(cinfo) = self.output.classes.get(class_key).cloned() else { return };
        for iface in &cinfo.interfaces {
            let Some(iinfo) = self.output.interfaces.get(iface).cloned() else {
                self.report_error(loc, &format!("Interface '{}' not found", iface), "");
                continue;
            };
            for req in &iinfo.methods {
                if !cinfo.methods.iter().any(|m| m.name == req.name) {
                    self.report_error(
                        loc,
                        &format!("Class '{}' does not implement interface method '{}::{}'", cinfo.name, iface, req.name),
                        "",
                    );
                }
            }
        }
    }

    fn register_callable_or_global(&mut self, stmt: &Stmt) {
        match stmt {
            Stmt::Func(f) => {
                if !f.type_params.is_empty() {
                    self.generic_funcs.insert(f.name.clone(), f.clone());
                    self.record_def(&f.name, "function", &format!("seyal {}<...>", f.name), &f.loc, f.is_public);
                } else {
                    let sig = self.func_sig_from_decl(f);
                    let detail = sig.func_type.display_name();
                    self.record_def(&f.name, "function", &detail, &f.loc, f.is_public);
                    self.output.funcs.insert(f.name.clone(), sig);
                    self.output.func_decls.insert(f.name.clone(), f.clone());
                    self.pending_bodies.push_back(PendingBody::Func {
                        canonical: f.name.clone(),
                        decl: f.clone(),
                    });
                }
            }
            Stmt::Extern(ex) => {
                let param_types: Vec<IyalType> = ex.params.iter().map(|p| self.resolve_type_node(&p.param_type)).collect();
                let param_names: Vec<String> = ex.params.iter().map(|p| p.name.clone()).collect();
                let defaults: Vec<Option<Expr>> = ex.params.iter().map(|p| p.default_value.clone()).collect();
                let ret = ex.return_type.as_ref().map(|r| self.resolve_type_node(r)).unwrap_or(IyalType::Void);
                let ft = IyalType::Function { params: param_types, return_type: Box::new(ret) };
                let link_name = if ex.link_name.is_empty() { ex.name.clone() } else { ex.link_name.clone() };
                self.record_def(&ex.name, "extern", &ft.display_name(), &ex.loc, ex.is_public);
                self.output.funcs.insert(
                    ex.name.clone(),
                    FuncSig {
                        name: ex.name.clone(),
                        func_type: ft,
                        param_names,
                        defaults,
                        is_public: ex.is_public,
                        is_extern: true,
                        is_variadic: ex.is_variadic,
                        link_name,
                        abi: ex.abi.clone(),
                        is_inline: false,
                        is_noinline: false,
                        is_export_c: false,
                        is_naked: false,
                        is_const: false,
                    },
                );
            }
            Stmt::ExtBlock(eb) => {
                let is_generic_target = self.generic_structs.contains_key(&eb.target_name)
                    || self.generic_classes.contains_key(&eb.target_name)
                    || self.generic_enums.contains_key(&eb.target_name);
                if is_generic_target {
                    self.generic_ext_blocks
                        .entry(eb.target_name.clone())
                        .or_default()
                        .extend(eb.methods.iter().cloned());
                } else {
                    let recv_ty = self.class_or_struct_type_for_key(&eb.target_name);
                    for m in &eb.methods {
                        let sig = self.method_sig_from_decl(m);
                        self.output.ext_methods.entry(eb.target_name.clone()).or_default().push(sig);
                        let fn_name = format!("{}::{}", eb.target_name, m.name);
                        let mut mdecl = m.clone();
                        mdecl.name = fn_name.clone();
                        let mut fsig = self.func_sig_from_decl(&mdecl);
                        if let IyalType::Function { ref mut params, .. } = fsig.func_type {
                            params.insert(0, IyalType::Pointer(Box::new(recv_ty.clone())));
                        }
                        self.output.funcs.insert(fn_name.clone(), fsig);
                        self.output.ext_method_decls.insert(fn_name.clone(), (recv_ty.clone(), mdecl.clone()));
                        self.pending_bodies.push_back(PendingBody::ClassMethod {
                            class_key: eb.target_name.clone(),
                            fn_name,
                            decl: mdecl,
                        });
                    }
                }
            }
            Stmt::VarDecl(v) => {
                let ty = v
                    .type_annotation
                    .as_ref()
                    .map(|t| self.resolve_type_node(t))
                    .unwrap_or(IyalType::Unknown);
                self.record_def(&v.name, "variable", &ty.display_name(), &v.loc, v.is_public);
                self.scopes[0].insert(
                    v.name.clone(),
                    VarBinding {
                        name: v.name.clone(),
                        ty: ty.clone(),
                        is_mutable: v.is_mutable,
                        is_const: v.is_const,
                        const_val: None,
                        def_loc: v.loc.clone(),
                    },
                );
                self.output.globals.insert(v.name.clone(), (ty, v.is_const, None));
                self.output.global_decls.push(v.clone());
            }
            Stmt::Test { name, body, loc, .. } => {
                self.record_def(name, "test", "sothanai", loc, true);
                self.output.tests.push((name.clone(), body.clone()));
            }
            Stmt::GlobalAsm { code, is_intel, .. } => {
                self.output.global_asms.push((code.clone(), *is_intel));
            }
            _ => {}
        }
    }

    fn func_sig_from_decl(&mut self, f: &FuncDecl) -> FuncSig {
        let param_types: Vec<IyalType> = f.params.iter().map(|p| self.resolve_type_node(&p.param_type)).collect();
        let param_names: Vec<String> = f.params.iter().map(|p| p.name.clone()).collect();
        let defaults: Vec<Option<Expr>> = f.params.iter().map(|p| p.default_value.clone()).collect();
        let ret = if let Some(r) = &f.return_type {
            self.resolve_type_node(r)
        } else if f.name == "thodakkam" {
            IyalType::I64
        } else {
            IyalType::Void
        };
        FuncSig {
            name: f.name.clone(),
            func_type: IyalType::Function { params: param_types, return_type: Box::new(ret) },
            param_names,
            defaults,
            is_public: f.is_public,
            is_extern: false,
            is_variadic: false,
            link_name: String::new(),
            abi: String::new(),
            is_inline: f.is_inline,
            is_noinline: f.is_noinline,
            is_export_c: f.is_export_c,
            is_naked: f.is_naked,
            is_const: f.is_const,
        }
    }

    pub fn resolve_type_node(&mut self, node: &TypeNode) -> IyalType {
        match node {
            TypeNode::Primitive { kind, .. } => IyalType::from_token_kind(*kind).unwrap_or(IyalType::Unknown),
            TypeNode::Pointer { pointee, .. } => IyalType::Pointer(Box::new(self.resolve_type_node(pointee))),
            TypeNode::Slice { element_type, .. } => IyalType::Slice(Box::new(self.resolve_type_node(element_type))),
            TypeNode::Tuple { elements, .. } => {
                IyalType::Tuple(elements.iter().map(|e| self.resolve_type_node(e)).collect())
            }
            TypeNode::Array { element_type, size, size_expr, .. } => {
                let elem = self.resolve_type_node(element_type);
                let sz = if let Some(se) = size_expr {
                    if let Some(ConstValue::Int(n)) = self.eval_const_expr(se) {
                        if n >= 0 { n as u64 } else { *size }
                    } else if let Some(ConstValue::UInt(n)) = self.eval_const_expr(se) {
                        n
                    } else {
                        *size
                    }
                } else {
                    *size
                };
                IyalType::Array { elem: Box::new(elem), size: sz }
            }
            TypeNode::Func { param_types, return_type, .. } => {
                let params = param_types.iter().map(|p| self.resolve_type_node(p)).collect();
                let ret = return_type.as_ref().map(|r| self.resolve_type_node(r)).unwrap_or(IyalType::Void);
                IyalType::Function { params, return_type: Box::new(ret) }
            }
            TypeNode::Named { loc, qualifier: _, name, type_args } => {
                let resolved_name = self.imported_explicit_names.get(name).cloned().unwrap_or_else(|| name.clone());
                let resolved_args: Vec<IyalType> = type_args.iter().map(|a| self.resolve_type_node(a)).collect();

                // Concrete type alias
                if resolved_args.is_empty() {
                    if let Some(alias_target) = self.concrete_aliases.get(&resolved_name).cloned() {
                        if self.alias_resolving.contains(&resolved_name) {
                            self.report_error(loc, &format!("Cyclic type alias '{}'", resolved_name), "");
                            return IyalType::Unknown;
                        }
                        self.alias_resolving.insert(resolved_name.clone());
                        let res = self.resolve_type_node(&alias_target);
                        self.alias_resolving.remove(&resolved_name);
                        return res;
                    }
                }

                // Generic type alias
                if let Some(ga) = self.generic_aliases.get(&resolved_name).cloned() {
                    if self.alias_resolving.contains(&resolved_name) {
                        self.report_error(loc, &format!("Cyclic generic type alias '{}'", resolved_name), "");
                        return IyalType::Unknown;
                    }
                    if resolved_args.len() != ga.type_params.len() {
                        self.report_error(
                            loc,
                            &format!("Type alias '{}' expects {} type arguments", resolved_name, ga.type_params.len()),
                            "",
                        );
                        return IyalType::Unknown;
                    }
                    self.alias_resolving.insert(resolved_name.clone());
                    let mut subs = HashMap::new();
                    for (tp, ta) in ga.type_params.iter().zip(resolved_args.iter()) {
                        subs.insert(tp.clone(), type_to_ast_node(ta, loc.clone()));
                    }
                    let cloner = AstCloner::new(subs);
                    let inst = cloner.clone_type(&ga.target_type);
                    let res = self.resolve_type_node(&inst);
                    self.alias_resolving.remove(&resolved_name);
                    return res;
                }

                if resolved_args.is_empty() {
                    if self.output.structs.contains_key(&resolved_name) {
                        return IyalType::Struct { name: resolved_name, type_args: Vec::new() };
                    }
                    if self.output.enums.contains_key(&resolved_name) {
                        return IyalType::Enum { name: resolved_name, type_args: Vec::new() };
                    }
                    if self.output.classes.contains_key(&resolved_name) {
                        return IyalType::Class { name: resolved_name, type_args: Vec::new() };
                    }
                    if self.output.interfaces.contains_key(&resolved_name) {
                        return IyalType::Interface(resolved_name);
                    }
                    return IyalType::GenericParam(resolved_name);
                }

                // Instantiated generic struct/enum/class
                if self.generic_structs.contains_key(&resolved_name) {
                    return self.instantiate_struct(&resolved_name, &resolved_args, loc);
                }
                if self.generic_enums.contains_key(&resolved_name) {
                    return self.instantiate_enum(&resolved_name, &resolved_args, loc);
                }
                if self.generic_classes.contains_key(&resolved_name) {
                    return self.instantiate_class(&resolved_name, &resolved_args, loc);
                }

                IyalType::Struct { name: resolved_name, type_args: resolved_args }
            }
        }
    }

    fn instantiate_struct(&mut self, name: &str, type_args: &[IyalType], loc: &SourceLocation) -> IyalType {
        let canonical = canonical_inst_name(name, type_args);
        let ty = IyalType::Struct { name: name.to_string(), type_args: type_args.to_vec() };
        if self.output.structs.contains_key(&canonical) {
            return ty;
        }
        let Some(templ) = self.generic_structs.get(name).cloned() else { return ty };
        if templ.type_params.len() != type_args.len() {
            self.report_error(loc, &format!("Struct '{}' expects {} type arguments", name, templ.type_params.len()), "");
            return IyalType::Unknown;
        }
        self.output.structs.insert(canonical.clone(), StructInfo {
            name: canonical.clone(),
            fields: Vec::new(),
            is_packed: templ.is_packed,
            alignment: templ.alignment,
            is_public: templ.is_public,
            type_args: type_args.to_vec(),
        });
        let subs = build_sub_map(&templ.type_params, type_args, loc);
        let inst_decl = AstCloner::new(subs).clone_struct(&templ, &canonical);
        let info = self.build_struct_info(&inst_decl, type_args.to_vec());
        self.output.structs.insert(canonical, info);
        ty
    }

    fn instantiate_enum(&mut self, name: &str, type_args: &[IyalType], loc: &SourceLocation) -> IyalType {
        let canonical = canonical_inst_name(name, type_args);
        let ty = IyalType::Enum { name: name.to_string(), type_args: type_args.to_vec() };
        if self.output.enums.contains_key(&canonical) {
            return ty;
        }
        let Some(templ) = self.generic_enums.get(name).cloned() else { return ty };
        if templ.type_params.len() != type_args.len() {
            self.report_error(loc, &format!("Enum '{}' expects {} type arguments", name, templ.type_params.len()), "");
            return IyalType::Unknown;
        }
        let subs = build_sub_map(&templ.type_params, type_args, loc);
        let inst_decl = AstCloner::new(subs).clone_enum(&templ, &canonical);
        let info = self.build_enum_info(&inst_decl, type_args.to_vec());
        self.output.enums.insert(canonical, info);
        ty
    }

    fn instantiate_class(&mut self, name: &str, type_args: &[IyalType], loc: &SourceLocation) -> IyalType {
        let canonical = canonical_inst_name(name, type_args);
        let ty = IyalType::Class { name: name.to_string(), type_args: type_args.to_vec() };
        if self.output.classes.contains_key(&canonical) {
            return ty;
        }
        let Some(templ) = self.generic_classes.get(name).cloned() else { return ty };
        if templ.type_params.len() != type_args.len() {
            self.report_error(loc, &format!("Class '{}' expects {} type arguments", name, templ.type_params.len()), "");
            return IyalType::Unknown;
        }
        self.output.classes.insert(canonical.clone(), ClassInfo {
            name: canonical.clone(),
            fields: Vec::new(),
            methods: Vec::new(),
            has_destructor: templ.has_destructor,
            interfaces: templ.interfaces.clone(),
            is_packed: templ.is_packed,
            alignment: templ.alignment,
            is_public: templ.is_public,
            type_args: type_args.to_vec(),
        });
        let subs = build_sub_map(&templ.type_params, type_args, loc);
        let cloner = AstCloner::new(subs);
        let mut inst_decl = cloner.clone_class(&templ, &canonical);
        if let Some(ext_ms) = self.generic_ext_blocks.get(name).cloned() {
            for em in ext_ms {
                inst_decl.methods.push(cloner.clone_func(&em, &em.name));
            }
        }
        let info = self.build_class_info(&inst_decl, type_args.to_vec());
        self.output.classes.insert(canonical.clone(), info);
        self.output.class_decls.insert(canonical.clone(), inst_decl.clone());

        for (ci, ctor) in inst_decl.constructors.iter().enumerate() {
            self.pending_bodies.push_back(PendingBody::ClassCtor {
                class_key: canonical.clone(),
                ctor_idx: ci,
                ctor: ctor.clone(),
            });
        }
        if inst_decl.has_destructor {
            if let Some(d) = &inst_decl.destructor {
                self.pending_bodies.push_back(PendingBody::ClassDtor {
                    class_key: canonical.clone(),
                    body: d.clone(),
                });
            }
        }
        for m in &inst_decl.methods {
            let fn_name = format!("{}::{}", canonical, m.name);
            self.pending_bodies.push_back(PendingBody::ClassMethod {
                class_key: canonical.clone(),
                fn_name,
                decl: m.clone(),
            });
        }
        ty
    }

    fn instantiate_func(&mut self, name: &str, type_args: &[IyalType], loc: &SourceLocation) -> Option<String> {
        let canonical = canonical_inst_name(name, type_args);
        if self.output.funcs.contains_key(&canonical) {
            return Some(canonical);
        }
        let templ = self.generic_funcs.get(name).cloned()?;
        if templ.type_params.len() != type_args.len() {
            self.report_error(loc, &format!("Function '{}' expects {} type arguments", name, templ.type_params.len()), "");
            return None;
        }
        let subs = build_sub_map(&templ.type_params, type_args, loc);
        let inst_decl = AstCloner::new(subs).clone_func(&templ, &canonical);
        let sig = self.func_sig_from_decl(&inst_decl);
        self.output.funcs.insert(canonical.clone(), sig);
        self.output.func_decls.insert(canonical.clone(), inst_decl.clone());
        self.pending_bodies.push_back(PendingBody::Func {
            canonical: canonical.clone(),
            decl: inst_decl,
        });
        Some(canonical)
    }

    fn check_pending_body(&mut self, item: PendingBody) {
        match item {
            PendingBody::Func { canonical, decl } => {
                if !self.analyzed_bodies.insert(canonical.clone()) {
                    return;
                }
                self.current_scope_tag = canonical.clone();
                let sig_ret = self
                    .output
                    .funcs
                    .get(&canonical)
                    .and_then(|s| match &s.func_type {
                        IyalType::Function { return_type, .. } => Some((**return_type).clone()),
                        _ => None,
                    })
                    .unwrap_or(IyalType::Void);
                self.current_return_type = Some(sig_ret.clone());
                self.current_this_type = None;
                self.push_scope();
                for p in &decl.params {
                    let pt = self.resolve_type_node(&p.param_type);
                    self.bind_var(&p.name, pt, true, false, None, p.loc.clone());
                }
                let tail_ty = self.check_block(&decl.body);
                if let (Some(tail), Some(ret)) = (tail_ty, &self.current_return_type) {
                    if !ret.is_void() && !tail.is_compatible_with(ret) {
                        self.report_error(
                            decl.body.tail_expr.as_ref().map(|e| e.loc()).unwrap_or(&decl.loc),
                            &format!("Function '{}' tail expression type '{}' does not match return type '{}'", canonical, tail, ret),
                            "",
                        );
                    }
                }
                self.pop_scope();
            }
            PendingBody::ClassMethod { class_key, fn_name, decl } => {
                if !self.analyzed_bodies.insert(fn_name.clone()) {
                    return;
                }
                self.current_scope_tag = fn_name;
                let this_ty = self.class_or_struct_type_for_key(&class_key);
                let sig_ret = decl
                    .return_type
                    .as_ref()
                    .map(|r| self.resolve_type_node(r))
                    .unwrap_or(IyalType::Void);
                self.current_return_type = Some(sig_ret);
                self.current_this_type = Some(this_ty.clone());
                self.push_scope();
                self.bind_var("suya", this_ty, true, false, None, decl.loc.clone());
                for p in &decl.params {
                    let pt = self.resolve_type_node(&p.param_type);
                    self.bind_var(&p.name, pt, true, false, None, p.loc.clone());
                }
                self.check_block(&decl.body);
                self.pop_scope();
                self.current_this_type = None;
            }
            PendingBody::ClassCtor { class_key, ctor_idx, ctor } => {
                let tag = format!("{}::__ctor_{}", class_key, ctor_idx);
                if !self.analyzed_bodies.insert(tag.clone()) {
                    return;
                }
                self.current_scope_tag = tag;
                let this_ty = self.class_or_struct_type_for_key(&class_key);
                self.current_return_type = Some(IyalType::Void);
                self.current_this_type = Some(this_ty.clone());
                self.push_scope();
                self.bind_var("suya", this_ty, true, false, None, ctor.loc.clone());
                for p in &ctor.params {
                    let pt = self.resolve_type_node(&p.param_type);
                    self.bind_var(&p.name, pt, true, false, None, p.loc.clone());
                }
                self.check_block(&ctor.body);
                self.pop_scope();
                self.current_this_type = None;
            }
            PendingBody::ClassDtor { class_key, body } => {
                let tag = format!("{}::__dtor", class_key);
                if !self.analyzed_bodies.insert(tag.clone()) {
                    return;
                }
                self.current_scope_tag = tag;
                let this_ty = self.class_or_struct_type_for_key(&class_key);
                self.current_return_type = Some(IyalType::Void);
                self.current_this_type = Some(this_ty.clone());
                self.push_scope();
                self.bind_var("suya", this_ty, true, false, None, body.loc.clone());
                self.check_block(&body);
                self.pop_scope();
                self.current_this_type = None;
            }
        }
    }

    fn class_or_struct_type_for_key(&self, key: &str) -> IyalType {
        if let Some(c) = self.output.classes.get(key) {
            let base = key.split("__").next().unwrap_or(key).to_string();
            return IyalType::Class { name: base, type_args: c.type_args.clone() };
        }
        if let Some(s) = self.output.structs.get(key) {
            let base = key.split("__").next().unwrap_or(key).to_string();
            return IyalType::Struct { name: base, type_args: s.type_args.clone() };
        }
        IyalType::from_token_kind(match key {
            "sorgal" => TokenKind::KwSorgal,
            _ => TokenKind::Invalid,
        })
        .unwrap_or(IyalType::Unknown)
    }

    fn push_scope(&mut self) {
        self.scopes.push(HashMap::new());
    }

    fn pop_scope(&mut self) {
        if self.scopes.len() > 1 {
            self.scopes.pop();
        }
    }

    fn bind_var(
        &mut self,
        name: &str,
        ty: IyalType,
        is_mutable: bool,
        is_const: bool,
        const_val: Option<ConstValue>,
        loc: SourceLocation,
    ) {
        self.output
            .var_types
            .insert((self.current_scope_tag.clone(), loc.offset, loc.length), ty.clone());
        if let Some(top) = self.scopes.last_mut() {
            top.insert(
                name.to_string(),
                VarBinding {
                    name: name.to_string(),
                    ty,
                    is_mutable,
                    is_const,
                    const_val,
                    def_loc: loc,
                },
            );
        }
    }

    fn lookup_var(&self, name: &str) -> Option<&VarBinding> {
        for scope in self.scopes.iter().rev() {
            if let Some(b) = scope.get(name) {
                return Some(b);
            }
        }
        None
    }

    fn check_block(&mut self, block: &BlockStmt) -> Option<IyalType> {
        self.push_scope();
        for s in &block.statements {
            self.check_stmt(s);
        }
        let tail = block.tail_expr.as_ref().map(|e| self.check_expr(e));
        self.pop_scope();
        tail
    }

    fn check_stmt(&mut self, stmt: &Stmt) {
        match stmt {
            Stmt::Block(b) => {
                self.check_block(b);
            }
            Stmt::VarDecl(v) => {
                let ann = v.type_annotation.as_ref().map(|t| self.resolve_type_node(t));
                let mut init_ty = self.check_expr(&v.initializer);
                // Array repeat/literal type propagation from annotation
                if let Some(IyalType::Array { elem, size }) = &ann {
                    if let Expr::ArrayLit { elements, repeat_count, .. } = &v.initializer {
                        if repeat_count.is_some() && !elements.is_empty() {
                            init_ty = IyalType::Array { elem: elem.clone(), size: *size };
                        } else if elements.is_empty() {
                            init_ty = IyalType::Array { elem: elem.clone(), size: *size };
                        }
                    }
                }
                let final_ty = if let Some(a) = ann {
                    if !init_ty.is_unknown() && !init_ty.is_compatible_with(&a) {
                        if !((init_ty.is_integer() && a.is_integer())
                            || (init_ty.is_float() && a.is_float())
                            || (init_ty.is_integer() && a.is_float()))
                        {
                            self.report_error(
                                &v.loc,
                                &format!("Cannot initialize '{}' of type '{}' with '{}'", v.name, a, init_ty),
                                "",
                            );
                        }
                    }
                    a
                } else {
                    if !init_ty.is_unknown() && !v.loc.filename.is_empty() {
                        self.output.inlay_hints.push(InlayHintInfo {
                            filename: v.loc.filename.clone(),
                            line: v.loc.line,
                            column: v.loc.column + v.name.len() as u32 + 4,
                            label: format!(": {}", init_ty.display_name()),
                            kind: 1,
                        });
                    }
                    init_ty
                };
                let cv = if v.is_const { self.eval_const_expr(&v.initializer) } else { None };
                self.bind_var(&v.name, final_ty, v.is_mutable, v.is_const, cv, v.loc.clone());
            }
            Stmt::DestructureDecl { loc, is_tuple, bindings, initializer } => {
                let init_ty = self.check_expr(initializer);
                if *is_tuple {
                    if let IyalType::Tuple(elems) = &init_ty {
                        for (i, b) in bindings.iter().enumerate() {
                            let bt = elems.get(i).cloned().unwrap_or(IyalType::Unknown);
                            self.bind_var(&b.local_name, bt, b.is_mutable, false, None, b.loc.clone());
                        }
                    } else {
                        for b in bindings {
                            self.bind_var(&b.local_name, IyalType::Unknown, b.is_mutable, false, None, b.loc.clone());
                        }
                        if !init_ty.is_unknown() {
                            self.report_error(loc, &format!("Tuple destructuring requires tuple type, got '{}'", init_ty), "");
                        }
                    }
                } else if let Some(key) = init_ty.canonical_struct_key() {
                    let sinfo = self.output.structs.get(&key).cloned();
                    for b in bindings {
                        let bt = sinfo
                            .as_ref()
                            .and_then(|s| s.field(&b.field_name))
                            .map(|f| f.field_type.clone())
                            .unwrap_or(IyalType::Unknown);
                        self.bind_var(&b.local_name, bt, b.is_mutable, false, None, b.loc.clone());
                    }
                } else {
                    for b in bindings {
                        self.bind_var(&b.local_name, IyalType::Unknown, b.is_mutable, false, None, b.loc.clone());
                    }
                }
            }
            Stmt::Assign { loc, target, value, op } => {
                let lhs_ty = self.check_expr(target);
                let rhs_ty = self.check_expr(value);
                if let Expr::Ident { name, .. } = target {
                    if let Some(b) = self.lookup_var(name) {
                        if b.is_const || !b.is_mutable {
                            self.report_error(
                                loc,
                                &format!("Cannot assign to immutable variable '{}'", name),
                                "Declare with 'edu maari' to allow mutation.",
                            );
                        }
                    }
                }
                if *op == TokenKind::Eq && !lhs_ty.is_unknown() && !rhs_ty.is_unknown() && !rhs_ty.is_compatible_with(&lhs_ty) {
                    if !(lhs_ty.is_numeric() && rhs_ty.is_numeric()) {
                        self.report_error(loc, &format!("Cannot assign '{}' to '{}'", rhs_ty, lhs_ty), "");
                    }
                }
            }
            Stmt::Expr(_, e) => {
                self.check_expr(e);
            }
            Stmt::Defer { action, .. } => {
                let prev = self.in_defer;
                self.in_defer = true;
                self.check_stmt(action);
                self.in_defer = prev;
            }
            Stmt::LetElse { loc, pattern, scrutinee, else_block } => {
                let scrut_ty = self.check_expr(scrutinee);
                let mut bound_names = HashSet::new();
                let is_irrefutable = self.check_pattern_bind(pattern, &scrut_ty, &mut bound_names);
                if is_irrefutable {
                    self.report_error(loc, "Irrefutable pattern in 'edu ... illayanil' let-else statement", "");
                }
                if let Some(eb) = else_block {
                    self.check_block(eb);
                }
            }
            Stmt::If(if_s) => {
                self.check_if_stmt(if_s, false);
            }
            Stmt::While { label, condition, let_pattern, body, .. } => {
                let cond_ty = self.check_expr(condition);
                self.loop_stack.push(LoopScope { label: label.clone() });
                self.push_scope();
                if let Some(pat) = let_pattern {
                    let mut names = HashSet::new();
                    self.check_pattern_bind(pat, &cond_ty, &mut names);
                }
                self.check_block(body);
                self.pop_scope();
                self.loop_stack.pop();
            }
            Stmt::DoWhile { label, body, condition, .. } => {
                self.loop_stack.push(LoopScope { label: label.clone() });
                self.check_block(body);
                self.loop_stack.pop();
                self.check_expr(condition);
            }
            Stmt::For { label, init, condition, step, body, .. } => {
                self.push_scope();
                if let Some(i) = init {
                    self.check_stmt(i);
                }
                if let Some(c) = condition {
                    self.check_expr(c);
                }
                if let Some(st) = step {
                    self.check_stmt(st);
                }
                self.loop_stack.push(LoopScope { label: label.clone() });
                self.check_block(body);
                self.loop_stack.pop();
                self.pop_scope();
            }
            Stmt::Foreach { label, var_name, var_names, var_locs, collection, range_end, body, loc, .. } => {
                let col_ty = self.check_expr(collection);
                let elem_ty = if let Some(re) = range_end {
                    self.check_expr(re);
                    if col_ty.is_integer() { col_ty.clone() } else { IyalType::I64 }
                } else {
                    match &col_ty {
                        IyalType::Array { elem, .. } | IyalType::Slice(elem) => (**elem).clone(),
                        IyalType::String => IyalType::Char,
                        _ => IyalType::I64,
                    }
                };
                self.loop_stack.push(LoopScope { label: label.clone() });
                self.push_scope();
                if var_names.len() > 1 {
                    self.bind_var(&var_names[0], IyalType::I64, false, false, None, var_locs.get(0).cloned().unwrap_or_else(|| loc.clone()));
                    for i in 1..var_names.len() {
                        let vt = if let IyalType::Tuple(t) = &elem_ty {
                            t.get(i - 1).cloned().unwrap_or(IyalType::Unknown)
                        } else {
                            elem_ty.clone()
                        };
                        self.bind_var(&var_names[i], vt, false, false, None, var_locs.get(i).cloned().unwrap_or_else(|| loc.clone()));
                    }
                } else {
                    self.bind_var(var_name, elem_ty, false, false, None, loc.clone());
                }
                self.check_block(body);
                self.pop_scope();
                self.loop_stack.pop();
            }
            Stmt::Match(m) => {
                self.check_match_stmt(m, false);
            }
            Stmt::Return { loc, value } => {
                if self.in_defer {
                    self.report_error(loc, "'thiruppu' (return) is not allowed inside 'mudivil' (defer)", "");
                }
                let val_ty = value.as_ref().map(|v| self.check_expr(v)).unwrap_or(IyalType::Void);
                if let Some(expected) = &self.current_return_type {
                    if !expected.is_void() && !val_ty.is_compatible_with(expected) {
                        if !(expected.is_numeric() && val_ty.is_numeric()) {
                            self.report_error(loc, &format!("Return type mismatch: expected '{}', got '{}'", expected, val_ty), "");
                        }
                    }
                }
            }
            Stmt::Break { loc, label } | Stmt::Continue { loc, label } => {
                if self.in_defer {
                    self.report_error(loc, "Loop jump is not allowed inside 'mudivil' (defer)", "");
                } else if self.loop_stack.is_empty() {
                    self.report_error(loc, "Loop control statement outside loop", "");
                } else if !label.is_empty() && !self.loop_stack.iter().any(|l| &l.label == label) {
                    self.report_error(loc, &format!("Loop label '@{}' not found", label), "");
                }
            }
            _ => {}
        }
    }

    fn check_if_stmt(&mut self, if_s: &IfStmt, as_value: bool) -> IyalType {
        let mut res = IyalType::Void;
        let check_one = |this: &mut Self, br: &IfBranch, idx: usize, cur_res: &mut IyalType| {
            let cond_ty = this.check_expr(&br.condition);
            this.push_scope();
            if let Some(pat) = &br.let_pattern {
                let mut names = HashSet::new();
                this.check_pattern_bind(pat, &cond_ty, &mut names);
            }
            let tail = this.check_block(&br.body);
            this.pop_scope();
            if as_value {
                if let Some(t) = tail {
                    if idx == 0 {
                        *cur_res = t;
                    }
                }
            }
        };
        check_one(self, &if_s.if_branch, 0, &mut res);
        for (idx, br) in if_s.else_if_branches.iter().enumerate() {
            check_one(self, br, idx + 1, &mut res);
        }
        if let Some(eb) = &if_s.else_branch {
            let tail = self.check_block(eb);
            if as_value && res.is_void() {
                if let Some(t) = tail {
                    res = t;
                }
            }
        }
        res
    }

    fn check_match_stmt(&mut self, m: &MatchStmt, as_value: bool) -> IyalType {
        let scrut_ty = self.check_expr(&m.scrutinee);
        let mut res = IyalType::Void;
        for (idx, arm) in m.arms.iter().enumerate() {
            self.push_scope();
            let mut bound = HashSet::new();
            self.check_pattern_bind(&arm.pattern, &scrut_ty, &mut bound);
            for ep in &arm.extra_patterns {
                let mut b2 = HashSet::new();
                self.check_pattern_bind(ep, &scrut_ty, &mut b2);
            }
            if let Some(re) = &arm.range_end {
                self.check_expr(re);
            }
            if !arm.binding_name.is_empty() && arm.binding_name != "_" {
                self.bind_var(&arm.binding_name, scrut_ty.clone(), false, false, None, arm.loc.clone());
            }
            if let Some(g) = &arm.guard {
                self.check_expr(g);
            }
            let tail = self.check_block(&arm.body);
            self.pop_scope();
            if as_value && idx == 0 {
                if let Some(t) = tail {
                    res = t;
                }
            }
        }
        if let Some(def) = &m.default_arm {
            let tail = self.check_block(def);
            if as_value && res.is_void() {
                if let Some(t) = tail {
                    res = t;
                }
            }
        }
        res
    }

    /// Returns true if pattern is irrefutable (wildcard `_` or bare identifier binding)
    fn check_pattern_bind(&mut self, pat: &Expr, scrut_ty: &IyalType, bound: &mut HashSet<String>) -> bool {
        match pat {
            Expr::Ident { loc, name, .. } => {
                if name == "_" {
                    return true;
                }
                if !bound.insert(name.clone()) {
                    self.report_error(loc, &format!("Duplicate binding '{}' in pattern", name), "");
                }
                self.bind_var(name, scrut_ty.clone(), false, false, None, loc.clone());
                true
            }
            Expr::Call { callee, args, .. } => {
                // Variant constructor pattern e.g. Some(x) or Option::Some(x)
                let (variant_name, enum_key) = self.extract_variant_pattern(callee, scrut_ty);
                let payload_ty = enum_key
                    .as_ref()
                    .and_then(|ek| self.output.enums.get(ek))
                    .and_then(|ei| ei.variant(&variant_name))
                    .and_then(|(_, v)| v.payload_type.clone())
                    .unwrap_or(IyalType::Unknown);
                for (idx, a) in args.iter().enumerate() {
                    let arg_ty = if args.len() > 1 {
                        if let IyalType::Tuple(elems) = &payload_ty {
                            elems.get(idx).cloned().unwrap_or(IyalType::Unknown)
                        } else {
                            payload_ty.clone()
                        }
                    } else {
                        payload_ty.clone()
                    };
                    self.check_pattern_bind(a, &arg_ty, bound);
                }
                false
            }
            Expr::Member { .. } | Expr::IntLit { .. } | Expr::CharLit { .. } | Expr::StringLit { .. } | Expr::BoolLit { .. } | Expr::Unary { .. } => {
                self.check_expr(pat);
                false
            }
            Expr::TupleLit { elements, .. } => {
                let mut irref = true;
                for (i, e) in elements.iter().enumerate() {
                    let et = if let IyalType::Tuple(ts) = scrut_ty {
                        ts.get(i).cloned().unwrap_or(IyalType::Unknown)
                    } else {
                        IyalType::Unknown
                    };
                    if !self.check_pattern_bind(e, &et, bound) {
                        irref = false;
                    }
                }
                irref
            }
            _ => {
                self.check_expr(pat);
                false
            }
        }
    }

    fn extract_variant_pattern(&self, callee: &Expr, scrut_ty: &IyalType) -> (String, Option<String>) {
        match callee {
            Expr::Ident { name, .. } => (name.clone(), scrut_ty.canonical_enum_key()),
            Expr::Member { object, member, .. } => {
                if let Expr::Ident { name: enum_name, type_args, .. } = &**object {
                    let key = if !type_args.is_empty() {
                        scrut_ty.canonical_enum_key().unwrap_or_else(|| enum_name.clone())
                    } else {
                        scrut_ty.canonical_enum_key().unwrap_or_else(|| enum_name.clone())
                    };
                    return (member.clone(), Some(key));
                }
                (member.clone(), scrut_ty.canonical_enum_key())
            }
            _ => (String::new(), None),
        }
    }

    fn record_expr_type(&mut self, expr: &Expr, ty: IyalType) -> IyalType {
        let loc = expr.loc();
        self.output.expr_types.insert(
            (self.current_scope_tag.clone(), loc.offset, loc.length, expr_tag(expr)),
            ty.clone(),
        );
        ty
    }

    fn check_expr(&mut self, expr: &Expr) -> IyalType {
        let ty = match expr {
            Expr::IntLit { suffix_type, .. } => {
                IyalType::from_token_kind(*suffix_type).unwrap_or(IyalType::I64)
            }
            Expr::FloatLit { suffix_type, .. } => {
                IyalType::from_token_kind(*suffix_type).unwrap_or(IyalType::F64)
            }
            Expr::CharLit { .. } => IyalType::Char,
            Expr::StringLit { .. } => IyalType::String,
            Expr::InterpString { exprs, .. } => {
                for e in exprs {
                    self.check_expr(e);
                }
                IyalType::String
            }
            Expr::BoolLit { .. } => IyalType::Bool,
            Expr::NullLit { .. } => IyalType::Null,
            Expr::This { loc } => {
                self.current_this_type.clone().unwrap_or_else(|| {
                    self.report_error(loc, "'suya' (this) used outside class/method", "");
                    IyalType::Unknown
                })
            }
            Expr::Ident { loc, name, type_args } => {
                let real_name = self.imported_explicit_names.get(name).cloned().unwrap_or_else(|| name.clone());
                if let Some(b) = self.lookup_var(&real_name).cloned() {
                    b.ty
                } else if !type_args.is_empty() && self.generic_funcs.contains_key(&real_name) {
                    let rargs: Vec<IyalType> = type_args.iter().map(|t| self.resolve_type_node(t)).collect();
                    if let Some(canon) = self.instantiate_func(&real_name, &rargs, loc) {
                        self.output.funcs.get(&canon).map(|s| s.func_type.clone()).unwrap_or(IyalType::Unknown)
                    } else {
                        IyalType::Unknown
                    }
                } else if let Some(sig) = self.output.funcs.get(&real_name).cloned() {
                    sig.func_type
                } else if let Some((gty, _, _)) = self.output.globals.get(&real_name) {
                    gty.clone()
                } else if self.output.enums.contains_key(&real_name) {
                    IyalType::Enum { name: real_name, type_args: Vec::new() }
                } else if self.output.classes.contains_key(&real_name) {
                    IyalType::Class { name: real_name, type_args: Vec::new() }
                } else if self.output.structs.contains_key(&real_name) {
                    IyalType::Struct { name: real_name, type_args: Vec::new() }
                } else if self.generic_classes.contains_key(&real_name) && !type_args.is_empty() {
                    let rargs: Vec<IyalType> = type_args.iter().map(|t| self.resolve_type_node(t)).collect();
                    self.instantiate_class(&real_name, &rargs, loc)
                } else if self.generic_enums.contains_key(&real_name) && !type_args.is_empty() {
                    let rargs: Vec<IyalType> = type_args.iter().map(|t| self.resolve_type_node(t)).collect();
                    self.instantiate_enum(&real_name, &rargs, loc)
                } else if self.module_aliases.contains_key(&real_name) {
                    IyalType::Unknown
                } else {
                    self.report_error(loc, &format!("Undefined identifier '{}'", name), "");
                    IyalType::Unknown
                }
            }
            Expr::Unary { op, operand, .. } => {
                let inner = self.check_expr(operand);
                match op {
                    TokenKind::Amp => IyalType::Pointer(Box::new(inner)),
                    TokenKind::Star => match inner {
                        IyalType::Pointer(p) => *p,
                        _ => IyalType::Unknown,
                    },
                    TokenKind::Bang => IyalType::Bool,
                    _ => inner,
                }
            }
            Expr::Binary { op, lhs, rhs, .. } => {
                let lt = self.check_expr(lhs);
                let rt = self.check_expr(rhs);
                match op {
                    TokenKind::EqEq
                    | TokenKind::BangEq
                    | TokenKind::Lt
                    | TokenKind::LtEq
                    | TokenKind::Gt
                    | TokenKind::GtEq
                    | TokenKind::AmpAmp
                    | TokenKind::PipePipe => IyalType::Bool,
                    TokenKind::Plus if lt == IyalType::String || rt == IyalType::String => IyalType::String,
                    _ => {
                        if lt.is_unknown() { rt } else if rt.is_float() && lt.is_integer() { rt } else { lt }
                    }
                }
            }
            Expr::Cast { expr, target_type, .. } => {
                self.check_expr(expr);
                self.resolve_type_node(target_type)
            }
            Expr::Call { loc, callee, args, arg_names } => self.check_call(loc, callee, args, arg_names),
            Expr::Member { loc, object, member, type_args } => self.check_member(loc, object, member, type_args),
            Expr::Index { array, index, .. } => {
                let at = self.check_expr(array);
                self.check_expr(index);
                match at {
                    IyalType::Array { elem, .. } | IyalType::Slice(elem) | IyalType::Pointer(elem) => *elem,
                    IyalType::String => IyalType::Char,
                    _ => IyalType::Unknown,
                }
            }
            Expr::Slice { target, start, end, .. } => {
                let tt = self.check_expr(target);
                if let Some(s) = start { self.check_expr(s); }
                if let Some(e) = end { self.check_expr(e); }
                match tt {
                    IyalType::Array { elem, .. } | IyalType::Slice(elem) | IyalType::Pointer(elem) => IyalType::Slice(elem),
                    IyalType::String => IyalType::String,
                    _ => tt,
                }
            }
            Expr::StructLit { loc, qualifier: _, type_name, type_args, fields } => {
                let resolved_args: Vec<IyalType> = type_args.iter().map(|t| self.resolve_type_node(t)).collect();
                let st_ty = if !resolved_args.is_empty() && self.generic_structs.contains_key(type_name) {
                    self.instantiate_struct(type_name, &resolved_args, loc)
                } else {
                    IyalType::Struct { name: type_name.clone(), type_args: resolved_args }
                };
                for fi in fields {
                    self.check_expr(&fi.value);
                }
                if let Some(key) = st_ty.canonical_struct_key() {
                    if let Some(sinfo) = self.output.structs.get(&key).cloned() {
                        for fi in fields {
                            if sinfo.field(&fi.name).is_none() {
                                self.report_error(&fi.loc, &format!("Struct '{}' has no field '{}'", key, fi.name), "");
                            }
                        }
                    } else {
                        self.report_error(loc, &format!("Unknown struct '{}'", type_name), "");
                    }
                }
                st_ty
            }
            Expr::ArrayLit { elements, repeat_count, .. } => {
                let mut elem_ty = IyalType::I64;
                for (i, e) in elements.iter().enumerate() {
                    let t = self.check_expr(e);
                    if i == 0 && !t.is_unknown() {
                        elem_ty = t;
                    }
                }
                let size = if let Some(rc) = repeat_count {
                    self.check_expr(rc);
                    match self.eval_const_expr(rc) {
                        Some(ConstValue::Int(n)) if n >= 0 => n as u64,
                        Some(ConstValue::UInt(n)) => n,
                        _ => 1,
                    }
                } else {
                    elements.len() as u64
                };
                IyalType::Array { elem: Box::new(elem_ty), size }
            }
            Expr::TupleLit { elements, .. } => {
                IyalType::Tuple(elements.iter().map(|e| self.check_expr(e)).collect())
            }
            Expr::SizeOf { target_type, .. } => {
                self.resolve_type_node(target_type);
                IyalType::Usize
            }
            Expr::MacroCall { loc, name, args, type_args } => self.check_macro_call(loc, name, args, type_args),
            Expr::Try { expr, loc } => {
                let inner = self.check_expr(expr);
                if let Some(key) = inner.canonical_enum_key() {
                    if let Some(ei) = self.output.enums.get(&key) {
                        if let Some((_, v)) = ei.variants.iter().enumerate().find(|(_, v)| v.name == "Ok" || v.name == "Some" || v.name == "Ulladhu") {
                            return self.record_expr_type(
                                &Expr::Try { loc: loc.clone(), expr: expr.clone() },
                                v.payload_type.clone().unwrap_or(IyalType::Void),
                            );
                        }
                    }
                }
                inner
            }
            Expr::Ternary { cond, then_expr, else_expr, .. } => {
                self.check_expr(cond);
                let tt = self.check_expr(then_expr);
                let _et = self.check_expr(else_expr);
                tt
            }
            Expr::Lambda { loc, params, return_type, body } => {
                self.check_lambda(loc, params, return_type.as_ref(), body)
            }
            Expr::BlockExpr { block, .. } => self.check_block(block).unwrap_or(IyalType::Void),
            Expr::IfExpr { if_stmt, .. } => self.check_if_stmt(if_stmt, true),
            Expr::MatchExpr { match_stmt, .. } => self.check_match_stmt(match_stmt, true),
        };
        self.record_expr_type(expr, ty)
    }

    fn check_call(&mut self, loc: &SourceLocation, callee: &Expr, args: &[Expr], _arg_names: &[String]) -> IyalType {
        let arg_types: Vec<IyalType> = args.iter().map(|a| self.check_expr(a)).collect();
        let node_key = (self.current_scope_tag.clone(), loc.offset, loc.length);

        // Builtin print aliases
        if let Expr::Ident { name, type_args, .. } = callee {
            if name == "achidu" || name == "achiduVari" {
                self.output.call_targets.insert(node_key.clone(), CallTarget::Builtin(name.clone()));
                return IyalType::Void;
            }
            if name == "v4f32_splat" || name == "v4f32" {
                self.output.call_targets.insert(node_key.clone(), CallTarget::Builtin(name.clone()));
                return IyalType::V4f32;
            }
            if name == "v4f64_splat" || name == "v4f64" {
                self.output.call_targets.insert(node_key.clone(), CallTarget::Builtin(name.clone()));
                return IyalType::V4f64;
            }
            if name == "v4i32_splat" || name == "v4i32" {
                self.output.call_targets.insert(node_key.clone(), CallTarget::Builtin(name.clone()));
                return IyalType::V4i32;
            }

            let real_name = self.imported_explicit_names.get(name).cloned().unwrap_or_else(|| name.clone());

            // Generic function instantiation (explicit type args OR inferred from arg_types!)
            if let Some(gf) = self.generic_funcs.get(&real_name).cloned() {
                let mut rargs: Vec<IyalType> = type_args.iter().map(|t| self.resolve_type_node(t)).collect();
                if rargs.is_empty() && !gf.type_params.is_empty() {
                    rargs = infer_generic_type_args(&gf, &arg_types);
                }
                if rargs.len() == gf.type_params.len() {
                    if let Some(canon) = self.instantiate_func(&real_name, &rargs, loc) {
                        self.output.call_targets.insert(node_key.clone(), CallTarget::Direct(canon.clone()));
                        if let Some(sig) = self.output.funcs.get(&canon) {
                            if let IyalType::Function { return_type, .. } = &sig.func_type {
                                return (**return_type).clone();
                            }
                        }
                    }
                }
            }

            if let Some(sig) = self.output.funcs.get(&real_name).cloned() {
                if sig.is_extern {
                    self.output.call_targets.insert(
                        node_key.clone(),
                        CallTarget::Extern { name: real_name.clone(), link_name: sig.link_name },
                    );
                } else {
                    self.output.call_targets.insert(node_key.clone(), CallTarget::Direct(real_name.clone()));
                }
                if let IyalType::Function { return_type, .. } = sig.func_type {
                    return *return_type;
                }
            }

            // Direct Class constructor invocation: `ClassName(args...)` or `ClassName<T>(args...)`
            if self.generic_classes.contains_key(&real_name) || self.output.classes.contains_key(&real_name) {
                let class_ty = if !type_args.is_empty() && self.generic_classes.contains_key(&real_name) {
                    let rargs: Vec<IyalType> = type_args.iter().map(|t| self.resolve_type_node(t)).collect();
                    self.instantiate_class(&real_name, &rargs, loc)
                } else if self.output.classes.contains_key(&real_name) {
                    IyalType::Class { name: real_name, type_args: Vec::new() }
                } else {
                    IyalType::Unknown
                };
                if let Some(ck) = class_ty.canonical_class_key() {
                    let ctor_idx = self
                        .output
                        .class_decls
                        .get(&ck)
                        .and_then(|cd| {
                            cd.constructors
                                .iter()
                                .position(|c| c.params.len() == args.len())
                                .or(if cd.constructors.is_empty() { None } else { Some(0) })
                        })
                        .unwrap_or(0);
                    self.output.call_targets.insert(
                        node_key.clone(),
                        CallTarget::ClassCtor { class_key: ck, ctor_index: ctor_idx },
                    );
                    return class_ty;
                }
            }
        }

        // Static Class constructor / Enum variant / Module call / Instance method call: obj.member(args)
        if let Expr::Member { object, member, type_args, .. } = callee {
            if let Expr::Ident { name: obj_name, type_args: obj_targs, .. } = &**object {
                let real_obj = self.imported_explicit_names.get(obj_name).cloned().unwrap_or_else(|| obj_name.clone());

                // Module call e.g. math.abs(x)
                if self.module_aliases.contains_key(&real_obj) {
                    if self.generic_funcs.contains_key(member) {
                        let mut rargs: Vec<IyalType> = type_args.iter().map(|t| self.resolve_type_node(t)).collect();
                        if rargs.is_empty() {
                            if let Some(gf) = self.generic_funcs.get(member).cloned() {
                                rargs = infer_generic_type_args(&gf, &arg_types);
                            }
                        }
                        if let Some(canon) = self.instantiate_func(member, &rargs, loc) {
                            self.output.call_targets.insert(node_key.clone(), CallTarget::Direct(canon.clone()));
                            if let Some(sig) = self.output.funcs.get(&canon) {
                                if let IyalType::Function { return_type, .. } = &sig.func_type {
                                    return (**return_type).clone();
                                }
                            }
                        }
                    }
                    if let Some(sig) = self.output.funcs.get(member).cloned() {
                        let ct = if sig.is_extern {
                            CallTarget::Extern { name: member.clone(), link_name: sig.link_name }
                        } else {
                            CallTarget::Direct(member.clone())
                        };
                        self.output.call_targets.insert(node_key.clone(), ct);
                        if let IyalType::Function { return_type, .. } = sig.func_type {
                            return *return_type;
                        }
                    }
                }

                // Class static constructor Class.new(...) or Class<T>.new(...)
                if member == "new" {
                    let class_ty = if !obj_targs.is_empty() && self.generic_classes.contains_key(&real_obj) {
                        let rargs: Vec<IyalType> = obj_targs.iter().map(|t| self.resolve_type_node(t)).collect();
                        self.instantiate_class(&real_obj, &rargs, loc)
                    } else if self.output.classes.contains_key(&real_obj) {
                        IyalType::Class { name: real_obj.clone(), type_args: Vec::new() }
                    } else {
                        IyalType::Unknown
                    };
                    if let Some(ck) = class_ty.canonical_class_key() {
                        let ctor_idx = self
                            .output
                            .class_decls
                            .get(&ck)
                            .and_then(|cd| {
                                cd.constructors
                                    .iter()
                                    .position(|c| c.params.len() == args.len())
                                    .or(if cd.constructors.is_empty() { None } else { Some(0) })
                            })
                            .unwrap_or(0);
                        self.output.call_targets.insert(node_key.clone(), CallTarget::ClassCtor { class_key: ck, ctor_index: ctor_idx });
                        return class_ty;
                    }
                }

                // Enum payload variant constructor Option<en64>.Some(x) / Mudivu.Ok(v)
                let enum_ty_opt = if !obj_targs.is_empty() && self.generic_enums.contains_key(&real_obj) {
                    let rargs: Vec<IyalType> = obj_targs.iter().map(|t| self.resolve_type_node(t)).collect();
                    Some(self.instantiate_enum(&real_obj, &rargs, loc))
                } else if self.output.enums.contains_key(&real_obj) {
                    Some(IyalType::Enum { name: real_obj.clone(), type_args: Vec::new() })
                } else {
                    None
                };
                if let Some(ety) = enum_ty_opt {
                    if let Some(ek) = ety.canonical_enum_key() {
                        if let Some(ei) = self.output.enums.get(&ek) {
                            if let Some((vidx, _)) = ei.variant(member) {
                                self.output.call_targets.insert(node_key.clone(), CallTarget::EnumVariant { enum_key: ek, variant_idx: vidx });
                                return ety;
                            }
                        }
                    }
                }
            }

            // Instance method call: obj.method(args)
            let obj_ty = self.check_expr(object);
            let receiver_key = receiver_key_for_type(&obj_ty);
            if let Some(cinfo) = obj_ty.canonical_class_key().and_then(|k| self.output.classes.get(&k).cloned()) {
                if let Some(msig) = cinfo.methods.iter().find(|m| m.name == *member) {
                    let fn_name = format!("{}::{}", cinfo.name, member);
                    self.output.call_targets.insert(
                        node_key.clone(),
                        CallTarget::Method { receiver_key: cinfo.name, method_name: member.clone(), fn_name },
                    );
                    if let IyalType::Function { return_type, .. } = &msig.func_type {
                        return (**return_type).clone();
                    }
                }
            }
            if let Some(ext_list) = self.output.ext_methods.get(&receiver_key).cloned() {
                if let Some(msig) = ext_list.iter().find(|m| m.name == *member) {
                    let fn_name = format!("{}::{}", receiver_key, member);
                    self.output.call_targets.insert(
                        node_key.clone(),
                        CallTarget::Method { receiver_key, method_name: member.clone(), fn_name },
                    );
                    if let IyalType::Function { return_type, .. } = &msig.func_type {
                        return (**return_type).clone();
                    }
                }
            }

            // Built-in string / array / slice / SIMD methods
            if let Some(ret) = self.check_builtin_method(&obj_ty, member) {
                self.output.call_targets.insert(
                    node_key.clone(),
                    CallTarget::Builtin(format!("{}.{}", obj_ty.mangled_name(), member)),
                );
                return ret;
            }
        }

        // Fallback: evaluate callee expression (e.g., function pointer or variable)
        let callee_ty = self.check_expr(callee);
        if let IyalType::Function { return_type, .. } = callee_ty {
            self.output.call_targets.insert(node_key.clone(), CallTarget::Indirect);
            return *return_type;
        }

        IyalType::Unknown
    }

    fn check_builtin_method(&self, obj_ty: &IyalType, member: &str) -> Option<IyalType> {
        match obj_ty {
            IyalType::String => match member {
                "alavu" | "len" | "neelam" => Some(IyalType::Usize),
                "is_empty" | "verumaiya" | "contains" | "starts_with" | "ends_with" => Some(IyalType::Bool),
                "trim" | "to_upper" | "to_lower" | "substr" | "slice" => Some(IyalType::String),
                _ => None,
            },
            IyalType::Array { .. } | IyalType::Slice(_) => match member {
                "alavu" | "len" => Some(IyalType::Usize),
                "is_empty" => Some(IyalType::Bool),
                _ => None,
            },
            _ => None,
        }
    }

    fn check_member(&mut self, loc: &SourceLocation, object: &Expr, member: &str, type_args: &[TypeNode]) -> IyalType {
        // Static Enum::Variant or Module.Item
        if let Expr::Ident { name, type_args: obj_targs, .. } = object {
            let real_name = self.imported_explicit_names.get(name).cloned().unwrap_or_else(|| name.clone());
            if self.module_aliases.contains_key(&real_name) {
                if !type_args.is_empty() && self.generic_funcs.contains_key(member) {
                    let rargs: Vec<IyalType> = type_args.iter().map(|t| self.resolve_type_node(t)).collect();
                    if let Some(canon) = self.instantiate_func(member, &rargs, loc) {
                        return self.output.funcs.get(&canon).map(|s| s.func_type.clone()).unwrap_or(IyalType::Unknown);
                    }
                }
                if let Some(sig) = self.output.funcs.get(member) {
                    return sig.func_type.clone();
                }
                if let Some((gty, _, _)) = self.output.globals.get(member) {
                    return gty.clone();
                }
            }

            if !obj_targs.is_empty() && self.generic_enums.contains_key(&real_name) {
                let rargs: Vec<IyalType> = obj_targs.iter().map(|t| self.resolve_type_node(t)).collect();
                let ety = self.instantiate_enum(&real_name, &rargs, loc);
                return ety;
            }
            if self.output.enums.contains_key(&real_name) {
                return IyalType::Enum { name: real_name, type_args: Vec::new() };
            }
        }

        let obj_ty = self.check_expr(object);
        let base_ty = match &obj_ty {
            IyalType::Pointer(p) => (**p).clone(),
            other => other.clone(),
        };

        // Tuple numeric field .0, .1
        if let IyalType::Tuple(elems) = &base_ty {
            if let Ok(idx) = member.parse::<usize>() {
                if let Some(t) = elems.get(idx) {
                    return t.clone();
                }
            }
        }

        // String/Array/Slice `.alavu` / `.len` / `.ptr`
        if matches!(base_ty, IyalType::String | IyalType::Array { .. } | IyalType::Slice(_)) {
            if member == "alavu" || member == "len" || member == "neelam" {
                return IyalType::Usize;
            }
            if member == "ptr" {
                return match base_ty {
                    IyalType::String => IyalType::Pointer(Box::new(IyalType::Char)),
                    IyalType::Array { elem, .. } | IyalType::Slice(elem) => IyalType::Pointer(elem),
                    _ => IyalType::Unknown,
                };
            }
        }

        // SIMD lane access `.x`, `.y`, `.z`, `.w` or `.0..3`
        if base_ty.is_simd() && matches!(member, "x" | "y" | "z" | "w" | "0" | "1" | "2" | "3") {
            return base_ty.simd_lane_type().unwrap_or(IyalType::Unknown);
        }

        // Struct field lookup
        if let Some(sk) = base_ty.canonical_struct_key() {
            if let Some(si) = self.output.structs.get(&sk) {
                if let Some(f) = si.field(member) {
                    return f.field_type.clone();
                }
            }
        }

        // Class field or method lookup
        if let Some(ck) = base_ty.canonical_class_key() {
            if let Some(ci) = self.output.classes.get(&ck) {
                if let Some(idx) = ci.field_index(member) {
                    return ci.fields[idx].field_type.clone();
                }
                if let Some(m) = ci.methods.iter().find(|m| m.name == member) {
                    return m.func_type.clone();
                }
            }
        }

        let rk = receiver_key_for_type(&base_ty);
        if let Some(ext) = self.output.ext_methods.get(&rk) {
            if let Some(m) = ext.iter().find(|m| m.name == member) {
                return m.func_type.clone();
            }
        }

        if !base_ty.is_unknown() {
            self.report_error(loc, &format!("Type '{}' has no member '{}'", base_ty, member), "");
        }
        IyalType::Unknown
    }

    fn check_macro_call(&mut self, loc: &SourceLocation, name: &str, args: &[Expr], type_args: &[TypeNode]) -> IyalType {
        for a in args {
            self.check_expr(a);
        }
        for ta in type_args {
            self.resolve_type_node(ta);
        }
        match name {
            "target_os" | "target_arch" | "format" | "sorgal" | "type_name" => IyalType::String,
            "c_sorgal" => IyalType::Pointer(Box::new(IyalType::Char)),
            "urudhi" | "atomic_store" | "memory_fence" | "cpu_pause" | "volatile_store" => IyalType::Void,
            "atomic_cas" => IyalType::Bool,
            "field_count" | "syscall" | "asm" | "asm_intel" | "atomic_load" | "atomic_add"
            | "bit_clz" | "bit_ctz" | "bit_ctpop" | "bit_bswap32" | "bit_bswap64"
            | "ptr_diff" => {
                if let Some(Expr::Ident { name: _, .. }) = args.first() {
                    if name == "atomic_load" {
                        let first_ty = args.first().map(|a| self.output.get_expr_type(&self.current_scope_tag, a)).unwrap_or(IyalType::Unknown);
                        if let Some(pt) = first_ty.pointee() {
                            return pt.clone();
                        }
                    }
                }
                IyalType::I64
            }
            "ptr_add" => {
                let first_ty = args.first().map(|a| self.output.get_expr_type(&self.current_scope_tag, a)).unwrap_or(IyalType::Pointer(Box::new(IyalType::U8)));
                first_ty
            }
            "volatile_load" => {
                let first_ty = args.first().map(|a| self.output.get_expr_type(&self.current_scope_tag, a)).unwrap_or(IyalType::Unknown);
                first_ty.pointee().cloned().unwrap_or(IyalType::I64)
            }
            "v4f32" | "simd_splat" => IyalType::V4f32,
            "v4f64" => IyalType::V4f64,
            "v4i32" => IyalType::V4i32,
            "simd_hadd" | "simd_dot4" => {
                let first_ty = args.first().map(|a| self.output.get_expr_type(&self.current_scope_tag, a)).unwrap_or(IyalType::V4f32);
                first_ty.simd_lane_type().unwrap_or(IyalType::F32)
            }
            _ => {
                self.report_error(loc, &format!("Unknown built-in macro '{}!'", name), "");
                IyalType::Unknown
            }
        }
    }

    fn check_lambda(
        &mut self,
        loc: &SourceLocation,
        params: &[(String, Option<TypeNode>)],
        return_type: Option<&TypeNode>,
        body: &BlockStmt,
    ) -> IyalType {
        let idx = self.lambda_counter;
        self.lambda_counter += 1;
        let fn_name = format!("__lambda_{}_{}", sanitize_ident(&self.current_scope_tag), idx);

        let ptypes: Vec<IyalType> = params
            .iter()
            .map(|(_, tn)| tn.as_ref().map(|t| self.resolve_type_node(t)).unwrap_or(IyalType::I64))
            .collect();
        let ret = return_type.map(|r| self.resolve_type_node(r)).unwrap_or(IyalType::Unknown);

        // Save surrounding function context & analyze lambda body
        let saved_scope_tag = std::mem::replace(&mut self.current_scope_tag, fn_name.clone());
        let saved_ret = std::mem::replace(&mut self.current_return_type, Some(ret.clone()));
        let saved_loops = std::mem::take(&mut self.loop_stack);
        let saved_defer = std::mem::replace(&mut self.in_defer, false);

        // Snapshot outer locals for capture detection
        let mut outer_vars = HashMap::new();
        for sc in &self.scopes {
            for (k, v) in sc {
                outer_vars.insert(k.clone(), v.ty.clone());
            }
        }

        self.push_scope();
        let mut param_pairs = Vec::new();
        for ((pn, _), pt) in params.iter().zip(ptypes.iter()) {
            self.bind_var(pn, pt.clone(), true, false, None, loc.clone());
            param_pairs.push((pn.clone(), pt.clone()));
        }
        let inferred_tail = self.check_block(body);
        self.pop_scope();

        let final_ret = if ret.is_unknown() {
            inferred_tail.unwrap_or(IyalType::Void)
        } else {
            ret
        };

        // Restore context
        self.current_scope_tag = saved_scope_tag.clone();
        self.current_return_type = saved_ret;
        self.loop_stack = saved_loops;
        self.in_defer = saved_defer;

        // Collect captured free variables from body AST
        let mut param_names: HashSet<String> = params.iter().map(|(n, _)| n.clone()).collect();
        let mut referenced = HashSet::new();
        collect_idents_in_block(body, &mut referenced);
        let mut captures = Vec::new();
        for r in referenced {
            if !param_names.contains(&r) {
                if let Some(ty) = outer_vars.get(&r) {
                    captures.push((r, ty.clone()));
                }
            }
            let _ = &mut param_names;
        }
        captures.sort_by(|a, b| a.0.cmp(&b.0));

        let lower = LambdaLowering {
            fn_name: fn_name.clone(),
            params: param_pairs,
            return_type: final_ret.clone(),
            captures,
            body: body.clone(),
        };
        self.output.lambdas.insert((saved_scope_tag, loc.offset, loc.length), lower.clone());
        self.output.lambda_list.push(lower);

        IyalType::Function { params: ptypes, return_type: Box::new(final_ret) }
    }

    pub fn eval_const_expr(&self, expr: &Expr) -> Option<ConstValue> {
        match expr {
            Expr::IntLit { value, .. } => Some(ConstValue::Int(*value as i64)),
            Expr::FloatLit { value, .. } => Some(ConstValue::Float(*value)),
            Expr::BoolLit { value, .. } => Some(ConstValue::Bool(*value)),
            Expr::CharLit { value, .. } => Some(ConstValue::Char(*value)),
            Expr::StringLit { value, .. } => Some(ConstValue::Str(value.clone())),
            Expr::Ident { name, .. } => self.lookup_var(name).and_then(|b| b.const_val.clone()),
            Expr::MacroCall { name, .. } => match name.as_str() {
                "target_os" => Some(ConstValue::Str(self.target_os.clone())),
                "target_arch" => Some(ConstValue::Str(self.target_arch.clone())),
                _ => None,
            },
            Expr::Unary { op, operand, .. } => match (op, self.eval_const_expr(operand)?) {
                (TokenKind::Minus, ConstValue::Int(v)) => Some(ConstValue::Int(-v)),
                (TokenKind::Minus, ConstValue::Float(v)) => Some(ConstValue::Float(-v)),
                (TokenKind::Bang, ConstValue::Bool(b)) => Some(ConstValue::Bool(!b)),
                (TokenKind::Tilde, ConstValue::Int(v)) => Some(ConstValue::Int(!v)),
                _ => None,
            },
            Expr::Binary { op, lhs, rhs, .. } => {
                let l = self.eval_const_expr(lhs)?;
                let r = self.eval_const_expr(rhs)?;
                match (l, r) {
                    (ConstValue::Int(a), ConstValue::Int(b)) => match op {
                        TokenKind::Plus => Some(ConstValue::Int(a.wrapping_add(b))),
                        TokenKind::Minus => Some(ConstValue::Int(a.wrapping_sub(b))),
                        TokenKind::Star => Some(ConstValue::Int(a.wrapping_mul(b))),
                        TokenKind::Slash if b != 0 => Some(ConstValue::Int(a / b)),
                        TokenKind::Percent if b != 0 => Some(ConstValue::Int(a % b)),
                        TokenKind::EqEq => Some(ConstValue::Bool(a == b)),
                        TokenKind::BangEq => Some(ConstValue::Bool(a != b)),
                        TokenKind::Lt => Some(ConstValue::Bool(a < b)),
                        TokenKind::LtEq => Some(ConstValue::Bool(a <= b)),
                        TokenKind::Gt => Some(ConstValue::Bool(a > b)),
                        TokenKind::GtEq => Some(ConstValue::Bool(a >= b)),
                        _ => None,
                    },
                    (ConstValue::Str(a), ConstValue::Str(b)) => match op {
                        TokenKind::EqEq => Some(ConstValue::Bool(a == b)),
                        TokenKind::BangEq => Some(ConstValue::Bool(a != b)),
                        TokenKind::Plus => Some(ConstValue::Str(format!("{}{}", a, b))),
                        _ => None,
                    },
                    _ => None,
                }
            }
            _ => None,
        }
    }
}

fn build_sub_map(params: &[String], args: &[IyalType], loc: &SourceLocation) -> HashMap<String, TypeNode> {
    let mut map = HashMap::new();
    for (p, a) in params.iter().zip(args.iter()) {
        map.insert(p.clone(), type_to_ast_node(a, loc.clone()));
    }
    map
}

fn unify_type_node_param(
    tn: &TypeNode,
    actual: &IyalType,
    type_params: &[String],
    out: &mut HashMap<String, IyalType>,
) {
    match tn {
        TypeNode::Named { qualifier, name, type_args, .. } => {
            if qualifier.is_empty() && type_args.is_empty() && type_params.contains(name) {
                out.entry(name.clone()).or_insert_with(|| actual.clone());
                return;
            }
            let actual_args: &[IyalType] = match actual {
                IyalType::Struct { type_args: aa, .. }
                | IyalType::Enum { type_args: aa, .. }
                | IyalType::Class { type_args: aa, .. } => aa,
                _ => &[],
            };
            for (pt, at) in type_args.iter().zip(actual_args.iter()) {
                unify_type_node_param(pt, at, type_params, out);
            }
        }
        TypeNode::Pointer { pointee, .. } => {
            if let IyalType::Pointer(ap) = actual {
                unify_type_node_param(pointee, ap, type_params, out);
            }
        }
        TypeNode::Slice { element_type, .. } => {
            if let IyalType::Slice(ae) = actual {
                unify_type_node_param(element_type, ae, type_params, out);
            }
        }
        TypeNode::Array { element_type, .. } => {
            if let IyalType::Array { elem: ae, .. } = actual {
                unify_type_node_param(element_type, ae, type_params, out);
            }
        }
        TypeNode::Tuple { elements, .. } => {
            if let IyalType::Tuple(ae) = actual {
                for (pe, a) in elements.iter().zip(ae.iter()) {
                    unify_type_node_param(pe, a, type_params, out);
                }
            }
        }
        _ => {}
    }
}

fn infer_generic_type_args(gf: &FuncDecl, arg_types: &[IyalType]) -> Vec<IyalType> {
    let mut inferred = HashMap::new();
    for (param, aty) in gf.params.iter().zip(arg_types.iter()) {
        unify_type_node_param(&param.param_type, aty, &gf.type_params, &mut inferred);
    }
    gf.type_params
        .iter()
        .filter_map(|tp| inferred.get(tp).cloned())
        .collect()
}

fn receiver_key_for_type(ty: &IyalType) -> String {
    match ty {
        IyalType::Struct { .. } => ty.canonical_struct_key().unwrap_or_default(),
        IyalType::Class { .. } => ty.canonical_class_key().unwrap_or_default(),
        IyalType::Enum { .. } => ty.canonical_enum_key().unwrap_or_default(),
        IyalType::Pointer(p) => receiver_key_for_type(p),
        _ => ty.display_name(),
    }
}

fn collect_idents_in_block(block: &BlockStmt, out: &mut HashSet<String>) {
    for s in &block.statements {
        collect_idents_in_stmt(s, out);
    }
    if let Some(t) = &block.tail_expr {
        collect_idents_in_expr(t, out);
    }
}

fn collect_idents_in_stmt(stmt: &Stmt, out: &mut HashSet<String>) {
    match stmt {
        Stmt::Block(b) => collect_idents_in_block(b, out),
        Stmt::VarDecl(v) => collect_idents_in_expr(&v.initializer, out),
        Stmt::Assign { target, value, .. } => {
            collect_idents_in_expr(target, out);
            collect_idents_in_expr(value, out);
        }
        Stmt::Expr(_, e) => collect_idents_in_expr(e, out),
        Stmt::If(i) => {
            collect_idents_in_expr(&i.if_branch.condition, out);
            collect_idents_in_block(&i.if_branch.body, out);
            for b in &i.else_if_branches {
                collect_idents_in_expr(&b.condition, out);
                collect_idents_in_block(&b.body, out);
            }
            if let Some(eb) = &i.else_branch {
                collect_idents_in_block(eb, out);
            }
        }
        Stmt::Return { value, .. } => {
            if let Some(v) = value {
                collect_idents_in_expr(v, out);
            }
        }
        _ => {}
    }
}

fn collect_idents_in_expr(expr: &Expr, out: &mut HashSet<String>) {
    match expr {
        Expr::Ident { name, .. } => {
            out.insert(name.clone());
        }
        Expr::Unary { operand, .. } => collect_idents_in_expr(operand, out),
        Expr::Binary { lhs, rhs, .. } => {
            collect_idents_in_expr(lhs, out);
            collect_idents_in_expr(rhs, out);
        }
        Expr::Call { callee, args, .. } => {
            collect_idents_in_expr(callee, out);
            for a in args {
                collect_idents_in_expr(a, out);
            }
        }
        Expr::Member { object, .. } => collect_idents_in_expr(object, out),
        Expr::Index { array, index, .. } => {
            collect_idents_in_expr(array, out);
            collect_idents_in_expr(index, out);
        }
        Expr::BlockExpr { block, .. } => collect_idents_in_block(block, out),
        _ => {}
    }
}
