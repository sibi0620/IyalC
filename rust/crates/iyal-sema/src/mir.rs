use std::collections::{HashMap, HashSet, VecDeque};
use iyal_ast::ast::*;
use iyal_ast::token::TokenKind;

#[derive(Clone, Debug)]
pub enum MirOperand {
    Local(usize),
    ConstInt(i64),
    ConstFloat(f64),
    ConstBool(bool),
    ConstString(String),
    Unit,
}

#[derive(Clone, Debug)]
pub enum MirRvalue {
    Use(MirOperand),
    Unary { op: TokenKind, operand: MirOperand },
    Binary { op: TokenKind, lhs: MirOperand, rhs: MirOperand },
    Call { callee: String, args: Vec<MirOperand> },
    Aggregate { kind: String, fields: Vec<MirOperand> },
}

#[derive(Clone, Debug)]
pub enum MirInst {
    Assign { dest: usize, value: MirRvalue },
    Eval(MirOperand),
    Drop(usize),
}

#[derive(Clone, Debug)]
pub enum MirTerminator {
    None,
    Return(Option<MirOperand>),
    Jump(usize),
    CondBranch {
        cond: MirOperand,
        then_bb: usize,
        else_bb: usize,
    },
    Unreachable,
}

#[derive(Clone, Debug)]
pub struct MirBasicBlock {
    pub id: usize,
    pub label: String,
    pub insts: Vec<MirInst>,
    pub terminator: MirTerminator,
}

#[derive(Clone, Debug)]
pub struct MirLocal {
    pub id: usize,
    pub name: String,
    pub is_temp: bool,
}

#[derive(Clone, Debug)]
pub struct MirFunction {
    pub name: String,
    pub params: Vec<usize>,
    pub locals: Vec<MirLocal>,
    pub blocks: Vec<MirBasicBlock>,
}

#[derive(Clone, Debug, Default)]
pub struct MirModule {
    pub functions: Vec<MirFunction>,
}

#[derive(Clone, Debug)]
struct ScopeEntry {
    locals: Vec<usize>,
    defers: Vec<(Stmt, bool)>,
}

#[derive(Clone, Debug)]
struct LoopContext {
    label: String,
    break_bb: usize,
    continue_bb: usize,
    scope_depth: usize,
}

pub struct MirBuilder {
    func: MirFunction,
    current_bb: usize,
    scopes: Vec<ScopeEntry>,
    var_map: Vec<HashMap<String, usize>>,
    loops: Vec<LoopContext>,
}

impl MirBuilder {
    pub fn build_module(program: &Program, extra_funcs: &[FuncDecl]) -> MirModule {
        let mut module = MirModule::default();
        for stmt in &program.declarations {
            if let Stmt::Func(f) = stmt {
                if f.type_params.is_empty() {
                    module.functions.push(Self::build_function(f));
                }
            } else if let Stmt::Class(c) = stmt {
                if c.type_params.is_empty() {
                    for m in &c.methods {
                        if m.type_params.is_empty() {
                            let mut mf = m.clone();
                            mf.name = format!("{}::{}", c.name, m.name);
                            module.functions.push(Self::build_function(&mf));
                        }
                    }
                }
            }
        }
        for f in extra_funcs {
            if f.type_params.is_empty() {
                module.functions.push(Self::build_function(f));
            }
        }
        module
    }

    pub fn build_function(decl: &FuncDecl) -> MirFunction {
        let mut builder = Self {
            func: MirFunction {
                name: decl.name.clone(),
                params: Vec::new(),
                locals: Vec::new(),
                blocks: Vec::new(),
            },
            current_bb: 0,
            scopes: Vec::new(),
            var_map: Vec::new(),
            loops: Vec::new(),
        };
        let entry = builder.new_block("entry");
        builder.current_bb = entry;
        builder.push_scope();
        for p in &decl.params {
            let id = builder.add_local(&p.name, false);
            builder.func.params.push(id);
        }
        let tail = builder.lower_block(&decl.body);
        builder.emit_scope_cleanup(0);
        if matches!(builder.func.blocks[builder.current_bb].terminator, MirTerminator::None) {
            let ret_op = if decl.name == "thodakkam" && decl.return_type.is_none() {
                Some(MirOperand::ConstInt(0))
            } else {
                tail
            };
            builder.func.blocks[builder.current_bb].terminator = MirTerminator::Return(ret_op);
        }
        builder.pop_scope();
        optimize_mir_function(&mut builder.func);
        builder.func
    }

