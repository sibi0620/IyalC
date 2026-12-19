use std::collections::{HashMap, HashSet};
use iyal_ast::ast::*;
use iyal_ast::token::TokenKind;
use iyal_sema::{
    canonical_inst_name, sanitize_ident, CallTarget, LambdaLowering, SemaOutput, StructInfo,
    IyalType,
};

#[derive(Clone, Debug)]
struct LocalSlot {
    ptr_reg: String,
    ty: IyalType,
    llvm_ty: String,
}

#[derive(Clone, Debug)]
enum CleanupAction {
    ClassDtor { obj_ptr: String, dtor_fn: String },
    DeferStmt { stmt: Stmt, on_error_only: bool },
}

#[derive(Clone, Debug)]
struct CleanupScope {
    items: Vec<CleanupAction>,
}

#[derive(Clone, Debug)]
struct LoopTargets {
    label: String,
    break_lbl: String,
    continue_lbl: String,
    scope_depth: usize,
}

pub struct IrGenerator<'a> {
    pub sema: &'a SemaOutput,
    pub target_triple: String,
    pub target_os: String,
    pub target_arch: String,
    pub is_test_mode: bool,
    pub opt_level: u8,

    header: String,
    body: String,
    string_pool: HashMap<Vec<u8>, (String, usize)>,
    next_str_id: usize,

    fn_prefix: String,
    current_scope_tag: String,
    current_ret_ty: IyalType,
    allocas: Vec<String>,
    fn_ir: String,
    reg_counter: usize,
    lbl_counter: usize,
    block_terminated: bool,

    locals: Vec<HashMap<String, LocalSlot>>,
    cleanups: Vec<CleanupScope>,
    loops: Vec<LoopTargets>,

    declared_externs: HashSet<String>,
    global_names: HashSet<String>,
}

impl<'a> IrGenerator<'a> {
    pub fn generate(
        sema: &'a SemaOutput,
        target_triple: &str,
        is_test_mode: bool,
        opt_level: u8,
    ) -> String {
        let (os, arch) = iyal_ast::ast::resolve_target_os_arch(target_triple);
        let mut gen = Self {
            sema,
            target_triple: target_triple.to_string(),
            target_os: os.to_string(),
            target_arch: arch.to_string(),
            is_test_mode,
            opt_level,
            header: String::new(),
            body: String::new(),
            string_pool: HashMap::new(),
            next_str_id: 0,
            fn_prefix: String::new(),
            current_scope_tag: String::new(),
            current_ret_ty: IyalType::Void,
            allocas: Vec::new(),
            fn_ir: String::new(),
            reg_counter: 0,
            lbl_counter: 0,
            block_terminated: false,
            locals: Vec::new(),
            cleanups: Vec::new(),
            loops: Vec::new(),
            declared_externs: HashSet::new(),
            global_names: HashSet::new(),
        };
        gen.emit_all();
        format!("{}\n{}", gen.header, gen.body)
    }

    fn fresh_reg(&mut self) -> String {
        let id = self.reg_counter;
        self.reg_counter += 1;
        format!("%r{}", id)
    }

    fn fresh_lbl(&mut self, base: &str) -> String {
        let id = self.lbl_counter;
        self.lbl_counter += 1;
        format!("{}_{}", base, id)
    }

    fn emit_line(&mut self, s: &str) {
        if !self.block_terminated {
            self.fn_ir.push_str("  ");
            self.fn_ir.push_str(s);
            self.fn_ir.push('\n');
        }
    }

    fn emit_term(&mut self, s: &str) {
        if !self.block_terminated {
            self.fn_ir.push_str("  ");
            self.fn_ir.push_str(s);
            self.fn_ir.push('\n');
            self.block_terminated = true;
        }
    }

    fn start_block(&mut self, lbl: &str) {
        self.fn_ir.push_str(lbl);
        self.fn_ir.push_str(":\n");
        self.block_terminated = false;
    }

    fn alloc_entry(&mut self, llvm_ty: &str, align: u32) -> String {
        let reg = self.fresh_reg();
        let align_str = if align > 0 { format!(", align {}", align) } else { String::new() };
        self.allocas.push(format!("  {} = alloca {}{}\n", reg, llvm_ty, align_str));
        reg
    }

    fn intern_bytes(&mut self, bytes: &[u8]) -> (String, usize) {
        if let Some(existing) = self.string_pool.get(bytes) {
            return existing.clone();
        }
        let id = self.next_str_id;
        self.next_str_id += 1;
        let name = format!("@.str.{}", id);
        let len = bytes.len() + 1;
        self.string_pool.insert(bytes.to_vec(), (name.clone(), len));
        let escaped = escape_llvm_bytes(bytes);
        self.header.push_str(&format!(
            "{} = private unnamed_addr constant [{} x i8] c\"{}\\00\", align 1\n",
            name, len, escaped
        ));
        (name, len)
    }

    fn intern_cstr(&mut self, s: &str) -> String {
        self.intern_bytes(s.as_bytes()).0
    }

    fn llvm_type(&self, ty: &IyalType) -> String {
        match ty {
            IyalType::Void => "void".into(),
            IyalType::Bool => "i1".into(),
            IyalType::Char | IyalType::I8 | IyalType::U8 => "i8".into(),
            IyalType::I16 | IyalType::U16 => "i16".into(),
            IyalType::I32 | IyalType::U32 => "i32".into(),
            IyalType::I64 | IyalType::U64 | IyalType::Isize | IyalType::Usize => "i64".into(),
            IyalType::F32 => "float".into(),
            IyalType::F64 => "double".into(),
            IyalType::String => "%iyal.sorgal".into(),
            IyalType::Pointer(_) | IyalType::Null | IyalType::Function { .. } | IyalType::Interface(_) | IyalType::Unknown => "ptr".into(),
            IyalType::Slice(_) => "%iyal.slice".into(),
            IyalType::Array { elem, size } => format!("[{} x {}]", size, self.llvm_type(elem)),
            IyalType::Tuple(elems) => {
                if elems.is_empty() {
                    "{}".into()
                } else {
                    let parts: Vec<String> = elems.iter().map(|e| self.llvm_type(e)).collect();
                    format!("{{ {} }}", parts.join(", "))
                }
            }
            IyalType::Struct { .. } => {
                let k = ty.canonical_struct_key().unwrap_or_default();
                format!("%struct.{}", sanitize_ident(&k))
            }
            IyalType::Class { .. } => {
                let k = ty.canonical_class_key().unwrap_or_default();
                format!("%class.{}", sanitize_ident(&k))
            }
            IyalType::Enum { .. } => {
                let k = ty.canonical_enum_key().unwrap_or_default();
                if let Some(ei) = self.sema.enums.get(&k) {
                    if ei.is_tagged_union {
                        return format!("%enum.{}", sanitize_ident(&k));
                    }
                }
                "i64".into()
            }
            IyalType::V4f32 => "<4 x float>".into(),
            IyalType::V4f64 => "<4 x double>".into(),
            IyalType::V4i32 => "<4 x i32>".into(),
            IyalType::GenericParam(_) => "i64".into(),
        }
    }

    fn type_size_align(&self, ty: &IyalType) -> (u64, u64) {
        match ty {
            IyalType::Void => (0, 1),
            IyalType::Bool | IyalType::Char | IyalType::I8 | IyalType::U8 => (1, 1),
            IyalType::I16 | IyalType::U16 => (2, 2),
            IyalType::I32 | IyalType::U32 | IyalType::F32 => (4, 4),
            IyalType::I64 | IyalType::U64 | IyalType::Isize | IyalType::Usize | IyalType::F64
            | IyalType::Pointer(_) | IyalType::Null | IyalType::Function { .. } | IyalType::Interface(_) => (8, 8),
            IyalType::String | IyalType::Slice(_) => (16, 8),
            IyalType::V4f32 | IyalType::V4i32 => (16, 16),
            IyalType::V4f64 => (32, 32),
            IyalType::Array { elem, size } => {
                let (es, ea) = self.type_size_align(elem);
                (es * size, ea)
            }
            IyalType::Tuple(elems) => {
                let mut off = 0u64;
                let mut max_a = 1u64;
                for e in elems {
                    let (sz, al) = self.type_size_align(e);
                    max_a = max_a.max(al);
                    off = align_up(off, al) + sz;
                }
                (align_up(off, max_a), max_a)
            }
            IyalType::Struct { .. } => {
                let k = ty.canonical_struct_key().unwrap_or_default();
                if let Some(si) = self.sema.structs.get(&k) {
                    struct_layout(si, self)
                } else {
                    (8, 8)
                }
            }
            IyalType::Class { .. } => {
                let k = ty.canonical_class_key().unwrap_or_default();
                if let Some(ci) = self.sema.classes.get(&k) {
                    let mut off = 0u64;
                    let mut max_a = 1u64;
                    for f in &ci.fields {
                        let (sz, al) = self.type_size_align(&f.field_type);
                        if !ci.is_packed {
                            off = align_up(off, al);
                        }
                        max_a = max_a.max(al);
                        off += sz;
                    }
                    let align = if ci.alignment > 0 { ci.alignment as u64 } else { max_a };
                    (align_up(off.max(1), align), align)
                } else {
                    (8, 8)
                }
            }
            IyalType::Enum { .. } => {
                let k = ty.canonical_enum_key().unwrap_or_default();
                if let Some(ei) = self.sema.enums.get(&k) {
                    if ei.is_tagged_union {
                        let mut max_p = 1u64;
                        for v in &ei.variants {
                            if let Some(pt) = &v.payload_type {
                                max_p = max_p.max(self.type_size_align(pt).0);
                            }
                        }
                        return (align_up(8 + max_p, 8), 8);
                    }
                }
                (8, 8)
            }
            _ => (8, 8),
        }
    }

    fn emit_all(&mut self) {
        if !self.target_triple.is_empty() {
            self.header.push_str(&format!("target triple = \"{}\"\n", self.target_triple));
        }
        self.header.push_str("%iyal.sorgal = type { ptr, i64 }\n");
        self.header.push_str("%iyal.slice = type { ptr, i64 }\n");

        // Global asm blocks
        for (code, is_intel) in &self.sema.global_asms {
            if *is_intel {
                self.header.push_str("module asm \".intel_syntax noprefix\"\n");
            }
            let esc = code.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', "\\0A");
            self.header.push_str(&format!("module asm \"{}\"\n", esc));
            if *is_intel {
                self.header.push_str("module asm \".att_syntax prefix\"\n");
            }
        }

        // Struct type declarations
        let mut s_keys: Vec<_> = self.sema.structs.keys().cloned().collect();
        s_keys.sort();
        for k in s_keys {
            if let Some(si) = self.sema.structs.get(&k) {
                let ftypes: Vec<String> = si.fields.iter().map(|f| self.llvm_type(&f.field_type)).collect();
                let inner = if ftypes.is_empty() { "i8".into() } else { ftypes.join(", ") };
                if si.is_packed {
                    self.header.push_str(&format!("%struct.{} = type <{{ {} }}>\n", sanitize_ident(&k), inner));
                } else {
                    self.header.push_str(&format!("%struct.{} = type {{ {} }}\n", sanitize_ident(&k), inner));
                }
            }
        }

        // Class type declarations
        let mut c_keys: Vec<_> = self.sema.classes.keys().cloned().collect();
        c_keys.sort();
        for k in c_keys {
            if let Some(ci) = self.sema.classes.get(&k) {
                let ftypes: Vec<String> = ci.fields.iter().map(|f| self.llvm_type(&f.field_type)).collect();
                let inner = if ftypes.is_empty() { "i8".into() } else { ftypes.join(", ") };
                if ci.is_packed {
                    self.header.push_str(&format!("%class.{} = type <{{ {} }}>\n", sanitize_ident(&k), inner));
                } else {
                    self.header.push_str(&format!("%class.{} = type {{ {} }}\n", sanitize_ident(&k), inner));
                }
            }
        }

        // Tagged enum type declarations
        let mut e_keys: Vec<_> = self.sema.enums.keys().cloned().collect();
        e_keys.sort();
        for k in e_keys {
            if let Some(ei) = self.sema.enums.get(&k) {
                if ei.is_tagged_union {
                    let mut max_p = 1u64;
                    for v in &ei.variants {
                        if let Some(pt) = &v.payload_type {
                            max_p = max_p.max(self.type_size_align(pt).0);
                        }
                    }
                    self.header.push_str(&format!(
                        "%enum.{} = type {{ i64, [{} x i8] }}\n",
                        sanitize_ident(&k),
                        max_p
                    ));
                }
            }
        }

        // C libc & runtime declarations
        self.emit_runtime_helpers();

        // Extern user declarations
        let mut ext_keys: Vec<_> = self.sema.funcs.keys().cloned().collect();
        ext_keys.sort();
        for k in ext_keys {
            if let Some(sig) = self.sema.funcs.get(&k) {
                if sig.is_extern {
                    let link = if sig.link_name.is_empty() { &sig.name } else { &sig.link_name };
                    if self.declared_externs.insert(link.to_string()) {
                        if let IyalType::Function { params, return_type } = &sig.func_type {
                            let rt = self.llvm_type(return_type);
                            let mut pts: Vec<String> = params.iter().map(|p| self.llvm_type(p)).collect();
                            if sig.is_variadic {
                                pts.push("...".into());
                            }
                            self.header.push_str(&format!(
                                "declare {} @{}({})\n",
                                rt,
                                link,
                                pts.join(", ")
                            ));
                        }
                    }
                }
            }
        }

        // Global variables
        for v in &self.sema.global_decls {
            let (ty, is_const, cv) = self
                .sema
                .globals
                .get(&v.name)
                .cloned()
                .unwrap_or((IyalType::I64, v.is_const, None));
            let llt = self.llvm_type(&ty);
            let kw = if is_const { "constant" } else { "global" };
            let init_val = match cv {
                Some(iyal_sema::ConstValue::Int(i)) if ty.is_integer() => format!("{}", i),
                Some(iyal_sema::ConstValue::Float(f)) if ty.is_float() => format!("{:.17e}", f),
                Some(iyal_sema::ConstValue::Bool(b)) => format!("{}", if b { 1 } else { 0 }),
                _ => "zeroinitializer".to_string(),
            };
            self.header.push_str(&format!("@g_{} = {} {} {}\n", sanitize_ident(&v.name), kw, llt, init_val));
            self.global_names.insert(v.name.clone());
        }

        // Non-constant global init function
        self.emit_global_init_fn();

        // Emit all concrete functions
        let mut fkeys: Vec<_> = self.sema.func_decls.keys().cloned().collect();
        fkeys.sort();
        for k in fkeys {
            if let Some(decl) = self.sema.func_decls.get(&k) {
                if decl.type_params.is_empty() {
                    if let Some(sig) = self.sema.funcs.get(&k) {
                        if let IyalType::Function { params, return_type } = &sig.func_type {
                            let param_pairs: Vec<(String, IyalType)> = decl
                                .params
                                .iter()
                                .zip(params.iter())
                                .map(|(p, t)| (p.name.clone(), t.clone()))
                                .collect();
                            let llvm_name = if decl.is_export_c || k == "thodakkam" {
                                k.clone()
                            } else {
                                sanitize_ident(&k)
                            };
                            self.emit_function_body(
                                &k,
                                &llvm_name,
                                &param_pairs,
                                return_type,
                                &decl.body,
                                decl.is_inline,
                                decl.is_noinline,
                                decl.is_naked,
                                None,
                            );
                        }
                    }
                }
            }
        }

        // Emit class constructors, destructors, and methods
        let mut cdecl_keys: Vec<_> = self.sema.class_decls.keys().cloned().collect();
        cdecl_keys.sort();
        for ck in cdecl_keys {
            if let Some(cd) = self.sema.class_decls.get(&ck) {
                if !cd.type_params.is_empty() {
                    continue;
                }
                let class_ty = IyalType::Class {
                    name: ck.split("__").next().unwrap_or(&ck).to_string(),
                    type_args: self.sema.classes.get(&ck).map(|c| c.type_args.clone()).unwrap_or_default(),
                };
                for (ci, ctor) in cd.constructors.iter().enumerate() {
                    let scope_tag = format!("{}::__ctor_{}", ck, ci);
                    let llvm_name = format!("{}__ctor_{}", sanitize_ident(&ck), ci);
                    let mut params = vec![("suya".to_string(), IyalType::Pointer(Box::new(class_ty.clone())))];
                    for p in &ctor.params {
                        let pt = self.sema.var_types.get(&(scope_tag.clone(), p.loc.offset, p.loc.length)).cloned().unwrap_or(IyalType::I64);
                        params.push((p.name.clone(), pt));
                    }
                    self.emit_function_body(&scope_tag, &llvm_name, &params, &IyalType::Void, &ctor.body, false, false, false, Some((&ck, &class_ty)));
                }
                if cd.has_destructor {
                    if let Some(dtor) = &cd.destructor {
                        let scope_tag = format!("{}::__dtor", ck);
                        let llvm_name = format!("{}__azhi", sanitize_ident(&ck));
                        let params = vec![("suya".to_string(), IyalType::Pointer(Box::new(class_ty.clone())))];
                        self.emit_function_body(&scope_tag, &llvm_name, &params, &IyalType::Void, dtor, false, false, false, None);
                    }
                }
                for m in &cd.methods {
                    let scope_tag = format!("{}::{}", ck, m.name);
                    let llvm_name = format!("{}__{}", sanitize_ident(&ck), sanitize_ident(&m.name));
                    let msig = self.sema.classes.get(&ck).and_then(|ci| ci.methods.iter().find(|mm| mm.name == m.name));
                    let (ptypes, ret) = if let Some(s) = msig {
                        if let IyalType::Function { params, return_type } = &s.func_type {
                            (params.clone(), (**return_type).clone())
                        } else {
                            (Vec::new(), IyalType::Void)
                        }
                    } else {
                        (Vec::new(), IyalType::Void)
                    };
                    let mut params = vec![("suya".to_string(), IyalType::Pointer(Box::new(class_ty.clone())))];
                    for (p, t) in m.params.iter().zip(ptypes.iter()) {
                        params.push((p.name.clone(), t.clone()));
                    }
                    self.emit_function_body(&scope_tag, &llvm_name, &params, &ret, &m.body, m.is_inline, m.is_noinline, m.is_naked, None);
                }
            }
        }

        // Emit extension block methods (`virivu`)
        let mut ek_keys: Vec<_> = self.sema.ext_method_decls.keys().cloned().collect();
        ek_keys.sort();
        for ek in ek_keys {
            if let Some((recv_ty, m)) = self.sema.ext_method_decls.get(&ek) {
                if !m.type_params.is_empty() {
                    continue;
                }
                let sig = self.sema.funcs.get(&ek);
                let (ptypes, ret) = sig
                    .and_then(|s| match &s.func_type {
                        IyalType::Function { params, return_type } => Some((params.clone(), (**return_type).clone())),
                        _ => None,
                    })
                    .unwrap_or_else(|| (Vec::new(), IyalType::Void));
                let mut params = vec![("suya".to_string(), IyalType::Pointer(Box::new(recv_ty.clone())))];
                for (i, p) in m.params.iter().enumerate() {
                    let pt = ptypes.get(i + 1).cloned().unwrap_or(IyalType::I64);
                    params.push((p.name.clone(), pt));
                }
                let llvm_name = sanitize_ident(&ek);
                self.emit_function_body(&ek, &llvm_name, &params, &ret, &m.body, m.is_inline, m.is_noinline, m.is_naked, None);
            }
        }

        // Emit lambdas
        for lam in &self.sema.lambda_list {
            let mut params = Vec::new();
            if !lam.captures.is_empty() {
                params.push(("__env".to_string(), IyalType::Pointer(Box::new(IyalType::U8))));
            }
            params.extend(lam.params.clone());
            self.emit_lambda(lam, &params);
        }

        // Emit test functions and test runner OR standard main()
        if self.is_test_mode {
            self.emit_test_runner();
        } else if self.sema.func_decls.contains_key("thodakkam") {
            self.emit_c_main();
        }
    }

