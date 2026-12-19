#include "semantics/MIR.hpp"
#include "semantics/SemanticAnalyzer.hpp"

#include <algorithm>
#include <fstream>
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
        size_t scopeDepth = 0;
        std::string label;
    };
    std::vector<LoopBBs> loopStack;
    std::vector<std::vector<std::string>> dropScopes;
    int tempCounter = 0;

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

    void emitDropsDownTo(size_t targetDepth) {
        for (size_t i = dropScopes.size(); i > targetDepth; --i) {
            const auto& scope = dropScopes[i - 1];
            for (auto it = scope.rbegin(); it != scope.rend(); ++it) {
                emit(MIRInst{MIRInst::Kind::Drop, *it, "", -1, -1});
            }
        }
    }

    void collectPatternBindings(const Expr* pat, std::vector<std::string>& outNames) const {
        if (!pat) return;
        if (auto* id = dynamic_cast<const IdentExpr*>(pat)) {
            if (id->name != "_") outNames.push_back(id->name);
        } else if (auto* tup = dynamic_cast<const TupleLitExpr*>(pat)) {
            for (const auto& el : tup->elements) collectPatternBindings(el.get(), outNames);
        } else if (auto* sl = dynamic_cast<const StructLitExpr*>(pat)) {
            for (const auto& fi : sl->fields) collectPatternBindings(fi.value.get(), outNames);
        } else if (auto* call = dynamic_cast<const CallExpr*>(pat)) {
            for (const auto& arg : call->args) collectPatternBindings(arg.get(), outNames);
        }
    }

    std::string nextTemp(const char* prefix = "_t") {
        return std::string(prefix) + std::to_string(tempCounter++);
    }

    std::string lowerValueExpr(const Expr* e) {
        if (!e) return "<empty>";
        if (auto* be = dynamic_cast<const BlockExpr*>(e)) {
            return lowerBlockValue(be->block.get(), true);
        }
        if (auto* ie = dynamic_cast<const IfExpr*>(e)) {
            return lowerIf(ie->ifStmt.get(), true);
        }
        if (auto* me = dynamic_cast<const MatchExpr*>(e)) {
            return lowerMatch(me->matchStmt.get(), true);
        }
        if (auto* te = dynamic_cast<const TernaryExpr*>(e)) {
            std::string cond = lowerValueExpr(te->cond.get());
            std::string res = nextTemp();
            int thenBB = newBlock("tern.then");
            int elseBB = newBlock("tern.else");
            int mergeBB = newBlock("tern.merge");
            emit(MIRInst{MIRInst::Kind::CondBr, "", cond, thenBB, elseBB});
            curBB = thenBB;
            std::string tv = lowerValueExpr(te->thenExpr.get());
            emit(MIRInst{MIRInst::Kind::Assign, res, tv, -1, -1});
            emitBranchIfOpen(mergeBB);
            curBB = elseBB;
            std::string ev = lowerValueExpr(te->elseExpr.get());
            emit(MIRInst{MIRInst::Kind::Assign, res, ev, -1, -1});
            emitBranchIfOpen(mergeBB);
            curBB = mergeBB;
            return res;
        }
        if (auto* tryE = dynamic_cast<const TryExpr*>(e)) {
            std::string inner = lowerValueExpr(tryE->expr.get());
            std::string res = nextTemp();
            int okBB = newBlock("try.ok");
            int errBB = newBlock("try.err");
            emit(MIRInst{MIRInst::Kind::CondBr, "", inner + ".is_ok", okBB, errBB});
            curBB = errBB;
            emitAllDrops();
            emit(MIRInst{MIRInst::Kind::Return, "", inner, -1, -1});
            curBB = okBB;
            emit(MIRInst{MIRInst::Kind::Assign, res, inner + ".val", -1, -1});
            return res;
        }
        return summarizeExpr(e);
    }

    std::string lowerBlockValue(const BlockStmt* blk, bool newScope) {
        if (!blk) return "";
        if (newScope) dropScopes.emplace_back();
        for (size_t i = 0; i < blk->statements.size(); ++i) {
            if (block().isTerminated()) break;
            bool isLast = (!blk->tailExpr && i + 1 == blk->statements.size());
            if (isLast) {
                if (auto* ifs = dynamic_cast<const IfStmt*>(blk->statements[i].get())) {
                    std::string v = lowerIf(ifs, true);
                    if (newScope) { emitScopeDrops(); dropScopes.pop_back(); }
                    return v;
                }
                if (auto* ms = dynamic_cast<const MatchStmt*>(blk->statements[i].get())) {
                    std::string v = lowerMatch(ms, true);
                    if (newScope) { emitScopeDrops(); dropScopes.pop_back(); }
                    return v;
                }
                if (auto* subB = dynamic_cast<const BlockStmt*>(blk->statements[i].get())) {
                    std::string v = lowerBlockValue(subB, true);
                    if (newScope) { emitScopeDrops(); dropScopes.pop_back(); }
                    return v;
                }
            }
            lowerStmt(blk->statements[i].get());
        }
        std::string tailVal;
        if (blk->tailExpr && !block().isTerminated()) {
            tailVal = lowerValueExpr(blk->tailExpr.get());
            emit(MIRInst{MIRInst::Kind::Eval, "", tailVal, -1, -1});
        }
        if (newScope) {
            emitScopeDrops();
            dropScopes.pop_back();
        }
        return tailVal;
    }

    void lowerBlock(const BlockStmt* blk, bool newScope) {
        (void)lowerBlockValue(blk, newScope);
    }

    std::string lowerIf(const IfStmt* ifs, bool wantValue) {
        int mergeBB = newBlock("if.merge");
        std::string res = wantValue ? nextTemp() : "";
        auto lowerBranch = [&](const IfBranch& br) {
            std::string condStr = lowerValueExpr(br.condition.get());
            int thenBB = newBlock("if.then");
            int elseBB = newBlock("if.next");
            emit(MIRInst{MIRInst::Kind::CondBr, "", condStr, thenBB, elseBB});
            curBB = thenBB;
            dropScopes.emplace_back();
            if (br.letPattern) {
                std::vector<std::string> names;
                collectPatternBindings(br.letPattern.get(), names);
                for (const auto& nm : names) {
                    emit(MIRInst{MIRInst::Kind::Assign, nm, condStr + "." + nm, -1, -1});
                }
            }
            std::string bv = lowerBlockValue(br.body.get(), false);
            if (wantValue && !block().isTerminated() && !bv.empty()) {
                emit(MIRInst{MIRInst::Kind::Assign, res, bv, -1, -1});
            }
            emitScopeDrops();
            dropScopes.pop_back();
            emitBranchIfOpen(mergeBB);
            curBB = elseBB;
        };
        lowerBranch(ifs->ifBranch);
        for (const auto& eb : ifs->elseIfBranches) lowerBranch(eb);
        if (ifs->elseBranch) {
            std::string ebv = lowerBlockValue(ifs->elseBranch.get(), true);
            if (wantValue && !block().isTerminated() && !ebv.empty()) {
                emit(MIRInst{MIRInst::Kind::Assign, res, ebv, -1, -1});
            }
        }
        emitBranchIfOpen(mergeBB);
        curBB = mergeBB;
        return res;
    }

    std::string lowerMatch(const MatchStmt* ms, bool wantValue) {
        std::string scrStr = lowerValueExpr(ms->scrutinee.get());
        int mergeBB = newBlock("match.merge");
        std::string res = wantValue ? nextTemp() : "";
        bool isExhaustive = (ms->defaultArm != nullptr);
        std::unordered_set<std::string> coveredVariants;
        TypePtr scrTy = sema.getExprType(ms->scrutinee.get());

        for (const auto& arm : ms->arms) {
            int armBB = newBlock("match.arm");
            int nextBB = newBlock("match.next");
            emit(MIRInst{MIRInst::Kind::CondBr, "", scrStr + " == " + summarizeExpr(arm.pattern.get()), armBB, nextBB});
            if (!arm.guard && arm.extraPatterns.empty() && !arm.rangeEnd) {
                if (auto* id = dynamic_cast<const IdentExpr*>(arm.pattern.get())) {
                    if (id->name == "_") isExhaustive = true;
                    else coveredVariants.insert(id->name);
                } else if (auto* mem = dynamic_cast<const MemberExpr*>(arm.pattern.get())) {
                    coveredVariants.insert(mem->member);
                } else if (auto* call = dynamic_cast<const CallExpr*>(arm.pattern.get())) {
                    if (auto* cid = dynamic_cast<const IdentExpr*>(call->callee.get())) coveredVariants.insert(cid->name);
                    else if (auto* cmem = dynamic_cast<const MemberExpr*>(call->callee.get())) coveredVariants.insert(cmem->member);
                }
            }
            curBB = armBB;
            dropScopes.emplace_back();
            std::vector<std::string> names;
            collectPatternBindings(arm.pattern.get(), names);
            for (const auto& nm : names) {
                emit(MIRInst{MIRInst::Kind::Assign, nm, scrStr + "." + nm, -1, -1});
            }
            if (arm.guard) {
                std::string gStr = lowerValueExpr(arm.guard.get());
                int guardOkBB = newBlock("match.body");
                emit(MIRInst{MIRInst::Kind::CondBr, "", gStr, guardOkBB, nextBB});
                curBB = guardOkBB;
            }
            std::string av = lowerBlockValue(arm.body.get(), false);
            if (wantValue && !block().isTerminated() && !av.empty()) {
                emit(MIRInst{MIRInst::Kind::Assign, res, av, -1, -1});
            }
            emitScopeDrops();
            dropScopes.pop_back();
            emitBranchIfOpen(mergeBB);
            curBB = nextBB;
        }
        if (scrTy && scrTy->kind == TypeKind::ENUM && !scrTy->enumVariants.empty()) {
            bool allCov = true;
            for (const auto& [vName, _] : scrTy->enumVariants) {
                if (!coveredVariants.count(vName)) { allCov = false; break; }
            }
            if (allCov) isExhaustive = true;
        }
        if (ms->defaultArm) {
            std::string dv = lowerBlockValue(ms->defaultArm.get(), true);
            if (wantValue && !block().isTerminated() && !dv.empty()) {
                emit(MIRInst{MIRInst::Kind::Assign, res, dv, -1, -1});
            }
            emitBranchIfOpen(mergeBB);
        } else if (isExhaustive) {
            emit(MIRInst{MIRInst::Kind::Unreachable, "", "", -1, -1});
        } else {
            emitBranchIfOpen(mergeBB);
        }
        curBB = mergeBB;
        return res;
    }

    void lowerStmt(const Stmt* s) {
        if (!s || block().isTerminated()) return;
        if (auto* b = dynamic_cast<const BlockStmt*>(s)) {
            lowerBlock(b, true);
        } else if (auto* vd = dynamic_cast<const VarDeclStmt*>(s)) {
            emit(MIRInst{MIRInst::Kind::Assign, vd->name, lowerValueExpr(vd->initializer.get()), -1, -1});
            TypePtr vt = sema.getVarType(vd);
            if (vt && vt->kind == TypeKind::CLASS && vt->hasDestructor && !dropScopes.empty()) {
                dropScopes.back().push_back(vd->name);
            }
        } else if (auto* dd = dynamic_cast<const DestructureDeclStmt*>(s)) {
            std::string initStr = lowerValueExpr(dd->initializer.get());
            for (size_t bi = 0; bi < dd->bindings.size(); ++bi) {
                const auto& b = dd->bindings[bi];
                std::string suffix = (!b.fieldName.empty()) ? b.fieldName : std::to_string(bi);
                emit(MIRInst{MIRInst::Kind::Assign, b.localName, initStr + "." + suffix, -1, -1});
            }
        } else if (auto* as = dynamic_cast<const AssignStmt*>(s)) {
            emit(MIRInst{MIRInst::Kind::Assign, summarizeExpr(as->target.get()),
                         lowerValueExpr(as->value.get()), -1, -1});
        } else if (auto* es = dynamic_cast<const ExprStmt*>(s)) {
            std::string ev = lowerValueExpr(es->expr.get());
            emit(MIRInst{MIRInst::Kind::Eval, "", ev, -1, -1});
        } else if (auto* le = dynamic_cast<const LetElseStmt*>(s)) {
            std::string scrStr = lowerValueExpr(le->scrutinee.get());
            if (le->elseBlock) {
                int okBB = newBlock("let.ok");
                int elseBB = newBlock("let.else");
                emit(MIRInst{MIRInst::Kind::CondBr, "", scrStr, okBB, elseBB});
                curBB = elseBB;
                lowerBlock(le->elseBlock.get(), true);
                if (!block().isTerminated()) {
                    emit(MIRInst{MIRInst::Kind::Unreachable, "", "", -1, -1});
                }
                curBB = okBB;
            }
            std::vector<std::string> names;
            collectPatternBindings(le->pattern.get(), names);
            for (const auto& nm : names) {
                emit(MIRInst{MIRInst::Kind::Assign, nm, scrStr + "." + nm, -1, -1});
            }
        } else if (auto* ds = dynamic_cast<const DeferStmt*>(s)) {
            if (!dropScopes.empty()) {
                dropScopes.back().push_back(ds->onErrorOnly ? "<errdefer>" : "<defer>");
            }
        } else if (auto* rs = dynamic_cast<const ReturnStmt*>(s)) {
            emitAllDrops();
            emit(MIRInst{MIRInst::Kind::Return, "", rs->value ? lowerValueExpr(rs->value.get()) : "", -1, -1});
        } else if (auto* bs = dynamic_cast<const BreakStmt*>(s)) {
            if (!loopStack.empty()) {
                LoopBBs tgt = loopStack.back();
                if (!bs->label.empty()) {
                    for (auto it = loopStack.rbegin(); it != loopStack.rend(); ++it) {
                        if (it->label == bs->label) { tgt = *it; break; }
                    }
                }
                emitDropsDownTo(tgt.scopeDepth);
                emitBranchIfOpen(tgt.breakBB);
            }
        } else if (auto* cs = dynamic_cast<const ContinueStmt*>(s)) {
            if (!loopStack.empty()) {
                LoopBBs tgt = loopStack.back();
                if (!cs->label.empty()) {
                    for (auto it = loopStack.rbegin(); it != loopStack.rend(); ++it) {
                        if (it->label == cs->label) { tgt = *it; break; }
                    }
                }
                emitDropsDownTo(tgt.scopeDepth);
                emitBranchIfOpen(tgt.continueBB);
            }
        } else if (auto* ifs = dynamic_cast<const IfStmt*>(s)) {
            (void)lowerIf(ifs, false);
        } else if (auto* ws = dynamic_cast<const WhileStmt*>(s)) {
            int condBB = newBlock("while.cond");
            int bodyBB = newBlock("while.body");
            int afterBB = newBlock("while.end");
            emitBranchIfOpen(condBB);
            curBB = condBB;
            emit(MIRInst{MIRInst::Kind::CondBr, "", lowerValueExpr(ws->condition.get()), bodyBB, afterBB});
            loopStack.push_back({condBB, afterBB, dropScopes.size(), ws->label});
            curBB = bodyBB;
            dropScopes.emplace_back();
            if (ws->letPattern) {
                std::vector<std::string> names;
                collectPatternBindings(ws->letPattern.get(), names);
                for (const auto& nm : names) {
                    emit(MIRInst{MIRInst::Kind::Assign, nm, "<while.pat>." + nm, -1, -1});
                }
            }
            lowerBlock(ws->body.get(), false);
            emitScopeDrops();
            dropScopes.pop_back();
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
                emit(MIRInst{MIRInst::Kind::CondBr, "", lowerValueExpr(fs->condition.get()), bodyBB, afterBB});
            } else {
                emitBranchIfOpen(bodyBB);
            }
            loopStack.push_back({stepBB, afterBB, dropScopes.size(), fs->label});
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
            (void)lowerValueExpr(fes->collection.get());
            if (fes->rangeEnd) (void)lowerValueExpr(fes->rangeEnd.get());
            int condBB = newBlock("foreach.cond");
            int bodyBB = newBlock("foreach.body");
            int afterBB = newBlock("foreach.end");
            emitBranchIfOpen(condBB);
            curBB = condBB;
            emit(MIRInst{MIRInst::Kind::CondBr, "", "has_next(" + fes->varName + ")", bodyBB, afterBB});
            loopStack.push_back({condBB, afterBB, dropScopes.size(), fes->label});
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
            loopStack.push_back({condBB, afterBB, dropScopes.size(), dws->label});
            curBB = bodyBB;
            lowerBlock(dws->body.get(), true);
            emitBranchIfOpen(condBB);
            curBB = condBB;
            emit(MIRInst{MIRInst::Kind::CondBr, "", lowerValueExpr(dws->condition.get()), bodyBB, afterBB});
            loopStack.pop_back();
            curBB = afterBB;
        } else if (auto* ms = dynamic_cast<const MatchStmt*>(s)) {
            (void)lowerMatch(ms, false);
        }
    }

    MIRFunction finish(const BlockStmt* body) {
        dropScopes.emplace_back();
        if (fn.isVoid) {
            lowerBlock(body, false);
        } else {
            std::string tv = lowerBlockValue(body, false);
            if (!block().isTerminated() && body && body->tailExpr && !tv.empty()) {
                emitScopeDrops();
                emit(MIRInst{MIRInst::Kind::Return, "", tv, -1, -1});
            }
        }
        emitScopeDrops();
        dropScopes.pop_back();
        if (fn.isVoid && !block().isTerminated()) {
            emit(MIRInst{MIRInst::Kind::Return, "", "", -1, -1});
        }

        MIRBuilder::optimizeFunction(fn);

        // Analyze reachability & missing returns on non-void paths using flat worklist
        if (!fn.isVoid && !fn.blocks.empty()) {
            std::vector<uint8_t> visited(fn.blocks.size(), 0);
            std::vector<int> worklist;
            worklist.reserve(fn.blocks.size());
            worklist.push_back(0);
            visited[0] = 1;
            for (size_t wi = 0; wi < worklist.size(); ++wi) {
                const auto& b = fn.blocks[worklist[wi]];
                if (b.insts.empty() ||
                    (b.insts.back().kind != MIRInst::Kind::Return &&
                     b.insts.back().kind != MIRInst::Kind::Branch &&
                     b.insts.back().kind != MIRInst::Kind::CondBr &&
                     b.insts.back().kind != MIRInst::Kind::Unreachable)) {
                    fn.hasMissingReturnPath = true;
                }
                if (!b.insts.empty()) {
                    const auto& last = b.insts.back();
                    if (last.targetBB >= 0 && last.targetBB < static_cast<int>(fn.blocks.size()) && !visited[last.targetBB]) {
                        visited[last.targetBB] = 1;
                        worklist.push_back(last.targetBB);
                    }
                    if (last.falseBB >= 0 && last.falseBB < static_cast<int>(fn.blocks.size()) && !visited[last.falseBB]) {
                        visited[last.falseBB] = 1;
                        worklist.push_back(last.falseBB);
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
    for (const auto& fn : functions) {
        ofs << fn.dump() << "\n";
    }
    return static_cast<bool>(ofs);
}

void MIRBuilder::optimizeFunction(MIRFunction& fn) {
    if (fn.blocks.empty()) return;

    // Pass 1: Constant & trivial CondBr folding + dead Eval cleanup
    for (auto& b : fn.blocks) {
        if (b.insts.empty()) continue;
        auto& last = b.insts.back();
        if (last.kind == MIRInst::Kind::CondBr) {
            if (last.rhs == "aam" || last.rhs == "true") {
                last.kind = MIRInst::Kind::Branch;
                last.rhs.clear();
                last.falseBB = -1;
            } else if (last.rhs == "illai" || last.rhs == "false") {
                last.kind = MIRInst::Kind::Branch;
                last.rhs.clear();
                last.targetBB = last.falseBB;
                last.falseBB = -1;
            } else if (last.targetBB == last.falseBB) {
                last.kind = MIRInst::Kind::Branch;
                last.rhs.clear();
                last.falseBB = -1;
            }
        }
    }

    // Pass 2: Jump threading over pure trampoline blocks (single `Branch` instruction)
    auto followTrampoline = [&](int target) -> int {
        int steps = 0;
        while (target >= 0 && target < static_cast<int>(fn.blocks.size()) && steps < 32) {
            const auto& tb = fn.blocks[target];
            if (tb.insts.size() == 1 && tb.insts[0].kind == MIRInst::Kind::Branch &&
                tb.insts[0].targetBB != target) {
                target = tb.insts[0].targetBB;
                ++steps;
            } else {
                break;
            }
        }
        return target;
    };
    for (auto& b : fn.blocks) {
        if (b.insts.empty()) continue;
        auto& last = b.insts.back();
        if (last.kind == MIRInst::Kind::Branch || last.kind == MIRInst::Kind::CondBr) {
            if (last.targetBB >= 0) last.targetBB = followTrampoline(last.targetBB);
            if (last.falseBB >= 0) last.falseBB = followTrampoline(last.falseBB);
            if (last.kind == MIRInst::Kind::CondBr && last.targetBB == last.falseBB) {
                last.kind = MIRInst::Kind::Branch;
                last.rhs.clear();
                last.falseBB = -1;
            }
        }
    }

    // Pass 3: Unreachable basic block pruning & ID compaction
    std::vector<uint8_t> reachable(fn.blocks.size(), 0);
    std::vector<int> worklist;
    worklist.reserve(fn.blocks.size());
    reachable[0] = 1;
    worklist.push_back(0);
    for (size_t wi = 0; wi < worklist.size(); ++wi) {
        const auto& b = fn.blocks[worklist[wi]];
        if (b.insts.empty()) continue;
        const auto& last = b.insts.back();
        if (last.targetBB >= 0 && last.targetBB < static_cast<int>(fn.blocks.size()) && !reachable[last.targetBB]) {
            reachable[last.targetBB] = 1;
            worklist.push_back(last.targetBB);
        }
        if (last.falseBB >= 0 && last.falseBB < static_cast<int>(fn.blocks.size()) && !reachable[last.falseBB]) {
            reachable[last.falseBB] = 1;
            worklist.push_back(last.falseBB);
        }
    }
    if (worklist.size() < fn.blocks.size()) {
        std::vector<int> idMap(fn.blocks.size(), -1);
        std::vector<MIRBasicBlock> compacted;
        compacted.reserve(worklist.size());
        for (size_t oldId = 0; oldId < fn.blocks.size(); ++oldId) {
            if (reachable[oldId]) {
                int newId = static_cast<int>(compacted.size());
                idMap[oldId] = newId;
                compacted.push_back(std::move(fn.blocks[oldId]));
                compacted.back().id = newId;
            }
        }
        for (auto& b : compacted) {
            if (b.insts.empty()) continue;
            auto& last = b.insts.back();
            if (last.targetBB >= 0) last.targetBB = idMap[last.targetBB];
            if (last.falseBB >= 0) last.falseBB = idMap[last.falseBB];
        }
        fn.blocks = std::move(compacted);
    }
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
                TypePtr rTy;
                if (clsTy) {
                    if (auto mit = clsTy->methods.find(m->name); mit != clsTy->methods.end() && mit->second.funcType) {
                        rTy = mit->second.funcType->returnType;
                    }
                }
                lowerOne(m.get(), cls->name + "__" + m->name, rTy);
            }
        } else if (auto* extb = dynamic_cast<const ExtBlockDecl*>(decl.get())) {
            TypePtr tTy = sema.lookupType(extb->targetName);
            for (const auto& m : extb->methods) {
                TypePtr rTy;
                if (tTy) {
                    if (auto mit = tTy->methods.find(m->name); mit != tTy->methods.end() && mit->second.funcType) {
                        rTy = mit->second.funcType->returnType;
                    }
                }
                lowerOne(m.get(), extb->targetName + "__" + m->name, rTy);
            }
        }
    }
    return out;
}

} // namespace iyal
