use std::collections::HashMap;
use crate::token::{SourceLocation, TokenKind};

#[derive(Clone, Debug)]
pub enum TypeNode {
    Primitive { loc: SourceLocation, kind: TokenKind },
    Named {
        loc: SourceLocation,
        qualifier: String,
        name: String,
        type_args: Vec<TypeNode>,
    },
    Pointer { loc: SourceLocation, pointee: Box<TypeNode> },
    Array {
        loc: SourceLocation,
        element_type: Box<TypeNode>,
        size: u64,
        size_expr: Option<Box<Expr>>,
    },
    Slice { loc: SourceLocation, element_type: Box<TypeNode> },
    Tuple { loc: SourceLocation, elements: Vec<TypeNode> },
    Func {
        loc: SourceLocation,
        param_types: Vec<TypeNode>,
        return_type: Option<Box<TypeNode>>,
    },
}

impl TypeNode {
    pub fn loc(&self) -> &SourceLocation {
        match self {
            TypeNode::Primitive { loc, .. }
            | TypeNode::Named { loc, .. }
            | TypeNode::Pointer { loc, .. }
            | TypeNode::Array { loc, .. }
            | TypeNode::Slice { loc, .. }
            | TypeNode::Tuple { loc, .. }
            | TypeNode::Func { loc, .. } => loc,
        }
    }
}

#[derive(Clone, Debug)]
pub struct FieldInit {
    pub loc: SourceLocation,
    pub name: String,
    pub value: Expr,
}

#[derive(Clone, Debug)]
pub enum Expr {
    IntLit { loc: SourceLocation, value: u64, suffix_type: TokenKind },
    FloatLit { loc: SourceLocation, value: f64, suffix_type: TokenKind },
    CharLit { loc: SourceLocation, value: char },
    StringLit { loc: SourceLocation, value: String },
    InterpString { loc: SourceLocation, literals: Vec<String>, exprs: Vec<Expr> },
    BoolLit { loc: SourceLocation, value: bool },
    NullLit { loc: SourceLocation },
    This { loc: SourceLocation },
    Ident { loc: SourceLocation, name: String, type_args: Vec<TypeNode> },
    Unary { loc: SourceLocation, op: TokenKind, operand: Box<Expr> },
    Binary { loc: SourceLocation, op: TokenKind, lhs: Box<Expr>, rhs: Box<Expr> },
    Cast { loc: SourceLocation, expr: Box<Expr>, target_type: TypeNode },
    Call {
        loc: SourceLocation,
        callee: Box<Expr>,
        args: Vec<Expr>,
        arg_names: Vec<String>,
    },
    Member {
        loc: SourceLocation,
        object: Box<Expr>,
        member: String,
        type_args: Vec<TypeNode>,
    },
    Index { loc: SourceLocation, array: Box<Expr>, index: Box<Expr> },
    Slice {
        loc: SourceLocation,
        target: Box<Expr>,
        start: Option<Box<Expr>>,
        end: Option<Box<Expr>>,
    },
    StructLit {
        loc: SourceLocation,
        qualifier: String,
        type_name: String,
        type_args: Vec<TypeNode>,
        fields: Vec<FieldInit>,
    },
    ArrayLit {
        loc: SourceLocation,
        elements: Vec<Expr>,
        repeat_count: Option<Box<Expr>>,
    },
    TupleLit { loc: SourceLocation, elements: Vec<Expr> },
    SizeOf { loc: SourceLocation, target_type: TypeNode },
    MacroCall {
        loc: SourceLocation,
        name: String,
        args: Vec<Expr>,
        type_args: Vec<TypeNode>,
    },
    Try { loc: SourceLocation, expr: Box<Expr> },
    Ternary {
        loc: SourceLocation,
        cond: Box<Expr>,
        then_expr: Box<Expr>,
        else_expr: Box<Expr>,
    },
    Lambda {
        loc: SourceLocation,
        params: Vec<(String, Option<TypeNode>)>,
        return_type: Option<TypeNode>,
        body: Box<BlockStmt>,
    },
    BlockExpr { loc: SourceLocation, block: Box<BlockStmt> },
    IfExpr { loc: SourceLocation, if_stmt: Box<IfStmt> },
    MatchExpr { loc: SourceLocation, match_stmt: Box<MatchStmt> },
}

