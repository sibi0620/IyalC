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
    module_->setTargetTriple(llvm::Triple(llvm::sys::getDefaultTargetTriple()));
}

CodeGen::~CodeGen() = default;

void CodeGen::pushScope() { namedValues_.emplace_back(); }
void CodeGen::popScope() {
    if (!namedValues_.empty()) namedValues_.pop_back();
}

CodeGen::VarSlot* CodeGen::lookupVar(const std::string& name) {
    for (auto it = namedValues_.rbegin(); it != namedValues_.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) return &found->second;
    }
    return nullptr;
}

llvm::AllocaInst* CodeGen::createEntryAlloca(llvm::Function* fn, llvm::Type* ty, const std::string& name) {
    llvm::IRBuilder<> tmp(&fn->getEntryBlock(), fn->getEntryBlock().begin());
    return tmp.CreateAlloca(ty, nullptr, name);
}

llvm::Type* CodeGen::toLLVMType(const TypePtr& type) {
    if (!type) return llvm::Type::getVoidTy(*ctx_);
    switch (type->kind) {
        case TypeKind::EN:
        case TypeKind::UEN:
        case TypeKind::ALAVU:
        case TypeKind::UALAVU:
        case TypeKind::ENUM:
            return llvm::Type::getInt64Ty(*ctx_);
        case TypeKind::THASAM:
            return llvm::Type::getDoubleTy(*ctx_);
        case TypeKind::EZHUTHU:
            return llvm::Type::getInt8Ty(*ctx_);
        case TypeKind::BOOLIUM:
            return llvm::Type::getInt1Ty(*ctx_);
        case TypeKind::ONRUMILLAI:
            return llvm::Type::getVoidTy(*ctx_);
        case TypeKind::SORGAL:
        case TypeKind::POINTER:
        case TypeKind::NULL_TYPE:
            return llvm::PointerType::get(*ctx_, 0);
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

void CodeGen::declareFunction(const FuncDecl* fn, const std::string& mangledName, const TypePtr& ownerClass) {
    std::vector<llvm::Type*> paramTys;
    if (ownerClass) {
        paramTys.push_back(llvm::PointerType::get(*ctx_, 0)); // suya: *ClassName
    }
    for (const auto& p : fn->params) {
        // Resolve via semantic analyzer or TypeNode
        TypePtr pt = nullptr;
        if (auto* prim = dynamic_cast<const PrimitiveTypeNode*>(p.type.get())) {
            switch (prim->kind) {
                case TokenKind::KW_EN: pt = types::en(); break;
                case TokenKind::KW_UEN: pt = types::uen(); break;
                case TokenKind::KW_THASAM: pt = types::thasam(); break;
                case TokenKind::KW_EZHUTHU: pt = types::ezhuthu(); break;
                case TokenKind::KW_SORGAL: pt = types::sorgal(); break;
                case TokenKind::KW_ALAVU: pt = types::alavu(); break;
                case TokenKind::KW_UALAVU: pt = types::ualavu(); break;
                case TokenKind::KW_BOOLIUM: pt = types::boolium(); break;
                default: pt = types::en(); break;
            }
        } else if (auto* named = dynamic_cast<const NamedTypeNode*>(p.type.get())) {
            pt = sema_.lookupType(named->name);
        } else if (dynamic_cast<const PointerTypeNode*>(p.type.get())) {
            pt = types::pointer(types::en());
        }
        paramTys.push_back(toLLVMType(pt ? pt : types::en()));
    }

    llvm::Type* retTy = llvm::Type::getVoidTy(*ctx_);
    if (fn->returnType) {
        if (auto* prim = dynamic_cast<const PrimitiveTypeNode*>(fn->returnType.get())) {
            switch (prim->kind) {
                case TokenKind::KW_EN: retTy = llvm::Type::getInt64Ty(*ctx_); break;
                case TokenKind::KW_UEN: retTy = llvm::Type::getInt64Ty(*ctx_); break;
                case TokenKind::KW_THASAM: retTy = llvm::Type::getDoubleTy(*ctx_); break;
                case TokenKind::KW_EZHUTHU: retTy = llvm::Type::getInt8Ty(*ctx_); break;
                case TokenKind::KW_SORGAL: retTy = llvm::PointerType::get(*ctx_, 0); break;
                case TokenKind::KW_ALAVU: retTy = llvm::Type::getInt64Ty(*ctx_); break;
                case TokenKind::KW_UALAVU: retTy = llvm::Type::getInt64Ty(*ctx_); break;
                case TokenKind::KW_BOOLIUM: retTy = llvm::Type::getInt1Ty(*ctx_); break;
                default: retTy = llvm::Type::getVoidTy(*ctx_); break;
            }
        } else if (auto* named = dynamic_cast<const NamedTypeNode*>(fn->returnType.get())) {
            retTy = toLLVMType(sema_.lookupType(named->name));
        } else if (dynamic_cast<const PointerTypeNode*>(fn->returnType.get())) {
            retTy = llvm::PointerType::get(*ctx_, 0);
        }
    }

    auto* fnType = llvm::FunctionType::get(retTy, paramTys, false);
    llvm::Function::Create(fnType, llvm::Function::ExternalLinkage, mangledName, module_.get());
}

void CodeGen::declareExtern(const ExternDecl* ext) {
    std::vector<llvm::Type*> paramTys;
    for (const auto& p : ext->params) {
        if (auto* prim = dynamic_cast<const PrimitiveTypeNode*>(p.type.get())) {
            switch (prim->kind) {
                case TokenKind::KW_EN:
                case TokenKind::KW_UEN:
                case TokenKind::KW_ALAVU:
                case TokenKind::KW_UALAVU:
                    paramTys.push_back(llvm::Type::getInt64Ty(*ctx_)); break;
                case TokenKind::KW_THASAM:
                    paramTys.push_back(llvm::Type::getDoubleTy(*ctx_)); break;
                case TokenKind::KW_EZHUTHU:
                    paramTys.push_back(llvm::Type::getInt8Ty(*ctx_)); break;
                case TokenKind::KW_BOOLIUM:
                    paramTys.push_back(llvm::Type::getInt1Ty(*ctx_)); break;
                case TokenKind::KW_SORGAL:
                    paramTys.push_back(llvm::PointerType::get(*ctx_, 0)); break;
                default:
                    paramTys.push_back(llvm::Type::getInt64Ty(*ctx_)); break;
            }
        } else {
            paramTys.push_back(llvm::PointerType::get(*ctx_, 0));
        }
    }
    llvm::Type* retTy = llvm::Type::getVoidTy(*ctx_);
    if (ext->returnType) {
        if (auto* prim = dynamic_cast<const PrimitiveTypeNode*>(ext->returnType.get())) {
            switch (prim->kind) {
                case TokenKind::KW_EN:
                case TokenKind::KW_UEN:
                case TokenKind::KW_ALAVU:
                case TokenKind::KW_UALAVU:
                    retTy = llvm::Type::getInt64Ty(*ctx_); break;
                case TokenKind::KW_THASAM:
                    retTy = llvm::Type::getDoubleTy(*ctx_); break;
                case TokenKind::KW_EZHUTHU:
                    retTy = llvm::Type::getInt8Ty(*ctx_); break;
                case TokenKind::KW_BOOLIUM:
                    retTy = llvm::Type::getInt1Ty(*ctx_); break;
                case TokenKind::KW_SORGAL:
                    retTy = llvm::PointerType::get(*ctx_, 0); break;
                default:
                    retTy = llvm::Type::getVoidTy(*ctx_); break;
            }
        } else {
            retTy = llvm::PointerType::get(*ctx_, 0);
        }
    }
    auto* fnType = llvm::FunctionType::get(retTy, paramTys, ext->isVariadic);
    llvm::Function::Create(fnType, llvm::Function::ExternalLinkage, ext->name, module_.get());
}

bool CodeGen::generate(const Program& program) {
    errors_.clear();
    namedValues_.clear();
    pushScope();

    // Pass 1: register types & declare functions
    for (const auto& decl : program.declarations) {
        registerTypeDecl(decl.get());
        if (auto* fn = dynamic_cast<const FuncDecl*>(decl.get())) {
            std::string irName = (fn->name == "thodakkam") ? "__iyal_thodakkam" : fn->name;
            declareFunction(fn, irName);
        } else if (auto* ext = dynamic_cast<const ExternDecl*>(decl.get())) {
            declareExtern(ext);
        } else if (auto* cls = dynamic_cast<const ClassDecl*>(decl.get())) {
            TypePtr clsTy = sema_.lookupType(cls->name);
            for (const auto& m : cls->methods) {
                declareFunction(m.get(), cls->name + "__" + m->name, clsTy);
            }
        }
    }

    // Pass 2: generate function bodies
    for (const auto& decl : program.declarations) {
        genTopLevel(decl.get());
    }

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
        std::string irName = (fn->name == "thodakkam") ? "__iyal_thodakkam" : fn->name;
        genFunc(fn, irName);
    } else if (auto* cls = dynamic_cast<const ClassDecl*>(stmt)) {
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

    for (size_t i = 0; i < fn->params.size(); ++i, ++argIt) {
        const auto& p = fn->params[i];
        argIt->setName(p.name);
        llvm::AllocaInst* alloca = createEntryAlloca(llvmFn, argIt->getType(), p.name);
        builder_->CreateStore(&*argIt, alloca);
        TypePtr pt = nullptr;
        if (auto* named = dynamic_cast<const NamedTypeNode*>(p.type.get())) {
            pt = sema_.lookupType(named->name);
        }
        (*namedValues_.rbegin())[p.name] = VarSlot{alloca, argIt->getType(), pt};
    }

    genBlock(fn->body.get(), false);

    if (!builder_->GetInsertBlock()->hasTerminator()) {
        if (llvmFn->getReturnType()->isVoidTy()) {
            builder_->CreateRetVoid();
        } else {
            builder_->CreateRet(llvm::Constant::getNullValue(llvmFn->getReturnType()));
        }
    }

    popScope();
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
    std::vector<llvm::Type*> paramTys;
    paramTys.push_back(llvm::PointerType::get(*ctx_, 0)); // suya
    for (size_t i = 0; i < ctor.params.size(); ++i) {
        TypePtr pt = clsTy->constructorTypes[index]->paramTypes[i];
        paramTys.push_back(toLLVMType(pt));
    }
    auto* fnType = llvm::FunctionType::get(llvm::Type::getVoidTy(*ctx_), paramTys, false);
    auto* llvmFn = llvm::Function::Create(fnType, llvm::Function::ExternalLinkage, ctorName, module_.get());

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
    } else if (auto* ifs = dynamic_cast<const IfStmt*>(stmt)) {
        genIf(ifs);
    } else if (auto* ws = dynamic_cast<const WhileSeiStmt*>(stmt)) {
        genWhileSei(ws);
    } else if (auto* ls = dynamic_cast<const LoopStmt*>(stmt)) {
        genLoop(ls);
    } else if (auto* fs = dynamic_cast<const ForStmt*>(stmt)) {
        genFor(fs);
    } else if (auto* fes = dynamic_cast<const ForeachStmt*>(stmt)) {
        genForeach(fes);
    } else if (auto* ms = dynamic_cast<const MatchStmt*>(stmt)) {
        genMatch(ms);
    } else if (auto* rs = dynamic_cast<const ReturnStmt*>(stmt)) {
        if (rs->value) {
            llvm::Value* v = genExpr(rs->value.get());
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
    if (val && ptr) {
        builder_->CreateStore(val, ptr);
    }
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

void CodeGen::genWhileSei(const WhileSeiStmt* stmt) {
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    llvm::BasicBlock* condBB = llvm::BasicBlock::Create(*ctx_, "varai.cond", fn);
    llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(*ctx_, "varai.body", fn);
    llvm::BasicBlock* seiBB = llvm::BasicBlock::Create(*ctx_, "varai.sei", fn);
    llvm::BasicBlock* afterBB = llvm::BasicBlock::Create(*ctx_, "varai.after", fn);

    builder_->CreateBr(condBB);
    builder_->SetInsertPoint(condBB);
    llvm::Value* condVal = genExpr(stmt->condition.get());
    builder_->CreateCondBr(condVal, bodyBB, seiBB);

    builder_->SetInsertPoint(bodyBB);
    loopStack_.push_back({condBB, afterBB}); // break skips sei; continue jumps to condBB
    genBlock(stmt->body.get(), true);
    loopStack_.pop_back();
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(condBB);

    // Fixed rule: sei { ... } executes once when condition is false
    builder_->SetInsertPoint(seiBB);
    genBlock(stmt->seiBody.get(), true);
    if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(afterBB);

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
    if (!collTy || collTy->kind != TypeKind::ARRAY) return;

    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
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
    llvm::Value* scr = genExpr(stmt->scrutinee.get());
    llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(*ctx_, "poruthu.merge", fn);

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
        return slot->alloca;
    }
    if (dynamic_cast<const ThisExpr*>(expr)) {
        VarSlot* slot = lookupVar("suya");
        if (!slot) return nullptr;
        if (outType) *outType = slot->iyalType;
        return slot->alloca;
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
        return llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_), i->value);
    }
    if (auto* f = dynamic_cast<const FloatLitExpr*>(expr)) {
        return llvm::ConstantFP::get(llvm::Type::getDoubleTy(*ctx_), f->value);
    }
    if (auto* c = dynamic_cast<const CharLitExpr*>(expr)) {
        return llvm::ConstantInt::get(llvm::Type::getInt8Ty(*ctx_), static_cast<uint8_t>(c->value));
    }
    if (auto* s = dynamic_cast<const StringLitExpr*>(expr)) {
        return builder_->CreateGlobalString(s->value, "str");
    }
    if (auto* b = dynamic_cast<const BoolLitExpr*>(expr)) {
        return llvm::ConstantInt::get(llvm::Type::getInt1Ty(*ctx_), b->value ? 1 : 0);
    }
    if (dynamic_cast<const NullLitExpr*>(expr)) {
        return llvm::ConstantPointerNull::get(llvm::PointerType::get(*ctx_, 0));
    }
    if (dynamic_cast<const ThisExpr*>(expr)) {
        VarSlot* slot = lookupVar("suya");
        return slot ? builder_->CreateLoad(slot->llvmType, slot->alloca) : nullptr;
    }
    if (auto* id = dynamic_cast<const IdentExpr*>(expr)) {
        VarSlot* slot = lookupVar(id->name);
        if (!slot) return nullptr;
        return builder_->CreateLoad(slot->llvmType, slot->alloca, id->name);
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
        if (un->op == TokenKind::BANG) return builder_->CreateNot(v);
        if (un->op == TokenKind::MINUS) {
            return ty->kind == TypeKind::THASAM ? builder_->CreateFNeg(v) : builder_->CreateNeg(v);
        }
    }
    if (auto* bin = dynamic_cast<const BinaryExpr*>(expr)) {
        llvm::Value* l = genExpr(bin->lhs.get());
        llvm::Value* r = genExpr(bin->rhs.get());
        TypePtr lTy = sema_.getExprType(bin->lhs.get());
        bool isFloat = lTy->kind == TypeKind::THASAM;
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
            case TokenKind::AMP_AMP: return builder_->CreateAnd(l, r);
            case TokenKind::PIPE_PIPE: return builder_->CreateOr(l, r);
            default: break;
        }
    }
    if (auto* cast = dynamic_cast<const CastExpr*>(expr)) {
        llvm::Value* v = genExpr(cast->expr.get());
        TypePtr srcTy = sema_.getExprType(cast->expr.get());
        llvm::Type* dstLLVM = toLLVMType(ty);
        if (srcTy->isInteger() && ty->kind == TypeKind::THASAM) {
            return srcTy->isUnsigned() ? builder_->CreateUIToFP(v, dstLLVM) : builder_->CreateSIToFP(v, dstLLVM);
        }
        if (srcTy->kind == TypeKind::THASAM && ty->isInteger()) {
            return ty->isUnsigned() ? builder_->CreateFPToUI(v, dstLLVM) : builder_->CreateFPToSI(v, dstLLVM);
        }
        if (srcTy->isInteger() && ty->isInteger()) {
            return builder_->CreateIntCast(v, dstLLVM, !srcTy->isUnsigned());
        }
        return builder_->CreateBitOrPointerCast(v, dstLLVM);
    }
    if (auto* mem = dynamic_cast<const MemberExpr*>(expr)) {
        TypePtr objTy = sema_.getExprType(mem->object.get());
        if (objTy->kind == TypeKind::ENUM) {
            return llvm::ConstantInt::get(llvm::Type::getInt64Ty(*ctx_),
                                          objTy->enumVariants.at(mem->member));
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
        // Class constructor call: ClassName(args...)
        if (auto* id = dynamic_cast<const IdentExpr*>(call->callee.get())) {
            if (ty && ty->kind == TypeKind::CLASS) {
                llvm::Function* fn = builder_->GetInsertBlock()->getParent();
                llvm::Type* clsLLVM = toLLVMType(ty);
                llvm::AllocaInst* tmp = createEntryAlloca(fn, clsLLVM, id->name + ".obj");
                llvm::Function* ctorFn = module_->getFunction(id->name + "__uruvakku_0");
                if (ctorFn) {
                    std::vector<llvm::Value*> args{tmp};
                    for (const auto& a : call->args) args.push_back(genExpr(a.get()));
                    builder_->CreateCall(ctorFn, args);
                }
                return builder_->CreateLoad(clsLLVM, tmp);
            }
            llvm::Function* calleeFn = module_->getFunction(id->name);
            if (!calleeFn) return nullptr;
            std::vector<llvm::Value*> args;
            for (const auto& a : call->args) args.push_back(genExpr(a.get()));
            return builder_->CreateCall(calleeFn, args);
        }
        // Class method call: obj.method(args...)
        if (auto* mem = dynamic_cast<const MemberExpr*>(call->callee.get())) {
            TypePtr objTy = sema_.getExprType(mem->object.get());
            TypePtr baseTy = (objTy->kind == TypeKind::POINTER) ? objTy->elementType : objTy;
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
    std::string lookupErr;
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(module_->getTargetTriple(), lookupErr);
    if (!target) {
        errOut = "Target lookup failed: " + lookupErr;
        return false;
    }

    llvm::TargetOptions opt;
    auto* targetMachine = target->createTargetMachine(
        module_->getTargetTriple(), "generic", "", opt, llvm::Reloc::PIC_);
    module_->setDataLayout(targetMachine->createDataLayout());

    std::error_code ec;
    llvm::raw_fd_ostream dest(path, ec, llvm::sys::fs::OF_None);
    if (ec) {
        errOut = "Could not open object output file: " + ec.message();
        return false;
    }

    llvm::legacy::PassManager pass;
    if (targetMachine->addPassesToEmitFile(pass, dest, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        errOut = "TargetMachine cannot emit object file";
        return false;
    }
    pass.run(*module_);
    dest.flush();
    return true;
}

void CodeGen::optimize(OptLevel level, bool enableIyalPasses) {
    llvm::LoopAnalysisManager LAM;
    llvm::FunctionAnalysisManager FAM;
    llvm::CGSCCAnalysisManager CGAM;
    llvm::ModuleAnalysisManager MAM;

    llvm::PassBuilder PB;
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

    if (enableIyalPasses) {
        llvm::ModulePassManager iyalMPM;
        iyalMPM.addPass(llvm::createModuleToFunctionPassAdaptor(IyalEmptySeiEliminationPass()));
        iyalMPM.run(*module_, MAM);
    }

    if (level == OptLevel::O0) {
        return;
    }

    llvm::OptimizationLevel llvmLvl = llvm::OptimizationLevel::O0;
    switch (level) {
        case OptLevel::O0: llvmLvl = llvm::OptimizationLevel::O0; break;
        case OptLevel::O1: llvmLvl = llvm::OptimizationLevel::O1; break;
        case OptLevel::O2: llvmLvl = llvm::OptimizationLevel::O2; break;
        case OptLevel::O3: llvmLvl = llvm::OptimizationLevel::O3; break;
    }

    llvm::ModulePassManager MPM = PB.buildPerModuleDefaultPipeline(llvmLvl);
    MPM.run(*module_, MAM);
}

} // namespace iyal
