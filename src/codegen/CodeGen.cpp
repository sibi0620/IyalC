#include "codegen/CodeGen.hpp"
#include "codegen/IyalPasses.hpp"

#include <llvm/TargetParser/Triple.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/OptimizationLevel.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>

namespace iyal {

namespace {
void ensureTargetsInitialized() {
    static bool initialized = false;
    if (!initialized) {
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmPrinter();
        llvm::InitializeNativeTargetAsmParser();
        initialized = true;
    }
}
} // namespace

CodeGen::CodeGen(const SemanticAnalyzer& sema, const std::string& moduleName)
    : sema_(sema),
      ctx_(std::make_unique<llvm::LLVMContext>()),
      module_(std::make_unique<llvm::Module>(moduleName, *ctx_)),
      builder_(std::make_unique<llvm::IRBuilder<>>(*ctx_)) {
    ensureTargetsInitialized();
    llvm::Triple triple(llvm::sys::getDefaultTargetTriple());
    module_->setTargetTriple(triple);

    std::string lookupErr;
    if (const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, lookupErr)) {
        llvm::TargetOptions opt;
        targetMachine_.reset(target->createTargetMachine(
            triple, "generic", "", opt, llvm::Reloc::PIC_));
        if (targetMachine_) {
            module_->setDataLayout(targetMachine_->createDataLayout());
        }
    }

    voidTy_ = llvm::Type::getVoidTy(*ctx_);
    i1Ty_ = llvm::Type::getInt1Ty(*ctx_);
    i8Ty_ = llvm::Type::getInt8Ty(*ctx_);
    i16Ty_ = llvm::Type::getInt16Ty(*ctx_);
    i32Ty_ = llvm::Type::getInt32Ty(*ctx_);
    i64Ty_ = llvm::Type::getInt64Ty(*ctx_);
    f32Ty_ = llvm::Type::getFloatTy(*ctx_);
    f64Ty_ = llvm::Type::getDoubleTy(*ctx_);
    ptrTy_ = llvm::PointerType::get(*ctx_, 0);
}

CodeGen::~CodeGen() = default;

void CodeGen::pushScope() {
    namedValues_.emplace_back();
    deferScopes_.emplace_back();
}

void CodeGen::emitScopeDefers(const std::vector<const Stmt*>& defers) {
    for (auto it = defers.rbegin(); it != defers.rend(); ++it) {
        if (builder_->GetInsertBlock()->hasTerminator()) break;
        genStmt(*it);
    }
}

void CodeGen::emitAllDefers() {
    for (size_t i = deferScopes_.size(); i > 0; --i) {
        auto defers = deferScopes_[i - 1];
        emitScopeDefers(defers);
    }
}

void CodeGen::popScope(bool emitDefers) {
    if (!deferScopes_.empty()) {
        auto defers = std::move(deferScopes_.back());
        deferScopes_.pop_back();
        if (emitDefers && !builder_->GetInsertBlock()->hasTerminator()) {
            emitScopeDefers(defers);
        }
    }
    if (!namedValues_.empty()) namedValues_.pop_back();
}

CodeGen::VarSlot* CodeGen::lookupVar(const std::string& name) {
    for (auto it = namedValues_.rbegin(); it != namedValues_.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) return &found->second;
    }
    auto gIt = globalValues_.find(name);
    if (gIt != globalValues_.end()) return &gIt->second;
    return nullptr;
}

llvm::AllocaInst* CodeGen::createEntryAlloca(llvm::Function* fn, llvm::Type* ty, const std::string& name) {
    llvm::IRBuilder<> tmp(&fn->getEntryBlock(), fn->getEntryBlock().begin());
    return tmp.CreateAlloca(ty, nullptr, name);
}

llvm::StructType* CodeGen::getSorgalType() {
    if (!sorgalStructType_) {
        sorgalStructType_ = llvm::StructType::create(
            *ctx_, {llvm::PointerType::get(*ctx_, 0), llvm::Type::getInt64Ty(*ctx_)}, "iyal.sorgal");
    }
    return sorgalStructType_;
}

llvm::Value* CodeGen::packSorgal(llvm::Value* ptrVal, llvm::Value* lenVal) {
    llvm::Value* agg = llvm::UndefValue::get(getSorgalType());
    agg = builder_->CreateInsertValue(agg, ptrVal, 0);
    agg = builder_->CreateInsertValue(agg, lenVal, 1);
    return agg;
}

llvm::Type* CodeGen::toLLVMType(const TypePtr& type) {
    if (!type) return voidTy_;
    switch (type->kind) {
        case TypeKind::EN8:
        case TypeKind::UEN8:
        case TypeKind::EZHUTHU:
            return i8Ty_;
        case TypeKind::EN16:
        case TypeKind::UEN16:
            return i16Ty_;
        case TypeKind::EN32:
        case TypeKind::UEN32:
            return i32Ty_;
        case TypeKind::EN:
        case TypeKind::EN64:
        case TypeKind::UEN:
        case TypeKind::UEN64:
        case TypeKind::ALAVU:
        case TypeKind::UALAVU:
            return i64Ty_;
        case TypeKind::ENUM: {
            if (!type->isTaggedUnion()) {
                return i64Ty_;
            }
            auto it = structTypes_.find(type->name);
            if (it != structTypes_.end()) return it->second;
            uint64_t maxPayload = 8;
            for (const auto& kv : type->enumPayloads) {
                uint64_t sz = module_->getDataLayout().getTypeAllocSize(toLLVMType(kv.second));
                if (sz > maxPayload) maxPayload = sz;
            }
            auto* st = llvm::StructType::create(*ctx_, type->name);
            st->setBody({i64Ty_, llvm::ArrayType::get(i8Ty_, maxPayload)});
            structTypes_[type->name] = st;
            return st;
        }
        case TypeKind::THASAM32:
            return f32Ty_;
        case TypeKind::THASAM:
        case TypeKind::THASAM64:
            return f64Ty_;
        case TypeKind::BOOLIUM:
            return i1Ty_;
        case TypeKind::INMAI:
            return voidTy_;
        case TypeKind::SORGAL:
            return getSorgalType();
        case TypeKind::POINTER:
        case TypeKind::FUNCTION:
        case TypeKind::NULL_TYPE:
            return ptrTy_;
        case TypeKind::ARRAY:
            return llvm::ArrayType::get(toLLVMType(type->elementType), type->arraySize);
        case TypeKind::STRUCT:
        case TypeKind::CLASS: {
            auto it = structTypes_.find(type->name);
            if (it != structTypes_.end()) return it->second;
            auto* st = llvm::StructType::create(*ctx_, type->name);
            structTypes_[type->name] = st;
            std::vector<llvm::Type*> elems;
            for (const auto& f : type->fields) {
                elems.push_back(toLLVMType(f.type));
            }
            st->setBody(elems);
            return st;
        }
        default:
            return llvm::Type::getInt64Ty(*ctx_);
    }
}

void CodeGen::registerTypeDecl(const Stmt* stmt) {
    if (auto* st = dynamic_cast<const StructDecl*>(stmt)) {
        TypePtr t = sema_.lookupType(st->name);
        if (t) {
            iyalTypes_[st->name] = t;
            toLLVMType(t);
        }
    } else if (auto* cls = dynamic_cast<const ClassDecl*>(stmt)) {
        TypePtr t = sema_.lookupType(cls->name);
        if (t) {
            iyalTypes_[cls->name] = t;
            toLLVMType(t);
        }
    } else if (auto* en = dynamic_cast<const EnumDecl*>(stmt)) {
        TypePtr t = sema_.lookupType(en->name);
        if (t) iyalTypes_[en->name] = t;
    }
}

llvm::Type* CodeGen::typeNodeToLLVM(const TypeNode* node) {
    if (!node) return llvm::Type::getVoidTy(*ctx_);
    if (auto* prim = dynamic_cast<const PrimitiveTypeNode*>(node)) {
        switch (prim->kind) {
            case TokenKind::KW_EN:
            case TokenKind::KW_EN64:
            case TokenKind::KW_UEN:
            case TokenKind::KW_UEN64:
            case TokenKind::KW_ALAVU:
            case TokenKind::KW_UALAVU:
                return llvm::Type::getInt64Ty(*ctx_);
            case TokenKind::KW_EN8:
            case TokenKind::KW_UEN8:
            case TokenKind::KW_EZHUTHU:
                return llvm::Type::getInt8Ty(*ctx_);
            case TokenKind::KW_EN16:
            case TokenKind::KW_UEN16:
                return llvm::Type::getInt16Ty(*ctx_);
            case TokenKind::KW_EN32:
            case TokenKind::KW_UEN32:
                return llvm::Type::getInt32Ty(*ctx_);
            case TokenKind::KW_THASAM32:
                return llvm::Type::getFloatTy(*ctx_);
            case TokenKind::KW_THASAM:
            case TokenKind::KW_THASAM64:
                return llvm::Type::getDoubleTy(*ctx_);
            case TokenKind::KW_BOOLIUM:
                return llvm::Type::getInt1Ty(*ctx_);
            case TokenKind::KW_SORGAL:
                return getSorgalType();
            case TokenKind::KW_INMAI:
                return llvm::Type::getVoidTy(*ctx_);
            default:
                return llvm::Type::getInt64Ty(*ctx_);
        }
    }
    if (auto* named = dynamic_cast<const NamedTypeNode*>(node)) {
        return toLLVMType(sema_.lookupType(named->name));
    }
    if (dynamic_cast<const PointerTypeNode*>(node) || dynamic_cast<const FuncTypeNode*>(node)) {
        return llvm::PointerType::get(*ctx_, 0);
    }
    if (auto* arr = dynamic_cast<const ArrayTypeNode*>(node)) {
        return llvm::ArrayType::get(typeNodeToLLVM(arr->elementType.get()), arr->size);
    }
    return llvm::Type::getInt64Ty(*ctx_);
}

