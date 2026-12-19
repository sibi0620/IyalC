use std::collections::HashMap;
use iyal_ast::ast::*;

#[derive(Default)]
pub struct AstCloner {
    pub type_subs: HashMap<String, TypeNode>,
}

impl AstCloner {
    pub fn new(type_subs: HashMap<String, TypeNode>) -> Self {
        Self { type_subs }
    }

    pub fn clone_type(&self, ty: &TypeNode) -> TypeNode {
        match ty {
            TypeNode::Primitive { .. } => ty.clone(),
            TypeNode::Named { loc, qualifier, name, type_args } => {
                if qualifier.is_empty() && type_args.is_empty() {
                    if let Some(sub) = self.type_subs.get(name) {
                        let mut cloned = sub.clone();
                        set_type_loc(&mut cloned, loc.clone());
                        return cloned;
                    }
                }
                TypeNode::Named {
                    loc: loc.clone(),
                    qualifier: qualifier.clone(),
                    name: name.clone(),
                    type_args: type_args.iter().map(|a| self.clone_type(a)).collect(),
                }
            }
            TypeNode::Pointer { loc, pointee } => TypeNode::Pointer {
                loc: loc.clone(),
                pointee: Box::new(self.clone_type(pointee)),
            },
            TypeNode::Array { loc, element_type, size, size_expr } => TypeNode::Array {
                loc: loc.clone(),
                element_type: Box::new(self.clone_type(element_type)),
                size: *size,
                size_expr: size_expr.as_ref().map(|e| Box::new(self.clone_expr(e))),
            },
            TypeNode::Slice { loc, element_type } => TypeNode::Slice {
                loc: loc.clone(),
                element_type: Box::new(self.clone_type(element_type)),
            },
            TypeNode::Tuple { loc, elements } => TypeNode::Tuple {
                loc: loc.clone(),
                elements: elements.iter().map(|e| self.clone_type(e)).collect(),
            },
            TypeNode::Func { loc, param_types, return_type } => TypeNode::Func {
                loc: loc.clone(),
                param_types: param_types.iter().map(|p| self.clone_type(p)).collect(),
                return_type: return_type.as_ref().map(|r| Box::new(self.clone_type(r))),
            },
        }
    }

