use std::collections::HashMap;
use std::fmt;
use iyal_ast::ast::{FuncDecl, TypeNode};
use iyal_ast::token::TokenKind;

#[derive(Clone, Debug, PartialEq, Eq, Hash)]
pub enum IyalType {
    Void,
    Bool,
    Char,
    I8,
    I16,
    I32,
    I64,
    U8,
    U16,
    U32,
    U64,
    Isize,
    Usize,
    F32,
    F64,
    String,
    Null,
    Unknown,
    V4f32,
    V4f64,
    V4i32,
    Pointer(Box<IyalType>),
    Array {
        elem: Box<IyalType>,
        size: u64,
    },
    Slice(Box<IyalType>),
    Tuple(Vec<IyalType>),
    Struct {
        name: String,
        type_args: Vec<IyalType>,
    },
    Enum {
        name: String,
        type_args: Vec<IyalType>,
    },
    Class {
        name: String,
        type_args: Vec<IyalType>,
    },
    Interface(String),
    Function {
        params: Vec<IyalType>,
        return_type: Box<IyalType>,
    },
    GenericParam(String),
}

impl IyalType {
    pub fn from_token_kind(kind: TokenKind) -> Option<Self> {
        match kind {
            TokenKind::KwVerumai | TokenKind::KwInmai => Some(IyalType::Void),
            TokenKind::KwBoolium => Some(IyalType::Bool),
            TokenKind::KwEzhuthu => Some(IyalType::Char),
            TokenKind::KwEn8 => Some(IyalType::I8),
            TokenKind::KwEn16 => Some(IyalType::I16),
            TokenKind::KwEn32 => Some(IyalType::I32),
            TokenKind::KwEn64 => Some(IyalType::I64),
            TokenKind::KwUen8 => Some(IyalType::U8),
            TokenKind::KwUen16 => Some(IyalType::U16),
            TokenKind::KwUen32 => Some(IyalType::U32),
            TokenKind::KwUen64 => Some(IyalType::U64),
            TokenKind::KwAlavu => Some(IyalType::Isize),
            TokenKind::KwUalavu => Some(IyalType::Usize),
            TokenKind::KwThasam32 => Some(IyalType::F32),
            TokenKind::KwThasam64 => Some(IyalType::F64),
            TokenKind::KwSorgal => Some(IyalType::String),
            TokenKind::KwV4f32 => Some(IyalType::V4f32),
            TokenKind::KwV4f64 => Some(IyalType::V4f64),
            TokenKind::KwV4i32 => Some(IyalType::V4i32),
            _ => None,
        }
    }

    pub fn is_void(&self) -> bool {
        matches!(self, IyalType::Void)
    }

    pub fn is_unknown(&self) -> bool {
        matches!(self, IyalType::Unknown)
    }

    pub fn is_integer(&self) -> bool {
        matches!(
            self,
            IyalType::I8
                | IyalType::I16
                | IyalType::I32
                | IyalType::I64
                | IyalType::U8
                | IyalType::U16
                | IyalType::U32
                | IyalType::U64
                | IyalType::Isize
                | IyalType::Usize
        )
    }

    pub fn is_signed_int(&self) -> bool {
        matches!(
            self,
            IyalType::I8 | IyalType::I16 | IyalType::I32 | IyalType::I64 | IyalType::Isize
        )
    }

    pub fn is_unsigned_int(&self) -> bool {
        matches!(
            self,
            IyalType::U8 | IyalType::U16 | IyalType::U32 | IyalType::U64 | IyalType::Usize
        )
    }

    pub fn is_float(&self) -> bool {
        matches!(self, IyalType::F32 | IyalType::F64)
    }

    pub fn is_numeric(&self) -> bool {
        self.is_integer() || self.is_float()
    }

    pub fn is_simd(&self) -> bool {
        matches!(self, IyalType::V4f32 | IyalType::V4f64 | IyalType::V4i32)
    }

    pub fn simd_lanes(&self) -> usize {
        match self {
            IyalType::V4f32 | IyalType::V4f64 | IyalType::V4i32 => 4,
            _ => 0,
        }
    }

    pub fn simd_lane_type(&self) -> Option<IyalType> {
        match self {
            IyalType::V4f32 => Some(IyalType::F32),
            IyalType::V4f64 => Some(IyalType::F64),
            IyalType::V4i32 => Some(IyalType::I32),
            _ => None,
        }
    }