void CodeGen::declareFunction(const FuncDecl* fn, const std::string& mangledName, const TypePtr& ownerClass) {
    std::vector<llvm::Type*> paramTys;
    if (ownerClass) {
        paramTys.push_back(llvm::PointerType::get(*ctx_, 0)); // suya: *ClassName
    }
    for (const auto& p : fn->params) {
        paramTys.push_back(typeNodeToLLVM(p.type.get()));
    }

    llvm::Type* retTy = fn->returnType ? typeNodeToLLVM(fn->returnType.get()) : llvm::Type::getVoidTy(*ctx_);
    auto* fnType = llvm::FunctionType::get(retTy, paramTys, false);
    llvm::Function::Create(fnType, llvm::Function::ExternalLinkage, mangledName, module_.get());
}

void CodeGen::declareExtern(const ExternDecl* ext) {
    externFuncs_.insert(ext->name);
    auto toExternTy = [&](const TypeNode* n) -> llvm::Type* {
        if (auto* p = dynamic_cast<const PrimitiveTypeNode*>(n)) {
            if (p->kind == TokenKind::KW_SORGAL) return llvm::PointerType::get(*ctx_, 0);
        }
        return typeNodeToLLVM(n);
    };
    std::vector<llvm::Type*> paramTys;
    for (const auto& p : ext->params) {
        paramTys.push_back(toExternTy(p.type.get()));
    }
    llvm::Type* retTy = ext->returnType ? toExternTy(ext->returnType.get()) : llvm::Type::getVoidTy(*ctx_);
    auto* fnType = llvm::FunctionType::get(retTy, paramTys, ext->isVariadic);
    llvm::Function::Create(fnType, llvm::Function::ExternalLinkage, ext->name, module_.get());
}

bool CodeGen::generate(const Program& program) {
    errors_.clear();
    namedValues_.clear();
    pushScope();

    auto processPass1 = [&](const Stmt* d) {
        registerTypeDecl(d);
        if (auto* fn = dynamic_cast<const FuncDecl*>(d)) {
            if (!fn->typeParams.empty()) return;
            std::string irName = (fn->name == "thodakkam") ? "__iyal_thodakkam" : fn->name;
            declareFunction(fn, irName);
        } else if (auto* ext = dynamic_cast<const ExternDecl*>(d)) {
            if (!module_->getFunction(ext->name)) declareExtern(ext);
        } else if (auto* cls = dynamic_cast<const ClassDecl*>(d)) {
            if (!cls->typeParams.empty()) return;
            TypePtr clsTy = sema_.lookupType(cls->name);
            for (size_t i = 0; i < cls->constructors.size(); ++i) {
                std::string ctorName = cls->name + "__uruvakku_" + std::to_string(i);
                std::vector<llvm::Type*> cParams{llvm::PointerType::get(*ctx_, 0)};
                for (size_t j = 0; j < cls->constructors[i].params.size(); ++j) {
                    TypePtr pt = (clsTy && i < clsTy->constructorTypes.size() &&
                                  j < clsTy->constructorTypes[i]->paramTypes.size())
                                     ? clsTy->constructorTypes[i]->paramTypes[j]
                                     : nullptr;
                    cParams.push_back(pt ? toLLVMType(pt) : typeNodeToLLVM(cls->constructors[i].params[j].type.get()));
                }
                auto* cFnTy = llvm::FunctionType::get(llvm::Type::getVoidTy(*ctx_), cParams, false);
                llvm::Function::Create(cFnTy, llvm::Function::ExternalLinkage, ctorName, module_.get());
            }
            for (const auto& m : cls->methods) {
                declareFunction(m.get(), cls->name + "__" + m->name, clsTy);
            }
        } else if (auto* vd = dynamic_cast<const VarDeclStmt*>(d)) {
            TypePtr ty = sema_.getVarType(vd);
            llvm::Type* llvmTy = toLLVMType(ty);
            llvm::Constant* initConst = llvm::Constant::getNullValue(llvmTy);
            if (auto* il = dynamic_cast<const IntLitExpr*>(vd->initializer.get())) {
                initConst = llvm::ConstantInt::get(llvmTy, il->value);
            } else if (auto* fl = dynamic_cast<const FloatLitExpr*>(vd->initializer.get())) {
                initConst = llvm::ConstantFP::get(llvmTy, fl->value);
            } else if (auto* bl = dynamic_cast<const BoolLitExpr*>(vd->initializer.get())) {
                initConst = llvm::ConstantInt::get(llvmTy, bl->value ? 1 : 0);
            } else if (auto* cl = dynamic_cast<const CharLitExpr*>(vd->initializer.get())) {
                initConst = llvm::ConstantInt::get(llvmTy, static_cast<uint8_t>(cl->value));
            }
            auto* gv = new llvm::GlobalVariable(
                *module_, llvmTy, vd->isConst, llvm::GlobalValue::InternalLinkage, initConst, vd->name);
            globalValues_[vd->name] = VarSlot{gv, llvmTy, ty};
        }
    };

    // Pass 1: register types & declare functions (including monomorphized generics)
    for (const auto& decl : program.declarations) processPass1(decl.get());
    for (const auto& decl : sema_.instantiatedDecls()) processPass1(decl.get());

    // Pass 2: generate function bodies
    for (const auto& decl : program.declarations) genTopLevel(decl.get());
    for (const auto& decl : sema_.instantiatedDecls()) genTopLevel(decl.get());

    // Generate C ABI 'main' wrapper if __iyal_thodakkam exists
    if (llvm::Function* thodakkamFn = module_->getFunction("__iyal_thodakkam")) {
        auto* mainTy = llvm::FunctionType::get(llvm::Type::getInt32Ty(*ctx_), false);
        auto* mainFn = llvm::Function::Create(mainTy, llvm::Function::ExternalLinkage, "main", module_.get());
        auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", mainFn);
        builder_->SetInsertPoint(entry);
        llvm::Value* res = builder_->CreateCall(thodakkamFn, {});
        if (res->getType()->isIntegerTy(64)) {
            builder_->CreateRet(builder_->CreateTrunc(res, llvm::Type::getInt32Ty(*ctx_)));
        } else {
            builder_->CreateRet(llvm::ConstantInt::get(llvm::Type::getInt32Ty(*ctx_), 0));
        }
    }

    std::string verifyErr;
    llvm::raw_string_ostream os(verifyErr);
    if (llvm::verifyModule(*module_, &os)) {
        errors_.push_back("LLVM IR verification failed: " + os.str());
        return false;
    }
    return errors_.empty();
}

void CodeGen::genTopLevel(const Stmt* stmt) {
    if (auto* fn = dynamic_cast<const FuncDecl*>(stmt)) {
        if (!fn->typeParams.empty()) return;
        std::string irName = (fn->name == "thodakkam") ? "__iyal_thodakkam" : fn->name;
        genFunc(fn, irName);
    } else if (auto* cls = dynamic_cast<const ClassDecl*>(stmt)) {
        if (!cls->typeParams.empty()) return;
        genClass(cls);
    }
}