    fn new_block(&mut self, label: &str) -> usize {
        let id = self.func.blocks.len();
        self.func.blocks.push(MirBasicBlock {
            id,
            label: format!("{}_{}", label, id),
            insts: Vec::new(),
            terminator: MirTerminator::None,
        });
        id
    }

    fn add_local(&mut self, name: &str, is_temp: bool) -> usize {
        let id = self.func.locals.len();
        self.func.locals.push(MirLocal {
            id,
            name: name.to_string(),
            is_temp,
        });
        if !is_temp {
            if let Some(s) = self.scopes.last_mut() {
                s.locals.push(id);
            }
            if let Some(vm) = self.var_map.last_mut() {
                vm.insert(name.to_string(), id);
            }
        }
        id
    }

    fn lookup_var(&self, name: &str) -> Option<usize> {
        for vm in self.var_map.iter().rev() {
            if let Some(id) = vm.get(name) {
                return Some(*id);
            }
        }
        None
    }

    fn push_scope(&mut self) {
        self.scopes.push(ScopeEntry { locals: Vec::new(), defers: Vec::new() });
        self.var_map.push(HashMap::new());
    }

    fn pop_scope(&mut self) {
        self.scopes.pop();
        self.var_map.pop();
    }

    fn emit(&mut self, inst: MirInst) {
        if !self.is_terminated() {
            self.func.blocks[self.current_bb].insts.push(inst);
        }
    }

    fn is_terminated(&self) -> bool {
        !matches!(self.func.blocks[self.current_bb].terminator, MirTerminator::None)
    }

    fn emit_scope_cleanup(&mut self, target_depth: usize) {
        let depth = self.scopes.len();
        for idx in (target_depth..depth).rev() {
            let entry = self.scopes[idx].clone();
            for (action, on_err) in entry.defers.iter().rev() {
                if !on_err {
                    self.lower_stmt(action);
                }
            }
            for &loc in entry.locals.iter().rev() {
                self.emit(MirInst::Drop(loc));
            }
        }
    }

    fn lower_block(&mut self, block: &BlockStmt) -> Option<MirOperand> {
        self.push_scope();
        for s in &block.statements {
            self.lower_stmt(s);
            if self.is_terminated() {
                break;
            }
        }
        let tail = if !self.is_terminated() {
            block.tail_expr.as_ref().map(|e| self.lower_expr(e))
        } else {
            None
        };
        if !self.is_terminated() {
            let cur_depth = self.scopes.len() - 1;
            self.emit_scope_cleanup(cur_depth);
        }
        self.pop_scope();
        tail
    }

