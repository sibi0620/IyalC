#pragma once

#include "ast/AST.hpp"
#include <string>
#include <unordered_map>

namespace iyal {

class ASTCloner {
public:
    explicit ASTCloner(const std::unordered_map<std::string, const TypeNode*>& typeSub,
                       bool preserveGenerics = false)
        : typeSub_(typeSub), preserveGenerics_(preserveGenerics) {}

    std::unique_ptr<TypeNode> cloneType(const TypeNode* n) const {
        if (!n) return nullptr;
        if (auto* p = dynamic_cast<const PrimitiveTypeNode*>(n)) {
            return std::make_unique<PrimitiveTypeNode>(p->loc, p->kind);
        }
        if (auto* nm = dynamic_cast<const NamedTypeNode*>(n)) {
            if (nm->qualifier.empty() && nm->typeArgs.empty()) {
                auto it = typeSub_.find(nm->name);
                if (it != typeSub_.end()) {
                    return ASTCloner({}, preserveGenerics_).cloneType(it->second);
                }
            }
            std::vector<std::unique_ptr<TypeNode>> args;
            for (const auto& a : nm->typeArgs) args.push_back(cloneType(a.get()));
            return std::make_unique<NamedTypeNode>(nm->loc, nm->name, std::move(args), nm->qualifier);
        }
        if (auto* ptr = dynamic_cast<const PointerTypeNode*>(n)) {
            return std::make_unique<PointerTypeNode>(ptr->loc, cloneType(ptr->pointee.get()));
        }
        if (auto* arr = dynamic_cast<const ArrayTypeNode*>(n)) {
            return std::make_unique<ArrayTypeNode>(arr->loc, cloneType(arr->elementType.get()),
                                                   arr->size, cloneExpr(arr->sizeExpr.get()));
        }
        if (auto* sl = dynamic_cast<const SliceTypeNode*>(n)) {
            return std::make_unique<SliceTypeNode>(sl->loc, cloneType(sl->elementType.get()));
        }
        if (auto* fn = dynamic_cast<const FuncTypeNode*>(n)) {
            std::vector<std::unique_ptr<TypeNode>> pts;
            for (const auto& pt : fn->paramTypes) pts.push_back(cloneType(pt.get()));
            return std::make_unique<FuncTypeNode>(fn->loc, std::move(pts), cloneType(fn->returnType.get()));
        }
        if (auto* tup = dynamic_cast<const TupleTypeNode*>(n)) {
            std::vector<std::unique_ptr<TypeNode>> els;
            for (const auto& el : tup->elements) els.push_back(cloneType(el.get()));
            return std::make_unique<TupleTypeNode>(tup->loc, std::move(els));
        }
        return nullptr;
    }