void CodeGen::genFunc(const FuncDecl* fn, const std::string& mangledName, const TypePtr& ownerClass) {
    llvm::Function* llvmFn = module_->getFunction(mangledName);
    if (!llvmFn) return;

    auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", llvmFn);
    builder_->SetInsertPoint(entry);
    pushScope();

    auto argIt = llvmFn->arg_begin();
    if (ownerClass) {
        argIt->setName("suya");
        llvm::AllocaInst* alloca = createEntryAlloca(llvmFn, argIt->getType(), "suya");
        builder_->CreateStore(&*argIt, alloca);
        (*namedValues_.rbegin())["suya"] = VarSlot{alloca, argIt->getType(), types::pointer(ownerClass)};
        ++argIt;
    }

    TypePtr fnIyalTy = ownerClass ? nullptr : sema_.lookupValueType(fn->name);
    if (ownerClass && ownerClass->methods.count(fn->name)) {
        fnIyalTy = ownerClass->methods.at(fn->name).funcType;
    }

    for (size_t i = 0; i < fn->params.size(); ++i, ++argIt) {
        const auto& p = fn->params[i];
        argIt->setName(p.name);
        llvm::AllocaInst* alloca = createEntryAlloca(llvmFn, argIt->getType(), p.name);
        builder_->CreateStore(&*argIt, alloca);
        TypePtr pt = (fnIyalTy && i < fnIyalTy->paramTypes.size()) ? fnIyalTy->paramTypes[i] : nullptr;
        if (!pt) {
            if (auto* named = dynamic_cast<const NamedTypeNode*>(p.type.get())) {
                pt = sema_.lookupType(named->name);
            }
        }
        (*namedValues_.rbegin())[p.name] = VarSlot{alloca, argIt->getType(), pt};
    }

    genBlock(fn->body.get(), false);

    if (!builder_->GetInsertBlock()->hasTerminator()) {
        emitAllDefers();
        if (llvmFn->getReturnType()->isVoidTy()) {
            builder_->CreateRetVoid();
        } else {
            builder_->CreateRet(llvm::Constant::getNullValue(llvmFn->getReturnType()));
        }
    }

    popScope(false);
}

void CodeGen::genClass(const ClassDecl* cls) {
    TypePtr clsTy = sema_.lookupType(cls->name);
    if (!clsTy) return;
    TypePtr prevClass = currentClass_;
    currentClass_ = clsTy;

    for (size_t i = 0; i < cls->constructors.size(); ++i) {
        genConstructor(cls, cls->constructors[i], i);
    }
    for (const auto& m : cls->methods) {
        genFunc(m.get(), cls->name + "__" + m->name, clsTy);
    }

    currentClass_ = prevClass;
}

void CodeGen::genConstructor(const ClassDecl* cls, const ConstructorDecl& ctor, size_t index) {
    TypePtr clsTy = sema_.lookupType(cls->name);
    std::string ctorName = cls->name + "__uruvakku_" + std::to_string(index);
    llvm::Function* llvmFn = module_->getFunction(ctorName);
    if (!llvmFn) return;

    auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", llvmFn);
    builder_->SetInsertPoint(entry);
    pushScope();

    auto argIt = llvmFn->arg_begin();
    argIt->setName("suya");
    llvm::AllocaInst* suyaAlloca = createEntryAlloca(llvmFn, argIt->getType(), "suya");
    builder_->CreateStore(&*argIt, suyaAlloca);
    (*namedValues_.rbegin())["suya"] = VarSlot{suyaAlloca, argIt->getType(), types::pointer(clsTy)};
    ++argIt;

    for (size_t i = 0; i < ctor.params.size(); ++i, ++argIt) {
        const auto& p = ctor.params[i];
        argIt->setName(p.name);
        llvm::AllocaInst* alloca = createEntryAlloca(llvmFn, argIt->getType(), p.name);
        builder_->CreateStore(&*argIt, alloca);
        (*namedValues_.rbegin())[p.name] = VarSlot{alloca, argIt->getType(), clsTy->constructorTypes[index]->paramTypes[i]};
    }

    genBlock(ctor.body.get(), false);
    if (!builder_->GetInsertBlock()->hasTerminator()) {
        builder_->CreateRetVoid();
    }
    popScope();
}

void CodeGen::genBlock(const BlockStmt* block, bool createScope) {
    if (!block) return;
    if (createScope) pushScope();
    for (const auto& s : block->statements) {
        if (builder_->GetInsertBlock()->hasTerminator()) break;
        genStmt(s.get());
    }
    if (createScope) popScope();
}

void CodeGen::genStmt(const Stmt* stmt) {
    if (!stmt) return;
    if (auto* b = dynamic_cast<const BlockStmt*>(stmt)) {
        genBlock(b, true);
    } else if (auto* vd = dynamic_cast<const VarDeclStmt*>(stmt)) {
        genVarDecl(vd);
    } else if (auto* as = dynamic_cast<const AssignStmt*>(stmt)) {
        genAssign(as);
    } else if (auto* es = dynamic_cast<const ExprStmt*>(stmt)) {
        genExpr(es->expr.get());
    } else if (auto* ds = dynamic_cast<const DeferStmt*>(stmt)) {
        if (!deferScopes_.empty()) {
            deferScopes_.back().push_back(ds->action.get());
        }
    } else if (auto* ifs = dynamic_cast<const IfStmt*>(stmt)) {
        genIf(ifs);
    } else if (auto* ws = dynamic_cast<const WhileStmt*>(stmt)) {
        genWhile(ws);
    } else if (auto* dws = dynamic_cast<const DoWhileStmt*>(stmt)) {
        genDoWhile(dws);
    } else if (auto* ls = dynamic_cast<const LoopStmt*>(stmt)) {
        genLoop(ls);
    } else if (auto* fs = dynamic_cast<const ForStmt*>(stmt)) {
        genFor(fs);
    } else if (auto* fes = dynamic_cast<const ForeachStmt*>(stmt)) {
        genForeach(fes);
    } else if (auto* ms = dynamic_cast<const MatchStmt*>(stmt)) {
        genMatch(ms);
    } else if (auto* rs = dynamic_cast<const ReturnStmt*>(stmt)) {
        llvm::Value* v = rs->value ? genExpr(rs->value.get()) : nullptr;
        emitAllDefers();
        if (v) {
            builder_->CreateRet(v);
        } else {
            builder_->CreateRetVoid();
        }
    } else if (dynamic_cast<const BreakStmt*>(stmt)) {
        if (!loopStack_.empty()) builder_->CreateBr(loopStack_.back().breakBB);
    } else if (dynamic_cast<const ContinueStmt*>(stmt)) {
        if (!loopStack_.empty()) builder_->CreateBr(loopStack_.back().continueBB);
    } else if (dynamic_cast<const StructDecl*>(stmt) ||
               dynamic_cast<const EnumDecl*>(stmt) ||
               dynamic_cast<const ClassDecl*>(stmt)) {
        registerTypeDecl(stmt);
    }
}

void CodeGen::genVarDecl(const VarDeclStmt* decl) {
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    TypePtr ty = sema_.getVarType(decl);
    llvm::Type* llvmTy = toLLVMType(ty);
    llvm::AllocaInst* alloca = createEntryAlloca(fn, llvmTy, decl->name);

    llvm::Value* initVal = genExpr(decl->initializer.get());
    if (initVal) {
        builder_->CreateStore(initVal, alloca);
    }
    (*namedValues_.rbegin())[decl->name] = VarSlot{alloca, llvmTy, ty};
}

void CodeGen::genAssign(const AssignStmt* stmt) {
    llvm::Value* val = genExpr(stmt->value.get());
    llvm::Value* ptr = genLValuePtr(stmt->target.get());
    if (!val || !ptr) return;

    if (stmt->op == TokenKind::EQ) {
        builder_->CreateStore(val, ptr);
        return;
    }

    TypePtr targetTy = sema_.getExprType(stmt->target.get());
    llvm::Type* llvmTy = toLLVMType(targetTy);
    llvm::Value* cur = builder_->CreateLoad(llvmTy, ptr);
    bool isFloat = targetTy->isFloat();
    bool isUnsigned = targetTy->isUnsigned();
    llvm::Value* res = nullptr;

    switch (stmt->op) {
        case TokenKind::PLUS_EQ:  res = isFloat ? builder_->CreateFAdd(cur, val) : builder_->CreateAdd(cur, val); break;
        case TokenKind::MINUS_EQ: res = isFloat ? builder_->CreateFSub(cur, val) : builder_->CreateSub(cur, val); break;
        case TokenKind::STAR_EQ:  res = isFloat ? builder_->CreateFMul(cur, val) : builder_->CreateMul(cur, val); break;
        case TokenKind::SLASH_EQ:
            res = isFloat ? builder_->CreateFDiv(cur, val)
                          : (isUnsigned ? builder_->CreateUDiv(cur, val) : builder_->CreateSDiv(cur, val));
            break;
        case TokenKind::PERCENT_EQ:
            res = isFloat ? builder_->CreateFRem(cur, val)
                          : (isUnsigned ? builder_->CreateURem(cur, val) : builder_->CreateSRem(cur, val));
            break;
        default: break;
    }
    if (res) builder_->CreateStore(res, ptr);
}

