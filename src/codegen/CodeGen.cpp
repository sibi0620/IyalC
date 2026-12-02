#include "codegen/CodeGen.hpp"
#include "codegen/IyalPasses.hpp"

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/ExecutionEngine/Orc/Core.h>
#include <llvm/ExecutionEngine/Orc/ExecutionUtils.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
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

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

extern "C" {
int32_t iyal_net_init(void);
int32_t iyal_net_close(int64_t sock);
int32_t iyal_net_bind_ipv4(int64_t sock, uint32_t ip_net_order, uint16_t port_net_order);
int32_t iyal_net_connect_ipv4(int64_t sock, uint32_t ip_net_order, uint16_t port_net_order);
int64_t iyal_net_accept(int64_t sock);
int64_t iyal_thread_spawn_raw(void* fn_ptr, void* env_ptr);
int32_t iyal_thread_join(int64_t handle);
void iyal_sleep_ms(int64_t ms);
void* iyal_mutex_new(void);
void iyal_mutex_lock(void* m);
void iyal_mutex_unlock(void* m);
void iyal_mutex_free(void* m);
void* iyal_cond_new(void);
void iyal_cond_wait(void* c, void* m);
void iyal_cond_signal(void* c);
void iyal_cond_broadcast(void* c);
void iyal_cond_free(void* c);
int32_t iyal_fs_exists(const char* path);
int32_t iyal_fs_is_dir(const char* path);
int32_t iyal_fs_mkdir(const char* path);
int32_t iyal_fs_remove(const char* path);
char* iyal_fs_read_file(const char* path, int64_t* out_len);
int32_t iyal_fs_write_file(const char* path, const char* data, int64_t len, int32_t append);
char* iyal_fs_list_dir(const char* path);
}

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

void CodeGen::emitScopeDefers(const std::vector<CleanupItem>& defers, llvm::Value* skipObjPtr) {
    for (auto it = defers.rbegin(); it != defers.rend(); ++it) {
        if (builder_->GetInsertBlock()->hasTerminator()) break;
        if (it->deferStmt) {
            genStmt(it->deferStmt);
        } else if (it->dtorFn && it->objPtr && it->objPtr != skipObjPtr) {
            builder_->CreateCall(it->dtorFn, {it->objPtr});
        }
    }
}

