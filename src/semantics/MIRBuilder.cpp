#include "semantics/MIR.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <fstream>
#include <queue>
#include <sstream>
#include <unordered_set>

namespace iyal {

namespace {

std::string summarizeExpr(const Expr* e) {
    if (!e) return "<empty>";
    if (auto* il = dynamic_cast<const IntLitExpr*>(e)) return std::to_string(il->value);
    if (auto* fl = dynamic_cast<const FloatLitExpr*>(e)) return std::to_string(fl->value);
    if (auto* bl = dynamic_cast<const BoolLitExpr*>(e)) return bl->value ? "aam" : "illai";
    if (auto* sl = dynamic_cast<const StringLitExpr*>(e)) return "\"" + sl->value + "\"";
    if (auto* id = dynamic_cast<const IdentExpr*>(e)) return id->name;
    if (auto* call = dynamic_cast<const CallExpr*>(e)) {
        return summarizeExpr(call->callee.get()) + "(...)";
    }
    if (auto* mem = dynamic_cast<const MemberExpr*>(e)) {
        return summarizeExpr(mem->object.get()) + "." + mem->member;
    }
    if (auto* mc = dynamic_cast<const MacroCallExpr*>(e)) return mc->name + "!(...)";
    if (dynamic_cast<const BinaryExpr*>(e)) return "<binop>";
    if (dynamic_cast<const TernaryExpr*>(e)) return "<ternary>";
    if (dynamic_cast<const TupleLitExpr*>(e)) return "<tuple>";
    return "<expr>";
}

struct FunctionMIRLowerer {
    const SemanticAnalyzer& sema;
    MIRFunction fn;
    int curBB = 0;

    struct LoopBBs {
        int continueBB = -1;
        int breakBB = -1;
        std::string label;
    };
    std::vector<LoopBBs> loopStack;
    std::vector<std::vector<std::string>> dropScopes;

    explicit FunctionMIRLowerer(const SemanticAnalyzer& s, const std::string& name,
                                const TypePtr& retTy, const SourceLocation& loc)
        : sema(s) {
        fn.name = name;
        fn.loc = loc;
        fn.isVoid = (!retTy || retTy->kind == TypeKind::INMAI);
        fn.returnType = retTy ? retTy->toString() : "inmai";
        curBB = newBlock("entry");
    }

    int newBlock(const std::string& label) {
        int id = static_cast<int>(fn.blocks.size());
        fn.blocks.push_back(MIRBasicBlock{id, label + "_" + std::to_string(id), {}});
        return id;
    }

    MIRBasicBlock& block() { return fn.blocks[curBB]; }

    void emit(const MIRInst& inst) {
        if (!block().isTerminated()) {
            block().insts.push_back(inst);
        }
    }

    void emitBranchIfOpen(int targetBB) {
        if (!block().isTerminated()) {
            block().insts.push_back(MIRInst{MIRInst::Kind::Branch, "", "", targetBB, -1});
        }
    }

    void emitScopeDrops() {
        if (dropScopes.empty()) return;
        const auto& scope = dropScopes.back();
        for (auto it = scope.rbegin(); it != scope.rend(); ++it) {
            emit(MIRInst{MIRInst::Kind::Drop, *it, "", -1, -1});
        }
    }

    void emitAllDrops() {
        for (auto sit = dropScopes.rbegin(); sit != dropScopes.rend(); ++sit) {
            for (auto it = sit->rbegin(); it != sit->rend(); ++it) {
                emit(MIRInst{MIRInst::Kind::Drop, *it, "", -1, -1});
            }
        }
    }

    void lowerBlock(const BlockStmt* blk, bool newScope) {
        if (!blk) return;
        if (newScope) dropScopes.emplace_back();
        for (const auto& s : blk->statements) {
            if (block().isTerminated()) break;
            lowerStmt(s.get());
        }
        if (blk->tailExpr && !block().isTerminated()) {
            emit(MIRInst{MIRInst::Kind::Eval, "", summarizeExpr(blk->tailExpr.get()), -1, -1});
        }
        if (newScope) {
            emitScopeDrops();
            dropScopes.pop_back();
        }
    }