    std::unique_ptr<Expr> cloneExpr(const Expr* e) const {
        if (!e) return nullptr;
        if (auto* i = dynamic_cast<const IntLitExpr*>(e)) return std::make_unique<IntLitExpr>(i->loc, i->value, i->suffixType);
        if (auto* f = dynamic_cast<const FloatLitExpr*>(e)) return std::make_unique<FloatLitExpr>(f->loc, f->value, f->suffixType);
        if (auto* c = dynamic_cast<const CharLitExpr*>(e)) return std::make_unique<CharLitExpr>(c->loc, c->value);
        if (auto* s = dynamic_cast<const StringLitExpr*>(e)) return std::make_unique<StringLitExpr>(s->loc, s->value);
        if (auto* is = dynamic_cast<const InterpStringExpr*>(e)) {
            auto c = std::make_unique<InterpStringExpr>(is->loc);
            c->literals = is->literals;
            for (const auto& ex : is->exprs) c->exprs.push_back(cloneExpr(ex.get()));
            return c;
        }
        if (auto* b = dynamic_cast<const BoolLitExpr*>(e)) return std::make_unique<BoolLitExpr>(b->loc, b->value);
        if (auto* nl = dynamic_cast<const NullLitExpr*>(e)) return std::make_unique<NullLitExpr>(nl->loc);
        if (auto* th = dynamic_cast<const ThisExpr*>(e)) return std::make_unique<ThisExpr>(th->loc);
        if (auto* id = dynamic_cast<const IdentExpr*>(e)) {
            std::vector<std::unique_ptr<TypeNode>> args;
            for (const auto& a : id->typeArgs) args.push_back(cloneType(a.get()));
            return std::make_unique<IdentExpr>(id->loc, id->name, std::move(args));
        }
        if (auto* un = dynamic_cast<const UnaryExpr*>(e)) {
            return std::make_unique<UnaryExpr>(un->loc, un->op, cloneExpr(un->operand.get()));
        }
        if (auto* bin = dynamic_cast<const BinaryExpr*>(e)) {
            return std::make_unique<BinaryExpr>(bin->loc, bin->op, cloneExpr(bin->lhs.get()), cloneExpr(bin->rhs.get()));
        }
        if (auto* cast = dynamic_cast<const CastExpr*>(e)) {
            return std::make_unique<CastExpr>(cast->loc, cloneExpr(cast->expr.get()), cloneType(cast->targetType.get()));
        }
        if (auto* call = dynamic_cast<const CallExpr*>(e)) {
            std::vector<std::unique_ptr<Expr>> args;
            for (const auto& a : call->args) args.push_back(cloneExpr(a.get()));
            return std::make_unique<CallExpr>(call->loc, cloneExpr(call->callee.get()),
                                              std::move(args), call->argNames);
        }
        if (auto* mem = dynamic_cast<const MemberExpr*>(e)) {
            std::vector<std::unique_ptr<TypeNode>> args;
            for (const auto& a : mem->typeArgs) args.push_back(cloneType(a.get()));
            return std::make_unique<MemberExpr>(mem->loc, cloneExpr(mem->object.get()), mem->member, std::move(args));
        }
        if (auto* idx = dynamic_cast<const IndexExpr*>(e)) {
            return std::make_unique<IndexExpr>(idx->loc, cloneExpr(idx->array.get()), cloneExpr(idx->index.get()));
        }
        if (auto* se = dynamic_cast<const SliceExpr*>(e)) {
            return std::make_unique<SliceExpr>(se->loc, cloneExpr(se->target.get()),
                                               cloneExpr(se->start.get()), cloneExpr(se->end.get()));
        }
        if (auto* sl = dynamic_cast<const StructLitExpr*>(e)) {
            std::vector<FieldInit> fields;
            for (const auto& fi : sl->fields) {
                fields.push_back(FieldInit{fi.loc, fi.name, cloneExpr(fi.value.get())});
            }
            std::vector<std::unique_ptr<TypeNode>> args;
            for (const auto& a : sl->typeArgs) args.push_back(cloneType(a.get()));
            return std::make_unique<StructLitExpr>(sl->loc, sl->typeName, std::move(fields), std::move(args), sl->qualifier);
        }
        if (auto* al = dynamic_cast<const ArrayLitExpr*>(e)) {
            std::vector<std::unique_ptr<Expr>> elems;
            for (const auto& el : al->elements) elems.push_back(cloneExpr(el.get()));
            return std::make_unique<ArrayLitExpr>(al->loc, std::move(elems), cloneExpr(al->repeatCount.get()));
        }
        if (auto* tl = dynamic_cast<const TupleLitExpr*>(e)) {
            std::vector<std::unique_ptr<Expr>> elems;
            for (const auto& el : tl->elements) elems.push_back(cloneExpr(el.get()));
            return std::make_unique<TupleLitExpr>(tl->loc, std::move(elems));
        }
        if (auto* sz = dynamic_cast<const SizeOfExpr*>(e)) {
            return std::make_unique<SizeOfExpr>(sz->loc, cloneType(sz->targetType.get()));
        }
        if (auto* mc = dynamic_cast<const MacroCallExpr*>(e)) {
            std::vector<std::unique_ptr<Expr>> args;
            for (const auto& a : mc->args) args.push_back(cloneExpr(a.get()));
            std::vector<std::unique_ptr<TypeNode>> tArgs;
            for (const auto& ta : mc->typeArgs) tArgs.push_back(cloneType(ta.get()));
            return std::make_unique<MacroCallExpr>(mc->loc, mc->name, std::move(args), std::move(tArgs));
        }
        if (auto* te = dynamic_cast<const TryExpr*>(e)) {
            return std::make_unique<TryExpr>(te->loc, cloneExpr(te->expr.get()));
        }
        if (auto* tern = dynamic_cast<const TernaryExpr*>(e)) {
            return std::make_unique<TernaryExpr>(
                tern->loc, cloneExpr(tern->cond.get()), cloneExpr(tern->thenExpr.get()), cloneExpr(tern->elseExpr.get()));
        }
        if (auto* lam = dynamic_cast<const LambdaExpr*>(e)) {
            auto c = std::make_unique<LambdaExpr>();
            c->loc = lam->loc;
            for (const auto& p : lam->params) c->params.push_back({p.first, cloneType(p.second.get())});
            c->returnType = cloneType(lam->returnType.get());
            c->body = cloneBlock(lam->body.get());
            return c;
        }
        if (auto* be = dynamic_cast<const BlockExpr*>(e)) {
            return std::make_unique<BlockExpr>(be->loc, cloneBlock(be->block.get()));
        }
        if (auto* ie = dynamic_cast<const IfExpr*>(e)) {
            auto clonedIf = std::unique_ptr<IfStmt>(static_cast<IfStmt*>(cloneStmt(ie->ifStmt.get()).release()));
            return std::make_unique<IfExpr>(ie->loc, std::move(clonedIf));
        }
        if (auto* me = dynamic_cast<const MatchExpr*>(e)) {
            auto clonedMatch = std::unique_ptr<MatchStmt>(static_cast<MatchStmt*>(cloneStmt(me->matchStmt.get()).release()));
            return std::make_unique<MatchExpr>(me->loc, std::move(clonedMatch));
        }
        return nullptr;
    }