    fn lower_stmt(&mut self, stmt: &Stmt) {
        if self.is_terminated() {
            return;
        }
        match stmt {
            Stmt::Block(b) => {
                self.lower_block(b);
            }
            Stmt::VarDecl(v) => {
                let rhs = self.lower_expr(&v.initializer);
                let id = self.add_local(&v.name, false);
                self.emit(MirInst::Assign { dest: id, value: MirRvalue::Use(rhs) });
            }
            Stmt::DestructureDecl { bindings, initializer, .. } => {
                let rhs = self.lower_expr(initializer);
                for b in bindings {
                    let id = self.add_local(&b.local_name, false);
                    self.emit(MirInst::Assign { dest: id, value: MirRvalue::Use(rhs.clone()) });
                }
            }
            Stmt::Assign { target, value, op, .. } => {
                let rhs = self.lower_expr(value);
                if let Expr::Ident { name, .. } = target {
                    if let Some(id) = self.lookup_var(name) {
                        if *op == TokenKind::Eq {
                            self.emit(MirInst::Assign { dest: id, value: MirRvalue::Use(rhs) });
                        } else {
                            self.emit(MirInst::Assign {
                                dest: id,
                                value: MirRvalue::Binary {
                                    op: *op,
                                    lhs: MirOperand::Local(id),
                                    rhs,
                                },
                            });
                        }
                        return;
                    }
                }
                let lhs = self.lower_expr(target);
                self.emit(MirInst::Eval(lhs));
                self.emit(MirInst::Eval(rhs));
            }
            Stmt::Expr(_, e) => {
                let op = self.lower_expr(e);
                self.emit(MirInst::Eval(op));
            }
            Stmt::Defer { action, on_error_only, .. } => {
                if let Some(s) = self.scopes.last_mut() {
                    s.defers.push((*action.clone(), *on_error_only));
                }
            }
            Stmt::LetElse { scrutinee, else_block, .. } => {
                let cond = self.lower_expr(scrutinee);
                let ok_bb = self.new_block("let_else_ok");
                let fail_bb = self.new_block("let_else_fail");
                self.func.blocks[self.current_bb].terminator = MirTerminator::CondBranch {
                    cond,
                    then_bb: ok_bb,
                    else_bb: fail_bb,
                };
                self.current_bb = fail_bb;
                if let Some(eb) = else_block {
                    self.lower_block(eb);
                }
                if !self.is_terminated() {
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Unreachable;
                }
                self.current_bb = ok_bb;
            }
            Stmt::If(if_s) => {
                self.lower_if_stmt(if_s, None);
            }
            Stmt::While { label, condition, body, .. } => {
                let cond_bb = self.new_block("while_cond");
                let body_bb = self.new_block("while_body");
                let exit_bb = self.new_block("while_exit");
                self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(cond_bb);
                self.current_bb = cond_bb;
                let cond_val = self.lower_expr(condition);
                self.func.blocks[self.current_bb].terminator = MirTerminator::CondBranch {
                    cond: cond_val,
                    then_bb: body_bb,
                    else_bb: exit_bb,
                };
                let scope_depth = self.scopes.len();
                self.loops.push(LoopContext {
                    label: label.clone(),
                    break_bb: exit_bb,
                    continue_bb: cond_bb,
                    scope_depth,
                });
                self.current_bb = body_bb;
                self.lower_block(body);
                if !self.is_terminated() {
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(cond_bb);
                }
                self.loops.pop();
                self.current_bb = exit_bb;
            }
            Stmt::DoWhile { label, body, condition, .. } => {
                let body_bb = self.new_block("dowhile_body");
                let cond_bb = self.new_block("dowhile_cond");
                let exit_bb = self.new_block("dowhile_exit");
                self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(body_bb);
                let scope_depth = self.scopes.len();
                self.loops.push(LoopContext {
                    label: label.clone(),
                    break_bb: exit_bb,
                    continue_bb: cond_bb,
                    scope_depth,
                });
                self.current_bb = body_bb;
                self.lower_block(body);
                if !self.is_terminated() {
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(cond_bb);
                }
                self.loops.pop();
                self.current_bb = cond_bb;
                let cond_val = self.lower_expr(condition);
                self.func.blocks[self.current_bb].terminator = MirTerminator::CondBranch {
                    cond: cond_val,
                    then_bb: body_bb,
                    else_bb: exit_bb,
                };
                self.current_bb = exit_bb;
            }
            Stmt::For { label, init, condition, step, body, .. } => {
                self.push_scope();
                if let Some(i) = init {
                    self.lower_stmt(i);
                }
                let cond_bb = self.new_block("for_cond");
                let body_bb = self.new_block("for_body");
                let step_bb = self.new_block("for_step");
                let exit_bb = self.new_block("for_exit");
                self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(cond_bb);
                self.current_bb = cond_bb;
                if let Some(c) = condition {
                    let cv = self.lower_expr(c);
                    self.func.blocks[self.current_bb].terminator = MirTerminator::CondBranch {
                        cond: cv,
                        then_bb: body_bb,
                        else_bb: exit_bb,
                    };
                } else {
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(body_bb);
                }
                let scope_depth = self.scopes.len();
                self.loops.push(LoopContext {
                    label: label.clone(),
                    break_bb: exit_bb,
                    continue_bb: step_bb,
                    scope_depth,
                });
                self.current_bb = body_bb;
                self.lower_block(body);
                if !self.is_terminated() {
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(step_bb);
                }
                self.current_bb = step_bb;
                if let Some(st) = step {
                    self.lower_stmt(st);
                }
                if !self.is_terminated() {
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(cond_bb);
                }
                self.loops.pop();
                self.current_bb = exit_bb;
                let d = self.scopes.len() - 1;
                self.emit_scope_cleanup(d);
                self.pop_scope();
            }
            Stmt::Foreach { label, var_name, collection, range_end, body, .. } => {
                let col = self.lower_expr(collection);
                self.emit(MirInst::Eval(col));
                if let Some(re) = range_end {
                    let end = self.lower_expr(re);
                    self.emit(MirInst::Eval(end));
                }
                let cond_bb = self.new_block("foreach_cond");
                let body_bb = self.new_block("foreach_body");
                let exit_bb = self.new_block("foreach_exit");
                self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(cond_bb);
                self.current_bb = cond_bb;
                self.func.blocks[self.current_bb].terminator = MirTerminator::CondBranch {
                    cond: MirOperand::ConstBool(true),
                    then_bb: body_bb,
                    else_bb: exit_bb,
                };
                self.push_scope();
                let scope_depth = self.scopes.len();
                self.add_local(var_name, false);
                self.loops.push(LoopContext {
                    label: label.clone(),
                    break_bb: exit_bb,
                    continue_bb: cond_bb,
                    scope_depth,
                });
                self.current_bb = body_bb;
                self.lower_block(body);
                if !self.is_terminated() {
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(cond_bb);
                }
                self.loops.pop();
                let d = self.scopes.len() - 1;
                self.emit_scope_cleanup(d);
                self.pop_scope();
                self.current_bb = exit_bb;
            }
            Stmt::Match(m) => {
                self.lower_match_stmt(m, None);
            }
            Stmt::Return { value, .. } => {
                let op = value.as_ref().map(|v| self.lower_expr(v));
                self.emit_scope_cleanup(0);
                self.func.blocks[self.current_bb].terminator = MirTerminator::Return(op);
            }
            Stmt::Break { label, .. } => {
                if let Some(lc) = self.find_loop(label).cloned() {
                    self.emit_scope_cleanup(lc.scope_depth);
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(lc.break_bb);
                }
            }
            Stmt::Continue { label, .. } => {
                if let Some(lc) = self.find_loop(label).cloned() {
                    self.emit_scope_cleanup(lc.scope_depth);
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(lc.continue_bb);
                }
            }
            _ => {}
        }
    }