void CodeGen::genIf(const IfStmt* stmt) {
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(*ctx_, "enil.merge", fn);

    // First branch
    llvm::BasicBlock* thenBB = llvm::BasicBlock::Create(*ctx_, "enil.then", fn);
    llvm::BasicBlock* nextBB = llvm::BasicBlock::Create(*ctx_, "enil.next", fn);
    llvm::Value* cond = genExpr(stmt->ifBranch.condition.get());
    builder_->CreateCondBr(cond, thenBB, nextBB);

    builder_->SetInsertPoint(thenBB);
    genBlock(stmt->ifBranch.body.get(), true);
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(mergeBB);

    builder_->SetInsertPoint(nextBB);
    for (const auto& br : stmt->elseIfBranches) {
        llvm::BasicBlock* bThen = llvm::BasicBlock::Create(*ctx_, "allathu.then", fn);
        llvm::BasicBlock* bNext = llvm::BasicBlock::Create(*ctx_, "allathu.next", fn);
        llvm::Value* bCond = genExpr(br.condition.get());
        builder_->CreateCondBr(bCond, bThen, bNext);

        builder_->SetInsertPoint(bThen);
        genBlock(br.body.get(), true);
        if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(mergeBB);

        builder_->SetInsertPoint(bNext);
    }

    if (stmt->elseBranch) {
        genBlock(stmt->elseBranch.get(), true);
    }
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(mergeBB);

    builder_->SetInsertPoint(mergeBB);
}

void CodeGen::genWhile(const WhileStmt* stmt) {
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    llvm::BasicBlock* condBB = llvm::BasicBlock::Create(*ctx_, "varai.cond", fn);
    llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(*ctx_, "varai.body", fn);
    llvm::BasicBlock* afterBB = llvm::BasicBlock::Create(*ctx_, "varai.after", fn);

    builder_->CreateBr(condBB);
    builder_->SetInsertPoint(condBB);
    llvm::Value* condVal = genExpr(stmt->condition.get());
    builder_->CreateCondBr(condVal, bodyBB, afterBB);

    builder_->SetInsertPoint(bodyBB);
    loopStack_.push_back({condBB, afterBB});
    genBlock(stmt->body.get(), true);
    loopStack_.pop_back();
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(condBB);

    builder_->SetInsertPoint(afterBB);
}

void CodeGen::genDoWhile(const DoWhileStmt* stmt) {
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(*ctx_, "sei.body", fn);
    llvm::BasicBlock* condBB = llvm::BasicBlock::Create(*ctx_, "sei.cond", fn);
    llvm::BasicBlock* afterBB = llvm::BasicBlock::Create(*ctx_, "sei.after", fn);

    builder_->CreateBr(bodyBB);
    builder_->SetInsertPoint(bodyBB);
    loopStack_.push_back({condBB, afterBB});
    genBlock(stmt->body.get(), true);
    loopStack_.pop_back();
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(condBB);

    builder_->SetInsertPoint(condBB);
    llvm::Value* condVal = genExpr(stmt->condition.get());
    builder_->CreateCondBr(condVal, bodyBB, afterBB);

    builder_->SetInsertPoint(afterBB);
}

void CodeGen::genLoop(const LoopStmt* stmt) {
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(*ctx_, "sutri.body", fn);
    llvm::BasicBlock* afterBB = llvm::BasicBlock::Create(*ctx_, "sutri.after", fn);

    builder_->CreateBr(bodyBB);
    builder_->SetInsertPoint(bodyBB);
    loopStack_.push_back({bodyBB, afterBB});
    genBlock(stmt->body.get(), true);
    loopStack_.pop_back();
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(bodyBB);

    builder_->SetInsertPoint(afterBB);
}

void CodeGen::genFor(const ForStmt* stmt) {
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    pushScope();
    if (stmt->init) genStmt(stmt->init.get());

    llvm::BasicBlock* condBB = llvm::BasicBlock::Create(*ctx_, "ovvoru.cond", fn);
    llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(*ctx_, "ovvoru.body", fn);
    llvm::BasicBlock* stepBB = llvm::BasicBlock::Create(*ctx_, "ovvoru.step", fn);
    llvm::BasicBlock* afterBB = llvm::BasicBlock::Create(*ctx_, "ovvoru.after", fn);

    builder_->CreateBr(condBB);
    builder_->SetInsertPoint(condBB);
    if (stmt->condition) {
        builder_->CreateCondBr(genExpr(stmt->condition.get()), bodyBB, afterBB);
    } else {
        builder_->CreateBr(bodyBB);
    }

    builder_->SetInsertPoint(bodyBB);
    loopStack_.push_back({stepBB, afterBB});
    genBlock(stmt->body.get(), false);
    loopStack_.pop_back();
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(stepBB);

    builder_->SetInsertPoint(stepBB);
    if (stmt->step) genStmt(stmt->step.get());
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(condBB);

    builder_->SetInsertPoint(afterBB);
    popScope();
}

void CodeGen::genForeach(const ForeachStmt* stmt) {
    TypePtr collTy = sema_.getExprType(stmt->collection.get());
    if (!collTy || (collTy->kind != TypeKind::ARRAY && collTy->kind != TypeKind::SORGAL)) return;

    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    if (collTy->kind == TypeKind::SORGAL) {
        llvm::Value* sorgalVal = genExpr(stmt->collection.get());
        llvm::Value* strPtr = builder_->CreateExtractValue(sorgalVal, 0, "str.ptr");
        llvm::Value* strLen = builder_->CreateExtractValue(sorgalVal, 1, "str.len");
        pushScope();
        llvm::AllocaInst* idxAlloca = createEntryAlloca(fn, llvm::Type::getInt64Ty(*ctx_), "foreach.idx");
        builder_->CreateStore(llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), 0), idxAlloca);

        llvm::Type* chLLVM = llvm::Type::getInt8Ty(*ctx_);
        llvm::AllocaInst* varAlloca = createEntryAlloca(fn, chLLVM, stmt->varName);
        (*namedValues_.rbegin())[stmt->varName] = VarSlot{varAlloca, chLLVM, types::ezhuthu()};

        llvm::BasicBlock* condBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.cond", fn);
        llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.body", fn);
        llvm::BasicBlock* stepBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.step", fn);
        llvm::BasicBlock* afterBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.after", fn);

        builder_->CreateBr(condBB);
        builder_->SetInsertPoint(condBB);
        llvm::Value* curIdx = builder_->CreateLoad(llvm::Type::getInt64Ty(*ctx_), idxAlloca);
        builder_->CreateCondBr(builder_->CreateICmpULT(curIdx, strLen), bodyBB, afterBB);

        builder_->SetInsertPoint(bodyBB);
        llvm::Value* chPtr = builder_->CreateGEP(chLLVM, strPtr, curIdx);
        llvm::Value* chVal = builder_->CreateLoad(chLLVM, chPtr);
        builder_->CreateStore(chVal, varAlloca);
        loopStack_.push_back({stepBB, afterBB});
        genBlock(stmt->body.get(), false);
        loopStack_.pop_back();
        if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(stepBB);

        builder_->SetInsertPoint(stepBB);
        llvm::Value* nextIdx = builder_->CreateAdd(
            builder_->CreateLoad(llvm::Type::getInt64Ty(*ctx_), idxAlloca),
            llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), 1));
        builder_->CreateStore(nextIdx, idxAlloca);
        builder_->CreateBr(condBB);

        builder_->SetInsertPoint(afterBB);
        popScope();
        return;
    }

    llvm::Value* arrPtr = genLValuePtr(stmt->collection.get());
    if (!arrPtr) {
        llvm::Value* arrVal = genExpr(stmt->collection.get());
        llvm::AllocaInst* tmp = createEntryAlloca(fn, arrVal->getType(), "foreach.arr");
        builder_->CreateStore(arrVal, tmp);
        arrPtr = tmp;
    }

    pushScope();
    llvm::AllocaInst* idxAlloca = createEntryAlloca(fn, llvm::Type::getInt64Ty(*ctx_), "foreach.idx");
    builder_->CreateStore(llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), 0), idxAlloca);

    llvm::Type* elemLLVM = toLLVMType(collTy->elementType);
    llvm::AllocaInst* varAlloca = createEntryAlloca(fn, elemLLVM, stmt->varName);
    (*namedValues_.rbegin())[stmt->varName] = VarSlot{varAlloca, elemLLVM, collTy->elementType};

    llvm::BasicBlock* condBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.cond", fn);
    llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.body", fn);
    llvm::BasicBlock* stepBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.step", fn);
    llvm::BasicBlock* afterBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.after", fn);

    builder_->CreateBr(condBB);
    builder_->SetInsertPoint(condBB);
    llvm::Value* curIdx = builder_->CreateLoad(llvm::Type::getInt64Ty(*ctx_), idxAlloca);
    llvm::Value* bound = llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), collTy->arraySize);
    builder_->CreateCondBr(builder_->CreateICmpULT(curIdx, bound), bodyBB, afterBB);

    builder_->SetInsertPoint(bodyBB);
    llvm::Value* elemPtr = builder_->CreateGEP(
        toLLVMType(collTy), arrPtr,
        {llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), 0), curIdx});
    llvm::Value* elemVal = builder_->CreateLoad(elemLLVM, elemPtr);
    builder_->CreateStore(elemVal, varAlloca);

    loopStack_.push_back({stepBB, afterBB});
    genBlock(stmt->body.get(), false);
    loopStack_.pop_back();
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(stepBB);

    builder_->SetInsertPoint(stepBB);
    llvm::Value* nextIdx = builder_->CreateAdd(
        builder_->CreateLoad(llvm::Type::getInt64Ty(*ctx_), idxAlloca),
        llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), 1));
    builder_->CreateStore(nextIdx, idxAlloca);
    builder_->CreateBr(condBB);

    builder_->SetInsertPoint(afterBB);
    popScope();
}