    std::unique_ptr<BlockStmt> cloneBlock(const BlockStmt* b) const {
        if (!b) return nullptr;
        auto nb = std::make_unique<BlockStmt>(b->loc);
        for (const auto& s : b->statements) {
            if (auto cs = cloneStmt(s.get())) nb->statements.push_back(std::move(cs));
        }
        nb->tailExpr = cloneExpr(b->tailExpr.get());
        return nb;
    }

    std::unique_ptr<Stmt> cloneStmt(const Stmt* s) const {
        if (!s) return nullptr;
        if (auto* b = dynamic_cast<const BlockStmt*>(s)) return cloneBlock(b);
        if (auto* vd = dynamic_cast<const VarDeclStmt*>(s)) {
            auto n = std::make_unique<VarDeclStmt>();
            n->loc = vd->loc;
            n->isConst = vd->isConst;
            n->isMutable = vd->isMutable;
            n->isPublic = vd->isPublic;
            n->name = vd->name;
            n->typeAnnotation = cloneType(vd->typeAnnotation.get());
            n->initializer = cloneExpr(vd->initializer.get());
            return n;
        }
        if (auto* as = dynamic_cast<const AssignStmt*>(s)) {
            return std::make_unique<AssignStmt>(as->loc, cloneExpr(as->target.get()), cloneExpr(as->value.get()), as->op);
        }
        if (auto* es = dynamic_cast<const ExprStmt*>(s)) {
            return std::make_unique<ExprStmt>(es->loc, cloneExpr(es->expr.get()));
        }
        if (auto* ds = dynamic_cast<const DeferStmt*>(s)) {
            return std::make_unique<DeferStmt>(ds->loc, cloneStmt(ds->action.get()), ds->onErrorOnly);
        }
        if (auto* le = dynamic_cast<const LetElseStmt*>(s)) {
            auto n = std::make_unique<LetElseStmt>();
            n->loc = le->loc;
            n->pattern = cloneExpr(le->pattern.get());
            n->scrutinee = cloneExpr(le->scrutinee.get());
            n->elseBlock = cloneBlock(le->elseBlock.get());
            return n;
        }
        if (auto* ifs = dynamic_cast<const IfStmt*>(s)) {
            auto n = std::make_unique<IfStmt>();
            n->loc = ifs->loc;
            n->ifBranch = {ifs->ifBranch.loc, cloneExpr(ifs->ifBranch.condition.get()),
                           cloneBlock(ifs->ifBranch.body.get()), cloneExpr(ifs->ifBranch.letPattern.get())};
            for (const auto& br : ifs->elseIfBranches) {
                n->elseIfBranches.push_back({br.loc, cloneExpr(br.condition.get()),
                                             cloneBlock(br.body.get()), cloneExpr(br.letPattern.get())});
            }
            n->elseBranch = cloneBlock(ifs->elseBranch.get());
            return n;
        }
        if (auto* ws = dynamic_cast<const WhileStmt*>(s)) {
            auto n = std::make_unique<WhileStmt>();
            n->loc = ws->loc;
            n->label = ws->label;
            n->condition = cloneExpr(ws->condition.get());
            n->body = cloneBlock(ws->body.get());
            n->letPattern = cloneExpr(ws->letPattern.get());
            return n;
        }
        if (auto* dws = dynamic_cast<const DoWhileStmt*>(s)) {
            auto n = std::make_unique<DoWhileStmt>();
            n->loc = dws->loc;
            n->label = dws->label;
            n->body = cloneBlock(dws->body.get());
            n->condition = cloneExpr(dws->condition.get());
            return n;
        }
        if (auto* fs = dynamic_cast<const ForStmt*>(s)) {
            auto n = std::make_unique<ForStmt>();
            n->loc = fs->loc;
            n->label = fs->label;
            n->init = cloneStmt(fs->init.get());
            n->condition = cloneExpr(fs->condition.get());
            n->step = cloneStmt(fs->step.get());
            n->body = cloneBlock(fs->body.get());
            return n;
        }
        if (auto* fes = dynamic_cast<const ForeachStmt*>(s)) {
            auto n = std::make_unique<ForeachStmt>();
            n->loc = fes->loc;
            n->label = fes->label;
            n->varName = fes->varName;
            n->varNames = fes->varNames;
            n->varLocs = fes->varLocs;
            n->collection = cloneExpr(fes->collection.get());
            n->rangeEnd = cloneExpr(fes->rangeEnd.get());
            n->rangeInclusive = fes->rangeInclusive;
            n->body = cloneBlock(fes->body.get());
            return n;
        }
        if (auto* ms = dynamic_cast<const MatchStmt*>(s)) {
            auto n = std::make_unique<MatchStmt>();
            n->loc = ms->loc;
            n->scrutinee = cloneExpr(ms->scrutinee.get());
            for (const auto& arm : ms->arms) {
                MatchArm clonedArm;
                clonedArm.loc = arm.loc;
                clonedArm.pattern = cloneExpr(arm.pattern.get());
                for (const auto& ep : arm.extraPatterns) {
                    clonedArm.extraPatterns.push_back(cloneExpr(ep.get()));
                }
                clonedArm.rangeEnd = cloneExpr(arm.rangeEnd.get());
                clonedArm.rangeInclusive = arm.rangeInclusive;
                clonedArm.bindingName = arm.bindingName;
                clonedArm.body = cloneBlock(arm.body.get());
                clonedArm.guard = cloneExpr(arm.guard.get());
                n->arms.push_back(std::move(clonedArm));
            }
            n->defaultArm = cloneBlock(ms->defaultArm.get());
            return n;
        }
        if (auto* dd = dynamic_cast<const DestructureDeclStmt*>(s)) {
            auto n = std::make_unique<DestructureDeclStmt>();
            n->loc = dd->loc;
            n->isTuple = dd->isTuple;
            n->bindings = dd->bindings;
            n->initializer = cloneExpr(dd->initializer.get());
            return n;
        }
        if (auto* rs = dynamic_cast<const ReturnStmt*>(s)) {
            auto n = std::make_unique<ReturnStmt>();
            n->loc = rs->loc;
            n->value = cloneExpr(rs->value.get());
            return n;
        }
        if (auto* br = dynamic_cast<const BreakStmt*>(s)) return std::make_unique<BreakStmt>(br->loc, br->label);
        if (auto* ct = dynamic_cast<const ContinueStmt*>(s)) return std::make_unique<ContinueStmt>(ct->loc, ct->label);
        if (dynamic_cast<const StructDecl*>(s) || dynamic_cast<const EnumDecl*>(s) ||
            dynamic_cast<const ClassDecl*>(s) || dynamic_cast<const TypeAliasDecl*>(s)) {
            return cloneTopLevelDecl(s);
        }
        return nullptr;
    }