    fn emit_runtime_helpers(&mut self) {
        let decls = [
            "declare i32 @printf(ptr, ...)",
            "declare i32 @puts(ptr)",
            "declare i32 @snprintf(ptr, i64, ptr, ...)",
            "declare i64 @strlen(ptr)",
            "declare i32 @memcmp(ptr, ptr, i64)",
            "declare ptr @malloc(i64)",
            "declare void @free(ptr)",
            "declare void @abort()",
            "declare void @exit(i32)",
            "declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)",
            "declare void @llvm.memcpy.p0.i64(ptr, ptr, i64, i1)",
            "declare i64 @llvm.ctlz.i64(i64, i1)",
            "declare i64 @llvm.cttz.i64(i64, i1)",
            "declare i64 @llvm.ctpop.i64(i64)",
            "declare i32 @llvm.bswap.i32(i32)",
            "declare i64 @llvm.bswap.i64(i64)",
        ];
        for d in decls {
            self.header.push_str(d);
            self.header.push('\n');
        }
        // Track these names so Extern decls in stdlib won't duplicate them
        for n in ["printf", "puts", "snprintf", "strlen", "memcmp", "malloc", "free", "abort", "exit"] {
            self.declared_externs.insert(n.to_string());
        }

        self.intern_cstr("%lld");
        self.intern_cstr("%g");
        self.intern_cstr("aam");
        self.intern_cstr("illai");
        self.intern_cstr("%s");
        self.intern_cstr("%s\n");
        self.intern_cstr("%c");
        self.intern_cstr("");

        // Inline sorgal helper functions in IR
        self.body.push_str(r#"
define private %iyal.sorgal @__iyal_sorgal_from_cstr(ptr %p) {
entry:
  %isnull = icmp eq ptr %p, null
  br i1 %isnull, label %null_case, label %ok_case
null_case:
  %empty = insertvalue %iyal.sorgal { ptr @.str.7, i64 0 }, i64 0, 1
  ret %iyal.sorgal %empty
ok_case:
  %len = call i64 @strlen(ptr %p)
  %s0 = insertvalue %iyal.sorgal undef, ptr %p, 0
  %s1 = insertvalue %iyal.sorgal %s0, i64 %len, 1
  ret %iyal.sorgal %s1
}

define private %iyal.sorgal @__iyal_sorgal_concat(%iyal.sorgal %a, %iyal.sorgal %b) {
entry:
  %pa = extractvalue %iyal.sorgal %a, 0
  %la = extractvalue %iyal.sorgal %a, 1
  %pb = extractvalue %iyal.sorgal %b, 0
  %lb = extractvalue %iyal.sorgal %b, 1
  %tot = add i64 %la, %lb
  %alloc_sz = add i64 %tot, 1
  %buf = call ptr @malloc(i64 %alloc_sz)
  call void @llvm.memcpy.p0.i64(ptr %buf, ptr %pa, i64 %la, i1 false)
  %dst2 = getelementptr i8, ptr %buf, i64 %la
  call void @llvm.memcpy.p0.i64(ptr %dst2, ptr %pb, i64 %lb, i1 false)
  %endp = getelementptr i8, ptr %buf, i64 %tot
  store i8 0, ptr %endp
  %r0 = insertvalue %iyal.sorgal undef, ptr %buf, 0
  %r1 = insertvalue %iyal.sorgal %r0, i64 %tot, 1
  ret %iyal.sorgal %r1
}

define private i1 @__iyal_sorgal_eq(%iyal.sorgal %a, %iyal.sorgal %b) {
entry:
  %la = extractvalue %iyal.sorgal %a, 1
  %lb = extractvalue %iyal.sorgal %b, 1
  %same_len = icmp eq i64 %la, %lb
  br i1 %same_len, label %check_bytes, label %ret_false
check_bytes:
  %is_zero = icmp eq i64 %la, 0
  br i1 %is_zero, label %ret_true, label %cmp_mem
cmp_mem:
  %pa = extractvalue %iyal.sorgal %a, 0
  %pb = extractvalue %iyal.sorgal %b, 0
  %c = call i32 @memcmp(ptr %pa, ptr %pb, i64 %la)
  %eq = icmp eq i32 %c, 0
  ret i1 %eq
ret_true:
  ret i1 true
ret_false:
  ret i1 false
}

define private %iyal.sorgal @__iyal_i64_to_sorgal(i64 %v) {
entry:
  %buf = call ptr @malloc(i64 32)
  %n = call i32 (ptr, i64, ptr, ...) @snprintf(ptr %buf, i64 32, ptr @.str.0, i64 %v)
  %clamp = icmp sgt i32 %n, 31
  %n1 = select i1 %clamp, i32 31, i32 %n
  %neg = icmp slt i32 %n1, 0
  %n2 = select i1 %neg, i32 0, i32 %n1
  %len64 = sext i32 %n2 to i64
  %r0 = insertvalue %iyal.sorgal undef, ptr %buf, 0
  %r1 = insertvalue %iyal.sorgal %r0, i64 %len64, 1
  ret %iyal.sorgal %r1
}

define private %iyal.sorgal @__iyal_f64_to_sorgal(double %v) {
entry:
  %buf = call ptr @malloc(i64 48)
  %n = call i32 (ptr, i64, ptr, ...) @snprintf(ptr %buf, i64 48, ptr @.str.1, double %v)
  %clamp = icmp sgt i32 %n, 47
  %n1 = select i1 %clamp, i32 47, i32 %n
  %neg = icmp slt i32 %n1, 0
  %n2 = select i1 %neg, i32 0, i32 %n1
  %len64 = sext i32 %n2 to i64
  %r0 = insertvalue %iyal.sorgal undef, ptr %buf, 0
  %r1 = insertvalue %iyal.sorgal %r0, i64 %len64, 1
  ret %iyal.sorgal %r1
}

define private %iyal.sorgal @__iyal_bool_to_sorgal(i1 %b) {
entry:
  br i1 %b, label %t, label %f
t:
  ret %iyal.sorgal { ptr @.str.2, i64 3 }
f:
  ret %iyal.sorgal { ptr @.str.3, i64 5 }
}

define private %iyal.sorgal @__iyal_char_to_sorgal(i8 %c) {
entry:
  %buf = call ptr @malloc(i64 2)
  store i8 %c, ptr %buf
  %p1 = getelementptr i8, ptr %buf, i64 1
  store i8 0, ptr %p1
  %r0 = insertvalue %iyal.sorgal undef, ptr %buf, 0
  %r1 = insertvalue %iyal.sorgal %r0, i64 1, 1
  ret %iyal.sorgal %r1
}
"#);
    }

    fn emit_global_init_fn(&mut self) {
        self.reset_fn_state("__global__", &IyalType::Void);
        self.fn_ir.push_str("define internal void @__iyal_init_globals() {\nentry:\n");
        self.locals.push(HashMap::new());
        let body_start = self.fn_ir.len();
        for v in self.sema.global_decls.clone() {
            let (ty, is_const, cv) = self
                .sema
                .globals
                .get(&v.name)
                .cloned()
                .unwrap_or((IyalType::I64, v.is_const, None));
            if is_const && cv.is_some() {
                continue;
            }
            let (val, vty) = self.gen_expr(&v.initializer);
            let coerced = self.coerce(&val, &vty, &ty);
            let llt = self.llvm_type(&ty);
            self.emit_line(&format!("store {} {}, ptr @g_{}", llt, coerced, sanitize_ident(&v.name)));
        }
        self.emit_term("ret void");
        let after_allocas = self.fn_ir.split_off(body_start);
        for a in &self.allocas {
            self.fn_ir.push_str(a);
        }
        self.fn_ir.push_str(&after_allocas);
        self.fn_ir.push_str("}\n\n");
        self.body.push_str(&self.fn_ir);
    }

    fn reset_fn_state(&mut self, scope_tag: &str, ret_ty: &IyalType) {
        self.current_scope_tag = scope_tag.to_string();
        self.current_ret_ty = ret_ty.clone();
        self.fn_prefix = sanitize_ident(scope_tag);
        self.allocas.clear();
        self.fn_ir.clear();
        self.reg_counter = 0;
        self.lbl_counter = 0;
        self.block_terminated = false;
        self.locals.clear();
        self.cleanups.clear();
        self.loops.clear();
    }

    #[allow(clippy::too_many_arguments)]
    fn emit_function_body(
        &mut self,
        scope_tag: &str,
        llvm_name: &str,
        params: &[(String, IyalType)],
        ret_ty: &IyalType,
        body: &BlockStmt,
        is_inline: bool,
        is_noinline: bool,
        is_naked: bool,
        ctor_class: Option<(&str, &IyalType)>,
    ) {
        self.reset_fn_state(scope_tag, ret_ty);
        let rt_str = self.llvm_type(ret_ty);
        let p_sigs: Vec<String> = params
            .iter()
            .enumerate()
            .map(|(i, (_, t))| format!("{} %arg_{}", self.llvm_type(t), i))
            .collect();

        let mut attrs = String::new();
        if is_naked {
            attrs.push_str(" naked");
        } else if is_noinline {
            attrs.push_str(" noinline");
        } else if is_inline || self.opt_level == 0 && is_inline {
            attrs.push_str(" alwaysinline");
        }

        self.fn_ir.push_str(&format!(
            "define {} @{}({}){} {{\nentry:\n",
            rt_str,
            llvm_name,
            p_sigs.join(", "),
            attrs
        ));
        let body_start = self.fn_ir.len();
        self.locals.push(HashMap::new());
        self.cleanups.push(CleanupScope { items: Vec::new() });

        for (i, (pname, pty)) in params.iter().enumerate() {
            let llt = self.llvm_type(pty);
            let slot = self.alloc_entry(&llt, 0);
            self.emit_line(&format!("store {} %arg_{}, ptr {}", llt, i, slot));
            self.locals.last_mut().unwrap().insert(
                pname.clone(),
                LocalSlot { ptr_reg: slot, ty: pty.clone(), llvm_ty: llt },
            );
        }

        // Default-initialize fields in constructors
        if let Some((ck, class_ty)) = ctor_class {
            if let Some(ci) = self.sema.classes.get(ck).cloned() {
                if let Some(suya_slot) = self.lookup_local("suya").cloned() {
                    let suya_ptr = self.fresh_reg();
                    self.emit_line(&format!("{} = load ptr, ptr {}", suya_ptr, suya_slot.ptr_reg));
                    let c_llt = self.llvm_type(class_ty);
                    for (fi, f) in ci.fields.iter().enumerate() {
                        if let Some(def) = &f.default_expr {
                            let (dv, dty) = self.gen_expr(def);
                            let dc = self.coerce(&dv, &dty, &f.field_type);
                            let fptr = self.fresh_reg();
                            self.emit_line(&format!(
                                "{} = getelementptr {}, ptr {}, i32 0, i32 {}",
                                fptr, c_llt, suya_ptr, fi
                            ));
                            self.emit_line(&format!(
                                "store {} {}, ptr {}",
                                self.llvm_type(&f.field_type),
                                dc,
                                fptr
                            ));
                        }
                    }
                }
            }
        }

        let tail = self.gen_block(body);

        if !self.block_terminated {
            self.emit_cleanup_from(0, false);
            if ret_ty.is_void() {
                self.emit_term("ret void");
            } else if let Some((tv, tty)) = tail {
                let c = self.coerce(&tv, &tty, ret_ty);
                self.emit_term(&format!("ret {} {}", rt_str, c));
            } else if scope_tag == "thodakkam" {
                self.emit_term(&format!("ret {} 0", rt_str));
            } else {
                self.emit_term(&format!("ret {} zeroinitializer", rt_str));
            }
        }

        let after_allocas = self.fn_ir.split_off(body_start);
        for a in &self.allocas {
            self.fn_ir.push_str(a);
        }
        self.fn_ir.push_str(&after_allocas);
        self.fn_ir.push_str("}\n\n");
        self.body.push_str(&self.fn_ir);
    }

    fn emit_lambda(&mut self, lam: &LambdaLowering, params: &[(String, IyalType)]) {
        let mut modified = lam.body.clone();
        if !lam.captures.is_empty() {
            // Unpack captures from %__env inside entry after params
            let env_ty = format!(
                "{{ {} }}",
                lam.captures.iter().map(|(_, t)| self.llvm_type(t)).collect::<Vec<_>>().join(", ")
            );
            self.reset_fn_state(&lam.fn_name, &lam.return_type);
            let rt_str = self.llvm_type(&lam.return_type);
            let p_sigs: Vec<String> = params
                .iter()
                .enumerate()
                .map(|(i, (_, t))| format!("{} %arg_{}", self.llvm_type(t), i))
                .collect();
            self.fn_ir.push_str(&format!(
                "define {} @{}({}) {{\nentry:\n",
                rt_str,
                sanitize_ident(&lam.fn_name),
                p_sigs.join(", ")
            ));
            let body_start = self.fn_ir.len();
            self.locals.push(HashMap::new());
            self.cleanups.push(CleanupScope { items: Vec::new() });

            for (i, (pname, pty)) in params.iter().enumerate() {
                let llt = self.llvm_type(pty);
                let slot = self.alloc_entry(&llt, 0);
                self.emit_line(&format!("store {} %arg_{}, ptr {}", llt, i, slot));
                self.locals.last_mut().unwrap().insert(
                    pname.clone(),
                    LocalSlot { ptr_reg: slot, ty: pty.clone(), llvm_ty: llt },
                );
            }
            for (ci, (cname, cty)) in lam.captures.iter().enumerate() {
                let gep = self.fresh_reg();
                self.emit_line(&format!("{} = getelementptr {}, ptr %arg_0, i32 0, i32 {}", gep, env_ty, ci));
                let llt = self.llvm_type(cty);
                let val = self.fresh_reg();
                self.emit_line(&format!("{} = load {}, ptr {}", val, llt, gep));
                let slot = self.alloc_entry(&llt, 0);
                self.emit_line(&format!("store {} {}, ptr {}", llt, val, slot));
                self.locals.last_mut().unwrap().insert(
                    cname.clone(),
                    LocalSlot { ptr_reg: slot, ty: cty.clone(), llvm_ty: llt },
                );
            }

            let tail = self.gen_block(&modified);
            if !self.block_terminated {
                self.emit_cleanup_from(0, false);
                if lam.return_type.is_void() {
                    self.emit_term("ret void");
                } else if let Some((tv, tty)) = tail {
                    let c = self.coerce(&tv, &tty, &lam.return_type);
                    self.emit_term(&format!("ret {} {}", rt_str, c));
                } else {
                    self.emit_term(&format!("ret {} zeroinitializer", rt_str));
                }
            }
            let after_allocas = self.fn_ir.split_off(body_start);
            for a in &self.allocas {
                self.fn_ir.push_str(a);
            }
            self.fn_ir.push_str(&after_allocas);
            self.fn_ir.push_str("}\n\n");
            self.body.push_str(&self.fn_ir);
            return;
        }
        let _ = &mut modified;
        self.emit_function_body(
            &lam.fn_name,
            &sanitize_ident(&lam.fn_name),
            params,
            &lam.return_type,
            &lam.body,
            false,
            false,
            false,
            None,
        );
    }

    fn emit_test_runner(&mut self) {
        for (idx, (_name, body)) in self.sema.tests.clone().iter().enumerate() {
            let fn_name = format!("__iyal_test_{}", idx);
            let scope_tag = format!("__test_{}", idx);
            self.emit_function_body(&scope_tag, &fn_name, &[], &IyalType::Void, body, false, false, false, None);
        }

        let mut test_msgs = Vec::new();
        for (name, _) in &self.sema.tests {
            let msg = format!("TEST PASS: {}\n", name);
            test_msgs.push(self.intern_cstr(&msg));
        }

        self.body.push_str("define i32 @main() {\nentry:\n  call void @__iyal_init_globals()\n");
        for (idx, str_sym) in test_msgs.iter().enumerate() {
            self.body.push_str(&format!("  call void @__iyal_test_{}()\n", idx));
            self.body.push_str(&format!(
                "  %m{} = call i32 (ptr, ...) @printf(ptr {})\n",
                idx, str_sym
            ));
        }
        self.body.push_str("  ret i32 0\n}\n\n");
    }

    fn emit_c_main(&mut self) {
        let th_decl = self.sema.func_decls.get("thodakkam");
        let takes_args = th_decl.map(|d| !d.params.is_empty()).unwrap_or(false);
        let th_ret = self
            .sema
            .funcs
            .get("thodakkam")
            .and_then(|s| match &s.func_type {
                IyalType::Function { return_type, .. } => Some((**return_type).clone()),
                _ => None,
            })
            .unwrap_or(IyalType::I64);
        let rt_str = self.llvm_type(&th_ret);

        self.body.push_str("define i32 @main(i32 %argc, ptr %argv) {\nentry:\n  call void @__iyal_init_globals()\n");
        if !takes_args {
            if th_ret.is_void() {
                self.body.push_str("  call void @thodakkam()\n  ret i32 0\n");
            } else {
                self.body.push_str(&format!("  %rc = call {} @thodakkam()\n", rt_str));
                if th_ret == IyalType::I32 {
                    self.body.push_str("  ret i32 %rc\n");
                } else {
                    self.body.push_str(&format!("  %rc32 = trunc {} %rc to i32\n  ret i32 %rc32\n", rt_str));
                }
            }
        } else {
            self.body.push_str(r#"  %argc64 = sext i32 %argc to i64
  %buf_bytes = mul i64 %argc64, 16
  %arr = call ptr @malloc(i64 %buf_bytes)
  br label %loop_cond
loop_cond:
  %i = phi i64 [ 0, %entry ], [ %next_i, %loop_body ]
  %cmp = icmp slt i64 %i, %argc64
  br i1 %cmp, label %loop_body, label %loop_done
loop_body:
  %ap = getelementptr ptr, ptr %argv, i64 %i
  %cstr = load ptr, ptr %ap
  %s = call %iyal.sorgal @__iyal_sorgal_from_cstr(ptr %cstr)
  %dp = getelementptr %iyal.sorgal, ptr %arr, i64 %i
  store %iyal.sorgal %s, ptr %dp
  %next_i = add i64 %i, 1
  br label %loop_cond
loop_done:
  %sl0 = insertvalue %iyal.slice undef, ptr %arr, 0
  %sl1 = insertvalue %iyal.slice %sl0, i64 %argc64, 1
"#);
            if th_ret.is_void() {
                self.body.push_str("  call void @thodakkam(%iyal.slice %sl1)\n  call void @free(ptr %arr)\n  ret i32 0\n");
            } else {
                self.body.push_str(&format!("  %rc = call {} @thodakkam(%iyal.slice %sl1)\n  call void @free(ptr %arr)\n", rt_str));
                if th_ret == IyalType::I32 {
                    self.body.push_str("  ret i32 %rc\n");
                } else {
                    self.body.push_str(&format!("  %rc32 = trunc {} %rc to i32\n  ret i32 %rc32\n", rt_str));
                }
            }
        }
        self.body.push_str("}\n\n");
    }

    fn lookup_local(&self, name: &str) -> Option<&LocalSlot> {
        for sc in self.locals.iter().rev() {
            if let Some(s) = sc.get(name) {
                return Some(s);
            }
        }
        None
    }

    fn emit_cleanup_from(&mut self, target_depth: usize, include_err_only: bool) {
        let len = self.cleanups.len();
        for d in (target_depth..len).rev() {
            let items = self.cleanups[d].items.clone();
            for item in items.iter().rev() {
                if self.block_terminated {
                    break;
                }
                match item {
                    CleanupAction::ClassDtor { obj_ptr, dtor_fn } => {
                        self.emit_line(&format!("call void @{}(ptr {})", dtor_fn, obj_ptr));
                    }
                    CleanupAction::DeferStmt { stmt, on_error_only } => {
                        if !*on_error_only || include_err_only {
                            self.gen_stmt(stmt);
                        }
                    }
                }
            }
        }
    }

    fn gen_block(&mut self, block: &BlockStmt) -> Option<(String, IyalType)> {
        self.locals.push(HashMap::new());
        let depth = self.cleanups.len();
        self.cleanups.push(CleanupScope { items: Vec::new() });
        for s in &block.statements {
            if self.block_terminated {
                break;
            }
            self.gen_stmt(s);
        }
        let tail = if !self.block_terminated {
            block.tail_expr.as_ref().map(|e| self.gen_expr(e))
        } else {
            None
        };
        if !self.block_terminated {
            self.emit_cleanup_from(depth, false);
        }
        self.cleanups.pop();
        self.locals.pop();
        tail
    }

    fn gen_stmt(&mut self, stmt: &Stmt) {
        if self.block_terminated {
            return;
        }
        match stmt {
            Stmt::Block(b) => {
                self.gen_block(b);
            }
            Stmt::VarDecl(v) => {
                let ty = self
                    .sema
                    .var_types
                    .get(&(self.current_scope_tag.clone(), v.loc.offset, v.loc.length))
                    .cloned()
                    .unwrap_or(IyalType::I64);
                let llt = self.llvm_type(&ty);
                let align = if ty.is_class_or_struct_aligned(self.sema) > 0 {
                    ty.is_class_or_struct_aligned(self.sema)
                } else {
                    0
                };
                let slot = self.alloc_entry(&llt, align);
                let (iv, ity) = self.gen_expr(&v.initializer);
                let coerced = self.coerce(&iv, &ity, &ty);
                if !ty.is_void() {
                    self.emit_line(&format!("store {} {}, ptr {}", llt, coerced, slot));
                }
                self.locals.last_mut().unwrap().insert(
                    v.name.clone(),
                    LocalSlot { ptr_reg: slot.clone(), ty: ty.clone(), llvm_ty: llt },
                );
                if let Some(ck) = ty.canonical_class_key() {
                    if let Some(ci) = self.sema.classes.get(&ck) {
                        if ci.has_destructor {
                            self.cleanups.last_mut().unwrap().items.push(CleanupAction::ClassDtor {
                                obj_ptr: slot,
                                dtor_fn: format!("{}__azhi", sanitize_ident(&ck)),
                            });
                        }
                    }
                }
            }
            Stmt::DestructureDecl { is_tuple, bindings, initializer, .. } => {
                let (val, ity) = self.gen_expr(initializer);
                let illt = self.llvm_type(&ity);
                let tmp = self.alloc_entry(&illt, 0);
                self.emit_line(&format!("store {} {}, ptr {}", illt, val, tmp));
                for (i, b) in bindings.iter().enumerate() {
                    let fty = self
                        .sema
                        .var_types
                        .get(&(self.current_scope_tag.clone(), b.loc.offset, b.loc.length))
                        .cloned()
                        .unwrap_or(IyalType::I64);
                    let fllt = self.llvm_type(&fty);
                    let fidx = if *is_tuple {
                        i
                    } else if let Some(sk) = ity.canonical_struct_key() {
                        self.sema.structs.get(&sk).and_then(|s| s.field_index(&b.field_name)).unwrap_or(i)
                    } else {
                        i
                    };
                    let gep = self.fresh_reg();
                    self.emit_line(&format!("{} = getelementptr {}, ptr {}, i32 0, i32 {}", gep, illt, tmp, fidx));
                    let loaded = self.fresh_reg();
                    self.emit_line(&format!("{} = load {}, ptr {}", loaded, fllt, gep));
                    let slot = self.alloc_entry(&fllt, 0);
                    self.emit_line(&format!("store {} {}, ptr {}", fllt, loaded, slot));
                    self.locals.last_mut().unwrap().insert(
                        b.local_name.clone(),
                        LocalSlot { ptr_reg: slot, ty: fty, llvm_ty: fllt },
                    );
                }
            }
            Stmt::Assign { target, value, op, .. } => {
                let (lptr, lty) = self.gen_lvalue(target);
                let (rv, rty) = self.gen_expr(value);
                let final_val = if *op == TokenKind::Eq {
                    self.coerce(&rv, &rty, &lty)
                } else {
                    let lllt = self.llvm_type(&lty);
                    let cur = self.fresh_reg();
                    self.emit_line(&format!("{} = load {}, ptr {}", cur, lllt, lptr));
                    let bin_op = compound_to_binary(*op);
                    let res = self.gen_binary_val(bin_op, &cur, &lty, &rv, &rty);
                    self.coerce(&res, &lty, &lty)
                };
                if !lty.is_void() {
                    let lllt = self.llvm_type(&lty);
                    self.emit_line(&format!("store {} {}, ptr {}", lllt, final_val, lptr));
                }
            }
            Stmt::Expr(_, e) => {
                let _ = self.gen_expr(e);
            }
            Stmt::Defer { action, on_error_only, .. } => {
                self.cleanups.last_mut().unwrap().items.push(CleanupAction::DeferStmt {
                    stmt: (*action.clone()),
                    on_error_only: *on_error_only,
                });
            }
            Stmt::LetElse { pattern, scrutinee, else_block, .. } => {
                let (sv, sty) = self.gen_expr(scrutinee);
                let ok_lbl = self.fresh_lbl("let_ok");
                let else_lbl = self.fresh_lbl("let_else");
                let cond = self.match_and_bind_pattern(pattern, &sv, &sty);
                self.emit_term(&format!("br i1 {}, label %{}, label %{}", cond, ok_lbl, else_lbl));
                self.start_block(&else_lbl);
                if let Some(eb) = else_block {
                    self.gen_block(eb);
                }
                if !self.block_terminated {
                    self.emit_term("unreachable");
                }
                self.start_block(&ok_lbl);
            }
            Stmt::If(if_s) => {
                let _ = self.gen_if_stmt(if_s, None);
            }
            Stmt::While { label, condition, let_pattern, body, .. } => {
                let cond_lbl = self.fresh_lbl("while_cond");
                let body_lbl = self.fresh_lbl("while_body");
                let exit_lbl = self.fresh_lbl("while_exit");
                self.emit_term(&format!("br label %{}", cond_lbl));
                self.start_block(&cond_lbl);
                let (cv, cty) = self.gen_expr(condition);
                self.locals.push(HashMap::new());
                let cond_i1 = if let Some(pat) = let_pattern {
                    self.match_and_bind_pattern(pat, &cv, &cty)
                } else {
                    self.to_i1(&cv, &cty)
                };
                self.emit_term(&format!("br i1 {}, label %{}, label %{}", cond_i1, body_lbl, exit_lbl));
                self.loops.push(LoopTargets {
                    label: label.clone(),
                    break_lbl: exit_lbl.clone(),
                    continue_lbl: cond_lbl.clone(),
                    scope_depth: self.cleanups.len(),
                });
                self.start_block(&body_lbl);
                self.gen_block(body);
                if !self.block_terminated {
                    self.emit_term(&format!("br label %{}", cond_lbl));
                }
                self.loops.pop();
                self.locals.pop();
                self.start_block(&exit_lbl);
            }
            Stmt::DoWhile { label, body, condition, .. } => {
                let body_lbl = self.fresh_lbl("dowhile_body");
                let cond_lbl = self.fresh_lbl("dowhile_cond");
                let exit_lbl = self.fresh_lbl("dowhile_exit");
                self.emit_term(&format!("br label %{}", body_lbl));
                self.loops.push(LoopTargets {
                    label: label.clone(),
                    break_lbl: exit_lbl.clone(),
                    continue_lbl: cond_lbl.clone(),
                    scope_depth: self.cleanups.len(),
                });
                self.start_block(&body_lbl);
                self.gen_block(body);
                if !self.block_terminated {
                    self.emit_term(&format!("br label %{}", cond_lbl));
                }
                self.loops.pop();
                self.start_block(&cond_lbl);
                let (cv, cty) = self.gen_expr(condition);
                let cond_i1 = self.to_i1(&cv, &cty);
                self.emit_term(&format!("br i1 {}, label %{}, label %{}", cond_i1, body_lbl, exit_lbl));
                self.start_block(&exit_lbl);
            }
            Stmt::For { label, init, condition, step, body, .. } => {
                self.locals.push(HashMap::new());
                let depth = self.cleanups.len();
                self.cleanups.push(CleanupScope { items: Vec::new() });
                if let Some(i) = init {
                    self.gen_stmt(i);
                }
                let cond_lbl = self.fresh_lbl("for_cond");
                let body_lbl = self.fresh_lbl("for_body");
                let step_lbl = self.fresh_lbl("for_step");
                let exit_lbl = self.fresh_lbl("for_exit");
                self.emit_term(&format!("br label %{}", cond_lbl));
                self.start_block(&cond_lbl);
                if let Some(c) = condition {
                    let (cv, cty) = self.gen_expr(c);
                    let ci1 = self.to_i1(&cv, &cty);
                    self.emit_term(&format!("br i1 {}, label %{}, label %{}", ci1, body_lbl, exit_lbl));
                } else {
                    self.emit_term(&format!("br label %{}", body_lbl));
                }
                self.loops.push(LoopTargets {
                    label: label.clone(),
                    break_lbl: exit_lbl.clone(),
                    continue_lbl: step_lbl.clone(),
                    scope_depth: self.cleanups.len(),
                });
                self.start_block(&body_lbl);
                self.gen_block(body);
                if !self.block_terminated {
                    self.emit_term(&format!("br label %{}", step_lbl));
                }
                self.start_block(&step_lbl);
                if let Some(st) = step {
                    self.gen_stmt(st);
                }
                if !self.block_terminated {
                    self.emit_term(&format!("br label %{}", cond_lbl));
                }
                self.loops.pop();
                self.start_block(&exit_lbl);
                self.emit_cleanup_from(depth, false);
                self.cleanups.pop();
                self.locals.pop();
            }
            Stmt::Foreach { label, var_name, var_names, var_locs, collection, range_end, range_inclusive, body, loc, .. } => {
                self.gen_foreach(label, var_name, var_names, var_locs, collection, range_end.as_ref(), *range_inclusive, body, loc);
            }
            Stmt::Match(m) => {
                let _ = self.gen_match_stmt(m, None);
            }
            Stmt::Return { value, .. } => {
                let ret_val = value.as_ref().map(|v| {
                    let (rv, rty) = self.gen_expr(v);
                    self.coerce(&rv, &rty, &self.current_ret_ty.clone())
                });
                self.emit_cleanup_from(0, false);
                if self.current_ret_ty.is_void() {
                    self.emit_term("ret void");
                } else {
                    let rllt = self.llvm_type(&self.current_ret_ty);
                    let rv = ret_val.unwrap_or_else(|| "zeroinitializer".to_string());
                    self.emit_term(&format!("ret {} {}", rllt, rv));
                }
            }
            Stmt::Break { label, .. } => {
                if let Some(lt) = self.find_loop(label).cloned() {
                    self.emit_cleanup_from(lt.scope_depth, false);
                    self.emit_term(&format!("br label %{}", lt.break_lbl));
                }
            }
            Stmt::Continue { label, .. } => {
                if let Some(lt) = self.find_loop(label).cloned() {
                    self.emit_cleanup_from(lt.scope_depth, false);
                    self.emit_term(&format!("br label %{}", lt.continue_lbl));
                }
            }
            _ => {}
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn gen_foreach(
        &mut self,
        label: &str,
        var_name: &str,
        var_names: &[String],
        _var_locs: &[iyal_ast::token::SourceLocation],
        collection: &Expr,
        range_end: Option<&Expr>,
        range_inclusive: bool,
        body: &BlockStmt,
        _loc: &iyal_ast::token::SourceLocation,
    ) {
        self.locals.push(HashMap::new());
        let idx_slot = self.alloc_entry("i64", 0);

        if let Some(re) = range_end {
            let (sv, sty) = self.gen_expr(collection);
            let (ev, ety) = self.gen_expr(re);
            let sc = self.coerce(&sv, &sty, &IyalType::I64);
            let ec = self.coerce(&ev, &ety, &IyalType::I64);
            self.emit_line(&format!("store i64 {}, ptr {}", sc, idx_slot));

            let cond_lbl = self.fresh_lbl("fe_cond");
            let body_lbl = self.fresh_lbl("fe_body");
            let step_lbl = self.fresh_lbl("fe_step");
            let exit_lbl = self.fresh_lbl("fe_exit");
            self.emit_term(&format!("br label %{}", cond_lbl));

            self.start_block(&cond_lbl);
            let cur = self.fresh_reg();
            self.emit_line(&format!("{} = load i64, ptr {}", cur, idx_slot));
            let cmp_op = if range_inclusive { "sle" } else { "slt" };
            let cond = self.fresh_reg();
            self.emit_line(&format!("{} = icmp {} i64 {}, {}", cond, cmp_op, cur, ec));
            self.emit_term(&format!("br i1 {}, label %{}, label %{}", cond, body_lbl, exit_lbl));

            self.start_block(&body_lbl);
            let vslot = self.alloc_entry("i64", 0);
            self.emit_line(&format!("store i64 {}, ptr {}", cur, vslot));
            self.locals.last_mut().unwrap().insert(
                var_name.to_string(),
                LocalSlot { ptr_reg: vslot, ty: IyalType::I64, llvm_ty: "i64".into() },
            );
            self.loops.push(LoopTargets {
                label: label.to_string(),
                break_lbl: exit_lbl.clone(),
                continue_lbl: step_lbl.clone(),
                scope_depth: self.cleanups.len(),
            });
            self.gen_block(body);
            self.loops.pop();
            if !self.block_terminated {
                self.emit_term(&format!("br label %{}", step_lbl));
            }
            self.start_block(&step_lbl);
            let cur2 = self.fresh_reg();
            self.emit_line(&format!("{} = load i64, ptr {}", cur2, idx_slot));
            let next = self.fresh_reg();
            self.emit_line(&format!("{} = add i64 {}, 1", next, cur2));
            self.emit_line(&format!("store i64 {}, ptr {}", next, idx_slot));
            self.emit_term(&format!("br label %{}", cond_lbl));
            self.start_block(&exit_lbl);
            self.locals.pop();
            return;
        }

        // Collection iteration (Array, Slice, String)
        let (cv, cty) = self.gen_expr(collection);
        let (data_ptr, len_val, elem_ty) = match &cty {
            IyalType::Array { elem, size } => {
                let cllt = self.llvm_type(&cty);
                let arr_slot = self.alloc_entry(&cllt, 0);
                self.emit_line(&format!("store {} {}, ptr {}", cllt, cv, arr_slot));
                (arr_slot, format!("{}", size), (**elem).clone())
            }
            IyalType::Slice(elem) => {
                let dp = self.fresh_reg();
                self.emit_line(&format!("{} = extractvalue %iyal.slice {}, 0", dp, cv));
                let lv = self.fresh_reg();
                self.emit_line(&format!("{} = extractvalue %iyal.slice {}, 1", lv, cv));
                (dp, lv, (**elem).clone())
            }
            IyalType::String => {
                let dp = self.fresh_reg();
                self.emit_line(&format!("{} = extractvalue %iyal.sorgal {}, 0", dp, cv));
                let lv = self.fresh_reg();
                self.emit_line(&format!("{} = extractvalue %iyal.sorgal {}, 1", lv, cv));
                (dp, lv, IyalType::Char)
            }
            _ => ("null".into(), "0".into(), IyalType::I64),
        };
        let ellt = self.llvm_type(&elem_ty);
        self.emit_line(&format!("store i64 0, ptr {}", idx_slot));
        let cond_lbl = self.fresh_lbl("fe_cond");
        let body_lbl = self.fresh_lbl("fe_body");
        let step_lbl = self.fresh_lbl("fe_step");
        let exit_lbl = self.fresh_lbl("fe_exit");
        self.emit_term(&format!("br label %{}", cond_lbl));

        self.start_block(&cond_lbl);
        let cur = self.fresh_reg();
        self.emit_line(&format!("{} = load i64, ptr {}", cur, idx_slot));
        let cond = self.fresh_reg();
        self.emit_line(&format!("{} = icmp slt i64 {}, {}", cond, cur, len_val));
        self.emit_term(&format!("br i1 {}, label %{}, label %{}", cond, body_lbl, exit_lbl));

        self.start_block(&body_lbl);
        let ep = self.fresh_reg();
        self.emit_line(&format!("{} = getelementptr {}, ptr {}, i64 {}", ep, ellt, data_ptr, cur));
        let ev = self.fresh_reg();
        self.emit_line(&format!("{} = load {}, ptr {}", ev, ellt, ep));

        if var_names.len() > 1 {
            let islot = self.alloc_entry("i64", 0);
            self.emit_line(&format!("store i64 {}, ptr {}", cur, islot));
            self.locals.last_mut().unwrap().insert(
                var_names[0].clone(),
                LocalSlot { ptr_reg: islot, ty: IyalType::I64, llvm_ty: "i64".into() },
            );
            let vslot = self.alloc_entry(&ellt, 0);
            self.emit_line(&format!("store {} {}, ptr {}", ellt, ev, vslot));
            self.locals.last_mut().unwrap().insert(
                var_names[1].clone(),
                LocalSlot { ptr_reg: vslot, ty: elem_ty, llvm_ty: ellt },
            );
        } else {
            let vslot = self.alloc_entry(&ellt, 0);
            self.emit_line(&format!("store {} {}, ptr {}", ellt, ev, vslot));
            self.locals.last_mut().unwrap().insert(
                var_name.to_string(),
                LocalSlot { ptr_reg: vslot, ty: elem_ty, llvm_ty: ellt },
            );
        }

        self.loops.push(LoopTargets {
            label: label.to_string(),
            break_lbl: exit_lbl.clone(),
            continue_lbl: step_lbl.clone(),
            scope_depth: self.cleanups.len(),
        });
        self.gen_block(body);
        self.loops.pop();
        if !self.block_terminated {
            self.emit_term(&format!("br label %{}", step_lbl));
        }

        self.start_block(&step_lbl);
        let cur2 = self.fresh_reg();
        self.emit_line(&format!("{} = load i64, ptr {}", cur2, idx_slot));
        let next = self.fresh_reg();
        self.emit_line(&format!("{} = add i64 {}, 1", next, cur2));
        self.emit_line(&format!("store i64 {}, ptr {}", next, idx_slot));
        self.emit_term(&format!("br label %{}", cond_lbl));
        self.start_block(&exit_lbl);
        self.locals.pop();
    }

    fn find_loop(&self, label: &str) -> Option<&LoopTargets> {
        if label.is_empty() {
            return self.loops.last();
        }
        self.loops.iter().rev().find(|l| l.label == label)
    }

    fn gen_if_stmt(&mut self, if_s: &IfStmt, result_ty: Option<&IyalType>) -> Option<String> {
        let res_slot = result_ty.and_then(|rt| {
            if rt.is_void() { None } else { Some((self.alloc_entry(&self.llvm_type(rt), 0), rt.clone())) }
        });
        let merge_lbl = self.fresh_lbl("if_merge");

        let mut branches = vec![&if_s.if_branch];
        branches.extend(if_s.else_if_branches.iter());

        for br in branches {
            let (cv, cty) = self.gen_expr(&br.condition);
            self.locals.push(HashMap::new());
            let cond_i1 = if let Some(pat) = &br.let_pattern {
                self.match_and_bind_pattern(pat, &cv, &cty)
            } else {
                self.to_i1(&cv, &cty)
            };
            let then_lbl = self.fresh_lbl("if_then");
            let next_lbl = self.fresh_lbl("if_next");
            self.emit_term(&format!("br i1 {}, label %{}, label %{}", cond_i1, then_lbl, next_lbl));
            self.start_block(&then_lbl);
            let tail = self.gen_block(&br.body);
            if !self.block_terminated {
                if let (Some((slot, rt)), Some((tv, tty))) = (&res_slot, tail) {
                    let c = self.coerce(&tv, &tty, rt);
                    self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(rt), c, slot));
                }
                self.emit_term(&format!("br label %{}", merge_lbl));
            }
            self.locals.pop();
            self.start_block(&next_lbl);
        }

        if let Some(eb) = &if_s.else_branch {
            let tail = self.gen_block(eb);
            if !self.block_terminated {
                if let (Some((slot, rt)), Some((tv, tty))) = (&res_slot, tail) {
                    let c = self.coerce(&tv, &tty, rt);
                    self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(rt), c, slot));
                }
                self.emit_term(&format!("br label %{}", merge_lbl));
            }
        } else if !self.block_terminated {
            self.emit_term(&format!("br label %{}", merge_lbl));
        }

        self.start_block(&merge_lbl);
        res_slot.map(|(slot, rt)| {
            let out = self.fresh_reg();
            self.emit_line(&format!("{} = load {}, ptr {}", out, self.llvm_type(&rt), slot));
            out
        })
    }