void CodeGen::emitAllDefers(llvm::Value* skipObjPtr) {
    for (size_t i = deferScopes_.size(); i > 0; --i) {
        auto defers = deferScopes_[i - 1];
        emitScopeDefers(defers, skipObjPtr);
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

llvm::Function* CodeGen::getMallocFn() {
    if (llvm::Function* fn = module_->getFunction("malloc")) return fn;
    auto* mTy = llvm::FunctionType::get(ptrTy_, {i64Ty_}, false);
    return llvm::Function::Create(mTy, llvm::Function::ExternalLinkage, "malloc", module_.get());
}

llvm::Function* CodeGen::getSnprintfFn() {
    if (llvm::Function* fn = module_->getFunction("snprintf")) return fn;
    auto* fnTy = llvm::FunctionType::get(i32Ty_, {ptrTy_, i64Ty_, ptrTy_}, true);
    return llvm::Function::Create(fnTy, llvm::Function::ExternalLinkage, "snprintf", module_.get());
}

llvm::Value* CodeGen::emitSorgalConcat(llvm::Value* lhs, llvm::Value* rhs) {
    llvm::Value* lPtr = builder_->CreateExtractValue(lhs, 0, "l.ptr");
    llvm::Value* lLen = builder_->CreateExtractValue(lhs, 1, "l.len");
    llvm::Value* rPtr = builder_->CreateExtractValue(rhs, 0, "r.ptr");
    llvm::Value* rLen = builder_->CreateExtractValue(rhs, 1, "r.len");
    llvm::Value* totalLen = builder_->CreateAdd(lLen, rLen, "cat.len");
    llvm::Value* allocLen = builder_->CreateAdd(totalLen, llvm::ConstantInt::get(i64Ty_, 1));
    llvm::Value* outPtr = builder_->CreateCall(getMallocFn(), {allocLen}, "cat.buf");
    builder_->CreateMemCpy(outPtr, llvm::Align(1), lPtr, llvm::Align(1), lLen);
    llvm::Value* dst2 = builder_->CreateGEP(i8Ty_, outPtr, lLen);
    builder_->CreateMemCpy(dst2, llvm::Align(1), rPtr, llvm::Align(1), rLen);
    builder_->CreateStore(llvm::ConstantInt::get(i8Ty_, 0),
                          builder_->CreateGEP(i8Ty_, outPtr, totalLen));
    return packSorgal(outPtr, totalLen);
}

std::pair<llvm::Value*, llvm::Value*> CodeGen::formatExprToSorgalParts(const Expr* e) {
    TypePtr eTy = sema_.getExprType(e);
    llvm::Value* ev = genExpr(e);
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();

    if (eTy->kind == TypeKind::SORGAL) {
        return {builder_->CreateExtractValue(ev, 0, "ip.ptr"),
                builder_->CreateExtractValue(ev, 1, "ip.len")};
    }
    if (eTy->kind == TypeKind::EZHUTHU) {
        llvm::AllocaInst* buf = createEntryAlloca(fn, llvm::ArrayType::get(i8Ty_, 1), "ip.ch");
        builder_->CreateStore(ev, buf);
        return {buf, llvm::ConstantInt::get(i64Ty_, 1)};
    }
    if (eTy->kind == TypeKind::BOOLIUM) {
        llvm::Value* tPtr = builder_->CreateGlobalString("aam", "ip.true");
        llvm::Value* fPtr = builder_->CreateGlobalString("illai", "ip.false");
        llvm::Value* ptrVal = builder_->CreateSelect(ev, tPtr, fPtr, "ip.bptr");
        llvm::Value* lenVal = builder_->CreateSelect(
            ev, llvm::ConstantInt::get(i64Ty_, 3), llvm::ConstantInt::get(i64Ty_, 5), "ip.blen");
        return {ptrVal, lenVal};
    }
    if (eTy->isInteger()) {
        llvm::AllocaInst* buf = createEntryAlloca(fn, llvm::ArrayType::get(i8Ty_, 32), "ip.ibuf");
        llvm::Value* v64 = (ev->getType() == i64Ty_)
                               ? ev
                               : builder_->CreateIntCast(ev, i64Ty_, !eTy->isUnsigned());
        llvm::Value* fmt = builder_->CreateGlobalString(eTy->isUnsigned() ? "%llu" : "%lld", "ip.ifmt");
        llvm::Value* n32 = builder_->CreateCall(
            getSnprintfFn(), {buf, llvm::ConstantInt::get(i64Ty_, 32), fmt, v64});
        llvm::Value* n64 = builder_->CreateSExt(n32, i64Ty_);
        return {buf, n64};
    }
    if (eTy->isFloat()) {
        llvm::AllocaInst* buf = createEntryAlloca(fn, llvm::ArrayType::get(i8Ty_, 64), "ip.fbuf");
        llvm::Value* v64 = (ev->getType() == f64Ty_) ? ev : builder_->CreateFPExt(ev, f64Ty_);
        llvm::Value* fmt = builder_->CreateGlobalString("%g", "ip.ffmt");
        llvm::Value* n32 = builder_->CreateCall(
            getSnprintfFn(), {buf, llvm::ConstantInt::get(i64Ty_, 64), fmt, v64});
        llvm::Value* n64 = builder_->CreateSExt(n32, i64Ty_);
        return {buf, n64};
    }
    llvm::AllocaInst* buf = createEntryAlloca(fn, llvm::ArrayType::get(i8Ty_, 32), "ip.pbuf");
    llvm::Value* fmt = builder_->CreateGlobalString("%p", "ip.pfmt");
    llvm::Value* n32 = builder_->CreateCall(
        getSnprintfFn(), {buf, llvm::ConstantInt::get(i64Ty_, 32), fmt, ev});
    llvm::Value* n64 = builder_->CreateSExt(n32, i64Ty_);
    return {buf, n64};
}

llvm::StructType* CodeGen::getSliceType() {
    if (!sliceStructType_) {
        sliceStructType_ = llvm::StructType::create(*ctx_, {ptrTy_, i64Ty_}, "iyal.slice");
    }
    return sliceStructType_;
}

llvm::Value* CodeGen::packSlice(llvm::Value* ptrVal, llvm::Value* lenVal) {
    llvm::Value* agg = llvm::UndefValue::get(getSliceType());
    agg = builder_->CreateInsertValue(agg, ptrVal, 0);
    agg = builder_->CreateInsertValue(agg, lenVal, 1);
    return agg;
}

llvm::StructType* CodeGen::getClosureType() {
    if (!closureStructType_) {
        closureStructType_ = llvm::StructType::create(*ctx_, {ptrTy_, ptrTy_}, "iyal.closure");
    }
    return closureStructType_;
}

llvm::Value* CodeGen::packClosure(llvm::Value* fnPtr, llvm::Value* envPtr) {
    llvm::Value* agg = llvm::UndefValue::get(getClosureType());
    agg = builder_->CreateInsertValue(agg, fnPtr, 0);
    agg = builder_->CreateInsertValue(agg, envPtr, 1);
    return agg;
}

llvm::Function* CodeGen::getOrCreateFnThunk(llvm::Function* rawFn) {
    std::string key = rawFn->getName().str();
    if (auto it = fnThunkCache_.find(key); it != fnThunkCache_.end()) {
        return it->second;
    }
    auto* rawTy = rawFn->getFunctionType();
    std::vector<llvm::Type*> thunkParams{ptrTy_};
    for (unsigned i = 0; i < rawTy->getNumParams(); ++i) {
        thunkParams.push_back(rawTy->getParamType(i));
    }
    auto* thunkTy = llvm::FunctionType::get(rawTy->getReturnType(), thunkParams, rawTy->isVarArg());
    auto* thunkFn = llvm::Function::Create(
        thunkTy, llvm::Function::InternalLinkage, "__iyal_thunk_" + key, module_.get());

    llvm::BasicBlock* savedBB = builder_->GetInsertBlock();
    llvm::DebugLoc savedLoc = builder_->getCurrentDebugLocation();
    builder_->SetCurrentDebugLocation(llvm::DebugLoc());
    auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", thunkFn);
    builder_->SetInsertPoint(entry);
    std::vector<llvm::Value*> callArgs;
    auto argIt = thunkFn->arg_begin();
    ++argIt; // skip unused __env
    for (; argIt != thunkFn->arg_end(); ++argIt) {
        callArgs.push_back(&*argIt);
    }
    llvm::Value* callRes = builder_->CreateCall(rawFn, callArgs);
    if (rawTy->getReturnType()->isVoidTy()) {
        builder_->CreateRetVoid();
    } else {
        builder_->CreateRet(callRes);
    }
    if (savedBB) builder_->SetInsertPoint(savedBB);
    builder_->SetCurrentDebugLocation(savedLoc);
    fnThunkCache_[key] = thunkFn;
    return thunkFn;
}

llvm::Value* CodeGen::emitClosureCall(llvm::Value* closureVal, const TypePtr& fnType,
                                      const std::vector<const Expr*>& argExprs) {
    llvm::Value* fnPtr = builder_->CreateExtractValue(closureVal, 0, "closure.fn");
    llvm::Value* envPtr = builder_->CreateExtractValue(closureVal, 1, "closure.env");
    std::vector<llvm::Type*> pTys{ptrTy_};
    for (const auto& pt : fnType->paramTypes) pTys.push_back(toLLVMType(pt));
    auto* fnTy = llvm::FunctionType::get(toLLVMType(fnType->returnType), pTys, false);

    std::vector<llvm::Value*> args{envPtr};
    for (size_t i = 0; i < argExprs.size(); ++i) {
        llvm::Value* av = genExpr(argExprs[i]);
        if (i + 1 < pTys.size()) {
            TypePtr dstParamTy = (i < fnType->paramTypes.size()) ? fnType->paramTypes[i] : nullptr;
            av = coerceValue(av, sema_.getExprType(argExprs[i]), pTys[i + 1], argExprs[i], dstParamTy);
        }
        args.push_back(av);
    }
    return builder_->CreateCall(fnTy, fnPtr, args);
}

llvm::StructType* CodeGen::getTraitObjType() {
    if (!traitObjStructType_) {
        traitObjStructType_ = llvm::StructType::create(*ctx_, {ptrTy_, ptrTy_}, "iyal.traitobj");
    }
    return traitObjStructType_;
}

llvm::Value* CodeGen::packTraitObj(llvm::Value* dataPtr, llvm::Value* vtablePtr) {
    llvm::Value* agg = llvm::UndefValue::get(getTraitObjType());
    agg = builder_->CreateInsertValue(agg, dataPtr, 0);
    agg = builder_->CreateInsertValue(agg, vtablePtr, 1);
    return agg;
}

llvm::GlobalVariable* CodeGen::getOrCreateVTable(const TypePtr& clsTy, const TypePtr& ifaceTy) {
    std::string key = clsTy->name + "__" + ifaceTy->name;
    if (auto it = vtableCache_.find(key); it != vtableCache_.end()) {
        return it->second;
    }
    std::vector<std::string> methodNames;
    methodNames.reserve(ifaceTy->methods.size());
    for (const auto& kv : ifaceTy->methods) methodNames.push_back(kv.first);
    std::sort(methodNames.begin(), methodNames.end());

    std::vector<llvm::Constant*> entries;
    for (const auto& mName : methodNames) {
        llvm::Function* mFn = module_->getFunction(clsTy->name + "__" + mName);
        entries.push_back(mFn ? static_cast<llvm::Constant*>(mFn)
                              : static_cast<llvm::Constant*>(llvm::ConstantPointerNull::get(ptrTy_)));
    }
    auto* arrTy = llvm::ArrayType::get(ptrTy_, entries.size());
    auto* init = llvm::ConstantArray::get(arrTy, entries);
    auto* gv = new llvm::GlobalVariable(
        *module_, arrTy, true, llvm::GlobalValue::InternalLinkage, init, "__vtable_" + key);
    vtableCache_[key] = gv;
    return gv;
}

std::vector<const Expr*> CodeGen::getEffectiveCallArgs(const CallExpr* call) const {
    const auto& resolved = sema_.getResolvedCallArgs(call);
    if (!resolved.empty()) return resolved;
    std::vector<const Expr*> out;
    out.reserve(call->args.size());
    for (const auto& a : call->args) out.push_back(a.get());
    return out;
}

void CodeGen::appendCallArgs(std::vector<llvm::Value*>& args, const CallExpr* call,
                             llvm::FunctionType* fnTy, size_t paramOffset, bool isExt,
                             const TypePtr& calleeIyalFnTy) {
    auto effArgs = getEffectiveCallArgs(call);
    for (size_t ai = 0; ai < effArgs.size(); ++ai) {
        const Expr* a = effArgs[ai];
        llvm::Value* av = genExpr(a);
        TypePtr aTy = sema_.getExprType(a);
        if (isExt && aTy->kind == TypeKind::SORGAL) {
            av = builder_->CreateExtractValue(av, 0, "cstr");
        } else if (ai + paramOffset < fnTy->getNumParams()) {
            TypePtr dstParamTy = (calleeIyalFnTy && ai < calleeIyalFnTy->paramTypes.size())
                                     ? calleeIyalFnTy->paramTypes[ai]
                                     : nullptr;
            av = coerceValue(av, aTy, fnTy->getParamType(ai + paramOffset), a, dstParamTy);
        }
        args.push_back(av);
    }
}

llvm::Value* CodeGen::coerceValue(llvm::Value* val, const TypePtr& srcTy, llvm::Type* dstLLVM,
                                  const Expr* srcExpr, const TypePtr& dstTy) {
    if (dstLLVM == getSliceType() && srcTy && srcTy->kind == TypeKind::ARRAY) {
        llvm::Value* arrPtr = srcExpr ? genLValuePtr(srcExpr) : nullptr;
        if (!arrPtr && val) {
            llvm::Function* fn = builder_->GetInsertBlock()->getParent();
            llvm::AllocaInst* tmp = createEntryAlloca(fn, val->getType(), "arr.slice.tmp");
            builder_->CreateStore(val, tmp);
            arrPtr = tmp;
        }
        return arrPtr ? packSlice(arrPtr, llvm::ConstantInt::get(i64Ty_, srcTy->arraySize)) : val;
    }
    if (dstTy && dstTy->kind == TypeKind::INTERFACE && srcTy && srcTy->kind != TypeKind::INTERFACE) {
        TypePtr clsTy = (srcTy->kind == TypeKind::POINTER && srcTy->elementType) ? srcTy->elementType : srcTy;
        if (clsTy && clsTy->kind == TypeKind::CLASS) {
            llvm::Value* dataPtr = val;
            if (srcTy->kind != TypeKind::POINTER) {
                llvm::Type* clsLLVM = toLLVMType(clsTy);
                uint64_t bytes = module_->getDataLayout().getTypeAllocSize(clsLLVM);
                if (bytes == 0) bytes = 1;
                dataPtr = builder_->CreateCall(getMallocFn(), {llvm::ConstantInt::get(i64Ty_, bytes)}, "trait.box");
                builder_->CreateStore(val, dataPtr);
            }
            llvm::GlobalVariable* vt = getOrCreateVTable(clsTy, dstTy);
            return packTraitObj(dataPtr, vt);
        }
    }
    return val;
}

void CodeGen::emitBoundsCheck(llvm::Value* idxVal, llvm::Value* lenVal) {
    llvm::Value* idx64 = idxVal;
    if (idx64->getType() != i64Ty_) {
        idx64 = builder_->CreateIntCast(idx64, i64Ty_, true);
    }
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    llvm::Value* ok = builder_->CreateICmpULT(idx64, lenVal, "bounds.ok");
    llvm::BasicBlock* okBB = llvm::BasicBlock::Create(*ctx_, "bounds.pass", fn);
    llvm::BasicBlock* failBB = llvm::BasicBlock::Create(*ctx_, "bounds.trap", fn);
    builder_->CreateCondBr(ok, okBB, failBB);

    builder_->SetInsertPoint(failBB);
    llvm::Function* trapFn = llvm::Intrinsic::getOrInsertDeclaration(module_.get(), llvm::Intrinsic::trap);
    builder_->CreateCall(trapFn, {});
    builder_->CreateUnreachable();

    builder_->SetInsertPoint(okBB);
}

void CodeGen::emitSliceBoundsCheck(llvm::Value* startVal, llvm::Value* endVal,
                                   llvm::Value* totalLenVal, bool checkUpper) {
    llvm::Value* s64 = (startVal->getType() == i64Ty_) ? startVal : builder_->CreateIntCast(startVal, i64Ty_, true);
    llvm::Value* e64 = (endVal->getType() == i64Ty_) ? endVal : builder_->CreateIntCast(endVal, i64Ty_, true);
    llvm::Value* ok = builder_->CreateICmpULE(s64, e64, "slice.order.ok");
    if (checkUpper && totalLenVal) {
        llvm::Value* upperOk = builder_->CreateICmpULE(e64, totalLenVal, "slice.upper.ok");
        ok = builder_->CreateAnd(ok, upperOk, "slice.bounds.ok");
    }
    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    llvm::BasicBlock* okBB = llvm::BasicBlock::Create(*ctx_, "slice.pass", fn);
    llvm::BasicBlock* failBB = llvm::BasicBlock::Create(*ctx_, "slice.trap", fn);
    builder_->CreateCondBr(ok, okBB, failBB);

    builder_->SetInsertPoint(failBB);
    llvm::Function* trapFn = llvm::Intrinsic::getOrInsertDeclaration(module_.get(), llvm::Intrinsic::trap);
    builder_->CreateCall(trapFn, {});
    builder_->CreateUnreachable();

    builder_->SetInsertPoint(okBB);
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
        case TypeKind::SLICE:
            return getSliceType();
        case TypeKind::INTERFACE:
            return getTraitObjType();
        case TypeKind::FUNCTION:
            return getClosureType();
        case TypeKind::POINTER:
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
    if (dynamic_cast<const NamedTypeNode*>(node)) {
        return toLLVMType(sema_.lookupTypeNode(node));
    }
    if (dynamic_cast<const PointerTypeNode*>(node)) {
        return llvm::PointerType::get(*ctx_, 0);
    }
    if (dynamic_cast<const FuncTypeNode*>(node)) {
        return getClosureType();
    }
    if (auto* arr = dynamic_cast<const ArrayTypeNode*>(node)) {
        TypePtr resolved = sema_.lookupTypeNode(node);
        if (resolved && resolved->kind == TypeKind::ARRAY) return toLLVMType(resolved);
        return llvm::ArrayType::get(typeNodeToLLVM(arr->elementType.get()), arr->size);
    }
    if (dynamic_cast<const SliceTypeNode*>(node)) {
        return getSliceType();
    }
    return llvm::Type::getInt64Ty(*ctx_);
}

void CodeGen::declareFunction(const FuncDecl* fn, const std::string& mangledName, const TypePtr& ownerClass) {
    TypePtr fnIyalTy = ownerClass ? nullptr : sema_.lookupValueType(fn->name);
    if (ownerClass && ownerClass->methods.count(fn->name)) {
        fnIyalTy = ownerClass->methods.at(fn->name).funcType;
    }
    std::vector<llvm::Type*> paramTys;
    if (ownerClass) {
        paramTys.push_back(ptrTy_); // suya: *ClassName
    }
    for (size_t i = 0; i < fn->params.size(); ++i) {
        TypePtr pt = (fnIyalTy && i < fnIyalTy->paramTypes.size()) ? fnIyalTy->paramTypes[i] : nullptr;
        paramTys.push_back(pt ? toLLVMType(pt) : typeNodeToLLVM(fn->params[i].type.get()));
    }

    llvm::Type* retTy = (fnIyalTy && fnIyalTy->returnType)
                            ? toLLVMType(fnIyalTy->returnType)
                            : (fn->returnType ? typeNodeToLLVM(fn->returnType.get()) : voidTy_);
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

llvm::DISubprogram* CodeGen::attachDebugFunction(llvm::Function* fn, const std::string& name, uint32_t line) {
    if (!diBuilder_ || !diFile_ || !fn) return nullptr;
    uint32_t l = (line > 0) ? line : 1;
    auto* subTy = diBuilder_->createSubroutineType(diBuilder_->getOrCreateTypeArray({}));
    auto* sp = diBuilder_->createFunction(
        diFile_, name, name, diFile_, l, subTy, l,
        llvm::DINode::FlagPrototyped, llvm::DISubprogram::SPFlagDefinition);
    fn->setSubprogram(sp);
    return sp;
}

void CodeGen::setDebugLocation(const SourceLocation& loc) {
    if (!diBuilder_ || !currentDIScope_) return;
    uint32_t l = (loc.line > 0) ? loc.line : 1;
    uint32_t c = (loc.column > 0) ? loc.column : 1;
    builder_->SetCurrentDebugLocation(llvm::DILocation::get(*ctx_, l, c, currentDIScope_));
}

bool CodeGen::generate(const Program& program, bool emitDebugInfo, const std::string& sourceFile,
                       bool testMode) {
    errors_.clear();
    namedValues_.clear();
    testFuncs_.clear();
    testFailGlobal_ = nullptr;
    testMode_ = testMode;
    pushScope();

    if (emitDebugInfo) {
        module_->addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);
        module_->addModuleFlag(llvm::Module::Warning, "Dwarf Version", 4);
        std::filesystem::path sp = sourceFile.empty() ? std::filesystem::path("input.iyal")
                                                      : std::filesystem::path(sourceFile);
        std::string dir = sp.has_parent_path() ? sp.parent_path().string() : ".";
        std::string base = sp.filename().string();
        diBuilder_ = std::make_unique<llvm::DIBuilder>(*module_);
        diFile_ = diBuilder_->createFile(base, dir);
        diCU_ = diBuilder_->createCompileUnit(llvm::dwarf::DW_LANG_C99, diFile_, "iyalc", false, "", 0);
        currentDIScope_ = diFile_;
    }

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
            if (cls->destructor) {
                auto* dFnTy = llvm::FunctionType::get(voidTy_, {ptrTy_}, false);
                llvm::Function::Create(dFnTy, llvm::Function::ExternalLinkage,
                                       cls->name + "__azhi", module_.get());
            }
        } else if (auto* vd = dynamic_cast<const VarDeclStmt*>(d)) {
            TypePtr ty = sema_.getVarType(vd);
            llvm::Type* llvmTy = toLLVMType(ty);
            llvm::Constant* initConst = llvm::Constant::getNullValue(llvmTy);
            int64_t foldedInt = 0;
            if (ty && ty->isInteger() && sema_.evalConstIntPublic(vd->initializer.get(), foldedInt)) {
                initConst = llvm::ConstantInt::get(llvmTy, static_cast<uint64_t>(foldedInt));
            } else if (auto* il = dynamic_cast<const IntLitExpr*>(vd->initializer.get())) {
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

    if (testMode_) {
        testFailGlobal_ = new llvm::GlobalVariable(
            *module_, i64Ty_, false, llvm::GlobalValue::InternalLinkage,
            llvm::ConstantInt::get(i64Ty_, 0), "__iyal_test_failed");
        size_t testIdx = 0;
        for (const auto& decl : program.declarations) {
            if (auto* td = dynamic_cast<const TestDecl*>(decl.get())) {
                std::string tName = "__iyal_test_" + std::to_string(testIdx++);
                auto* tFnTy = llvm::FunctionType::get(voidTy_, false);
                auto* tFn = llvm::Function::Create(tFnTy, llvm::Function::InternalLinkage, tName, module_.get());
                testFuncs_.push_back({td->name, tFn});
            }
        }
    }

    // Pass 1: register types & declare functions (including monomorphized generics)
    for (const auto& decl : program.declarations) processPass1(decl.get());
    for (const auto& decl : sema_.instantiatedDecls()) processPass1(decl.get());

    // Pass 2: generate function bodies
    for (const auto& decl : program.declarations) genTopLevel(decl.get());
    for (const auto& decl : sema_.instantiatedDecls()) genTopLevel(decl.get());

    if (testMode_) {
        size_t testIdx = 0;
        for (const auto& decl : program.declarations) {
            if (auto* td = dynamic_cast<const TestDecl*>(decl.get())) {
                if (testIdx < testFuncs_.size()) {
                    llvm::Function* tFn = testFuncs_[testIdx++].second;
                    llvm::DIScope* prevDIScope = currentDIScope_;
                    if (diBuilder_) {
                        currentDIScope_ = attachDebugFunction(tFn, tFn->getName().str(), td->loc.line);
                        setDebugLocation(td->loc);
                    }
                    auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", tFn);
                    builder_->SetInsertPoint(entry);
                    pushScope();
                    genBlock(td->body.get(), false);
                    if (!builder_->GetInsertBlock()->hasTerminator()) {
                        emitAllDefers();
                        builder_->CreateRetVoid();
                    }
                    currentDIScope_ = prevDIScope;
                    builder_->SetCurrentDebugLocation(llvm::DebugLoc());
                    popScope(false);
                }
            }
        }
    }

    currentDIScope_ = nullptr;
    builder_->SetCurrentDebugLocation(llvm::DebugLoc());

    if (testMode_) {
        llvm::Function* printfFn = module_->getFunction("printf");
        if (!printfFn) {
            auto* pTy = llvm::FunctionType::get(i32Ty_, {ptrTy_}, true);
            printfFn = llvm::Function::Create(pTy, llvm::Function::ExternalLinkage, "printf", module_.get());
        }
        auto* mainTy = llvm::FunctionType::get(i32Ty_, {i32Ty_, ptrTy_}, false);
        auto* mainFn = llvm::Function::Create(mainTy, llvm::Function::ExternalLinkage, "main", module_.get());
        auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", mainFn);
        builder_->SetInsertPoint(entry);

        llvm::Value* passedAlloca = createEntryAlloca(mainFn, i64Ty_, "passed.cnt");
        llvm::Value* failedAlloca = createEntryAlloca(mainFn, i64Ty_, "failed.cnt");
        builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), passedAlloca);
        builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), failedAlloca);

        llvm::Value* passFmt = builder_->CreateGlobalString("[PASS] %s\n", "test.pass.fmt");
        llvm::Value* failFmt = builder_->CreateGlobalString("[FAIL] %s\n", "test.fail.fmt");
        for (const auto& tf : testFuncs_) {
            llvm::Value* before = builder_->CreateLoad(i64Ty_, testFailGlobal_);
            builder_->CreateCall(tf.second, {});
            llvm::Value* after = builder_->CreateLoad(i64Ty_, testFailGlobal_);
            llvm::Value* ok = builder_->CreateICmpEQ(before, after);
            llvm::Value* tStr = builder_->CreateGlobalString(tf.first, "test.name");

            llvm::BasicBlock* pBB = llvm::BasicBlock::Create(*ctx_, "t.pass", mainFn);
            llvm::BasicBlock* fBB = llvm::BasicBlock::Create(*ctx_, "t.fail", mainFn);
            llvm::BasicBlock* nBB = llvm::BasicBlock::Create(*ctx_, "t.next", mainFn);
            builder_->CreateCondBr(ok, pBB, fBB);

            builder_->SetInsertPoint(pBB);
            builder_->CreateCall(printfFn, {passFmt, tStr});
            builder_->CreateStore(builder_->CreateAdd(builder_->CreateLoad(i64Ty_, passedAlloca),
                                                      llvm::ConstantInt::get(i64Ty_, 1)),
                                  passedAlloca);
            builder_->CreateBr(nBB);

            builder_->SetInsertPoint(fBB);
            builder_->CreateCall(printfFn, {failFmt, tStr});
            builder_->CreateStore(builder_->CreateAdd(builder_->CreateLoad(i64Ty_, failedAlloca),
                                                      llvm::ConstantInt::get(i64Ty_, 1)),
                                  failedAlloca);
            builder_->CreateBr(nBB);

            builder_->SetInsertPoint(nBB);
        }
        llvm::Value* pTotal = builder_->CreateLoad(i64Ty_, passedAlloca);
        llvm::Value* fTotal = builder_->CreateLoad(i64Ty_, failedAlloca);
        llvm::Value* sumFmt = builder_->CreateGlobalString("Summary: %lld passed, %lld failed.\n", "test.sum.fmt");
        builder_->CreateCall(printfFn, {sumFmt, pTotal, fTotal});
        llvm::Value* hasFail = builder_->CreateICmpSGT(fTotal, llvm::ConstantInt::get(i64Ty_, 0));
        builder_->CreateRet(builder_->CreateSelect(hasFail, llvm::ConstantInt::get(i32Ty_, 1),
                                                   llvm::ConstantInt::get(i32Ty_, 0)));
    } else if (llvm::Function* thodakkamFn = module_->getFunction("__iyal_thodakkam")) {
        bool takesArgs = (thodakkamFn->arg_size() == 1 &&
                          thodakkamFn->getFunctionType()->getParamType(0) == getSliceType());
        std::vector<llvm::Type*> mainParams;
        if (takesArgs) {
            mainParams = {i32Ty_, ptrTy_};
        }
        auto* mainTy = llvm::FunctionType::get(i32Ty_, mainParams, false);
        auto* mainFn = llvm::Function::Create(mainTy, llvm::Function::ExternalLinkage, "main", module_.get());
        auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", mainFn);
        builder_->SetInsertPoint(entry);

        llvm::Value* res = nullptr;
        if (takesArgs) {
            auto argIt = mainFn->arg_begin();
            llvm::Value* argcVal = &*argIt++;
            llvm::Value* argvVal = &*argIt;
            llvm::Value* argc64 = builder_->CreateSExt(argcVal, i64Ty_, "argc64");

            llvm::Function* strlenFn = module_->getFunction("strlen");
            if (!strlenFn) {
                auto* sTy = llvm::FunctionType::get(i64Ty_, {ptrTy_}, false);
                strlenFn = llvm::Function::Create(sTy, llvm::Function::ExternalLinkage, "strlen", module_.get());
            }
            uint64_t elemSz = module_->getDataLayout().getTypeAllocSize(getSorgalType());
            llvm::Value* bufBytes = builder_->CreateMul(argc64, llvm::ConstantInt::get(i64Ty_, elemSz));
            llvm::Value* argsBuf = builder_->CreateCall(getMallocFn(), {bufBytes}, "args.buf");

            llvm::AllocaInst* idxAlloca = createEntryAlloca(mainFn, i64Ty_, "arg.idx");
            builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), idxAlloca);

            llvm::BasicBlock* condBB = llvm::BasicBlock::Create(*ctx_, "argv.cond", mainFn);
            llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(*ctx_, "argv.body", mainFn);
            llvm::BasicBlock* doneBB = llvm::BasicBlock::Create(*ctx_, "argv.done", mainFn);
            builder_->CreateBr(condBB);

            builder_->SetInsertPoint(condBB);
            llvm::Value* curI = builder_->CreateLoad(i64Ty_, idxAlloca);
            builder_->CreateCondBr(builder_->CreateICmpSLT(curI, argc64), bodyBB, doneBB);

            builder_->SetInsertPoint(bodyBB);
            llvm::Value* cstr = builder_->CreateLoad(ptrTy_, builder_->CreateGEP(ptrTy_, argvVal, curI));
            llvm::Value* slen = builder_->CreateCall(strlenFn, {cstr});
            llvm::Value* sorg = packSorgal(cstr, slen);
            builder_->CreateStore(sorg, builder_->CreateGEP(getSorgalType(), argsBuf, curI));
            builder_->CreateStore(builder_->CreateAdd(curI, llvm::ConstantInt::get(i64Ty_, 1)), idxAlloca);
            builder_->CreateBr(condBB);

            builder_->SetInsertPoint(doneBB);
            llvm::Value* argsSlice = packSlice(argsBuf, argc64);
            res = builder_->CreateCall(thodakkamFn, {argsSlice});
        } else {
            res = builder_->CreateCall(thodakkamFn, {});
        }
        if (res && res->getType()->isIntegerTy(64)) {
            builder_->CreateRet(builder_->CreateTrunc(res, i32Ty_));
        } else {
            builder_->CreateRet(llvm::ConstantInt::get(i32Ty_, 0));
        }
    }

    if (diBuilder_) {
        diBuilder_->finalize();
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

    llvm::DIScope* prevDIScope = currentDIScope_;
    if (diBuilder_) {
        currentDIScope_ = attachDebugFunction(llvmFn, mangledName, fn->loc.line);
        setDebugLocation(fn->loc);
    }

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
    TypePtr prevRetTy = currentReturnType_;
    currentReturnType_ = fnIyalTy ? fnIyalTy->returnType : sema_.lookupTypeNode(fn->returnType.get());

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

    currentReturnType_ = prevRetTy;
    currentDIScope_ = prevDIScope;
    builder_->SetCurrentDebugLocation(llvm::DebugLoc());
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
    if (cls->destructor) {
        genDestructor(cls);
    }
    for (const auto& m : cls->methods) {
        genFunc(m.get(), cls->name + "__" + m->name, clsTy);
    }

    currentClass_ = prevClass;
}