    pub fn is_pointer(&self) -> bool {
        matches!(self, IyalType::Pointer(_))
    }

    pub fn pointee(&self) -> Option<&IyalType> {
        match self {
            IyalType::Pointer(inner) => Some(inner),
            _ => None,
        }
    }

    pub fn is_enum(&self) -> bool {
        matches!(self, IyalType::Enum { .. })
    }

    pub fn bit_width(&self, ptr_bits: u32) -> u32 {
        match self {
            IyalType::Void => 0,
            IyalType::Bool => 1,
            IyalType::Char | IyalType::I8 | IyalType::U8 => 8,
            IyalType::I16 | IyalType::U16 => 16,
            IyalType::I32 | IyalType::U32 | IyalType::F32 => 32,
            IyalType::I64 | IyalType::U64 | IyalType::F64 => 64,
            IyalType::Isize | IyalType::Usize | IyalType::Pointer(_) | IyalType::Null | IyalType::Function { .. } | IyalType::Class { .. } => ptr_bits,
            IyalType::V4f32 | IyalType::V4i32 => 128,
            IyalType::V4f64 => 256,
            _ => ptr_bits,
        }
    }

    pub fn display_name(&self) -> String {
        match self {
            IyalType::Void => "verumai".into(),
            IyalType::Bool => "boolium".into(),
            IyalType::Char => "ezhuthu".into(),
            IyalType::I8 => "en8".into(),
            IyalType::I16 => "en16".into(),
            IyalType::I32 => "en32".into(),
            IyalType::I64 => "en64".into(),
            IyalType::U8 => "uen8".into(),
            IyalType::U16 => "uen16".into(),
            IyalType::U32 => "uen32".into(),
            IyalType::U64 => "uen64".into(),
            IyalType::Isize => "alavu".into(),
            IyalType::Usize => "ualavu".into(),
            IyalType::F32 => "thasam32".into(),
            IyalType::F64 => "thasam64".into(),
            IyalType::String => "sorgal".into(),
            IyalType::Null => "inmai".into(),
            IyalType::Unknown => "<unknown>".into(),
            IyalType::V4f32 => "v4f32".into(),
            IyalType::V4f64 => "v4f64".into(),
            IyalType::V4i32 => "v4i32".into(),
            IyalType::Pointer(p) => format!("^{}", p.display_name()),
            IyalType::Array { elem, size } => format!("[{}; {}]", elem.display_name(), size),
            IyalType::Slice(elem) => format!("[]{}", elem.display_name()),
            IyalType::Tuple(elems) => {
                let parts: Vec<String> = elems.iter().map(|e| e.display_name()).collect();
                format!("({})", parts.join(", "))
            }
            IyalType::Struct { name, type_args }
            | IyalType::Enum { name, type_args }
            | IyalType::Class { name, type_args } => {
                if type_args.is_empty() {
                    name.clone()
                } else {
                    let args: Vec<String> = type_args.iter().map(|a| a.display_name()).collect();
                    format!("{}<{}>", name, args.join(", "))
                }
            }
            IyalType::Interface(name) | IyalType::GenericParam(name) => name.clone(),
            IyalType::Function { params, return_type } => {
                let p: Vec<String> = params.iter().map(|t| t.display_name()).collect();
                format!("seyal({}) : {}", p.join(", "), return_type.display_name())
            }
        }
    }