    fn find_loop(&self, label: &str) -> Option<&LoopContext> {
        if label.is_empty() {
            return self.loops.last();
        }
        self.loops.iter().rev().find(|l| l.label == label)
    }

    fn lower_if_stmt(&mut self, if_s: &IfStmt, result_dest: Option<usize>) {
        let merge_bb = self.new_block("if_merge");
        let mut branches = Vec::with_capacity(1 + if_s.else_if_branches.len());
        branches.push(&if_s.if_branch);
        branches.extend(if_s.else_if_branches.iter());

        for br in branches {
            let cond_val = self.lower_expr(&br.condition);
            let then_bb = self.new_block("if_then");
            let next_bb = self.new_block("if_next");
            self.func.blocks[self.current_bb].terminator = MirTerminator::CondBranch {
                cond: cond_val,
                then_bb,
                else_bb: next_bb,
            };
            self.current_bb = then_bb;
            let tail = self.lower_block(&br.body);
            if !self.is_terminated() {
                if let (Some(dest), Some(op)) = (result_dest, tail) {
                    self.emit(MirInst::Assign { dest, value: MirRvalue::Use(op) });
                }
                self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(merge_bb);
            }
            self.current_bb = next_bb;
        }

        if let Some(else_b) = &if_s.else_branch {
            let tail = self.lower_block(else_b);
            if !self.is_terminated() {
                if let (Some(dest), Some(op)) = (result_dest, tail) {
                    self.emit(MirInst::Assign { dest, value: MirRvalue::Use(op) });
                }
                self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(merge_bb);
            }
        } else if !self.is_terminated() {
            self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(merge_bb);
        }
        self.current_bb = merge_bb;
    }