    pub fn clone_expr(&self, expr: &Expr) -> Expr {
        match expr {
            Expr::IntLit { .. }
            | Expr::FloatLit { .. }
            | Expr::CharLit { .. }
            | Expr::StringLit { .. }
            | Expr::BoolLit { .. }
            | Expr::NullLit { .. }
            | Expr::This { .. } => expr.clone(),
            Expr::InterpString { loc, literals, exprs } => Expr::InterpString {
                loc: loc.clone(),
                literals: literals.clone(),
                exprs: exprs.iter().map(|e| self.clone_expr(e)).collect(),
            },
            Expr::Ident { loc, name, type_args } => {
                if type_args.is_empty() {
                    if let Some(TypeNode::Named { qualifier: _, name: sub_name, type_args: sub_args, .. }) =
                        self.type_subs.get(name)
                    {
                        return Expr::Ident {
                            loc: loc.clone(),
                            name: sub_name.clone(),
                            type_args: sub_args.clone(),
                        };
                    }
                }
                Expr::Ident {
                    loc: loc.clone(),
                    name: name.clone(),
                    type_args: type_args.iter().map(|t| self.clone_type(t)).collect(),
                }
            }
            Expr::Unary { loc, op, operand } => Expr::Unary {
                loc: loc.clone(),
                op: *op,
                operand: Box::new(self.clone_expr(operand)),
            },
            Expr::Binary { loc, op, lhs, rhs } => Expr::Binary {
                loc: loc.clone(),
                op: *op,
                lhs: Box::new(self.clone_expr(lhs)),
                rhs: Box::new(self.clone_expr(rhs)),
            },
            Expr::Cast { loc, expr, target_type } => Expr::Cast {
                loc: loc.clone(),
                expr: Box::new(self.clone_expr(expr)),
                target_type: self.clone_type(target_type),
            },
            Expr::Call { loc, callee, args, arg_names } => Expr::Call {
                loc: loc.clone(),
                callee: Box::new(self.clone_expr(callee)),
                args: args.iter().map(|a| self.clone_expr(a)).collect(),
                arg_names: arg_names.clone(),
            },
            Expr::Member { loc, object, member, type_args } => Expr::Member {
                loc: loc.clone(),
                object: Box::new(self.clone_expr(object)),
                member: member.clone(),
                type_args: type_args.iter().map(|t| self.clone_type(t)).collect(),
            },
            Expr::Index { loc, array, index } => Expr::Index {
                loc: loc.clone(),
                array: Box::new(self.clone_expr(array)),
                index: Box::new(self.clone_expr(index)),
            },
            Expr::Slice { loc, target, start, end } => Expr::Slice {
                loc: loc.clone(),
                target: Box::new(self.clone_expr(target)),
                start: start.as_ref().map(|s| Box::new(self.clone_expr(s))),
                end: end.as_ref().map(|e| Box::new(self.clone_expr(e))),
            },
            Expr::StructLit { loc, qualifier, type_name, type_args, fields } => Expr::StructLit {
                loc: loc.clone(),
                qualifier: qualifier.clone(),
                type_name: type_name.clone(),
                type_args: type_args.iter().map(|t| self.clone_type(t)).collect(),
                fields: fields
                    .iter()
                    .map(|f| FieldInit {
                        loc: f.loc.clone(),
                        name: f.name.clone(),
                        value: self.clone_expr(&f.value),
                    })
                    .collect(),
            },
            Expr::ArrayLit { loc, elements, repeat_count } => Expr::ArrayLit {
                loc: loc.clone(),
                elements: elements.iter().map(|e| self.clone_expr(e)).collect(),
                repeat_count: repeat_count.as_ref().map(|r| Box::new(self.clone_expr(r))),
            },
            Expr::TupleLit { loc, elements } => Expr::TupleLit {
                loc: loc.clone(),
                elements: elements.iter().map(|e| self.clone_expr(e)).collect(),
            },
            Expr::SizeOf { loc, target_type } => Expr::SizeOf {
                loc: loc.clone(),
                target_type: self.clone_type(target_type),
            },
            Expr::MacroCall { loc, name, args, type_args } => Expr::MacroCall {
                loc: loc.clone(),
                name: name.clone(),
                args: args.iter().map(|a| self.clone_expr(a)).collect(),
                type_args: type_args.iter().map(|t| self.clone_type(t)).collect(),
            },
            Expr::Try { loc, expr } => Expr::Try {
                loc: loc.clone(),
                expr: Box::new(self.clone_expr(expr)),
            },
            Expr::Ternary { loc, cond, then_expr, else_expr } => Expr::Ternary {
                loc: loc.clone(),
                cond: Box::new(self.clone_expr(cond)),
                then_expr: Box::new(self.clone_expr(then_expr)),
                else_expr: Box::new(self.clone_expr(else_expr)),
            },
            Expr::Lambda { loc, params, return_type, body } => Expr::Lambda {
                loc: loc.clone(),
                params: params
                    .iter()
                    .map(|(n, t)| (n.clone(), t.as_ref().map(|ty| self.clone_type(ty))))
                    .collect(),
                return_type: return_type.as_ref().map(|r| self.clone_type(r)),
                body: Box::new(self.clone_block(body)),
            },
            Expr::BlockExpr { loc, block } => Expr::BlockExpr {
                loc: loc.clone(),
                block: Box::new(self.clone_block(block)),
            },
            Expr::IfExpr { loc, if_stmt } => Expr::IfExpr {
                loc: loc.clone(),
                if_stmt: Box::new(self.clone_if_stmt(if_stmt)),
            },
            Expr::MatchExpr { loc, match_stmt } => Expr::MatchExpr {
                loc: loc.clone(),
                match_stmt: Box::new(self.clone_match_stmt(match_stmt)),
            },
        }
    }