void CodeGen::genMatch(const MatchStmt* stmt) {
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    TypePtr scrTy = sema_.getExprType(stmt->scrutinee.get());
    llvm::Value* scr = genExpr(stmt->scrutinee.get());
    llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(*ctx_, "poruthu.merge", fn);

    if (scrTy && scrTy->kind == TypeKind::ENUM && scrTy->isTaggedUnion()) {
        llvm::AllocaInst* scrAlloca = createEntryAlloca(fn, toLLVMType(scrTy), "poruthu.scr");
        builder_->CreateStore(scr, scrAlloca);
        llvm::Value* scrTag = builder_->CreateExtractValue(scr, 0, "tag");

        for (const auto& arm : stmt->arms) {
            std::string variantName;
            std::string bindName;
            if (auto* call = dynamic_cast<const CallExpr*>(arm.pattern.get())) {
                if (auto* mem = dynamic_cast<const MemberExpr*>(call->callee.get())) {
                    variantName = mem->member;
                    if (call->args.size() == 1) {
                        if (auto* id = dynamic_cast<const IdentExpr*>(call->args[0].get())) {
                            bindName = id->name;
                        }
                    }
                }
            } else if (auto* mem = dynamic_cast<const MemberExpr*>(arm.pattern.get())) {
                variantName = mem->member;
            }

            int64_t tagVal = scrTy->enumVariants.count(variantName) ? scrTy->enumVariants.at(variantName) : -1;
            llvm::Value* eq = builder_->CreateICmpEQ(
                scrTag, llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), tagVal));

            llvm::BasicBlock* armBB = llvm::BasicBlock::Create(*ctx_, "nilai.arm", fn);
            llvm::BasicBlock* nextBB = llvm::BasicBlock::Create(*ctx_, "nilai.next", fn);
            builder_->CreateCondBr(eq, armBB, nextBB);

            builder_->SetInsertPoint(armBB);
            pushScope();
            if (!bindName.empty() && scrTy->enumPayloads.count(variantName)) {
                TypePtr pTy = scrTy->enumPayloads.at(variantName);
                llvm::Type* pLLVM = toLLVMType(pTy);
                llvm::Value* payloadPtr = builder_->CreateStructGEP(toLLVMType(scrTy), scrAlloca, 1);
                llvm::Value* payloadVal = builder_->CreateLoad(pLLVM, payloadPtr, bindName);
                llvm::AllocaInst* bindAlloca = createEntryAlloca(fn, pLLVM, bindName);
                builder_->CreateStore(payloadVal, bindAlloca);
                (*namedValues_.rbegin())[bindName] = VarSlot{bindAlloca, pLLVM, pTy};
            }
            genBlock(arm.body.get(), false);
            popScope();
            if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(mergeBB);

            builder_->SetInsertPoint(nextBB);
        }

        if (stmt->defaultArm) {
            genBlock(stmt->defaultArm.get(), true);
        }
        if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(mergeBB);

        builder_->SetInsertPoint(mergeBB);
        return;
    }

    for (const auto& arm : stmt->arms) {
        llvm::Value* pat = genExpr(arm.pattern.get());
        llvm::Value* eq = builder_->CreateICmpEQ(scr, pat);
        llvm::BasicBlock* armBB = llvm::BasicBlock::Create(*ctx_, "nilai.arm", fn);
        llvm::BasicBlock* nextBB = llvm::BasicBlock::Create(*ctx_, "nilai.next", fn);
        builder_->CreateCondBr(eq, armBB, nextBB);

        builder_->SetInsertPoint(armBB);
        genBlock(arm.body.get(), true);
        if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(mergeBB);

        builder_->SetInsertPoint(nextBB);
    }

    if (stmt->defaultArm) {
        genBlock(stmt->defaultArm.get(), true);
    }
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(mergeBB);

    builder_->SetInsertPoint(mergeBB);
}

llvm::Value* CodeGen::genLValuePtr(const Expr* expr, TypePtr* outType) {
    if (auto* id = dynamic_cast<const IdentExpr*>(expr)) {
        VarSlot* slot = lookupVar(id->name);
        if (!slot) return nullptr;
        if (outType) *outType = slot->iyalType;
        return slot->ptr;
    }
    if (dynamic_cast<const ThisExpr*>(expr)) {
        VarSlot* slot = lookupVar("suya");
        if (!slot) return nullptr;
        if (outType) *outType = slot->iyalType;
        return slot->ptr;
    }
    if (auto* mem = dynamic_cast<const MemberExpr*>(expr)) {
        TypePtr objTy = sema_.getExprType(mem->object.get());
        llvm::Value* basePtr = nullptr;
        TypePtr structTy = objTy;
        if (objTy->kind == TypeKind::POINTER) {
            basePtr = genExpr(mem->object.get());
            structTy = objTy->elementType;
        } else {
            basePtr = genLValuePtr(mem->object.get());
        }
        if (!basePtr || !structTy) return nullptr;
        auto it = structTy->fieldIndex.find(mem->member);
        if (it == structTy->fieldIndex.end()) return nullptr;
        if (outType) *outType = structTy->fields[it->second].type;
        return builder_->CreateStructGEP(toLLVMType(structTy), basePtr,
                                         static_cast<unsigned>(it->second), mem->member);
    }
    if (auto* idx = dynamic_cast<const IndexExpr*>(expr)) {
        TypePtr arrTy = sema_.getExprType(idx->array.get());
        llvm::Value* indexVal = genExpr(idx->index.get());
        if (arrTy->kind == TypeKind::SORGAL) {
            llvm::Value* sorgalVal = genExpr(idx->array.get());
            llvm::Value* ptrVal = builder_->CreateExtractValue(sorgalVal, 0, "str.ptr");
            if (outType) *outType = types::ezhuthu();
            return builder_->CreateGEP(llvm::Type::getInt8Ty(*ctx_), ptrVal, indexVal);
        }
        if (arrTy->kind == TypeKind::POINTER) {
            llvm::Value* ptrVal = genExpr(idx->array.get());
            if (outType) *outType = arrTy->elementType;
            return builder_->CreateGEP(toLLVMType(arrTy->elementType), ptrVal, indexVal);
        }
        llvm::Value* arrPtr = genLValuePtr(idx->array.get());
        if (outType) *outType = arrTy->elementType;
        return builder_->CreateGEP(toLLVMType(arrTy), arrPtr,
                                   {llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), 0), indexVal});
    }
    if (auto* un = dynamic_cast<const UnaryExpr*>(expr)) {
        if (un->op == TokenKind::STAR) {
            TypePtr ptrTy = sema_.getExprType(un->operand.get());
            if (outType && ptrTy->kind == TypeKind::POINTER) *outType = ptrTy->elementType;
            return genExpr(un->operand.get());
        }
    }
    return nullptr;
}