    fn lower_match_stmt(&mut self, m: &MatchStmt, result_dest: Option<usize>) {
        let scrut = self.lower_expr(&m.scrutinee);
        let merge_bb = self.new_block("match_merge");

        for arm in &m.arms {
            let pat = self.lower_expr(&arm.pattern);
            let cond = self.add_local("_mcmp", true);
            self.emit(MirInst::Assign {
                dest: cond,
                value: MirRvalue::Binary {
                    op: TokenKind::EqEq,
                    lhs: scrut.clone(),
                    rhs: pat,
                },
            });
            let arm_bb = self.new_block("match_arm");
            let next_bb = self.new_block("match_next");
            self.func.blocks[self.current_bb].terminator = MirTerminator::CondBranch {
                cond: MirOperand::Local(cond),
                then_bb: arm_bb,
                else_bb: next_bb,
            };
            self.current_bb = arm_bb;
            let tail = self.lower_block(&arm.body);
            if !self.is_terminated() {
                if let (Some(dest), Some(op)) = (result_dest, tail) {
                    self.emit(MirInst::Assign { dest, value: MirRvalue::Use(op) });
                }
                self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(merge_bb);
            }
            self.current_bb = next_bb;
        }

        if let Some(def) = &m.default_arm {
            let tail = self.lower_block(def);
            if !self.is_terminated() {
                if let (Some(dest), Some(op)) = (result_dest, tail) {
                    self.emit(MirInst::Assign { dest, value: MirRvalue::Use(op) });
                }
                self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(merge_bb);
            }
        } else if !self.is_terminated() {
            self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(merge_bb);
        }
        self.current_bb = merge_bb;
    }