    pub fn clone_block(&self, b: &BlockStmt) -> BlockStmt {
        BlockStmt {
            loc: b.loc.clone(),
            statements: b.statements.iter().map(|s| self.clone_stmt(s)).collect(),
            tail_expr: b.tail_expr.as_ref().map(|t| Box::new(self.clone_expr(t))),
        }
    }

    pub fn clone_if_stmt(&self, s: &IfStmt) -> IfStmt {
        IfStmt {
            loc: s.loc.clone(),
            if_branch: self.clone_if_branch(&s.if_branch),
            else_if_branches: s.else_if_branches.iter().map(|b| self.clone_if_branch(b)).collect(),
            else_branch: s.else_branch.as_ref().map(|b| self.clone_block(b)),
        }
    }

    fn clone_if_branch(&self, b: &IfBranch) -> IfBranch {
        IfBranch {
            loc: b.loc.clone(),
            condition: self.clone_expr(&b.condition),
            body: self.clone_block(&b.body),
            let_pattern: b.let_pattern.as_ref().map(|p| self.clone_expr(p)),
        }
    }

    pub fn clone_match_stmt(&self, m: &MatchStmt) -> MatchStmt {
        MatchStmt {
            loc: m.loc.clone(),
            scrutinee: self.clone_expr(&m.scrutinee),
            arms: m
                .arms
                .iter()
                .map(|a| MatchArm {
                    loc: a.loc.clone(),
                    pattern: self.clone_expr(&a.pattern),
                    extra_patterns: a.extra_patterns.iter().map(|p| self.clone_expr(p)).collect(),
                    range_end: a.range_end.as_ref().map(|r| self.clone_expr(r)),
                    range_inclusive: a.range_inclusive,
                    binding_name: a.binding_name.clone(),
                    guard: a.guard.as_ref().map(|g| self.clone_expr(g)),
                    body: self.clone_block(&a.body),
                })
                .collect(),
            default_arm: m.default_arm.as_ref().map(|d| self.clone_block(d)),
        }
    }