void CodeGen::genDestructor(const ClassDecl* cls) {
    TypePtr clsTy = sema_.lookupType(cls->name);
    llvm::Function* llvmFn = module_->getFunction(cls->name + "__azhi");
    if (!llvmFn) return;

    llvm::DIScope* prevDIScope = currentDIScope_;
    if (diBuilder_) {
        currentDIScope_ = attachDebugFunction(llvmFn, cls->name + "__azhi", cls->destructorLoc.line);
        setDebugLocation(cls->destructorLoc);
    }

    auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", llvmFn);
    builder_->SetInsertPoint(entry);
    pushScope();

    auto argIt = llvmFn->arg_begin();
    argIt->setName("suya");
    llvm::AllocaInst* suyaAlloca = createEntryAlloca(llvmFn, argIt->getType(), "suya");
    builder_->CreateStore(&*argIt, suyaAlloca);
    (*namedValues_.rbegin())["suya"] = VarSlot{suyaAlloca, argIt->getType(), types::pointer(clsTy)};

    genBlock(cls->destructor.get(), false);
    if (!builder_->GetInsertBlock()->hasTerminator()) {
        emitAllDefers();
        builder_->CreateRetVoid();
    }
    currentDIScope_ = prevDIScope;
    builder_->SetCurrentDebugLocation(llvm::DebugLoc());
    popScope(false);
}