    std::unique_ptr<FuncDecl> cloneFunc(const FuncDecl* fn, const std::string& newName) const {
        auto n = std::make_unique<FuncDecl>();
        n->loc = fn->loc;
        n->name = newName;
        if (preserveGenerics_) {
            n->typeParams = fn->typeParams;
            n->typeParamBounds = fn->typeParamBounds;
        } else if (!fn->typeParams.empty()) {
            for (const auto& tp : fn->typeParams) {
                if (typeSub_.find(tp) == typeSub_.end()) {
                    n->typeParams.push_back(tp);
                    auto bit = fn->typeParamBounds.find(tp);
                    if (bit != fn->typeParamBounds.end()) n->typeParamBounds[tp] = bit->second;
                }
            }
        }
        n->isPublic = fn->isPublic;
        n->isInline = fn->isInline;
        n->isNoInline = fn->isNoInline;
        n->isExportC = fn->isExportC;
        n->isNaked = fn->isNaked;
        n->isConst = fn->isConst;
        for (const auto& p : fn->params) {
            n->params.push_back({p.loc, p.name, cloneType(p.type.get()), cloneExpr(p.defaultValue.get())});
        }
        n->returnType = cloneType(fn->returnType.get());
        n->body = cloneBlock(fn->body.get());
        return n;
    }