    void lowerStmt(const Stmt* s) {
        if (!s || block().isTerminated()) return;
        if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
            lowerBlock(b, true);
        } else if (auto* vd = dynamic_cast<const VarDeclStmt*>(s)) {
            emit(MIRInst{MIRInst::Kind::Assign, vd->name, summarizeExpr(vd->initializer.get()), -1, -1});
            TypePtr vt = sema.getVarType(vd);
            if (vt && vt->kind == TypeKind::CLASS && vt->hasDestructor && !dropScopes.empty()) {
                dropScopes.back().push_back(vd->name);
            }
        } else if (auto* dd = dynamic_cast<const DestructureDeclStmt*>(s)) {
            for (const auto& b : dd->bindings) {
                emit(MIRInst{MIRInst::Kind::Assign, b.localName,
                             summarizeExpr(dd->initializer.get()) + "." + b.fieldName, -1, -1});
            }
        } else if (auto* as = dynamic_cast<const AssignStmt*>(s)) {
            emit(MIRInst{MIRInst::Kind::Assign, summarizeExpr(as->target.get()),
                         summarizeExpr(as->value.get()), -1, -1});
        } else if (auto* es = dynamic_cast<const ExprStmt*>(s)) {
            emit(MIRInst{MIRInst::Kind::Eval, "", summarizeExpr(es->expr.get()), -1, -1});
        } else if (auto* le = dynamic_cast<const LetElseStmt*>(s)) {
            int okBB = newBlock("let.ok");
            int elseBB = newBlock("let.else");
            emit(MIRInst{MIRInst::Kind::CondBr, "", summarizeExpr(le->scrutinee.get()), okBB, elseBB});
            curBB = elseBB;
            lowerBlock(le->elseBlock.get(), true);
            curBB = okBB;
        } else if (auto* ds = dynamic_cast<const DeferStmt*>(s)) {
            if (!ds->onErrorOnly && !dropScopes.empty()) dropScopes.back().push_back("<defer>");
        } else if (auto* rs = dynamic_cast<const ReturnStmt*>(s)) {
            emitAllDrops();
            emit(MIRInst{MIRInst::Kind::Return, "", rs->value ? summarizeExpr(rs->value.get()) : "", -1, -1});
        } else if (auto* bs = dynamic_cast<const BreakStmt*>(s)) {
            if (!loopStack.empty()) {
                int target = loopStack.back().breakBB;
                if (!bs->label.empty()) {
                    for (auto it = loopStack.rbegin(); it != loopStack.rend(); ++it) {
                        if (it->label == bs->label) { target = it->breakBB; break; }
                    }
                }
                emitBranchIfOpen(target);
            }
        } else if (auto* cs = dynamic_cast<const ContinueStmt*>(s)) {
            if (!loopStack.empty()) {
                int target = loopStack.back().continueBB;
                if (!cs->label.empty()) {
                    for (auto it = loopStack.rbegin(); it != loopStack.rend(); ++it) {
                        if (it->label == cs->label) { target = it->continueBB; break; }
                    }
                }
                emitBranchIfOpen(target);
            }
        } else if (auto* ifs = dynamic_cast<const IfStmt*>(s)) {
            int mergeBB = newBlock("if.merge");
            auto lowerBranch = [&](const IfBranch& br) {
                int thenBB = newBlock("if.then");
                int elseBB = newBlock("if.next");
                emit(MIRInst{MIRInst::Kind::CondBr, "", summarizeExpr(br.condition.get()), thenBB, elseBB});
                curBB = thenBB;
                lowerBlock(br.body.get(), true);
                emitBranchIfOpen(mergeBB);
                curBB = elseBB;
            };
            lowerBranch(ifs->ifBranch);
            for (const auto& eb : ifs->elseIfBranches) lowerBranch(eb);
            if (ifs->elseBranch) {
                lowerBlock(ifs->elseBranch.get(), true);
            }
            emitBranchIfOpen(mergeBB);
            curBB = mergeBB;
        } else if (auto* ws = dynamic_cast<const WhileStmt*>(s)) {
            int condBB = newBlock("while.cond");
            int bodyBB = newBlock("while.body");
            int afterBB = newBlock("while.end");
            emitBranchIfOpen(condBB);
            curBB = condBB;
            emit(MIRInst{MIRInst::Kind::CondBr, "", summarizeExpr(ws->condition.get()), bodyBB, afterBB});
            loopStack.push_back({condBB, afterBB, ws->label});
            curBB = bodyBB;
            lowerBlock(ws->body.get(), true);
            emitBranchIfOpen(condBB);
            loopStack.pop_back();
            curBB = afterBB;
        } else if (auto* fs = dynamic_cast<const ForStmt*>(s)) {
            dropScopes.emplace_back();
            if (fs->init) lowerStmt(fs->init.get());
            int condBB = newBlock("for.cond");
            int bodyBB = newBlock("for.body");
            int stepBB = newBlock("for.step");
            int afterBB = newBlock("for.end");
            emitBranchIfOpen(condBB);
            curBB = condBB;
            if (fs->condition) {
                emit(MIRInst{MIRInst::Kind::CondBr, "", summarizeExpr(fs->condition.get()), bodyBB, afterBB});
            } else {
                emitBranchIfOpen(bodyBB);
            }
            loopStack.push_back({stepBB, afterBB, fs->label});
            curBB = bodyBB;
            lowerBlock(fs->body.get(), true);
            emitBranchIfOpen(stepBB);
            curBB = stepBB;
            if (fs->step) lowerStmt(fs->step.get());
            emitBranchIfOpen(condBB);
            loopStack.pop_back();
            curBB = afterBB;
            emitScopeDrops();
            dropScopes.pop_back();
        } else if (auto* fes = dynamic_cast<const ForeachStmt*>(s)) {
            int condBB = newBlock("foreach.cond");
            int bodyBB = newBlock("foreach.body");
            int afterBB = newBlock("foreach.end");
            emitBranchIfOpen(condBB);
            curBB = condBB;
            emit(MIRInst{MIRInst::Kind::CondBr, "", "has_next(" + fes->varName + ")", bodyBB, afterBB});
            loopStack.push_back({condBB, afterBB, fes->label});
            curBB = bodyBB;
            lowerBlock(fes->body.get(), true);
            emitBranchIfOpen(condBB);
            loopStack.pop_back();
            curBB = afterBB;
        } else if (auto* dws = dynamic_cast<const DoWhileStmt*>(s)) {
            int bodyBB = newBlock("dowhile.body");
            int condBB = newBlock("dowhile.cond");
            int afterBB = newBlock("dowhile.end");
            emitBranchIfOpen(bodyBB);
            loopStack.push_back({condBB, afterBB, dws->label});
            curBB = bodyBB;
            lowerBlock(dws->body.get(), true);
            emitBranchIfOpen(condBB);
            curBB = condBB;
            emit(MIRInst{MIRInst::Kind::CondBr, "", summarizeExpr(dws->condition.get()), bodyBB, afterBB});
            loopStack.pop_back();
            curBB = afterBB;
        } else if (auto* ms = dynamic_cast<const MatchStmt*>(s)) {
            int mergeBB = newBlock("match.merge");
            for (const auto& arm : ms->arms) {
                int armBB = newBlock("match.arm");
                int nextBB = newBlock("match.next");
                emit(MIRInst{MIRInst::Kind::CondBr, "", summarizeExpr(arm.pattern.get()), armBB, nextBB});
                curBB = armBB;
                lowerBlock(arm.body.get(), true);
                emitBranchIfOpen(mergeBB);
                curBB = nextBB;
            }
            if (ms->defaultArm) lowerBlock(ms->defaultArm.get(), true);
            emitBranchIfOpen(mergeBB);
            curBB = mergeBB;
        }
    }