    fn gen_match_stmt(&mut self, m: &MatchStmt, result_ty: Option<&IyalType>) -> Option<String> {
        let (sv, sty) = self.gen_expr(&m.scrutinee);
        let res_slot = result_ty.and_then(|rt| {
            if rt.is_void() { None } else { Some((self.alloc_entry(&self.llvm_type(rt), 0), rt.clone())) }
        });
        let merge_lbl = self.fresh_lbl("match_merge");

        for arm in &m.arms {
            self.locals.push(HashMap::new());
            let mut matched = if let Some(re) = &arm.range_end {
                let (pv1, pt1) = self.gen_expr(&arm.pattern);
                let (pv2, pt2) = self.gen_expr(re);
                let sc = self.coerce(&sv, &sty, &IyalType::I64);
                let l = self.coerce(&pv1, &pt1, &IyalType::I64);
                let h = self.coerce(&pv2, &pt2, &IyalType::I64);
                let c1 = self.fresh_reg();
                self.emit_line(&format!("{} = icmp sge i64 {}, {}", c1, sc, l));
                let c2 = self.fresh_reg();
                let op = if arm.range_inclusive { "sle" } else { "slt" };
                self.emit_line(&format!("{} = icmp {} i64 {}, {}", c2, op, sc, h));
                let c = self.fresh_reg();
                self.emit_line(&format!("{} = and i1 {}, {}", c, c1, c2));
                c
            } else {
                self.match_and_bind_pattern(&arm.pattern, &sv, &sty)
            };

            for ep in &arm.extra_patterns {
                let m2 = self.match_and_bind_pattern(ep, &sv, &sty);
                let comb = self.fresh_reg();
                self.emit_line(&format!("{} = or i1 {}, {}", comb, matched, m2));
                matched = comb;
            }

            if !arm.binding_name.is_empty() && arm.binding_name != "_" {
                let llt = self.llvm_type(&sty);
                let slot = self.alloc_entry(&llt, 0);
                self.emit_line(&format!("store {} {}, ptr {}", llt, sv, slot));
                self.locals.last_mut().unwrap().insert(
                    arm.binding_name.clone(),
                    LocalSlot { ptr_reg: slot, ty: sty.clone(), llvm_ty: llt },
                );
            }

            if let Some(g) = &arm.guard {
                let guard_chk = self.fresh_lbl("match_guard");
                let next_arm = self.fresh_lbl("match_next_g");
                let arm_lbl = self.fresh_lbl("match_arm");
                self.emit_term(&format!("br i1 {}, label %{}, label %{}", matched, guard_chk, next_arm));
                self.start_block(&guard_chk);
                let (gv, gty) = self.gen_expr(g);
                let gi1 = self.to_i1(&gv, &gty);
                self.emit_term(&format!("br i1 {}, label %{}, label %{}", gi1, arm_lbl, next_arm));
                self.start_block(&arm_lbl);
                let tail = self.gen_block(&arm.body);
                if !self.block_terminated {
                    if let (Some((slot, rt)), Some((tv, tty))) = (&res_slot, tail) {
                        let c = self.coerce(&tv, &tty, rt);
                        self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(rt), c, slot));
                    }
                    self.emit_term(&format!("br label %{}", merge_lbl));
                }
                self.locals.pop();
                self.start_block(&next_arm);
                continue;
            }