    fn lower_expr(&mut self, expr: &Expr) -> MirOperand {
        match expr {
            Expr::IntLit { value, .. } => MirOperand::ConstInt(*value as i64),
            Expr::FloatLit { value, .. } => MirOperand::ConstFloat(*value),
            Expr::CharLit { value, .. } => MirOperand::ConstInt(*value as i64),
            Expr::StringLit { value, .. } => MirOperand::ConstString(value.clone()),
            Expr::BoolLit { value, .. } => MirOperand::ConstBool(*value),
            Expr::NullLit { .. } => MirOperand::ConstInt(0),
            Expr::Ident { name, .. } => {
                if let Some(id) = self.lookup_var(name) {
                    MirOperand::Local(id)
                } else {
                    MirOperand::Unit
                }
            }
            Expr::Unary { op, operand, .. } => {
                let inner = self.lower_expr(operand);
                let tmp = self.add_local("_un", true);
                self.emit(MirInst::Assign {
                    dest: tmp,
                    value: MirRvalue::Unary { op: *op, operand: inner },
                });
                MirOperand::Local(tmp)
            }
            Expr::Binary { op, lhs, rhs, .. } => {
                let l = self.lower_expr(lhs);
                let r = self.lower_expr(rhs);
                let tmp = self.add_local("_bin", true);
                self.emit(MirInst::Assign {
                    dest: tmp,
                    value: MirRvalue::Binary { op: *op, lhs: l, rhs: r },
                });
                MirOperand::Local(tmp)
            }
            Expr::Call { callee, args, .. } => {
                let callee_name = match &**callee {
                    Expr::Ident { name, .. } => name.clone(),
                    Expr::Member { member, .. } => member.clone(),
                    _ => "<indirect>".to_string(),
                };
                let lowered_args = args.iter().map(|a| self.lower_expr(a)).collect();
                let tmp = self.add_local("_call", true);
                self.emit(MirInst::Assign {
                    dest: tmp,
                    value: MirRvalue::Call { callee: callee_name, args: lowered_args },
                });
                MirOperand::Local(tmp)
            }
            Expr::BlockExpr { block, .. } => self.lower_block(block).unwrap_or(MirOperand::Unit),
            Expr::IfExpr { if_stmt, .. } => {
                let dest = self.add_local("_ifval", true);
                self.lower_if_stmt(if_stmt, Some(dest));
                MirOperand::Local(dest)
            }
            Expr::MatchExpr { match_stmt, .. } => {
                let dest = self.add_local("_matchval", true);
                self.lower_match_stmt(match_stmt, Some(dest));
                MirOperand::Local(dest)
            }
            Expr::Cast { expr, .. } | Expr::Try { expr, .. } => self.lower_expr(expr),
            Expr::Ternary { cond, then_expr, else_expr, .. } => {
                let cv = self.lower_expr(cond);
                let dest = self.add_local("_tern", true);
                let then_bb = self.new_block("tern_then");
                let else_bb = self.new_block("tern_else");
                let merge_bb = self.new_block("tern_merge");
                self.func.blocks[self.current_bb].terminator = MirTerminator::CondBranch {
                    cond: cv,
                    then_bb,
                    else_bb,
                };
                self.current_bb = then_bb;
                let tv = self.lower_expr(then_expr);
                self.emit(MirInst::Assign { dest, value: MirRvalue::Use(tv) });
                if !self.is_terminated() {
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(merge_bb);
                }
                self.current_bb = else_bb;
                let ev = self.lower_expr(else_expr);
                self.emit(MirInst::Assign { dest, value: MirRvalue::Use(ev) });
                if !self.is_terminated() {
                    self.func.blocks[self.current_bb].terminator = MirTerminator::Jump(merge_bb);
                }
                self.current_bb = merge_bb;
                MirOperand::Local(dest)
            }
            Expr::ArrayLit { elements, .. } => {
                let ops = elements.iter().map(|e| self.lower_expr(e)).collect();
                let dest = self.add_local("_arr", true);
                self.emit(MirInst::Assign {
                    dest,
                    value: MirRvalue::Aggregate { kind: "array".into(), fields: ops },
                });
                MirOperand::Local(dest)
            }
            Expr::TupleLit { elements, .. } => {
                let ops = elements.iter().map(|e| self.lower_expr(e)).collect();
                let dest = self.add_local("_tup", true);
                self.emit(MirInst::Assign {
                    dest,
                    value: MirRvalue::Aggregate { kind: "tuple".into(), fields: ops },
                });
                MirOperand::Local(dest)
            }
            Expr::StructLit { type_name, fields, .. } => {
                let ops = fields.iter().map(|f| self.lower_expr(&f.value)).collect();
                let dest = self.add_local("_struct", true);
                self.emit(MirInst::Assign {
                    dest,
                    value: MirRvalue::Aggregate { kind: type_name.clone(), fields: ops },
                });
                MirOperand::Local(dest)
            }
            Expr::Member { object, .. } => self.lower_expr(object),
            Expr::Index { array, index, .. } => {
                let _ = self.lower_expr(array);
                self.lower_expr(index)
            }
            _ => MirOperand::Unit,
        }
    }
}