    MIRFunction finish(const BlockStmt* body) {
        dropScopes.emplace_back();
        lowerBlock(body, false);
        emitScopeDrops();
        dropScopes.pop_back();
        if (fn.isVoid && !block().isTerminated()) {
            emit(MIRInst{MIRInst::Kind::Return, "", "", -1, -1});
        }

        // Analyze reachability & missing returns on non-void paths
        if (!fn.isVoid && !fn.blocks.empty()) {
            std::unordered_set<int> visited;
            std::queue<int> q;
            q.push(0);
            visited.insert(0);
            while (!q.empty()) {
                int id = q.front();
                q.pop();
                const auto& b = fn.blocks[id];
                if (b.insts.empty() ||
                    (b.insts.back().kind != MIRInst::Kind::Return &&
                     b.insts.back().kind != MIRInst::Kind::Branch &&
                     b.insts.back().kind != MIRInst::Kind::CondBr &&
                     b.insts.back().kind != MIRInst::Kind::Unreachable)) {
                    fn.hasMissingReturnPath = true;
                }
                if (!b.insts.empty()) {
                    const auto& last = b.insts.back();
                    if (last.targetBB >= 0 && visited.insert(last.targetBB).second) {
                        q.push(last.targetBB);
                    }
                    if (last.falseBB >= 0 && visited.insert(last.falseBB).second) {
                        q.push(last.falseBB);
                    }
                }
            }
        }
        return std::move(fn);
    }
};

} // namespace