    pub fn mangled_name(&self) -> String {
        match self {
            IyalType::Void => "void".into(),
            IyalType::Bool => "bool".into(),
            IyalType::Char => "char".into(),
            IyalType::I8 => "en8".into(),
            IyalType::I16 => "en16".into(),
            IyalType::I32 => "en32".into(),
            IyalType::I64 => "en64".into(),
            IyalType::U8 => "uen8".into(),
            IyalType::U16 => "uen16".into(),
            IyalType::U32 => "uen32".into(),
            IyalType::U64 => "uen64".into(),
            IyalType::Isize => "alavu".into(),
            IyalType::Usize => "ualavu".into(),
            IyalType::F32 => "thasam32".into(),
            IyalType::F64 => "thasam64".into(),
            IyalType::String => "sorgal".into(),
            IyalType::Null => "inmai".into(),
            IyalType::Unknown => "unk".into(),
            IyalType::V4f32 => "v4f32".into(),
            IyalType::V4f64 => "v4f64".into(),
            IyalType::V4i32 => "v4i32".into(),
            IyalType::Pointer(p) => format!("ptr_{}", p.mangled_name()),
            IyalType::Array { elem, size } => format!("arr{}_{}", size, elem.mangled_name()),
            IyalType::Slice(elem) => format!("slice_{}", elem.mangled_name()),
            IyalType::Tuple(elems) => {
                let p: Vec<String> = elems.iter().map(|e| e.mangled_name()).collect();
                format!("tup_{}", p.join("_"))
            }
            IyalType::Struct { name, type_args }
            | IyalType::Enum { name, type_args }
            | IyalType::Class { name, type_args } => canonical_inst_name(name, type_args),
            IyalType::Interface(name) | IyalType::GenericParam(name) => sanitize_ident(name),
            IyalType::Function { params, return_type } => {
                let p: Vec<String> = params.iter().map(|t| t.mangled_name()).collect();
                format!("fn_{}_ret_{}", p.join("_"), return_type.mangled_name())
            }
        }
    }

    pub fn canonical_struct_key(&self) -> Option<String> {
        match self {
            IyalType::Struct { name, type_args } => Some(canonical_inst_name(name, type_args)),
            _ => None,
        }
    }

    pub fn canonical_enum_key(&self) -> Option<String> {
        match self {
            IyalType::Enum { name, type_args } => Some(canonical_inst_name(name, type_args)),
            _ => None,
        }
    }

    pub fn canonical_class_key(&self) -> Option<String> {
        match self {
            IyalType::Class { name, type_args } => Some(canonical_inst_name(name, type_args)),
            _ => None,
        }
    }

    pub fn substitute(&self, map: &HashMap<String, IyalType>) -> IyalType {
        match self {
            IyalType::GenericParam(name) => map.get(name).cloned().unwrap_or_else(|| self.clone()),
            IyalType::Pointer(p) => IyalType::Pointer(Box::new(p.substitute(map))),
            IyalType::Array { elem, size } => IyalType::Array {
                elem: Box::new(elem.substitute(map)),
                size: *size,
            },
            IyalType::Slice(elem) => IyalType::Slice(Box::new(elem.substitute(map))),
            IyalType::Tuple(elems) => {
                IyalType::Tuple(elems.iter().map(|e| e.substitute(map)).collect())
            }
            IyalType::Struct { name, type_args } => IyalType::Struct {
                name: name.clone(),
                type_args: type_args.iter().map(|a| a.substitute(map)).collect(),
            },
            IyalType::Enum { name, type_args } => IyalType::Enum {
                name: name.clone(),
                type_args: type_args.iter().map(|a| a.substitute(map)).collect(),
            },
            IyalType::Class { name, type_args } => IyalType::Class {
                name: name.clone(),
                type_args: type_args.iter().map(|a| a.substitute(map)).collect(),
            },
            IyalType::Function { params, return_type } => IyalType::Function {
                params: params.iter().map(|p| p.substitute(map)).collect(),
                return_type: Box::new(return_type.substitute(map)),
            },
            _ => self.clone(),
        }
    }

    pub fn is_compatible_with(&self, expected: &IyalType) -> bool {
        if self == expected || self.is_unknown() || expected.is_unknown() {
            return true;
        }
        match (self, expected) {
            (IyalType::Null, IyalType::Pointer(_))
            | (IyalType::Null, IyalType::Class { .. })
            | (IyalType::Null, IyalType::Function { .. })
            | (IyalType::Pointer(_), IyalType::Null) => true,
            (IyalType::Pointer(a), IyalType::Pointer(b)) => {
                **a == IyalType::Void || **b == IyalType::Void || a.is_compatible_with(b)
            }
            (IyalType::Pointer(a), IyalType::Class { .. })
            | (IyalType::Class { .. }, IyalType::Pointer(a)) => **a == IyalType::Void,
            (IyalType::Array { elem: ea, size: sa }, IyalType::Array { elem: eb, size: sb }) => {
                sa == sb && ea.is_compatible_with(eb)
            }
            (IyalType::Array { elem: ea, .. }, IyalType::Slice(eb)) => ea.is_compatible_with(eb),
            (IyalType::Slice(ea), IyalType::Slice(eb)) => ea.is_compatible_with(eb),
            (IyalType::Tuple(a), IyalType::Tuple(b)) => {
                a.len() == b.len() && a.iter().zip(b.iter()).all(|(x, y)| x.is_compatible_with(y))
            }
            (
                IyalType::Function { params: pa, return_type: ra },
                IyalType::Function { params: pb, return_type: rb },
            ) => {
                pa.len() == pb.len()
                    && pa.iter().zip(pb.iter()).all(|(x, y)| x.is_compatible_with(y))
                    && ra.is_compatible_with(rb)
            }
            (IyalType::Struct { name: na, type_args: ta }, IyalType::Struct { name: nb, type_args: tb })
            | (IyalType::Enum { name: na, type_args: ta }, IyalType::Enum { name: nb, type_args: tb })
            | (IyalType::Class { name: na, type_args: ta }, IyalType::Class { name: nb, type_args: tb }) => {
                na == nb
                    && ta.len() == tb.len()
                    && ta.iter().zip(tb.iter()).all(|(x, y)| x.is_compatible_with(y))
            }
            (IyalType::Class { .. }, IyalType::Interface(_)) => true,
            _ => false,
        }
    }
}