    std::unique_ptr<ExternDecl> cloneExtern(const ExternDecl* ext) const {
        auto n = std::make_unique<ExternDecl>();
        n->loc = ext->loc;
        n->abi = ext->abi;
        n->name = ext->name;
        n->linkName = ext->linkName;
        n->isVariadic = ext->isVariadic;
        n->isPublic = ext->isPublic;
        for (const auto& p : ext->params) {
            n->params.push_back({p.loc, p.name, cloneType(p.type.get()), cloneExpr(p.defaultValue.get())});
        }
        n->returnType = cloneType(ext->returnType.get());
        return n;
    }

    std::unique_ptr<StructDecl> cloneStruct(const StructDecl* st, const std::string& newName) const {
        auto n = std::make_unique<StructDecl>();
        n->loc = st->loc;
        n->name = newName;
        if (preserveGenerics_) {
            n->typeParams = st->typeParams;
            n->typeParamBounds = st->typeParamBounds;
        }
        n->isPublic = st->isPublic;
        n->isPacked = st->isPacked;
        n->alignment = st->alignment;
        for (const auto& f : st->fields) {
            n->fields.push_back({f.loc, f.name, cloneType(f.type.get()), f.isPublic, cloneExpr(f.defaultValue.get())});
        }
        return n;
    }

    std::unique_ptr<EnumDecl> cloneEnum(const EnumDecl* en, const std::string& newName) const {
        auto n = std::make_unique<EnumDecl>();
        n->loc = en->loc;
        n->name = newName;
        if (preserveGenerics_) {
            n->typeParams = en->typeParams;
            n->typeParamBounds = en->typeParamBounds;
        }
        n->isPublic = en->isPublic;
        for (const auto& v : en->variants) {
            n->variants.push_back(EnumVariantDecl{v.loc, v.name, cloneType(v.payloadType.get())});
        }
        return n;
    }

    std::unique_ptr<ClassDecl> cloneClass(const ClassDecl* cls, const std::string& newName) const {
        auto n = std::make_unique<ClassDecl>();
        n->loc = cls->loc;
        n->name = newName;
        if (preserveGenerics_) {
            n->typeParams = cls->typeParams;
            n->typeParamBounds = cls->typeParamBounds;
        }
        n->isPublic = cls->isPublic;
        n->isPacked = cls->isPacked;
        n->alignment = cls->alignment;
        n->interfaces = cls->interfaces;
        for (const auto& f : cls->fields) {
            n->fields.push_back({f.loc, f.name, cloneType(f.type.get()), f.isPublic, cloneExpr(f.defaultValue.get())});
        }
        for (const auto& ctor : cls->constructors) {
            ConstructorDecl nc;
            nc.loc = ctor.loc;
            nc.isPublic = ctor.isPublic;
            for (const auto& p : ctor.params) {
                nc.params.push_back({p.loc, p.name, cloneType(p.type.get()), cloneExpr(p.defaultValue.get())});
            }
            nc.body = cloneBlock(ctor.body.get());
            n->constructors.push_back(std::move(nc));
        }
        if (cls->destructor) {
            n->destructorLoc = cls->destructorLoc;
            n->destructor = cloneBlock(cls->destructor.get());
        }
        for (const auto& m : cls->methods) {
            n->methods.push_back(cloneFunc(m.get(), m->name));
        }
        return n;
    }