impl Expr {
    pub fn loc(&self) -> &SourceLocation {
        match self {
            Expr::IntLit { loc, .. }
            | Expr::FloatLit { loc, .. }
            | Expr::CharLit { loc, .. }
            | Expr::StringLit { loc, .. }
            | Expr::InterpString { loc, .. }
            | Expr::BoolLit { loc, .. }
            | Expr::NullLit { loc }
            | Expr::This { loc }
            | Expr::Ident { loc, .. }
            | Expr::Unary { loc, .. }
            | Expr::Binary { loc, .. }
            | Expr::Cast { loc, .. }
            | Expr::Call { loc, .. }
            | Expr::Member { loc, .. }
            | Expr::Index { loc, .. }
            | Expr::Slice { loc, .. }
            | Expr::StructLit { loc, .. }
            | Expr::ArrayLit { loc, .. }
            | Expr::TupleLit { loc, .. }
            | Expr::SizeOf { loc, .. }
            | Expr::MacroCall { loc, .. }
            | Expr::Try { loc, .. }
            | Expr::Ternary { loc, .. }
            | Expr::Lambda { loc, .. }
            | Expr::BlockExpr { loc, .. }
            | Expr::IfExpr { loc, .. }
            | Expr::MatchExpr { loc, .. } => loc,
        }
    }
}

#[derive(Clone, Debug)]
pub struct BlockStmt {
    pub loc: SourceLocation,
    pub statements: Vec<Stmt>,
    pub tail_expr: Option<Box<Expr>>,
}

#[derive(Clone, Debug)]
pub struct IfBranch {
    pub loc: SourceLocation,
    pub condition: Expr,
    pub body: BlockStmt,
    pub let_pattern: Option<Expr>,
}

#[derive(Clone, Debug)]
pub struct IfStmt {
    pub loc: SourceLocation,
    pub if_branch: IfBranch,
    pub else_if_branches: Vec<IfBranch>,
    pub else_branch: Option<BlockStmt>,
}

#[derive(Clone, Debug)]
pub struct MatchArm {
    pub loc: SourceLocation,
    pub pattern: Expr,
    pub extra_patterns: Vec<Expr>,
    pub range_end: Option<Expr>,
    pub range_inclusive: bool,
    pub binding_name: String,
    pub guard: Option<Expr>,
    pub body: BlockStmt,
}

#[derive(Clone, Debug)]
pub struct MatchStmt {
    pub loc: SourceLocation,
    pub scrutinee: Expr,
    pub arms: Vec<MatchArm>,
    pub default_arm: Option<BlockStmt>,
}

#[derive(Clone, Debug)]
pub struct DestructureBinding {
    pub loc: SourceLocation,
    pub field_name: String,
    pub local_name: String,
    pub is_mutable: bool,
}

#[derive(Clone, Debug)]
pub struct ImportItemSpec {
    pub loc: SourceLocation,
    pub name: String,
    pub alias: String,
}

#[derive(Clone, Debug)]
pub struct Param {
    pub loc: SourceLocation,
    pub name: String,
    pub param_type: TypeNode,
    pub default_value: Option<Expr>,
}

#[derive(Clone, Debug)]
pub struct FieldDecl {
    pub loc: SourceLocation,
    pub name: String,
    pub field_type: TypeNode,
    pub default_value: Option<Expr>,
    pub is_public: bool,
}

#[derive(Clone, Debug)]
pub struct EnumVariant {
    pub loc: SourceLocation,
    pub name: String,
    pub has_value: bool,
    pub explicit_value: i64,
    pub payload_type: Option<TypeNode>,
}

#[derive(Clone, Debug)]
pub struct ConstructorDecl {
    pub loc: SourceLocation,
    pub params: Vec<Param>,
    pub body: BlockStmt,
    pub is_public: bool,
}