void CodeGen::genConstructor(const ClassDecl* cls, const ConstructorDecl& ctor, size_t index) {
    TypePtr clsTy = sema_.lookupType(cls->name);
    std::string ctorName = cls->name + "__uruvakku_" + std::to_string(index);
    llvm::Function* llvmFn = module_->getFunction(ctorName);
    if (!llvmFn) return;

    llvm::DIScope* prevDIScope = currentDIScope_;
    if (diBuilder_) {
        currentDIScope_ = attachDebugFunction(llvmFn, ctorName, ctor.loc.line);
        setDebugLocation(ctor.loc);
    }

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
    currentDIScope_ = prevDIScope;
    builder_->SetCurrentDebugLocation(llvm::DebugLoc());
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
    setDebugLocation(stmt->loc);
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
            CleanupItem item;
            item.deferStmt = ds->action.get();
            deferScopes_.back().push_back(item);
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
        llvm::Value* skipObjPtr = nullptr;
        if (rs->value) {
            if (dynamic_cast<const IdentExpr*>(rs->value.get())) {
                TypePtr rTy = sema_.getExprType(rs->value.get());
                if (rTy && rTy->kind == TypeKind::CLASS && rTy->hasDestructor) {
                    skipObjPtr = genLValuePtr(rs->value.get());
                }
            }
        }
        llvm::Value* v = rs->value ? genExpr(rs->value.get()) : nullptr;
        if (v && rs->value) {
            llvm::Function* curFn = builder_->GetInsertBlock()->getParent();
            v = coerceValue(v, sema_.getExprType(rs->value.get()), curFn->getReturnType(),
                            rs->value.get(), currentReturnType_);
        }
        emitAllDefers(skipObjPtr);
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
        initVal = coerceValue(initVal, sema_.getExprType(decl->initializer.get()),
                              llvmTy, decl->initializer.get(), ty);
        builder_->CreateStore(initVal, alloca);
    }
    (*namedValues_.rbegin())[decl->name] = VarSlot{alloca, llvmTy, ty};
    if (ty && ty->kind == TypeKind::CLASS && ty->hasDestructor && !deferScopes_.empty()) {
        if (llvm::Function* dtorFn = module_->getFunction(ty->name + "__azhi")) {
            CleanupItem item;
            item.objPtr = alloca;
            item.dtorFn = dtorFn;
            deferScopes_.back().push_back(item);
        }
    }
}

