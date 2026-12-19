use std::collections::{HashMap, HashSet};
use iyal_ast::ast::*;
use iyal_ast::token::SourceLocation;
use iyal_diagnostics::Diagnostic;
use crate::mir::MirModule;
use crate::types::*;

pub fn expr_tag(expr: &Expr) -> u8 {
    match expr {
        Expr::IntLit { .. } => 1,
        Expr::FloatLit { .. } => 2,
        Expr::CharLit { .. } => 3,
        Expr::StringLit { .. } => 4,
        Expr::InterpString { .. } => 5,
        Expr::BoolLit { .. } => 6,
        Expr::NullLit { .. } => 7,
        Expr::This { .. } => 8,
        Expr::Ident { .. } => 9,
        Expr::Unary { .. } => 10,
        Expr::Binary { .. } => 11,
        Expr::Cast { .. } => 12,
        Expr::Call { .. } => 13,
        Expr::Member { .. } => 14,
        Expr::Index { .. } => 15,
        Expr::Slice { .. } => 16,
        Expr::StructLit { .. } => 17,
        Expr::ArrayLit { .. } => 18,
        Expr::TupleLit { .. } => 19,
        Expr::SizeOf { .. } => 20,
        Expr::MacroCall { .. } => 21,
        Expr::Try { .. } => 22,
        Expr::Ternary { .. } => 23,
        Expr::Lambda { .. } => 24,
        Expr::BlockExpr { .. } => 25,
        Expr::IfExpr { .. } => 26,
        Expr::MatchExpr { .. } => 27,
    }
}

pub type ExprKey = (String, usize, usize, u8);
pub type NodeKey = (String, usize, usize);

#[derive(Clone, Debug)]
pub enum CallTarget {
    Direct(String),
    Extern { name: String, link_name: String },
    Indirect,
    ClassCtor { class_key: String, ctor_index: usize },
    Method { receiver_key: String, method_name: String, fn_name: String },
    EnumVariant { enum_key: String, variant_idx: usize },
    Builtin(String),
}

#[derive(Clone, Debug)]
pub struct LambdaLowering {
    pub fn_name: String,
    pub params: Vec<(String, IyalType)>,
    pub return_type: IyalType,
    pub captures: Vec<(String, IyalType)>,
    pub body: BlockStmt,
}

#[derive(Clone, Debug)]
pub struct InlayHintInfo {
    pub filename: String,
    pub line: u32,
    pub column: u32,
    pub label: String,
    pub kind: u8, // 1 = type, 2 = parameter
}

#[derive(Clone, Debug)]
pub struct SymbolDefInfo {
    pub name: String,
    pub kind: String,
    pub detail: String,
    pub loc: SourceLocation,
    pub is_public: bool,
}

#[derive(Clone, Debug)]
pub struct SymbolRefInfo {
    pub name: String,
    pub filename: String,
    pub start_line: u32,
    pub start_col: u32,
    pub end_col: u32,
    pub detail: String,
    pub def_loc: Option<SourceLocation>,
}

#[derive(Clone, Debug, Default)]
pub struct SemaOutput {
    pub diagnostics: Vec<Diagnostic>,
    pub has_errors: bool,

    pub structs: HashMap<String, StructInfo>,
    pub enums: HashMap<String, EnumInfo>,
    pub classes: HashMap<String, ClassInfo>,
    pub interfaces: HashMap<String, InterfaceInfo>,
    pub funcs: HashMap<String, FuncSig>,
    pub func_decls: HashMap<String, FuncDecl>,
    pub ext_method_decls: HashMap<String, (IyalType, FuncDecl)>,
    pub class_decls: HashMap<String, ClassDecl>,
    pub ext_methods: HashMap<String, Vec<MethodSig>>,
    pub globals: HashMap<String, (IyalType, bool, Option<ConstValue>)>,
    pub global_decls: Vec<VarDeclStmt>,
    pub tests: Vec<(String, BlockStmt)>,
    pub global_asms: Vec<(String, bool)>,
    pub imported_modules: HashSet<String>,

    pub expr_types: HashMap<ExprKey, IyalType>,
    pub call_targets: HashMap<NodeKey, CallTarget>,
    pub lambdas: HashMap<NodeKey, LambdaLowering>,
    pub lambda_list: Vec<LambdaLowering>,
    pub var_types: HashMap<NodeKey, IyalType>,

    pub mir: MirModule,

    // LSP metadata
    pub inlay_hints: Vec<InlayHintInfo>,
    pub symbol_defs: Vec<SymbolDefInfo>,
    pub symbol_refs: Vec<SymbolRefInfo>,
    pub loaded_sources: Vec<(String, String)>,
}

impl SemaOutput {
    pub fn get_expr_type(&self, scope: &str, expr: &Expr) -> IyalType {
        let loc = expr.loc();
        let key = (scope.to_string(), loc.offset, loc.length, expr_tag(expr));
        if let Some(t) = self.expr_types.get(&key) {
            return t.clone();
        }
        IyalType::Unknown
    }
}