            let arm_lbl = self.fresh_lbl("match_arm");
            let next_lbl = self.fresh_lbl("match_next");
            self.emit_term(&format!("br i1 {}, label %{}, label %{}", matched, arm_lbl, next_lbl));
            self.start_block(&arm_lbl);
            let tail = self.gen_block(&arm.body);
            if !self.block_terminated {
                if let (Some((slot, rt)), Some((tv, tty))) = (&res_slot, tail) {
                    let c = self.coerce(&tv, &tty, rt);
                    self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(rt), c, slot));
                }
                self.emit_term(&format!("br label %{}", merge_lbl));
            }
            self.locals.pop();
            self.start_block(&next_lbl);
        }

        if let Some(def) = &m.default_arm {
            let tail = self.gen_block(def);
            if !self.block_terminated {
                if let (Some((slot, rt)), Some((tv, tty))) = (&res_slot, tail) {
                    let c = self.coerce(&tv, &tty, rt);
                    self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(rt), c, slot));
                }
                self.emit_term(&format!("br label %{}", merge_lbl));
            }
        } else if !self.block_terminated {
            self.emit_term(&format!("br label %{}", merge_lbl));
        }

        self.start_block(&merge_lbl);
        res_slot.map(|(slot, rt)| {
            let out = self.fresh_reg();
            self.emit_line(&format!("{} = load {}, ptr {}", out, self.llvm_type(&rt), slot));
            out
        })
    }

    fn match_and_bind_pattern(&mut self, pat: &Expr, sv: &str, sty: &IyalType) -> String {
        match pat {
            Expr::Ident { name, .. } => {
                if name == "_" {
                    return "true".into();
                }
                let llt = self.llvm_type(sty);
                let slot = self.alloc_entry(&llt, 0);
                self.emit_line(&format!("store {} {}, ptr {}", llt, sv, slot));
                self.locals.last_mut().unwrap().insert(
                    name.clone(),
                    LocalSlot { ptr_reg: slot, ty: sty.clone(), llvm_ty: llt },
                );
                "true".into()
            }
            Expr::Call { callee, args, .. } => {
                // Variant pattern e.g. Some(x) / Mudivu.Ok(v)
                let vname = match &**callee {
                    Expr::Ident { name, .. } => name.clone(),
                    Expr::Member { member, .. } => member.clone(),
                    _ => String::new(),
                };
                if let Some(ek) = sty.canonical_enum_key() {
                    if let Some(ei) = self.sema.enums.get(&ek) {
                        if let Some((vidx, rv)) = ei.variant(&vname) {
                            let tag_val = if ei.is_tagged_union { vidx as i64 } else { rv.value };
                            let s_tag = if ei.is_tagged_union {
                                let r = self.fresh_reg();
                                self.emit_line(&format!("{} = extractvalue %enum.{} {}, 0", r, sanitize_ident(&ek), sv));
                                r
                            } else {
                                sv.to_string()
                            };
                            let tag_eq = self.fresh_reg();
                            self.emit_line(&format!("{} = icmp eq i64 {}, {}", tag_eq, s_tag, tag_val));
                            if ei.is_tagged_union && !args.is_empty() {
                                if let Some(pt) = &rv.payload_type {
                                    let eltt = format!("%enum.{}", sanitize_ident(&ek));
                                    let tmp = self.alloc_entry(&eltt, 0);
                                    self.emit_line(&format!("store {} {}, ptr {}", eltt, sv, tmp));
                                    let pbuf = self.fresh_reg();
                                    self.emit_line(&format!("{} = getelementptr {}, ptr {}, i32 0, i32 1", pbuf, eltt, tmp));
                                    let plt = self.llvm_type(pt);
                                    let pval = self.fresh_reg();
                                    self.emit_line(&format!("{} = load {}, ptr {}", pval, plt, pbuf));
                                    if args.len() == 1 {
                                        let sub = self.match_and_bind_pattern(&args[0], &pval, pt);
                                        let comb = self.fresh_reg();
                                        self.emit_line(&format!("{} = and i1 {}, {}", comb, tag_eq, sub));
                                        return comb;
                                    }
                                }
                            }
                            return tag_eq;
                        }
                    }
                }
                "false".into()
            }
            _ => {
                let (pv, pty) = self.gen_expr(pat);
                self.gen_binary_val(TokenKind::EqEq, sv, sty, &pv, &pty)
            }
        }
    }

    fn gen_lvalue(&mut self, expr: &Expr) -> (String, IyalType) {
        match expr {
            Expr::This { .. } => {
                if let Some(slot) = self.lookup_local("suya") {
                    return (slot.ptr_reg.clone(), slot.ty.clone());
                }
                ("null".into(), IyalType::Pointer(Box::new(IyalType::Void)))
            }
            Expr::Ident { name, .. } => {
                if let Some(slot) = self.lookup_local(name) {
                    return (slot.ptr_reg.clone(), slot.ty.clone());
                }
                if let Some((gty, _, _)) = self.sema.globals.get(name) {
                    return (format!("@g_{}", sanitize_ident(name)), gty.clone());
                }
                ("null".into(), IyalType::I64)
            }
            Expr::Unary { op: TokenKind::Star, operand, .. } => {
                let (pv, pty) = self.gen_expr(operand);
                let inner = pty.pointee().cloned().unwrap_or(IyalType::I64);
                (pv, inner)
            }
            Expr::Member { object, member, .. } => {
                let (mut obj_ptr, mut obj_ty) = self.gen_lvalue(object);
                if let IyalType::Pointer(p) = &obj_ty {
                    let loaded = self.fresh_reg();
                    self.emit_line(&format!("{} = load ptr, ptr {}", loaded, obj_ptr));
                    obj_ptr = loaded;
                    obj_ty = (**p).clone();
                }
                if let Some(sk) = obj_ty.canonical_struct_key() {
                    if let Some(si) = self.sema.structs.get(&sk) {
                        if let Some(fi) = si.field_index(member) {
                            let fty = si.fields[fi].field_type.clone();
                            let gp = self.fresh_reg();
                            self.emit_line(&format!(
                                "{} = getelementptr %struct.{}, ptr {}, i32 0, i32 {}",
                                gp, sanitize_ident(&sk), obj_ptr, fi
                            ));
                            return (gp, fty);
                        }
                    }
                }
                if let Some(ck) = obj_ty.canonical_class_key() {
                    if let Some(ci) = self.sema.classes.get(&ck) {
                        if let Some(fi) = ci.field_index(member) {
                            let fty = ci.fields[fi].field_type.clone();
                            let gp = self.fresh_reg();
                            self.emit_line(&format!(
                                "{} = getelementptr %class.{}, ptr {}, i32 0, i32 {}",
                                gp, sanitize_ident(&ck), obj_ptr, fi
                            ));
                            return (gp, fty);
                        }
                    }
                }
                (obj_ptr, IyalType::I64)
            }
            Expr::Index { array, index, .. } => {
                let (iv, ity) = self.gen_expr(index);
                let idx = self.coerce(&iv, &ity, &IyalType::I64);
                let (aptr, aty) = self.gen_lvalue(array);
                match &aty {
                    IyalType::Array { elem, .. } => {
                        let all_t = self.llvm_type(&aty);
                        let gp = self.fresh_reg();
                        self.emit_line(&format!("{} = getelementptr {}, ptr {}, i64 0, i64 {}", gp, all_t, aptr, idx));
                        (gp, (**elem).clone())
                    }
                    IyalType::Slice(elem) => {
                        let sl = self.fresh_reg();
                        self.emit_line(&format!("{} = load %iyal.slice, ptr {}", sl, aptr));
                        let dp = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.slice {}, 0", dp, sl));
                        let ellt = self.llvm_type(elem);
                        let gp = self.fresh_reg();
                        self.emit_line(&format!("{} = getelementptr {}, ptr {}, i64 {}", gp, ellt, dp, idx));
                        (gp, (**elem).clone())
                    }
                    IyalType::Pointer(elem) => {
                        let dp = self.fresh_reg();
                        self.emit_line(&format!("{} = load ptr, ptr {}", dp, aptr));
                        let ellt = self.llvm_type(elem);
                        let gp = self.fresh_reg();
                        self.emit_line(&format!("{} = getelementptr {}, ptr {}, i64 {}", gp, ellt, dp, idx));
                        (gp, (**elem).clone())
                    }
                    _ => (aptr, IyalType::I64),
                }
            }
            _ => {
                let (v, ty) = self.gen_expr(expr);
                let slot = self.alloc_entry(&self.llvm_type(&ty), 0);
                self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(&ty), v, slot));
                (slot, ty)
            }
        }
    }

    fn expr_type(&self, expr: &Expr) -> IyalType {
        let t = self.sema.get_expr_type(&self.current_scope_tag, expr);
        if t.is_unknown() { IyalType::I64 } else { t }
    }

    fn gen_expr(&mut self, expr: &Expr) -> (String, IyalType) {
        let expected_ty = self.sema.get_expr_type(&self.current_scope_tag, expr);
        match expr {
            Expr::IntLit { value, .. } => {
                let ty = if expected_ty.is_numeric() { expected_ty } else { IyalType::I64 };
                (format!("{}", *value as i64), ty)
            }
            Expr::FloatLit { value, .. } => {
                let ty = if expected_ty.is_float() { expected_ty } else { IyalType::F64 };
                (format_llvm_float(*value), ty)
            }
            Expr::CharLit { value, .. } => (format!("{}", *value as u8), IyalType::Char),
            Expr::BoolLit { value, .. } => ((if *value { "true" } else { "false" }).into(), IyalType::Bool),
            Expr::NullLit { .. } => ("null".into(), IyalType::Pointer(Box::new(IyalType::Void))),
            Expr::StringLit { value, .. } => {
                let sym = self.intern_cstr(value);
                (format!("{{ ptr {}, i64 {} }}", sym, value.len()), IyalType::String)
            }
            Expr::InterpString { literals, exprs, .. } => {
                let mut acc = {
                    let first = literals.first().map(|s| s.as_str()).unwrap_or("");
                    let sym = self.intern_cstr(first);
                    format!("{{ ptr {}, i64 {} }}", sym, first.len())
                };
                for (i, e) in exprs.iter().enumerate() {
                    let (ev, ety) = self.gen_expr(e);
                    let part = self.value_to_sorgal(&ev, &ety);
                    let cat = self.fresh_reg();
                    self.emit_line(&format!(
                        "{} = call %iyal.sorgal @__iyal_sorgal_concat(%iyal.sorgal {}, %iyal.sorgal {})",
                        cat, acc, part
                    ));
                    acc = cat;
                    if let Some(lit) = literals.get(i + 1) {
                        if !lit.is_empty() {
                            let sym = self.intern_cstr(lit);
                            let lval = format!("{{ ptr {}, i64 {} }}", sym, lit.len());
                            let cat2 = self.fresh_reg();
                            self.emit_line(&format!(
                                "{} = call %iyal.sorgal @__iyal_sorgal_concat(%iyal.sorgal {}, %iyal.sorgal {})",
                                cat2, acc, lval
                            ));
                            acc = cat2;
                        }
                    }
                }
                (acc, IyalType::String)
            }
            Expr::This { .. } => {
                if let Some(slot) = self.lookup_local("suya").cloned() {
                    let ptr = self.fresh_reg();
                    self.emit_line(&format!("{} = load ptr, ptr {}", ptr, slot.ptr_reg));
                    return (ptr, slot.ty);
                }
                ("null".into(), expected_ty)
            }
            Expr::Ident { name, .. } => {
                if let Some(slot) = self.lookup_local(name).cloned() {
                    if let IyalType::Pointer(p) = &slot.ty {
                        if name == "suya" {
                            let r = self.fresh_reg();
                            self.emit_line(&format!("{} = load ptr, ptr {}", r, slot.ptr_reg));
                            return (r, slot.ty);
                        }
                        let _ = p;
                    }
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = load {}, ptr {}", r, slot.llvm_ty, slot.ptr_reg));
                    return (r, slot.ty);
                }
                if let Some((gty, _, _)) = self.sema.globals.get(name) {
                    let llt = self.llvm_type(gty);
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = load {}, ptr @g_{}", r, llt, sanitize_ident(name)));
                    return (r, gty.clone());
                }
                if self.sema.funcs.contains_key(name) {
                    return (format!("@{}", sanitize_ident(name)), expected_ty);
                }
                ("zeroinitializer".into(), expected_ty)
            }
            Expr::Unary { op, operand, .. } => match op {
                TokenKind::Amp => {
                    let (ptr, pty) = self.gen_lvalue(operand);
                    (ptr, IyalType::Pointer(Box::new(pty)))
                }
                TokenKind::Star => {
                    let (pv, pty) = self.gen_expr(operand);
                    let pointee = pty.pointee().cloned().unwrap_or(expected_ty);
                    let llt = self.llvm_type(&pointee);
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = load {}, ptr {}", r, llt, pv));
                    (r, pointee)
                }
                TokenKind::Minus => {
                    let (v, ty) = self.gen_expr(operand);
                    let r = self.fresh_reg();
                    let llt = self.llvm_type(&ty);
                    if ty.is_float() {
                        self.emit_line(&format!("{} = fneg {} {}", r, llt, v));
                    } else {
                        self.emit_line(&format!("{} = sub {} 0, {}", r, llt, v));
                    }
                    (r, ty)
                }
                TokenKind::Bang => {
                    let (v, ty) = self.gen_expr(operand);
                    let i1v = self.to_i1(&v, &ty);
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = xor i1 {}, true", r, i1v));
                    (r, IyalType::Bool)
                }
                TokenKind::Tilde => {
                    let (v, ty) = self.gen_expr(operand);
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = xor {} {}, -1", r, self.llvm_type(&ty), v));
                    (r, ty)
                }
                _ => self.gen_expr(operand),
            },
            Expr::Binary { op, lhs, rhs, .. } => {
                // Short-circuit && / ||
                if *op == TokenKind::AmpAmp || *op == TokenKind::PipePipe {
                    let (lv, lty) = self.gen_expr(lhs);
                    let l1 = self.to_i1(&lv, &lty);
                    let slot = self.alloc_entry("i1", 0);
                    let rhs_lbl = self.fresh_lbl("sc_rhs");
                    let short_lbl = self.fresh_lbl("sc_short");
                    let merge_lbl = self.fresh_lbl("sc_merge");
                    if *op == TokenKind::AmpAmp {
                        self.emit_term(&format!("br i1 {}, label %{}, label %{}", l1, rhs_lbl, short_lbl));
                        self.start_block(&short_lbl);
                        self.emit_line(&format!("store i1 false, ptr {}", slot));
                    } else {
                        self.emit_term(&format!("br i1 {}, label %{}, label %{}", l1, short_lbl, rhs_lbl));
                        self.start_block(&short_lbl);
                        self.emit_line(&format!("store i1 true, ptr {}", slot));
                    }
                    self.emit_term(&format!("br label %{}", merge_lbl));
                    self.start_block(&rhs_lbl);
                    let (rv, rty) = self.gen_expr(rhs);
                    let r1 = self.to_i1(&rv, &rty);
                    self.emit_line(&format!("store i1 {}, ptr {}", r1, slot));
                    self.emit_term(&format!("br label %{}", merge_lbl));
                    self.start_block(&merge_lbl);
                    let out = self.fresh_reg();
                    self.emit_line(&format!("{} = load i1, ptr {}", out, slot));
                    return (out, IyalType::Bool);
                }

                let (lv, lty) = self.gen_expr(lhs);
                let (rv, rty) = self.gen_expr(rhs);
                let val = self.gen_binary_val(*op, &lv, &lty, &rv, &rty);
                let res_ty = match op {
                    TokenKind::EqEq | TokenKind::BangEq | TokenKind::Lt | TokenKind::LtEq | TokenKind::Gt | TokenKind::GtEq => IyalType::Bool,
                    _ => if expected_ty.is_unknown() { lty } else { expected_ty },
                };
                (val, res_ty)
            }
            Expr::Cast { expr, .. } => {
                let (v, src_ty) = self.gen_expr(expr);
                let dst_ty = if expected_ty.is_unknown() { src_ty.clone() } else { expected_ty };
                let cv = self.coerce(&v, &src_ty, &dst_ty);
                (cv, dst_ty)
            }
            Expr::Call { loc, callee, args, .. } => self.gen_call(loc, callee, args, &expected_ty),
            Expr::Member { object, member, .. } => self.gen_member(object, member, &expected_ty),
            Expr::Index { array, index, .. } => {
                let (iv, ity) = self.gen_expr(index);
                let idx = self.coerce(&iv, &ity, &IyalType::I64);
                let (ptr, ty) = self.gen_lvalue(expr);
                let _ = (array, idx);
                let llt = self.llvm_type(&ty);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = load {}, ptr {}", r, llt, ptr));
                (r, ty)
            }
            Expr::Slice { target, start, end, .. } => {
                let (tv, tty) = self.gen_expr(target);
                let (base_ptr, orig_len, is_str, elem_ty) = match &tty {
                    IyalType::Array { elem, size } => {
                        let slot = self.alloc_entry(&self.llvm_type(&tty), 0);
                        self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(&tty), tv, slot));
                        (slot, format!("{}", size), false, (**elem).clone())
                    }
                    IyalType::Slice(elem) => {
                        let p = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.slice {}, 0", p, tv));
                        let l = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.slice {}, 1", l, tv));
                        (p, l, false, (**elem).clone())
                    }
                    IyalType::String => {
                        let p = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.sorgal {}, 0", p, tv));
                        let l = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.sorgal {}, 1", l, tv));
                        (p, l, true, IyalType::Char)
                    }
                    IyalType::Pointer(elem) => (tv, "0".into(), false, (**elem).clone()),
                    _ => (tv, "0".into(), false, IyalType::U8),
                };
                let s_idx = if let Some(s) = start {
                    let (sv, sty) = self.gen_expr(s);
                    self.coerce(&sv, &sty, &IyalType::I64)
                } else {
                    "0".into()
                };
                let e_idx = if let Some(e) = end {
                    let (ev, ety) = self.gen_expr(e);
                    self.coerce(&ev, &ety, &IyalType::I64)
                } else {
                    orig_len
                };
                let sub_len = self.fresh_reg();
                self.emit_line(&format!("{} = sub i64 {}, {}", sub_len, e_idx, s_idx));
                let gp = self.fresh_reg();
                self.emit_line(&format!("{} = getelementptr {}, ptr {}, i64 {}", gp, self.llvm_type(&elem_ty), base_ptr, s_idx));
                let sl_ty = if is_str { "%iyal.sorgal" } else { "%iyal.slice" };
                let r0 = self.fresh_reg();
                self.emit_line(&format!("{} = insertvalue {} undef, ptr {}, 0", r0, sl_ty, gp));
                let r1 = self.fresh_reg();
                self.emit_line(&format!("{} = insertvalue {} {}, i64 {}, 1", r1, sl_ty, r0, sub_len));
                (r1, if is_str { IyalType::String } else { IyalType::Slice(Box::new(elem_ty)) })
            }
            Expr::StructLit { type_name, type_args: _, fields, .. } => {
                let st_ty = if expected_ty.canonical_struct_key().is_some() {
                    expected_ty.clone()
                } else {
                    IyalType::Struct { name: type_name.clone(), type_args: Vec::new() }
                };
                let sk = st_ty.canonical_struct_key().unwrap_or_else(|| type_name.clone());
                let s_llt = self.llvm_type(&st_ty);
                let slot = self.alloc_entry(&s_llt, 0);
                self.emit_line(&format!("store {} zeroinitializer, ptr {}", s_llt, slot));
                if let Some(si) = self.sema.structs.get(&sk).cloned() {
                    for fi in fields {
                        if let Some(idx) = si.field_index(&fi.name) {
                            let fty = si.fields[idx].field_type.clone();
                            let (fv, fvt) = self.gen_expr(&fi.value);
                            let fc = self.coerce(&fv, &fvt, &fty);
                            let gep = self.fresh_reg();
                            self.emit_line(&format!("{} = getelementptr {}, ptr {}, i32 0, i32 {}", gep, s_llt, slot, idx));
                            self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(&fty), fc, gep));
                        }
                    }
                }
                let out = self.fresh_reg();
                self.emit_line(&format!("{} = load {}, ptr {}", out, s_llt, slot));
                (out, st_ty)
            }
            Expr::ArrayLit { elements, repeat_count, .. } => {
                let arr_ty = if matches!(expected_ty, IyalType::Array { .. }) {
                    expected_ty
                } else {
                    let elem = elements.first().map(|e| self.expr_type(e)).unwrap_or(IyalType::I64);
                    IyalType::Array { elem: Box::new(elem), size: elements.len() as u64 }
                };
                let llt = self.llvm_type(&arr_ty);
                let slot = self.alloc_entry(&llt, 0);
                if let (IyalType::Array { elem, size }, Some(_)) = (&arr_ty, repeat_count) {
                    if let Some(first) = elements.first() {
                        let (fv, fvt) = self.gen_expr(first);
                        let fc = self.coerce(&fv, &fvt, elem);
                        let ellt = self.llvm_type(elem);
                        for i in 0..*size {
                            let gep = self.fresh_reg();
                            self.emit_line(&format!("{} = getelementptr {}, ptr {}, i64 0, i64 {}", gep, llt, slot, i));
                            self.emit_line(&format!("store {} {}, ptr {}", ellt, fc, gep));
                        }
                    }
                } else if let IyalType::Array { elem, .. } = &arr_ty {
                    let ellt = self.llvm_type(elem);
                    for (i, e) in elements.iter().enumerate() {
                        let (ev, evt) = self.gen_expr(e);
                        let ec = self.coerce(&ev, &evt, elem);
                        let gep = self.fresh_reg();
                        self.emit_line(&format!("{} = getelementptr {}, ptr {}, i64 0, i64 {}", gep, llt, slot, i));
                        self.emit_line(&format!("store {} {}, ptr {}", ellt, ec, gep));
                    }
                }
                let out = self.fresh_reg();
                self.emit_line(&format!("{} = load {}, ptr {}", out, llt, slot));
                (out, arr_ty)
            }
            Expr::TupleLit { elements, .. } => {
                let mut ts = Vec::new();
                let mut vals = Vec::new();
                for e in elements {
                    let (v, t) = self.gen_expr(e);
                    ts.push(t);
                    vals.push(v);
                }
                let tup_ty = IyalType::Tuple(ts.clone());
                let llt = self.llvm_type(&tup_ty);
                let slot = self.alloc_entry(&llt, 0);
                for (i, (v, t)) in vals.iter().zip(ts.iter()).enumerate() {
                    let gp = self.fresh_reg();
                    self.emit_line(&format!("{} = getelementptr {}, ptr {}, i32 0, i32 {}", gp, llt, slot, i));
                    self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(t), v, gp));
                }
                let out = self.fresh_reg();
                self.emit_line(&format!("{} = load {}, ptr {}", out, llt, slot));
                (out, tup_ty)
            }
            Expr::SizeOf { target_type, .. } => {
                // Compute size using type from Sema if simple or resolver
                let ty = resolve_simple_type(target_type, self.sema);
                let (sz, _) = self.type_size_align(&ty);
                (format!("{}", sz), IyalType::Usize)
            }
            Expr::MacroCall { name, args, type_args, .. } => self.gen_macro_call(name, args, type_args, &expected_ty),
            Expr::Try { expr, .. } => {
                let (ev, ety) = self.gen_expr(expr);
                if let Some(ek) = ety.canonical_enum_key() {
                    if let Some(ei) = self.sema.enums.get(&ek).cloned() {
                        if let Some((ok_idx, ok_var)) = ei.variants.iter().enumerate().find(|(_, v)| v.name == "Ok" || v.name == "Some" || v.name == "Ulladhu") {
                            let tag = self.fresh_reg();
                            let ellt = format!("%enum.{}", sanitize_ident(&ek));
                            self.emit_line(&format!("{} = extractvalue {} {}, 0", tag, ellt, ev));
                            let is_ok = self.fresh_reg();
                            self.emit_line(&format!("{} = icmp eq i64 {}, {}", is_ok, tag, ok_idx));
                            let ok_lbl = self.fresh_lbl("try_ok");
                            let err_lbl = self.fresh_lbl("try_err");
                            self.emit_term(&format!("br i1 {}, label %{}, label %{}", is_ok, ok_lbl, err_lbl));

                            self.start_block(&err_lbl);
                            self.emit_cleanup_from(0, true);
                            let ret_llt = self.llvm_type(&self.current_ret_ty);
                            if self.current_ret_ty.is_void() {
                                self.emit_term("ret void");
                            } else {
                                let cv = self.coerce(&ev, &ety, &self.current_ret_ty.clone());
                                self.emit_term(&format!("ret {} {}", ret_llt, cv));
                            }

                            self.start_block(&ok_lbl);
                            if let Some(pt) = &ok_var.payload_type {
                                let tmp = self.alloc_entry(&ellt, 0);
                                self.emit_line(&format!("store {} {}, ptr {}", ellt, ev, tmp));
                                let gp = self.fresh_reg();
                                self.emit_line(&format!("{} = getelementptr {}, ptr {}, i32 0, i32 1", gp, ellt, tmp));
                                let plt = self.llvm_type(pt);
                                let pv = self.fresh_reg();
                                self.emit_line(&format!("{} = load {}, ptr {}", pv, plt, gp));
                                return (pv, pt.clone());
                            }
                            return ("zeroinitializer".into(), IyalType::Void);
                        }
                    }
                }
                (ev, expected_ty)
            }
            Expr::Ternary { cond, then_expr, else_expr, .. } => {
                let (cv, cty) = self.gen_expr(cond);
                let ci1 = self.to_i1(&cv, &cty);
                let rt = if expected_ty.is_unknown() { IyalType::I64 } else { expected_ty };
                let llt = self.llvm_type(&rt);
                let slot = if !rt.is_void() { Some(self.alloc_entry(&llt, 0)) } else { None };
                let tl = self.fresh_lbl("tern_t");
                let el = self.fresh_lbl("tern_e");
                let ml = self.fresh_lbl("tern_m");
                self.emit_term(&format!("br i1 {}, label %{}, label %{}", ci1, tl, el));
                self.start_block(&tl);
                let (tv, tty) = self.gen_expr(then_expr);
                if let Some(s) = &slot {
                    let c = self.coerce(&tv, &tty, &rt);
                    self.emit_line(&format!("store {} {}, ptr {}", llt, c, s));
                }
                self.emit_term(&format!("br label %{}", ml));
                self.start_block(&el);
                let (ev, ety) = self.gen_expr(else_expr);
                if let Some(s) = &slot {
                    let c = self.coerce(&ev, &ety, &rt);
                    self.emit_line(&format!("store {} {}, ptr {}", llt, c, s));
                }
                self.emit_term(&format!("br label %{}", ml));
                self.start_block(&ml);
                if let Some(s) = &slot {
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = load {}, ptr {}", r, llt, s));
                    (r, rt)
                } else {
                    ("void".into(), IyalType::Void)
                }
            }
            Expr::Lambda { loc, .. } => {
                let key = (self.current_scope_tag.clone(), loc.offset, loc.length);
                if let Some(lam) = self.sema.lambdas.get(&key) {
                    return (format!("@{}", sanitize_ident(&lam.fn_name)), expected_ty);
                }
                ("null".into(), expected_ty)
            }
            Expr::BlockExpr { block, .. } => {
                self.gen_block(block).unwrap_or(("zeroinitializer".into(), expected_ty))
            }
            Expr::IfExpr { if_stmt, .. } => {
                let val = self.gen_if_stmt(if_stmt, Some(&expected_ty)).unwrap_or_else(|| "zeroinitializer".into());
                (val, expected_ty)
            }
            Expr::MatchExpr { match_stmt, .. } => {
                let val = self.gen_match_stmt(match_stmt, Some(&expected_ty)).unwrap_or_else(|| "zeroinitializer".into());
                (val, expected_ty)
            }
        }
    }

    fn gen_call(
        &mut self,
        loc: &iyal_ast::token::SourceLocation,
        callee: &Expr,
        args: &[Expr],
        expected_ty: &IyalType,
    ) -> (String, IyalType) {
        let key = (self.current_scope_tag.clone(), loc.offset, loc.length);
        let target = self.sema.call_targets.get(&key).cloned();

        match target {
            Some(CallTarget::Builtin(bname)) => {
                if bname == "achidu" || bname == "achiduVari" {
                    let nl = bname == "achiduVari";
                    for (i, a) in args.iter().enumerate() {
                        if i > 0 {
                            let sp = self.intern_cstr(" ");
                            self.emit_line(&format!("call i32 (ptr, ...) @printf(ptr @.str.4, ptr {})", sp));
                        }
                        let (av, aty) = self.gen_expr(a);
                        let sv = self.value_to_sorgal(&av, &aty);
                        let sp = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.sorgal {}, 0", sp, sv));
                        self.emit_line(&format!("call i32 (ptr, ...) @printf(ptr @.str.4, ptr {})", sp));
                    }
                    if nl {
                        self.emit_line("call i32 @puts(ptr @.str.7)");
                    }
                    return ("void".into(), IyalType::Void);
                }
                if bname.starts_with("v4") {
                    let vec_ty = match expected_ty {
                        IyalType::V4f64 => IyalType::V4f64,
                        IyalType::V4i32 => IyalType::V4i32,
                        _ => IyalType::V4f32,
                    };
                    let llt = self.llvm_type(&vec_ty);
                    let lane_ty = vec_ty.simd_lane_type().unwrap_or(IyalType::F32);
                    let lane_llt = self.llvm_type(&lane_ty);
                    let mut vec_reg = "undef".to_string();
                    if args.len() == 1 {
                        let (v, vt) = self.gen_expr(&args[0]);
                        let vc = self.coerce(&v, &vt, &lane_ty);
                        for i in 0..4 {
                            let nxt = self.fresh_reg();
                            self.emit_line(&format!("{} = insertelement {} {}, {} {}, i32 {}", nxt, llt, vec_reg, lane_llt, vc, i));
                            vec_reg = nxt;
                        }
                    } else {
                        for (i, a) in args.iter().take(4).enumerate() {
                            let (v, vt) = self.gen_expr(a);
                            let vc = self.coerce(&v, &vt, &lane_ty);
                            let nxt = self.fresh_reg();
                            self.emit_line(&format!("{} = insertelement {} {}, {} {}, i32 {}", nxt, llt, vec_reg, lane_llt, vc, i));
                            vec_reg = nxt;
                        }
                    }
                    return (vec_reg, vec_ty);
                }
                ("zeroinitializer".into(), expected_ty.clone())
            }
            Some(CallTarget::Direct(fname)) | Some(CallTarget::Extern { name: fname, .. }) => {
                let llvm_fn = if let Some(CallTarget::Extern { link_name, .. }) = self.sema.call_targets.get(&key) {
                    link_name.clone()
                } else {
                    let sig = self.sema.funcs.get(&fname).cloned();
                    if fname == "thodakkam" || sig.as_ref().map(|s| s.is_export_c).unwrap_or(false) {
                        fname.clone()
                    } else {
                        sanitize_ident(&fname)
                    }
                };
                let sig = self.sema.funcs.get(&fname).cloned();
                let (ptypes, ret) = sig
                    .as_ref()
                    .and_then(|s| match &s.func_type {
                        IyalType::Function { params, return_type } => Some((params.clone(), (**return_type).clone())),
                        _ => None,
                    })
                    .unwrap_or_else(|| (Vec::new(), expected_ty.clone()));
                let mut call_args = Vec::new();
                for (i, a) in args.iter().enumerate() {
                    let (av, aty) = self.gen_expr(a);
                    let dst_t = ptypes.get(i).cloned().unwrap_or(aty.clone());
                    let ac = self.coerce(&av, &aty, &dst_t);
                    call_args.push(format!("{} {}", self.llvm_type(&dst_t), ac));
                }
                let rt_str = self.llvm_type(&ret);
                if ret.is_void() {
                    self.emit_line(&format!("call void @{}({})", llvm_fn, call_args.join(", ")));
                    ("void".into(), IyalType::Void)
                } else {
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = call {} @{}({})", r, rt_str, llvm_fn, call_args.join(", ")));
                    (r, ret)
                }
            }
            Some(CallTarget::ClassCtor { class_key, ctor_index }) => {
                let c_ty = IyalType::Class {
                    name: class_key.split("__").next().unwrap_or(&class_key).to_string(),
                    type_args: self.sema.classes.get(&class_key).map(|c| c.type_args.clone()).unwrap_or_default(),
                };
                let cllt = self.llvm_type(&c_ty);
                let slot = self.alloc_entry(&cllt, 0);
                self.emit_line(&format!("store {} zeroinitializer, ptr {}", cllt, slot));
                let mut call_args = vec![format!("ptr {}", slot)];
                for a in args {
                    let (av, aty) = self.gen_expr(a);
                    call_args.push(format!("{} {}", self.llvm_type(&aty), av));
                }
                let ctor_fn = format!("{}__ctor_{}", sanitize_ident(&class_key), ctor_index);
                if self.sema.class_decls.get(&class_key).map(|d| !d.constructors.is_empty()).unwrap_or(false) {
                    self.emit_line(&format!("call void @{}({})", ctor_fn, call_args.join(", ")));
                }
                let out = self.fresh_reg();
                self.emit_line(&format!("{} = load {}, ptr {}", out, cllt, slot));
                (out, c_ty)
            }
            Some(CallTarget::Method { receiver_key, method_name, fn_name }) => {
                if let Expr::Member { object, .. } = callee {
                    let (mut recv_ptr, recv_ty) = self.gen_lvalue(object);
                    if let IyalType::Pointer(_) = recv_ty {
                        let p = self.fresh_reg();
                        self.emit_line(&format!("{} = load ptr, ptr {}", p, recv_ptr));
                        recv_ptr = p;
                    }
                    let llvm_fn = format!("{}__{}", sanitize_ident(&receiver_key), sanitize_ident(&method_name));
                    let _ = fn_name;
                    let msig = self
                        .sema
                        .classes
                        .get(&receiver_key)
                        .and_then(|c| c.methods.iter().find(|m| m.name == method_name))
                        .or_else(|| {
                            self.sema
                                .ext_methods
                                .get(&receiver_key)
                                .and_then(|ms| ms.iter().find(|m| m.name == method_name))
                        });
                    let (ptypes, ret) = msig
                        .and_then(|m| match &m.func_type {
                            IyalType::Function { params, return_type } => Some((params.clone(), (**return_type).clone())),
                            _ => None,
                        })
                        .unwrap_or_else(|| (Vec::new(), expected_ty.clone()));
                    let mut call_args = vec![format!("ptr {}", recv_ptr)];
                    for (i, a) in args.iter().enumerate() {
                        let (av, aty) = self.gen_expr(a);
                        let dt = ptypes.get(i).cloned().unwrap_or(aty.clone());
                        let ac = self.coerce(&av, &aty, &dt);
                        call_args.push(format!("{} {}", self.llvm_type(&dt), ac));
                    }
                    if ret.is_void() {
                        self.emit_line(&format!("call void @{}({})", llvm_fn, call_args.join(", ")));
                        ("void".into(), IyalType::Void)
                    } else {
                        let r = self.fresh_reg();
                        self.emit_line(&format!("{} = call {} @{}({})", r, self.llvm_type(&ret), llvm_fn, call_args.join(", ")));
                        (r, ret)
                    }
                } else {
                    ("zeroinitializer".into(), expected_ty.clone())
                }
            }
            Some(CallTarget::EnumVariant { enum_key, variant_idx }) => {
                let ety = IyalType::Enum {
                    name: enum_key.split("__").next().unwrap_or(&enum_key).to_string(),
                    type_args: self.sema.enums.get(&enum_key).map(|e| e.type_args.clone()).unwrap_or_default(),
                };
                if let Some(ei) = self.sema.enums.get(&enum_key).cloned() {
                    if !ei.is_tagged_union {
                        return (format!("{}", ei.variants[variant_idx].value), ety);
                    }
                    let ellt = format!("%enum.{}", sanitize_ident(&enum_key));
                    let slot = self.alloc_entry(&ellt, 0);
                    self.emit_line(&format!("store {} zeroinitializer, ptr {}", ellt, slot));
                    let tptr = self.fresh_reg();
                    self.emit_line(&format!("{} = getelementptr {}, ptr {}, i32 0, i32 0", tptr, ellt, slot));
                    self.emit_line(&format!("store i64 {}, ptr {}", variant_idx, tptr));
                    if let (Some(pt), Some(arg)) = (&ei.variants[variant_idx].payload_type, args.first()) {
                        let (av, aty) = self.gen_expr(arg);
                        let ac = self.coerce(&av, &aty, pt);
                        let pbuf = self.fresh_reg();
                        self.emit_line(&format!("{} = getelementptr {}, ptr {}, i32 0, i32 1", pbuf, ellt, slot));
                        self.emit_line(&format!("store {} {}, ptr {}", self.llvm_type(pt), ac, pbuf));
                    }
                    let out = self.fresh_reg();
                    self.emit_line(&format!("{} = load {}, ptr {}", out, ellt, slot));
                    return (out, ety);
                }
                ("zeroinitializer".into(), expected_ty.clone())
            }
            _ => {
                // Indirect call on function pointer / lambda
                let (cv, cty) = self.gen_expr(callee);
                let (ptypes, ret) = match cty {
                    IyalType::Function { params, return_type } => (params, *return_type),
                    _ => (Vec::new(), expected_ty.clone()),
                };
                let mut call_args = Vec::new();
                // Check if lambda has captures
                if let Expr::Ident { .. } = callee {
                    // Direct fn ptr call (captures empty)
                }
                for (i, a) in args.iter().enumerate() {
                    let (av, aty) = self.gen_expr(a);
                    let dt = ptypes.get(i).cloned().unwrap_or(aty.clone());
                    let ac = self.coerce(&av, &aty, &dt);
                    call_args.push(format!("{} {}", self.llvm_type(&dt), ac));
                }
                if ret.is_void() {
                    self.emit_line(&format!("call void {}({})", cv, call_args.join(", ")));
                    ("void".into(), IyalType::Void)
                } else {
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = call {} {}({})", r, self.llvm_type(&ret), cv, call_args.join(", ")));
                    (r, ret)
                }
            }
        }
    }

    fn gen_member(&mut self, object: &Expr, member: &str, expected_ty: &IyalType) -> (String, IyalType) {
        // Check unit enum variant access: Color.Red
        if let Some(ek) = expected_ty.canonical_enum_key() {
            if let Some(ei) = self.sema.enums.get(&ek).cloned() {
                if let Some((vidx, rv)) = ei.variant(member) {
                    if !ei.is_tagged_union {
                        return (format!("{}", rv.value), expected_ty.clone());
                    }
                    let ellt = format!("%enum.{}", sanitize_ident(&ek));
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = insertvalue {} zeroinitializer, i64 {}, 0", r, ellt, vidx));
                    return (r, expected_ty.clone());
                }
            }
        }

        let (ov, oty) = self.gen_expr(object);
        let base_ty = match &oty {
            IyalType::Pointer(p) => (**p).clone(),
            other => other.clone(),
        };

        if matches!(base_ty, IyalType::String | IyalType::Slice(_) | IyalType::Array { .. }) {
            if member == "alavu" || member == "len" || member == "neelam" {
                match base_ty {
                    IyalType::Array { size, .. } => return (format!("{}", size), IyalType::Usize),
                    IyalType::String => {
                        let r = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.sorgal {}, 1", r, ov));
                        return (r, IyalType::Usize);
                    }
                    IyalType::Slice(_) => {
                        let r = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.slice {}, 1", r, ov));
                        return (r, IyalType::Usize);
                    }
                    _ => {}
                }
            }
            if member == "ptr" {
                match base_ty {
                    IyalType::String => {
                        let r = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.sorgal {}, 0", r, ov));
                        return (r, IyalType::Pointer(Box::new(IyalType::Char)));
                    }
                    IyalType::Slice(elem) => {
                        let r = self.fresh_reg();
                        self.emit_line(&format!("{} = extractvalue %iyal.slice {}, 0", r, ov));
                        return (r, IyalType::Pointer(elem));
                    }
                    _ => {}
                }
            }
        }

        if let IyalType::Tuple(elems) = &base_ty {
            if let Ok(idx) = member.parse::<usize>() {
                if let Some(et) = elems.get(idx) {
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = extractvalue {} {}, {}", r, self.llvm_type(&base_ty), ov, idx));
                    return (r, et.clone());
                }
            }
        }

        let (ptr, fty) = self.gen_lvalue(&Expr::Member {
            loc: object.loc().clone(),
            object: Box::new(object.clone()),
            member: member.to_string(),
            type_args: Vec::new(),
        });
        let r = self.fresh_reg();
        self.emit_line(&format!("{} = load {}, ptr {}", r, self.llvm_type(&fty), ptr));
        (r, fty)
    }

    fn gen_macro_call(
        &mut self,
        name: &str,
        args: &[Expr],
        type_args: &[TypeNode],
        expected_ty: &IyalType,
    ) -> (String, IyalType) {
        match name {
            "target_os" => {
                let s = self.intern_cstr(&self.target_os.clone());
                (format!("{{ ptr {}, i64 {} }}", s, self.target_os.len()), IyalType::String)
            }
            "target_arch" => {
                let s = self.intern_cstr(&self.target_arch.clone());
                (format!("{{ ptr {}, i64 {} }}", s, self.target_arch.len()), IyalType::String)
            }
            "type_name" => {
                let tname = if let Some(ta) = type_args.first() {
                    resolve_simple_type(ta, self.sema).display_name()
                } else if let Some(a) = args.first() {
                    self.expr_type(a).display_name()
                } else {
                    "unknown".into()
                };
                let s = self.intern_cstr(&tname);
                (format!("{{ ptr {}, i64 {} }}", s, tname.len()), IyalType::String)
            }
            "field_count" => {
                let ty_opt = type_args
                    .first()
                    .map(|t| resolve_simple_type(t, self.sema))
                    .or_else(|| args.first().map(|a| self.expr_type(a)));
                let cnt = ty_opt
                    .and_then(|ty| {
                        ty.canonical_struct_key()
                            .and_then(|k| self.sema.structs.get(&k).map(|s| s.fields.len()))
                            .or_else(|| ty.canonical_class_key().and_then(|k| self.sema.classes.get(&k).map(|c| c.fields.len())))
                    })
                    .unwrap_or(0);
                (format!("{}", cnt), IyalType::I64)
            }
            "c_sorgal" => {
                if let Some(a) = args.first() {
                    let (v, _) = self.gen_expr(a);
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = extractvalue %iyal.sorgal {}, 0", r, v));
                    return (r, IyalType::Pointer(Box::new(IyalType::Char)));
                }
                ("@.str.7".into(), IyalType::Pointer(Box::new(IyalType::Char)))
            }
            "sorgal" => {
                if let Some(a) = args.first() {
                    let (v, _) = self.gen_expr(a);
                    let r = self.fresh_reg();
                    self.emit_line(&format!("{} = call %iyal.sorgal @__iyal_sorgal_from_cstr(ptr {})", r, v));
                    return (r, IyalType::String);
                }
                ("zeroinitializer".into(), IyalType::String)
            }
            "urudhi" => {
                if let Some(cond) = args.first() {
                    let (cv, cty) = self.gen_expr(cond);
                    let ci1 = self.to_i1(&cv, &cty);
                    let ok = self.fresh_lbl("assert_ok");
                    let fail = self.fresh_lbl("assert_fail");
                    self.emit_term(&format!("br i1 {}, label %{}, label %{}", ci1, ok, fail));
                    self.start_block(&fail);
                    let msg = self.intern_cstr("ASSERTION FAILED\n");
                    self.emit_line(&format!("call i32 (ptr, ...) @printf(ptr {})", msg));
                    self.emit_line("call void @abort()");
                    self.emit_term("unreachable");
                    self.start_block(&ok);
                }
                ("void".into(), IyalType::Void)
            }
            "format" => {
                if let Some(Expr::StringLit { value: fmt, .. }) = args.first() {
                    let parts: Vec<&str> = fmt.split("{}").collect();
                    let s0 = self.intern_cstr(parts[0]);
                    let mut acc = format!("{{ ptr {}, i64 {} }}", s0, parts[0].len());
                    for (i, part) in parts.iter().skip(1).enumerate() {
                        if let Some(a) = args.get(i + 1) {
                            let (av, aty) = self.gen_expr(a);
                            let asorg = self.value_to_sorgal(&av, &aty);
                            let c1 = self.fresh_reg();
                            self.emit_line(&format!(
                                "{} = call %iyal.sorgal @__iyal_sorgal_concat(%iyal.sorgal {}, %iyal.sorgal {})",
                                c1, acc, asorg
                            ));
                            acc = c1;
                        }
                        if !part.is_empty() {
                            let sp = self.intern_cstr(part);
                            let pval = format!("{{ ptr {}, i64 {} }}", sp, part.len());
                            let c2 = self.fresh_reg();
                            self.emit_line(&format!(
                                "{} = call %iyal.sorgal @__iyal_sorgal_concat(%iyal.sorgal {}, %iyal.sorgal {})",
                                c2, acc, pval
                            ));
                            acc = c2;
                        }
                    }
                    return (acc, IyalType::String);
                }
                ("zeroinitializer".into(), IyalType::String)
            }
            "bit_clz" => {
                let (v, ty) = self.gen_expr(&args[0]);
                let c = self.coerce(&v, &ty, &IyalType::I64);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call i64 @llvm.ctlz.i64(i64 {}, i1 false)", r, c));
                (r, IyalType::I64)
            }
            "bit_ctz" => {
                let (v, ty) = self.gen_expr(&args[0]);
                let c = self.coerce(&v, &ty, &IyalType::I64);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call i64 @llvm.cttz.i64(i64 {}, i1 false)", r, c));
                (r, IyalType::I64)
            }
            "bit_ctpop" => {
                let (v, ty) = self.gen_expr(&args[0]);
                let c = self.coerce(&v, &ty, &IyalType::I64);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call i64 @llvm.ctpop.i64(i64 {})", r, c));
                (r, IyalType::I64)
            }
            "bit_bswap32" => {
                let (v, ty) = self.gen_expr(&args[0]);
                let c = self.coerce(&v, &ty, &IyalType::I32);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call i32 @llvm.bswap.i32(i32 {})", r, c));
                (self.coerce(&r, &IyalType::I32, &IyalType::I64), IyalType::I64)
            }
            "bit_bswap64" => {
                let (v, ty) = self.gen_expr(&args[0]);
                let c = self.coerce(&v, &ty, &IyalType::I64);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call i64 @llvm.bswap.i64(i64 {})", r, c));
                (r, IyalType::I64)
            }
            "memory_fence" => {
                self.emit_line("fence seq_cst");
                ("void".into(), IyalType::Void)
            }
            "atomic_store" if args.len() >= 2 => {
                let (pv, _) = self.gen_expr(&args[0]);
                let (vv, vty) = self.gen_expr(&args[1]);
                let vc = self.coerce(&vv, &vty, &IyalType::I64);
                self.emit_line(&format!("store atomic i64 {}, ptr {} seq_cst, align 8", vc, pv));
                ("void".into(), IyalType::Void)
            }
            "atomic_load" if !args.is_empty() => {
                let (pv, _) = self.gen_expr(&args[0]);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = load atomic i64, ptr {} seq_cst, align 8", r, pv));
                (r, IyalType::I64)
            }
            "atomic_add" if args.len() >= 2 => {
                let (pv, _) = self.gen_expr(&args[0]);
                let (dv, dty) = self.gen_expr(&args[1]);
                let dc = self.coerce(&dv, &dty, &IyalType::I64);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = atomicrmw add ptr {}, i64 {} seq_cst", r, pv, dc));
                (r, IyalType::I64)
            }
            "atomic_cas" if args.len() >= 3 => {
                let (pv, _) = self.gen_expr(&args[0]);
                let (ev, ety) = self.gen_expr(&args[1]);
                let (dv, dty) = self.gen_expr(&args[2]);
                let ec = self.coerce(&ev, &ety, &IyalType::I64);
                let dc = self.coerce(&dv, &dty, &IyalType::I64);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = cmpxchg ptr {}, i64 {}, i64 {} seq_cst seq_cst", r, pv, ec, dc));
                let ok = self.fresh_reg();
                self.emit_line(&format!("{} = extractvalue {{ i64, i1 }} {}, 1", ok, r));
                (ok, IyalType::Bool)
            }
            "ptr_add" if args.len() >= 2 => {
                let (pv, pty) = self.gen_expr(&args[0]);
                let (ov, oty) = self.gen_expr(&args[1]);
                let oc = self.coerce(&ov, &oty, &IyalType::I64);
                let pointee = pty.pointee().cloned().unwrap_or(IyalType::U8);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = getelementptr {}, ptr {}, i64 {}", r, self.llvm_type(&pointee), pv, oc));
                (r, pty)
            }
            "ptr_diff" if args.len() >= 2 => {
                let (p1, _) = self.gen_expr(&args[0]);
                let (p2, _) = self.gen_expr(&args[1]);
                let i1 = self.fresh_reg();
                let i2 = self.fresh_reg();
                let d = self.fresh_reg();
                self.emit_line(&format!("{} = ptrtoint ptr {} to i64", i1, p1));
                self.emit_line(&format!("{} = ptrtoint ptr {} to i64", i2, p2));
                self.emit_line(&format!("{} = sub i64 {}, {}", d, i1, i2));
                (d, IyalType::I64)
            }
            "volatile_load" if !args.is_empty() => {
                let (pv, pty) = self.gen_expr(&args[0]);
                let pt = pty.pointee().cloned().unwrap_or(IyalType::I64);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = load volatile {}, ptr {}", r, self.llvm_type(&pt), pv));
                (r, pt)
            }
            "volatile_store" if args.len() >= 2 => {
                let (pv, pty) = self.gen_expr(&args[0]);
                let (vv, vty) = self.gen_expr(&args[1]);
                let pt = pty.pointee().cloned().unwrap_or(vty.clone());
                let vc = self.coerce(&vv, &vty, &pt);
                self.emit_line(&format!("store volatile {} {}, ptr {}", self.llvm_type(&pt), vc, pv));
                ("void".into(), IyalType::Void)
            }
            _ => ("0".into(), if expected_ty.is_unknown() { IyalType::I64 } else { expected_ty.clone() }),
        }
    }

    fn value_to_sorgal(&mut self, val: &str, ty: &IyalType) -> String {
        match ty {
            IyalType::String => val.to_string(),
            IyalType::Bool => {
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call %iyal.sorgal @__iyal_bool_to_sorgal(i1 {})", r, val));
                r
            }
            IyalType::Char => {
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call %iyal.sorgal @__iyal_char_to_sorgal(i8 {})", r, val));
                r
            }
            IyalType::Pointer(_) => {
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call %iyal.sorgal @__iyal_sorgal_from_cstr(ptr {})", r, val));
                r
            }
            IyalType::F32 | IyalType::F64 => {
                let fc = self.coerce(val, ty, &IyalType::F64);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call %iyal.sorgal @__iyal_f64_to_sorgal(double {})", r, fc));
                r
            }
            _ => {
                let ic = self.coerce(val, ty, &IyalType::I64);
                let r = self.fresh_reg();
                self.emit_line(&format!("{} = call %iyal.sorgal @__iyal_i64_to_sorgal(i64 {})", r, ic));
                r
            }
        }
    }

    fn to_i1(&mut self, val: &str, ty: &IyalType) -> String {
        if *ty == IyalType::Bool {
            return val.to_string();
        }
        let llt = self.llvm_type(ty);
        let r = self.fresh_reg();
        if ty.is_float() {
            self.emit_line(&format!("{} = fcmp one {} {}, 0.0", r, llt, val));
        } else if ty.is_pointer() {
            self.emit_line(&format!("{} = icmp ne ptr {}, null", r, val));
        } else {
            self.emit_line(&format!("{} = icmp ne {} {}, 0", r, llt, val));
        }
        r
    }

    fn coerce(&mut self, val: &str, src: &IyalType, dst: &IyalType) -> String {
        if src == dst || src.is_unknown() || dst.is_unknown() {
            return val.to_string();
        }
        let sl = self.llvm_type(src);
        let dl = self.llvm_type(dst);
        if sl == dl {
            return val.to_string();
        }
        let r = self.fresh_reg();
        match (src, dst) {
            (IyalType::Null, _) | (_, IyalType::Null) if dl == "ptr" => return "null".into(),
            (s, d) if s.is_integer() && d.is_integer() => {
                let sb = s.bit_width(64);
                let db = d.bit_width(64);
                if db > sb {
                    let op = if s.is_signed_int() { "sext" } else { "zext" };
                    self.emit_line(&format!("{} = {} {} {} to {}", r, op, sl, val, dl));
                } else {
                    self.emit_line(&format!("{} = trunc {} {} to {}", r, sl, val, dl));
                }
                r
            }
            (s, d) if s.is_integer() && d.is_float() => {
                let op = if s.is_signed_int() { "sitofp" } else { "uitofp" };
                self.emit_line(&format!("{} = {} {} {} to {}", r, op, sl, val, dl));
                r
            }
            (s, d) if s.is_float() && d.is_integer() => {
                let op = if d.is_signed_int() { "fptosi" } else { "fptoui" };
                self.emit_line(&format!("{} = {} {} {} to {}", r, op, sl, val, dl));
                r
            }
            (IyalType::F32, IyalType::F64) => {
                self.emit_line(&format!("{} = fpext float {} to double", r, val));
                r
            }
            (IyalType::F64, IyalType::F32) => {
                self.emit_line(&format!("{} = fptrunc double {} to float", r, val));
                r
            }
            (s, d) if s.is_pointer() && d.is_integer() => {
                self.emit_line(&format!("{} = ptrtoint ptr {} to {}", r, val, dl));
                r
            }
            (s, d) if s.is_integer() && d.is_pointer() => {
                self.emit_line(&format!("{} = inttoptr {} {} to ptr", r, sl, val));
                r
            }
            (IyalType::Char, d) if d.is_integer() => {
                if d.bit_width(64) > 8 {
                    self.emit_line(&format!("{} = zext i8 {} to {}", r, val, dl));
                } else {
                    return val.to_string();
                }
                r
            }
            (s, IyalType::Char) if s.is_integer() => {
                if s.bit_width(64) > 8 {
                    self.emit_line(&format!("{} = trunc {} {} to i8", r, sl, val));
                    r
                } else {
                    val.to_string()
                }
            }
            _ => val.to_string(),
        }
    }

    fn gen_binary_val(&mut self, op: TokenKind, lv: &str, lty: &IyalType, rv: &str, rty: &IyalType) -> String {
        if *lty == IyalType::String || *rty == IyalType::String {
            let ls = self.value_to_sorgal(lv, lty);
            let rs = self.value_to_sorgal(rv, rty);
            let r = self.fresh_reg();
            match op {
                TokenKind::Plus => {
                    self.emit_line(&format!("{} = call %iyal.sorgal @__iyal_sorgal_concat(%iyal.sorgal {}, %iyal.sorgal {})", r, ls, rs));
                    return r;
                }
                TokenKind::EqEq => {
                    self.emit_line(&format!("{} = call i1 @__iyal_sorgal_eq(%iyal.sorgal {}, %iyal.sorgal {})", r, ls, rs));
                    return r;
                }
                TokenKind::BangEq => {
                    self.emit_line(&format!("{} = call i1 @__iyal_sorgal_eq(%iyal.sorgal {}, %iyal.sorgal {})", r, ls, rs));
                    let n = self.fresh_reg();
                    self.emit_line(&format!("{} = xor i1 {}, true", n, r));
                    return n;
                }
                _ => {}
            }
        }

        let common = if lty.is_float() || rty.is_float() {
            if *lty == IyalType::F64 || *rty == IyalType::F64 { IyalType::F64 } else { IyalType::F32 }
        } else {
            lty.clone()
        };
        let lc = self.coerce(lv, lty, &common);
        let rc = self.coerce(rv, rty, &common);
        let llt = self.llvm_type(&common);
        let r = self.fresh_reg();

        if common.is_float() {
            let inst = match op {
                TokenKind::Plus => "fadd",
                TokenKind::Minus => "fsub",
                TokenKind::Star => "fmul",
                TokenKind::Slash => "fdiv",
                TokenKind::Percent => "frem",
                TokenKind::EqEq => "fcmp oeq",
                TokenKind::BangEq => "fcmp une",
                TokenKind::Lt => "fcmp olt",
                TokenKind::LtEq => "fcmp ole",
                TokenKind::Gt => "fcmp ogt",
                TokenKind::GtEq => "fcmp oge",
                _ => "fadd",
            };
            self.emit_line(&format!("{} = {} {} {}, {}", r, inst, llt, lc, rc));
        } else {
            let signed = common.is_signed_int();
            let inst = match op {
                TokenKind::Plus => "add",
                TokenKind::Minus => "sub",
                TokenKind::Star => "mul",
                TokenKind::Slash => if signed { "sdiv" } else { "udiv" },
                TokenKind::Percent => if signed { "srem" } else { "urem" },
                TokenKind::Amp => "and",
                TokenKind::Pipe => "or",
                TokenKind::Caret => "xor",
                TokenKind::Shl => "shl",
                TokenKind::Shr => if signed { "ashr" } else { "lshr" },
                TokenKind::EqEq => "icmp eq",
                TokenKind::BangEq => "icmp ne",
                TokenKind::Lt => if signed { "icmp slt" } else { "icmp ult" },
                TokenKind::LtEq => if signed { "icmp sle" } else { "icmp ule" },
                TokenKind::Gt => if signed { "icmp sgt" } else { "icmp ugt" },
                TokenKind::GtEq => if signed { "icmp sge" } else { "icmp uge" },
                _ => "add",
            };
            self.emit_line(&format!("{} = {} {} {}, {}", r, inst, llt, lc, rc));
        }
        r
    }
}