impl fmt::Display for IyalType {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.display_name())
    }
}

pub fn sanitize_ident(s: &str) -> String {
    s.chars()
        .map(|c| if c.is_ascii_alphanumeric() || c == '_' { c } else { '_' })
        .collect()
}

pub fn canonical_inst_name(base: &str, type_args: &[IyalType]) -> String {
    if type_args.is_empty() {
        base.to_string()
    } else {
        let parts: Vec<String> = type_args.iter().map(|t| t.mangled_name()).collect();
        format!("{}__{}", base, parts.join("__"))
    }
}

pub fn type_to_ast_node(ty: &IyalType, loc: iyal_ast::token::SourceLocation) -> TypeNode {
    match ty {
        IyalType::Void => TypeNode::Primitive { loc, kind: TokenKind::KwVerumai },
        IyalType::Bool => TypeNode::Primitive { loc, kind: TokenKind::KwBoolium },
        IyalType::Char => TypeNode::Primitive { loc, kind: TokenKind::KwEzhuthu },
        IyalType::I8 => TypeNode::Primitive { loc, kind: TokenKind::KwEn8 },
        IyalType::I16 => TypeNode::Primitive { loc, kind: TokenKind::KwEn16 },
        IyalType::I32 => TypeNode::Primitive { loc, kind: TokenKind::KwEn32 },
        IyalType::I64 => TypeNode::Primitive { loc, kind: TokenKind::KwEn64 },
        IyalType::U8 => TypeNode::Primitive { loc, kind: TokenKind::KwUen8 },
        IyalType::U16 => TypeNode::Primitive { loc, kind: TokenKind::KwUen16 },
        IyalType::U32 => TypeNode::Primitive { loc, kind: TokenKind::KwUen32 },
        IyalType::U64 => TypeNode::Primitive { loc, kind: TokenKind::KwUen64 },
        IyalType::Isize => TypeNode::Primitive { loc, kind: TokenKind::KwAlavu },
        IyalType::Usize => TypeNode::Primitive { loc, kind: TokenKind::KwUalavu },
        IyalType::F32 => TypeNode::Primitive { loc, kind: TokenKind::KwThasam32 },
        IyalType::F64 => TypeNode::Primitive { loc, kind: TokenKind::KwThasam64 },
        IyalType::String => TypeNode::Primitive { loc, kind: TokenKind::KwSorgal },
        IyalType::V4f32 => TypeNode::Primitive { loc, kind: TokenKind::KwV4f32 },
        IyalType::V4f64 => TypeNode::Primitive { loc, kind: TokenKind::KwV4f64 },
        IyalType::V4i32 => TypeNode::Primitive { loc, kind: TokenKind::KwV4i32 },
        IyalType::Pointer(p) => TypeNode::Pointer {
            loc: loc.clone(),
            pointee: Box::new(type_to_ast_node(p, loc)),
        },
        IyalType::Array { elem, size } => TypeNode::Array {
            loc: loc.clone(),
            element_type: Box::new(type_to_ast_node(elem, loc)),
            size: *size,
            size_expr: None,
        },
        IyalType::Slice(elem) => TypeNode::Slice {
            loc: loc.clone(),
            element_type: Box::new(type_to_ast_node(elem, loc)),
        },
        IyalType::Tuple(elems) => TypeNode::Tuple {
            loc: loc.clone(),
            elements: elems.iter().map(|e| type_to_ast_node(e, loc.clone())).collect(),
        },
        IyalType::Struct { name, type_args }
        | IyalType::Enum { name, type_args }
        | IyalType::Class { name, type_args } => TypeNode::Named {
            loc: loc.clone(),
            qualifier: String::new(),
            name: name.clone(),
            type_args: type_args
                .iter()
                .map(|a| type_to_ast_node(a, loc.clone()))
                .collect(),
        },
        IyalType::Interface(name) | IyalType::GenericParam(name) => TypeNode::Named {
            loc,
            qualifier: String::new(),
            name: name.clone(),
            type_args: Vec::new(),
        },
        IyalType::Function { params, return_type } => TypeNode::Func {
            loc: loc.clone(),
            param_types: params.iter().map(|p| type_to_ast_node(p, loc.clone())).collect(),
            return_type: Some(Box::new(type_to_ast_node(return_type, loc))),
        },
        _ => TypeNode::Primitive { loc, kind: TokenKind::KwEn64 },
    }
}