    pub fn clone_stmt(&self, s: &Stmt) -> Stmt {
        match s {
            Stmt::Block(b) => Stmt::Block(self.clone_block(b)),
            Stmt::VarDecl(v) => Stmt::VarDecl(VarDeclStmt {
                loc: v.loc.clone(),
                is_const: v.is_const,
                is_mutable: v.is_mutable,
                is_public: v.is_public,
                name: v.name.clone(),
                type_annotation: v.type_annotation.as_ref().map(|t| self.clone_type(t)),
                initializer: self.clone_expr(&v.initializer),
                target_os_filter: v.target_os_filter.clone(),
                target_arch_filter: v.target_arch_filter.clone(),
            }),
            Stmt::DestructureDecl { loc, is_tuple, bindings, initializer } => Stmt::DestructureDecl {
                loc: loc.clone(),
                is_tuple: *is_tuple,
                bindings: bindings.clone(),
                initializer: self.clone_expr(initializer),
            },
            Stmt::Assign { loc, target, value, op } => Stmt::Assign {
                loc: loc.clone(),
                target: self.clone_expr(target),
                value: self.clone_expr(value),
                op: *op,
            },
            Stmt::Expr(loc, e) => Stmt::Expr(loc.clone(), self.clone_expr(e)),
            Stmt::Defer { loc, action, on_error_only } => Stmt::Defer {
                loc: loc.clone(),
                action: Box::new(self.clone_stmt(action)),
                on_error_only: *on_error_only,
            },
            Stmt::LetElse { loc, pattern, scrutinee, else_block } => Stmt::LetElse {
                loc: loc.clone(),
                pattern: self.clone_expr(pattern),
                scrutinee: self.clone_expr(scrutinee),
                else_block: else_block.as_ref().map(|b| self.clone_block(b)),
            },
            Stmt::If(i) => Stmt::If(self.clone_if_stmt(i)),
            Stmt::While { loc, label, condition, let_pattern, body } => Stmt::While {
                loc: loc.clone(),
                label: label.clone(),
                condition: self.clone_expr(condition),
                let_pattern: let_pattern.as_ref().map(|p| self.clone_expr(p)),
                body: self.clone_block(body),
            },
            Stmt::DoWhile { loc, label, body, condition } => Stmt::DoWhile {
                loc: loc.clone(),
                label: label.clone(),
                body: self.clone_block(body),
                condition: self.clone_expr(condition),
            },
            Stmt::For { loc, label, init, condition, step, body } => Stmt::For {
                loc: loc.clone(),
                label: label.clone(),
                init: init.as_ref().map(|i| Box::new(self.clone_stmt(i))),
                condition: condition.as_ref().map(|c| self.clone_expr(c)),
                step: step.as_ref().map(|st| Box::new(self.clone_stmt(st))),
                body: self.clone_block(body),
            },
            Stmt::Foreach { loc, label, var_name, var_names, var_locs, collection, range_end, range_inclusive, body } => {
                Stmt::Foreach {
                    loc: loc.clone(),
                    label: label.clone(),
                    var_name: var_name.clone(),
                    var_names: var_names.clone(),
                    var_locs: var_locs.clone(),
                    collection: self.clone_expr(collection),
                    range_end: range_end.as_ref().map(|r| self.clone_expr(r)),
                    range_inclusive: *range_inclusive,
                    body: self.clone_block(body),
                }
            }
            Stmt::Match(m) => Stmt::Match(self.clone_match_stmt(m)),
            Stmt::Return { loc, value } => Stmt::Return {
                loc: loc.clone(),
                value: value.as_ref().map(|v| self.clone_expr(v)),
            },
            Stmt::Break { .. } | Stmt::Continue { .. } => s.clone(),
            Stmt::Func(f) => Stmt::Func(self.clone_func(f, &f.name)),
            Stmt::Struct(st) => Stmt::Struct(self.clone_struct(st, &st.name)),
            Stmt::Enum(e) => Stmt::Enum(self.clone_enum(e, &e.name)),
            Stmt::Class(c) => Stmt::Class(self.clone_class(c, &c.name)),
            Stmt::TypeAlias(t) => Stmt::TypeAlias(TypeAliasDecl {
                loc: t.loc.clone(),
                name: t.name.clone(),
                type_params: Vec::new(),
                type_param_bounds: HashMap::new(),
                target_type: self.clone_type(&t.target_type),
                is_public: t.is_public,
                target_os_filter: t.target_os_filter.clone(),
                target_arch_filter: t.target_arch_filter.clone(),
            }),
            _ => s.clone(),
        }
    }

    pub fn clone_param(&self, p: &Param) -> Param {
        Param {
            loc: p.loc.clone(),
            name: p.name.clone(),
            param_type: self.clone_type(&p.param_type),
            default_value: p.default_value.as_ref().map(|d| self.clone_expr(d)),
        }
    }

    pub fn clone_func(&self, f: &FuncDecl, new_name: &str) -> FuncDecl {
        FuncDecl {
            loc: f.loc.clone(),
            name: new_name.to_string(),
            type_params: Vec::new(),
            type_param_bounds: HashMap::new(),
            params: f.params.iter().map(|p| self.clone_param(p)).collect(),
            return_type: f.return_type.as_ref().map(|r| self.clone_type(r)),
            body: self.clone_block(&f.body),
            is_public: f.is_public,
            is_inline: f.is_inline,
            is_noinline: f.is_noinline,
            is_export_c: f.is_export_c,
            is_naked: f.is_naked,
            is_const: f.is_const,
            target_os_filter: f.target_os_filter.clone(),
            target_arch_filter: f.target_arch_filter.clone(),
        }
    }