trait TypeAlignExt {
    fn is_class_or_struct_aligned(&self, sema: &SemaOutput) -> u32;
}

impl TypeAlignExt for IyalType {
    fn is_class_or_struct_aligned(&self, sema: &SemaOutput) -> u32 {
        if let Some(sk) = self.canonical_struct_key() {
            if let Some(s) = sema.structs.get(&sk) {
                return s.alignment;
            }
        }
        if let Some(ck) = self.canonical_class_key() {
            if let Some(c) = sema.classes.get(&ck) {
                return c.alignment;
            }
        }
        0
    }
}

fn align_up(v: u64, align: u64) -> u64 {
    if align <= 1 {
        return v;
    }
    (v + align - 1) & !(align - 1)
}

fn struct_layout(si: &StructInfo, gen: &IrGenerator) -> (u64, u64) {
    let mut off = 0u64;
    let mut max_a = 1u64;
    for f in &si.fields {
        let (sz, al) = gen.type_size_align(&f.field_type);
        if !si.is_packed {
            off = align_up(off, al);
        }
        max_a = max_a.max(al);
        off += sz;
    }
    let align = if si.alignment > 0 { si.alignment as u64 } else { max_a };
    (align_up(off.max(1), align), align)
}

fn resolve_simple_type(tn: &TypeNode, sema: &SemaOutput) -> IyalType {
    match tn {
        TypeNode::Primitive { kind, .. } => IyalType::from_token_kind(*kind).unwrap_or(IyalType::I64),
        TypeNode::Pointer { pointee, .. } => IyalType::Pointer(Box::new(resolve_simple_type(pointee, sema))),
        TypeNode::Slice { element_type, .. } => IyalType::Slice(Box::new(resolve_simple_type(element_type, sema))),
        TypeNode::Array { element_type, size, .. } => IyalType::Array {
            elem: Box::new(resolve_simple_type(element_type, sema)),
            size: *size,
        },
        TypeNode::Tuple { elements, .. } => IyalType::Tuple(elements.iter().map(|e| resolve_simple_type(e, sema)).collect()),
        TypeNode::Named { name, type_args, .. } => {
            let targs: Vec<IyalType> = type_args.iter().map(|a| resolve_simple_type(a, sema)).collect();
            let k = canonical_inst_name(name, &targs);
            if sema.structs.contains_key(&k) {
                return IyalType::Struct { name: name.clone(), type_args: targs };
            }
            if sema.classes.contains_key(&k) {
                return IyalType::Class { name: name.clone(), type_args: targs };
            }
            if sema.enums.contains_key(&k) {
                return IyalType::Enum { name: name.clone(), type_args: targs };
            }
            IyalType::I64
        }
        _ => IyalType::I64,
    }
}

fn compound_to_binary(op: TokenKind) -> TokenKind {
    match op {
        TokenKind::PlusEq => TokenKind::Plus,
        TokenKind::MinusEq => TokenKind::Minus,
        TokenKind::StarEq => TokenKind::Star,
        TokenKind::SlashEq => TokenKind::Slash,
        TokenKind::PercentEq => TokenKind::Percent,
        other => other,
    }
}

fn escape_llvm_bytes(bytes: &[u8]) -> String {
    let mut out = String::new();
    for &b in bytes {
        if b >= 0x20 && b <= 0x7e && b != b'"' && b != b'\\' {
            out.push(b as char);
        } else {
            out.push_str(&format!("\\{:02X}", b));
        }
    }
    out
}

fn format_llvm_float(v: f64) -> String {
    if v.is_nan() {
        return "0x7FF8000000000000".into();
    }
    if v.is_infinite() {
        return if v.is_sign_positive() {
            "0x7FF0000000000000".into()
        } else {
            "0xFFF0000000000000".into()
        };
    }
    let s = format!("{:.17e}", v);
    s
}