std::string MIRFunction::dump() const {
    std::ostringstream oss;
    oss << "fn " << name << "() -> " << returnType
        << (hasMissingReturnPath ? "  // [warning: missing return path]" : "") << " {\n";
    for (const auto& b : blocks) {
        oss << "  " << b.label << ":\n";
        for (const auto& inst : b.insts) {
            oss << "    ";
            switch (inst.kind) {
                case MIRInst::Kind::Assign:
                    oss << inst.lhs << " = " << inst.rhs << "\n";
                    break;
                case MIRInst::Kind::Eval:
                    oss << "eval " << inst.rhs << "\n";
                    break;
                case MIRInst::Kind::Drop:
                    oss << "drop " << inst.lhs << "\n";
                    break;
                case MIRInst::Kind::Return:
                    oss << "ret" << (inst.rhs.empty() ? "" : (" " + inst.rhs)) << "\n";
                    break;
                case MIRInst::Kind::Branch:
                    oss << "br bb" << inst.targetBB << "\n";
                    break;
                case MIRInst::Kind::CondBr:
                    oss << "condbr " << inst.rhs << ", bb" << inst.targetBB << ", bb" << inst.falseBB << "\n";
                    break;
                case MIRInst::Kind::Unreachable:
                    oss << "unreachable\n";
                    break;
            }
        }
    }
    oss << "}\n";
    return oss.str();
}

std::string MIRProgram::dump() const {
    std::ostringstream oss;
    for (const auto& fn : functions) {
        oss << fn.dump() << "\n";
    }
    return oss.str();
}

bool MIRProgram::emitToFile(const std::string& path, std::string& errOut) const {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) {
        errOut = "Could not open MIR output file '" + path + "'";
        return false;
    }
    ofs << dump();
    return static_cast<bool>(ofs);
}

MIRProgram MIRBuilder::build(const Program& program, const SemanticAnalyzer& sema) {
    MIRProgram out;
    auto lowerOne = [&](const FuncDecl* fn, const std::string& fullName, const TypePtr& retTy) {
        if (!fn || !fn->typeParams.empty() || !fn->body) return;
        FunctionMIRLowerer lowerer(sema, fullName, retTy, fn->loc);
        out.functions.push_back(lowerer.finish(fn->body.get()));
    };

    for (const auto& decl : program.declarations) {
        if (!stmtMatchesTarget(decl.get(), sema.targetOs(), sema.targetArch())) continue;
        if (auto* fn = dynamic_cast<const FuncDecl*>(decl.get())) {
            if (fn->isNaked) continue;
            TypePtr fnTy = sema.lookupValueType(fn->name);
            lowerOne(fn, fn->name, fnTy ? fnTy->returnType : nullptr);
        } else if (auto* cls = dynamic_cast<const ClassDecl*>(decl.get())) {
            if (!cls->typeParams.empty()) continue;
            TypePtr clsTy = sema.lookupType(cls->name);
            for (const auto& m : cls->methods) {
                TypePtr rTy = (clsTy && clsTy->methods.count(m->name))
                                  ? clsTy->methods.at(m->name).funcType->returnType
                                  : nullptr;
                lowerOne(m.get(), cls->name + "__" + m->name, rTy);
            }
        } else if (auto* extb = dynamic_cast<const ExtBlockDecl*>(decl.get())) {
            TypePtr tTy = sema.lookupType(extb->targetName);
            for (const auto& m : extb->methods) {
                TypePtr rTy = (tTy && tTy->methods.count(m->name))
                                  ? tTy->methods.at(m->name).funcType->returnType
                                  : nullptr;
                lowerOne(m.get(), extb->targetName + "__" + m->name, rTy);
            }
        }
    }
    return out;
}

} // namespace iyal
