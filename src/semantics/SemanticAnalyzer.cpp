#include "semantics/SemanticAnalyzer.hpp"
#include "semantics/ASTCloner.hpp"
#include <algorithm>
#include <functional>

namespace iyal
{

    void SemanticAnalyzer::pushScope()
    {
        scopes_.emplace_back();
    }

    void SemanticAnalyzer::popScope()
    {
        if (scopes_.empty())
            return;
        if (scopes_.size() > 1)
        {
            for (const auto &kv : scopes_.back())
            {
                const Symbol &s = kv.second;
                if (s.isLocalVar && !s.isUsed && !s.name.empty() && s.name[0] != '_' &&
                    !(s.type && s.type->hasDestructor))
                {
                    warn(s.loc, "Unused variable '" + s.name + "'", "Prefix with '_' to silence");
                }
            }
        }
        scopes_.pop_back();
    }

    bool SemanticAnalyzer::declareSymbol(const Symbol &sym)
    {
        if (scopes_.empty())
            return false;
        auto &current = scopes_.back();
        if (current.find(sym.name) != current.end())
        {
            return false;
        }
        current[sym.name] = sym;
        allDeclaredSymbols_[sym.name] = sym;
        return true;
    }

    const Symbol *SemanticAnalyzer::lookupSymbol(const std::string &name) const
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            auto found = it->find(name);
            if (found != it->end())
                return &found->second;
        }
        return nullptr;
    }

    const Symbol *SemanticAnalyzer::lookupSymbolWithDepth(const std::string &name, size_t *outDepth) const
    {
        for (size_t i = scopes_.size(); i > 0; --i)
        {
            auto found = scopes_[i - 1].find(name);
            if (found != scopes_[i - 1].end())
            {
                if (outDepth)
                    *outDepth = i - 1;
                return &found->second;
            }
        }
        return nullptr;
    }

    const std::vector<SemanticAnalyzer::CapturedVar> &SemanticAnalyzer::getLambdaCaptures(const LambdaExpr *lam) const
    {
        static const std::vector<CapturedVar> empty;
        auto it = lambdaCaptures_.find(lam);
        return it != lambdaCaptures_.end() ? it->second : empty;
    }

    const std::vector<const Expr *> &SemanticAnalyzer::getResolvedCallArgs(const CallExpr *call) const
    {
        static const std::vector<const Expr *> empty;
        auto it = resolvedCallArgs_.find(call);
        return it != resolvedCallArgs_.end() ? it->second : empty;
    }

    size_t SemanticAnalyzer::getResolvedCtorIndex(const CallExpr *call) const
    {
        auto it = resolvedCtorIndices_.find(call);
        return it != resolvedCtorIndices_.end() ? it->second : 0;
    }

    std::string SemanticAnalyzer::getResolvedAssignOp(const AssignStmt *stmt) const
    {
        auto it = resolvedAssignOps_.find(stmt);
        return it != resolvedAssignOps_.end() ? it->second : "";
    }

    void SemanticAnalyzer::checkTypeConstraints(
        const std::vector<std::string> &typeParams,
        const std::unordered_map<std::string, std::vector<std::string>> &bounds,
        const std::vector<TypePtr> &resolvedArgs,
        const SourceLocation &loc)
    {
        for (size_t i = 0; i < typeParams.size() && i < resolvedArgs.size(); ++i)
        {
            auto bIt = bounds.find(typeParams[i]);
            if (bIt == bounds.end())
                continue;
            const TypePtr &argTy = resolvedArgs[i];
            if (!argTy || argTy->kind == TypeKind::ERROR_TYPE)
                continue;
            for (const auto &ifaceName : bIt->second)
            {
                TypePtr ifaceTy = lookupType(ifaceName);
                if (!ifaceTy || ifaceTy->kind != TypeKind::INTERFACE)
                {
                    error(loc, "Unknown interface constraint '" + ifaceName + "'");
                    continue;
                }
                bool implements = std::find(argTy->interfaces.begin(), argTy->interfaces.end(), ifaceName) !=
                                  argTy->interfaces.end();
                if (!implements)
                {
                    error(loc, "Type '" + argTy->toString() + "' does not implement required 'oppu' interface '" +
                                   ifaceName + "'");
                }
            }
        }
    }

    bool SemanticAnalyzer::mapCallArguments(const CallExpr *call, const TypePtr &fnTy, bool emitErrors,
                                            std::vector<const Expr *> &outMapped,
                                            std::vector<const Expr *> *outVariadic)
    {
        size_t paramCount = fnTy->paramTypes.size();
        outMapped.assign(paramCount, nullptr);
        bool seenNamed = false;
        size_t posIdx = 0;

        for (size_t i = 0; i < call->args.size(); ++i)
        {
            std::string aName = (i < call->argNames.size()) ? call->argNames[i] : "";
            const Expr *argPtr = call->args[i].get();

            if (aName.empty())
            {
                if (seenNamed)
                {
                    if (emitErrors) error(argPtr->loc, "Positional argument cannot follow a named argument");
                    else return false;
                    continue;
                }
                if (posIdx < paramCount)
                {
                    outMapped[posIdx++] = argPtr;
                }
                else if (outVariadic && fnTy->isVariadic)
                {
                    outVariadic->push_back(argPtr);
                }
                else
                {
                    if (emitErrors) error(argPtr->loc, "Too many arguments: expected at most " + std::to_string(paramCount));
                    else return false;
                }
            }
            else
            {
                seenNamed = true;
                if (emitErrors && fnTy->paramNames.empty())
                {
                    error(argPtr->loc, "Named arguments are not supported on this callable");
                    continue;
                }
                size_t targetIdx = paramCount;
                for (size_t j = 0; j < fnTy->paramNames.size(); ++j)
                {
                    if (fnTy->paramNames[j] == aName)
                    {
                        targetIdx = j;
                        break;
                    }
                }
                if (targetIdx >= paramCount)
                {
                    if (emitErrors) error(argPtr->loc, "Unknown named argument '" + aName + "'");
                    else return false;
                }
                else if (outMapped[targetIdx] != nullptr)
                {
                    if (emitErrors) error(argPtr->loc, "Duplicate argument for parameter '" + aName + "'");
                    else return false;
                }
                else
                {
                    outMapped[targetIdx] = argPtr;
                }
            }
        }
        return true;
    }

    void SemanticAnalyzer::resolveCallArguments(const CallExpr *call, const TypePtr &fnTy, bool isCtor)
    {
        if (!fnTy || fnTy->kind != TypeKind::FUNCTION)
            return;

        std::vector<const Expr *> preMapped;
        mapCallArguments(call, fnTy, false, preMapped, nullptr);
        std::unordered_map<const Expr *, TypePtr> argExpectedTypes;
        for (size_t j = 0; j < preMapped.size() && j < fnTy->paramTypes.size(); ++j)
        {
            if (preMapped[j])
                argExpectedTypes[preMapped[j]] = fnTy->paramTypes[j];
        }
        for (const auto &arg : call->args)
        {
            auto expIt = argExpectedTypes.find(arg.get());
            if (expIt != argExpectedTypes.end() && expIt->second &&
                expIt->second->kind == TypeKind::FUNCTION)
            {
                checkExprWithExpected(arg.get(), expIt->second);
            }
            else
            {
                checkExpr(arg.get());
            }
        }

        size_t paramCount = fnTy->paramTypes.size();
        std::vector<const Expr *> resolved;
        std::vector<const Expr *> extraVariadic;
        mapCallArguments(call, fnTy, true, resolved, &extraVariadic);

        for (size_t j = 0; j < paramCount; ++j)
        {
            if (!resolved[j])
            {
                if (j < fnTy->defaultArgs.size() && fnTy->defaultArgs[j] != nullptr)
                {
                    resolved[j] = fnTy->defaultArgs[j];
                }
                else
                {
                    std::string pLabel = (j < fnTy->paramNames.size() && !fnTy->paramNames[j].empty())
                                             ? ("'" + fnTy->paramNames[j] + "'")
                                             : ("#" + std::to_string(j + 1));
                    error(call->loc, "Missing required argument for parameter " + pLabel);
                }
            }
            else
            {
                TypePtr expected = fnTy->paramTypes[j];
                TypePtr argTy = getExprType(resolved[j]);
                if (!tryNarrowLiteralExpr(expected, resolved[j]) && !isAssignable(expected, argTy))
                {
                    error(resolved[j]->loc,
                          std::string(isCtor ? "Constructor argument " : "Argument ") +
                              std::to_string(j + 1) + " expected '" + expected->toString() +
                              "', got '" + argTy->toString() + "'");
                }
            }
        }
        for (const Expr *ex : extraVariadic)
            resolved.push_back(ex);
        resolvedCallArgs_[call] = std::move(resolved);
    }

    void SemanticAnalyzer::recordCaptureIfNeeded(const std::string &name, const TypePtr &type, size_t symDepth)
    {
        if (symDepth == 0 || lambdaCaptureStack_.empty() || !type)
            return;
        for (const auto &ctx : lambdaCaptureStack_)
        {
            if (symDepth < ctx.scopeDepth)
            {
                auto &vec = lambdaCaptures_[ctx.lam];
                bool exists = false;
                for (const auto &cv : vec)
                {
                    if (cv.name == name)
                    {
                        exists = true;
                        break;
                    }
                }
                if (!exists)
                {
                    vec.push_back(CapturedVar{name, type});
                }
            }
        }
    }

    void SemanticAnalyzer::error(const SourceLocation &loc, const std::string &msg, const std::string &hint)
    {
        errors_.push_back(SemanticError{loc, msg, hint});
    }

    void SemanticAnalyzer::warn(const SourceLocation &loc, const std::string &msg, const std::string &hint)
    {
        warnings_.push_back(SemanticError{loc, msg, hint});
    }

    bool SemanticAnalyzer::evalConstBool(const Expr *be, const std::unordered_map<std::string, int64_t> &env,
                                         bool &bOut, int &steps, int depth) const
    {
        if (!be || --steps <= 0 || depth > 64)
            return false;
        if (auto *bl = dynamic_cast<const BoolLitExpr *>(be))
        {
            bOut = bl->value;
            return true;
        }
        if (auto *un = dynamic_cast<const UnaryExpr *>(be))
        {
            if (un->op == TokenKind::BANG && evalConstBool(un->operand.get(), env, bOut, steps, depth))
            {
                bOut = !bOut;
                return true;
            }
            return false;
        }
        if (auto *bin = dynamic_cast<const BinaryExpr *>(be))
        {
            if (bin->op == TokenKind::AMP_AMP || bin->op == TokenKind::PIPE_PIPE)
            {
                bool lb = false, rb = false;
                if (!evalConstBool(bin->lhs.get(), env, lb, steps, depth) ||
                    !evalConstBool(bin->rhs.get(), env, rb, steps, depth))
                {
                    return false;
                }
                bOut = (bin->op == TokenKind::AMP_AMP) ? (lb && rb) : (lb || rb);
                return true;
            }
            int64_t l = 0, r = 0;
            if (!evalConstExpr(bin->lhs.get(), env, l, steps, depth) ||
                !evalConstExpr(bin->rhs.get(), env, r, steps, depth))
            {
                return false;
            }
            switch (bin->op)
            {
            case TokenKind::EQ_EQ:
                bOut = (l == r);
                return true;
            case TokenKind::BANG_EQ:
                bOut = (l != r);
                return true;
            case TokenKind::LT:
                bOut = (l < r);
                return true;
            case TokenKind::LT_EQ:
                bOut = (l <= r);
                return true;
            case TokenKind::GT:
                bOut = (l > r);
                return true;
            case TokenKind::GT_EQ:
                bOut = (l >= r);
                return true;
            default:
                return false;
            }
        }
        return false;
    }

    bool SemanticAnalyzer::evalConstExpr(const Expr *e, const std::unordered_map<std::string, int64_t> &env,
                                         int64_t &out, int &steps, int depth) const
    {
        if (!e || --steps <= 0 || depth > 64)
            return false;
        if (auto *il = dynamic_cast<const IntLitExpr *>(e))
        {
            out = static_cast<int64_t>(il->value);
            return true;
        }
        if (auto *cl = dynamic_cast<const CharLitExpr *>(e))
        {
            out = static_cast<int64_t>(static_cast<unsigned char>(cl->value));
            return true;
        }
        if (auto *ce = dynamic_cast<const CastExpr *>(e))
        {
            int64_t inner = 0;
            if (!evalConstExpr(ce->expr.get(), env, inner, steps, depth))
                return false;
            TypePtr dstTy = lookupTypeNode(ce->targetType.get());
            if (dstTy && (dstTy->isInteger() || dstTy->kind == TypeKind::EZHUTHU || dstTy->kind == TypeKind::BOOLIUM))
            {
                unsigned bits = dstTy->bitWidth();
                if (bits == 1)
                {
                    out = (inner != 0) ? 1 : 0;
                }
                else if (bits < 64)
                {
                    uint64_t mask = (uint64_t{1} << bits) - 1;
                    uint64_t masked = static_cast<uint64_t>(inner) & mask;
                    if (!dstTy->isUnsigned() && dstTy->kind != TypeKind::EZHUTHU && (masked & (uint64_t{1} << (bits - 1))))
                    {
                        out = static_cast<int64_t>(masked | ~mask);
                    }
                    else
                    {
                        out = static_cast<int64_t>(masked);
                    }
                }
                else
                {
                    out = inner;
                }
                return true;
            }
            return false;
        }
        if (auto *id = dynamic_cast<const IdentExpr *>(e))
        {
            if (auto itEnv = env.find(id->name); itEnv != env.end())
            {
                out = itEnv->second;
                return true;
            }
            std::string resolved = resolveSymbolAlias(id->name);
            auto it = constIntValues_.find(resolved);
            if (it != constIntValues_.end())
            {
                out = it->second;
                return true;
            }
            return false;
        }
        if (auto *un = dynamic_cast<const UnaryExpr *>(e))
        {
            int64_t v = 0;
            if (!evalConstExpr(un->operand.get(), env, v, steps, depth))
                return false;
            if (un->op == TokenKind::MINUS)
            {
                out = -v;
                return true;
            }
            if (un->op == TokenKind::TILDE)
            {
                out = ~v;
                return true;
            }
            return false;
        }
        if (auto *bin = dynamic_cast<const BinaryExpr *>(e))
        {
            int64_t l = 0, r = 0;
            if (!evalConstExpr(bin->lhs.get(), env, l, steps, depth) ||
                !evalConstExpr(bin->rhs.get(), env, r, steps, depth))
            {
                return false;
            }
            switch (bin->op)
            {
            case TokenKind::PLUS:
                out = l + r;
                return true;
            case TokenKind::MINUS:
                out = l - r;
                return true;
            case TokenKind::STAR:
                out = l * r;
                return true;
            case TokenKind::SLASH:
                if (r == 0)
                    return false;
                out = l / r;
                return true;
            case TokenKind::PERCENT:
                if (r == 0)
                    return false;
                out = l % r;
                return true;
            case TokenKind::SHL:
                out = l << r;
                return true;
            case TokenKind::SHR:
                out = l >> r;
                return true;
            case TokenKind::AMP:
                out = l & r;
                return true;
            case TokenKind::PIPE:
                out = l | r;
                return true;
            case TokenKind::CARET:
                out = l ^ r;
                return true;
            default:
                return false;
            }
        }
        if (auto *tern = dynamic_cast<const TernaryExpr *>(e))
        {
            bool condVal = false;
            if (!evalConstBool(tern->cond.get(), env, condVal, steps, depth))
                return false;
            return evalConstExpr(condVal ? tern->thenExpr.get() : tern->elseExpr.get(), env, out, steps, depth);
        }
        if (auto *call = dynamic_cast<const CallExpr *>(e))
        {
            auto *id = dynamic_cast<const IdentExpr *>(call->callee.get());
            if (!id)
                return false;
            std::string fnName = resolveSymbolAlias(id->name);
            auto fnIt = constFuncs_.find(fnName);
            if (fnIt == constFuncs_.end())
                return false;
            const FuncDecl *fn = fnIt->second;
            if (call->args.size() != fn->params.size() || !fn->body)
                return false;

            std::unordered_map<std::string, int64_t> fnEnv;
            for (size_t i = 0; i < fn->params.size(); ++i)
            {
                int64_t av = 0;
                if (!evalConstExpr(call->args[i].get(), env, av, steps, depth))
                    return false;
                fnEnv[fn->params[i].name] = av;
            }

            enum class Flow
            {
                None,
                Return,
                Break,
                Continue
            };
            auto execBlock = [&](const BlockStmt *blk, auto &selfBlock, Flow &flow) -> bool
            {
                if (!blk)
                    return true;
                for (const auto &s : blk->statements)
                {
                    if (--steps <= 0)
                        return false;
                    if (auto *vd = dynamic_cast<const VarDeclStmt *>(s.get()))
                    {
                        int64_t val = 0;
                        if (!evalConstExpr(vd->initializer.get(), fnEnv, val, steps, depth + 1))
                            return false;
                        fnEnv[vd->name] = val;
                    }
                    else if (auto *as = dynamic_cast<const AssignStmt *>(s.get()))
                    {
                        auto *lid = dynamic_cast<const IdentExpr *>(as->target.get());
                        if (!lid || !fnEnv.count(lid->name))
                            return false;
                        int64_t val = 0;
                        if (!evalConstExpr(as->value.get(), fnEnv, val, steps, depth + 1))
                            return false;
                        switch (as->op)
                        {
                        case TokenKind::EQ:
                            fnEnv[lid->name] = val;
                            break;
                        case TokenKind::PLUS_EQ:
                            fnEnv[lid->name] += val;
                            break;
                        case TokenKind::MINUS_EQ:
                            fnEnv[lid->name] -= val;
                            break;
                        case TokenKind::STAR_EQ:
                            fnEnv[lid->name] *= val;
                            break;
                        case TokenKind::SLASH_EQ:
                            if (val == 0)
                                return false;
                            fnEnv[lid->name] /= val;
                            break;
                        case TokenKind::PERCENT_EQ:
                            if (val == 0)
                                return false;
                            fnEnv[lid->name] %= val;
                            break;
                        default:
                            return false;
                        }
                    }
                    else if (auto *rs = dynamic_cast<const ReturnStmt *>(s.get()))
                    {
                        if (!rs->value || !evalConstExpr(rs->value.get(), fnEnv, out, steps, depth + 1))
                            return false;
                        flow = Flow::Return;
                        return true;
                    }
                    else if (dynamic_cast<const BreakStmt *>(s.get()))
                    {
                        flow = Flow::Break;
                        return true;
                    }
                    else if (dynamic_cast<const ContinueStmt *>(s.get()))
                    {
                        flow = Flow::Continue;
                        return true;
                    }
                    else if (auto *ifs = dynamic_cast<const IfStmt *>(s.get()))
                    {
                        bool taken = false;
                        bool cond = false;
                        if (!evalConstBool(ifs->ifBranch.condition.get(), fnEnv, cond, steps, depth + 1))
                            return false;
                        if (cond)
                        {
                            taken = true;
                            if (!selfBlock(ifs->ifBranch.body.get(), selfBlock, flow))
                                return false;
                        }
                        else
                        {
                            for (const auto &eb : ifs->elseIfBranches)
                            {
                                if (!evalConstBool(eb.condition.get(), fnEnv, cond, steps, depth + 1))
                                    return false;
                                if (cond)
                                {
                                    taken = true;
                                    if (!selfBlock(eb.body.get(), selfBlock, flow))
                                        return false;
                                    break;
                                }
                            }
                            if (!taken && ifs->elseBranch)
                            {
                                if (!selfBlock(ifs->elseBranch.get(), selfBlock, flow))
                                    return false;
                            }
                        }
                        if (flow != Flow::None)
                            return true;
                    }
                    else if (auto *ws = dynamic_cast<const WhileStmt *>(s.get()))
                    {
                        while (true)
                        {
                            bool cond = false;
                            if (!evalConstBool(ws->condition.get(), fnEnv, cond, steps, depth + 1))
                                return false;
                            if (!cond)
                                break;
                            Flow loopFlow = Flow::None;
                            if (!selfBlock(ws->body.get(), selfBlock, loopFlow))
                                return false;
                            if (loopFlow == Flow::Return)
                            {
                                flow = Flow::Return;
                                return true;
                            }
                            if (loopFlow == Flow::Break)
                                break;
                        }
                    }
                    else if (auto *nb = dynamic_cast<const BlockStmt *>(s.get()))
                    {
                        if (!selfBlock(nb, selfBlock, flow))
                            return false;
                        if (flow != Flow::None)
                            return true;
                    }
                    else
                    {
                        return false;
                    }
                }
                return true;
            };

            Flow flow = Flow::None;
            return execBlock(fn->body.get(), execBlock, flow) && flow == Flow::Return;
        }
        return false;
    }

    bool SemanticAnalyzer::evalConstInt(const Expr *e, int64_t &out) const
    {
        int steps = 10000;
        return evalConstExpr(e, {}, out, steps, 0);
    }

    TypePtr SemanticAnalyzer::getExprType(const Expr *e) const
    {
        auto it = exprTypes_.find(e);
        return it != exprTypes_.end() ? it->second : types::error();
    }

    TypePtr SemanticAnalyzer::getVarType(const VarDeclStmt *v) const
    {
        auto it = varTypes_.find(v);
        return it != varTypes_.end() ? it->second : types::error();
    }

    TypePtr SemanticAnalyzer::getDestructureInitType(const DestructureDeclStmt *d) const
    {
        auto it = destructureTypes_.find(d);
        return it != destructureTypes_.end() ? it->second : types::error();
    }

    TypePtr SemanticAnalyzer::lookupType(const std::string &name) const
    {
        const Symbol *sym = lookupSymbol(name);
        if (sym && sym->isType)
            return sym->type;
        std::string resolved = resolveSymbolAlias(name);
        if (resolved != name)
        {
            const Symbol *rsym = lookupSymbol(resolved);
            if (rsym && rsym->isType)
                return rsym->type;
        }
        auto it = instantiatedTypes_.find(resolved);
        if (it != instantiatedTypes_.end() && it->second && it->second->kind != TypeKind::FUNCTION)
        {
            return it->second;
        }
        return nullptr;
    }

    TypePtr SemanticAnalyzer::lookupValueType(const std::string &name) const
    {
        const Symbol *sym = lookupSymbol(name);
        if (sym && !sym->isType)
            return sym->type;
        std::string resolved = resolveSymbolAlias(name);
        if (resolved != name)
        {
            const Symbol *rsym = lookupSymbol(resolved);
            if (rsym && !rsym->isType)
                return rsym->type;
        }
        auto it = instantiatedTypes_.find(resolved);
        if (it != instantiatedTypes_.end() && it->second && it->second->kind == TypeKind::FUNCTION)
        {
            return it->second;
        }
        return nullptr;
    }

    TypePtr SemanticAnalyzer::lookupTypeNode(const TypeNode *node) const
    {
        if (!node)
            return types::inmai();
        if (auto cachedIt = typeNodeTypes_.find(node); cachedIt != typeNodeTypes_.end())
        {
            return cachedIt->second;
        }
        if (auto *prim = dynamic_cast<const PrimitiveTypeNode *>(node))
        {
            TypePtr t = types::fromTokenKind(prim->kind);
            return t ? t : types::error();
        }
        if (auto *named = dynamic_cast<const NamedTypeNode *>(node))
        {
            std::string targetName = named->name;
            if (!named->qualifier.empty())
            {
                const Symbol *modSym = lookupSymbol(named->qualifier);
                if (modSym && modSym->type && modSym->type->kind == TypeKind::MODULE)
                {
                    auto mit = moduleMembers_.find(modSym->type.get());
                    if (mit != moduleMembers_.end())
                    {
                        auto memIt = mit->second.find(named->name);
                        if (memIt != mit->second.end())
                        {
                            targetName = memIt->second.actualName;
                        }
                    }
                }
            }
            else
            {
                targetName = resolveSymbolAlias(targetName);
            }
            if (!named->typeArgs.empty())
            {
                if (auto gaIt = genericTypeAliases_.find(targetName); gaIt != genericTypeAliases_.end())
                {
                    const TypeAliasDecl *tmpl = gaIt->second;
                    if (named->typeArgs.size() == tmpl->typeParams.size())
                    {
                        std::unordered_map<std::string, const TypeNode *> sub;
                        for (size_t i = 0; i < tmpl->typeParams.size(); ++i)
                            sub[tmpl->typeParams[i]] = named->typeArgs[i].get();
                        ASTCloner cloner(sub);
                        auto clonedTarget = cloner.cloneType(tmpl->targetType.get());
                        return lookupTypeNode(clonedTarget.get());
                    }
                }
                std::vector<TypePtr> args;
                args.reserve(named->typeArgs.size());
                for (const auto &ta : named->typeArgs)
                    args.push_back(lookupTypeNode(ta.get()));
                return lookupType(mangleGenericName(targetName, args));
            }
            return lookupType(targetName);
        }
        if (auto *ptr = dynamic_cast<const PointerTypeNode *>(node))
        {
            return types::pointer(lookupTypeNode(ptr->pointee.get()));
        }
        if (auto *arr = dynamic_cast<const ArrayTypeNode *>(node))
        {
            return types::array(lookupTypeNode(arr->elementType.get()), arr->size);
        }
        if (auto *sl = dynamic_cast<const SliceTypeNode *>(node))
        {
            return types::slice(lookupTypeNode(sl->elementType.get()));
        }
        if (auto *ftn = dynamic_cast<const FuncTypeNode *>(node))
        {
            auto ft = std::make_shared<Type>();
            ft->kind = TypeKind::FUNCTION;
            ft->paramTypes.reserve(ftn->paramTypes.size());
            for (const auto &pt : ftn->paramTypes)
                ft->paramTypes.push_back(lookupTypeNode(pt.get()));
            ft->returnType = lookupTypeNode(ftn->returnType.get());
            return ft;
        }
        if (auto *tup = dynamic_cast<const TupleTypeNode *>(node))
        {
            std::vector<TypePtr> elems;
            elems.reserve(tup->elements.size());
            for (const auto &el : tup->elements)
                elems.push_back(lookupTypeNode(el.get()));
            return types::tuple(std::move(elems));
        }
        return nullptr;
    }

    std::string SemanticAnalyzer::getResolvedGenericName(const Expr *e) const
    {
        auto it = resolvedGenericNames_.find(e);
        return it != resolvedGenericNames_.end() ? it->second : "";
    }

    std::string SemanticAnalyzer::getResolvedSymbolName(const Expr *e) const
    {
        auto it = resolvedSymbolNames_.find(e);
        return it != resolvedSymbolNames_.end() ? it->second : "";
    }

    std::string SemanticAnalyzer::getBuiltinPrintName(const CallExpr *call) const
    {
        auto it = builtinPrintCalls_.find(call);
        return it != builtinPrintCalls_.end() ? it->second : "";
    }

    std::vector<std::string> SemanticAnalyzer::parsePrintFormatSegments(const std::string &fmt)
    {
        std::vector<std::string> segments(1);
        for (size_t i = 0; i < fmt.size(); ++i)
        {
            if (fmt[i] == '%')
            {
                if (i + 1 < fmt.size() && fmt[i + 1] == '%')
                {
                    segments.back().push_back('%');
                    ++i;
                }
                else
                {
                    segments.emplace_back();
                }
            }
            else
            {
                segments.back().push_back(fmt[i]);
            }
        }
        return segments;
    }

    size_t SemanticAnalyzer::countPrintPlaceholders(const std::string &fmt)
    {
        size_t count = 0;
        for (size_t i = 0; i < fmt.size(); ++i)
        {
            if (fmt[i] == '%')
            {
                if (i + 1 < fmt.size() && fmt[i + 1] == '%')
                    ++i;
                else
                    ++count;
            }
        }
        return count;
    }

    std::string SemanticAnalyzer::resolveSymbolAlias(const std::string &name) const
    {
        auto it = symbolAliasTargets_.find(name);
        return it != symbolAliasTargets_.end() ? it->second : name;
    }

    std::vector<std::pair<std::string, Symbol>> SemanticAnalyzer::getModuleMembers(const Type *modTy) const
    {
        std::vector<std::pair<std::string, Symbol>> out;
        if (!modTy)
            return out;
        auto it = moduleMembers_.find(modTy);
        if (it == moduleMembers_.end())
            return out;
        out.reserve(it->second.size());
        for (const auto &kv : it->second)
        {
            out.push_back({kv.first, kv.second.sym});
        }
        return out;
    }

    TypePtr SemanticAnalyzer::getTryReturnType(const Expr *e) const
    {
        auto it = tryReturnTypes_.find(e);
        return it != tryReturnTypes_.end() ? it->second : nullptr;
    }

    std::string SemanticAnalyzer::mangleGenericName(const std::string &base, const std::vector<TypePtr> &args) const
    {
        std::string out = base;
        for (const auto &a : args)
        {
            std::string s = a->toString();
            for (char &c : s)
            {
                if (!std::isalnum(static_cast<unsigned char>(c)))
                    c = '_';
            }
            out += "__" + s;
        }
        return out;
    }

    TypePtr SemanticAnalyzer::instantiateGenericType(const std::string &name,
                                                     const std::vector<std::unique_ptr<TypeNode>> &typeArgs,
                                                     const SourceLocation &loc)
    {
        std::vector<TypePtr> resolvedArgs;
        resolvedArgs.reserve(typeArgs.size());
        for (const auto &ta : typeArgs)
            resolvedArgs.push_back(resolveTypeNode(ta.get()));
        std::string mangled = mangleGenericName(name, resolvedArgs);
        if (auto it = instantiatedTypes_.find(mangled); it != instantiatedTypes_.end())
        {
            return it->second;
        }

        auto finishDecl = [&](const char *kindLabel, auto *tmpl, auto cloneMember, bool checkBody) -> TypePtr
        {
            if (typeArgs.size() != tmpl->typeParams.size())
            {
                error(loc, std::string("Generic '") + kindLabel + " " + name + "' expects " +
                               std::to_string(tmpl->typeParams.size()) + " type arguments");
                return types::error();
            }
            checkTypeConstraints(tmpl->typeParams, tmpl->typeParamBounds, resolvedArgs, loc);
            std::unordered_map<std::string, const TypeNode *> sub;
            for (size_t i = 0; i < tmpl->typeParams.size(); ++i)
                sub[tmpl->typeParams[i]] = typeArgs[i].get();
            ASTCloner cloner(sub);
            auto cloned = (cloner.*cloneMember)(tmpl, mangled);
            Stmt *raw = cloned.get();
            instantiatedDecls_.push_back(std::move(cloned));
            predeclareTypeDecl(raw);
            TypePtr t = lookupType(mangled);
            instantiatedTypes_[mangled] = t;
            predeclareTopLevel(raw);
            if (checkBody)
                checkTopLevelDecl(raw);
            return t;
        };

        if (auto enIt = genericEnums_.find(name); enIt != genericEnums_.end())
        {
            return finishDecl("pattiyal", enIt->second, &ASTCloner::cloneEnum, false);
        }
        if (auto stIt = genericStructs_.find(name); stIt != genericStructs_.end())
        {
            return finishDecl("kattamaippu", stIt->second, &ASTCloner::cloneStruct, false);
        }
        if (auto clsIt = genericClasses_.find(name); clsIt != genericClasses_.end())
        {
            return finishDecl("vaguppu", clsIt->second, &ASTCloner::cloneClass, true);
        }

        error(loc, "Unknown generic type '" + name + "'");
        return types::error();
    }

    TypePtr SemanticAnalyzer::instantiateGenericFunc(const std::string &name,
                                                     const std::vector<std::unique_ptr<TypeNode>> &typeArgs,
                                                     const SourceLocation &loc,
                                                     std::string *outMangled)
    {
        auto fnIt = genericFuncs_.find(name);
        if (fnIt == genericFuncs_.end())
        {
            error(loc, "Unknown generic function '" + name + "'");
            return types::error();
        }
        const FuncDecl *tmpl = fnIt->second;
        if (typeArgs.size() != tmpl->typeParams.size())
        {
            error(loc, "Generic 'seyal " + name + "' expects " +
                           std::to_string(tmpl->typeParams.size()) + " type arguments");
            return types::error();
        }
        std::vector<TypePtr> resolvedArgs;
        for (const auto &ta : typeArgs)
            resolvedArgs.push_back(resolveTypeNode(ta.get()));
        checkTypeConstraints(tmpl->typeParams, tmpl->typeParamBounds, resolvedArgs, loc);
        std::string mangled = mangleGenericName(name, resolvedArgs);
        if (outMangled)
            *outMangled = mangled;
        if (auto it = instantiatedTypes_.find(mangled); it != instantiatedTypes_.end())
        {
            return it->second;
        }

        std::unordered_map<std::string, const TypeNode *> sub;
        for (size_t i = 0; i < tmpl->typeParams.size(); ++i)
            sub[tmpl->typeParams[i]] = typeArgs[i].get();
        ASTCloner cloner(sub);
        auto cloned = cloner.cloneFunc(tmpl, mangled);
        Stmt *raw = cloned.get();
        instantiatedDecls_.push_back(std::move(cloned));
        predeclareTopLevel(raw);
        TypePtr ft = lookupValueType(mangled);
        instantiatedTypes_[mangled] = ft;
        checkTopLevelDecl(raw);
        return ft;
    }

    namespace {
    std::unique_ptr<TypeNode> typePtrToSyntheticNode(const TypePtr &t, const SourceLocation &loc)
    {
        if (!t)
            return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_EN64);
        switch (t->kind)
        {
        case TypeKind::EN8: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_EN8);
        case TypeKind::EN16: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_EN16);
        case TypeKind::EN32: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_EN32);
        case TypeKind::EN64: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_EN64);
        case TypeKind::UEN8: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_UEN8);
        case TypeKind::UEN16: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_UEN16);
        case TypeKind::UEN32: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_UEN32);
        case TypeKind::UEN64: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_UEN64);
        case TypeKind::THASAM32: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_THASAM32);
        case TypeKind::THASAM64: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_THASAM64);
        case TypeKind::EZHUTHU: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_EZHUTHU);
        case TypeKind::SORGAL: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_SORGAL);
        case TypeKind::ALAVU: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_ALAVU);
        case TypeKind::UALAVU: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_UALAVU);
        case TypeKind::BOOLIUM: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_BOOLIUM);
        case TypeKind::INMAI: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_INMAI);
        case TypeKind::V4F32: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_V4F32);
        case TypeKind::V4F64: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_V4F64);
        case TypeKind::V4I32: return std::make_unique<PrimitiveTypeNode>(loc, TokenKind::KW_V4I32);
        case TypeKind::POINTER:
            return std::make_unique<PointerTypeNode>(loc, typePtrToSyntheticNode(t->elementType, loc));
        case TypeKind::SLICE:
            return std::make_unique<SliceTypeNode>(loc, typePtrToSyntheticNode(t->elementType, loc));
        case TypeKind::ARRAY:
            return std::make_unique<ArrayTypeNode>(loc, typePtrToSyntheticNode(t->elementType, loc), t->arraySize);
        case TypeKind::TUPLE: {
            std::vector<std::unique_ptr<TypeNode>> els;
            for (const auto &el : t->tupleElements)
                els.push_back(typePtrToSyntheticNode(el, loc));
            return std::make_unique<TupleTypeNode>(loc, std::move(els));
        }
        default:
            return std::make_unique<NamedTypeNode>(loc, t->name);
        }
    }

    void unifyGenericParamPattern(const TypeNode *pat,
                                  const TypePtr &argTy,
                                  const std::unordered_set<std::string> &tparams,
                                  std::unordered_map<std::string, TypePtr> &inferred)
    {
        if (!pat || !argTy || argTy->kind == TypeKind::ERROR_TYPE)
            return;
        if (auto *named = dynamic_cast<const NamedTypeNode *>(pat))
        {
            if (named->typeArgs.empty() && tparams.count(named->name))
            {
                if (!inferred.count(named->name))
                    inferred[named->name] = argTy;
            }
            return;
        }
        if (auto *ptr = dynamic_cast<const PointerTypeNode *>(pat))
        {
            if (argTy->kind == TypeKind::POINTER)
                unifyGenericParamPattern(ptr->pointee.get(), argTy->elementType, tparams, inferred);
            return;
        }
        if (auto *slc = dynamic_cast<const SliceTypeNode *>(pat))
        {
            if (argTy->kind == TypeKind::SLICE)
                unifyGenericParamPattern(slc->elementType.get(), argTy->elementType, tparams, inferred);
            return;
        }
        if (auto *arr = dynamic_cast<const ArrayTypeNode *>(pat))
        {
            if (argTy->kind == TypeKind::ARRAY)
                unifyGenericParamPattern(arr->elementType.get(), argTy->elementType, tparams, inferred);
            return;
        }
        if (auto *tup = dynamic_cast<const TupleTypeNode *>(pat))
        {
            if (argTy->kind == TypeKind::TUPLE && tup->elements.size() == argTy->tupleElements.size())
            {
                for (size_t i = 0; i < tup->elements.size(); ++i)
                    unifyGenericParamPattern(tup->elements[i].get(), argTy->tupleElements[i], tparams, inferred);
            }
            return;
        }
        if (auto *ft = dynamic_cast<const FuncTypeNode *>(pat))
        {
            if (argTy->kind == TypeKind::FUNCTION && ft->paramTypes.size() == argTy->paramTypes.size())
            {
                for (size_t i = 0; i < ft->paramTypes.size(); ++i)
                    unifyGenericParamPattern(ft->paramTypes[i].get(), argTy->paramTypes[i], tparams, inferred);
                if (ft->returnType && argTy->returnType)
                    unifyGenericParamPattern(ft->returnType.get(), argTy->returnType, tparams, inferred);
            }
            return;
        }
    }
    } // namespace

    TypePtr SemanticAnalyzer::instantiateGenericFuncFromTypes(const std::string &name,
                                                             const std::vector<TypePtr> &resolvedArgs,
                                                             const SourceLocation &loc,
                                                             std::string *outMangled)
    {
        std::vector<std::unique_ptr<TypeNode>> synthNodes;
        synthNodes.reserve(resolvedArgs.size());
        for (const auto &rt : resolvedArgs)
        {
            synthNodes.push_back(typePtrToSyntheticNode(rt, loc));
        }
        return instantiateGenericFunc(name, synthNodes, loc, outMangled);
    }

    bool SemanticAnalyzer::inferGenericCallTypeArgs(const FuncDecl *tmpl,
                                                    const std::string &label,
                                                    const CallExpr *call,
                                                    const SourceLocation &loc,
                                                    std::vector<TypePtr> &outResolvedArgs)
    {
        std::unordered_set<std::string> tpSet(tmpl->typeParams.begin(), tmpl->typeParams.end());
        std::unordered_map<std::string, TypePtr> inferred;
        for (size_t i = 0; i < call->args.size() && i < tmpl->params.size(); ++i)
        {
            if (auto *lamArg = dynamic_cast<const LambdaExpr *>(call->args[i].get()))
            {
                bool hasUntyped = false;
                for (const auto &lp : lamArg->params)
                {
                    if (!lp.second)
                    {
                        hasUntyped = true;
                        break;
                    }
                }
                if (hasUntyped)
                    continue;
            }
            TypePtr aTy = checkExpr(call->args[i].get());
            unifyGenericParamPattern(tmpl->params[i].type.get(), aTy, tpSet, inferred);
        }
        outResolvedArgs.clear();
        for (const auto &tp : tmpl->typeParams)
        {
            auto it = inferred.find(tp);
            if (it == inferred.end())
            {
                error(loc, "Could not infer type arguments for generic '" + label +
                               "'; specify explicit '<...>' type arguments");
                return false;
            }
            outResolvedArgs.push_back(it->second);
        }
        return !tmpl->typeParams.empty();
    }

    TypePtr SemanticAnalyzer::instantiateGenericMethodFromTypes(const std::string &ownerName,
                                                               const std::string &methodName,
                                                               const std::vector<TypePtr> &resolvedArgs,
                                                               const SourceLocation &loc,
                                                               std::string *outMangledMethod)
    {
        auto gmIt = genericMethods_.find(ownerName + "::" + methodName);
        if (gmIt == genericMethods_.end() || !gmIt->second.decl)
        {
            error(loc, "Unknown generic method '" + ownerName + "." + methodName + "'");
            return types::error();
        }
        const FuncDecl *tmpl = gmIt->second.decl;
        if (resolvedArgs.size() != tmpl->typeParams.size())
        {
            error(loc, "Generic method '" + ownerName + "." + methodName + "' expects " +
                           std::to_string(tmpl->typeParams.size()) + " type arguments");
            return types::error();
        }
        TypePtr ownerTy = lookupType(ownerName);
        if (!ownerTy)
            return types::error();

        checkTypeConstraints(tmpl->typeParams, tmpl->typeParamBounds, resolvedArgs, loc);
        std::string mangledMethod = mangleGenericName(methodName, resolvedArgs);
        if (outMangledMethod)
            *outMangledMethod = mangledMethod;
        std::string fullKey = ownerName + "__" + mangledMethod;
        if (auto it = instantiatedTypes_.find(fullKey); it != instantiatedTypes_.end())
        {
            return it->second;
        }

        std::vector<std::unique_ptr<TypeNode>> synthNodes;
        synthNodes.reserve(resolvedArgs.size());
        for (const auto &rt : resolvedArgs)
        {
            synthNodes.push_back(typePtrToSyntheticNode(rt, loc));
        }
        std::unordered_map<std::string, const TypeNode *> sub;
        for (size_t i = 0; i < tmpl->typeParams.size(); ++i)
        {
            sub[tmpl->typeParams[i]] = synthNodes[i].get();
        }
        ASTCloner cloner(sub);
        auto clonedFn = cloner.cloneFunc(tmpl, mangledMethod);
        auto extb = std::make_unique<ExtBlockDecl>();
        extb->loc = tmpl->loc;
        extb->targetName = ownerName;
        extb->isPublic = gmIt->second.isPublic;
        extb->methods.push_back(std::move(clonedFn));

        Stmt *raw = extb.get();
        instantiatedDecls_.push_back(std::move(extb));
        predeclareTopLevel(raw);
        auto mIt = ownerTy->methods.find(mangledMethod);
        TypePtr fnTy = (mIt != ownerTy->methods.end()) ? mIt->second.funcType : types::error();
        instantiatedTypes_[fullKey] = fnTy;
        checkTopLevelDecl(raw);
        return fnTy;
    }

    TypePtr SemanticAnalyzer::resolveTypeNode(const TypeNode *node)
    {
        if (!node)
            return types::inmai();
        if (auto *prim = dynamic_cast<const PrimitiveTypeNode *>(node))
        {
            TypePtr t = types::fromTokenKind(prim->kind);
            return t ? t : types::error();
        }
        if (auto *named = dynamic_cast<const NamedTypeNode *>(node))
        {
            std::string targetName = named->name;
            if (!named->qualifier.empty())
            {
                const ModuleMember *mem = lookupModuleMember(named->qualifier, named->name, named->loc);
                if (!mem)
                    return types::error();
                checkSymbolVisibility(mem->sym, named->loc);
                if (!mem->sym.isType)
                {
                    error(named->loc, "'" + named->qualifier + "." + named->name + "' is not a type");
                    return types::error();
                }
                targetName = mem->actualName;
            }
            else
            {
                const Symbol *sym = lookupSymbol(named->name);
                if (sym)
                    checkSymbolVisibility(*sym, named->loc);
                targetName = resolveSymbolAlias(targetName);
            }
            if (!named->typeArgs.empty())
            {
                if (auto gaIt = genericTypeAliases_.find(targetName); gaIt != genericTypeAliases_.end())
                {
                    if (!activeTypeAliases_.insert(targetName).second)
                    {
                        error(named->loc, "Cyclic generic type alias '" + targetName + "'");
                        return types::error();
                    }
                    const TypeAliasDecl *tmpl = gaIt->second;
                    if (named->typeArgs.size() != tmpl->typeParams.size())
                    {
                        activeTypeAliases_.erase(targetName);
                        error(named->loc, "Generic type alias '" + targetName + "' expects " +
                                              std::to_string(tmpl->typeParams.size()) + " type arguments");
                        return types::error();
                    }
                    std::vector<TypePtr> resolvedArgs;
                    for (const auto &ta : named->typeArgs)
                        resolvedArgs.push_back(resolveTypeNode(ta.get()));
                    checkTypeConstraints(tmpl->typeParams, tmpl->typeParamBounds, resolvedArgs, named->loc);
                    std::unordered_map<std::string, const TypeNode *> sub;
                    for (size_t i = 0; i < tmpl->typeParams.size(); ++i)
                        sub[tmpl->typeParams[i]] = named->typeArgs[i].get();
                    ASTCloner cloner(sub);
                    auto clonedTarget = cloner.cloneType(tmpl->targetType.get());
                    bool prevTransient = inTransientTypeClone_;
                    inTransientTypeClone_ = true;
                    TypePtr expanded = resolveTypeNode(clonedTarget.get());
                    inTransientTypeClone_ = prevTransient;
                    activeTypeAliases_.erase(targetName);
                    if (!inTransientTypeClone_) typeNodeTypes_[node] = expanded;
                    return expanded;
                }
                TypePtr instTy = instantiateGenericType(targetName, named->typeArgs, named->loc);
                if (!inTransientTypeClone_) typeNodeTypes_[node] = instTy;
                return instTy;
            }
            TypePtr t = lookupType(targetName);
            if (!t)
            {
                error(named->loc, "Unknown type '" + (named->qualifier.empty() ? named->name : (named->qualifier + "." + named->name)) + "'");
                return types::error();
            }
            return t;
        }
        if (auto *ptr = dynamic_cast<const PointerTypeNode *>(node))
        {
            return types::pointer(resolveTypeNode(ptr->pointee.get()));
        }
        if (auto *arr = dynamic_cast<const ArrayTypeNode *>(node))
        {
            uint64_t sz = arr->size;
            if (arr->sizeExpr)
            {
                (void)checkExpr(arr->sizeExpr.get());
                int64_t evalVal = 0;
                if (!evalConstInt(arr->sizeExpr.get(), evalVal) || evalVal < 0)
                {
                    error(arr->loc, "Array size must be a non-negative compile-time integer constant");
                }
                else
                {
                    sz = static_cast<uint64_t>(evalVal);
                }
            }
            TypePtr res = types::array(resolveTypeNode(arr->elementType.get()), sz);
            if (!inTransientTypeClone_) typeNodeTypes_[node] = res;
            return res;
        }
        if (auto *sl = dynamic_cast<const SliceTypeNode *>(node))
        {
            return types::slice(resolveTypeNode(sl->elementType.get()));
        }
        if (auto *ftn = dynamic_cast<const FuncTypeNode *>(node))
        {
            auto ft = std::make_shared<Type>();
            ft->kind = TypeKind::FUNCTION;
            for (const auto &pt : ftn->paramTypes)
            {
                ft->paramTypes.push_back(resolveTypeNode(pt.get()));
            }
            ft->returnType = resolveTypeNode(ftn->returnType.get());
            return ft;
        }
        if (auto *tup = dynamic_cast<const TupleTypeNode *>(node))
        {
            std::vector<TypePtr> elems;
            for (const auto &el : tup->elements)
                elems.push_back(resolveTypeNode(el.get()));
            return types::tuple(std::move(elems));
        }
        return types::error();
    }

    void SemanticAnalyzer::checkSymbolVisibility(const Symbol &sym, const SourceLocation &useLoc)
    {
        if (sym.isPublic || sym.isLocalVar)
            return;
        if (sym.loc.filename.empty() || useLoc.filename.empty())
            return;
        if (sym.loc.filename != useLoc.filename)
        {
            error(useLoc, "Symbol '" + sym.name + "' is declared 'thani' (private) in '" + sym.loc.filename + "'");
        }
    }

    const SemanticAnalyzer::ModuleMember *SemanticAnalyzer::lookupModuleMember(
        const std::string &modAlias, const std::string &memberName, const SourceLocation &loc, bool reportIfMissing)
    {
        const Symbol *modSym = lookupSymbol(modAlias);
        if (!modSym || !modSym->type || modSym->type->kind != TypeKind::MODULE)
        {
            if (reportIfMissing)
                error(loc, "'" + modAlias + "' is not an imported module alias");
            return nullptr;
        }
        modSym->isUsed = true;
        auto mit = moduleMembers_.find(modSym->type.get());
        if (mit == moduleMembers_.end())
        {
            if (reportIfMissing)
                error(loc, "Module '" + modSym->type->name + "' has no exported members");
            return nullptr;
        }
        auto memIt = mit->second.find(memberName);
        if (memIt == mit->second.end())
        {
            if (reportIfMissing)
            {
                error(loc, "Module '" + modSym->type->name + "' has no exported member '" + memberName + "'");
            }
            return nullptr;
        }
        return &memIt->second;
    }

    void SemanticAnalyzer::registerImportBindings(const ImportDecl *imp, const ModuleGraph *moduleGraph)
    {
        if (!imp)
            return;

        auto resolveDeclSymbol = [&](const std::string &origName, ModuleMember &outMember) -> bool
        {
            outMember.actualName = origName;
            if (const Symbol *sym = lookupSymbol(origName))
            {
                outMember.sym = *sym;
                return true;
            }
            if (auto it = genericClasses_.find(origName); it != genericClasses_.end())
            {
                auto gt = std::make_shared<Type>();
                gt->kind = TypeKind::CLASS;
                gt->name = origName;
                outMember.sym = Symbol{origName, gt, false, true, true, it->second->loc, false, false, it->second->isPublic};
                return true;
            }
            if (auto it = genericStructs_.find(origName); it != genericStructs_.end())
            {
                auto gt = std::make_shared<Type>();
                gt->kind = TypeKind::STRUCT;
                gt->name = origName;
                outMember.sym = Symbol{origName, gt, false, true, true, it->second->loc, false, false, it->second->isPublic};
                return true;
            }
            if (auto it = genericEnums_.find(origName); it != genericEnums_.end())
            {
                auto gt = std::make_shared<Type>();
                gt->kind = TypeKind::ENUM;
                gt->name = origName;
                outMember.sym = Symbol{origName, gt, false, true, true, it->second->loc, false, false, it->second->isPublic};
                return true;
            }
            if (auto it = genericFuncs_.find(origName); it != genericFuncs_.end())
            {
                auto gt = std::make_shared<Type>();
                gt->kind = TypeKind::FUNCTION;
                gt->name = origName;
                outMember.sym = Symbol{origName, gt, false, true, false, it->second->loc, false, false, it->second->isPublic};
                return true;
            }
            if (origName == "achidu" || origName == "achiduVari")
            {
                auto ft = std::make_shared<Type>();
                ft->kind = TypeKind::FUNCTION;
                ft->returnType = types::inmai();
                ft->isVariadic = true;
                outMember.sym = Symbol{origName, ft, false, true, false, imp->loc, false, false, true};
                return true;
            }
            return false;
        };

        if (!imp->alias.empty())
        {
            auto modTy = std::make_shared<Type>();
            modTy->kind = TypeKind::MODULE;
            modTy->name = !imp->libName.empty() ? imp->libName : imp->path;
            auto &members = moduleMembers_[modTy.get()];

            auto bindOne = [&](const std::string &origName, const std::string &localName)
            {
                ModuleMember m;
                m.localName = localName;
                if (!resolveDeclSymbol(origName, m))
                    return;
                members[localName] = m;
                if (m.sym.type && m.sym.type->kind == TypeKind::FUNCTION)
                {
                    modTy->methods[localName] = MethodInfo{localName, m.sym.type, m.sym.isPublic};
                }
            };

            if (!imp->itemSpecs.empty())
            {
                for (const auto &spec : imp->itemSpecs)
                {
                    bindOne(spec.name, spec.alias.empty() ? spec.name : spec.alias);
                }
            }
            else if (!imp->items.empty())
            {
                for (const auto &item : imp->items)
                {
                    bindOne(item, item);
                }
            }
            else if (moduleGraph)
            {
                if (const ModuleUnit *unit = moduleGraph->resolveImportUnit(imp))
                {
                    for (const auto &[symName, symMeta] : unit->exports)
                    {
                        if (symMeta.isPublic)
                        {
                            bindOne(symName, symName);
                        }
                    }
                }
            }

            if (!declareSymbol({imp->alias, modTy, false, true, false, imp->loc}))
            {
                error(imp->loc, "Duplicate module alias '" + imp->alias + "'");
            }
            return;
        }

        // Non-module-aliased per-item renaming (`serku math { sq aaga sqrtThasam };`)
        for (const auto &spec : imp->itemSpecs)
        {
            if (spec.alias.empty() || spec.alias == spec.name)
                continue;
            ModuleMember m;
            if (!resolveDeclSymbol(spec.name, m))
                continue;
            checkSymbolVisibility(m.sym, spec.loc.line > 0 ? spec.loc : imp->loc);
            symbolAliasTargets_[spec.alias] = spec.name;
            Symbol aliasedSym = m.sym;
            aliasedSym.name = spec.alias;
            aliasedSym.loc = spec.loc.line > 0 ? spec.loc : imp->loc;
            if (!declareSymbol(aliasedSym))
            {
                error(aliasedSym.loc, "Duplicate import alias '" + spec.alias + "'");
            }
        }
    }

    void SemanticAnalyzer::analyze(const Program &program, const ModuleGraph *moduleGraph,
                                   const std::string &targetTriple)
    {
        resolveTargetOsAndArch(targetTriple, targetOs_, targetArch_);
        scopes_.clear();
        errors_.clear();
        warnings_.clear();
        exprTypes_.clear();
        varTypes_.clear();
        destructureTypes_.clear();
        typeNodeTypes_.clear();
        constIntValues_.clear();
        resolvedGenericNames_.clear();
        resolvedSymbolNames_.clear();
        symbolAliasTargets_.clear();
        moduleMembers_.clear();
        tryReturnTypes_.clear();
        lambdaCaptures_.clear();
        resolvedCallArgs_.clear();
        allDeclaredSymbols_.clear();
        genericStructs_.clear();
        genericEnums_.clear();
        genericClasses_.clear();
        genericFuncs_.clear();
        genericTypeAliases_.clear();
        genericMethods_.clear();
        constFuncs_.clear();
        loopDepth_ = 0;
        loopLabels_.clear();
        instantiatedTypes_.clear();
        instantiatedDecls_.clear();
        mirProgram_ = MIRProgram{};
        pushScope(); // Global scope

        // Pass 1: Pre-declare types (structs, enums, classes, aliases)
        for (const auto &decl : program.declarations)
        {
            if (!stmtMatchesTarget(decl.get(), targetOs_, targetArch_))
                continue;
            predeclareTypeDecl(decl.get());
        }
        // Pass 1b: Pre-declare functions, externs, and populate struct/class members
        for (const auto &decl : program.declarations)
        {
            if (!stmtMatchesTarget(decl.get(), targetOs_, targetArch_))
                continue;
            predeclareTopLevel(decl.get());
        }
        // Pass 1c: Register aliased module imports and per-item import aliases
        for (const auto &decl : program.declarations)
        {
            if (!stmtMatchesTarget(decl.get(), targetOs_, targetArch_))
                continue;
            if (auto *imp = dynamic_cast<const ImportDecl *>(decl.get()))
            {
                registerImportBindings(imp, moduleGraph);
            }
        }
        // Pass 2: Type-check bodies and statements
        for (const auto &decl : program.declarations)
        {
            if (!stmtMatchesTarget(decl.get(), targetOs_, targetArch_))
                continue;
            checkTopLevelDecl(decl.get());
        }
        // Pass 3: Lower to typed MIR CFG & analyze return paths
        if (errors_.empty())
        {
            mirProgram_ = MIRBuilder::build(program, *this);
            for (const auto &mf : mirProgram_.functions)
            {
                if (mf.hasMissingReturnPath)
                {
                    warn(mf.loc, "Not all control paths return a value in '" + mf.name + "'");
                }
            }
        }
    }

    void SemanticAnalyzer::predeclareTypeDecl(const Stmt *stmt)
    {
        if (auto *st = dynamic_cast<const StructDecl *>(stmt))
        {
            if (!st->typeParams.empty())
            {
                genericStructs_[st->name] = st;
                return;
            }
            auto t = std::make_shared<Type>();
            t->kind = TypeKind::STRUCT;
            t->name = st->name;
            t->isPacked = st->isPacked;
            t->alignment = st->alignment;
            if (st->alignment != 0 && (st->alignment & (st->alignment - 1)) != 0)
            {
                error(st->loc, "'@align(" + std::to_string(st->alignment) + ")' requires a power of two");
            }
            if (!declareSymbol({st->name, t, false, true, true, st->loc, false, false, st->isPublic}))
            {
                error(st->loc, "Duplicate type declaration '" + st->name + "'");
            }
        }
        else if (auto *en = dynamic_cast<const EnumDecl *>(stmt))
        {
            if (!en->typeParams.empty())
            {
                genericEnums_[en->name] = en;
                return;
            }
            auto t = std::make_shared<Type>();
            t->kind = TypeKind::ENUM;
            t->name = en->name;
            int64_t val = 0;
            for (const auto &v : en->variants)
            {
                if (t->enumVariants.count(v.name))
                {
                    error(v.loc, "Duplicate enum variant '" + v.name + "' in '" + en->name + "'");
                }
                t->enumVariants[v.name] = val++;
            }
            if (!declareSymbol({en->name, t, false, true, true, en->loc, false, false, en->isPublic}))
            {
                error(en->loc, "Duplicate type declaration '" + en->name + "'");
            }
        }
        else if (auto *cls = dynamic_cast<const ClassDecl *>(stmt))
        {
            if (!cls->typeParams.empty())
            {
                genericClasses_[cls->name] = cls;
                return;
            }
            auto t = std::make_shared<Type>();
            t->kind = TypeKind::CLASS;
            t->name = cls->name;
            t->isPacked = cls->isPacked;
            t->alignment = cls->alignment;
            if (cls->alignment != 0 && (cls->alignment & (cls->alignment - 1)) != 0)
            {
                error(cls->loc, "'@align(" + std::to_string(cls->alignment) + ")' requires a power of two");
            }
            if (!declareSymbol({cls->name, t, false, true, true, cls->loc, false, false, cls->isPublic}))
            {
                error(cls->loc, "Duplicate class declaration '" + cls->name + "'");
            }
        }
        else if (auto *iface = dynamic_cast<const InterfaceDecl *>(stmt))
        {
            auto t = std::make_shared<Type>();
            t->kind = TypeKind::INTERFACE;
            t->name = iface->name;
            if (!declareSymbol({iface->name, t, false, true, true, iface->loc, false, false, iface->isPublic}))
            {
                error(iface->loc, "Duplicate interface declaration '" + iface->name + "'");
            }
        }
        else if (auto *alias = dynamic_cast<const TypeAliasDecl *>(stmt))
        {
            if (!alias->typeParams.empty())
            {
                if (genericTypeAliases_.count(alias->name) || lookupType(alias->name))
                {
                    error(alias->loc, "Duplicate generic type alias '" + alias->name + "'");
                }
                else
                {
                    genericTypeAliases_[alias->name] = alias;
                }
                return;
            }
            TypePtr target = resolveTypeNode(alias->targetType.get());
            if (!declareSymbol({alias->name, target, false, true, true, alias->loc, false, false, alias->isPublic}))
            {
                error(alias->loc, "Duplicate type alias '" + alias->name + "'");
            }
        }
    }

    TypePtr SemanticAnalyzer::buildFunctionType(const std::vector<Param> &params,
                                                const TypeNode *returnType,
                                                const TypePtr &overrideRet,
                                                bool isVariadic,
                                                bool allowDefaultArgs)
    {
        auto ft = std::make_shared<Type>();
        ft->kind = TypeKind::FUNCTION;
        ft->paramTypes.reserve(params.size());
        ft->paramNames.reserve(params.size());
        ft->defaultArgs.reserve(params.size());
        for (const auto &p : params)
        {
            ft->paramTypes.push_back(resolveTypeNode(p.type.get()));
            ft->paramNames.push_back(p.name);
            ft->defaultArgs.push_back(allowDefaultArgs ? p.defaultValue.get() : nullptr);
        }
        ft->returnType = overrideRet ? overrideRet : resolveTypeNode(returnType);
        ft->isVariadic = isVariadic;
        return ft;
    }

    void SemanticAnalyzer::populateRecordFields(const std::vector<FieldDecl> &fields,
                                                const std::string &kindLabel,
                                                const std::string &ownerName,
                                                bool forcePublic,
                                                const TypePtr &targetTy)
    {
        for (const auto &f : fields)
        {
            if (targetTy->fieldIndex.count(f.name))
            {
                error(f.loc, "Duplicate field '" + f.name + "' in '" + kindLabel + " " + ownerName + "'");
                continue;
            }
            TypePtr fTy = resolveTypeNode(f.type.get());
            if (f.defaultValue)
            {
                TypePtr dvTy = checkExprWithExpected(f.defaultValue.get(), fTy);
                if (!tryNarrowLiteralExpr(fTy, f.defaultValue.get()) && !isAssignable(fTy, dvTy))
                {
                    error(f.defaultValue->loc,
                          "Default value for field '" + f.name + "' expected '" +
                              fTy->toString() + "', got '" + dvTy->toString() + "'");
                }
            }
            targetTy->fieldIndex[f.name] = targetTy->fields.size();
            targetTy->fields.push_back(FieldInfo{
                f.name, fTy, forcePublic ? true : f.isPublic, targetTy->fields.size(), f.defaultValue.get()});
        }
    }

    void SemanticAnalyzer::predeclareTopLevel(const Stmt *stmt)
    {
        if (auto *en = dynamic_cast<const EnumDecl *>(stmt))
        {
            if (!en->typeParams.empty())
                return;
            TypePtr t = lookupType(en->name);
            if (!t)
                return;
            for (const auto &v : en->variants)
            {
                if (v.payloadType)
                {
                    t->enumPayloads[v.name] = resolveTypeNode(v.payloadType.get());
                }
            }
        }
        else if (auto *st = dynamic_cast<const StructDecl *>(stmt))
        {
            if (!st->typeParams.empty())
                return;
            TypePtr t = lookupType(st->name);
            if (!t)
                return;
            populateRecordFields(st->fields, "kattamaippu", st->name, true, t);
        }
        else if (auto *cls = dynamic_cast<const ClassDecl *>(stmt))
        {
            if (!cls->typeParams.empty())
                return;
            TypePtr t = lookupType(cls->name);
            if (!t)
                return;
            populateRecordFields(cls->fields, "vaguppu", cls->name, false, t);
            t->interfaces = cls->interfaces;
            for (const auto &ctor : cls->constructors)
            {
                t->constructorTypes.push_back(buildFunctionType(ctor.params, nullptr, t));
            }
            for (const auto &m : cls->methods)
            {
                if (!m->typeParams.empty())
                {
                    genericMethods_[cls->name + "::" + m->name] = GenericMethodTemplate{cls->name, m.get(), m->isPublic};
                }
                else
                {
                    t->methods[m->name] = MethodInfo{m->name, buildFunctionType(m->params, m->returnType.get()), m->isPublic};
                }
            }
            t->hasDestructor = (cls->destructor != nullptr);
        }
        else if (auto *iface = dynamic_cast<const InterfaceDecl *>(stmt))
        {
            TypePtr t = lookupType(iface->name);
            if (!t)
                return;
            for (const auto &m : iface->methods)
            {
                t->methods[m->name] = MethodInfo{m->name, buildFunctionType(m->params, m->returnType.get()), true};
            }
        }
        else if (auto *fn = dynamic_cast<const FuncDecl *>(stmt))
        {
            if (fn->isConst && fn->typeParams.empty())
            {
                constFuncs_[fn->name] = fn;
            }
            if (!fn->typeParams.empty())
            {
                genericFuncs_[fn->name] = fn;
                return;
            }
            TypePtr ft = buildFunctionType(fn->params, fn->returnType.get());
            if (!declareSymbol({fn->name, ft, false, true, false, fn->loc, false, false, fn->isPublic}))
            {
                error(fn->loc, "Duplicate function declaration '" + fn->name + "'");
            }
        }
        else if (auto *ext = dynamic_cast<const ExternDecl *>(stmt))
        {
            if (!ext->abi.empty() && ext->abi != "C" && ext->abi != "c")
            {
                error(ext->loc, "Unsupported extern ABI '\"" + ext->abi + "\"'; only \"C\" is supported");
            }
            if (lookupSymbol(ext->name))
                return; // idempotent across imported stdlib modules
            TypePtr ft = buildFunctionType(ext->params, ext->returnType.get(), nullptr, ext->isVariadic, false);
            if (!declareSymbol({ext->name, ft, false, true, false, ext->loc, false, false, ext->isPublic}))
            {
                error(ext->loc, "Duplicate extern function '" + ext->name + "'");
            }
        }
        else if (auto *vd = dynamic_cast<const VarDeclStmt *>(stmt))
        {
            checkVarDecl(vd);
        }
        else if (auto *extb = dynamic_cast<const ExtBlockDecl *>(stmt))
        {
            TypePtr targetTy = lookupType(extb->targetName);
            if (!targetTy || (targetTy->kind != TypeKind::STRUCT && targetTy->kind != TypeKind::CLASS))
            {
                error(extb->loc, "'virivu " + extb->targetName + "' requires an existing 'kattamaippu' or 'vaguppu'");
                return;
            }
            for (const auto &m : extb->methods)
            {
                if (!m->typeParams.empty())
                {
                    genericMethods_[extb->targetName + "::" + m->name] = GenericMethodTemplate{extb->targetName, m.get(), m->isPublic};
                }
                else
                {
                    targetTy->methods[m->name] = MethodInfo{m->name, buildFunctionType(m->params, m->returnType.get()), m->isPublic};
                }
            }
        }
    }

    void SemanticAnalyzer::checkTopLevelDecl(const Stmt *stmt)
    {
        if (auto *fn = dynamic_cast<const FuncDecl *>(stmt))
        {
            if (!fn->typeParams.empty())
                return;
            checkFuncDecl(fn, nullptr);
        }
        else if (auto *cls = dynamic_cast<const ClassDecl *>(stmt))
        {
            if (!cls->typeParams.empty())
                return;
            checkClassDecl(cls);
        }
        else if (auto *extb = dynamic_cast<const ExtBlockDecl *>(stmt))
        {
            TypePtr targetTy = lookupType(extb->targetName);
            if (!targetTy || (targetTy->kind != TypeKind::STRUCT && targetTy->kind != TypeKind::CLASS))
                return;
            TypePtr prevClass = currentClass_;
            currentClass_ = targetTy;
            for (const auto &m : extb->methods)
            {
                if (!m->typeParams.empty())
                    continue;
                checkFuncDecl(m.get(), targetTy);
            }
            currentClass_ = prevClass;
        }
        else if (auto *td = dynamic_cast<const TestDecl *>(stmt))
        {
            TypePtr prevRet = currentReturnType_;
            currentReturnType_ = types::inmai();
            checkBlock(td->body.get(), true);
            currentReturnType_ = prevRet;
        }
    }

    void SemanticAnalyzer::checkFuncDecl(const FuncDecl *fn, const TypePtr &ownerClass)
    {
        TypePtr fnType;
        if (ownerClass)
        {
            auto it = ownerClass->methods.find(fn->name);
            if (it != ownerClass->methods.end())
                fnType = it->second.funcType;
        }
        else
        {
            const Symbol *sym = lookupSymbol(fn->name);
            if (sym)
                fnType = sym->type;
        }
        if (!fnType)
            return;

        TypePtr prevRet = currentReturnType_;
        currentReturnType_ = fnType->returnType;
        pushScope();

        if (ownerClass)
        {
            declareSymbol({"suya", types::pointer(ownerClass), false, false, false, fn->loc});
        }
        for (size_t i = 0; i < fn->params.size(); ++i)
        {
            const auto &p = fn->params[i];
            if (!declareSymbol({p.name, fnType->paramTypes[i], false, false, false, p.loc}))
            {
                error(p.loc, "Duplicate parameter '" + p.name + "'");
            }
            if (p.defaultValue)
            {
                TypePtr defTy = checkExpr(p.defaultValue.get());
                TypePtr expected = fnType->paramTypes[i];
                bool litOk = (expected->isInteger() && dynamic_cast<const IntLitExpr *>(p.defaultValue.get())) ||
                             (expected->isFloat() && dynamic_cast<const FloatLitExpr *>(p.defaultValue.get()));
                if (litOk)
                {
                    exprTypes_[p.defaultValue.get()] = expected;
                }
                else if (!isAssignable(expected, defTy))
                {
                    error(p.defaultValue->loc,
                          "Default value for parameter '" + p.name + "' expected '" + expected->toString() +
                              "', got '" + defTy->toString() + "'");
                }
            }
        }
        checkBlock(fn->body.get(), false);

        popScope();
        currentReturnType_ = prevRet;
    }

    void SemanticAnalyzer::checkClassDecl(const ClassDecl *cls)
    {
        TypePtr clsType = lookupType(cls->name);
        if (!clsType)
            return;

        TypePtr prevClass = currentClass_;
        currentClass_ = clsType;

        for (const auto &ctor : cls->constructors)
        {
            TypePtr prevRet = currentReturnType_;
            currentReturnType_ = types::inmai();
            pushScope();
            declareSymbol({"suya", types::pointer(clsType), false, false, false, ctor.loc});
            for (const auto &p : ctor.params)
            {
                TypePtr pt = resolveTypeNode(p.type.get());
                if (!declareSymbol({p.name, pt, false, false, false, p.loc}))
                {
                    error(p.loc, "Duplicate constructor parameter '" + p.name + "'");
                }
                if (p.defaultValue)
                {
                    TypePtr defTy = checkExpr(p.defaultValue.get());
                    bool litOk = (pt->isInteger() && dynamic_cast<const IntLitExpr *>(p.defaultValue.get())) ||
                                 (pt->isFloat() && dynamic_cast<const FloatLitExpr *>(p.defaultValue.get()));
                    if (litOk)
                    {
                        exprTypes_[p.defaultValue.get()] = pt;
                    }
                    else if (!isAssignable(pt, defTy))
                    {
                        error(p.defaultValue->loc,
                              "Default value for parameter '" + p.name + "' expected '" + pt->toString() +
                                  "', got '" + defTy->toString() + "'");
                    }
                }
            }
            checkBlock(ctor.body.get(), false);
            popScope();
            currentReturnType_ = prevRet;
        }

        for (const auto &m : cls->methods)
        {
            if (!m->typeParams.empty())
                continue;
            checkFuncDecl(m.get(), clsType);
        }

        // Verify implemented 'oppu' interface contracts
        for (const auto &ifaceName : cls->interfaces)
        {
            TypePtr ifaceTy = lookupType(ifaceName);
            if (!ifaceTy || ifaceTy->kind != TypeKind::INTERFACE)
            {
                error(cls->loc, "Unknown 'oppu' interface '" + ifaceName + "' implemented by '" + cls->name + "'");
                continue;
            }
            for (const auto &kv : ifaceTy->methods)
            {
                auto mIt = clsType->methods.find(kv.first);
                if (mIt == clsType->methods.end())
                {
                    error(cls->loc, "Class '" + cls->name + "' does not implement method '" + kv.first +
                                        "' required by 'oppu " + ifaceName + "'");
                }
                else if (!mIt->second.isPublic)
                {
                    error(cls->loc, "Method '" + kv.first + "' in '" + cls->name +
                                        "' must be 'pothu' (public) to satisfy 'oppu " + ifaceName + "'");
                }
                else if (!mIt->second.funcType->equals(*kv.second.funcType))
                {
                    error(cls->loc, "Method '" + kv.first + "' in '" + cls->name +
                                        "' has signature '" + mIt->second.funcType->toString() +
                                        "', expected '" + kv.second.funcType->toString() + "' for 'oppu " +
                                        ifaceName + "'");
                }
            }
        }

        if (cls->destructor)
        {
            TypePtr prevRet = currentReturnType_;
            currentReturnType_ = types::inmai();
            pushScope();
            declareSymbol({"suya", types::pointer(clsType), false, false, false, cls->destructorLoc});
            checkBlock(cls->destructor.get(), false);
            popScope();
            currentReturnType_ = prevRet;
        }

        currentClass_ = prevClass;
    }

    TypePtr SemanticAnalyzer::checkBlockValue(const BlockStmt *block, bool createScope, const TypePtr &expectedTy,
                                              bool expectValue)
    {
        if (!block)
            return types::inmai();
        if (createScope)
            pushScope();
        bool terminated = false;
        bool warnedUnreachable = false;
        TypePtr resultTy = types::inmai();
        for (size_t idx = 0; idx < block->statements.size(); ++idx)
        {
            const Stmt *s = block->statements[idx].get();
            bool isLastWithoutTail = (!block->tailExpr && idx + 1 == block->statements.size());
            if (terminated && !warnedUnreachable)
            {
                warn(s->loc, "Unreachable statement after control-flow transfer");
                warnedUnreachable = true;
            }
            bool wantBranchVal = expectValue || (expectedTy && expectedTy->kind != TypeKind::INMAI);
            if (isLastWithoutTail && !terminated && wantBranchVal)
            {
                if (auto *ifs = dynamic_cast<const IfStmt *>(s))
                {
                    resultTy = checkIfValue(ifs, expectedTy, expectValue);
                    break;
                }
                if (auto *ms = dynamic_cast<const MatchStmt *>(s))
                {
                    resultTy = checkMatchValue(ms, expectedTy, expectValue);
                    break;
                }
                if (auto *nb = dynamic_cast<const BlockStmt *>(s))
                {
                    resultTy = checkBlockValue(nb, true, expectedTy, expectValue);
                    break;
                }
            }
            checkStmt(s);
            if (dynamic_cast<const ReturnStmt *>(s) ||
                dynamic_cast<const BreakStmt *>(s) ||
                dynamic_cast<const ContinueStmt *>(s))
            {
                terminated = true;
            }
        }
        if (block->tailExpr)
        {
            if (terminated && !warnedUnreachable)
            {
                warn(block->tailExpr->loc, "Unreachable tail expression after control-flow transfer");
            }
            resultTy = (expectedTy && expectedTy->kind != TypeKind::INMAI)
                           ? checkExprWithExpected(block->tailExpr.get(), expectedTy)
                           : checkExpr(block->tailExpr.get());
            if (expectedTy && expectedTy->kind != TypeKind::INMAI)
            {
                tryNarrowLiteralExpr(expectedTy, block->tailExpr.get());
                resultTy = getExprType(block->tailExpr.get());
            }
        }
        if (createScope)
            popScope();
        return resultTy;
    }

    void SemanticAnalyzer::checkBlock(const BlockStmt *block, bool createScope)
    {
        (void)checkBlockValue(block, createScope, nullptr, false);
    }

    void SemanticAnalyzer::checkStmt(const Stmt *stmt)
    {
        if (!stmt)
            return;
        if (auto *b = dynamic_cast<const BlockStmt *>(stmt))
        {
            checkBlock(b, true);
        }
        else if (auto *vd = dynamic_cast<const VarDeclStmt *>(stmt))
        {
            checkVarDecl(vd);
        }
        else if (auto *dd = dynamic_cast<const DestructureDeclStmt *>(stmt))
        {
            checkDestructureDecl(dd);
        }
        else if (auto *as = dynamic_cast<const AssignStmt *>(stmt))
        {
            checkAssign(as);
        }
        else if (auto *es = dynamic_cast<const ExprStmt *>(stmt))
        {
            checkExpr(es->expr.get());
        }
        else if (auto *le = dynamic_cast<const LetElseStmt *>(stmt))
        {
            checkLetElseStmt(le);
        }
        else if (auto *ds = dynamic_cast<const DeferStmt *>(stmt))
        {
            ++deferDepth_;
            checkStmt(ds->action.get());
            --deferDepth_;
        }
        else if (auto *ifs = dynamic_cast<const IfStmt *>(stmt))
        {
            checkIf(ifs);
        }
        else if (auto *ws = dynamic_cast<const WhileStmt *>(stmt))
        {
            checkWhile(ws);
        }
        else if (auto *dws = dynamic_cast<const DoWhileStmt *>(stmt))
        {
            checkDoWhile(dws);
        }
        else if (auto *fs = dynamic_cast<const ForStmt *>(stmt))
        {
            checkFor(fs);
        }
        else if (auto *fes = dynamic_cast<const ForeachStmt *>(stmt))
        {
            checkForeach(fes);
        }
        else if (auto *ms = dynamic_cast<const MatchStmt *>(stmt))
        {
            checkMatch(ms);
        }
        else if (auto *rs = dynamic_cast<const ReturnStmt *>(stmt))
        {
            if (deferDepth_ > 0)
            {
                error(rs->loc, "'thiruppu' (return) is not allowed inside 'mudivil' / 'mudivil?'");
            }
            TypePtr retTy = rs->value
                                ? (currentReturnType_ ? checkExprWithExpected(rs->value.get(), currentReturnType_)
                                                      : checkExpr(rs->value.get()))
                                : types::inmai();
            bool litOk = rs->value && currentReturnType_ &&
                         tryNarrowLiteralExpr(currentReturnType_, rs->value.get());
            if (currentReturnType_ && !litOk && !isAssignable(currentReturnType_, retTy))
            {
                error(rs->loc,
                      "Return type mismatch: expected '" + currentReturnType_->toString() +
                          "', got '" + retTy->toString() + "'");
            }
        }
        else if (auto *br = dynamic_cast<const BreakStmt *>(stmt))
        {
            if (deferDepth_ > 0)
            {
                error(br->loc, "'niruthu' (break) is not allowed inside 'mudivil' / 'mudivil?'");
            }
            else if (loopDepth_ == 0)
            {
                error(br->loc, "'niruthu' (break) used outside of a loop");
            }
            else if (!br->label.empty() &&
                     std::find(loopLabels_.begin(), loopLabels_.end(), br->label) == loopLabels_.end())
            {
                error(br->loc, "Unknown loop label '@" + br->label + "' in 'niruthu'");
            }
        }
        else if (auto *cont = dynamic_cast<const ContinueStmt *>(stmt))
        {
            if (deferDepth_ > 0)
            {
                error(cont->loc, "'thodaru' (continue) is not allowed inside 'mudivil' / 'mudivil?'");
            }
            else if (loopDepth_ == 0)
            {
                error(cont->loc, "'thodaru' (continue) used outside of a loop");
            }
            else if (!cont->label.empty() &&
                     std::find(loopLabels_.begin(), loopLabels_.end(), cont->label) == loopLabels_.end())
            {
                error(cont->loc, "Unknown loop label '@" + cont->label + "' in 'thodaru'");
            }
        }
        else if (dynamic_cast<const StructDecl *>(stmt) ||
                 dynamic_cast<const EnumDecl *>(stmt) ||
                 dynamic_cast<const ClassDecl *>(stmt) ||
                 dynamic_cast<const TypeAliasDecl *>(stmt))
        {
            // Local type declaration (e.g. inside thodakkam)
            predeclareTypeDecl(stmt);
            predeclareTopLevel(stmt);
            checkTopLevelDecl(stmt);
        }
    }

    void SemanticAnalyzer::checkVarDecl(const VarDeclStmt *decl)
    {
        TypePtr varTy = decl->typeAnnotation ? resolveTypeNode(decl->typeAnnotation.get()) : nullptr;
        TypePtr initTy;
        if (varTy && varTy->kind == TypeKind::ARRAY && varTy->elementType &&
            varTy->elementType->kind == TypeKind::INTERFACE)
        {
            if (auto *al = dynamic_cast<const ArrayLitExpr *>(decl->initializer.get()))
            {
                bool allOk = (al->elements.size() == varTy->arraySize);
                for (const auto &el : al->elements)
                {
                    TypePtr et = checkExpr(el.get());
                    if (!isAssignable(varTy->elementType, et))
                    {
                        error(el->loc, "Array literal element '" + et->toString() +
                                           "' does not implement '" + varTy->elementType->toString() + "'");
                        allOk = false;
                    }
                }
                if (allOk)
                    exprTypes_[al] = varTy;
                initTy = varTy;
            }
        }
        if (!initTy)
        {
            initTy = varTy
                         ? checkExprWithExpected(decl->initializer.get(), varTy)
                         : checkExpr(decl->initializer.get());
            if (!varTy)
                varTy = initTy;
        }

        bool litOk = decl->typeAnnotation && tryNarrowLiteralExpr(varTy, decl->initializer.get());
        if (varTy->kind == TypeKind::ARRAY)
        {
            if (auto *al = dynamic_cast<const ArrayLitExpr *>(decl->initializer.get()))
            {
                if (al->repeatCount)
                {
                    int64_t rCnt = 0;
                    if (evalConstInt(al->repeatCount.get(), rCnt) &&
                        static_cast<uint64_t>(rCnt) == varTy->arraySize &&
                        !al->elements.empty())
                    {
                        bool elOk = tryNarrowLiteralExpr(varTy->elementType, al->elements[0].get()) ||
                                    isAssignable(varTy->elementType, getExprType(al->elements[0].get()));
                        if (elOk)
                        {
                            exprTypes_[al] = varTy;
                            litOk = true;
                        }
                    }
                }
                else if (al->elements.size() == varTy->arraySize)
                {
                    bool allLitOk = true;
                    for (const auto &el : al->elements)
                    {
                        if (!tryNarrowLiteralExpr(varTy->elementType, el.get()) &&
                            !isAssignable(varTy->elementType, getExprType(el.get())))
                        {
                            allLitOk = false;
                            break;
                        }
                    }
                    if (allLitOk)
                    {
                        exprTypes_[al] = varTy;
                        litOk = true;
                    }
                }
            }
        }
        if (decl->typeAnnotation && !litOk && !isAssignable(varTy, initTy))
        {
            error(decl->loc,
                  "Cannot initialize '" + decl->name + "' of type '" + varTy->toString() +
                      "' with value of type '" + initTy->toString() + "'");
        }

        varTypes_[decl] = varTy;
        if (decl->isConst && varTy && varTy->isInteger())
        {
            int64_t cv = 0;
            if (evalConstInt(decl->initializer.get(), cv))
            {
                constIntValues_[decl->name] = cv;
            }
        }
        bool isLocal = scopes_.size() > 1;
        if (!declareSymbol({decl->name, varTy, decl->isMutable, decl->isConst, false, decl->loc, isLocal, false, decl->isPublic}))
        {
            error(decl->loc, "Redeclaration of '" + decl->name + "' in the same scope");
        }
    }

    void SemanticAnalyzer::checkDestructureDecl(const DestructureDeclStmt *decl)
    {
        TypePtr initTy = checkExpr(decl->initializer.get());
        destructureTypes_[decl] = initTy;
        if (decl->isTuple)
        {
            if (!initTy || initTy->kind != TypeKind::TUPLE)
            {
                if (initTy && initTy->kind != TypeKind::ERROR_TYPE)
                {
                    error(decl->loc, "Tuple destructuring requires a tuple value, got '" +
                                         initTy->toString() + "'");
                }
                return;
            }
            if (decl->bindings.size() > initTy->tupleElements.size())
            {
                error(decl->loc, "Tuple destructuring binds " + std::to_string(decl->bindings.size()) +
                                     " element(s), but tuple only has " +
                                     std::to_string(initTy->tupleElements.size()));
            }
            for (size_t i = 0; i < decl->bindings.size() && i < initTy->tupleElements.size(); ++i)
            {
                const auto &b = decl->bindings[i];
                if (b.localName == "_")
                    continue;
                if (!declareSymbol({b.localName, initTy->tupleElements[i], b.isMutable, false, false,
                                    b.loc, true, false, true}))
                {
                    error(b.loc, "Redeclaration of '" + b.localName + "' in the same scope");
                }
            }
            return;
        }
        if (!initTy || (initTy->kind != TypeKind::STRUCT && initTy->kind != TypeKind::CLASS))
        {
            if (initTy && initTy->kind != TypeKind::ERROR_TYPE)
            {
                error(decl->loc, "Destructuring requires a 'kattamaippu' or 'vaguppu', got '" +
                                     initTy->toString() + "'");
            }
            return;
        }
        for (const auto &b : decl->bindings)
        {
            auto fIt = initTy->fieldIndex.find(b.fieldName);
            if (fIt == initTy->fieldIndex.end())
            {
                error(b.loc, "Type '" + initTy->name + "' has no field '" + b.fieldName + "'");
                continue;
            }
            const FieldInfo &fi = initTy->fields[fIt->second];
            if (!fi.isPublic && (!currentClass_ || currentClass_->name != initTy->name))
            {
                error(b.loc, "Field '" + b.fieldName + "' of '" + initTy->name + "' is 'thani' (private)");
            }
            if (b.localName != "_" &&
                !declareSymbol({b.localName, fi.type, b.isMutable, false, false, b.loc, true, false, true}))
            {
                error(b.loc, "Redeclaration of '" + b.localName + "' in the same scope");
            }
        }
    }

    void SemanticAnalyzer::checkAssign(const AssignStmt *stmt)
    {
        TypePtr targetTy = checkExpr(stmt->target.get());
        TypePtr valTy = (stmt->op == TokenKind::EQ && targetTy && targetTy->kind == TypeKind::FUNCTION)
                            ? checkExprWithExpected(stmt->value.get(), targetTy)
                            : checkExpr(stmt->value.get());

        std::string reason;
        if (!isLValueMutable(stmt->target.get(), reason))
        {
            error(stmt->loc, reason, "Declare the variable with 'edu maari' to allow mutation");
        }
        bool isSorgalAppend = (stmt->op == TokenKind::PLUS_EQ && targetTy->kind == TypeKind::SORGAL &&
                               valTy->kind == TypeKind::SORGAL);
        if (stmt->op == TokenKind::EQ)
        {
            if (auto *idxTarget = dynamic_cast<const IndexExpr *>(stmt->target.get()))
            {
                TypePtr arrTy = getExprType(idxTarget->array.get());
                TypePtr baseTy = (arrTy && arrTy->kind == TypeKind::POINTER) ? arrTy->elementType : arrTy;
                if (baseTy && (baseTy->kind == TypeKind::CLASS || baseTy->kind == TypeKind::STRUCT) &&
                    baseTy->methods.count("__set"))
                {
                    const TypePtr &setFnTy = baseTy->methods.at("__set").funcType;
                    TypePtr idxArgTy = getExprType(idxTarget->index.get());
                    if (setFnTy && setFnTy->paramTypes.size() == 2)
                    {
                        if (!isAssignable(setFnTy->paramTypes[0], idxArgTy))
                        {
                            error(idxTarget->index->loc, "Index type '" + idxArgTy->toString() + "' incompatible with '__set'");
                        }
                        if (!isAssignable(setFnTy->paramTypes[1], valTy))
                        {
                            error(stmt->loc, "Value type '" + valTy->toString() + "' incompatible with '__set'");
                        }
                        resolvedAssignOps_[stmt] = baseTy->name + "____set";
                        return;
                    }
                }
            }
        }
        if (stmt->op != TokenKind::EQ && (targetTy->kind == TypeKind::STRUCT || targetTy->kind == TypeKind::CLASS))
        {
            const char *opName = nullptr;
            switch (stmt->op)
            {
            case TokenKind::PLUS_EQ: opName = "__add"; break;
            case TokenKind::MINUS_EQ: opName = "__sub"; break;
            case TokenKind::STAR_EQ: opName = "__mul"; break;
            case TokenKind::SLASH_EQ: opName = "__div"; break;
            case TokenKind::PERCENT_EQ: opName = "__mod"; break;
            default: break;
            }
            if (opName && targetTy->methods.count(opName))
            {
                const TypePtr &mFnTy = targetTy->methods.at(opName).funcType;
                if (mFnTy && mFnTy->paramTypes.size() == 1 &&
                    isAssignable(mFnTy->paramTypes[0], valTy) &&
                    isAssignable(targetTy, mFnTy->returnType))
                {
                    resolvedAssignOps_[stmt] = targetTy->name + "__" + opName;
                    return;
                }
            }
        }
        if (stmt->op != TokenKind::EQ && !targetTy->isNumeric() && !targetTy->isSimdVec() &&
            !isSorgalAppend && targetTy->kind != TypeKind::ERROR_TYPE)
        {
            error(stmt->loc, "Compound assignment requires numeric target type, got '" + targetTy->toString() + "'");
        }
        if ((stmt->op == TokenKind::SLASH_EQ || stmt->op == TokenKind::PERCENT_EQ) &&
            targetTy->isInteger())
        {
            int64_t dv = 0;
            if (evalConstInt(stmt->value.get(), dv) && dv == 0)
            {
                warn(stmt->loc, "Division or modulo by constant zero");
            }
        }
        bool litOk = tryNarrowLiteralExpr(targetTy, stmt->value.get());
        if (!litOk && !isAssignable(targetTy, valTy))
        {
            error(stmt->loc,
                  "Cannot assign value of type '" + valTy->toString() + "' to '" +
                      targetTy->toString() + "'");
        }
    }

    bool SemanticAnalyzer::tryNarrowLiteralExpr(const TypePtr &targetTy, const Expr *expr)
    {
        if (!targetTy || !expr)
            return false;
        if (targetTy->kind == TypeKind::TUPLE)
        {
            auto *tl = dynamic_cast<const TupleLitExpr *>(expr);
            if (!tl || tl->elements.size() != targetTy->tupleElements.size())
                return false;
            for (size_t i = 0; i < tl->elements.size(); ++i)
            {
                if (!tryNarrowLiteralExpr(targetTy->tupleElements[i], tl->elements[i].get()) &&
                    !isAssignable(targetTy->tupleElements[i], getExprType(tl->elements[i].get())))
                {
                    return false;
                }
            }
            exprTypes_[expr] = targetTy;
            return true;
        }
        auto *un = dynamic_cast<const UnaryExpr *>(expr);
        const Expr *inner = (un && un->op == TokenKind::MINUS) ? un->operand.get() : expr;
        if (auto *il = dynamic_cast<const IntLitExpr *>(inner))
        {
            if (!targetTy->isInteger() || il->suffixType != TokenKind::END_OF_FILE)
                return false;
        }
        else if (auto *fl = dynamic_cast<const FloatLitExpr *>(inner))
        {
            if (!targetTy->isFloat() || fl->suffixType != TokenKind::END_OF_FILE)
                return false;
        }
        else
        {
            return false;
        }
        exprTypes_[expr] = targetTy;
        if (inner != expr)
            exprTypes_[inner] = targetTy;
        return true;
    }

    bool SemanticAnalyzer::isLValueMutable(const Expr *expr, std::string &reasonOut) const
    {
        if (auto *id = dynamic_cast<const IdentExpr *>(expr))
        {
            const Symbol *sym = lookupSymbol(id->name);
            if (!sym)
            {
                reasonOut = "Undeclared variable '" + id->name + "'";
                return false;
            }
            if (sym->isConst)
            {
                reasonOut = "Cannot assign to 'maradha' constant '" + id->name + "'";
                return false;
            }
            if (!sym->isMutable)
            {
                reasonOut = "Cannot assign to immutable 'edu' variable '" + id->name + "'";
                return false;
            }
            return true;
        }
        if (auto *mem = dynamic_cast<const MemberExpr *>(expr))
        {
            if (dynamic_cast<const ThisExpr *>(mem->object.get()))
            {
                return true; // suya.field is mutable inside methods/constructors
            }
            // Dereferenced pointer or mutable struct
            TypePtr objTy = getExprType(mem->object.get());
            if (objTy && objTy->kind == TypeKind::POINTER)
                return true;
            return isLValueMutable(mem->object.get(), reasonOut);
        }
        if (auto *idx = dynamic_cast<const IndexExpr *>(expr))
        {
            TypePtr arrTy = getExprType(idx->array.get());
            if (arrTy && (arrTy->kind == TypeKind::POINTER || arrTy->kind == TypeKind::SLICE))
                return true;
            return isLValueMutable(idx->array.get(), reasonOut);
        }
        if (auto *un = dynamic_cast<const UnaryExpr *>(expr))
        {
            if (un->op == TokenKind::STAR)
                return true;
        }
        reasonOut = "Expression is not a mutable lvalue";
        return false;
    }

    void SemanticAnalyzer::checkPatternBind(const Expr *pat, const TypePtr &scrTy,
                                            const SourceLocation &loc, bool allowBareIdentBind,
                                            std::unordered_map<std::string, bool> *coveredEnumVariants,
                                            std::unordered_set<std::string> *seenBindings)
    {
        if (!pat || !scrTy || scrTy->kind == TypeKind::ERROR_TYPE)
            return;
        std::unordered_set<std::string> localSeen;
        if (!seenBindings)
            seenBindings = &localSeen;

        if (auto *id = dynamic_cast<const IdentExpr *>(pat))
        {
            if (id->name == "_")
                return;
            if (scrTy->kind == TypeKind::ENUM && scrTy->enumVariants.count(id->name) && !lookupSymbol(id->name))
            {
                if (coveredEnumVariants)
                    (*coveredEnumVariants)[id->name] = true;
                return;
            }
            if (allowBareIdentBind)
            {
                if (!seenBindings->insert(id->name).second ||
                    !declareSymbol({id->name, scrTy, false, false, false, id->loc, true, false, true}))
                {
                    error(id->loc, "Identifier '" + id->name + "' bound more than once in pattern");
                }
                return;
            }
            TypePtr pt = checkExpr(pat);
            if (!isAssignable(scrTy, pt))
            {
                error(loc, "Pattern type '" + pt->toString() + "' does not match '" + scrTy->toString() + "'");
            }
            return;
        }
        if (auto *tl = dynamic_cast<const TupleLitExpr *>(pat))
        {
            if (scrTy->kind != TypeKind::TUPLE || tl->elements.size() != scrTy->tupleElements.size())
            {
                error(pat->loc, "Tuple pattern expects '" + scrTy->toString() + "'");
                return;
            }
            for (size_t i = 0; i < tl->elements.size(); ++i)
            {
                checkPatternBind(tl->elements[i].get(), scrTy->tupleElements[i], pat->loc, true, coveredEnumVariants, seenBindings);
            }
            return;
        }
        if (auto *sl = dynamic_cast<const StructLitExpr *>(pat))
        {
            bool nameOk = (scrTy->kind == TypeKind::STRUCT || scrTy->kind == TypeKind::CLASS) &&
                          (scrTy->name == sl->typeName || scrTy->name.rfind(sl->typeName + "__", 0) == 0);
            if (!nameOk)
            {
                error(sl->loc, "Struct pattern '" + sl->typeName + "' does not match '" + scrTy->toString() + "'");
                return;
            }
            for (const auto &fi : sl->fields)
            {
                auto fIt = scrTy->fieldIndex.find(fi.name);
                if (fIt == scrTy->fieldIndex.end())
                {
                    error(fi.loc, "Type '" + scrTy->name + "' has no field '" + fi.name + "'");
                    continue;
                }
                const FieldInfo &fInfo = scrTy->fields[fIt->second];
                if (!fInfo.isPublic && (!currentClass_ || currentClass_->name != scrTy->name))
                {
                    error(fi.loc, "Field '" + fi.name + "' of '" + scrTy->name + "' is 'thani' (private)");
                }
                checkPatternBind(fi.value.get(), fInfo.type, fi.loc, true, coveredEnumVariants, seenBindings);
            }
            return;
        }
        if (scrTy->kind == TypeKind::ENUM)
        {
            auto matchesPrefix = [&](const Expr *objExpr) -> bool {
                if (auto *id = dynamic_cast<const IdentExpr *>(objExpr))
                    return id->name == scrTy->name || scrTy->name.rfind(id->name + "__", 0) == 0;
                return false;
            };
            if (auto *call = dynamic_cast<const CallExpr *>(pat))
            {
                std::string variant;
                if (auto *mem = dynamic_cast<const MemberExpr *>(call->callee.get()))
                {
                    if (matchesPrefix(mem->object.get()) ||
                        (checkExpr(mem->object.get()) && getExprType(mem->object.get())->equals(*scrTy)))
                        variant = mem->member;
                }
                else if (auto *cid = dynamic_cast<const IdentExpr *>(call->callee.get()))
                {
                    if (scrTy->enumVariants.count(cid->name))
                        variant = cid->name;
                }
                if (!variant.empty() && scrTy->enumVariants.count(variant))
                {
                    if (coveredEnumVariants)
                        (*coveredEnumVariants)[variant] = true;
                    auto payIt = scrTy->enumPayloads.find(variant);
                    if (payIt != scrTy->enumPayloads.end() && call->args.size() == 1)
                    {
                        checkPatternBind(call->args[0].get(), payIt->second, pat->loc, true, nullptr, seenBindings);
                    }
                    else if (payIt != scrTy->enumPayloads.end() && call->args.empty())
                    {
                        error(pat->loc, "Payload variant '" + variant + "' requires a binding argument");
                    }
                    else if (!call->args.empty())
                    {
                        error(pat->loc, "Variant '" + variant + "' does not accept that many pattern arguments");
                    }
                    return;
                }
            }
            else if (auto *mem = dynamic_cast<const MemberExpr *>(pat))
            {
                if ((matchesPrefix(mem->object.get()) ||
                     (checkExpr(mem->object.get()) && getExprType(mem->object.get())->equals(*scrTy))) &&
                    scrTy->enumVariants.count(mem->member))
                {
                    if (coveredEnumVariants)
                        (*coveredEnumVariants)[mem->member] = true;
                    return;
                }
            }
        }
        TypePtr pt = checkExpr(pat);
        if (tryNarrowLiteralExpr(scrTy, pat))
            return;
        if (!isAssignable(scrTy, pt))
        {
            error(loc, "Pattern type '" + pt->toString() + "' does not match '" + scrTy->toString() + "'");
        }
    }

    void SemanticAnalyzer::checkLetElseStmt(const LetElseStmt *stmt)
    {
        TypePtr scrTy = checkExpr(stmt->scrutinee.get());
        if (stmt->elseBlock)
        {
            checkBlock(stmt->elseBlock.get(), true);
            std::function<bool(const BlockStmt *)> blockDiverges = [&](const BlockStmt *blk) -> bool {
                if (!blk || blk->statements.empty()) return false;
                const Stmt *last = blk->statements.back().get();
                if (dynamic_cast<const ReturnStmt *>(last) ||
                    dynamic_cast<const BreakStmt *>(last) ||
                    dynamic_cast<const ContinueStmt *>(last))
                {
                    return true;
                }
                if (auto *nb = dynamic_cast<const BlockStmt *>(last)) return blockDiverges(nb);
                if (auto *ifs = dynamic_cast<const IfStmt *>(last))
                {
                    if (!ifs->elseBranch) return false;
                    if (!blockDiverges(ifs->ifBranch.body.get()) || !blockDiverges(ifs->elseBranch.get()))
                        return false;
                    for (const auto &eb : ifs->elseIfBranches)
                    {
                        if (!blockDiverges(eb.body.get())) return false;
                    }
                    return true;
                }
                return false;
            };
            if (!blockDiverges(stmt->elseBlock.get()))
            {
                error(stmt->elseBlock->loc, "'illayanil' block of 'edu ... illayanil' must diverge ('thiruppu', 'niruthu', or 'thodaru')");
            }
        }
        else
        {
            std::function<bool(const Expr *, const TypePtr &)> isIrrefutable = [&](const Expr *p, const TypePtr &ty) -> bool {
                if (auto *id = dynamic_cast<const IdentExpr *>(p))
                {
                    if (id->name == "_") return true;
                    if (ty && ty->kind == TypeKind::ENUM && ty->enumVariants.count(id->name) && !lookupSymbol(id->name))
                        return false;
                    return true;
                }
                if (auto *tl = dynamic_cast<const TupleLitExpr *>(p))
                {
                    if (!ty || ty->kind != TypeKind::TUPLE || tl->elements.size() != ty->tupleElements.size())
                        return false;
                    for (size_t i = 0; i < tl->elements.size(); ++i)
                    {
                        if (!isIrrefutable(tl->elements[i].get(), ty->tupleElements[i])) return false;
                    }
                    return true;
                }
                if (auto *sl = dynamic_cast<const StructLitExpr *>(p))
                {
                    if (!ty || (ty->kind != TypeKind::STRUCT && ty->kind != TypeKind::CLASS)) return false;
                    for (const auto &fi : sl->fields)
                    {
                        auto fIt = ty->fieldIndex.find(fi.name);
                        if (fIt == ty->fieldIndex.end()) return false;
                        if (!isIrrefutable(fi.value.get(), ty->fields[fIt->second].type)) return false;
                    }
                    return true;
                }
                return false;
            };
            if (scrTy && scrTy->kind != TypeKind::ERROR_TYPE && !isIrrefutable(stmt->pattern.get(), scrTy))
            {
                error(stmt->loc, "Refutable pattern in 'edu' destructuring requires an 'illayanil { ... }' block");
            }
        }
        checkPatternBind(stmt->pattern.get(), scrTy, stmt->loc, true, nullptr);
    }

    TypePtr SemanticAnalyzer::checkIfValue(const IfStmt *stmt, const TypePtr &expectedTy, bool expectValue)
    {
        auto checkOneBranch = [&](const IfBranch &br, const char *ctxLabel) -> TypePtr {
            if (br.letPattern)
            {
                TypePtr scrTy = checkExpr(br.condition.get());
                pushScope();
                checkPatternBind(br.letPattern.get(), scrTy, br.loc, true, nullptr);
                TypePtr bt = checkBlockValue(br.body.get(), false, expectedTy, expectValue);
                popScope();
                return bt;
            }
            TypePtr cb = checkExpr(br.condition.get());
            if (cb->kind != TypeKind::BOOLIUM && cb->kind != TypeKind::ERROR_TYPE)
            {
                error(br.loc, std::string("Condition in '") + ctxLabel + "' must be 'boolium', got '" + cb->toString() + "'");
            }
            return checkBlockValue(br.body.get(), true, expectedTy, expectValue);
        };

        auto isDivergingBlock = [](const BlockStmt *b) -> bool {
            if (!b || b->tailExpr || b->statements.empty())
                return false;
            const Stmt *last = b->statements.back().get();
            return dynamic_cast<const ReturnStmt *>(last) ||
                   dynamic_cast<const BreakStmt *>(last) ||
                   dynamic_cast<const ContinueStmt *>(last);
        };

        TypePtr resTy = checkOneBranch(stmt->ifBranch, "enil");
        bool firstDiv = isDivergingBlock(stmt->ifBranch.body.get());

        auto mergeBranchTy = [&](const TypePtr &bt, const BlockStmt *body, const SourceLocation &bLoc) {
            bool bDiv = isDivergingBlock(body);
            if (firstDiv && !bDiv)
            {
                resTy = bt;
                firstDiv = false;
                return;
            }
            if (resTy && resTy->kind != TypeKind::INMAI && !bDiv && bt && bt->kind != TypeKind::INMAI &&
                !isAssignable(resTy, bt) && !(body && body->tailExpr && tryNarrowLiteralExpr(resTy, body->tailExpr.get())))
            {
                if (isAssignable(bt, resTy) && stmt->ifBranch.body && stmt->ifBranch.body->tailExpr &&
                    tryNarrowLiteralExpr(bt, stmt->ifBranch.body->tailExpr.get()))
                {
                    resTy = bt;
                }
                else
                {
                    error(bLoc, "'allathu enil' branch type '" + bt->toString() + "' incompatible with '" + resTy->toString() + "'");
                }
            }
        };

        for (const auto &br : stmt->elseIfBranches)
        {
            TypePtr bt = checkOneBranch(br, "allathu enil");
            mergeBranchTy(bt, br.body.get(), br.loc);
        }
        if (stmt->elseBranch)
        {
            TypePtr et = checkBlockValue(stmt->elseBranch.get(), true, expectedTy ? expectedTy : resTy, expectValue);
            bool eDiv = isDivergingBlock(stmt->elseBranch.get());
            if (firstDiv && !eDiv)
            {
                resTy = et;
            }
            else if (resTy && resTy->kind != TypeKind::INMAI && !eDiv && !isAssignable(resTy, et) &&
                     !tryNarrowLiteralExpr(resTy, stmt->elseBranch->tailExpr.get()))
            {
                if (isAssignable(et, resTy) && stmt->ifBranch.body && stmt->ifBranch.body->tailExpr &&
                    tryNarrowLiteralExpr(et, stmt->ifBranch.body->tailExpr.get()))
                {
                    resTy = et;
                }
                else
                {
                    error(stmt->elseBranch->loc,
                          "'illayanil' branch type '" + et->toString() + "' incompatible with '" + resTy->toString() + "'");
                }
            }
        }
        else if (expectValue && resTy && resTy->kind != TypeKind::INMAI && !firstDiv)
        {
            error(stmt->loc, "'enil' expression returning '" + resTy->toString() + "' requires an 'illayanil' branch");
        }
        return resTy ? resTy : types::inmai();
    }

    void SemanticAnalyzer::checkIf(const IfStmt *stmt)
    {
        (void)checkIfValue(stmt, nullptr);
    }

    void SemanticAnalyzer::checkWhile(const WhileStmt *stmt)
    {
        if (!stmt->label.empty())
            loopLabels_.push_back(stmt->label);
        if (stmt->letPattern)
        {
            TypePtr scrTy = checkExpr(stmt->condition.get());
            pushScope();
            checkPatternBind(stmt->letPattern.get(), scrTy, stmt->loc, true, nullptr);
            loopDepth_++;
            checkBlock(stmt->body.get(), false);
            loopDepth_--;
            popScope();
        }
        else
        {
            TypePtr c = checkExpr(stmt->condition.get());
            if (c->kind != TypeKind::BOOLIUM && c->kind != TypeKind::ERROR_TYPE)
            {
                error(stmt->loc, "Condition in 'varai' must be 'boolium', got '" + c->toString() + "'");
            }
            loopDepth_++;
            checkBlock(stmt->body.get(), true);
            loopDepth_--;
        }
        if (!stmt->label.empty())
            loopLabels_.pop_back();
    }

    void SemanticAnalyzer::checkDoWhile(const DoWhileStmt *stmt)
    {
        if (!stmt->label.empty())
            loopLabels_.push_back(stmt->label);
        loopDepth_++;
        checkBlock(stmt->body.get(), true);
        loopDepth_--;
        if (!stmt->label.empty())
            loopLabels_.pop_back();

        TypePtr c = checkExpr(stmt->condition.get());
        if (c->kind != TypeKind::BOOLIUM && c->kind != TypeKind::ERROR_TYPE)
        {
            error(stmt->condition->loc,
                  "Condition in 'sei ... varai' must be 'boolium', got '" + c->toString() + "'");
        }
    }

    void SemanticAnalyzer::checkFor(const ForStmt *stmt)
    {
        pushScope();
        if (stmt->init)
            checkStmt(stmt->init.get());
        if (stmt->condition)
        {
            TypePtr c = checkExpr(stmt->condition.get());
            if (c->kind != TypeKind::BOOLIUM && c->kind != TypeKind::ERROR_TYPE)
            {
                error(stmt->condition->loc, "Condition in 'ovvoru' must be 'boolium'");
            }
        }
        if (stmt->step)
            checkStmt(stmt->step.get());
        if (!stmt->label.empty())
            loopLabels_.push_back(stmt->label);
        loopDepth_++;
        checkBlock(stmt->body.get(), false);
        loopDepth_--;
        if (!stmt->label.empty())
            loopLabels_.pop_back();
        popScope();
    }

    void SemanticAnalyzer::checkForeach(const ForeachStmt *stmt)
    {
        TypePtr collTy = checkExpr(stmt->collection.get());
        TypePtr elemTy = types::error();
        if (stmt->rangeEnd)
        {
            TypePtr endTy = checkExpr(stmt->rangeEnd.get());
            if (!collTy->isInteger() && collTy->kind != TypeKind::ERROR_TYPE)
            {
                error(stmt->collection->loc, "Range start in 'ovvondraga' must be an integer, got '" + collTy->toString() + "'");
            }
            if (!endTy->isInteger() && endTy->kind != TypeKind::ERROR_TYPE)
            {
                error(stmt->rangeEnd->loc, "Range end in 'ovvondraga' must be an integer, got '" + endTy->toString() + "'");
            }
            if (collTy->isInteger() && dynamic_cast<const IntLitExpr *>(stmt->rangeEnd.get()))
            {
                exprTypes_[stmt->rangeEnd.get()] = collTy;
            }
            elemTy = collTy->isInteger() ? collTy : types::en64();
        }
        else if (collTy->kind == TypeKind::ARRAY || collTy->kind == TypeKind::SLICE)
        {
            elemTy = collTy->elementType;
        }
        else if (collTy->kind == TypeKind::SORGAL)
        {
            elemTy = types::ezhuthu();
        }
        else
        {
            TypePtr clsTy = (collTy->kind == TypeKind::POINTER && collTy->elementType) ? collTy->elementType : collTy;
            bool isIterableContainer = false;
            if (clsTy && (clsTy->kind == TypeKind::CLASS || clsTy->kind == TypeKind::STRUCT) &&
                clsTy->methods.count("alavuKandu") && clsTy->methods.count("edukkavum"))
            {
                const TypePtr &lenFn = clsTy->methods.at("alavuKandu").funcType;
                const TypePtr &getFn = clsTy->methods.at("edukkavum").funcType;
                if (lenFn && lenFn->paramTypes.empty() && lenFn->returnType && lenFn->returnType->isInteger() &&
                    getFn && getFn->paramTypes.size() == 1 && getFn->paramTypes[0] && getFn->paramTypes[0]->isInteger() &&
                    getFn->returnType)
                {
                    elemTy = getFn->returnType;
                    isIterableContainer = true;
                }
            }
            if (!isIterableContainer && collTy->kind != TypeKind::ERROR_TYPE)
            {
                error(stmt->loc,
                      "'ovvondraga' requires an integer range ('a..b'), array, slice, 'sorgal', or 'alavuKandu'/'edukkavum' container, got '" +
                          collTy->toString() + "'");
            }
        }
        pushScope();
        auto declareLoopBinding = [&](const std::string &name, const TypePtr &ty, const SourceLocation &loc) {
            if (name == "_")
                return;
            if (!declareSymbol({name, ty, false, false, false, loc}))
            {
                error(loc, "Duplicate loop variable '" + name + "' in 'ovvondraga'");
            }
        };
        if (stmt->varNames.empty())
        {
            declareLoopBinding(stmt->varName, elemTy, stmt->loc);
        }
        else if (elemTy && elemTy->kind == TypeKind::TUPLE &&
                 stmt->varNames.size() == elemTy->tupleElements.size())
        {
            for (size_t i = 0; i < stmt->varNames.size(); ++i)
            {
                SourceLocation vLoc = (i < stmt->varLocs.size()) ? stmt->varLocs[i] : stmt->loc;
                declareLoopBinding(stmt->varNames[i], elemTy->tupleElements[i], vLoc);
            }
        }
        else if (stmt->varNames.size() == 2)
        {
            SourceLocation loc0 = (!stmt->varLocs.empty()) ? stmt->varLocs[0] : stmt->loc;
            SourceLocation loc1 = (stmt->varLocs.size() > 1) ? stmt->varLocs[1] : stmt->loc;
            declareLoopBinding(stmt->varNames[0], types::en64(), loc0);
            declareLoopBinding(stmt->varNames[1], elemTy, loc1);
        }
        else
        {
            error(stmt->loc, "Expected 2 variables '(index, value)' or matching tuple arity in 'ovvondraga'");
            for (size_t i = 0; i < stmt->varNames.size(); ++i)
            {
                SourceLocation vLoc = (i < stmt->varLocs.size()) ? stmt->varLocs[i] : stmt->loc;
                declareSymbol({stmt->varNames[i], types::error(), false, false, false, vLoc});
            }
        }
        if (!stmt->label.empty())
            loopLabels_.push_back(stmt->label);
        loopDepth_++;
        checkBlock(stmt->body.get(), false);
        loopDepth_--;
        if (!stmt->label.empty())
            loopLabels_.pop_back();
        popScope();
    }

    void SemanticAnalyzer::checkBlockWithExtraVar(const BlockStmt *block,
                                                  const std::string &varName,
                                                  const TypePtr &varTy,
                                                  const SourceLocation &loc,
                                                  const Expr *guardExpr)
    {
        if (!block)
            return;
        pushScope();
        if (!varName.empty())
        {
            declareSymbol({varName, varTy, false, false, false, loc});
        }
        if (guardExpr)
        {
            TypePtr gTy = checkExpr(guardExpr);
            if (gTy->kind != TypeKind::BOOLIUM && gTy->kind != TypeKind::ERROR_TYPE)
            {
                error(guardExpr->loc, "Match guard must be 'boolium', got '" + gTy->toString() + "'");
            }
        }
        (void)checkBlockValue(block, false, nullptr);
        popScope();
    }

    TypePtr SemanticAnalyzer::checkMatchValue(const MatchStmt *stmt, const TypePtr &expectedTy, bool expectValue)
    {
        TypePtr scrTy = checkExpr(stmt->scrutinee.get());
        std::unordered_map<std::string, bool> coveredVariants;
        bool hasWildcardNoGuard = false;
        TypePtr resTy;
        auto recordArmTy = [&](const TypePtr &t, const BlockStmt *b) {
            if (!t || t->kind == TypeKind::INMAI)
                return;
            if (!resTy || resTy->kind == TypeKind::INMAI)
            {
                resTy = t;
            }
            else if (!isAssignable(resTy, t) &&
                     !(b && b->tailExpr && tryNarrowLiteralExpr(resTy, b->tailExpr.get())))
            {
                error(b ? b->loc : stmt->loc,
                      "Match arm type '" + t->toString() + "' incompatible with '" + resTy->toString() + "'");
            }
        };

        for (const auto &arm : stmt->arms)
        {
            pushScope();
            checkPatternBind(arm.pattern.get(), scrTy, arm.loc, false, &coveredVariants);
            if (!arm.guard && arm.extraPatterns.empty() && !arm.rangeEnd)
            {
                if (auto *id = dynamic_cast<const IdentExpr *>(arm.pattern.get()); id && id->name == "_")
                    hasWildcardNoGuard = true;
            }
            for (const auto &ep : arm.extraPatterns)
            {
                checkPatternBind(ep.get(), scrTy, arm.loc, false, &coveredVariants);
            }
            if (arm.rangeEnd)
            {
                if (!scrTy->isInteger() && scrTy->kind != TypeKind::EZHUTHU && scrTy->kind != TypeKind::ERROR_TYPE)
                {
                    error(arm.loc, "Range pattern in 'poruthu' requires integer or 'ezhuthu' scrutinee, got '" +
                                       scrTy->toString() + "'");
                }
                TypePtr endPatTy = checkExpr(arm.rangeEnd.get());
                if (!tryNarrowLiteralExpr(scrTy, arm.rangeEnd.get()) && !isAssignable(scrTy, endPatTy))
                {
                    error(arm.rangeEnd->loc,
                          "Range end type '" + endPatTy->toString() + "' does not match '" + scrTy->toString() + "'");
                }
            }
            if (arm.guard)
            {
                TypePtr gTy = checkExpr(arm.guard.get());
                if (gTy->kind != TypeKind::BOOLIUM && gTy->kind != TypeKind::ERROR_TYPE)
                {
                    error(arm.guard->loc, "Match guard must be 'boolium', got '" + gTy->toString() + "'");
                }
            }
            TypePtr armTy = checkBlockValue(arm.body.get(), false, expectedTy ? expectedTy : resTy, expectValue);
            recordArmTy(armTy, arm.body.get());
            popScope();
        }
        if (stmt->defaultArm)
        {
            TypePtr defTy = checkBlockValue(stmt->defaultArm.get(), true, expectedTy ? expectedTy : resTy, expectValue);
            recordArmTy(defTy, stmt->defaultArm.get());
        }
        else if (scrTy->kind == TypeKind::ENUM)
        {
            std::vector<std::string> missing;
            for (const auto &kv : scrTy->enumVariants)
            {
                if (!coveredVariants.count(kv.first))
                    missing.push_back(kv.first);
            }
            if (!missing.empty() && !hasWildcardNoGuard)
            {
                std::sort(missing.begin(), missing.end());
                std::string msg = "Non-exhaustive 'poruthu' match on '" + scrTy->name + "'; missing variant(s): ";
                for (size_t i = 0; i < missing.size(); ++i)
                {
                    if (i > 0) msg += ", ";
                    msg += missing[i];
                }
                if (expectValue && resTy && resTy->kind != TypeKind::INMAI)
                    error(stmt->loc, msg, "Add the missing 'nilai' cases or a 'matravai' fallback");
                else
                    warn(stmt->loc, msg, "Add the missing 'nilai' cases or a 'matravai' fallback");
            }
        }
        else if (expectValue && resTy && resTy->kind != TypeKind::INMAI && !hasWildcardNoGuard)
        {
            error(stmt->loc, "'poruthu' expression returning '" + resTy->toString() + "' requires a 'matravai' fallback");
        }
        return resTy ? resTy : types::inmai();
    }

    void SemanticAnalyzer::checkMatch(const MatchStmt *stmt)
    {
        (void)checkMatchValue(stmt, nullptr);
    }

    void SemanticAnalyzer::checkClassConstructorCall(const CallExpr *call, const TypePtr &clsTy)
    {
        if (!clsTy->constructorTypes.empty())
        {
            size_t bestIdx = 0;
            if (clsTy->constructorTypes.size() > 1)
            {
                for (const auto &a : call->args)
                    checkExpr(a.get());
                int bestScore = -1;
                for (size_t idx = 0; idx < clsTy->constructorTypes.size(); ++idx)
                {
                    const TypePtr &fnTy = clsTy->constructorTypes[idx];
                    if (!fnTy || fnTy->kind != TypeKind::FUNCTION)
                        continue;
                    std::vector<const Expr *> mapped;
                    if (!mapCallArguments(call, fnTy, false, mapped))
                        continue;
                    bool ok = true;
                    size_t paramCount = fnTy->paramTypes.size();
                    int score = 0;
                    for (size_t j = 0; j < paramCount; ++j)
                    {
                        if (!mapped[j])
                        {
                            if (j < fnTy->defaultArgs.size() && fnTy->defaultArgs[j] != nullptr)
                                score += 1;
                            else
                            {
                                ok = false;
                                break;
                            }
                        }
                        else
                        {
                            TypePtr expected = fnTy->paramTypes[j];
                            TypePtr argTy = getExprType(mapped[j]);
                            bool litOk = (expected->isInteger() && dynamic_cast<const IntLitExpr *>(mapped[j])) ||
                                         (expected->isFloat() && dynamic_cast<const FloatLitExpr *>(mapped[j]));
                            if (expected->equals(*argTy))
                                score += 10;
                            else if (litOk || isAssignable(expected, argTy))
                                score += 5;
                            else
                            {
                                ok = false;
                                break;
                            }
                        }
                    }
                    if (ok && score > bestScore)
                    {
                        bestScore = score;
                        bestIdx = idx;
                    }
                }
            }
            resolvedCtorIndices_[call] = bestIdx;
            resolveCallArguments(call, clsTy->constructorTypes[bestIdx], true);
        }
        else
        {
            for (const auto &a : call->args)
                checkExpr(a.get());
        }
    }

    TypePtr SemanticAnalyzer::checkExpr(const Expr *expr)
    {
        if (!expr)
            return types::error();
        TypePtr result = types::error();

        if (auto *il = dynamic_cast<const IntLitExpr *>(expr))
        {
            result = (il->suffixType != TokenKind::END_OF_FILE)
                         ? types::fromTokenKind(il->suffixType)
                         : types::en64();
        }
        else if (auto *fl = dynamic_cast<const FloatLitExpr *>(expr))
        {
            result = (fl->suffixType != TokenKind::END_OF_FILE)
                         ? types::fromTokenKind(fl->suffixType)
                         : types::thasam64();
        }
        else if (dynamic_cast<const CharLitExpr *>(expr))
        {
            result = types::ezhuthu();
        }
        else if (dynamic_cast<const StringLitExpr *>(expr))
        {
            result = types::sorgal();
        }
        else if (auto *interp = dynamic_cast<const InterpStringExpr *>(expr))
        {
            for (const auto &inner : interp->exprs)
            {
                TypePtr itTy = checkExpr(inner.get());
                if (itTy->kind == TypeKind::INMAI)
                {
                    error(inner->loc, "Cannot interpolate 'inmai' (void) expression into string");
                }
            }
            result = types::sorgal();
        }
        else if (dynamic_cast<const BoolLitExpr *>(expr))
        {
            result = types::boolium();
        }
        else if (dynamic_cast<const NullLitExpr *>(expr))
        {
            result = types::nullType();
        }
        else if (auto *th = dynamic_cast<const ThisExpr *>(expr))
        {
            size_t depth = 0;
            const Symbol *sym = lookupSymbolWithDepth("suya", &depth);
            if (!sym)
            {
                error(th->loc, "'suya' (this) can only be used inside a 'vaguppu' method or 'uruvakku'");
            }
            else
            {
                recordCaptureIfNeeded("suya", sym->type, depth);
                result = sym->type;
            }
        }
        else if (auto *id = dynamic_cast<const IdentExpr *>(expr))
        {
            std::string resolved = resolveSymbolAlias(id->name);
            if (!id->typeArgs.empty() && genericEnums_.count(resolved))
            {
                result = instantiateGenericType(resolved, id->typeArgs, id->loc);
            }
            else
            {
                size_t depth = 0;
                const Symbol *sym = lookupSymbolWithDepth(id->name, &depth);
                if (!sym)
                {
                    error(id->loc, "Undeclared identifier '" + id->name + "'");
                }
                else
                {
                    checkSymbolVisibility(*sym, id->loc);
                    sym->isUsed = true;
                    if (resolved != id->name)
                    {
                        resolvedSymbolNames_[expr] = resolved;
                    }
                    if (!sym->isType)
                    {
                        recordCaptureIfNeeded(id->name, sym->type, depth);
                    }
                    result = sym->type;
                }
            }
        }
        else if (auto *un = dynamic_cast<const UnaryExpr *>(expr))
        {
            TypePtr opTy = checkExpr(un->operand.get());
            if ((opTy->kind == TypeKind::STRUCT || opTy->kind == TypeKind::CLASS) &&
                (un->op == TokenKind::MINUS || un->op == TokenKind::BANG))
            {
                const char *opName = (un->op == TokenKind::MINUS) ? "__neg" : "__not";
                if (opTy->methods.count(opName))
                {
                    const TypePtr &mFnTy = opTy->methods.at(opName).funcType;
                    if (mFnTy && mFnTy->paramTypes.empty())
                    {
                        resolvedSymbolNames_[expr] = opTy->name + "__" + opName;
                        result = mFnTy->returnType;
                        exprTypes_[expr] = result;
                        return result;
                    }
                }
            }
            if (un->op == TokenKind::BANG)
            {
                if (opTy->kind != TypeKind::BOOLIUM && opTy->kind != TypeKind::ERROR_TYPE)
                {
                    error(un->loc, "Operator '!' requires 'boolium', got '" + opTy->toString() + "'");
                }
                result = types::boolium();
            }
            else if (un->op == TokenKind::TILDE)
            {
                if (!opTy->isInteger() && opTy->kind != TypeKind::ERROR_TYPE)
                {
                    error(un->loc, "Bitwise '~' requires integer type, got '" + opTy->toString() + "'");
                }
                result = opTy;
            }
            else if (un->op == TokenKind::MINUS)
            {
                if (!opTy->isNumeric() && !opTy->isSimdVec() && opTy->kind != TypeKind::ERROR_TYPE)
                {
                    error(un->loc, "Unary '-' requires numeric type, got '" + opTy->toString() + "'");
                }
                result = opTy;
            }
            else if (un->op == TokenKind::AMP)
            {
                result = types::pointer(opTy);
            }
            else if (un->op == TokenKind::STAR)
            {
                if (opTy->kind == TypeKind::POINTER)
                {
                    result = opTy->elementType;
                }
                else if (opTy->kind != TypeKind::ERROR_TYPE)
                {
                    error(un->loc, "Cannot dereference non-pointer type '" + opTy->toString() + "'");
                }
            }
        }
        else if (auto *bin = dynamic_cast<const BinaryExpr *>(expr))
        {
            TypePtr l = checkExpr(bin->lhs.get());
            TypePtr r = checkExpr(bin->rhs.get());
            // Check user-defined operator overloading on kattamaippu / vaguppu
            if (l->kind == TypeKind::STRUCT || l->kind == TypeKind::CLASS)
            {
                const char *opName = nullptr;
                switch (bin->op)
                {
                case TokenKind::PLUS:
                    opName = "__add";
                    break;
                case TokenKind::MINUS:
                    opName = "__sub";
                    break;
                case TokenKind::STAR:
                    opName = "__mul";
                    break;
                case TokenKind::SLASH:
                    opName = "__div";
                    break;
                case TokenKind::PERCENT:
                    opName = "__mod";
                    break;
                case TokenKind::EQ_EQ:
                    opName = "__eq";
                    break;
                case TokenKind::BANG_EQ:
                    opName = "__ne";
                    break;
                case TokenKind::LT:
                    opName = "__lt";
                    break;
                case TokenKind::LT_EQ:
                    opName = "__le";
                    break;
                case TokenKind::GT:
                    opName = "__gt";
                    break;
                case TokenKind::GT_EQ:
                    opName = "__ge";
                    break;
                default:
                    break;
                }
                if (opName && l->methods.count(opName))
                {
                    const TypePtr &mFnTy = l->methods.at(opName).funcType;
                    if (mFnTy && mFnTy->paramTypes.size() == 1 && isAssignable(mFnTy->paramTypes[0], r))
                    {
                        resolvedSymbolNames_[expr] = l->name + "__" + opName;
                        result = mFnTy->returnType;
                        exprTypes_[expr] = result;
                        return result;
                    }
                }
            }
            if (bin->op == TokenKind::QUESTION_QUESTION)
            {
                if (l->kind == TypeKind::POINTER || l->kind == TypeKind::NULL_TYPE)
                {
                    if (l->kind == TypeKind::NULL_TYPE)
                    {
                        result = r;
                    }
                    else if (isAssignable(l, r) || isAssignable(r, l))
                    {
                        result = l;
                    }
                    else
                    {
                        error(bin->loc, "Incompatible types in null-coalesce '?\?': '" + l->toString() + "' and '" + r->toString() + "'");
                    }
                }
                else if (l->kind == TypeKind::ENUM && l->isTaggedUnion())
                {
                    std::string okName = l->enumPayloads.count("Ok")        ? "Ok"
                                         : l->enumPayloads.count("Ulladhu") ? "Ulladhu"
                                                                            : "";
                    if (okName.empty())
                    {
                        error(bin->loc, "Null-coalesce '?\?' on tagged enum requires an 'Ok' or 'Ulladhu' payload variant");
                    }
                    else
                    {
                        TypePtr okTy = l->enumPayloads.at(okName);
                        bool litOk = (okTy->isInteger() && dynamic_cast<const IntLitExpr *>(bin->rhs.get())) ||
                                     (okTy->isFloat() && dynamic_cast<const FloatLitExpr *>(bin->rhs.get()));
                        if (litOk)
                        {
                            exprTypes_[bin->rhs.get()] = okTy;
                        }
                        else if (!isAssignable(okTy, r))
                        {
                            error(bin->loc, "Null-coalesce '?\?' fallback expected '" + okTy->toString() + "', got '" + r->toString() + "'");
                        }
                        result = okTy;
                    }
                }
                else if (l->kind != TypeKind::ERROR_TYPE)
                {
                    error(bin->loc, "Null-coalesce '?\?' requires a pointer or 'Mudivu'/'Thervu' tagged union, got '" + l->toString() + "'");
                }
                exprTypes_[expr] = result;
                return result;
            }
            switch (bin->op)
            {
            case TokenKind::PLUS:
                if (l->kind == TypeKind::SORGAL && r->kind == TypeKind::SORGAL)
                {
                    result = types::sorgal();
                    break;
                }
                if (l->kind == TypeKind::POINTER &&
                    (r->isInteger() || r->kind == TypeKind::EZHUTHU || dynamic_cast<const IntLitExpr *>(bin->rhs.get())))
                {
                    if (dynamic_cast<const IntLitExpr *>(bin->rhs.get()))
                        exprTypes_[bin->rhs.get()] = types::en64();
                    result = l;
                    break;
                }
                if (r->kind == TypeKind::POINTER &&
                    (l->isInteger() || l->kind == TypeKind::EZHUTHU || dynamic_cast<const IntLitExpr *>(bin->lhs.get())))
                {
                    if (dynamic_cast<const IntLitExpr *>(bin->lhs.get()))
                        exprTypes_[bin->lhs.get()] = types::en64();
                    result = r;
                    break;
                }
                [[fallthrough]];
            case TokenKind::MINUS:
                if (bin->op == TokenKind::MINUS && l->kind == TypeKind::POINTER)
                {
                    if (l->equals(*r))
                    {
                        result = types::alavu();
                        break;
                    }
                    if (r->isInteger() || r->kind == TypeKind::EZHUTHU || dynamic_cast<const IntLitExpr *>(bin->rhs.get()))
                    {
                        if (dynamic_cast<const IntLitExpr *>(bin->rhs.get()))
                            exprTypes_[bin->rhs.get()] = types::en64();
                        result = l;
                        break;
                    }
                }
                [[fallthrough]];
            case TokenKind::STAR:
            case TokenKind::SLASH:
            case TokenKind::PERCENT:
                if (l->isInteger() && dynamic_cast<const IntLitExpr *>(bin->rhs.get()))
                {
                    exprTypes_[bin->rhs.get()] = l;
                    r = l;
                }
                else if (r->isInteger() && dynamic_cast<const IntLitExpr *>(bin->lhs.get()))
                {
                    exprTypes_[bin->lhs.get()] = r;
                    l = r;
                }
                else if (l->isFloat() && dynamic_cast<const FloatLitExpr *>(bin->rhs.get()))
                {
                    exprTypes_[bin->rhs.get()] = l;
                    r = l;
                }
                else if (r->isFloat() && dynamic_cast<const FloatLitExpr *>(bin->lhs.get()))
                {
                    exprTypes_[bin->lhs.get()] = r;
                    l = r;
                }
                if (!l->equals(*r))
                {
                    error(bin->loc, "Binary arithmetic operands must have matching types: '" +
                                        l->toString() + "' vs '" + r->toString() + "'");
                }
                if ((bin->op == TokenKind::SLASH || bin->op == TokenKind::PERCENT) && l->isInteger())
                {
                    int64_t dv = 0;
                    if (evalConstInt(bin->rhs.get(), dv) && dv == 0)
                    {
                        warn(bin->loc, "Division or modulo by constant zero");
                    }
                }
                result = l;
                break;
            case TokenKind::PIPE:
            case TokenKind::CARET:
            case TokenKind::AMP:
            case TokenKind::SHL:
            case TokenKind::SHR:
                if (l->isInteger() && dynamic_cast<const IntLitExpr *>(bin->rhs.get()))
                {
                    exprTypes_[bin->rhs.get()] = l;
                    r = l;
                }
                else if (r->isInteger() && dynamic_cast<const IntLitExpr *>(bin->lhs.get()))
                {
                    exprTypes_[bin->lhs.get()] = r;
                    l = r;
                }
                if (!l->isInteger() || !l->equals(*r))
                {
                    error(bin->loc, "Bitwise/shift operators require matching integer types");
                }
                result = l;
                break;
            case TokenKind::EQ_EQ:
            case TokenKind::BANG_EQ:
            case TokenKind::LT:
            case TokenKind::LT_EQ:
            case TokenKind::GT:
            case TokenKind::GT_EQ:
                if (l->isInteger() && dynamic_cast<const IntLitExpr *>(bin->rhs.get()))
                {
                    exprTypes_[bin->rhs.get()] = l;
                    r = l;
                }
                else if (r->isInteger() && dynamic_cast<const IntLitExpr *>(bin->lhs.get()))
                {
                    exprTypes_[bin->lhs.get()] = r;
                    l = r;
                }
                else if (l->isFloat() && dynamic_cast<const FloatLitExpr *>(bin->rhs.get()))
                {
                    exprTypes_[bin->rhs.get()] = l;
                    r = l;
                }
                else if (r->isFloat() && dynamic_cast<const FloatLitExpr *>(bin->lhs.get()))
                {
                    exprTypes_[bin->lhs.get()] = r;
                    l = r;
                }
                if (!isAssignable(l, r) && !isAssignable(r, l))
                {
                    error(bin->loc, "Cannot compare '" + l->toString() + "' and '" + r->toString() + "'");
                }
                result = types::boolium();
                break;
            case TokenKind::AMP_AMP:
            case TokenKind::PIPE_PIPE:
                if (l->kind != TypeKind::BOOLIUM || r->kind != TypeKind::BOOLIUM)
                {
                    if (l->kind != TypeKind::ERROR_TYPE && r->kind != TypeKind::ERROR_TYPE)
                    {
                        error(bin->loc, "Logical operators require 'boolium' operands");
                    }
                }
                result = types::boolium();
                break;
            default:
                break;
            }
        }
        else if (auto *cast = dynamic_cast<const CastExpr *>(expr))
        {
            checkExpr(cast->expr.get());
            result = resolveTypeNode(cast->targetType.get());
        }
        else if (auto *mem = dynamic_cast<const MemberExpr *>(expr))
        {
            TypePtr objTy = checkExpr(mem->object.get());
            TypePtr baseTy = (objTy->kind == TypeKind::POINTER) ? objTy->elementType : objTy;
            if (baseTy->kind == TypeKind::ENUM)
            {
                if (baseTy->enumVariants.count(mem->member))
                {
                    auto pIt = baseTy->enumPayloads.find(mem->member);
                    if (pIt != baseTy->enumPayloads.end())
                    {
                        // Tagged union constructor function: (Payload) -> Enum
                        auto ctorFn = std::make_shared<Type>();
                        ctorFn->kind = TypeKind::FUNCTION;
                        ctorFn->paramTypes.push_back(pIt->second);
                        ctorFn->returnType = baseTy;
                        result = ctorFn;
                    }
                    else
                    {
                        result = baseTy;
                    }
                }
                else
                {
                    error(mem->loc, "Enum '" + baseTy->name + "' has no variant '" + mem->member + "'");
                }
            }
            else if (baseTy->kind == TypeKind::STRUCT || baseTy->kind == TypeKind::CLASS)
            {
                auto fIt = baseTy->fieldIndex.find(mem->member);
                if (fIt != baseTy->fieldIndex.end())
                {
                    const auto &f = baseTy->fields[fIt->second];
                    if (!f.isPublic && (!currentClass_ || currentClass_->name != baseTy->name))
                    {
                        error(mem->loc, "Field '" + mem->member + "' of '" + baseTy->name + "' is 'thani' (private)");
                    }
                    result = f.type;
                }
                else if ((baseTy->kind == TypeKind::CLASS || baseTy->kind == TypeKind::STRUCT) &&
                         baseTy->methods.count(mem->member))
                {
                    const auto &m = baseTy->methods.at(mem->member);
                    if (!m.isPublic && (!currentClass_ || currentClass_->name != baseTy->name))
                    {
                        error(mem->loc, "Method '" + mem->member + "' of '" + baseTy->name + "' is 'thani' (private)");
                    }
                    result = m.funcType;
                }
                else
                {
                    error(mem->loc, "'" + baseTy->name + "' has no member '" + mem->member + "'");
                }
            }
            else if (baseTy->kind == TypeKind::INTERFACE)
            {
                auto mIt = baseTy->methods.find(mem->member);
                if (mIt != baseTy->methods.end())
                {
                    result = mIt->second.funcType;
                }
                else
                {
                    error(mem->loc, "'oppu " + baseTy->name + "' has no method '" + mem->member + "'");
                }
            }
            else if (baseTy->kind == TypeKind::TUPLE)
            {
                bool allDigits = !mem->member.empty() &&
                                 std::all_of(mem->member.begin(), mem->member.end(),
                                             [](unsigned char ch) { return std::isdigit(ch) != 0; });
                size_t idx = static_cast<size_t>(-1);
                if (allDigits && mem->member.size() <= 19)
                {
                    try { idx = std::stoull(mem->member); } catch (...) { idx = static_cast<size_t>(-1); }
                }
                if (allDigits && idx < baseTy->tupleElements.size())
                {
                    result = baseTy->tupleElements[idx];
                }
                else
                {
                    error(mem->loc, "Tuple '" + baseTy->toString() + "' has no element '." + mem->member + "'");
                }
            }
            else if (baseTy->kind == TypeKind::SORGAL || baseTy->kind == TypeKind::SLICE ||
                     baseTy->kind == TypeKind::ARRAY)
            {
                if (mem->member == "alavu")
                {
                    result = types::ualavu();
                }
                else
                {
                    error(mem->loc, "'" + baseTy->toString() + "' has no member '" + mem->member + "' (available: 'alavu')");
                }
            }
            else if (baseTy->isSimdVec())
            {
                if (mem->member == "x" || mem->member == "y" || mem->member == "z" || mem->member == "w")
                {
                    result = baseTy->simdElementType();
                }
                else
                {
                    error(mem->loc, "'" + baseTy->toString() + "' has no lane '" + mem->member + "' (use x, y, z, w)");
                }
            }
            else if (baseTy->kind == TypeKind::MODULE)
            {
                auto modIt = moduleMembers_.find(baseTy.get());
                if (modIt != moduleMembers_.end())
                {
                    auto memIt = modIt->second.find(mem->member);
                    if (memIt != modIt->second.end())
                    {
                        checkSymbolVisibility(memIt->second.sym, mem->loc);
                        resolvedSymbolNames_[expr] = memIt->second.actualName;
                        result = memIt->second.sym.type;
                    }
                    else
                    {
                        error(mem->loc, "Module '" + baseTy->name + "' did not export symbol '" + mem->member + "'");
                    }
                }
                else
                {
                    auto mIt = baseTy->methods.find(mem->member);
                    if (mIt != baseTy->methods.end())
                    {
                        resolvedSymbolNames_[expr] = mIt->first;
                        result = mIt->second.funcType;
                    }
                    else
                    {
                        error(mem->loc, "Module '" + baseTy->name + "' did not import symbol '" + mem->member + "'");
                    }
                }
            }
            else if (baseTy->kind != TypeKind::ERROR_TYPE)
            {
                error(mem->loc, "Member access '.' on non-composite type '" + objTy->toString() + "'");
            }
        }
        else if (auto *call = dynamic_cast<const CallExpr *>(expr))
        {
            // Constructor call or generic call: ClassName[<T>](args...) or func<T>(args...)
            if (auto *id = dynamic_cast<const IdentExpr *>(call->callee.get()))
            {
                std::string realName = resolveSymbolAlias(id->name);
                if (!id->typeArgs.empty())
                {
                    if (genericClasses_.count(realName))
                    {
                        TypePtr clsTy = instantiateGenericType(realName, id->typeArgs, id->loc);
                        checkClassConstructorCall(call, clsTy);
                        resolvedGenericNames_[expr] = clsTy->name;
                        result = clsTy;
                        exprTypes_[expr] = result;
                        return result;
                    }
                    if (genericFuncs_.count(realName))
                    {
                        std::string mangled;
                        TypePtr fnTy = instantiateGenericFunc(realName, id->typeArgs, id->loc, &mangled);
                        resolvedGenericNames_[expr] = mangled;
                        resolveCallArguments(call, fnTy);
                        result = fnTy->returnType;
                        exprTypes_[expr] = result;
                        return result;
                    }
                }
                else if (genericFuncs_.count(realName))
                {
                    const FuncDecl *tmpl = genericFuncs_.at(realName);
                    std::vector<TypePtr> resolvedArgs;
                    if (!inferGenericCallTypeArgs(tmpl, "seyal " + realName, call, id->loc, resolvedArgs))
                        return types::error();
                    std::string mangled;
                    TypePtr fnTy = instantiateGenericFuncFromTypes(realName, resolvedArgs, id->loc, &mangled);
                    resolvedGenericNames_[expr] = mangled;
                    resolveCallArguments(call, fnTy);
                    result = fnTy->returnType;
                    exprTypes_[expr] = result;
                    return result;
                }
                const Symbol *sym = lookupSymbol(id->name);
                if (sym)
                {
                    checkSymbolVisibility(*sym, id->loc);
                    if (realName != id->name)
                        resolvedSymbolNames_[expr] = realName;
                }
                std::string printTarget = realName;
                if ((printTarget == "achidu" || printTarget == "achiduVari") && id->typeArgs.empty() &&
                    (!sym || (!sym->isType && sym->type && sym->type->kind == TypeKind::FUNCTION)))
                {
                    checkBuiltinPrintCall(call, printTarget);
                    result = types::inmai();
                    exprTypes_[expr] = result;
                    return result;
                }
                if (sym && sym->isType && sym->type->kind == TypeKind::CLASS)
                {
                    TypePtr clsTy = sym->type;
                    checkClassConstructorCall(call, clsTy);
                    result = clsTy;
                    exprTypes_[expr] = result;
                    return result;
                }
            }
            if (auto *mem = dynamic_cast<const MemberExpr *>(call->callee.get()))
            {
                TypePtr preObjTy = checkExpr(mem->object.get());
                TypePtr preBaseTy = (preObjTy->kind == TypeKind::POINTER) ? preObjTy->elementType : preObjTy;
                if (preObjTy->kind == TypeKind::MODULE)
                {
                    auto modIt = moduleMembers_.find(preObjTy.get());
                    if (modIt != moduleMembers_.end())
                    {
                        auto memIt = modIt->second.find(mem->member);
                        if (memIt != modIt->second.end() && genericFuncs_.count(memIt->second.actualName))
                        {
                            checkSymbolVisibility(memIt->second.sym, mem->loc);
                            const std::string &realFn = memIt->second.actualName;
                            const FuncDecl *tmpl = genericFuncs_.at(realFn);
                            std::vector<TypePtr> resolvedArgs;
                            if (!mem->typeArgs.empty())
                            {
                                for (const auto &ta : mem->typeArgs)
                                    resolvedArgs.push_back(resolveTypeNode(ta.get()));
                            }
                            else if (!inferGenericCallTypeArgs(tmpl, "seyal " + realFn, call, mem->loc, resolvedArgs))
                            {
                                return types::error();
                            }
                            std::string mangled;
                            TypePtr fnTy = instantiateGenericFuncFromTypes(realFn, resolvedArgs, mem->loc, &mangled);
                            resolvedGenericNames_[expr] = mangled;
                            exprTypes_[call->callee.get()] = fnTy;
                            resolveCallArguments(call, fnTy);
                            result = fnTy->returnType;
                            exprTypes_[expr] = result;
                            return result;
                        }
                    }
                }
                if (preBaseTy && (preBaseTy->kind == TypeKind::STRUCT || preBaseTy->kind == TypeKind::CLASS))
                {
                    auto gmIt = genericMethods_.find(preBaseTy->name + "::" + mem->member);
                    if (gmIt != genericMethods_.end())
                    {
                        if (!gmIt->second.isPublic && (!currentClass_ || currentClass_->name != preBaseTy->name))
                        {
                            error(mem->loc, "Method '" + mem->member + "' of '" + preBaseTy->name + "' is 'thani' (private)");
                        }
                        std::vector<TypePtr> resolvedArgs;
                        if (!mem->typeArgs.empty())
                        {
                            for (const auto &ta : mem->typeArgs)
                                resolvedArgs.push_back(resolveTypeNode(ta.get()));
                        }
                        else if (!inferGenericCallTypeArgs(gmIt->second.decl,
                                                           preBaseTy->name + "." + mem->member,
                                                           call, mem->loc, resolvedArgs))
                        {
                            return types::error();
                        }
                        std::string mangledMethod;
                        TypePtr fnTy = instantiateGenericMethodFromTypes(preBaseTy->name, mem->member,
                                                                         resolvedArgs, mem->loc, &mangledMethod);
                        resolvedGenericNames_[expr] = preBaseTy->name + "__" + mangledMethod;
                        exprTypes_[call->callee.get()] = fnTy;
                        resolveCallArguments(call, fnTy);
                        result = fnTy->returnType;
                        exprTypes_[expr] = result;
                        return result;
                    }
                }
            }
            TypePtr calleeTy = checkExpr(call->callee.get());
            if (auto *mem = dynamic_cast<const MemberExpr *>(call->callee.get()))
            {
                TypePtr objTy = getExprType(mem->object.get());
                if (objTy && objTy->kind == TypeKind::MODULE &&
                    (mem->member == "achidu" || mem->member == "achiduVari") &&
                    calleeTy && calleeTy->kind == TypeKind::FUNCTION)
                {
                    checkBuiltinPrintCall(call, mem->member);
                    result = types::inmai();
                    exprTypes_[expr] = result;
                    return result;
                }
                if (objTy && objTy->kind == TypeKind::MODULE && calleeTy && calleeTy->kind == TypeKind::CLASS)
                {
                    checkClassConstructorCall(call, calleeTy);
                    std::string resolved = getResolvedSymbolName(call->callee.get());
                    if (!resolved.empty())
                        resolvedSymbolNames_[expr] = resolved;
                    result = calleeTy;
                    exprTypes_[expr] = result;
                    return result;
                }
            }
            if (calleeTy->kind == TypeKind::FUNCTION)
            {
                resolveCallArguments(call, calleeTy);
                std::string resolved = getResolvedSymbolName(call->callee.get());
                if (!resolved.empty())
                    resolvedSymbolNames_[expr] = resolved;
                result = calleeTy->returnType;
            }
            else if (calleeTy->kind != TypeKind::ERROR_TYPE)
            {
                error(call->loc, "Expression of type '" + calleeTy->toString() + "' is not callable");
            }
        }
        else if (auto *idx = dynamic_cast<const IndexExpr *>(expr))
        {
            TypePtr arrTy = checkExpr(idx->array.get());
            TypePtr idxTy = checkExpr(idx->index.get());
            if (!idxTy->isInteger() && idxTy->kind != TypeKind::ERROR_TYPE)
            {
                error(idx->index->loc, "Array index must be an integer type");
            }
            if (arrTy->kind == TypeKind::ARRAY && arrTy->arraySize > 0)
            {
                int64_t constIdx = 0;
                if (evalConstInt(idx->index.get(), constIdx) &&
                    (constIdx < 0 || static_cast<uint64_t>(constIdx) >= arrTy->arraySize))
                {
                    error(idx->index->loc, "Array index " + std::to_string(constIdx) +
                                               " out of bounds for '" + arrTy->toString() + "'");
                }
            }
            if (arrTy->kind == TypeKind::ARRAY || arrTy->kind == TypeKind::POINTER ||
                arrTy->kind == TypeKind::SLICE)
            {
                result = arrTy->elementType;
            }
            else if (arrTy->isSimdVec())
            {
                result = arrTy->simdElementType();
            }
            else if (arrTy->kind == TypeKind::SORGAL)
            {
                result = types::ezhuthu();
            }
            else
            {
                TypePtr baseTy = (arrTy->kind == TypeKind::POINTER && arrTy->elementType) ? arrTy->elementType : arrTy;
                if (baseTy && (baseTy->kind == TypeKind::CLASS || baseTy->kind == TypeKind::STRUCT))
                {
                    if (baseTy->methods.count("__get"))
                    {
                        const TypePtr &mFnTy = baseTy->methods.at("__get").funcType;
                        if (mFnTy && mFnTy->paramTypes.size() == 1 && isAssignable(mFnTy->paramTypes[0], idxTy))
                        {
                            resolvedSymbolNames_[expr] = baseTy->name + "____get";
                            result = mFnTy->returnType;
                            exprTypes_[expr] = result;
                            return result;
                        }
                    }
                    if (baseTy->methods.count("__set"))
                    {
                        const TypePtr &sFnTy = baseTy->methods.at("__set").funcType;
                        if (sFnTy && sFnTy->paramTypes.size() == 2)
                        {
                            result = sFnTy->paramTypes[1];
                            exprTypes_[expr] = result;
                            return result;
                        }
                    }
                }
                if (arrTy->kind != TypeKind::ERROR_TYPE)
                {
                    error(idx->loc, "Cannot index into non-array type '" + arrTy->toString() + "'");
                }
            }
        }
        else if (auto *se = dynamic_cast<const SliceExpr *>(expr))
        {
            TypePtr tTy = checkExpr(se->target.get());
            if (se->start)
                checkExpr(se->start.get());
            if (se->end)
                checkExpr(se->end.get());
            if (tTy->kind == TypeKind::ARRAY || tTy->kind == TypeKind::SLICE ||
                tTy->kind == TypeKind::POINTER)
            {
                result = types::slice(tTy->elementType);
            }
            else if (tTy->kind == TypeKind::SORGAL)
            {
                result = types::sorgal();
            }
            else if (tTy->kind != TypeKind::ERROR_TYPE)
            {
                error(se->loc, "Cannot slice value of type '" + tTy->toString() + "'");
            }
        }
        else if (auto *sl = dynamic_cast<const StructLitExpr *>(expr))
        {
            std::string realTypeName = sl->typeName;
            if (!sl->qualifier.empty())
            {
                const ModuleMember *mem = lookupModuleMember(sl->qualifier, sl->typeName, sl->loc);
                if (!mem)
                {
                    exprTypes_[expr] = types::error();
                    return types::error();
                }
                checkSymbolVisibility(mem->sym, sl->loc);
                realTypeName = mem->actualName;
            }
            else
            {
                const Symbol *sym = lookupSymbol(sl->typeName);
                if (sym)
                    checkSymbolVisibility(*sym, sl->loc);
                realTypeName = resolveSymbolAlias(realTypeName);
            }
            TypePtr stTy;
            if (!sl->typeArgs.empty())
            {
                if (auto gaIt = genericTypeAliases_.find(realTypeName); gaIt != genericTypeAliases_.end())
                {
                    const TypeAliasDecl *tmpl = gaIt->second;
                    if (sl->typeArgs.size() == tmpl->typeParams.size())
                    {
                        std::unordered_map<std::string, const TypeNode *> sub;
                        for (size_t i = 0; i < tmpl->typeParams.size(); ++i)
                            sub[tmpl->typeParams[i]] = sl->typeArgs[i].get();
                        auto expanded = ASTCloner(sub).cloneType(tmpl->targetType.get());
                        bool prevTransient = inTransientTypeClone_;
                        inTransientTypeClone_ = true;
                        stTy = resolveTypeNode(expanded.get());
                        inTransientTypeClone_ = prevTransient;
                    }
                }
                if (!stTy)
                    stTy = instantiateGenericType(realTypeName, sl->typeArgs, sl->loc);
            }
            else
            {
                stTy = lookupType(realTypeName);
            }
            if (!sl->typeArgs.empty() && stTy && stTy->kind == TypeKind::STRUCT)
            {
                resolvedGenericNames_[expr] = stTy->name;
            }
            else if (stTy)
            {
                resolvedSymbolNames_[expr] = stTy->name;
            }
            if (!stTy || (stTy->kind != TypeKind::STRUCT && stTy->kind != TypeKind::CLASS))
            {
                error(sl->loc, "'" + (sl->qualifier.empty() ? sl->typeName : (sl->qualifier + "." + sl->typeName)) +
                                   "' is not a 'kattamaippu' or 'vaguppu'");
            }
            else
            {
                for (const auto &fi : sl->fields)
                {
                    auto it = stTy->fieldIndex.find(fi.name);
                    if (it == stTy->fieldIndex.end())
                    {
                        checkExpr(fi.value.get());
                        error(fi.loc, "Unknown field '" + fi.name + "' in '" + sl->typeName + "'");
                    }
                    else
                    {
                        const TypePtr &fieldTy = stTy->fields[it->second].type;
                        TypePtr vTy = (fieldTy && fieldTy->kind == TypeKind::FUNCTION)
                                          ? checkExprWithExpected(fi.value.get(), fieldTy)
                                          : checkExpr(fi.value.get());
                        if (!tryNarrowLiteralExpr(fieldTy, fi.value.get()) && !isAssignable(fieldTy, vTy))
                        {
                            error(fi.loc, "Field '" + fi.name + "' expected '" +
                                              fieldTy->toString() + "', got '" +
                                              vTy->toString() + "'");
                        }
                    }
                }
                result = stTy;
            }
        }
        else if (auto *al = dynamic_cast<const ArrayLitExpr *>(expr))
        {
            if (al->repeatCount)
            {
                if (al->elements.empty())
                {
                    error(al->loc, "Array repeat literal requires an element value");
                }
                else
                {
                    TypePtr elemTy = checkExpr(al->elements[0].get());
                    (void)checkExpr(al->repeatCount.get());
                    int64_t rCount = 0;
                    if (!evalConstInt(al->repeatCount.get(), rCount) || rCount < 0)
                    {
                        error(al->repeatCount->loc, "Array repeat count '[val; N]' must be a non-negative compile-time integer constant");
                    }
                    else
                    {
                        result = types::array(elemTy, static_cast<uint64_t>(rCount));
                    }
                }
            }
            else if (al->elements.empty())
            {
                error(al->loc, "Empty array literal '[]' cannot infer element type");
            }
            else
            {
                TypePtr elemTy = checkExpr(al->elements[0].get());
                for (size_t i = 1; i < al->elements.size(); ++i)
                {
                    TypePtr et = checkExpr(al->elements[i].get());
                    bool litOk = (elemTy->isInteger() && dynamic_cast<const IntLitExpr *>(al->elements[i].get()) &&
                                  static_cast<const IntLitExpr *>(al->elements[i].get())->suffixType == TokenKind::END_OF_FILE) ||
                                 (elemTy->isFloat() && dynamic_cast<const FloatLitExpr *>(al->elements[i].get()) &&
                                  static_cast<const FloatLitExpr *>(al->elements[i].get())->suffixType == TokenKind::END_OF_FILE);
                    if (litOk)
                    {
                        exprTypes_[al->elements[i].get()] = elemTy;
                    }
                    else if (!isAssignable(elemTy, et))
                    {
                        // Check if elemTy and et share a common oppu interface
                        TypePtr commonIface;
                        if (elemTy->kind == TypeKind::CLASS && et->kind == TypeKind::CLASS)
                        {
                            for (const auto &ifaceName : elemTy->interfaces)
                            {
                                if (std::find(et->interfaces.begin(), et->interfaces.end(), ifaceName) !=
                                    et->interfaces.end())
                                {
                                    commonIface = lookupType(ifaceName);
                                    break;
                                }
                            }
                        }
                        if (commonIface)
                        {
                            elemTy = commonIface;
                        }
                        else
                        {
                            error(al->elements[i]->loc, "Array literal element type mismatch: expected '" +
                                                            elemTy->toString() + "', got '" + et->toString() + "'");
                        }
                    }
                }
                result = types::array(elemTy, al->elements.size());
            }
        }
        else if (auto *tl = dynamic_cast<const TupleLitExpr *>(expr))
        {
            std::vector<TypePtr> elemTypes;
            elemTypes.reserve(tl->elements.size());
            for (const auto &el : tl->elements)
            {
                elemTypes.push_back(checkExpr(el.get()));
            }
            result = types::tuple(std::move(elemTypes));
        }
        else if (auto *sz = dynamic_cast<const SizeOfExpr *>(expr))
        {
            resolveTypeNode(sz->targetType.get());
            result = types::ualavu();
        }
        else if (auto *mc = dynamic_cast<const MacroCallExpr *>(expr))
        {
            if (mc->name == "c_sorgal")
            {
                if (mc->args.size() != 1)
                {
                    error(mc->loc, "'c_sorgal!' expects 1 argument (a 'sorgal' or '*ezhuthu')");
                }
                else
                {
                    TypePtr argTy = checkExpr(mc->args[0].get());
                    if (argTy->kind != TypeKind::SORGAL &&
                        !(argTy->kind == TypeKind::POINTER && argTy->elementType &&
                          argTy->elementType->kind == TypeKind::EZHUTHU) &&
                        argTy->kind != TypeKind::ERROR_TYPE)
                    {
                        error(mc->args[0]->loc, "'c_sorgal!' expects 'sorgal', got '" + argTy->toString() + "'");
                    }
                }
                result = types::pointer(types::ezhuthu());
            }
            else if (mc->name == "sorgal")
            {
                if (mc->args.size() != 1)
                {
                    error(mc->loc, "'sorgal!' expects 1 argument (a '*ezhuthu' C-string)");
                }
                else
                {
                    TypePtr argTy = checkExpr(mc->args[0].get());
                    if (argTy->kind != TypeKind::SORGAL &&
                        !(argTy->kind == TypeKind::POINTER && argTy->elementType &&
                          argTy->elementType->kind == TypeKind::EZHUTHU) &&
                        argTy->kind != TypeKind::ERROR_TYPE)
                    {
                        error(mc->args[0]->loc, "'sorgal!' expects '*ezhuthu', got '" + argTy->toString() + "'");
                    }
                }
                result = types::sorgal();
            }
            else if (mc->name == "urudhi")
            {
                if (mc->args.size() != 1)
                {
                    error(mc->loc, "'urudhi!' expects 1 'boolium' argument");
                }
                else
                {
                    TypePtr argTy = checkExpr(mc->args[0].get());
                    if (argTy->kind != TypeKind::BOOLIUM && argTy->kind != TypeKind::ERROR_TYPE)
                    {
                        error(mc->args[0]->loc, "'urudhi!' condition must be 'boolium', got '" + argTy->toString() + "'");
                    }
                }
                result = types::inmai();
            }
            else if (mc->name == "bit_ctpop" || mc->name == "bit_clz" ||
                     mc->name == "bit_ctz" || mc->name == "bit_bswap32" ||
                     mc->name == "bit_bswap64")
            {
                bool is32 = (mc->name == "bit_bswap32");
                if (mc->args.size() != 1)
                {
                    error(mc->loc, "'" + mc->name + "!' expects 1 integer argument");
                }
                else
                {
                    TypePtr argTy = checkExpr(mc->args[0].get());
                    if (!argTy->isInteger() && argTy->kind != TypeKind::ERROR_TYPE)
                    {
                        error(mc->args[0]->loc, "'" + mc->name + "!' expects integer, got '" + argTy->toString() + "'");
                    }
                }
                result = is32 ? types::en32() : types::en64();
            }
            else if (mc->name == "atomic_load" || mc->name == "atomic_store" ||
                     mc->name == "atomic_add" || mc->name == "atomic_cas")
            {
                size_t expectedArgs = (mc->name == "atomic_load")  ? 1
                                      : (mc->name == "atomic_cas") ? 3
                                                                   : 2;
                if (mc->args.size() != expectedArgs)
                {
                    error(mc->loc, "'" + mc->name + "!' expects " + std::to_string(expectedArgs) + " arguments");
                }
                else
                {
                    TypePtr ptrArg = checkExpr(mc->args[0].get());
                    if (ptrArg->kind != TypeKind::POINTER && ptrArg->kind != TypeKind::ERROR_TYPE)
                    {
                        error(mc->args[0]->loc, "'" + mc->name + "!' first argument must be '*en64'");
                    }
                    for (size_t i = 1; i < expectedArgs; ++i)
                    {
                        TypePtr vt = checkExpr(mc->args[i].get());
                        if (!vt->isInteger() && vt->kind != TypeKind::ERROR_TYPE)
                        {
                            error(mc->args[i]->loc, "'" + mc->name + "!' value argument must be integer");
                        }
                    }
                }
                result = (mc->name == "atomic_store") ? types::inmai()
                         : (mc->name == "atomic_cas") ? types::boolium()
                                                      : types::en64();
            }
            else if (mc->name == "v4f32" || mc->name == "v4f64" || mc->name == "v4i32")
            {
                TypePtr vecTy = (mc->name == "v4f32")   ? types::v4f32()
                                : (mc->name == "v4f64") ? types::v4f64()
                                                        : types::v4i32();
                TypePtr elemTy = vecTy->simdElementType();
                if (mc->args.size() != 1 && mc->args.size() != 4)
                {
                    error(mc->loc, "'" + mc->name + "!' expects 1 splat value or 4 lane values");
                }
                else
                {
                    for (const auto &a : mc->args)
                    {
                        TypePtr at = checkExpr(a.get());
                        bool litOk = (elemTy->isInteger() && dynamic_cast<const IntLitExpr *>(a.get())) ||
                                     (elemTy->isFloat() && (dynamic_cast<const FloatLitExpr *>(a.get()) ||
                                                            dynamic_cast<const IntLitExpr *>(a.get())));
                        if (litOk)
                        {
                            exprTypes_[a.get()] = elemTy;
                        }
                        else if (!at->isNumeric() && at->kind != TypeKind::ERROR_TYPE)
                        {
                            error(a->loc, "'" + mc->name + "!' lane must be numeric, got '" + at->toString() + "'");
                        }
                    }
                }
                result = vecTy;
            }
            else if (mc->name == "simd_dot4")
            {
                if (mc->args.size() != 2)
                {
                    error(mc->loc, "'simd_dot4!' expects 2 SIMD vector arguments");
                }
                else
                {
                    TypePtr a = checkExpr(mc->args[0].get());
                    TypePtr b = checkExpr(mc->args[1].get());
                    if (!a->isSimdVec() || !a->equals(*b))
                    {
                        error(mc->loc, "'simd_dot4!' requires matching SIMD vector types");
                    }
                    else
                    {
                        result = a->simdElementType();
                    }
                }
            }
            else if (mc->name == "simd_hadd")
            {
                if (mc->args.size() != 1)
                {
                    error(mc->loc, "'simd_hadd!' expects 1 SIMD vector argument");
                }
                else
                {
                    TypePtr a = checkExpr(mc->args[0].get());
                    if (!a->isSimdVec())
                    {
                        error(mc->loc, "'simd_hadd!' requires a SIMD vector type");
                    }
                    else
                    {
                        result = a->simdElementType();
                    }
                }
            }
            else if (mc->name == "asm" || mc->name == "asm_intel")
            {
                if (mc->args.empty())
                {
                    error(mc->loc, "'" + mc->name + "!' expects at least a template string literal: " +
                                       mc->name + "!(template [, constraints [, operands...]])");
                }
                else
                {
                    checkExpr(mc->args[0].get());
                    if (!dynamic_cast<const StringLitExpr *>(mc->args[0].get()))
                    {
                        error(mc->args[0]->loc, "'" + mc->name + "!' template must be a string literal");
                    }
                    if (mc->args.size() >= 2)
                    {
                        checkExpr(mc->args[1].get());
                        if (!dynamic_cast<const StringLitExpr *>(mc->args[1].get()))
                        {
                            error(mc->args[1]->loc, "'" + mc->name + "!' constraints must be a string literal");
                        }
                    }
                    for (size_t i = 2; i < mc->args.size(); ++i)
                    {
                        TypePtr opTy = checkExpr(mc->args[i].get());
                        if (dynamic_cast<const IntLitExpr *>(mc->args[i].get()))
                        {
                            exprTypes_[mc->args[i].get()] = types::en64();
                        }
                        else if (!opTy->isNumeric() && opTy->kind != TypeKind::BOOLIUM &&
                                 opTy->kind != TypeKind::POINTER && opTy->kind != TypeKind::ERROR_TYPE)
                        {
                            error(mc->args[i]->loc, "'" + mc->name + "!' operand must be numeric, boolium, or pointer");
                        }
                    }
                }
                result = types::en64();
            }
            else if (mc->name == "syscall")
            {
                if (mc->args.empty() || mc->args.size() > 7)
                {
                    error(mc->loc, "'syscall!' expects 1 to 7 arguments (nr [, arg0..arg5])");
                }
                else
                {
                    for (size_t i = 0; i < mc->args.size(); ++i)
                    {
                        TypePtr at = checkExpr(mc->args[i].get());
                        if (dynamic_cast<const IntLitExpr *>(mc->args[i].get()))
                        {
                            exprTypes_[mc->args[i].get()] = types::en64();
                        }
                        else if (i == 0 && !at->isInteger() && at->kind != TypeKind::ERROR_TYPE)
                        {
                            error(mc->args[0]->loc, "'syscall!' number must be integer");
                        }
                        else if (i > 0 && !at->isInteger() && at->kind != TypeKind::EZHUTHU &&
                                 at->kind != TypeKind::BOOLIUM && at->kind != TypeKind::POINTER &&
                                 at->kind != TypeKind::NULL_TYPE && at->kind != TypeKind::ERROR_TYPE)
                        {
                            error(mc->args[i]->loc, "'syscall!' argument must be integer, boolium, or pointer");
                        }
                    }
                }
                result = types::en64();
            }
            else if (mc->name == "volatile_load")
            {
                if (mc->args.size() != 1)
                {
                    error(mc->loc, "'volatile_load!' expects 1 pointer argument");
                }
                else
                {
                    TypePtr ptrArg = checkExpr(mc->args[0].get());
                    if (ptrArg->kind != TypeKind::POINTER || !ptrArg->elementType ||
                        ptrArg->elementType->kind == TypeKind::INMAI)
                    {
                        if (ptrArg->kind != TypeKind::ERROR_TYPE)
                            error(mc->args[0]->loc, "'volatile_load!' requires a non-void pointer '*T'");
                    }
                    else
                    {
                        result = ptrArg->elementType;
                    }
                }
            }
            else if (mc->name == "volatile_store")
            {
                if (mc->args.size() != 2)
                {
                    error(mc->loc, "'volatile_store!' expects 2 arguments (ptr, val)");
                }
                else
                {
                    TypePtr ptrArg = checkExpr(mc->args[0].get());
                    TypePtr valArg = checkExpr(mc->args[1].get());
                    if (ptrArg->kind != TypeKind::POINTER || !ptrArg->elementType ||
                        ptrArg->elementType->kind == TypeKind::INMAI)
                    {
                        if (ptrArg->kind != TypeKind::ERROR_TYPE)
                            error(mc->args[0]->loc, "'volatile_store!' first argument must be '*T'");
                    }
                    else
                    {
                        TypePtr elem = ptrArg->elementType;
                        bool litOk = (elem->isInteger() && dynamic_cast<const IntLitExpr *>(mc->args[1].get())) ||
                                     (elem->isFloat() && (dynamic_cast<const FloatLitExpr *>(mc->args[1].get()) ||
                                                          dynamic_cast<const IntLitExpr *>(mc->args[1].get())));
                        if (litOk)
                            exprTypes_[mc->args[1].get()] = elem;
                        else if (!isAssignable(elem, valArg) && valArg->kind != TypeKind::ERROR_TYPE)
                            error(mc->args[1]->loc, "'volatile_store!' value type mismatch");
                    }
                }
                result = types::inmai();
            }
            else if (mc->name == "memory_fence" || mc->name == "cpu_pause")
            {
                if (!mc->args.empty())
                {
                    error(mc->loc, "'" + mc->name + "!' takes no arguments");
                }
                result = types::inmai();
            }
            else if (mc->name == "ptr_add")
            {
                if (mc->args.size() != 2)
                {
                    error(mc->loc, "'ptr_add!' expects 2 arguments (ptr, offset)");
                }
                else
                {
                    TypePtr ptrArg = checkExpr(mc->args[0].get());
                    TypePtr offArg = checkExpr(mc->args[1].get());
                    if (dynamic_cast<const IntLitExpr *>(mc->args[1].get()))
                    {
                        exprTypes_[mc->args[1].get()] = types::en64();
                    }
                    else if (!offArg->isInteger() && offArg->kind != TypeKind::EZHUTHU &&
                             offArg->kind != TypeKind::ERROR_TYPE)
                    {
                        error(mc->args[1]->loc, "'ptr_add!' offset must be integer");
                    }
                    if (ptrArg->kind != TypeKind::POINTER && ptrArg->kind != TypeKind::ERROR_TYPE)
                    {
                        error(mc->args[0]->loc, "'ptr_add!' first argument must be a pointer '*T'");
                    }
                    result = ptrArg;
                }
            }
            else if (mc->name == "ptr_diff")
            {
                if (mc->args.size() != 2)
                {
                    error(mc->loc, "'ptr_diff!' expects 2 pointer arguments");
                }
                else
                {
                    TypePtr a = checkExpr(mc->args[0].get());
                    TypePtr b = checkExpr(mc->args[1].get());
                    if ((a->kind != TypeKind::POINTER || !a->equals(*b)) &&
                        a->kind != TypeKind::ERROR_TYPE && b->kind != TypeKind::ERROR_TYPE)
                    {
                        error(mc->loc, "'ptr_diff!' requires two pointers of the same type");
                    }
                }
                result = types::alavu();
            }
            else if (mc->name == "target_os" || mc->name == "target_arch")
            {
                if (!mc->args.empty())
                {
                    error(mc->loc, "'" + mc->name + "!' takes no arguments");
                }
                result = types::sorgal();
            }
            else if (mc->name == "type_name" || mc->name == "field_count")
            {
                if (mc->args.size() + mc->typeArgs.size() != 1)
                {
                    error(mc->loc, "'" + mc->name + "!' expects exactly 1 type or expression argument");
                }
                else
                {
                    TypePtr resolvedTarget;
                    if (!mc->typeArgs.empty())
                    {
                        resolvedTarget = resolveTypeNode(mc->typeArgs[0].get());
                    }
                    else
                    {
                        if (auto *idArg = dynamic_cast<const IdentExpr *>(mc->args[0].get()))
                        {
                            if (!idArg->typeArgs.empty())
                            {
                                std::string rName = resolveSymbolAlias(idArg->name);
                                resolvedTarget = instantiateGenericType(rName, idArg->typeArgs, idArg->loc);
                            }
                            else if (TypePtr namedTy = lookupType(resolveSymbolAlias(idArg->name)))
                            {
                                resolvedTarget = namedTy;
                            }
                        }
                        if (!resolvedTarget)
                        {
                            resolvedTarget = checkExpr(mc->args[0].get());
                        }
                    }
                    if (mc->name == "field_count")
                    {
                        if (resolvedTarget && resolvedTarget->kind != TypeKind::STRUCT &&
                            resolvedTarget->kind != TypeKind::CLASS && resolvedTarget->kind != TypeKind::ERROR_TYPE)
                        {
                            error(mc->loc, "'field_count!' requires a struct or class type, got '" + resolvedTarget->toString() + "'");
                        }
                        result = types::ualavu();
                    }
                    else
                    {
                        result = types::sorgal();
                    }
                    tryReturnTypes_[expr] = resolvedTarget;
                }
            }
            else if (mc->name == "format")
            {
                if (mc->args.empty())
                {
                    error(mc->loc, "'format!' expects a format string argument");
                }
                else
                {
                    for (const auto &arg : mc->args)
                    {
                        TypePtr aTy = checkExpr(arg.get());
                        if (aTy->kind == TypeKind::INMAI)
                            error(arg->loc, "Cannot format value of type 'inmai' (void)");
                    }
                    if (mc->args.size() >= 2)
                    {
                        auto *fmtLit = dynamic_cast<const StringLitExpr *>(mc->args[0].get());
                        if (!fmtLit)
                        {
                            error(mc->args[0]->loc, "Format template for 'format!' with arguments must be a string literal");
                        }
                        else
                        {
                            size_t expected = countPrintPlaceholders(fmtLit->value);
                            if (expected != mc->args.size() - 1)
                            {
                                error(mc->loc, "'format!' format string has " + std::to_string(expected) +
                                                   " '%' placeholder(s), but got " + std::to_string(mc->args.size() - 1));
                            }
                        }
                    }
                }
                result = types::sorgal();
            }
            else
            {
                error(mc->loc, "Unknown macro '" + mc->name + "!'");
            }
        }
        else if (auto *be = dynamic_cast<const BlockExpr *>(expr))
        {
            result = checkBlockValue(be->block.get(), true, nullptr, true);
        }
        else if (auto *ie = dynamic_cast<const IfExpr *>(expr))
        {
            result = checkIfValue(ie->ifStmt.get(), nullptr, true);
        }
        else if (auto *me = dynamic_cast<const MatchExpr *>(expr))
        {
            result = checkMatchValue(me->matchStmt.get(), nullptr, true);
        }
        else if (auto *te = dynamic_cast<const TryExpr *>(expr))
        {
            TypePtr innerTy = checkExpr(te->expr.get());
            if (innerTy->kind != TypeKind::ENUM || !innerTy->isTaggedUnion())
            {
                if (innerTy->kind != TypeKind::ERROR_TYPE)
                {
                    error(te->loc, "'?' operator requires a tagged-union 'pattiyal' (e.g. 'Mudivu' or 'Thervu')");
                }
            }
            else
            {
                std::string okName = innerTy->enumPayloads.count("Ok")        ? "Ok"
                                     : innerTy->enumPayloads.count("Ulladhu") ? "Ulladhu"
                                                                              : "";
                if (okName.empty())
                {
                    error(te->loc, "'?' operator requires an 'Ok' or 'Ulladhu' variant with payload");
                }
                else
                {
                    if (!currentReturnType_ || currentReturnType_->kind != TypeKind::ENUM ||
                        !currentReturnType_->isTaggedUnion())
                    {
                        error(te->loc, "'?' used inside a function that does not return a compatible 'pattiyal'");
                    }
                    else
                    {
                        tryReturnTypes_[expr] = currentReturnType_;
                    }
                    result = innerTy->enumPayloads.at(okName);
                }
            }
        }
        else if (auto *tern = dynamic_cast<const TernaryExpr *>(expr))
        {
            TypePtr condTy = checkExpr(tern->cond.get());
            if (condTy->kind != TypeKind::BOOLIUM && condTy->kind != TypeKind::ERROR_TYPE)
            {
                error(tern->cond->loc, "Ternary condition must be 'boolium', got '" + condTy->toString() + "'");
            }
            TypePtr thenTy = checkExpr(tern->thenExpr.get());
            TypePtr elseTy = checkExpr(tern->elseExpr.get());
            if (thenTy->kind == TypeKind::ERROR_TYPE)
            {
                result = elseTy;
            }
            else if (elseTy->kind == TypeKind::ERROR_TYPE)
            {
                result = thenTy;
            }
            else if (thenTy->isInteger() && dynamic_cast<const IntLitExpr *>(tern->elseExpr.get()))
            {
                exprTypes_[tern->elseExpr.get()] = thenTy;
                result = thenTy;
            }
            else if (thenTy->isFloat() && dynamic_cast<const FloatLitExpr *>(tern->elseExpr.get()))
            {
                exprTypes_[tern->elseExpr.get()] = thenTy;
                result = thenTy;
            }
            else if (elseTy->isInteger() && dynamic_cast<const IntLitExpr *>(tern->thenExpr.get()))
            {
                exprTypes_[tern->thenExpr.get()] = elseTy;
                result = elseTy;
            }
            else if (elseTy->isFloat() && dynamic_cast<const FloatLitExpr *>(tern->thenExpr.get()))
            {
                exprTypes_[tern->thenExpr.get()] = elseTy;
                result = elseTy;
            }
            else if (isAssignable(thenTy, elseTy))
            {
                result = thenTy;
            }
            else if (isAssignable(elseTy, thenTy))
            {
                result = elseTy;
            }
            else
            {
                TypePtr commonIface;
                if (thenTy->kind == TypeKind::CLASS && elseTy->kind == TypeKind::CLASS)
                {
                    for (const auto &ifaceName : thenTy->interfaces)
                    {
                        if (std::find(elseTy->interfaces.begin(), elseTy->interfaces.end(), ifaceName) !=
                            elseTy->interfaces.end())
                        {
                            commonIface = lookupType(ifaceName);
                            break;
                        }
                    }
                }
                if (commonIface)
                {
                    result = commonIface;
                }
                else
                {
                    error(tern->loc, "Incompatible branch types in ternary expression: '" +
                                         thenTy->toString() + "' vs '" + elseTy->toString() + "'");
                }
            }
        }
        else if (auto *lam = dynamic_cast<const LambdaExpr *>(expr))
        {
            result = checkLambdaExpr(lam, nullptr);
        }

        exprTypes_[expr] = result;
        return result;
    }

    TypePtr SemanticAnalyzer::checkExprWithExpected(const Expr *expr, const TypePtr &expectedTy)
    {
        if (auto *lam = dynamic_cast<const LambdaExpr *>(expr))
        {
            TypePtr r = checkLambdaExpr(lam, expectedTy);
            exprTypes_[expr] = r;
            return r;
        }
        if (auto *be = dynamic_cast<const BlockExpr *>(expr))
        {
            TypePtr r = checkBlockValue(be->block.get(), true, expectedTy, true);
            exprTypes_[expr] = r;
            return r;
        }
        if (auto *ie = dynamic_cast<const IfExpr *>(expr))
        {
            TypePtr r = checkIfValue(ie->ifStmt.get(), expectedTy, true);
            exprTypes_[expr] = r;
            return r;
        }
        if (auto *me = dynamic_cast<const MatchExpr *>(expr))
        {
            TypePtr r = checkMatchValue(me->matchStmt.get(), expectedTy, true);
            exprTypes_[expr] = r;
            return r;
        }
        return checkExpr(expr);
    }

    TypePtr SemanticAnalyzer::checkLambdaExpr(const LambdaExpr *lam, const TypePtr &expectedFnTy)
    {
        auto ft = std::make_shared<Type>();
        ft->kind = TypeKind::FUNCTION;
        bool hasFnHint = expectedFnTy && expectedFnTy->kind == TypeKind::FUNCTION;
        if (hasFnHint && expectedFnTy->paramTypes.size() != lam->params.size())
        {
            error(lam->loc, "Lambda has " + std::to_string(lam->params.size()) +
                                " parameter(s), but expected " +
                                std::to_string(expectedFnTy->paramTypes.size()));
        }
        for (size_t i = 0; i < lam->params.size(); ++i)
        {
            const auto &p = lam->params[i];
            if (p.second)
            {
                ft->paramTypes.push_back(resolveTypeNode(p.second.get()));
            }
            else if (hasFnHint && i < expectedFnTy->paramTypes.size())
            {
                ft->paramTypes.push_back(expectedFnTy->paramTypes[i]);
            }
            else
            {
                error(lam->loc, "Cannot infer type for lambda parameter '" + p.first +
                                    "'; add a type annotation or pass to a typed function");
                ft->paramTypes.push_back(types::error());
            }
        }
        if (lam->returnType)
        {
            ft->returnType = resolveTypeNode(lam->returnType.get());
        }
        else if (hasFnHint && expectedFnTy->returnType)
        {
            ft->returnType = expectedFnTy->returnType;
        }

        TypePtr prevRet = currentReturnType_;
        TypePtr prevCls = currentClass_;
        int prevLoopDepth = loopDepth_;
        int prevDeferDepth = deferDepth_;
        auto prevLoopLabels = std::move(loopLabels_);
        currentReturnType_ = ft->returnType; // nullptr allows inferring return type from body
        currentClass_ = nullptr;
        loopDepth_ = 0;
        deferDepth_ = 0;
        loopLabels_.clear();

        lambdaCaptures_[lam].clear();
        lambdaCaptureStack_.push_back(LambdaCaptureCtx{lam, scopes_.size()});
        pushScope();
        for (size_t i = 0; i < lam->params.size(); ++i)
        {
            declareSymbol({lam->params[i].first, ft->paramTypes[i], false, false, false, lam->loc});
        }
        checkBlock(lam->body.get(), false);
        popScope();
        lambdaCaptureStack_.pop_back();
        currentReturnType_ = prevRet;
        currentClass_ = prevCls;
        loopDepth_ = prevLoopDepth;
        deferDepth_ = prevDeferDepth;
        loopLabels_ = std::move(prevLoopLabels);

        if (!ft->returnType)
        {
            TypePtr inferredRet = types::inmai();
            if (lam->body)
            {
                if (lam->body->tailExpr)
                {
                    inferredRet = getExprType(lam->body->tailExpr.get());
                }
                else
                {
                    for (const auto &s : lam->body->statements)
                    {
                        if (auto *rs = dynamic_cast<const ReturnStmt *>(s.get()); rs && rs->value)
                        {
                            inferredRet = getExprType(rs->value.get());
                            break;
                        }
                    }
                }
            }
            ft->returnType = inferredRet ? inferredRet : types::inmai();
        }
        return ft;
    }

    void SemanticAnalyzer::checkBuiltinPrintCall(const CallExpr *call, const std::string &fnName)
    {
        for (const auto &an : call->argNames)
        {
            if (!an.empty())
            {
                error(call->loc, "'" + fnName + "' does not accept named arguments");
                break;
            }
        }
        for (const auto &arg : call->args)
        {
            TypePtr argTy = checkExpr(arg.get());
            if (argTy->kind == TypeKind::INMAI)
            {
                error(arg->loc, "Cannot print value of type 'inmai' (void)");
            }
        }
        if (call->args.size() >= 2)
        {
            auto *fmtLit = dynamic_cast<const StringLitExpr *>(call->args[0].get());
            if (!fmtLit)
            {
                error(call->args[0]->loc,
                      "Format template for '" + fnName + "' with arguments must be a string literal");
            }
            else
            {
                size_t expected = countPrintPlaceholders(fmtLit->value);
                size_t actual = call->args.size() - 1;
                if (expected != actual)
                {
                    error(call->loc,
                          "'" + fnName + "' format string has " + std::to_string(expected) +
                              " '%' placeholder(s), but got " + std::to_string(actual) + " argument(s)");
                }
            }
        }
        builtinPrintCalls_[call] = fnName;
    }

    bool SemanticAnalyzer::isAssignable(const TypePtr &target, const TypePtr &value) const
    {
        if (!target || !value)
            return false;
        if (target->kind == TypeKind::ERROR_TYPE || value->kind == TypeKind::ERROR_TYPE)
            return true;
        if (target->equals(*value))
            return true;
        // Allow en <-> en64, u_en <-> u_en64, thasam <-> thasam64
        if (target->isInteger() && value->isInteger() &&
            target->isUnsigned() == value->isUnsigned() &&
            target->bitWidth() == value->bitWidth())
        {
            return true;
        }
        if (target->isFloat() && value->isFloat() && target->bitWidth() == value->bitWidth())
        {
            return true;
        }
        if (target->kind == TypeKind::SLICE && value->kind == TypeKind::ARRAY &&
            target->elementType && value->elementType &&
            target->elementType->equals(*value->elementType))
        {
            return true;
        }
        if (target->kind == TypeKind::TUPLE && value->kind == TypeKind::TUPLE &&
            target->tupleElements.size() == value->tupleElements.size())
        {
            for (size_t i = 0; i < target->tupleElements.size(); ++i)
            {
                if (!isAssignable(target->tupleElements[i], value->tupleElements[i]))
                    return false;
            }
            return true;
        }
        if (target->kind == TypeKind::INTERFACE)
        {
            TypePtr baseVal = (value->kind == TypeKind::POINTER && value->elementType) ? value->elementType : value;
            if (baseVal && baseVal->kind == TypeKind::CLASS)
            {
                return std::find(baseVal->interfaces.begin(), baseVal->interfaces.end(), target->name) !=
                       baseVal->interfaces.end();
            }
        }
        if (value->kind == TypeKind::NULL_TYPE &&
            (target->kind == TypeKind::POINTER || target->kind == TypeKind::SORGAL))
        {
            return true;
        }
        return false;
    }

} // namespace iyal