    std::unique_ptr<InterfaceDecl> cloneInterface(const InterfaceDecl* iface) const {
        auto n = std::make_unique<InterfaceDecl>();
        n->loc = iface->loc;
        n->name = iface->name;
        if (preserveGenerics_) {
            n->typeParams = iface->typeParams;
            n->typeParamBounds = iface->typeParamBounds;
        }
        n->isPublic = iface->isPublic;
        for (const auto& m : iface->methods) {
            n->methods.push_back(cloneFunc(m.get(), m->name));
        }
        return n;
    }

    std::unique_ptr<Stmt> cloneTopLevelDecl(const Stmt* s) const {
        if (!s) return nullptr;
        auto finish = [&](std::unique_ptr<Stmt> cloned) -> std::unique_ptr<Stmt> {
            if (cloned) {
                cloned->targetOsFilter = s->targetOsFilter;
                cloned->targetArchFilter = s->targetArchFilter;
            }
            return cloned;
        };
        if (auto* fn = dynamic_cast<const FuncDecl*>(s)) return finish(cloneFunc(fn, fn->name));
        if (auto* ext = dynamic_cast<const ExternDecl*>(s)) return finish(cloneExtern(ext));
        if (auto* st = dynamic_cast<const StructDecl*>(s)) return finish(cloneStruct(st, st->name));
        if (auto* en = dynamic_cast<const EnumDecl*>(s)) return finish(cloneEnum(en, en->name));
        if (auto* cls = dynamic_cast<const ClassDecl*>(s)) return finish(cloneClass(cls, cls->name));
        if (auto* iface = dynamic_cast<const InterfaceDecl*>(s)) return finish(cloneInterface(iface));
        if (auto* extb = dynamic_cast<const ExtBlockDecl*>(s)) {
            auto n = std::make_unique<ExtBlockDecl>();
            n->loc = extb->loc;
            n->targetName = extb->targetName;
            n->isPublic = extb->isPublic;
            for (const auto& m : extb->methods) n->methods.push_back(cloneFunc(m.get(), m->name));
            return finish(std::move(n));
        }
        if (auto* ta = dynamic_cast<const TypeAliasDecl*>(s)) {
            auto n = std::make_unique<TypeAliasDecl>();
            n->loc = ta->loc;
            n->name = ta->name;
            if (preserveGenerics_) {
                n->typeParams = ta->typeParams;
                n->typeParamBounds = ta->typeParamBounds;
            }
            n->isPublic = ta->isPublic;
            n->targetType = cloneType(ta->targetType.get());
            return finish(std::move(n));
        }
        if (auto* imp = dynamic_cast<const ImportDecl*>(s)) {
            auto n = std::make_unique<ImportDecl>();
            n->loc = imp->loc;
            n->path = imp->path;
            n->libName = imp->libName;
            n->isReexport = imp->isReexport;
            n->isPublic = imp->isPublic;
            n->items = imp->items;
            n->itemSpecs = imp->itemSpecs;
            n->alias = imp->alias;
            return finish(std::move(n));
        }
        if (auto* ga = dynamic_cast<const GlobalAsmDecl*>(s)) {
            auto n = std::make_unique<GlobalAsmDecl>();
            n->loc = ga->loc;
            n->code = ga->code;
            n->isIntel = ga->isIntel;
            n->isPublic = ga->isPublic;
            return finish(std::move(n));
        }
        if (auto* td = dynamic_cast<const TestDecl*>(s)) {
            auto n = std::make_unique<TestDecl>();
            n->loc = td->loc;
            n->name = td->name;
            n->isPublic = td->isPublic;
            n->body = cloneBlock(td->body.get());
            return finish(std::move(n));
        }
        return finish(cloneStmt(s));
    }

    std::unique_ptr<Program> cloneProgram(const Program& prog) const {
        auto out = std::make_unique<Program>();
        out->isModule = prog.isModule;
        out->isFfiModule = prog.isFfiModule;
        out->moduleName = prog.moduleName;
        out->moduleLoc = prog.moduleLoc;
        out->declarations.reserve(prog.declarations.size());
        for (const auto& d : prog.declarations) {
            if (auto cloned = cloneTopLevelDecl(d.get())) {
                out->declarations.push_back(std::move(cloned));
            }
        }
        return out;
    }

private:
    const std::unordered_map<std::string, const TypeNode*>& typeSub_;
    bool preserveGenerics_ = false;
};

} // namespace iyal