void CodeGen::genAssign(const AssignStmt* stmt) {
    llvm::Value* val = genExpr(stmt->value.get());
    llvm::Value* ptr = genLValuePtr(stmt->target.get());
    if (!val || !ptr) return;

    if (stmt->op == TokenKind::EQ) {
        TypePtr dstTy = sema_.getExprType(stmt->target.get());
        val = coerceValue(val, sema_.getExprType(stmt->value.get()), toLLVMType(dstTy), stmt->value.get(), dstTy);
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
        case TokenKind::PLUS_EQ:
            if (targetTy->kind == TypeKind::SORGAL) {
                res = emitSorgalConcat(cur, val);
                break;
            }
            res = isFloat ? builder_->CreateFAdd(cur, val) : builder_->CreateAdd(cur, val);
            break;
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
    if (!collTy || (collTy->kind != TypeKind::ARRAY && collTy->kind != TypeKind::SORGAL &&
                    collTy->kind != TypeKind::SLICE)) {
        return;
    }

    llvm::Function* fn = builder_->GetInsertBlock()->getParent();
    if (collTy->kind == TypeKind::SORGAL || collTy->kind == TypeKind::SLICE) {
        llvm::Value* fatVal = genExpr(stmt->collection.get());
        llvm::Value* seqPtr = builder_->CreateExtractValue(fatVal, 0, "seq.ptr");
        llvm::Value* seqLen = builder_->CreateExtractValue(fatVal, 1, "seq.len");
        pushScope();
        llvm::AllocaInst* idxAlloca = createEntryAlloca(fn, i64Ty_, "foreach.idx");
        builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), idxAlloca);

        TypePtr elemTy = (collTy->kind == TypeKind::SORGAL) ? types::ezhuthu() : collTy->elementType;
        llvm::Type* elemLLVM = toLLVMType(elemTy);
        llvm::AllocaInst* varAlloca = createEntryAlloca(fn, elemLLVM, stmt->varName);
        (*namedValues_.rbegin())[stmt->varName] = VarSlot{varAlloca, elemLLVM, elemTy};

        llvm::BasicBlock* condBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.cond", fn);
        llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.body", fn);
        llvm::BasicBlock* stepBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.step", fn);
        llvm::BasicBlock* afterBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.after", fn);

        builder_->CreateBr(condBB);
        builder_->SetInsertPoint(condBB);
        llvm::Value* curIdx = builder_->CreateLoad(i64Ty_, idxAlloca);
        builder_->CreateCondBr(builder_->CreateICmpULT(curIdx, seqLen), bodyBB, afterBB);

        builder_->SetInsertPoint(bodyBB);
        llvm::Value* elemPtr = builder_->CreateGEP(elemLLVM, seqPtr, curIdx);
        llvm::Value* elemVal = builder_->CreateLoad(elemLLVM, elemPtr);
        builder_->CreateStore(elemVal, varAlloca);
        loopStack_.push_back({stepBB, afterBB});
        genBlock(stmt->body.get(), false);
        loopStack_.pop_back();
        if (!builder_->GetInsertBlock()->hasTerminator()) builder_->CreateBr(stepBB);

        builder_->SetInsertPoint(stepBB);
        llvm::Value* nextIdx = builder_->CreateAdd(
            builder_->CreateLoad(i64Ty_, idxAlloca),
            llvm::ConstantInt::get(i64Ty_, 1));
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
            llvm::Value* lenVal = builder_->CreateExtractValue(sorgalVal, 1, "str.len");
            emitBoundsCheck(indexVal, lenVal);
            if (outType) *outType = types::ezhuthu();
            return builder_->CreateGEP(i8Ty_, ptrVal, indexVal);
        }
        if (arrTy->kind == TypeKind::SLICE) {
            llvm::Value* sliceVal = genExpr(idx->array.get());
            llvm::Value* ptrVal = builder_->CreateExtractValue(sliceVal, 0, "slice.ptr");
            llvm::Value* lenVal = builder_->CreateExtractValue(sliceVal, 1, "slice.len");
            emitBoundsCheck(indexVal, lenVal);
            if (outType) *outType = arrTy->elementType;
            return builder_->CreateGEP(toLLVMType(arrTy->elementType), ptrVal, indexVal);
        }
        if (arrTy->kind == TypeKind::POINTER) {
            llvm::Value* ptrVal = genExpr(idx->array.get());
            if (outType) *outType = arrTy->elementType;
            return builder_->CreateGEP(toLLVMType(arrTy->elementType), ptrVal, indexVal);
        }
        llvm::Value* arrPtr = genLValuePtr(idx->array.get());
        if (!arrPtr) {
            llvm::Function* fn = builder_->GetInsertBlock()->getParent();
            llvm::Value* arrVal = genExpr(idx->array.get());
            llvm::AllocaInst* tmp = createEntryAlloca(fn, arrVal->getType(), "arr.idx.tmp");
            builder_->CreateStore(arrVal, tmp);
            arrPtr = tmp;
        }
        emitBoundsCheck(indexVal, llvm::ConstantInt::get(i64Ty_, arrTy->arraySize));
        if (outType) *outType = arrTy->elementType;
        return builder_->CreateGEP(toLLVMType(arrTy), arrPtr,
                                   {llvm::ConstantInt::get(i64Ty_, 0), indexVal});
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
    if (auto* interp = dynamic_cast<const InterpStringExpr*>(expr)) {
        std::vector<std::pair<llvm::Value*, llvm::Value*>> parts;
        for (size_t i = 0; i < interp->exprs.size(); ++i) {
            if (!interp->literals[i].empty()) {
                parts.push_back({builder_->CreateGlobalString(interp->literals[i], "ip.lit"),
                                 llvm::ConstantInt::get(i64Ty_, interp->literals[i].size())});
            }
            parts.push_back(formatExprToSorgalParts(interp->exprs[i].get()));
        }
        if (!interp->literals.empty() && !interp->literals.back().empty()) {
            parts.push_back({builder_->CreateGlobalString(interp->literals.back(), "ip.lit"),
                             llvm::ConstantInt::get(i64Ty_, interp->literals.back().size())});
        }
        llvm::Value* totalLen = llvm::ConstantInt::get(i64Ty_, 0);
        for (const auto& p : parts) {
            totalLen = builder_->CreateAdd(totalLen, p.second);
        }
        llvm::Value* allocLen = builder_->CreateAdd(totalLen, llvm::ConstantInt::get(i64Ty_, 1));
        llvm::Value* outPtr = builder_->CreateCall(getMallocFn(), {allocLen}, "interp.buf");
        llvm::Value* offset = llvm::ConstantInt::get(i64Ty_, 0);
        for (const auto& p : parts) {
            llvm::Value* dst = builder_->CreateGEP(i8Ty_, outPtr, offset);
            builder_->CreateMemCpy(dst, llvm::Align(1), p.first, llvm::Align(1), p.second);
            offset = builder_->CreateAdd(offset, p.second);
        }
        builder_->CreateStore(llvm::ConstantInt::get(i8Ty_, 0),
                              builder_->CreateGEP(i8Ty_, outPtr, totalLen));
        return packSorgal(outPtr, totalLen);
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
            return packClosure(getOrCreateFnThunk(fn), llvm::ConstantPointerNull::get(ptrTy_));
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
            case TokenKind::PLUS:
                if (lTy->kind == TypeKind::SORGAL) return emitSorgalConcat(l, r);
                return isFloat ? builder_->CreateFAdd(l, r) : builder_->CreateAdd(l, r);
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
        if (objTy->kind == TypeKind::SLICE && mem->member == "alavu") {
            return builder_->CreateExtractValue(genExpr(mem->object.get()), 1, "slice.len");
        }
        if (objTy->kind == TypeKind::ARRAY && mem->member == "alavu") {
            return llvm::ConstantInt::get(i64Ty_, objTy->arraySize);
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
    if (auto* slc = dynamic_cast<const SliceExpr*>(expr)) {
        TypePtr tTy = sema_.getExprType(slc->target.get());
        llvm::Value* startVal = slc->start ? genExpr(slc->start.get()) : llvm::ConstantInt::get(i64Ty_, 0);
        if (startVal->getType() != i64Ty_) startVal = builder_->CreateIntCast(startVal, i64Ty_, true);

        if (tTy->kind == TypeKind::ARRAY) {
            llvm::Value* arrPtr = genLValuePtr(slc->target.get());
            if (!arrPtr) {
                llvm::Function* fn = builder_->GetInsertBlock()->getParent();
                llvm::Value* arrVal = genExpr(slc->target.get());
                llvm::AllocaInst* tmp = createEntryAlloca(fn, arrVal->getType(), "arr.slice.tmp");
                builder_->CreateStore(arrVal, tmp);
                arrPtr = tmp;
            }
            llvm::Value* totalLen = llvm::ConstantInt::get(i64Ty_, tTy->arraySize);
            llvm::Value* endVal = slc->end ? genExpr(slc->end.get()) : totalLen;
            if (endVal->getType() != i64Ty_) endVal = builder_->CreateIntCast(endVal, i64Ty_, true);
            emitSliceBoundsCheck(startVal, endVal, totalLen, true);
            llvm::Value* slicePtr = builder_->CreateGEP(toLLVMType(tTy), arrPtr,
                                                        {llvm::ConstantInt::get(i64Ty_, 0), startVal});
            llvm::Value* sliceLen = builder_->CreateSub(endVal, startVal, "slice.len");
            return packSlice(slicePtr, sliceLen);
        }
        if (tTy->kind == TypeKind::SLICE) {
            llvm::Value* fat = genExpr(slc->target.get());
            llvm::Value* basePtr = builder_->CreateExtractValue(fat, 0, "slice.base");
            llvm::Value* totalLen = builder_->CreateExtractValue(fat, 1, "slice.cap");
            llvm::Value* endVal = slc->end ? genExpr(slc->end.get()) : totalLen;
            if (endVal->getType() != i64Ty_) endVal = builder_->CreateIntCast(endVal, i64Ty_, true);
            emitSliceBoundsCheck(startVal, endVal, totalLen, true);
            llvm::Value* slicePtr = builder_->CreateGEP(toLLVMType(tTy->elementType), basePtr, startVal);
            llvm::Value* sliceLen = builder_->CreateSub(endVal, startVal, "slice.len");
            return packSlice(slicePtr, sliceLen);
        }
        if (tTy->kind == TypeKind::POINTER) {
            llvm::Value* basePtr = genExpr(slc->target.get());
            llvm::Value* endVal = genExpr(slc->end.get());
            if (endVal->getType() != i64Ty_) endVal = builder_->CreateIntCast(endVal, i64Ty_, true);
            emitSliceBoundsCheck(startVal, endVal, nullptr, false);
            llvm::Value* slicePtr = builder_->CreateGEP(toLLVMType(tTy->elementType), basePtr, startVal);
            llvm::Value* sliceLen = builder_->CreateSub(endVal, startVal, "slice.len");
            return packSlice(slicePtr, sliceLen);
        }
        if (tTy->kind == TypeKind::SORGAL) {
            llvm::Value* fat = genExpr(slc->target.get());
            llvm::Value* basePtr = builder_->CreateExtractValue(fat, 0, "str.base");
            llvm::Value* totalLen = builder_->CreateExtractValue(fat, 1, "str.cap");
            llvm::Value* endVal = slc->end ? genExpr(slc->end.get()) : totalLen;
            if (endVal->getType() != i64Ty_) endVal = builder_->CreateIntCast(endVal, i64Ty_, true);
            emitSliceBoundsCheck(startVal, endVal, totalLen, true);
            llvm::Value* slicePtr = builder_->CreateGEP(i8Ty_, basePtr, startVal);
            llvm::Value* sliceLen = builder_->CreateSub(endVal, startVal, "str.len");
            return packSorgal(slicePtr, sliceLen);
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
                    TypePtr ctorIyalTy = (!ty->constructorTypes.empty()) ? ty->constructorTypes[0] : nullptr;
                    appendCallArgs(args, call, ctorFn->getFunctionType(), 1, false, ctorIyalTy);
                    builder_->CreateCall(ctorFn, args);
                }
                return builder_->CreateLoad(clsLLVM, tmp);
            }
            llvm::Function* calleeFn = module_->getFunction(targetName);
            if (calleeFn) {
                bool isExt = externFuncs_.count(targetName) > 0;
                std::vector<llvm::Value*> args;
                TypePtr calleeIyalTy = sema_.getExprType(call->callee.get());
                appendCallArgs(args, call, calleeFn->getFunctionType(), 0, isExt, calleeIyalTy);
                return builder_->CreateCall(calleeFn, args);
            }
            // Indirect call through closure variable
            if (VarSlot* slot = lookupVar(id->name)) {
                if (slot->iyalType && slot->iyalType->kind == TypeKind::FUNCTION) {
                    llvm::Value* clsVal = builder_->CreateLoad(slot->llvmType, slot->ptr);
                    return emitClosureCall(clsVal, slot->iyalType, getEffectiveCallArgs(call));
                }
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
                appendCallArgs(args, call, modFn->getFunctionType(), 0, false, sema_.getExprType(call->callee.get()));
                return builder_->CreateCall(modFn, args);
            }
            TypePtr baseTy = (objTy->kind == TypeKind::POINTER) ? objTy->elementType : objTy;
            // Dynamic dispatch through oppu interface trait object { data_ptr, vtable_ptr }
            if (baseTy && baseTy->kind == TypeKind::INTERFACE && baseTy->methods.count(mem->member)) {
                llvm::Value* traitVal = (objTy->kind == TypeKind::POINTER)
                                            ? builder_->CreateLoad(getTraitObjType(), genExpr(mem->object.get()))
                                            : genExpr(mem->object.get());
                llvm::Value* dataPtr = builder_->CreateExtractValue(traitVal, 0, "trait.data");
                llvm::Value* vtablePtr = builder_->CreateExtractValue(traitVal, 1, "trait.vt");

                std::vector<std::string> methodNames;
                methodNames.reserve(baseTy->methods.size());
                for (const auto& kv : baseTy->methods) methodNames.push_back(kv.first);
                std::sort(methodNames.begin(), methodNames.end());
                size_t slotIdx = 0;
                for (; slotIdx < methodNames.size(); ++slotIdx) {
                    if (methodNames[slotIdx] == mem->member) break;
                }
                llvm::Value* slotPtr = builder_->CreateGEP(ptrTy_, vtablePtr, llvm::ConstantInt::get(i64Ty_, slotIdx));
                llvm::Value* fnPtr = builder_->CreateLoad(ptrTy_, slotPtr, mem->member + ".vfn");

                TypePtr mFnIyalTy = baseTy->methods.at(mem->member).funcType;
                std::vector<llvm::Type*> pTys{ptrTy_};
                for (const auto& pt : mFnIyalTy->paramTypes) pTys.push_back(toLLVMType(pt));
                auto* fnTy = llvm::FunctionType::get(toLLVMType(mFnIyalTy->returnType), pTys, false);

                std::vector<llvm::Value*> args{dataPtr};
                appendCallArgs(args, call, fnTy, 1, false, mFnIyalTy);
                return builder_->CreateCall(fnTy, fnPtr, args);
            }
            // Closure field on struct/class: obj.fn_field(args...)
            if (baseTy && baseTy->fieldIndex.count(mem->member)) {
                TypePtr fTy = baseTy->fields[baseTy->fieldIndex.at(mem->member)].type;
                if (fTy && fTy->kind == TypeKind::FUNCTION) {
                    llvm::Value* fnFieldPtr = genLValuePtr(call->callee.get());
                    llvm::Value* clsVal = builder_->CreateLoad(getClosureType(), fnFieldPtr);
                    return emitClosureCall(clsVal, fTy, getEffectiveCallArgs(call));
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
            appendCallArgs(args, call, methodFn->getFunctionType(), 1, false, sema_.getExprType(call->callee.get()));
            return builder_->CreateCall(methodFn, args);
        }
        // Arbitrary callable expression returning a closure (e.g. make_adder(5)(10) or arr[0](x))
        TypePtr calleeTy = sema_.getExprType(call->callee.get());
        if (calleeTy && calleeTy->kind == TypeKind::FUNCTION) {
            llvm::Value* clsVal = genExpr(call->callee.get());
            if (clsVal) return emitClosureCall(clsVal, calleeTy, getEffectiveCallArgs(call));
        }
    }

    if (auto* al = dynamic_cast<const ArrayLitExpr*>(expr)) {
        llvm::Function* fn = builder_->GetInsertBlock()->getParent();
        llvm::Type* arrTy = toLLVMType(ty);
        llvm::AllocaInst* tmp = createEntryAlloca(fn, arrTy, "arr.lit");
        llvm::Type* elemLLVM = toLLVMType(ty->elementType);
        for (size_t i = 0; i < al->elements.size(); ++i) {
            llvm::Value* elemPtr = builder_->CreateGEP(
                arrTy, tmp,
                {llvm::ConstantInt::get(i64Ty_, 0), llvm::ConstantInt::get(i64Ty_, i)});
            llvm::Value* ev = genExpr(al->elements[i].get());
            ev = coerceValue(ev, sema_.getExprType(al->elements[i].get()),
                             elemLLVM, al->elements[i].get(), ty->elementType);
            builder_->CreateStore(ev, elemPtr);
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
        if (mc->name == "urudhi" && !mc->args.empty()) {
            llvm::Value* cond = genExpr(mc->args[0].get());
            if (cond && testMode_ && testFailGlobal_) {
                llvm::Function* fn = builder_->GetInsertBlock()->getParent();
                llvm::BasicBlock* okBB = llvm::BasicBlock::Create(*ctx_, "urudhi.ok", fn);
                llvm::BasicBlock* failBB = llvm::BasicBlock::Create(*ctx_, "urudhi.fail", fn);
                builder_->CreateCondBr(cond, okBB, failBB);

                builder_->SetInsertPoint(failBB);
                builder_->CreateStore(builder_->CreateAdd(builder_->CreateLoad(i64Ty_, testFailGlobal_),
                                                          llvm::ConstantInt::get(i64Ty_, 1)),
                                      testFailGlobal_);
                llvm::Function* printfFn = module_->getFunction("printf");
                if (!printfFn) {
                    auto* pTy = llvm::FunctionType::get(i32Ty_, {ptrTy_}, true);
                    printfFn = llvm::Function::Create(pTy, llvm::Function::ExternalLinkage, "printf", module_.get());
                }
                llvm::Value* fmt = builder_->CreateGlobalString("  FAIL urudhi! at %s:%u\n", "urudhi.fmt");
                llvm::Value* fileStr = builder_->CreateGlobalString(mc->loc.filename, "urudhi.file");
                builder_->CreateCall(printfFn, {fmt, fileStr, llvm::ConstantInt::get(i32Ty_, mc->loc.line)});
                builder_->CreateBr(okBB);

                builder_->SetInsertPoint(okBB);
            }
            return nullptr;
        }
    }
    if (auto* te = dynamic_cast<const TryExpr*>(expr)) {
        TypePtr innerTy = sema_.getExprType(te->expr.get());
        TypePtr retEnumTy = sema_.getTryReturnType(expr);
        llvm::Function* fn = builder_->GetInsertBlock()->getParent();
        llvm::Value* innerVal = genExpr(te->expr.get());
        llvm::Type* innerLLVM = toLLVMType(innerTy);
        llvm::AllocaInst* innerAlloca = createEntryAlloca(fn, innerLLVM, "try.tmp");
        builder_->CreateStore(innerVal, innerAlloca);

        llvm::Value* tag = builder_->CreateExtractValue(innerVal, 0, "try.tag");
        std::string okName = innerTy->enumPayloads.count("Ok") ? "Ok" : "Ulladhu";
        int64_t okTag = innerTy->enumVariants.at(okName);

        llvm::BasicBlock* okBB = llvm::BasicBlock::Create(*ctx_, "try.ok", fn);
        llvm::BasicBlock* errBB = llvm::BasicBlock::Create(*ctx_, "try.err", fn);
        builder_->CreateCondBr(
            builder_->CreateICmpEQ(tag, llvm::ConstantInt::get(i64Ty_, okTag)), okBB, errBB);

        // Error path: propagate error variant to enclosing function return
        builder_->SetInsertPoint(errBB);
        if (retEnumTy) {
            llvm::Type* retLLVM = toLLVMType(retEnumTy);
            llvm::AllocaInst* retAlloca = createEntryAlloca(fn, retLLVM, "try.ret");
            std::string errName = retEnumTy->enumVariants.count("Err") ? "Err" : "Illai";
            int64_t errTag = retEnumTy->enumVariants.at(errName);
            builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, errTag),
                                  builder_->CreateStructGEP(retLLVM, retAlloca, 0));
            if (innerTy->enumPayloads.count("Err") && retEnumTy->enumPayloads.count("Err")) {
                llvm::Type* errPayTy = toLLVMType(innerTy->enumPayloads.at("Err"));
                llvm::Value* errPayload = builder_->CreateLoad(
                    errPayTy, builder_->CreateStructGEP(innerLLVM, innerAlloca, 1));
                builder_->CreateStore(errPayload, builder_->CreateStructGEP(retLLVM, retAlloca, 1));
            }
            llvm::Value* retVal = builder_->CreateLoad(retLLVM, retAlloca);
            emitAllDefers();
            builder_->CreateRet(retVal);
        } else {
            emitAllDefers();
            builder_->CreateRet(llvm::Constant::getNullValue(fn->getReturnType()));
        }

        // Success path: unwrap Ok/Ulladhu payload
        builder_->SetInsertPoint(okBB);
        llvm::Type* okPayTy = toLLVMType(innerTy->enumPayloads.at(okName));
        return builder_->CreateLoad(okPayTy, builder_->CreateStructGEP(innerLLVM, innerAlloca, 1), "try.val");
    }
    if (auto* lam = dynamic_cast<const LambdaExpr*>(expr)) {
        const auto& captures = sema_.getLambdaCaptures(lam);
        llvm::StructType* envStructTy = nullptr;
        llvm::Value* envPtr = llvm::ConstantPointerNull::get(ptrTy_);
        std::vector<llvm::Type*> capLLVMTys;
        if (!captures.empty()) {
            for (const auto& c : captures) {
                capLLVMTys.push_back(toLLVMType(c.type));
            }
            envStructTy = llvm::StructType::get(*ctx_, capLLVMTys);
            uint64_t envBytes = module_->getDataLayout().getTypeAllocSize(envStructTy);
            if (envBytes == 0) envBytes = 1;
            llvm::Function* mallocFn = module_->getFunction("malloc");
            if (!mallocFn) {
                auto* mTy = llvm::FunctionType::get(ptrTy_, {i64Ty_}, false);
                mallocFn = llvm::Function::Create(mTy, llvm::Function::ExternalLinkage, "malloc", module_.get());
            }
            envPtr = builder_->CreateCall(mallocFn, {llvm::ConstantInt::get(i64Ty_, envBytes)}, "closure.env");
            for (size_t i = 0; i < captures.size(); ++i) {
                VarSlot* slot = lookupVar(captures[i].name);
                if (slot) {
                    llvm::Value* cv = builder_->CreateLoad(slot->llvmType, slot->ptr, captures[i].name);
                    llvm::Value* dst = builder_->CreateStructGEP(envStructTy, envPtr, static_cast<unsigned>(i));
                    builder_->CreateStore(cv, dst);
                }
            }
        }

        llvm::BasicBlock* savedBB = builder_->GetInsertBlock();
        llvm::DIScope* prevDIScope = currentDIScope_;
        llvm::DebugLoc savedDebugLoc = builder_->getCurrentDebugLocation();
        TypePtr prevRetTy = currentReturnType_;
        currentReturnType_ = sema_.lookupTypeNode(lam->returnType.get());
        auto savedVars = std::move(namedValues_);
        auto savedDefers = std::move(deferScopes_);
        auto savedLoops = std::move(loopStack_);
        namedValues_.clear();
        deferScopes_.clear();
        loopStack_.clear();

        std::string lamName = "__iyal_lambda_" + std::to_string(lambdaCounter_++);
        std::vector<llvm::Type*> pTys{ptrTy_};
        for (const auto& p : lam->params) pTys.push_back(typeNodeToLLVM(p.second.get()));
        llvm::Type* retTy = lam->returnType ? typeNodeToLLVM(lam->returnType.get()) : voidTy_;
        auto* fnTy = llvm::FunctionType::get(retTy, pTys, false);
        auto* lamFn = llvm::Function::Create(fnTy, llvm::Function::InternalLinkage, lamName, module_.get());

        if (diBuilder_) {
            currentDIScope_ = attachDebugFunction(lamFn, lamName, lam->loc.line);
            setDebugLocation(lam->loc);
        } else {
            currentDIScope_ = nullptr;
            builder_->SetCurrentDebugLocation(llvm::DebugLoc());
        }

        auto* entry = llvm::BasicBlock::Create(*ctx_, "entry", lamFn);
        builder_->SetInsertPoint(entry);
        pushScope();
        auto argIt = lamFn->arg_begin();
        argIt->setName("__env");
        llvm::Value* envArg = &*argIt;
        ++argIt;

        if (!captures.empty()) {
            for (size_t i = 0; i < captures.size(); ++i) {
                llvm::Value* capPtr = builder_->CreateStructGEP(
                    envStructTy, envArg, static_cast<unsigned>(i), captures[i].name + ".cap");
                (*namedValues_.rbegin())[captures[i].name] = VarSlot{capPtr, capLLVMTys[i], captures[i].type};
            }
        }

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
        loopStack_ = std::move(savedLoops);
        currentReturnType_ = prevRetTy;
        currentDIScope_ = prevDIScope;
        builder_->SetInsertPoint(savedBB);
        builder_->SetCurrentDebugLocation(savedDebugLoc);
        return packClosure(lamFn, envPtr);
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

int CodeGen::runJIT(const std::vector<std::string>& args, std::string& errOut) {
    if (!module_ || !ctx_) {
        errOut = "No module available for JIT execution";
        return 1;
    }
    auto jitOrErr = llvm::orc::LLJITBuilder().create();
    if (!jitOrErr) {
        errOut = llvm::toString(jitOrErr.takeError());
        return 1;
    }
    auto jit = std::move(*jitOrErr);
    auto& jd = jit->getMainJITDylib();

    auto procGen = llvm::orc::DynamicLibrarySearchGenerator::GetForCurrentProcess(
        jit->getDataLayout().getGlobalPrefix());
    if (procGen) {
        jd.addGenerator(std::move(*procGen));
    } else {
        llvm::consumeError(procGen.takeError());
    }

    llvm::orc::SymbolMap rtSyms;
    auto bindSym = [&](const char* name, auto* fnPtr) {
        rtSyms[jit->mangleAndIntern(name)] = llvm::orc::ExecutorSymbolDef(
            llvm::orc::ExecutorAddr::fromPtr(fnPtr), llvm::JITSymbolFlags::Exported);
    };
    bindSym("__main", +[]() {});
    bindSym("malloc", &std::malloc);
    bindSym("realloc", &std::realloc);
    bindSym("free", &std::free);
    bindSym("strlen", &std::strlen);
    bindSym("snprintf", &std::snprintf);
    bindSym("printf", &std::printf);
    bindSym("puts", &std::puts);
    bindSym("putchar", &std::putchar);
    bindSym("system", &std::system);
    bindSym("getenv", &std::getenv);
    bindSym("iyal_net_init", &iyal_net_init);
    bindSym("iyal_net_close", &iyal_net_close);
    bindSym("iyal_net_bind_ipv4", &iyal_net_bind_ipv4);
    bindSym("iyal_net_connect_ipv4", &iyal_net_connect_ipv4);
    bindSym("iyal_net_accept", &iyal_net_accept);
    bindSym("iyal_thread_spawn_raw", &iyal_thread_spawn_raw);
    bindSym("iyal_thread_join", &iyal_thread_join);
    bindSym("iyal_sleep_ms", &iyal_sleep_ms);
    bindSym("iyal_mutex_new", &iyal_mutex_new);
    bindSym("iyal_mutex_lock", &iyal_mutex_lock);
    bindSym("iyal_mutex_unlock", &iyal_mutex_unlock);
    bindSym("iyal_mutex_free", &iyal_mutex_free);
    bindSym("iyal_cond_new", &iyal_cond_new);
    bindSym("iyal_cond_wait", &iyal_cond_wait);
    bindSym("iyal_cond_signal", &iyal_cond_signal);
    bindSym("iyal_cond_broadcast", &iyal_cond_broadcast);
    bindSym("iyal_cond_free", &iyal_cond_free);
    bindSym("iyal_fs_exists", &iyal_fs_exists);
    bindSym("iyal_fs_is_dir", &iyal_fs_is_dir);
    bindSym("iyal_fs_mkdir", &iyal_fs_mkdir);
    bindSym("iyal_fs_remove", &iyal_fs_remove);
    bindSym("iyal_fs_read_file", &iyal_fs_read_file);
    bindSym("iyal_fs_write_file", &iyal_fs_write_file);
    bindSym("iyal_fs_list_dir", &iyal_fs_list_dir);

    if (auto err = jd.define(llvm::orc::absoluteSymbols(std::move(rtSyms)))) {
        errOut = llvm::toString(std::move(err));
        return 1;
    }

    llvm::orc::ThreadSafeModule tsm(std::move(module_), std::move(ctx_));
    if (auto err = jit->addIRModule(std::move(tsm))) {
        errOut = llvm::toString(std::move(err));
        return 1;
    }

    auto symOrErr = jit->lookup("main");
    if (!symOrErr) {
        errOut = llvm::toString(symOrErr.takeError());
        return 1;
    }

    std::vector<std::string> argCopy = args;
    if (argCopy.empty()) argCopy.push_back("iyalc");
    std::vector<char*> argvPtrs;
    argvPtrs.reserve(argCopy.size() + 1);
    for (auto& s : argCopy) argvPtrs.push_back(s.data());
    argvPtrs.push_back(nullptr);

    auto mainPtr = symOrErr->toPtr<int (*)(int, char**)>();
    return mainPtr(static_cast<int>(argCopy.size()), argvPtrs.data());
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