llvm::Value* CodeGen::genExpr(const Expr* expr) {
    if (!expr) return nullptr;
    TypePtr ty = sema_.getExprType(expr);

    if (auto* i = dynamic_cast<const IntLitExpr*>(expr)) {
        llvm::Type* intTy = (ty && ty->isInteger()) ? toLLVMType(ty) : llvm::Type::getInt64Ty(*ctx_);
        return llvm::ConstantInt::get(intTy, i->value);
    }
    if (auto* f = dynamic_cast<const FloatLitExpr*>(expr)) {
        llvm::Type* fpTy = (ty && ty->isFloat()) ? toLLVMType(ty) : llvm::Type::getDoubleTy(*ctx_);
        return llvm::ConstantFP::get(fpTy, f->value);
    }
    if (auto* c = dynamic_cast<const CharLitExpr*>(expr)) {
        return llvm::ConstantInt::get(llvm::Type::getInt8Ty(*ctx_), static_cast<uint8_t>(c->value));
    }
    if (auto* s = dynamic_cast<const StringLitExpr*>(expr)) {
        llvm::Value* ptrVal = builder_->CreateGlobalString(s->value, "str");
        llvm::Value* lenVal = llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), s->value.size());
        return packSorgal(ptrVal, lenVal);
    }
    if (auto* b = dynamic_cast<const BoolLitExpr*>(expr)) {
        return llvm::ConstantInt::get(llvm::Type::getInt1Ty(*ctx_), b->value ? 1 : 0);
    }
    if (dynamic_cast<const NullLitExpr*>(expr)) {
        return llvm::ConstantPointerNull::get(llvm::PointerType::get(*ctx_, 0));
    }
    if (dynamic_cast<const ThisExpr*>(expr)) {
        VarSlot* slot = lookupVar("suya");
        return slot ? builder_->CreateLoad(slot->llvmType, slot->ptr) : nullptr;
    }
    if (auto* id = dynamic_cast<const IdentExpr*>(expr)) {
        VarSlot* slot = lookupVar(id->name);
        if (slot) {
            return builder_->CreateLoad(slot->llvmType, slot->ptr, id->name);
        }
        if (llvm::Function* fn = module_->getFunction(id->name)) {
            return fn;
        }
        return nullptr;
    }
    if (auto* un = dynamic_cast<const UnaryExpr*>(expr)) {
        if (un->op == TokenKind::AMP) {
            return genLValuePtr(un->operand.get());
        }
        if (un->op == TokenKind::STAR) {
            llvm::Value* ptr = genExpr(un->operand.get());
            return builder_->CreateLoad(toLLVMType(ty), ptr);
        }
        llvm::Value* v = genExpr(un->operand.get());
        if (un->op == TokenKind::BANG || un->op == TokenKind::TILDE) return builder_->CreateNot(v);
        if (un->op == TokenKind::MINUS) {
            return ty->isFloat() ? builder_->CreateFNeg(v) : builder_->CreateNeg(v);
        }
    }
    if (auto* bin = dynamic_cast<const BinaryExpr*>(expr)) {
        // Short-circuit && and ||
        if (bin->op == TokenKind::AMP_AMP || bin->op == TokenKind::PIPE_PIPE) {
            llvm::Function* fn = builder_->GetInsertBlock()->getParent();
            llvm::Value* l = genExpr(bin->lhs.get());
            llvm::BasicBlock* lhsEndBB = builder_->GetInsertBlock();
            llvm::BasicBlock* rhsBB = llvm::BasicBlock::Create(*ctx_, "sc.rhs", fn);
            llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(*ctx_, "sc.merge", fn);

            if (bin->op == TokenKind::AMP_AMP) {
                builder_->CreateCondBr(l, rhsBB, mergeBB);
            } else {
                builder_->CreateCondBr(l, mergeBB, rhsBB);
            }

            builder_->SetInsertPoint(rhsBB);
            llvm::Value* r = genExpr(bin->rhs.get());
            llvm::BasicBlock* rhsEndBB = builder_->GetInsertBlock();
            builder_->CreateBr(mergeBB);

            builder_->SetInsertPoint(mergeBB);
            llvm::PHINode* phi = builder_->CreatePHI(llvm::Type::getInt1Ty(*ctx_), 2, "sc.res");
            phi->addIncoming(llvm::ConstantInt::get(llvm::Type::getInt1Ty(*ctx_),
                                                    bin->op == TokenKind::AMP_AMP ? 0 : 1),
                             lhsEndBB);
            phi->addIncoming(r, rhsEndBB);
            return phi;
        }

        llvm::Value* l = genExpr(bin->lhs.get());
        llvm::Value* r = genExpr(bin->rhs.get());
        TypePtr lTy = sema_.getExprType(bin->lhs.get());
        bool isFloat = lTy->isFloat();
        bool isUnsigned = lTy->isUnsigned();
        switch (bin->op) {
            case TokenKind::PLUS: return isFloat ? builder_->CreateFAdd(l, r) : builder_->CreateAdd(l, r);
            case TokenKind::MINUS: return isFloat ? builder_->CreateFSub(l, r) : builder_->CreateSub(l, r);
            case TokenKind::STAR: return isFloat ? builder_->CreateFMul(l, r) : builder_->CreateMul(l, r);
            case TokenKind::SLASH:
                if (isFloat) return builder_->CreateFDiv(l, r);
                return isUnsigned ? builder_->CreateUDiv(l, r) : builder_->CreateSDiv(l, r);
            case TokenKind::PERCENT:
                if (isFloat) return builder_->CreateFRem(l, r);
                return isUnsigned ? builder_->CreateURem(l, r) : builder_->CreateSRem(l, r);
            case TokenKind::PIPE: return builder_->CreateOr(l, r);
            case TokenKind::CARET: return builder_->CreateXor(l, r);
            case TokenKind::AMP: return builder_->CreateAnd(l, r);
            case TokenKind::SHL: return builder_->CreateShl(l, r);
            case TokenKind::SHR: return isUnsigned ? builder_->CreateLShr(l, r) : builder_->CreateAShr(l, r);
            case TokenKind::EQ_EQ: return isFloat ? builder_->CreateFCmpOEQ(l, r) : builder_->CreateICmpEQ(l, r);
            case TokenKind::BANG_EQ: return isFloat ? builder_->CreateFCmpONE(l, r) : builder_->CreateICmpNE(l, r);
            case TokenKind::LT:
                if (isFloat) return builder_->CreateFCmpOLT(l, r);
                return isUnsigned ? builder_->CreateICmpULT(l, r) : builder_->CreateICmpSLT(l, r);
            case TokenKind::LT_EQ:
                if (isFloat) return builder_->CreateFCmpOLE(l, r);
                return isUnsigned ? builder_->CreateICmpULE(l, r) : builder_->CreateICmpSLE(l, r);
            case TokenKind::GT:
                if (isFloat) return builder_->CreateFCmpOGT(l, r);
                return isUnsigned ? builder_->CreateICmpUGT(l, r) : builder_->CreateICmpSGT(l, r);
            case TokenKind::GT_EQ:
                if (isFloat) return builder_->CreateFCmpOGE(l, r);
                return isUnsigned ? builder_->CreateICmpUGE(l, r) : builder_->CreateICmpSGE(l, r);
            default: break;
        }
    }
    if (auto* cast = dynamic_cast<const CastExpr*>(expr)) {
        llvm::Value* v = genExpr(cast->expr.get());
        TypePtr srcTy = sema_.getExprType(cast->expr.get());
        llvm::Type* dstLLVM = toLLVMType(ty);
        if (srcTy->isInteger() && ty->isFloat()) {
            return srcTy->isUnsigned() ? builder_->CreateUIToFP(v, dstLLVM) : builder_->CreateSIToFP(v, dstLLVM);
        }
        if (srcTy->isFloat() && ty->isInteger()) {
            return ty->isUnsigned() ? builder_->CreateFPToUI(v, dstLLVM) : builder_->CreateFPToSI(v, dstLLVM);
        }
        if (srcTy->isFloat() && ty->isFloat()) {
            return builder_->CreateFPCast(v, dstLLVM);
        }
        if ((srcTy->isInteger() || srcTy->kind == TypeKind::EZHUTHU) &&
            (ty->isInteger() || ty->kind == TypeKind::EZHUTHU)) {
            bool isSigned = (srcTy->kind == TypeKind::EZHUTHU) ? false : !srcTy->isUnsigned();
            return builder_->CreateIntCast(v, dstLLVM, isSigned);
        }
        return builder_->CreateBitOrPointerCast(v, dstLLVM);
    }
    if (auto* mem = dynamic_cast<const MemberExpr*>(expr)) {
        TypePtr objTy = sema_.getExprType(mem->object.get());
        if (objTy->kind == TypeKind::SORGAL && mem->member == "alavu") {
            return builder_->CreateExtractValue(genExpr(mem->object.get()), 1, "str.len");
        }
        if (objTy->kind == TypeKind::ENUM) {
            int64_t tag = objTy->enumVariants.at(mem->member);
            if (!objTy->isTaggedUnion()) {
                return llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), tag);
            }
            llvm::Function* fn = builder_->GetInsertBlock()->getParent();
            llvm::Type* uTy = toLLVMType(objTy);
            llvm::AllocaInst* tmp = createEntryAlloca(fn, uTy, "union.unit");
            llvm::Value* tagPtr = builder_->CreateStructGEP(uTy, tmp, 0);
            builder_->CreateStore(llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), tag), tagPtr);
            return builder_->CreateLoad(uTy, tmp);
        }
        llvm::Value* fieldPtr = genLValuePtr(expr);
        if (fieldPtr) {
            return builder_->CreateLoad(toLLVMType(ty), fieldPtr, mem->member);
        }
    }
    if (dynamic_cast<const IndexExpr*>(expr)) {
        llvm::Value* elemPtr = genLValuePtr(expr);
        if (elemPtr) {
            return builder_->CreateLoad(toLLVMType(ty), elemPtr);
        }
    }
    if (auto* sl = dynamic_cast<const StructLitExpr*>(expr)) {
        llvm::Function* fn = builder_->GetInsertBlock()->getParent();
        llvm::Type* stTy = toLLVMType(ty);
        llvm::AllocaInst* tmp = createEntryAlloca(fn, stTy, sl->typeName + ".lit");
        for (const auto& fi : sl->fields) {
            auto fIdx = ty->fieldIndex.at(fi.name);
            llvm::Value* fPtr = builder_->CreateStructGEP(stTy, tmp, static_cast<unsigned>(fIdx));
            llvm::Value* fVal = genExpr(fi.value.get());
            builder_->CreateStore(fVal, fPtr);
        }
        return builder_->CreateLoad(stTy, tmp);
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // Class constructor call or generic function call: Name[<T>](args...)
        if (auto* id = dynamic_cast<const IdentExpr*>(call->callee.get())) {
            std::string resolvedName = sema_.getResolvedGenericName(expr);
            std::string targetName = resolvedName.empty() ? id->name : resolvedName;
            if (ty && ty->kind == TypeKind::CLASS) {
                llvm::Function* fn = builder_->GetInsertBlock()->getParent();
                llvm::Type* clsLLVM = toLLVMType(ty);
                llvm::AllocaInst* tmp = createEntryAlloca(fn, clsLLVM, targetName + ".obj");
                llvm::Function* ctorFn = module_->getFunction(targetName + "__uruvakku_0");
                if (ctorFn) {
                    std::vector<llvm::Value*> args{tmp};
                    for (const auto& a : call->args) args.push_back(genExpr(a.get()));
                    builder_->CreateCall(ctorFn, args);
                }
                return builder_->CreateLoad(clsLLVM, tmp);
            }
            llvm::Function* calleeFn = module_->getFunction(targetName);
            if (calleeFn) {
                bool isExt = externFuncs_.count(targetName) > 0;
                std::vector<llvm::Value*> args;
                for (const auto& a : call->args) {
                    llvm::Value* av = genExpr(a.get());
                    if (isExt && sema_.getExprType(a.get())->kind == TypeKind::SORGAL) {
                        av = builder_->CreateExtractValue(av, 0, "cstr");
                    }
                    args.push_back(av);
                }
                return builder_->CreateCall(calleeFn, args);
            }
            // Indirect call through function-pointer variable
            if (VarSlot* slot = lookupVar(id->name)) {
                if (slot->iyalType && slot->iyalType->kind == TypeKind::FUNCTION) {
                    llvm::Value* fnPtr = builder_->CreateLoad(slot->llvmType, slot->ptr);
                    std::vector<llvm::Type*> pTys;
                    for (const auto& pt : slot->iyalType->paramTypes) pTys.push_back(toLLVMType(pt));
                    auto* fnTy = llvm::FunctionType::get(toLLVMType(slot->iyalType->returnType), pTys, false);
                    std::vector<llvm::Value*> args;
                    for (const auto& a : call->args) args.push_back(genExpr(a.get()));
                    return builder_->CreateCall(fnTy, fnPtr, args);
                }
            }
            if (auto* al = dynamic_cast<const ArrayLitExpr*>(expr)) {
        llvm::Function* fn = builder_->GetInsertBlock()->getParent();
        llvm::Type* arrTy = toLLVMType(ty);
        llvm::AllocaInst* tmp = createEntryAlloca(fn, arrTy, "arr.lit");
        for (size_t i = 0; i < al->elements.size(); ++i) {
            llvm::Value* elemPtr = builder_->CreateGEP(
                arrTy, tmp,
                {llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), 0),
                 llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), i)});
            builder_->CreateStore(genExpr(al->elements[i].get()), elemPtr);
        }
        return builder_->CreateLoad(arrTy, tmp);
    }
    if (auto* sz = dynamic_cast<const SizeOfExpr*>(expr)) {
        uint64_t bytes = module_->getDataLayout().getTypeAllocSize(typeNodeToLLVM(sz->targetType.get()));
        return llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), bytes);
    }
    if (auto* mc = dynamic_cast<const MacroCallExpr*>(expr)) {
        if (mc->name == "c_sorgal" && !mc->args.empty()) {
            if (auto* sl = dynamic_cast<const StringLitExpr*>(mc->args[0].get())) {
                return builder_->CreateGlobalString(sl->value, "cstr");
            }
            llvm::Value* v = genExpr(mc->args[0].get());
            if (sema_.getExprType(mc->args[0].get())->kind == TypeKind::SORGAL) {
                return builder_->CreateExtractValue(v, 0, "cstr");
            }
            return v;
        }
        if (mc->name == "sorgal" && !mc->args.empty()) {
            llvm::Value* v = genExpr(mc->args[0].get());
            if (sema_.getExprType(mc->args[0].get())->kind == TypeKind::SORGAL) {
                return v;
            }
            llvm::Function* strlenFn = module_->getFunction("strlen");
            if (!strlenFn) {
                auto* fnTy = llvm::FunctionType::get(
                    llvm::Type::getInt64Ty(*ctx_), {llvm::PointerType::get(*ctx_, 0)}, false);
                strlenFn = llvm::Function::Create(
                    fnTy, llvm::Function::ExternalLinkage, "strlen", module_.get());
            }
            llvm::Value* len = builder_->CreateCall(strlenFn, {v}, "len");
            return packSorgal(v, len);
        }
    }
    if (auto* lam = dynamic_cast<const LambdaExpr*>(expr)) {
        llvm::BasicBlock* savedBB = builder_->GetInsertBlock();
        auto savedVars = std::move(namedValues_);
        auto savedDefers = std::move(deferScopes_);
        namedValues_.clear();
        deferScopes_.clear();

        std::string lamName = "__iyal_lambda_" + std::to_string(lambdaCounter_++);
        std::vector<llvm::Type*> pTys;
        for (const auto& p : lam->params) pTys.push_back(typeNodeToLLVM(p.second.get()));
        llvm::Type* retTy = lam->returnType ? typeNodeToLLVM(lam->returnType.get()) : llvm::Type::getVoidTy(*ctx_);
        auto* fnTy = llvm::FunctionType::get(retTy, pTys, false);
        auto* lamFn = llvm::Function::Create(fnTy, llvm::Function::InternalLinkage, lamName, module_.get());

        auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", lamFn);
        builder_->SetInsertPoint(entry);
        pushScope();
        auto argIt = lamFn->arg_begin();
        for (size_t i = 0; i < lam->params.size(); ++i, ++argIt) {
            argIt->setName(lam->params[i].first);
            llvm::AllocaInst* alloca = createEntryAlloca(lamFn, argIt->getType(), lam->params[i].first);
            builder_->CreateStore(&*argIt, alloca);
            (*namedValues_.rbegin())[lam->params[i].first] =
                VarSlot{alloca, argIt->getType(), ty && i < ty->paramTypes.size() ? ty->paramTypes[i] : types::en()};
        }
        genBlock(lam->body.get(), false);
        if (!builder_->GetInsertBlock()->hasTerminator()) {
            emitAllDefers();
            if (retTy->isVoidTy()) builder_->CreateRetVoid();
            else builder_->CreateRet(llvm::Constant::getNullValue(retTy));
        }
        popScope(false);

        namedValues_ = std::move(savedVars);
        deferScopes_ = std::move(savedDefers);
        builder_->SetInsertPoint(savedBB);
        return lamFn;
    }

    return nullptr;
        }
        // Tagged union constructor, module alias call, or class method call
        if (auto* mem = dynamic_cast<const MemberExpr*>(call->callee.get())) {
            TypePtr objTy = sema_.getExprType(mem->object.get());
            if (objTy->kind == TypeKind::ENUM && objTy->isTaggedUnion()) {
                llvm::Function* fn = builder_->GetInsertBlock()->getParent();
                llvm::Type* uTy = toLLVMType(objTy);
                llvm::AllocaInst* tmp = createEntryAlloca(fn, uTy, "union.lit");
                int64_t tag = objTy->enumVariants.at(mem->member);
                llvm::Value* tagPtr = builder_->CreateStructGEP(uTy, tmp, 0);
                builder_->CreateStore(llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), tag), tagPtr);
                if (!call->args.empty()) {
                    llvm::Value* payloadPtr = builder_->CreateStructGEP(uTy, tmp, 1);
                    llvm::Value* argVal = genExpr(call->args[0].get());
                    builder_->CreateStore(argVal, payloadPtr);
                }
                return builder_->CreateLoad(uTy, tmp);
            }
            if (objTy->kind == TypeKind::MODULE) {
                llvm::Function* modFn = module_->getFunction(mem->member);
                if (!modFn) return nullptr;
                std::vector<llvm::Value*> args;
                for (const auto& a : call->args) args.push_back(genExpr(a.get()));
                return builder_->CreateCall(modFn, args);
            }
            TypePtr baseTy = (objTy->kind == TypeKind::POINTER) ? objTy->elementType : objTy;
            // Function-pointer field on struct/class: obj.fn_field(args...)
            if (baseTy && baseTy->fieldIndex.count(mem->member)) {
                TypePtr fTy = baseTy->fields[baseTy->fieldIndex.at(mem->member)].type;
                if (fTy && fTy->kind == TypeKind::FUNCTION) {
                    llvm::Value* fnFieldPtr = genLValuePtr(call->callee.get());
                    llvm::Value* fnPtr = builder_->CreateLoad(llvm::PointerType::get(*ctx_, 0), fnFieldPtr);
                    std::vector<llvm::Type*> pTys;
                    for (const auto& pt : fTy->paramTypes) pTys.push_back(toLLVMType(pt));
                    auto* fnTy = llvm::FunctionType::get(toLLVMType(fTy->returnType), pTys, false);
                    std::vector<llvm::Value*> args;
                    for (const auto& a : call->args) args.push_back(genExpr(a.get()));
                    return builder_->CreateCall(fnTy, fnPtr, args);
                }
            }
            llvm::Function* methodFn = module_->getFunction(baseTy->name + "__" + mem->member);
            if (!methodFn) return nullptr;
            llvm::Value* selfPtr = nullptr;
            if (objTy->kind == TypeKind::POINTER) {
                selfPtr = genExpr(mem->object.get());
            } else {
                selfPtr = genLValuePtr(mem->object.get());
                if (!selfPtr) {
                    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
                    llvm::Value* objVal = genExpr(mem->object.get());
                    llvm::AllocaInst* tmp = createEntryAlloca(fn, objVal->getType(), "self.tmp");
                    builder_->CreateStore(objVal, tmp);
                    selfPtr = tmp;
                }
            }
            std::vector<llvm::Value*> args{selfPtr};
            for (const auto& a : call->args) args.push_back(genExpr(a.get()));
            return builder_->CreateCall(methodFn, args);
        }
    }

    if (auto* al = dynamic_cast<const ArrayLitExpr*>(expr)) {
        llvm::Function* fn = builder_->GetInsertBlock()->getParent();
        llvm::Type* arrTy = toLLVMType(ty);
        llvm::AllocaInst* tmp = createEntryAlloca(fn, arrTy, "arr.lit");
        for (size_t i = 0; i < al->elements.size(); ++i) {
            llvm::Value* elemPtr = builder_->CreateGEP(
                arrTy, tmp,
                {llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), 0),
                 llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), i)});
            builder_->CreateStore(genExpr(al->elements[i].get()), elemPtr);
        }
        return builder_->CreateLoad(arrTy, tmp);
    }
    if (auto* sz = dynamic_cast<const SizeOfExpr*>(expr)) {
        uint64_t bytes = module_->getDataLayout().getTypeAllocSize(typeNodeToLLVM(sz->targetType.get()));
        return llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), bytes);
    }
    if (auto* mc = dynamic_cast<const MacroCallExpr*>(expr)) {
        if (mc->name == "c_sorgal" && !mc->args.empty()) {
            if (auto* sl = dynamic_cast<const StringLitExpr*>(mc->args[0].get())) {
                return builder_->CreateGlobalString(sl->value, "cstr");
            }
            llvm::Value* v = genExpr(mc->args[0].get());
            if (sema_.getExprType(mc->args[0].get())->kind == TypeKind::SORGAL) {
                return builder_->CreateExtractValue(v, 0, "cstr");
            }
            return v;
        }
        if (mc->name == "sorgal" && !mc->args.empty()) {
            llvm::Value* v = genExpr(mc->args[0].get());
            if (sema_.getExprType(mc->args[0].get())->kind == TypeKind::SORGAL) {
                return v;
            }
            llvm::Function* strlenFn = module_->getFunction("strlen");
            if (!strlenFn) {
                auto* fnTy = llvm::FunctionType::get(
                    llvm::Type::getInt64Ty(*ctx_), {llvm::PointerType::get(*ctx_, 0)}, false);
                strlenFn = llvm::Function::Create(
                    fnTy, llvm::Function::ExternalLinkage, "strlen", module_.get());
            }
            llvm::Value* len = builder_->CreateCall(strlenFn, {v}, "len");
            return packSorgal(v, len);
        }
    }
    if (auto* lam = dynamic_cast<const LambdaExpr*>(expr)) {
        llvm::BasicBlock* savedBB = builder_->GetInsertBlock();
        auto savedVars = std::move(namedValues_);
        auto savedDefers = std::move(deferScopes_);
        namedValues_.clear();
        deferScopes_.clear();

        std::string lamName = "__iyal_lambda_" + std::to_string(lambdaCounter_++);
        std::vector<llvm::Type*> pTys;
        for (const auto& p : lam->params) pTys.push_back(typeNodeToLLVM(p.second.get()));
        llvm::Type* retTy = lam->returnType ? typeNodeToLLVM(lam->returnType.get()) : llvm::Type::getVoidTy(*ctx_);
        auto* fnTy = llvm::FunctionType::get(retTy, pTys, false);
        auto* lamFn = llvm::Function::Create(fnTy, llvm::Function::InternalLinkage, lamName, module_.get());

        auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", lamFn);
        builder_->SetInsertPoint(entry);
        pushScope();
        auto argIt = lamFn->arg_begin();
        for (size_t i = 0; i < lam->params.size(); ++i, ++argIt) {
            argIt->setName(lam->params[i].first);
            llvm::AllocaInst* alloca = createEntryAlloca(lamFn, argIt->getType(), lam->params[i].first);
            builder_->CreateStore(&*argIt, alloca);
            (*namedValues_.rbegin())[lam->params[i].first] =
                VarSlot{alloca, argIt->getType(), ty && i < ty->paramTypes.size() ? ty->paramTypes[i] : types::en()};
        }
        genBlock(lam->body.get(), false);
        if (!builder_->GetInsertBlock()->hasTerminator()) {
            emitAllDefers();
            if (retTy->isVoidTy()) builder_->CreateRetVoid();
            else builder_->CreateRet(llvm::Constant::getNullValue(retTy));
        }
        popScope(false);

        namedValues_ = std::move(savedVars);
        deferScopes_ = std::move(savedDefers);
        builder_->SetInsertPoint(savedBB);
        return lamFn;
    }

    return nullptr;
}