pub fn optimize_mir_function(func: &mut MirFunction) {
    // 1. Fold constant boolean branches
    for bb in &mut func.blocks {
        if let MirTerminator::CondBranch { cond: MirOperand::ConstBool(b), then_bb, else_bb } = &bb.terminator {
            let target = if *b { *then_bb } else { *else_bb };
            bb.terminator = MirTerminator::Jump(target);
        }
    }

    // 2. Thread jumps over empty trampoline blocks
    let n = func.blocks.len();
    let mut redirect = vec![None; n];
    for (i, bb) in func.blocks.iter().enumerate() {
        if bb.insts.is_empty() {
            if let MirTerminator::Jump(next) = bb.terminator {
                if next != i {
                    redirect[i] = Some(next);
                }
            }
        }
    }
    let resolve = |mut target: usize| -> usize {
        let mut seen = HashSet::new();
        while let Some(next) = redirect.get(target).and_then(|x| *x) {
            if !seen.insert(target) {
                break;
            }
            target = next;
        }
        target
    };
    for bb in &mut func.blocks {
        match &mut bb.terminator {
            MirTerminator::Jump(t) => *t = resolve(*t),
            MirTerminator::CondBranch { then_bb, else_bb, .. } => {
                *then_bb = resolve(*then_bb);
                *else_bb = resolve(*else_bb);
            }
            _ => {}
        }
    }

    // 3. Prune unreachable blocks and renumber
    if func.blocks.is_empty() {
        return;
    }
    let mut reachable = HashSet::new();
    let mut q = VecDeque::new();
    q.push_back(0usize);
    reachable.insert(0usize);
    while let Some(id) = q.pop_front() {
        if let Some(bb) = func.blocks.get(id) {
            match bb.terminator {
                MirTerminator::Jump(t) => {
                    if reachable.insert(t) {
                        q.push_back(t);
                    }
                }
                MirTerminator::CondBranch { then_bb, else_bb, .. } => {
                    if reachable.insert(then_bb) {
                        q.push_back(then_bb);
                    }
                    if reachable.insert(else_bb) {
                        q.push_back(else_bb);
                    }
                }
                _ => {}
            }
        }
    }

    let mut remap = HashMap::new();
    let mut kept = Vec::new();
    for bb in func.blocks.drain(..) {
        if reachable.contains(&bb.id) {
            let new_id = kept.len();
            remap.insert(bb.id, new_id);
            kept.push(bb);
        }
    }
    for bb in &mut kept {
        bb.id = remap[&bb.id];
        match &mut bb.terminator {
            MirTerminator::Jump(t) => *t = remap[t],
            MirTerminator::CondBranch { then_bb, else_bb, .. } => {
                *then_bb = remap[then_bb];
                *else_bb = remap[else_bb];
            }
            _ => {}
        }
    }
    func.blocks = kept;
}

pub fn dump_mir(module: &MirModule) -> String {
    let mut out = String::new();
    for f in &module.functions {
        out.push_str(&format!("fn {}(", f.name));
        for (idx, p) in f.params.iter().enumerate() {
            if idx > 0 {
                out.push_str(", ");
            }
            out.push_str(&format!("%{}", p));
        }
        out.push_str(") {\n");
        for bb in &f.blocks {
            out.push_str(&format!("  bb{} ({}):\n", bb.id, bb.label));
            for inst in &bb.insts {
                match inst {
                    MirInst::Assign { dest, value } => {
                        out.push_str(&format!("    %{} = {:?}\n", dest, value));
                    }
                    MirInst::Eval(op) => {
                        out.push_str(&format!("    eval {:?}\n", op));
                    }
                    MirInst::Drop(loc) => {
                        out.push_str(&format!("    drop %{}\n", loc));
                    }
                }
            }
            out.push_str(&format!("    {:?}\n", bb.terminator));
        }
        out.push_str("}\n\n");
    }
    out
}