#[derive(Clone, Debug)]
pub struct ResolvedField {
    pub name: String,
    pub field_type: IyalType,
    pub is_public: bool,
    pub has_default: bool,
    pub default_expr: Option<iyal_ast::ast::Expr>,
}

#[derive(Clone, Debug)]
pub struct StructInfo {
    pub name: String,
    pub fields: Vec<ResolvedField>,
    pub is_packed: bool,
    pub alignment: u32,
    pub is_public: bool,
    pub type_args: Vec<IyalType>,
}

impl StructInfo {
    pub fn field_index(&self, name: &str) -> Option<usize> {
        self.fields.iter().position(|f| f.name == name)
    }
    pub fn field(&self, name: &str) -> Option<&ResolvedField> {
        self.fields.iter().find(|f| f.name == name)
    }
}

#[derive(Clone, Debug)]
pub struct ResolvedVariant {
    pub name: String,
    pub value: i64,
    pub payload_type: Option<IyalType>,
}

#[derive(Clone, Debug)]
pub struct EnumInfo {
    pub name: String,
    pub variants: Vec<ResolvedVariant>,
    pub is_tagged_union: bool,
    pub is_public: bool,
    pub type_args: Vec<IyalType>,
}

impl EnumInfo {
    pub fn variant(&self, name: &str) -> Option<(usize, &ResolvedVariant)> {
        self.variants.iter().enumerate().find(|(_, v)| v.name == name)
    }
}

#[derive(Clone, Debug)]
pub struct MethodSig {
    pub name: String,
    pub func_type: IyalType,
    pub is_public: bool,
    pub param_names: Vec<String>,
    pub default_count: usize,
    pub decl: FuncDecl,
}

#[derive(Clone, Debug)]
pub struct ClassInfo {
    pub name: String,
    pub fields: Vec<ResolvedField>,
    pub methods: Vec<MethodSig>,
    pub has_destructor: bool,
    pub interfaces: Vec<String>,
    pub is_packed: bool,
    pub alignment: u32,
    pub is_public: bool,
    pub type_args: Vec<IyalType>,
}

impl ClassInfo {
    pub fn field_index(&self, name: &str) -> Option<usize> {
        self.fields.iter().position(|f| f.name == name)
    }
}

#[derive(Clone, Debug)]
pub struct InterfaceInfo {
    pub name: String,
    pub methods: Vec<MethodSig>,
    pub is_public: bool,
}

#[derive(Clone, Debug)]
pub struct FuncSig {
    pub name: String,
    pub func_type: IyalType,
    pub param_names: Vec<String>,
    pub defaults: Vec<Option<iyal_ast::ast::Expr>>,
    pub is_public: bool,
    pub is_extern: bool,
    pub is_variadic: bool,
    pub link_name: String,
    pub abi: String,
    pub is_inline: bool,
    pub is_noinline: bool,
    pub is_export_c: bool,
    pub is_naked: bool,
    pub is_const: bool,
}

#[derive(Clone, Debug)]
pub enum ConstValue {
    Int(i64),
    UInt(u64),
    Float(f64),
    Bool(bool),
    Char(char),
    Str(String),
}