std::string CodeGen::emitIRString() const {
    std::string out;
    llvm::raw_string_ostream os(out);
    module_->print(os, nullptr);
    return os.str();
}

bool CodeGen::emitIRFile(const std::string& path, std::string& errOut) const {
    std::error_code ec;
    llvm::raw_fd_ostream os(path, ec, llvm::sys::fs::OF_Text);
    if (ec) {
        errOut = ec.message();
        return false;
    }
    module_->print(os, nullptr);
    return true;
}

bool CodeGen::emitObjectFile(const std::string& path, std::string& errOut) const {
    if (!targetMachine_) {
        errOut = "TargetMachine not initialized";
        return false;
    }

    std::error_code ec;
    llvm::raw_fd_ostream dest(path, ec, llvm::sys::fs::OF_None);
    if (ec) {
        errOut = "Could not open object output file: " + ec.message();
        return false;
    }

    llvm::legacy::PassManager pass;
    if (targetMachine_->addPassesToEmitFile(pass, dest, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        errOut = "TargetMachine cannot emit object file";
        return false;
    }
    pass.run(*module_);
    dest.flush();
    return true;
}

void CodeGen::optimize(OptLevel level, bool enableIyalPasses) {
    if (level == OptLevel::O0 && !enableIyalPasses) {
        return;
    }

    llvm::LoopAnalysisManager LAM;
    llvm::FunctionAnalysisManager FAM;
    llvm::CGSCCAnalysisManager CGAM;
    llvm::ModuleAnalysisManager MAM;

    llvm::PassBuilder PB(targetMachine_.get());
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

    llvm::ModulePassManager MPM;
    if (enableIyalPasses) {
        MPM.addPass(IyalPerformanceHintPass());
        MPM.addPass(llvm::createModuleToFunctionPassAdaptor(IyalEmptySeiEliminationPass()));
    }

    if (level != OptLevel::O0) {
        llvm::OptimizationLevel llvmLvl = llvm::OptimizationLevel::O1;
        switch (level) {
            case OptLevel::O0: llvmLvl = llvm::OptimizationLevel::O0; break;
            case OptLevel::O1: llvmLvl = llvm::OptimizationLevel::O1; break;
            case OptLevel::O2: llvmLvl = llvm::OptimizationLevel::O2; break;
            case OptLevel::O3: llvmLvl = llvm::OptimizationLevel::O3; break;
        }
        MPM.addPass(PB.buildPerModuleDefaultPipeline(llvmLvl));
    }

    MPM.run(*module_, MAM);
}

} // namespace iyal