#[derive(Clone, Debug)]
pub struct VarDeclStmt {
    pub loc: SourceLocation,
    pub is_const: bool,
    pub is_mutable: bool,
    pub is_public: bool,
    pub name: String,
    pub type_annotation: Option<TypeNode>,
    pub initializer: Expr,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub struct FuncDecl {
    pub loc: SourceLocation,
    pub name: String,
    pub type_params: Vec<String>,
    pub type_param_bounds: HashMap<String, Vec<String>>,
    pub params: Vec<Param>,
    pub return_type: Option<TypeNode>,
    pub body: BlockStmt,
    pub is_public: bool,
    pub is_inline: bool,
    pub is_noinline: bool,
    pub is_export_c: bool,
    pub is_naked: bool,
    pub is_const: bool,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub struct StructDecl {
    pub loc: SourceLocation,
    pub name: String,
    pub type_params: Vec<String>,
    pub type_param_bounds: HashMap<String, Vec<String>>,
    pub fields: Vec<FieldDecl>,
    pub is_public: bool,
    pub is_packed: bool,
    pub alignment: u32,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub struct EnumDecl {
    pub loc: SourceLocation,
    pub name: String,
    pub type_params: Vec<String>,
    pub type_param_bounds: HashMap<String, Vec<String>>,
    pub variants: Vec<EnumVariant>,
    pub is_public: bool,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub struct ClassDecl {
    pub loc: SourceLocation,
    pub name: String,
    pub type_params: Vec<String>,
    pub type_param_bounds: HashMap<String, Vec<String>>,
    pub interfaces: Vec<String>,
    pub fields: Vec<FieldDecl>,
    pub constructors: Vec<ConstructorDecl>,
    pub has_destructor: bool,
    pub destructor_loc: SourceLocation,
    pub destructor: Option<BlockStmt>,
    pub methods: Vec<FuncDecl>,
    pub is_public: bool,
    pub is_packed: bool,
    pub alignment: u32,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub struct InterfaceDecl {
    pub loc: SourceLocation,
    pub name: String,
    pub methods: Vec<FuncDecl>,
    pub is_public: bool,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub struct TypeAliasDecl {
    pub loc: SourceLocation,
    pub name: String,
    pub type_params: Vec<String>,
    pub type_param_bounds: HashMap<String, Vec<String>>,
    pub target_type: TypeNode,
    pub is_public: bool,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub struct ExtBlockDecl {
    pub loc: SourceLocation,
    pub target_name: String,
    pub methods: Vec<FuncDecl>,
    pub is_public: bool,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub struct ExternDecl {
    pub loc: SourceLocation,
    pub name: String,
    pub link_name: String,
    pub abi: String,
    pub params: Vec<Param>,
    pub is_variadic: bool,
    pub return_type: Option<TypeNode>,
    pub is_public: bool,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub struct ImportDecl {
    pub loc: SourceLocation,
    pub path: String,
    pub alias: String,
    pub items: Vec<String>,
    pub item_specs: Vec<ImportItemSpec>,
    pub is_string_path: bool,
    pub is_reexport: bool,
    pub target_os_filter: String,
    pub target_arch_filter: String,
}

#[derive(Clone, Debug)]
pub enum Stmt {
    Block(BlockStmt),
    VarDecl(VarDeclStmt),
    DestructureDecl {
        loc: SourceLocation,
        is_tuple: bool,
        bindings: Vec<DestructureBinding>,
        initializer: Expr,
    },
    Assign {
        loc: SourceLocation,
        target: Expr,
        value: Expr,
        op: TokenKind,
    },
    Expr(SourceLocation, Expr),
    Defer {
        loc: SourceLocation,
        action: Box<Stmt>,
        on_error_only: bool,
    },
    LetElse {
        loc: SourceLocation,
        pattern: Expr,
        scrutinee: Expr,
        else_block: Option<BlockStmt>,
    },
    If(IfStmt),
    While {
        loc: SourceLocation,
        label: String,
        condition: Expr,
        let_pattern: Option<Expr>,
        body: BlockStmt,
    },
    DoWhile {
        loc: SourceLocation,
        label: String,
        body: BlockStmt,
        condition: Expr,
    },
    For {
        loc: SourceLocation,
        label: String,
        init: Option<Box<Stmt>>,
        condition: Option<Expr>,
        step: Option<Box<Stmt>>,
        body: BlockStmt,
    },
    Foreach {
        loc: SourceLocation,
        label: String,
        var_name: String,
        var_names: Vec<String>,
        var_locs: Vec<SourceLocation>,
        collection: Expr,
        range_end: Option<Expr>,
        range_inclusive: bool,
        body: BlockStmt,
    },
    Match(MatchStmt),
    Return { loc: SourceLocation, value: Option<Expr> },
    Break { loc: SourceLocation, label: String },
    Continue { loc: SourceLocation, label: String },
    Func(FuncDecl),
    Struct(StructDecl),
    Enum(EnumDecl),
    Class(ClassDecl),
    Interface(InterfaceDecl),
    TypeAlias(TypeAliasDecl),
    ExtBlock(ExtBlockDecl),
    Extern(ExternDecl),
    Import(ImportDecl),
    Test {
        loc: SourceLocation,
        name: String,
        body: BlockStmt,
        target_os_filter: String,
        target_arch_filter: String,
    },
    GlobalAsm {
        loc: SourceLocation,
        code: String,
        is_intel: bool,
        target_os_filter: String,
        target_arch_filter: String,
    },
}

impl Stmt {
    pub fn loc(&self) -> &SourceLocation {
        match self {
            Stmt::Block(b) => &b.loc,
            Stmt::VarDecl(v) => &v.loc,
            Stmt::DestructureDecl { loc, .. }
            | Stmt::Assign { loc, .. }
            | Stmt::Expr(loc, _)
            | Stmt::Defer { loc, .. }
            | Stmt::LetElse { loc, .. }
            | Stmt::While { loc, .. }
            | Stmt::DoWhile { loc, .. }
            | Stmt::For { loc, .. }
            | Stmt::Foreach { loc, .. }
            | Stmt::Return { loc, .. }
            | Stmt::Break { loc, .. }
            | Stmt::Continue { loc, .. }
            | Stmt::Test { loc, .. }
            | Stmt::GlobalAsm { loc, .. } => loc,
            Stmt::If(i) => &i.loc,
            Stmt::Match(m) => &m.loc,
            Stmt::Func(f) => &f.loc,
            Stmt::Struct(s) => &s.loc,
            Stmt::Enum(e) => &e.loc,
            Stmt::Class(c) => &c.loc,
            Stmt::Interface(i) => &i.loc,
            Stmt::TypeAlias(t) => &t.loc,
            Stmt::ExtBlock(e) => &e.loc,
            Stmt::Extern(e) => &e.loc,
            Stmt::Import(i) => &i.loc,
        }
    }

    pub fn target_filters(&self) -> (&str, &str) {
        match self {
            Stmt::Func(f) => (&f.target_os_filter, &f.target_arch_filter),
            Stmt::Struct(s) => (&s.target_os_filter, &s.target_arch_filter),
            Stmt::Enum(e) => (&e.target_os_filter, &e.target_arch_filter),
            Stmt::Class(c) => (&c.target_os_filter, &c.target_arch_filter),
            Stmt::Interface(i) => (&i.target_os_filter, &i.target_arch_filter),
            Stmt::TypeAlias(t) => (&t.target_os_filter, &t.target_arch_filter),
            Stmt::ExtBlock(e) => (&e.target_os_filter, &e.target_arch_filter),
            Stmt::Extern(e) => (&e.target_os_filter, &e.target_arch_filter),
            Stmt::Import(i) => (&i.target_os_filter, &i.target_arch_filter),
            Stmt::VarDecl(v) => (&v.target_os_filter, &v.target_arch_filter),
            Stmt::Test { target_os_filter, target_arch_filter, .. }
            | Stmt::GlobalAsm { target_os_filter, target_arch_filter, .. } => {
                (target_os_filter.as_str(), target_arch_filter.as_str())
            }
            _ => ("", ""),
        }
    }
}

#[derive(Clone, Debug, Default)]
pub struct Program {
    pub is_module: bool,
    pub is_extern_module: bool,
    pub extern_abi: String,
    pub module_name: String,
    pub module_loc: SourceLocation,
    pub declarations: Vec<Stmt>,
}

pub fn resolve_target_os_arch(triple: &str) -> (&'static str, &'static str) {
    let lower = triple.to_ascii_lowercase();
    let os = if lower.is_empty() {
        if cfg!(target_os = "windows") {
            "windows"
        } else if cfg!(target_os = "macos") {
            "macos"
        } else if cfg!(target_os = "freebsd") {
            "freebsd"
        } else {
            "linux"
        }
    } else if lower.contains("windows") || lower.contains("mingw") || lower.contains("msvc") {
        "windows"
    } else if lower.contains("darwin") || lower.contains("macos") {
        "macos"
    } else if lower.contains("freebsd") {
        "freebsd"
    } else {
        "linux"
    };

    let arch = if lower.is_empty() {
        if cfg!(target_arch = "aarch64") {
            "aarch64"
        } else if cfg!(target_arch = "x86") {
            "x86"
        } else if cfg!(target_arch = "riscv64") {
            "riscv64"
        } else {
            "x86_64"
        }
    } else if lower.contains("aarch64") || lower.contains("arm64") {
        "aarch64"
    } else if lower.contains("riscv64") {
        "riscv64"
    } else if lower.starts_with("i386") || lower.starts_with("i686") {
        "x86"
    } else {
        "x86_64"
    };
    (os, arch)
}

pub fn filter_matches(csv: &str, active: &str) -> bool {
    if csv.is_empty() {
        return true;
    }
    csv.split(',')
        .map(|s| s.trim())
        .any(|item| !item.is_empty() && item.eq_ignore_ascii_case(active))
}

pub fn stmt_matches_target(stmt: &Stmt, target_os: &str, target_arch: &str) -> bool {
    let (os_filter, arch_filter) = stmt.target_filters();
    filter_matches(os_filter, target_os) && filter_matches(arch_filter, target_arch)
}