    pub fn clone_struct(&self, s: &StructDecl, new_name: &str) -> StructDecl {
        StructDecl {
            loc: s.loc.clone(),
            name: new_name.to_string(),
            type_params: Vec::new(),
            type_param_bounds: HashMap::new(),
            fields: s
                .fields
                .iter()
                .map(|f| FieldDecl {
                    loc: f.loc.clone(),
                    name: f.name.clone(),
                    field_type: self.clone_type(&f.field_type),
                    default_value: f.default_value.as_ref().map(|d| self.clone_expr(d)),
                    is_public: f.is_public,
                })
                .collect(),
            is_public: s.is_public,
            is_packed: s.is_packed,
            alignment: s.alignment,
            target_os_filter: s.target_os_filter.clone(),
            target_arch_filter: s.target_arch_filter.clone(),
        }
    }

    pub fn clone_enum(&self, e: &EnumDecl, new_name: &str) -> EnumDecl {
        EnumDecl {
            loc: e.loc.clone(),
            name: new_name.to_string(),
            type_params: Vec::new(),
            type_param_bounds: HashMap::new(),
            variants: e
                .variants
                .iter()
                .map(|v| EnumVariant {
                    loc: v.loc.clone(),
                    name: v.name.clone(),
                    has_value: v.has_value,
                    explicit_value: v.explicit_value,
                    payload_type: v.payload_type.as_ref().map(|t| self.clone_type(t)),
                })
                .collect(),
            is_public: e.is_public,
            target_os_filter: e.target_os_filter.clone(),
            target_arch_filter: e.target_arch_filter.clone(),
        }
    }

    pub fn clone_class(&self, c: &ClassDecl, new_name: &str) -> ClassDecl {
        ClassDecl {
            loc: c.loc.clone(),
            name: new_name.to_string(),
            type_params: Vec::new(),
            type_param_bounds: HashMap::new(),
            interfaces: c.interfaces.clone(),
            fields: c
                .fields
                .iter()
                .map(|f| FieldDecl {
                    loc: f.loc.clone(),
                    name: f.name.clone(),
                    field_type: self.clone_type(&f.field_type),
                    default_value: f.default_value.as_ref().map(|d| self.clone_expr(d)),
                    is_public: f.is_public,
                })
                .collect(),
            constructors: c
                .constructors
                .iter()
                .map(|ctor| ConstructorDecl {
                    loc: ctor.loc.clone(),
                    params: ctor.params.iter().map(|p| self.clone_param(p)).collect(),
                    body: self.clone_block(&ctor.body),
                    is_public: ctor.is_public,
                })
                .collect(),
            has_destructor: c.has_destructor,
            destructor_loc: c.destructor_loc.clone(),
            destructor: c.destructor.as_ref().map(|d| self.clone_block(d)),
            methods: c.methods.iter().map(|m| self.clone_func(m, &m.name)).collect(),
            is_public: c.is_public,
            is_packed: c.is_packed,
            alignment: c.alignment,
            target_os_filter: c.target_os_filter.clone(),
            target_arch_filter: c.target_arch_filter.clone(),
        }
    }
}

fn set_type_loc(ty: &mut TypeNode, new_loc: iyal_ast::token::SourceLocation) {
    match ty {
        TypeNode::Primitive { loc, .. }
        | TypeNode::Named { loc, .. }
        | TypeNode::Pointer { loc, .. }
        | TypeNode::Array { loc, .. }
        | TypeNode::Slice { loc, .. }
        | TypeNode::Tuple { loc, .. }
        | TypeNode::Func { loc, .. } => *loc = new_loc,
    }
}
