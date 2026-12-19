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
#include <llvm/IR/InlineAsm.h>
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
#include <llvm/Transforms/IPO/AlwaysInliner.h>
#include <llvm/Transforms/Instrumentation/AddressSanitizer.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <io.h>
#include <process.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

extern "C"
{
    int32_t iyal_net_init(void);
    int32_t iyal_net_close(int64_t sock);
    int32_t iyal_net_bind_ipv4(int64_t sock, uint32_t ip_net_order, uint16_t port_net_order);
    int32_t iyal_net_connect_ipv4(int64_t sock, uint32_t ip_net_order, uint16_t port_net_order);
    int64_t iyal_net_accept(int64_t sock);
    int64_t iyal_thread_spawn_raw(void *fn_ptr, void *env_ptr);
    int32_t iyal_thread_join(int64_t handle);
    void iyal_sleep_ms(int64_t ms);
    void *iyal_mutex_new(void);
    void iyal_mutex_lock(void *m);
    void iyal_mutex_unlock(void *m);
    void iyal_mutex_free(void *m);
    void *iyal_cond_new(void);
    void iyal_cond_wait(void *c, void *m);
    void iyal_cond_signal(void *c);
    void iyal_cond_broadcast(void *c);
    void iyal_cond_free(void *c);
    int32_t iyal_fs_exists(const char *path);
    int32_t iyal_fs_is_dir(const char *path);
    int32_t iyal_fs_mkdir(const char *path);
    char *iyal_fs_list_dir(const char *path);
    int64_t iyal_time_now_ns(void);
    int64_t iyal_time_unix_ms(void);
    int32_t iyal_net_resolve_ipv4(const char *host, uint32_t *out_ip_be);
    int32_t iyal_net_set_nonblocking(int64_t sock, int32_t enabled);
    int32_t iyal_net_set_nodelay(int64_t sock, int32_t enabled);
    int32_t iyal_net_set_reuseaddr(int64_t sock, int32_t enabled);
    int32_t iyal_net_set_timeout_ms(int64_t sock, int32_t rx_ms, int32_t tx_ms);
    int32_t iyal_net_getsock_port(int64_t sock);
    int32_t iyal_net_sendto_ipv4(int64_t sock, const char *buf, int32_t len, uint32_t ip_be, uint16_t port_be);
    int32_t iyal_net_recvfrom_ipv4(int64_t sock, char *buf, int32_t len, uint32_t *out_ip_be, uint16_t *out_port_be);
    int32_t iyal_net_poll_read(int64_t sock, int32_t timeout_ms);
    int32_t iyal_net_poll_multi(const int64_t *fds, const int32_t *req_events,
                                int32_t *out_events, int32_t count, int32_t timeout_ms);
    int32_t iyal_env_set(const char *key, const char *val);
    char *iyal_os_cwd(void);
    char *iyal_exec_capture(const char *cmd, int32_t *out_exit_code);
    void *iyal_mmap_anon(int64_t bytes);
    int32_t iyal_munmap_anon(void *ptr, int64_t bytes);
}

namespace iyal
{

    namespace
    {
        struct HostTargetInfo
        {
            llvm::Triple triple;
            const llvm::Target *target = nullptr;
            llvm::DataLayout layout{""};
        };

        const HostTargetInfo &getHostTargetInfo()
        {
            static const HostTargetInfo info = []()
            {
                llvm::InitializeNativeTarget();
                llvm::InitializeNativeTargetAsmPrinter();
                llvm::InitializeNativeTargetAsmParser();
                HostTargetInfo h;
                h.triple = llvm::Triple(llvm::sys::getDefaultTargetTriple());
                std::string lookupErr;
                h.target = llvm::TargetRegistry::lookupTarget(h.triple, lookupErr);
                if (h.target)
                {
                    llvm::TargetOptions opt;
                    std::unique_ptr<llvm::TargetMachine> tm(
                        h.target->createTargetMachine(h.triple, "generic", "", opt, llvm::Reloc::PIC_));
                    if (tm)
                        h.layout = tm->createDataLayout();
                }
                return h;
            }();
            return info;
        }
    } // namespace

    CodeGen::CodeGen(const SemanticAnalyzer &sema, const std::string &moduleName,
                     const std::string &targetTriple)
        : sema_(sema),
          ctx_(std::make_unique<llvm::LLVMContext>()),
          module_(std::make_unique<llvm::Module>(moduleName, *ctx_)),
          builder_(std::make_unique<llvm::IRBuilder<>>(*ctx_))
    {
        const HostTargetInfo &host = getHostTargetInfo();
        if (targetTriple.empty() || targetTriple == host.triple.str())
        {
            module_->setTargetTriple(host.triple);
            if (host.target)
            {
                llvm::TargetOptions opt;
                targetMachine_.reset(host.target->createTargetMachine(
                    host.triple, "generic", "", opt, llvm::Reloc::PIC_));
                module_->setDataLayout(host.layout);
            }
        }
        else
        {
            llvm::InitializeAllTargetInfos();
            llvm::InitializeAllTargets();
            llvm::InitializeAllTargetMCs();
            llvm::InitializeAllAsmPrinters();
            llvm::Triple customTriple(llvm::Triple::normalize(targetTriple));
            module_->setTargetTriple(customTriple);
            std::string lookupErr;
            if (const llvm::Target *tgt = llvm::TargetRegistry::lookupTarget(customTriple, lookupErr))
            {
                llvm::TargetOptions opt;
                targetMachine_.reset(tgt->createTargetMachine(
                    customTriple, "generic", "", opt, llvm::Reloc::PIC_));
                if (targetMachine_)
                    module_->setDataLayout(targetMachine_->createDataLayout());
            }
            else
            {
                errors_.push_back("Unknown target triple '" + targetTriple + "': " + lookupErr);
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

    void CodeGen::pushScope()
    {
        namedValues_.emplace_back();
        deferScopes_.emplace_back();
    }

    void CodeGen::emitScopeDefers(const std::vector<CleanupItem> &defers, llvm::Value *skipObjPtr,
                                  bool isErrorReturn)
    {
        for (auto it = defers.rbegin(); it != defers.rend(); ++it)
        {
            if (builder_->GetInsertBlock()->hasTerminator())
                break;
            if (it->onErrorOnly && !isErrorReturn)
                continue;
            if (it->deferStmt)
            {
                genStmt(it->deferStmt);
            }
            else if (it->dtorFn && it->objPtr && it->objPtr != skipObjPtr)
            {
                builder_->CreateCall(it->dtorFn, {it->objPtr});
            }
        }
    }

    bool CodeGen::hasActiveErrDefers() const
    {
        for (const auto &scope : deferScopes_)
        {
            for (const auto &item : scope)
            {
                if (item.onErrorOnly)
                    return true;
            }
        }
        return false;
    }

    void CodeGen::emitAllDefers(llvm::Value *skipObjPtr, bool isErrorReturn)
    {
        for (size_t i = deferScopes_.size(); i > 0; --i)
        {
            if (deferScopes_[i - 1].empty())
                continue;
            auto defers = deferScopes_[i - 1];
            emitScopeDefers(defers, skipObjPtr, isErrorReturn);
        }
    }

    void CodeGen::popScope(bool emitDefers)
    {
        if (!deferScopes_.empty())
        {
            auto defers = std::move(deferScopes_.back());
            deferScopes_.pop_back();
            if (emitDefers && !builder_->GetInsertBlock()->hasTerminator())
            {
                emitScopeDefers(defers, nullptr, false);
            }
        }
        if (!namedValues_.empty())
            namedValues_.pop_back();
    }

    CodeGen::VarSlot *CodeGen::lookupVar(const std::string &name)
    {
        for (auto it = namedValues_.rbegin(); it != namedValues_.rend(); ++it)
        {
            auto found = it->find(name);
            if (found != it->end())
                return &found->second;
        }
        auto gIt = globalValues_.find(name);
        if (gIt != globalValues_.end())
            return &gIt->second;
        return nullptr;
    }

    llvm::AllocaInst *CodeGen::createEntryAlloca(llvm::Function *fn, llvm::Type *ty, const std::string &name)
    {
        llvm::IRBuilder<> tmp(&fn->getEntryBlock(), fn->getEntryBlock().begin());
        return tmp.CreateAlloca(ty, nullptr, name);
    }

    llvm::StructType *CodeGen::getSorgalType()
    {
        if (!sorgalStructType_)
        {
            sorgalStructType_ = llvm::StructType::create(*ctx_, {ptrTy_, i64Ty_}, "iyal.sorgal");
        }
        return sorgalStructType_;
    }

    llvm::Value *CodeGen::packSorgal(llvm::Value *ptrVal, llvm::Value *lenVal)
    {
        llvm::Value *agg = llvm::UndefValue::get(getSorgalType());
        agg = builder_->CreateInsertValue(agg, ptrVal, 0);
        agg = builder_->CreateInsertValue(agg, lenVal, 1);
        return agg;
    }

    llvm::Function *CodeGen::getOrDeclareRuntimeFn(llvm::StringRef name, llvm::Type *retTy,
                                                   llvm::ArrayRef<llvm::Type *> params, bool isVarArg)
    {
        if (llvm::Function *fn = module_->getFunction(name))
            return fn;
        auto *fnTy = llvm::FunctionType::get(retTy, params, isVarArg);
        return llvm::Function::Create(fnTy, llvm::Function::ExternalLinkage, name, module_.get());
    }

    llvm::Function *CodeGen::getMallocFn()
    {
        return getOrDeclareRuntimeFn("malloc", ptrTy_, {i64Ty_});
    }

    llvm::Function *CodeGen::getFreeFn()
    {
        return getOrDeclareRuntimeFn("free", voidTy_, {ptrTy_});
    }

    llvm::Function *CodeGen::getPutcharFn()
    {
        return getOrDeclareRuntimeFn("putchar", i32Ty_, {i32Ty_});
    }

    llvm::Function *CodeGen::getSnprintfFn()
    {
        return getOrDeclareRuntimeFn("snprintf", i32Ty_, {ptrTy_, i64Ty_, ptrTy_}, true);
    }

    llvm::Function *CodeGen::getPrintfFn()
    {
        return getOrDeclareRuntimeFn("printf", i32Ty_, {ptrTy_}, true);
    }

    llvm::Function *CodeGen::getStrlenFn()
    {
        return getOrDeclareRuntimeFn("strlen", i64Ty_, {ptrTy_});
    }

    llvm::Function *CodeGen::getMemcmpFn()
    {
        return getOrDeclareRuntimeFn("memcmp", i32Ty_, {ptrTy_, ptrTy_, i64Ty_});
    }

    llvm::Value *CodeGen::emitSorgalEquals(llvm::Value *lhs, llvm::Value *rhs)
    {
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        llvm::Value *lPtr = builder_->CreateExtractValue(lhs, 0, "seq.lptr");
        llvm::Value *lLen = builder_->CreateExtractValue(lhs, 1, "seq.llen");
        llvm::Value *rPtr = builder_->CreateExtractValue(rhs, 0, "seq.rptr");
        llvm::Value *rLen = builder_->CreateExtractValue(rhs, 1, "seq.rlen");
        llvm::Value *lenEq = builder_->CreateICmpEQ(lLen, rLen, "seq.leneq");

        llvm::BasicBlock *entryBB = builder_->GetInsertBlock();
        llvm::BasicBlock *nonEmptyBB = llvm::BasicBlock::Create(*ctx_, "seq.nonempty", fn);
        llvm::BasicBlock *cmpBB = llvm::BasicBlock::Create(*ctx_, "seq.cmp", fn);
        llvm::BasicBlock *doneBB = llvm::BasicBlock::Create(*ctx_, "seq.done", fn);

        builder_->CreateCondBr(lenEq, nonEmptyBB, doneBB);

        builder_->SetInsertPoint(nonEmptyBB);
        llvm::Value *isZero = builder_->CreateICmpEQ(lLen, llvm::ConstantInt::get(i64Ty_, 0), "seq.zero");
        builder_->CreateCondBr(isZero, doneBB, cmpBB);

        builder_->SetInsertPoint(cmpBB);
        llvm::Value *mcmp = builder_->CreateCall(getMemcmpFn(), {lPtr, rPtr, lLen}, "seq.mc");
        llvm::Value *bytesEq = builder_->CreateICmpEQ(mcmp, llvm::ConstantInt::get(i32Ty_, 0), "seq.beq");
        builder_->CreateBr(doneBB);

        builder_->SetInsertPoint(doneBB);
        llvm::PHINode *phi = builder_->CreatePHI(i1Ty_, 3, "seq.eq");
        phi->addIncoming(llvm::ConstantInt::getFalse(*ctx_), entryBB);
        phi->addIncoming(llvm::ConstantInt::getTrue(*ctx_), nonEmptyBB);
        phi->addIncoming(bytesEq, cmpBB);
        return phi;
    }

    llvm::Value *CodeGen::emitSorgalConcat(llvm::Value *lhs, llvm::Value *rhs)
    {
        llvm::Value *lPtr = builder_->CreateExtractValue(lhs, 0, "l.ptr");
        llvm::Value *lLen = builder_->CreateExtractValue(lhs, 1, "l.len");
        llvm::Value *rPtr = builder_->CreateExtractValue(rhs, 0, "r.ptr");
        llvm::Value *rLen = builder_->CreateExtractValue(rhs, 1, "r.len");
        llvm::Value *totalLen = builder_->CreateAdd(lLen, rLen, "cat.len");
        llvm::Value *allocLen = builder_->CreateAdd(totalLen, llvm::ConstantInt::get(i64Ty_, 1));
        llvm::Value *outPtr = builder_->CreateCall(getMallocFn(), {allocLen}, "cat.buf");
        builder_->CreateMemCpy(outPtr, llvm::Align(1), lPtr, llvm::Align(1), lLen);
        llvm::Value *dst2 = builder_->CreateGEP(i8Ty_, outPtr, lLen);
        builder_->CreateMemCpy(dst2, llvm::Align(1), rPtr, llvm::Align(1), rLen);
        builder_->CreateStore(llvm::ConstantInt::get(i8Ty_, 0),
                              builder_->CreateGEP(i8Ty_, outPtr, totalLen));
        return packSorgal(outPtr, totalLen);
    }

    std::pair<llvm::Value *, llvm::Value *> CodeGen::buildSorgalPartsRaw(
        const std::vector<std::pair<llvm::Value *, llvm::Value *>> &parts)
    {
        llvm::Value *totalLen = llvm::ConstantInt::get(i64Ty_, 0);
        for (const auto &p : parts)
        {
            totalLen = builder_->CreateAdd(totalLen, p.second);
        }
        llvm::Value *allocLen = builder_->CreateAdd(totalLen, llvm::ConstantInt::get(i64Ty_, 1));
        llvm::Value *outPtr = builder_->CreateCall(getMallocFn(), {allocLen}, "interp.buf");
        llvm::Value *offset = llvm::ConstantInt::get(i64Ty_, 0);
        for (const auto &p : parts)
        {
            llvm::Value *dst = builder_->CreateGEP(i8Ty_, outPtr, offset);
            builder_->CreateMemCpy(dst, llvm::Align(1), p.first, llvm::Align(1), p.second);
            offset = builder_->CreateAdd(offset, p.second);
        }
        builder_->CreateStore(llvm::ConstantInt::get(i8Ty_, 0),
                              builder_->CreateGEP(i8Ty_, outPtr, totalLen));
        return {outPtr, totalLen};
    }

    std::pair<llvm::Value *, llvm::Value *> CodeGen::formatValueToSorgalParts(
        llvm::Value *ev, const TypePtr &eTy, int depth)
    {
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        if (!ev || !eTy)
        {
            return {builder_->CreateGlobalString("<null>", "ip.null"), llvm::ConstantInt::get(i64Ty_, 6)};
        }
        if (eTy->kind == TypeKind::SORGAL)
        {
            return {builder_->CreateExtractValue(ev, 0, "ip.ptr"),
                    builder_->CreateExtractValue(ev, 1, "ip.len")};
        }
        if (eTy->kind == TypeKind::EZHUTHU)
        {
            llvm::AllocaInst *buf = createEntryAlloca(fn, llvm::ArrayType::get(i8Ty_, 1), "ip.ch");
            builder_->CreateStore(ev, buf);
            return {buf, llvm::ConstantInt::get(i64Ty_, 1)};
        }
        if (eTy->kind == TypeKind::BOOLIUM)
        {
            llvm::Value *tPtr = builder_->CreateGlobalString("aam", "ip.true");
            llvm::Value *fPtr = builder_->CreateGlobalString("illai", "ip.false");
            llvm::Value *ptrVal = builder_->CreateSelect(ev, tPtr, fPtr, "ip.bptr");
            llvm::Value *lenVal = builder_->CreateSelect(
                ev, llvm::ConstantInt::get(i64Ty_, 3), llvm::ConstantInt::get(i64Ty_, 5), "ip.blen");
            return {ptrVal, lenVal};
        }
        auto formatSnprintf = [&](unsigned bufSize, const char *fmtStr, llvm::Value *val,
                                  const char *bufName, const char *fmtName) -> std::pair<llvm::Value *, llvm::Value *>
        {
            llvm::AllocaInst *buf = createEntryAlloca(fn, llvm::ArrayType::get(i8Ty_, bufSize), bufName);
            llvm::Value *fmt = builder_->CreateGlobalString(fmtStr, fmtName);
            llvm::Value *n32 = builder_->CreateCall(
                getSnprintfFn(), {buf, llvm::ConstantInt::get(i64Ty_, bufSize), fmt, val});
            llvm::Value *isNeg = builder_->CreateICmpSLT(n32, llvm::ConstantInt::get(i32Ty_, 0));
            llvm::Value *clampedLo = builder_->CreateSelect(isNeg, llvm::ConstantInt::get(i32Ty_, 0), n32);
            llvm::Value *maxI32 = llvm::ConstantInt::get(i32Ty_, static_cast<int32_t>(bufSize - 1));
            llvm::Value *isTooBig = builder_->CreateICmpSGT(clampedLo, maxI32);
            llvm::Value *safeN = builder_->CreateSelect(isTooBig, maxI32, clampedLo);
            return {buf, builder_->CreateSExt(safeN, i64Ty_)};
        };

        if (eTy->isInteger())
        {
            llvm::Value *v64 = (ev->getType() == i64Ty_)
                                   ? ev
                                   : builder_->CreateIntCast(ev, i64Ty_, !eTy->isUnsigned());
            return formatSnprintf(32, eTy->isUnsigned() ? "%llu" : "%lld", v64, "ip.ibuf", "ip.ifmt");
        }
        if (eTy->isFloat())
        {
            llvm::Value *v64 = (ev->getType() == f64Ty_) ? ev : builder_->CreateFPExt(ev, f64Ty_);
            return formatSnprintf(64, "%g", v64, "ip.fbuf", "ip.ffmt");
        }
        if (eTy->isSimdVec() && depth < 4)
        {
            TypePtr laneTy = eTy->simdElementType();
            std::vector<std::pair<llvm::Value *, llvm::Value *>> parts;
            parts.push_back({builder_->CreateGlobalString("(", "ip.lp"), llvm::ConstantInt::get(i64Ty_, 1)});
            for (unsigned lane = 0; lane < 4; ++lane)
            {
                if (lane > 0)
                {
                    parts.push_back({builder_->CreateGlobalString(", ", "ip.cm"), llvm::ConstantInt::get(i64Ty_, 2)});
                }
                llvm::Value *lv = builder_->CreateExtractElement(ev, builder_->getInt32(lane));
                parts.push_back(formatValueToSorgalParts(lv, laneTy, depth + 1));
            }
            parts.push_back({builder_->CreateGlobalString(")", "ip.rp"), llvm::ConstantInt::get(i64Ty_, 1)});
            return buildSorgalPartsRaw(parts);
        }
        if (eTy->kind == TypeKind::STRUCT && depth < 4)
        {
            std::vector<std::pair<llvm::Value *, llvm::Value *>> parts;
            std::string prefix = eTy->name + " { ";
            parts.push_back({builder_->CreateGlobalString(prefix, "ip.st.hd"),
                             llvm::ConstantInt::get(i64Ty_, prefix.size())});
            for (size_t fi = 0; fi < eTy->fields.size(); ++fi)
            {
                if (fi > 0)
                {
                    parts.push_back({builder_->CreateGlobalString(", ", "ip.st.cm"), llvm::ConstantInt::get(i64Ty_, 2)});
                }
                std::string fldPrefix = eTy->fields[fi].name + ": ";
                parts.push_back({builder_->CreateGlobalString(fldPrefix, "ip.st.fn"),
                                 llvm::ConstantInt::get(i64Ty_, fldPrefix.size())});
                llvm::Value *fv = builder_->CreateExtractValue(ev, static_cast<unsigned>(fi));
                parts.push_back(formatValueToSorgalParts(fv, eTy->fields[fi].type, depth + 1));
            }
            parts.push_back({builder_->CreateGlobalString(" }", "ip.st.tl"), llvm::ConstantInt::get(i64Ty_, 2)});
            return buildSorgalPartsRaw(parts);
        }
        if (eTy->kind == TypeKind::TUPLE && depth < 4)
        {
            std::vector<std::pair<llvm::Value *, llvm::Value *>> parts;
            parts.push_back({builder_->CreateGlobalString("(", "ip.tup.lp"), llvm::ConstantInt::get(i64Ty_, 1)});
            for (size_t ti = 0; ti < eTy->tupleElements.size(); ++ti)
            {
                if (ti > 0)
                {
                    parts.push_back({builder_->CreateGlobalString(", ", "ip.tup.cm"), llvm::ConstantInt::get(i64Ty_, 2)});
                }
                llvm::Value *tv = builder_->CreateExtractValue(ev, static_cast<unsigned>(ti));
                parts.push_back(formatValueToSorgalParts(tv, eTy->tupleElements[ti], depth + 1));
            }
            parts.push_back({builder_->CreateGlobalString(")", "ip.tup.rp"), llvm::ConstantInt::get(i64Ty_, 1)});
            return buildSorgalPartsRaw(parts);
        }
        if (ev && ev->getType()->isPointerTy())
        {
            return formatSnprintf(32, "%p", ev, "ip.pbuf", "ip.pfmt");
        }
        return {builder_->CreateGlobalString("<aggregate>", "ip.agg"), llvm::ConstantInt::get(i64Ty_, 11)};
    }

    std::pair<llvm::Value *, llvm::Value *> CodeGen::formatExprToSorgalParts(const Expr *e)
    {
        return formatValueToSorgalParts(genExpr(e), sema_.getExprType(e), 0);
    }

    llvm::Value *CodeGen::emitBuiltinPrintCall(const CallExpr *call, bool addNewline)
    {
        if (call->args.empty())
        {
            if (addNewline)
            {
                builder_->CreateCall(getPutcharFn(), {llvm::ConstantInt::get(i32Ty_, 10)});
            }
            return nullptr;
        }
        std::vector<std::pair<llvm::Value *, llvm::Value *>> parts;
        if (call->args.size() == 1)
        {
            parts.push_back(formatExprToSorgalParts(call->args[0].get()));
        }
        else
        {
            auto *fmtLit = dynamic_cast<const StringLitExpr *>(call->args[0].get());
            auto segs = fmtLit ? SemanticAnalyzer::parsePrintFormatSegments(fmtLit->value)
                               : std::vector<std::string>{""};
            for (size_t i = 0; i < segs.size(); ++i)
            {
                if (!segs[i].empty())
                {
                    parts.push_back({builder_->CreateGlobalString(segs[i], "pr.lit"),
                                     llvm::ConstantInt::get(i64Ty_, segs[i].size())});
                }
                if (i + 1 < call->args.size())
                {
                    parts.push_back(formatExprToSorgalParts(call->args[i + 1].get()));
                }
            }
        }
        if (parts.empty())
        {
            if (addNewline)
            {
                builder_->CreateCall(getPutcharFn(), {llvm::ConstantInt::get(i32Ty_, 10)});
            }
            return nullptr;
        }
        if (parts.size() == 1)
        {
            llvm::Value *fmt = builder_->CreateGlobalString(addNewline ? "%.*s\n" : "%.*s", "pr.fmt");
            llvm::Value *len32 = builder_->CreateTrunc(parts[0].second, i32Ty_);
            builder_->CreateCall(getPrintfFn(), {fmt, len32, parts[0].first});
            return nullptr;
        }
        auto [bufPtr, bufLen] = buildSorgalPartsRaw(parts);
        llvm::Value *fmt = builder_->CreateGlobalString(addNewline ? "%.*s\n" : "%.*s", "pr.fmt");
        llvm::Value *len32 = builder_->CreateTrunc(bufLen, i32Ty_);
        builder_->CreateCall(getPrintfFn(), {fmt, len32, bufPtr});
        builder_->CreateCall(getFreeFn(), {bufPtr});
        return nullptr;
    }

    llvm::StructType *CodeGen::getSliceType()
    {
        if (!sliceStructType_)
        {
            sliceStructType_ = llvm::StructType::create(*ctx_, {ptrTy_, i64Ty_}, "iyal.slice");
        }
        return sliceStructType_;
    }

    llvm::Value *CodeGen::packSlice(llvm::Value *ptrVal, llvm::Value *lenVal)
    {
        llvm::Value *agg = llvm::UndefValue::get(getSliceType());
        agg = builder_->CreateInsertValue(agg, ptrVal, 0);
        agg = builder_->CreateInsertValue(agg, lenVal, 1);
        return agg;
    }

    llvm::StructType *CodeGen::getClosureType()
    {
        if (!closureStructType_)
        {
            closureStructType_ = llvm::StructType::create(*ctx_, {ptrTy_, ptrTy_}, "iyal.closure");
        }
        return closureStructType_;
    }

    llvm::Value *CodeGen::packClosure(llvm::Value *fnPtr, llvm::Value *envPtr)
    {
        llvm::Value *agg = llvm::UndefValue::get(getClosureType());
        agg = builder_->CreateInsertValue(agg, fnPtr, 0);
        agg = builder_->CreateInsertValue(agg, envPtr, 1);
        return agg;
    }

    llvm::Function *CodeGen::getOrCreateFnThunk(llvm::Function *rawFn)
    {
        std::string key = rawFn->getName().str();
        if (auto it = fnThunkCache_.find(key); it != fnThunkCache_.end())
        {
            return it->second;
        }
        auto *rawTy = rawFn->getFunctionType();
        std::vector<llvm::Type *> thunkParams{ptrTy_};
        for (unsigned i = 0; i < rawTy->getNumParams(); ++i)
        {
            thunkParams.push_back(rawTy->getParamType(i));
        }
        auto *thunkTy = llvm::FunctionType::get(rawTy->getReturnType(), thunkParams, rawTy->isVarArg());
        auto *thunkFn = llvm::Function::Create(
            thunkTy, llvm::Function::InternalLinkage, "__iyal_thunk_" + key, module_.get());

        llvm::BasicBlock *savedBB = builder_->GetInsertBlock();
        llvm::DebugLoc savedLoc = builder_->getCurrentDebugLocation();
        builder_->SetCurrentDebugLocation(llvm::DebugLoc());
        auto *entry = llvm::BasicBlock::Create(*ctx_, "entry", thunkFn);
        builder_->SetInsertPoint(entry);
        std::vector<llvm::Value *> callArgs;
        auto argIt = thunkFn->arg_begin();
        ++argIt; // skip unused __env
        for (; argIt != thunkFn->arg_end(); ++argIt)
        {
            callArgs.push_back(&*argIt);
        }
        llvm::Value *callRes = builder_->CreateCall(rawFn, callArgs);
        if (rawTy->getReturnType()->isVoidTy())
        {
            builder_->CreateRetVoid();
        }
        else
        {
            builder_->CreateRet(callRes);
        }
        if (savedBB)
            builder_->SetInsertPoint(savedBB);
        builder_->SetCurrentDebugLocation(savedLoc);
        fnThunkCache_[key] = thunkFn;
        return thunkFn;
    }

    llvm::Value *CodeGen::emitClosureCall(llvm::Value *closureVal, const TypePtr &fnType,
                                          const std::vector<const Expr *> &argExprs)
    {
        llvm::Value *fnPtr = builder_->CreateExtractValue(closureVal, 0, "closure.fn");
        llvm::Value *envPtr = builder_->CreateExtractValue(closureVal, 1, "closure.env");
        std::vector<llvm::Type *> pTys{ptrTy_};
        for (const auto &pt : fnType->paramTypes)
            pTys.push_back(toLLVMType(pt));
        auto *fnTy = llvm::FunctionType::get(toLLVMType(fnType->returnType), pTys, false);

        std::vector<llvm::Value *> args{envPtr};
        for (size_t i = 0; i < argExprs.size(); ++i)
        {
            llvm::Value *av = genExpr(argExprs[i]);
            if (i + 1 < pTys.size())
            {
                TypePtr dstParamTy = (i < fnType->paramTypes.size()) ? fnType->paramTypes[i] : nullptr;
                av = coerceValue(av, sema_.getExprType(argExprs[i]), pTys[i + 1], argExprs[i], dstParamTy);
            }
            args.push_back(av);
        }
        return builder_->CreateCall(fnTy, fnPtr, args);
    }

    llvm::StructType *CodeGen::getTraitObjType()
    {
        if (!traitObjStructType_)
        {
            traitObjStructType_ = llvm::StructType::create(*ctx_, {ptrTy_, ptrTy_}, "iyal.traitobj");
        }
        return traitObjStructType_;
    }

    llvm::Value *CodeGen::packTraitObj(llvm::Value *dataPtr, llvm::Value *vtablePtr)
    {
        llvm::Value *agg = llvm::UndefValue::get(getTraitObjType());
        agg = builder_->CreateInsertValue(agg, dataPtr, 0);
        agg = builder_->CreateInsertValue(agg, vtablePtr, 1);
        return agg;
    }

    const std::vector<std::string> &CodeGen::getVTableMethodOrder(const TypePtr &ifaceTy)
    {
        if (auto it = vtableSlotCache_.find(ifaceTy.get()); it != vtableSlotCache_.end())
        {
            return it->second;
        }
        std::vector<std::string> names;
        names.reserve(ifaceTy->methods.size());
        for (const auto &kv : ifaceTy->methods)
            names.push_back(kv.first);
        std::sort(names.begin(), names.end());
        auto [insIt, _] = vtableSlotCache_.emplace(ifaceTy.get(), std::move(names));
        return insIt->second;
    }

    llvm::GlobalVariable *CodeGen::getOrCreateVTable(const TypePtr &clsTy, const TypePtr &ifaceTy)
    {
        std::string key = clsTy->name + "__" + ifaceTy->name;
        if (auto it = vtableCache_.find(key); it != vtableCache_.end())
        {
            return it->second;
        }
        const auto &methodNames = getVTableMethodOrder(ifaceTy);

        std::vector<llvm::Constant *> entries;
        entries.reserve(methodNames.size());
        for (const auto &mName : methodNames)
        {
            llvm::Function *mFn = module_->getFunction(clsTy->name + "__" + mName);
            entries.push_back(mFn ? static_cast<llvm::Constant *>(mFn)
                                  : static_cast<llvm::Constant *>(llvm::ConstantPointerNull::get(ptrTy_)));
        }
        auto *arrTy = llvm::ArrayType::get(ptrTy_, entries.size());
        auto *init = llvm::ConstantArray::get(arrTy, entries);
        auto *gv = new llvm::GlobalVariable(
            *module_, arrTy, true, llvm::GlobalValue::InternalLinkage, init, "__vtable_" + key);
        vtableCache_[key] = gv;
        return gv;
    }

    std::vector<const Expr *> CodeGen::getEffectiveCallArgs(const CallExpr *call) const
    {
        const auto &resolved = sema_.getResolvedCallArgs(call);
        if (!resolved.empty())
            return resolved;
        std::vector<const Expr *> out;
        out.reserve(call->args.size());
        for (const auto &a : call->args)
            out.push_back(a.get());
        return out;
    }

    void CodeGen::appendCallArgs(std::vector<llvm::Value *> &args, const CallExpr *call,
                                 llvm::FunctionType *fnTy, size_t paramOffset, bool isExt,
                                 const TypePtr &calleeIyalFnTy)
    {
        auto effArgs = getEffectiveCallArgs(call);
        for (size_t ai = 0; ai < effArgs.size(); ++ai)
        {
            const Expr *a = effArgs[ai];
            TypePtr aTy = sema_.getExprType(a);
            if (isExt && aTy && aTy->kind == TypeKind::FUNCTION)
            {
                if (auto *id = dynamic_cast<const IdentExpr *>(a))
                {
                    std::string targetFn = sema_.resolveSymbolAlias(id->name);
                    if (llvm::Function *rawFn = module_->getFunction(targetFn))
                    {
                        args.push_back(rawFn);
                        continue;
                    }
                }
                if (auto *lam = dynamic_cast<const LambdaExpr *>(a))
                {
                    if (sema_.getLambdaCaptures(lam).empty())
                    {
                        args.push_back(genLambda(lam, true));
                        continue;
                    }
                    errors_.push_back("Capturing lambda cannot be passed as a raw C callback to '" +
                                      call->callee->loc.filename + "'");
                }
            }
            llvm::Value *av = genExpr(a);
            if (isExt && aTy->kind == TypeKind::SORGAL)
            {
                av = builder_->CreateExtractValue(av, 0, "cstr");
            }
            else if (ai + paramOffset < fnTy->getNumParams())
            {
                TypePtr dstParamTy = (calleeIyalFnTy && ai < calleeIyalFnTy->paramTypes.size())
                                         ? calleeIyalFnTy->paramTypes[ai]
                                         : nullptr;
                av = coerceValue(av, aTy, fnTy->getParamType(ai + paramOffset), a, dstParamTy);
            }
            args.push_back(av);
        }
    }

    llvm::Value *CodeGen::coerceValue(llvm::Value *val, const TypePtr &srcTy, llvm::Type *dstLLVM,
                                      const Expr *srcExpr, const TypePtr &dstTy)
    {
        if (dstLLVM == getSliceType() && srcTy && srcTy->kind == TypeKind::ARRAY)
        {
            llvm::Value *arrPtr = srcExpr ? genLValuePtr(srcExpr) : nullptr;
            if (!arrPtr && val)
            {
                llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                llvm::AllocaInst *tmp = createEntryAlloca(fn, val->getType(), "arr.slice.tmp");
                builder_->CreateStore(val, tmp);
                arrPtr = tmp;
            }
            return arrPtr ? packSlice(arrPtr, llvm::ConstantInt::get(i64Ty_, srcTy->arraySize)) : val;
        }
        if (dstTy && dstTy->kind == TypeKind::INTERFACE && srcTy && srcTy->kind != TypeKind::INTERFACE)
        {
            TypePtr clsTy = (srcTy->kind == TypeKind::POINTER && srcTy->elementType) ? srcTy->elementType : srcTy;
            if (clsTy && clsTy->kind == TypeKind::CLASS)
            {
                llvm::Value *dataPtr = val;
                if (srcTy->kind != TypeKind::POINTER)
                {
                    llvm::Type *clsLLVM = toLLVMType(clsTy);
                    uint64_t bytes = module_->getDataLayout().getTypeAllocSize(clsLLVM);
                    if (bytes == 0)
                        bytes = 1;
                    dataPtr = builder_->CreateCall(getMallocFn(), {llvm::ConstantInt::get(i64Ty_, bytes)}, "trait.box");
                    builder_->CreateStore(val, dataPtr);
                }
                llvm::GlobalVariable *vt = getOrCreateVTable(clsTy, dstTy);
                return packTraitObj(dataPtr, vt);
            }
        }
        if (dstTy && srcTy && val && val->getType() != dstLLVM)
        {
            if (srcTy->isInteger() && dstTy->isInteger() && dstLLVM->isIntegerTy())
            {
                return builder_->CreateIntCast(val, dstLLVM, !srcTy->isUnsigned());
            }
            if (srcTy->isFloat() && dstTy->isFloat() && dstLLVM->isFloatingPointTy())
            {
                return builder_->CreateFPCast(val, dstLLVM);
            }
        }
        return val;
    }

    void CodeGen::emitTrapUnless(llvm::Value *cond, const char *prefix)
    {
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, std::string(prefix) + ".pass", fn);
        llvm::BasicBlock *failBB = llvm::BasicBlock::Create(*ctx_, std::string(prefix) + ".trap", fn);
        builder_->CreateCondBr(cond, okBB, failBB);

        builder_->SetInsertPoint(failBB);
        llvm::Function *trapFn = llvm::Intrinsic::getOrInsertDeclaration(module_.get(), llvm::Intrinsic::trap);
        builder_->CreateCall(trapFn, {});
        builder_->CreateUnreachable();

        builder_->SetInsertPoint(okBB);
    }

    void CodeGen::emitBoundsCheck(llvm::Value *idxVal, llvm::Value *lenVal)
    {
        llvm::Value *idx64 = (idxVal->getType() == i64Ty_)
                                 ? idxVal
                                 : builder_->CreateIntCast(idxVal, i64Ty_, true);
        llvm::Value *ok = builder_->CreateICmpULT(idx64, lenVal, "bounds.ok");
        emitTrapUnless(ok, "bounds");
    }

    void CodeGen::emitSliceBoundsCheck(llvm::Value *startVal, llvm::Value *endVal,
                                       llvm::Value *totalLenVal, bool checkUpper)
    {
        llvm::Value *s64 = (startVal->getType() == i64Ty_) ? startVal : builder_->CreateIntCast(startVal, i64Ty_, true);
        llvm::Value *e64 = (endVal->getType() == i64Ty_) ? endVal : builder_->CreateIntCast(endVal, i64Ty_, true);
        llvm::Value *ok = builder_->CreateICmpULE(s64, e64, "slice.order.ok");
        if (checkUpper && totalLenVal)
        {
            llvm::Value *upperOk = builder_->CreateICmpULE(e64, totalLenVal, "slice.upper.ok");
            ok = builder_->CreateAnd(ok, upperOk, "slice.bounds.ok");
        }
        emitTrapUnless(ok, "slice");
    }

    llvm::Type *CodeGen::toLLVMType(const TypePtr &type)
    {
        if (!type)
            return voidTy_;
        switch (type->kind)
        {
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
        case TypeKind::EN64:
        case TypeKind::UEN64:
        case TypeKind::ALAVU:
        case TypeKind::UALAVU:
            return i64Ty_;
        case TypeKind::ENUM:
        {
            if (!type->isTaggedUnion())
            {
                return i64Ty_;
            }
            auto it = structTypes_.find(type->name);
            if (it != structTypes_.end())
                return it->second;
            uint64_t maxPayload = 8;
            for (const auto &kv : type->enumPayloads)
            {
                uint64_t sz = module_->getDataLayout().getTypeAllocSize(toLLVMType(kv.second));
                if (sz > maxPayload)
                    maxPayload = sz;
            }
            auto *st = llvm::StructType::create(*ctx_, type->name);
            st->setBody({i64Ty_, llvm::ArrayType::get(i8Ty_, maxPayload)});
            structTypes_[type->name] = st;
            return st;
        }
        case TypeKind::THASAM32:
            return f32Ty_;
        case TypeKind::THASAM64:
            return f64Ty_;
        case TypeKind::BOOLIUM:
            return i1Ty_;
        case TypeKind::INMAI:
            return voidTy_;
        case TypeKind::V4F32:
            return llvm::FixedVectorType::get(f32Ty_, 4);
        case TypeKind::V4F64:
            return llvm::FixedVectorType::get(f64Ty_, 4);
        case TypeKind::V4I32:
            return llvm::FixedVectorType::get(i32Ty_, 4);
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
        case TypeKind::TUPLE:
        {
            std::vector<llvm::Type *> elems;
            elems.reserve(type->tupleElements.size());
            for (const auto &el : type->tupleElements)
                elems.push_back(toLLVMType(el));
            return llvm::StructType::get(*ctx_, elems);
        }
        case TypeKind::STRUCT:
        case TypeKind::CLASS:
        {
            auto it = structTypes_.find(type->name);
            if (it != structTypes_.end())
                return it->second;
            auto *st = llvm::StructType::create(*ctx_, type->name);
            structTypes_[type->name] = st;
            std::vector<llvm::Type *> elems;
            for (const auto &f : type->fields)
            {
                elems.push_back(toLLVMType(f.type));
            }
            st->setBody(elems, type->isPacked);
            return st;
        }
        default:
            return i64Ty_;
        }
    }

    void CodeGen::registerTypeDecl(const Stmt *stmt)
    {
        if (auto *st = dynamic_cast<const StructDecl *>(stmt))
        {
            TypePtr t = sema_.lookupType(st->name);
            if (t)
            {
                iyalTypes_[st->name] = t;
                toLLVMType(t);
            }
        }
        else if (auto *cls = dynamic_cast<const ClassDecl *>(stmt))
        {
            TypePtr t = sema_.lookupType(cls->name);
            if (t)
            {
                iyalTypes_[cls->name] = t;
                toLLVMType(t);
            }
        }
        else if (auto *en = dynamic_cast<const EnumDecl *>(stmt))
        {
            TypePtr t = sema_.lookupType(en->name);
            if (t)
                iyalTypes_[en->name] = t;
        }
    }

    llvm::Type *CodeGen::typeNodeToLLVM(const TypeNode *node)
    {
        if (!node)
            return voidTy_;
        if (auto *prim = dynamic_cast<const PrimitiveTypeNode *>(node))
        {
            TypePtr t = types::fromTokenKind(prim->kind);
            return t ? toLLVMType(t) : i64Ty_;
        }
        if (dynamic_cast<const NamedTypeNode *>(node))
        {
            return toLLVMType(sema_.lookupTypeNode(node));
        }
        if (dynamic_cast<const PointerTypeNode *>(node))
        {
            return ptrTy_;
        }
        if (dynamic_cast<const FuncTypeNode *>(node))
        {
            return getClosureType();
        }
        if (auto *arr = dynamic_cast<const ArrayTypeNode *>(node))
        {
            TypePtr resolved = sema_.lookupTypeNode(node);
            if (resolved && resolved->kind == TypeKind::ARRAY)
                return toLLVMType(resolved);
            return llvm::ArrayType::get(typeNodeToLLVM(arr->elementType.get()), arr->size);
        }
        if (dynamic_cast<const SliceTypeNode *>(node))
        {
            return getSliceType();
        }
        if (auto *tup = dynamic_cast<const TupleTypeNode *>(node))
        {
            std::vector<llvm::Type *> elems;
            elems.reserve(tup->elements.size());
            for (const auto &el : tup->elements)
                elems.push_back(typeNodeToLLVM(el.get()));
            return llvm::StructType::get(*ctx_, elems);
        }
        return i64Ty_;
    }

    void CodeGen::declareFunction(const FuncDecl *fn, const std::string &mangledName,
                                  const TypePtr &ownerClass, bool linkOnceOdr)
    {
        TypePtr fnIyalTy = ownerClass ? nullptr : sema_.lookupValueType(fn->name);
        if (ownerClass && ownerClass->methods.count(fn->name))
        {
            fnIyalTy = ownerClass->methods.at(fn->name).funcType;
        }
        std::vector<llvm::Type *> paramTys;
        if (ownerClass)
        {
            paramTys.push_back(ptrTy_); // suya: *ClassName
        }
        for (size_t i = 0; i < fn->params.size(); ++i)
        {
            TypePtr pt = (fnIyalTy && i < fnIyalTy->paramTypes.size()) ? fnIyalTy->paramTypes[i] : nullptr;
            paramTys.push_back(pt ? toLLVMType(pt) : typeNodeToLLVM(fn->params[i].type.get()));
        }

        llvm::Type *retTy = (fnIyalTy && fnIyalTy->returnType)
                                ? toLLVMType(fnIyalTy->returnType)
                                : (fn->returnType ? typeNodeToLLVM(fn->returnType.get()) : voidTy_);
        auto *fnType = llvm::FunctionType::get(retTy, paramTys, false);
        auto linkage = linkOnceOdr ? llvm::Function::LinkOnceODRLinkage : llvm::Function::ExternalLinkage;
        auto *llvmFn = llvm::Function::Create(fnType, linkage, mangledName, module_.get());
        if (fn->isInline)
            llvmFn->addFnAttr(llvm::Attribute::AlwaysInline);
        if (fn->isNoInline)
            llvmFn->addFnAttr(llvm::Attribute::NoInline);
        if (fn->isNaked)
            llvmFn->addFnAttr(llvm::Attribute::Naked);
        if (sanitizeAsan_ && !fn->isNaked)
            llvmFn->addFnAttr(llvm::Attribute::SanitizeAddress);
    }

    void CodeGen::declareExtern(const ExternDecl *ext)
    {
        if (externLLVMFuncs_.count(ext->name))
            return;
        std::string linkSym = ext->linkName.empty() ? ext->name : ext->linkName;
        externFuncs_.insert(ext->name);
        externFuncs_.insert(linkSym);
        auto toExternTy = [&](const TypeNode *n) -> llvm::Type *
        {
            if (auto *p = dynamic_cast<const PrimitiveTypeNode *>(n))
            {
                if (p->kind == TokenKind::KW_SORGAL)
                    return ptrTy_;
            }
            if (dynamic_cast<const FuncTypeNode *>(n))
            {
                return ptrTy_; // Raw C function pointer
            }
            return typeNodeToLLVM(n);
        };
        std::vector<llvm::Type *> paramTys;
        paramTys.reserve(ext->params.size());
        for (const auto &p : ext->params)
        {
            paramTys.push_back(toExternTy(p.type.get()));
        }
        llvm::Type *retTy = ext->returnType ? toExternTy(ext->returnType.get()) : voidTy_;
        auto *fnType = llvm::FunctionType::get(retTy, paramTys, ext->isVariadic);
        llvm::Function *fn = module_->getFunction(linkSym);
        if (!fn)
        {
            fn = llvm::Function::Create(fnType, llvm::Function::ExternalLinkage, linkSym, module_.get());
        }
        externLLVMFuncs_[ext->name] = fn;
    }

    llvm::Function *CodeGen::lookupCalleeFunction(const std::string &name) const
    {
        if (auto it = externLLVMFuncs_.find(name); it != externLLVMFuncs_.end() && it->second)
        {
            return it->second;
        }
        return module_->getFunction(name);
    }

    llvm::DISubprogram *CodeGen::attachDebugFunction(llvm::Function *fn, const std::string &name, uint32_t line)
    {
        if (!diBuilder_ || !diFile_ || !fn)
            return nullptr;
        uint32_t l = (line > 0) ? line : 1;
        auto *subTy = diBuilder_->createSubroutineType(diBuilder_->getOrCreateTypeArray({}));
        auto *sp = diBuilder_->createFunction(
            diFile_, name, name, diFile_, l, subTy, l,
            llvm::DINode::FlagPrototyped, llvm::DISubprogram::SPFlagDefinition);
        fn->setSubprogram(sp);
        return sp;
    }

    void CodeGen::setDebugLocation(const SourceLocation &loc)
    {
        if (!diBuilder_ || !currentDIScope_)
            return;
        uint32_t l = (loc.line > 0) ? loc.line : 1;
        uint32_t c = (loc.column > 0) ? loc.column : 1;
        builder_->SetCurrentDebugLocation(llvm::DILocation::get(*ctx_, l, c, currentDIScope_));
    }

    bool CodeGen::generate(const Program &program, bool emitDebugInfo, const std::string &sourceFile,
                           bool testMode, const std::string &onlyModulePath)
    {
        errors_.clear();
        namedValues_.clear();
        vtableSlotCache_.clear();
        vtableCache_.clear();
        fnThunkCache_.clear();
        testFuncs_.clear();
        testFailGlobal_ = nullptr;
        testMode_ = testMode;
        pushScope();

        auto canonPathStr = [](const std::string &p) -> std::string
        {
            if (p.empty())
                return "";
            std::error_code ec;
            auto cp = std::filesystem::weakly_canonical(std::filesystem::path(p), ec);
            return ec ? p : cp.string();
        };
        const std::string targetUnitCanon = canonPathStr(onlyModulePath);
        auto isOwnedByUnit = [&](const std::string &locFile) -> bool
        {
            if (onlyModulePath.empty())
                return true;
            if (locFile == onlyModulePath)
                return true;
            return !targetUnitCanon.empty() && canonPathStr(locFile) == targetUnitCanon;
        };

        if (emitDebugInfo)
        {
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

        auto processPass1 = [&](const Stmt *d, bool isInstantiatedDecl)
        {
            bool linkOnce = !onlyModulePath.empty() && isInstantiatedDecl;
            registerTypeDecl(d);
            if (auto *fn = dynamic_cast<const FuncDecl *>(d))
            {
                if (!fn->typeParams.empty())
                    return;
                std::string irName = (fn->name == "thodakkam") ? "__iyal_thodakkam" : fn->name;
                declareFunction(fn, irName, nullptr, linkOnce);
            }
            else if (auto *ext = dynamic_cast<const ExternDecl *>(d))
            {
                declareExtern(ext);
            }
            else if (auto *cls = dynamic_cast<const ClassDecl *>(d))
            {
                if (!cls->typeParams.empty())
                    return;
                TypePtr clsTy = sema_.lookupType(cls->name);
                auto linkage = linkOnce ? llvm::Function::LinkOnceODRLinkage : llvm::Function::ExternalLinkage;
                for (size_t i = 0; i < cls->constructors.size(); ++i)
                {
                    std::string ctorName = cls->name + "__uruvakku_" + std::to_string(i);
                    std::vector<llvm::Type *> cParams{ptrTy_};
                    for (size_t j = 0; j < cls->constructors[i].params.size(); ++j)
                    {
                        TypePtr pt = (clsTy && i < clsTy->constructorTypes.size() &&
                                      j < clsTy->constructorTypes[i]->paramTypes.size())
                                         ? clsTy->constructorTypes[i]->paramTypes[j]
                                         : nullptr;
                        cParams.push_back(pt ? toLLVMType(pt) : typeNodeToLLVM(cls->constructors[i].params[j].type.get()));
                    }
                    auto *cFnTy = llvm::FunctionType::get(voidTy_, cParams, false);
                    llvm::Function::Create(cFnTy, linkage, ctorName, module_.get());
                }
                for (const auto &m : cls->methods)
                {
                    if (!m->typeParams.empty())
                        continue;
                    declareFunction(m.get(), cls->name + "__" + m->name, clsTy, linkOnce);
                }
                if (cls->destructor)
                {
                    auto *dFnTy = llvm::FunctionType::get(voidTy_, {ptrTy_}, false);
                    llvm::Function::Create(dFnTy, linkage, cls->name + "__azhi", module_.get());
                }
            }
            else if (auto *extb = dynamic_cast<const ExtBlockDecl *>(d))
            {
                TypePtr targetTy = sema_.lookupType(extb->targetName);
                if (!targetTy)
                    return;
                for (const auto &m : extb->methods)
                {
                    if (!m->typeParams.empty())
                        continue;
                    declareFunction(m.get(), extb->targetName + "__" + m->name, targetTy, linkOnce);
                }
            }
            else if (auto *vd = dynamic_cast<const VarDeclStmt *>(d))
            {
                TypePtr ty = sema_.getVarType(vd);
                llvm::Type *llvmTy = toLLVMType(ty);
                bool owned = isOwnedByUnit(vd->loc.filename);
                llvm::Constant *initConst = nullptr;
                if (owned)
                {
                    initConst = llvm::Constant::getNullValue(llvmTy);
                    int64_t foldedInt = 0;
                    if (ty && ty->isInteger() && sema_.evalConstIntPublic(vd->initializer.get(), foldedInt))
                    {
                        initConst = llvm::ConstantInt::get(llvmTy, static_cast<uint64_t>(foldedInt));
                    }
                    else if (auto *il = dynamic_cast<const IntLitExpr *>(vd->initializer.get()))
                    {
                        initConst = llvm::ConstantInt::get(llvmTy, il->value);
                    }
                    else if (auto *fl = dynamic_cast<const FloatLitExpr *>(vd->initializer.get()))
                    {
                        initConst = llvm::ConstantFP::get(llvmTy, fl->value);
                    }
                    else if (auto *bl = dynamic_cast<const BoolLitExpr *>(vd->initializer.get()))
                    {
                        initConst = llvm::ConstantInt::get(llvmTy, bl->value ? 1 : 0);
                    }
                    else if (auto *cl = dynamic_cast<const CharLitExpr *>(vd->initializer.get()))
                    {
                        initConst = llvm::ConstantInt::get(llvmTy, static_cast<uint8_t>(cl->value));
                    }
                }
                auto gvLinkage = onlyModulePath.empty() ? llvm::GlobalValue::InternalLinkage
                                                        : llvm::GlobalValue::ExternalLinkage;
                auto *gv = new llvm::GlobalVariable(
                    *module_, llvmTy, vd->isConst, gvLinkage, initConst, vd->name);
                if (ty && ty->alignment > 0)
                    gv->setAlignment(llvm::Align(ty->alignment));
                globalValues_[vd->name] = VarSlot{gv, llvmTy, ty};
            }
            else if (auto *ga = dynamic_cast<const GlobalAsmDecl *>(d))
            {
                if (isOwnedByUnit(ga->loc.filename) && !ga->code.empty())
                {
                    llvm::Triple asmTrip(module_->getTargetTriple());
                    std::string asmText = (ga->isIntel && asmTrip.isX86())
                                              ? (".intel_syntax noprefix\n" + ga->code + "\n.att_syntax prefix\n")
                                              : (ga->code + "\n");
                    module_->appendModuleInlineAsm(asmText);
                }
            }
        };

        std::string targetOs, targetArch;
        llvm::Triple tgtTrip(module_->getTargetTriple());
        resolveTargetOsAndArch(tgtTrip.str(), targetOs, targetArch);

        if (testMode_)
        {
            testFailGlobal_ = new llvm::GlobalVariable(
                *module_, i64Ty_, false, llvm::GlobalValue::InternalLinkage,
                llvm::ConstantInt::get(i64Ty_, 0), "__iyal_test_failed");
            size_t testIdx = 0;
            for (const auto &decl : program.declarations)
            {
                if (!stmtMatchesTarget(decl.get(), targetOs, targetArch))
                    continue;
                if (auto *td = dynamic_cast<const TestDecl *>(decl.get()))
                {
                    if (!isOwnedByUnit(td->loc.filename))
                        continue;
                    std::string tName = "__iyal_test_" + std::to_string(testIdx++);
                    auto *tFnTy = llvm::FunctionType::get(voidTy_, false);
                    auto *tFn = llvm::Function::Create(tFnTy, llvm::Function::InternalLinkage, tName, module_.get());
                    testFuncs_.push_back({td->name, tFn});
                }
            }
        }

        // Pass 1: register types & declare functions (including monomorphized generics)
        for (const auto &decl : program.declarations)
        {
            if (stmtMatchesTarget(decl.get(), targetOs, targetArch))
                processPass1(decl.get(), false);
        }
        for (const auto &decl : sema_.instantiatedDecls())
        {
            if (stmtMatchesTarget(decl.get(), targetOs, targetArch))
                processPass1(decl.get(), true);
        }

        // Pass 2: generate function bodies
        for (const auto &decl : program.declarations)
        {
            if (stmtMatchesTarget(decl.get(), targetOs, targetArch) && isOwnedByUnit(decl->loc.filename))
                genTopLevel(decl.get());
        }
        for (const auto &decl : sema_.instantiatedDecls())
        {
            if (stmtMatchesTarget(decl.get(), targetOs, targetArch))
                genTopLevel(decl.get());
        }

        if (testMode_)
        {
            size_t testIdx = 0;
            for (const auto &decl : program.declarations)
            {
                if (!stmtMatchesTarget(decl.get(), targetOs, targetArch))
                    continue;
                if (auto *td = dynamic_cast<const TestDecl *>(decl.get()))
                {
                    if (!isOwnedByUnit(td->loc.filename))
                        continue;
                    if (testIdx < testFuncs_.size())
                    {
                        llvm::Function *tFn = testFuncs_[testIdx++].second;
                        llvm::DIScope *prevDIScope = currentDIScope_;
                        if (diBuilder_)
                        {
                            currentDIScope_ = attachDebugFunction(tFn, tFn->getName().str(), td->loc.line);
                            setDebugLocation(td->loc);
                        }
                        auto *entry = llvm::BasicBlock::Create(*ctx_, "entry", tFn);
                        builder_->SetInsertPoint(entry);
                        pushScope();
                        genBlock(td->body.get(), false);
                        if (!builder_->GetInsertBlock()->hasTerminator())
                        {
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

        if (testMode_ && (onlyModulePath.empty() || !testFuncs_.empty()))
        {
            llvm::Function *printfFn = getPrintfFn();
            auto *mainTy = llvm::FunctionType::get(i32Ty_, {i32Ty_, ptrTy_}, false);
            auto *mainFn = llvm::Function::Create(mainTy, llvm::Function::ExternalLinkage, "main", module_.get());
            auto *entry = llvm::BasicBlock::Create(*ctx_, "entry", mainFn);
            builder_->SetInsertPoint(entry);

            llvm::Value *passedAlloca = createEntryAlloca(mainFn, i64Ty_, "passed.cnt");
            llvm::Value *failedAlloca = createEntryAlloca(mainFn, i64Ty_, "failed.cnt");
            builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), passedAlloca);
            builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), failedAlloca);

            llvm::Value *passFmt = builder_->CreateGlobalString("[PASS] %s\n", "test.pass.fmt");
            llvm::Value *failFmt = builder_->CreateGlobalString("[FAIL] %s\n", "test.fail.fmt");
            for (const auto &tf : testFuncs_)
            {
                llvm::Value *before = builder_->CreateLoad(i64Ty_, testFailGlobal_);
                builder_->CreateCall(tf.second, {});
                llvm::Value *after = builder_->CreateLoad(i64Ty_, testFailGlobal_);
                llvm::Value *ok = builder_->CreateICmpEQ(before, after);
                llvm::Value *tStr = builder_->CreateGlobalString(tf.first, "test.name");

                llvm::BasicBlock *pBB = llvm::BasicBlock::Create(*ctx_, "t.pass", mainFn);
                llvm::BasicBlock *fBB = llvm::BasicBlock::Create(*ctx_, "t.fail", mainFn);
                llvm::BasicBlock *nBB = llvm::BasicBlock::Create(*ctx_, "t.next", mainFn);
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
            llvm::Value *pTotal = builder_->CreateLoad(i64Ty_, passedAlloca);
            llvm::Value *fTotal = builder_->CreateLoad(i64Ty_, failedAlloca);
            llvm::Value *sumFmt = builder_->CreateGlobalString("Summary: %lld passed, %lld failed.\n", "test.sum.fmt");
            builder_->CreateCall(printfFn, {sumFmt, pTotal, fTotal});
            llvm::Value *hasFail = builder_->CreateICmpSGT(fTotal, llvm::ConstantInt::get(i64Ty_, 0));
            builder_->CreateRet(builder_->CreateSelect(hasFail, llvm::ConstantInt::get(i32Ty_, 1),
                                                       llvm::ConstantInt::get(i32Ty_, 0)));
        }
        else if (llvm::Function *thodakkamFn = emitMain_ ? module_->getFunction("__iyal_thodakkam") : nullptr)
        {
            if (!onlyModulePath.empty() && thodakkamFn->isDeclaration())
            {
                thodakkamFn = nullptr;
            }
            if (thodakkamFn)
            {
                bool takesArgs = (thodakkamFn->arg_size() == 1 &&
                                  thodakkamFn->getFunctionType()->getParamType(0) == getSliceType());
                std::vector<llvm::Type *> mainParams;
                if (takesArgs)
                {
                    mainParams = {i32Ty_, ptrTy_};
                }
                auto *mainTy = llvm::FunctionType::get(i32Ty_, mainParams, false);
                auto *mainFn = llvm::Function::Create(mainTy, llvm::Function::ExternalLinkage, "main", module_.get());
                auto *entry = llvm::BasicBlock::Create(*ctx_, "entry", mainFn);
                builder_->SetInsertPoint(entry);

                llvm::Value *res = nullptr;
                llvm::Value *argsBufToFree = nullptr;
                if (takesArgs)
                {
                    auto argIt = mainFn->arg_begin();
                    llvm::Value *argcVal = &*argIt++;
                    llvm::Value *argvVal = &*argIt;
                    llvm::Value *argc64 = builder_->CreateSExt(argcVal, i64Ty_, "argc64");

                    llvm::Function *strlenFn = getStrlenFn();
                    uint64_t elemSz = module_->getDataLayout().getTypeAllocSize(getSorgalType());
                    llvm::Value *bufBytes = builder_->CreateMul(argc64, llvm::ConstantInt::get(i64Ty_, elemSz));
                    llvm::Value *argsBuf = builder_->CreateCall(getMallocFn(), {bufBytes}, "args.buf");
                    argsBufToFree = argsBuf;

                    llvm::AllocaInst *idxAlloca = createEntryAlloca(mainFn, i64Ty_, "arg.idx");
                    builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), idxAlloca);

                    llvm::BasicBlock *condBB = llvm::BasicBlock::Create(*ctx_, "argv.cond", mainFn);
                    llvm::BasicBlock *bodyBB = llvm::BasicBlock::Create(*ctx_, "argv.body", mainFn);
                    llvm::BasicBlock *doneBB = llvm::BasicBlock::Create(*ctx_, "argv.done", mainFn);
                    builder_->CreateBr(condBB);

                    builder_->SetInsertPoint(condBB);
                    llvm::Value *curI = builder_->CreateLoad(i64Ty_, idxAlloca);
                    builder_->CreateCondBr(builder_->CreateICmpSLT(curI, argc64), bodyBB, doneBB);

                    builder_->SetInsertPoint(bodyBB);
                    llvm::Value *cstr = builder_->CreateLoad(ptrTy_, builder_->CreateGEP(ptrTy_, argvVal, curI));
                    llvm::Value *slen = builder_->CreateCall(strlenFn, {cstr});
                    llvm::Value *sorg = packSorgal(cstr, slen);
                    builder_->CreateStore(sorg, builder_->CreateGEP(getSorgalType(), argsBuf, curI));
                    builder_->CreateStore(builder_->CreateAdd(curI, llvm::ConstantInt::get(i64Ty_, 1)), idxAlloca);
                    builder_->CreateBr(condBB);

                    builder_->SetInsertPoint(doneBB);
                    llvm::Value *argsSlice = packSlice(argsBuf, argc64);
                    res = builder_->CreateCall(thodakkamFn, {argsSlice});
                }
                else
                {
                    res = builder_->CreateCall(thodakkamFn, {});
                }
                if (argsBufToFree)
                {
                    builder_->CreateCall(getFreeFn(), {argsBufToFree});
                }
                if (res && res->getType()->isIntegerTy())
                {
                    llvm::Value *exitCode = (res->getType() == i32Ty_)
                                                ? res
                                                : builder_->CreateIntCast(res, i32Ty_, true);
                    builder_->CreateRet(exitCode);
                }
                else
                {
                    builder_->CreateRet(llvm::ConstantInt::get(i32Ty_, 0));
                }
            }
        }

        if (diBuilder_)
        {
            diBuilder_->finalize();
        }

        std::string verifyErr;
        llvm::raw_string_ostream os(verifyErr);
        if (llvm::verifyModule(*module_, &os))
        {
            errors_.push_back("LLVM IR verification failed: " + os.str());
            return false;
        }
        return errors_.empty();
    }

    void CodeGen::genTopLevel(const Stmt *stmt)
    {
        if (auto *fn = dynamic_cast<const FuncDecl *>(stmt))
        {
            if (!fn->typeParams.empty())
                return;
            std::string irName = (fn->name == "thodakkam") ? "__iyal_thodakkam" : fn->name;
            genFunc(fn, irName);
        }
        else if (auto *cls = dynamic_cast<const ClassDecl *>(stmt))
        {
            if (!cls->typeParams.empty())
                return;
            genClass(cls);
        }
        else if (auto *extb = dynamic_cast<const ExtBlockDecl *>(stmt))
        {
            TypePtr targetTy = sema_.lookupType(extb->targetName);
            if (!targetTy)
                return;
            TypePtr prevClass = currentClass_;
            currentClass_ = targetTy;
            for (const auto &m : extb->methods)
            {
                if (!m->typeParams.empty())
                    continue;
                genFunc(m.get(), extb->targetName + "__" + m->name, targetTy);
            }
            currentClass_ = prevClass;
        }
    }

    void CodeGen::genFunc(const FuncDecl *fn, const std::string &mangledName, const TypePtr &ownerClass)
    {
        llvm::Function *llvmFn = module_->getFunction(mangledName);
        if (!llvmFn)
            return;

        llvm::DIScope *prevDIScope = currentDIScope_;
        if (diBuilder_)
        {
            currentDIScope_ = attachDebugFunction(llvmFn, mangledName, fn->loc.line);
            setDebugLocation(fn->loc);
        }

        auto *entry = llvm::BasicBlock::Create(*ctx_, "entry", llvmFn);
        builder_->SetInsertPoint(entry);
        pushScope();

        TypePtr fnIyalTy = ownerClass ? nullptr : sema_.lookupValueType(fn->name);
        if (ownerClass && ownerClass->methods.count(fn->name))
        {
            fnIyalTy = ownerClass->methods.at(fn->name).funcType;
        }
        TypePtr prevRetTy = currentReturnType_;
        currentReturnType_ = fnIyalTy ? fnIyalTy->returnType : sema_.lookupTypeNode(fn->returnType.get());
        if (fn->isNaked)
        {
            genBlock(fn->body.get(), false);
            if (!builder_->GetInsertBlock()->hasTerminator())
            {
                builder_->CreateUnreachable();
            }
            currentReturnType_ = prevRetTy;
            currentDIScope_ = prevDIScope;
            builder_->SetCurrentDebugLocation(llvm::DebugLoc());
            popScope(false);
            return;
        }
        bindParamSlots(llvmFn, fn->params, fnIyalTy, ownerClass);

        llvm::Value *tailRetVal = genBlockValue(fn->body.get(), currentReturnType_, false);

        if (!builder_->GetInsertBlock()->hasTerminator())
        {
            emitAllDefers();
            if (!builder_->GetInsertBlock()->hasTerminator())
            {
                if (llvmFn->getReturnType()->isVoidTy())
                {
                    builder_->CreateRetVoid();
                }
                else if (tailRetVal && fn->body && fn->body->tailExpr)
                {
                    builder_->CreateRet(coerceValue(tailRetVal, sema_.getExprType(fn->body->tailExpr.get()),
                                                    llvmFn->getReturnType(), fn->body->tailExpr.get(), currentReturnType_));
                }
                else
                {
                    builder_->CreateRet(llvm::Constant::getNullValue(llvmFn->getReturnType()));
                }
            }
        }

        currentReturnType_ = prevRetTy;
        currentDIScope_ = prevDIScope;
        builder_->SetCurrentDebugLocation(llvm::DebugLoc());
        popScope(false);
    }

    void CodeGen::bindParamSlots(llvm::Function *llvmFn,
                                 const std::vector<Param> &params,
                                 const TypePtr &fnIyalTy,
                                 const TypePtr &suyaClass)
    {
        auto argIt = llvmFn->arg_begin();
        if (suyaClass)
        {
            argIt->setName("suya");
            llvm::AllocaInst *suyaAlloca = createEntryAlloca(llvmFn, argIt->getType(), "suya");
            builder_->CreateStore(&*argIt, suyaAlloca);
            (*namedValues_.rbegin())["suya"] = VarSlot{suyaAlloca, argIt->getType(), types::pointer(suyaClass)};
            ++argIt;
        }
        for (size_t i = 0; i < params.size(); ++i, ++argIt)
        {
            const auto &p = params[i];
            argIt->setName(p.name);
            llvm::AllocaInst *alloca = createEntryAlloca(llvmFn, argIt->getType(), p.name);
            builder_->CreateStore(&*argIt, alloca);
            TypePtr pt = (fnIyalTy && i < fnIyalTy->paramTypes.size()) ? fnIyalTy->paramTypes[i] : nullptr;
            if (!pt)
            {
                if (auto *named = dynamic_cast<const NamedTypeNode *>(p.type.get()))
                {
                    pt = sema_.lookupType(named->name);
                }
            }
            (*namedValues_.rbegin())[p.name] = VarSlot{alloca, argIt->getType(), pt};
        }
    }

    void CodeGen::genClass(const ClassDecl *cls)
    {
        TypePtr clsTy = sema_.lookupType(cls->name);
        if (!clsTy)
            return;
        TypePtr prevClass = currentClass_;
        currentClass_ = clsTy;

        for (size_t i = 0; i < cls->constructors.size(); ++i)
        {
            genConstructor(cls, cls->constructors[i], i);
        }
        if (cls->destructor)
        {
            genDestructor(cls);
        }
        for (const auto &m : cls->methods)
        {
            if (!m->typeParams.empty())
                continue;
            genFunc(m.get(), cls->name + "__" + m->name, clsTy);
        }

        currentClass_ = prevClass;
    }

    void CodeGen::genDestructor(const ClassDecl *cls)
    {
        TypePtr clsTy = sema_.lookupType(cls->name);
        llvm::Function *llvmFn = module_->getFunction(cls->name + "__azhi");
        if (!llvmFn)
            return;

        llvm::DIScope *prevDIScope = currentDIScope_;
        if (diBuilder_)
        {
            currentDIScope_ = attachDebugFunction(llvmFn, cls->name + "__azhi", cls->destructorLoc.line);
            setDebugLocation(cls->destructorLoc);
        }

        auto *entry = llvm::BasicBlock::Create(*ctx_, "entry", llvmFn);
        builder_->SetInsertPoint(entry);
        pushScope();
        bindParamSlots(llvmFn, {}, nullptr, clsTy);

        genBlock(cls->destructor.get(), false);
        if (!builder_->GetInsertBlock()->hasTerminator())
        {
            emitAllDefers();
            if (!builder_->GetInsertBlock()->hasTerminator())
                builder_->CreateRetVoid();
        }
        currentDIScope_ = prevDIScope;
        builder_->SetCurrentDebugLocation(llvm::DebugLoc());
        popScope(false);
    }

    void CodeGen::genConstructor(const ClassDecl *cls, const ConstructorDecl &ctor, size_t index)
    {
        TypePtr clsTy = sema_.lookupType(cls->name);
        std::string ctorName = cls->name + "__uruvakku_" + std::to_string(index);
        llvm::Function *llvmFn = module_->getFunction(ctorName);
        if (!llvmFn)
            return;

        llvm::DIScope *prevDIScope = currentDIScope_;
        if (diBuilder_)
        {
            currentDIScope_ = attachDebugFunction(llvmFn, ctorName, ctor.loc.line);
            setDebugLocation(ctor.loc);
        }

        auto *entry = llvm::BasicBlock::Create(*ctx_, "entry", llvmFn);
        builder_->SetInsertPoint(entry);
        pushScope();
        bindParamSlots(llvmFn, ctor.params, clsTy->constructorTypes[index], clsTy);

        genBlock(ctor.body.get(), false);
        if (!builder_->GetInsertBlock()->hasTerminator())
        {
            builder_->CreateRetVoid();
        }
        currentDIScope_ = prevDIScope;
        builder_->SetCurrentDebugLocation(llvm::DebugLoc());
        popScope();
    }

    llvm::Value *CodeGen::genBlockValue(const BlockStmt *block, const TypePtr &resultTy, bool createScope)
    {
        if (!block)
            return nullptr;
        if (createScope)
            pushScope();
        bool wantVal = (resultTy && resultTy->kind != TypeKind::INMAI);
        llvm::Value *resVal = nullptr;
        for (size_t idx = 0; idx < block->statements.size(); ++idx)
        {
            if (builder_->GetInsertBlock()->hasTerminator())
                break;
            const Stmt *s = block->statements[idx].get();
            bool isLastWithoutTail = (wantVal && !block->tailExpr && idx + 1 == block->statements.size());
            if (isLastWithoutTail)
            {
                if (auto *ifs = dynamic_cast<const IfStmt *>(s))
                {
                    resVal = genIfValue(ifs, resultTy);
                    break;
                }
                if (auto *ms = dynamic_cast<const MatchStmt *>(s))
                {
                    resVal = genMatchValue(ms, resultTy);
                    break;
                }
                if (auto *nb = dynamic_cast<const BlockStmt *>(s))
                {
                    resVal = genBlockValue(nb, resultTy, true);
                    break;
                }
            }
            genStmt(s);
        }
        if (block->tailExpr && !builder_->GetInsertBlock()->hasTerminator())
        {
            resVal = genExpr(block->tailExpr.get());
            if (resVal && wantVal)
            {
                resVal = coerceValue(resVal, sema_.getExprType(block->tailExpr.get()),
                                     toLLVMType(resultTy), block->tailExpr.get(), resultTy);
            }
        }
        if (createScope)
            popScope();
        return resVal;
    }

    void CodeGen::genBlock(const BlockStmt *block, bool createScope)
    {
        (void)genBlockValue(block, nullptr, createScope);
    }

    void CodeGen::genStmt(const Stmt *stmt)
    {
        if (!stmt)
            return;
        setDebugLocation(stmt->loc);
        if (auto *b = dynamic_cast<const BlockStmt *>(stmt))
        {
            genBlock(b, true);
        }
        else if (auto *vd = dynamic_cast<const VarDeclStmt *>(stmt))
        {
            genVarDecl(vd);
        }
        else if (auto *dd = dynamic_cast<const DestructureDeclStmt *>(stmt))
        {
            genDestructureDecl(dd);
        }
        else if (auto *as = dynamic_cast<const AssignStmt *>(stmt))
        {
            genAssign(as);
        }
        else if (auto *es = dynamic_cast<const ExprStmt *>(stmt))
        {
            genExpr(es->expr.get());
        }
        else if (auto *le = dynamic_cast<const LetElseStmt *>(stmt))
        {
            genLetElseStmt(le);
        }
        else if (auto *ds = dynamic_cast<const DeferStmt *>(stmt))
        {
            if (!deferScopes_.empty())
            {
                CleanupItem item;
                item.deferStmt = ds->action.get();
                item.onErrorOnly = ds->onErrorOnly;
                deferScopes_.back().push_back(item);
            }
        }
        else if (auto *ifs = dynamic_cast<const IfStmt *>(stmt))
        {
            genIf(ifs);
        }
        else if (auto *ws = dynamic_cast<const WhileStmt *>(stmt))
        {
            genWhile(ws);
        }
        else if (auto *dws = dynamic_cast<const DoWhileStmt *>(stmt))
        {
            genDoWhile(dws);
        }
        else if (auto *fs = dynamic_cast<const ForStmt *>(stmt))
        {
            genFor(fs);
        }
        else if (auto *fes = dynamic_cast<const ForeachStmt *>(stmt))
        {
            genForeach(fes);
        }
        else if (auto *ms = dynamic_cast<const MatchStmt *>(stmt))
        {
            genMatch(ms);
        }
        else if (auto *rs = dynamic_cast<const ReturnStmt *>(stmt))
        {
            llvm::Value *skipObjPtr = nullptr;
            if (rs->value)
            {
                const Expr *movedExpr = nullptr;
                if (dynamic_cast<const IdentExpr *>(rs->value.get()))
                {
                    movedExpr = rs->value.get();
                }
                else if (auto *call = dynamic_cast<const CallExpr *>(rs->value.get()))
                {
                    TypePtr callTy = sema_.getExprType(call);
                    if (callTy && callTy->kind == TypeKind::ENUM && call->args.size() == 1 &&
                        dynamic_cast<const IdentExpr *>(call->args[0].get()))
                    {
                        movedExpr = call->args[0].get();
                    }
                }
                if (movedExpr)
                {
                    TypePtr rTy = sema_.getExprType(movedExpr);
                    if (rTy && rTy->kind == TypeKind::CLASS && rTy->hasDestructor)
                    {
                        skipObjPtr = genLValuePtr(movedExpr);
                    }
                }
            }
            llvm::Value *v = rs->value ? genExpr(rs->value.get()) : nullptr;
            if (v && rs->value)
            {
                llvm::Function *curFn = builder_->GetInsertBlock()->getParent();
                v = coerceValue(v, sema_.getExprType(rs->value.get()), curFn->getReturnType(),
                                rs->value.get(), currentReturnType_);
            }
            if (v && hasActiveErrDefers() && currentReturnType_ &&
                currentReturnType_->kind == TypeKind::ENUM && currentReturnType_->isTaggedUnion())
            {
                std::string okName = currentReturnType_->enumPayloads.count("Ok")        ? "Ok"
                                     : currentReturnType_->enumPayloads.count("Ulladhu") ? "Ulladhu"
                                                                                         : "";
                if (!okName.empty() && currentReturnType_->enumVariants.count(okName))
                {
                    llvm::Function *curFn = builder_->GetInsertBlock()->getParent();
                    int64_t okTag = currentReturnType_->enumVariants.at(okName);
                    llvm::Value *tag = builder_->CreateExtractValue(v, 0, "ret.tag");
                    llvm::Value *isErr = builder_->CreateICmpNE(tag, llvm::ConstantInt::get(i64Ty_, okTag));
                    llvm::BasicBlock *errBB = llvm::BasicBlock::Create(*ctx_, "ret.errdefer", curFn);
                    llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "ret.okdefer", curFn);
                    builder_->CreateCondBr(isErr, errBB, okBB);

                    builder_->SetInsertPoint(errBB);
                    emitAllDefers(skipObjPtr, true);
                    if (!builder_->GetInsertBlock()->hasTerminator())
                        builder_->CreateRet(v);

                    builder_->SetInsertPoint(okBB);
                    emitAllDefers(skipObjPtr, false);
                    if (!builder_->GetInsertBlock()->hasTerminator())
                        builder_->CreateRet(v);
                    return;
                }
            }
            emitAllDefers(skipObjPtr, false);
            if (!builder_->GetInsertBlock()->hasTerminator())
            {
                if (v)
                    builder_->CreateRet(v);
                else
                    builder_->CreateRetVoid();
            }
        }
        else if (auto *br = dynamic_cast<const BreakStmt *>(stmt))
        {
            if (!loopStack_.empty())
            {
                LoopTarget tgt = loopStack_.back();
                if (!br->label.empty())
                {
                    for (auto it = loopStack_.rbegin(); it != loopStack_.rend(); ++it)
                    {
                        if (it->label == br->label)
                        {
                            tgt = *it;
                            break;
                        }
                    }
                }
                for (size_t d = deferScopes_.size(); d > tgt.scopeDepth; --d)
                {
                    emitScopeDefers(deferScopes_[d - 1], nullptr, false);
                }
                if (!builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateBr(tgt.breakBB);
            }
        }
        else if (auto *cont = dynamic_cast<const ContinueStmt *>(stmt))
        {
            if (!loopStack_.empty())
            {
                LoopTarget tgt = loopStack_.back();
                if (!cont->label.empty())
                {
                    for (auto it = loopStack_.rbegin(); it != loopStack_.rend(); ++it)
                    {
                        if (it->label == cont->label)
                        {
                            tgt = *it;
                            break;
                        }
                    }
                }
                for (size_t d = deferScopes_.size(); d > tgt.scopeDepth; --d)
                {
                    emitScopeDefers(deferScopes_[d - 1], nullptr, false);
                }
                if (!builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateBr(tgt.continueBB);
            }
        }
        else if (dynamic_cast<const StructDecl *>(stmt) ||
                 dynamic_cast<const EnumDecl *>(stmt) ||
                 dynamic_cast<const ClassDecl *>(stmt))
        {
            registerTypeDecl(stmt);
        }
    }

    void CodeGen::genVarDecl(const VarDeclStmt *decl)
    {
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        TypePtr ty = sema_.getVarType(decl);
        llvm::Type *llvmTy = toLLVMType(ty);
        llvm::AllocaInst *alloca = createEntryAlloca(fn, llvmTy, decl->name);
        if (ty && ty->alignment > 0)
        {
            alloca->setAlignment(llvm::Align(ty->alignment));
        }

        llvm::Value *initVal = genExpr(decl->initializer.get());
        if (initVal)
        {
            initVal = coerceValue(initVal, sema_.getExprType(decl->initializer.get()),
                                  llvmTy, decl->initializer.get(), ty);
            builder_->CreateStore(initVal, alloca);
        }
        (*namedValues_.rbegin())[decl->name] = VarSlot{alloca, llvmTy, ty};
        if (ty && ty->kind == TypeKind::CLASS && ty->hasDestructor && !deferScopes_.empty())
        {
            if (llvm::Function *dtorFn = module_->getFunction(ty->name + "__azhi"))
            {
                CleanupItem item;
                item.objPtr = alloca;
                item.dtorFn = dtorFn;
                deferScopes_.back().push_back(item);
            }
        }
    }

    void CodeGen::genDestructureDecl(const DestructureDeclStmt *decl)
    {
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        TypePtr initTy = sema_.getDestructureInitType(decl);
        llvm::Value *basePtr = genLValuePtr(decl->initializer.get());
        if (!basePtr)
        {
            llvm::Value *initVal = genExpr(decl->initializer.get());
            llvm::Type *initLLVM = toLLVMType(initTy);
            llvm::AllocaInst *tmp = createEntryAlloca(fn, initLLVM, "destr.tmp");
            if (initVal)
                builder_->CreateStore(initVal, tmp);
            basePtr = tmp;
        }
        else if (initTy && initTy->kind == TypeKind::POINTER)
        {
            basePtr = builder_->CreateLoad(ptrTy_, basePtr);
            initTy = initTy->elementType;
        }
        if (!initTy)
            return;
        llvm::Type *structLLVM = toLLVMType(initTy);
        if (decl->isTuple)
        {
            for (size_t i = 0; i < decl->bindings.size() && i < initTy->tupleElements.size(); ++i)
            {
                const auto &b = decl->bindings[i];
                if (b.localName == "_")
                    continue;
                TypePtr fTy = initTy->tupleElements[i];
                llvm::Type *fLLVM = toLLVMType(fTy);
                llvm::Value *fPtr = builder_->CreateStructGEP(structLLVM, basePtr, static_cast<unsigned>(i), "tup." + b.fieldName);
                llvm::Value *fVal = builder_->CreateLoad(fLLVM, fPtr, b.localName);
                llvm::AllocaInst *localAlloca = createEntryAlloca(fn, fLLVM, b.localName);
                builder_->CreateStore(fVal, localAlloca);
                (*namedValues_.rbegin())[b.localName] = VarSlot{localAlloca, fLLVM, fTy};
            }
            return;
        }
        for (const auto &b : decl->bindings)
        {
            if (b.localName == "_")
                continue;
            auto fIt = initTy->fieldIndex.find(b.fieldName);
            if (fIt == initTy->fieldIndex.end())
                continue;
            TypePtr fTy = initTy->fields[fIt->second].type;
            llvm::Type *fLLVM = toLLVMType(fTy);
            llvm::Value *fPtr = builder_->CreateStructGEP(structLLVM, basePtr, static_cast<unsigned>(fIt->second), b.fieldName);
            llvm::Value *fVal = builder_->CreateLoad(fLLVM, fPtr, b.localName);
            llvm::AllocaInst *localAlloca = createEntryAlloca(fn, fLLVM, b.localName);
            builder_->CreateStore(fVal, localAlloca);
            (*namedValues_.rbegin())[b.localName] = VarSlot{localAlloca, fLLVM, fTy};
        }
    }

    void CodeGen::genAssign(const AssignStmt *stmt)
    {
        TypePtr targetTy = sema_.getExprType(stmt->target.get());
        std::string assignOpFn = sema_.getResolvedAssignOp(stmt);
        if (!assignOpFn.empty())
        {
            if (auto *idxTarget = dynamic_cast<const IndexExpr *>(stmt->target.get()))
            {
                if (llvm::Function *setFn = module_->getFunction(assignOpFn))
                {
                    TypePtr arrTy = sema_.getExprType(idxTarget->array.get());
                    llvm::Value *objPtr = (arrTy && arrTy->kind == TypeKind::POINTER)
                                              ? genExpr(idxTarget->array.get())
                                              : genLValuePtr(idxTarget->array.get());
                    if (!objPtr)
                    {
                        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                        llvm::Value *objVal = genExpr(idxTarget->array.get());
                        llvm::AllocaInst *tmp = createEntryAlloca(fn, objVal->getType(), "set.self");
                        builder_->CreateStore(objVal, tmp);
                        objPtr = tmp;
                    }
                    llvm::Value *idxVal = genExpr(idxTarget->index.get());
                    llvm::Type *idxParamTy = setFn->getFunctionType()->getParamType(1);
                    if (idxVal->getType() != idxParamTy)
                        idxVal = coerceValue(idxVal, sema_.getExprType(idxTarget->index.get()), idxParamTy, idxTarget->index.get());
                    llvm::Value *rhsVal = genExpr(stmt->value.get());
                    llvm::Type *valParamTy = setFn->getFunctionType()->getParamType(2);
                    if (rhsVal->getType() != valParamTy)
                        rhsVal = coerceValue(rhsVal, sema_.getExprType(stmt->value.get()), valParamTy, stmt->value.get());
                    builder_->CreateCall(setFn, {objPtr, idxVal, rhsVal});
                }
                return;
            }
            if (llvm::Function *opFn = module_->getFunction(assignOpFn))
            {
                llvm::Value *val = genExpr(stmt->value.get());
                llvm::Value *ptr = genLValuePtr(stmt->target.get());
                if (val && ptr)
                {
                    llvm::Value *res = builder_->CreateCall(opFn, {ptr, val});
                    if (!opFn->getReturnType()->isVoidTy())
                        builder_->CreateStore(res, ptr);
                }
            }
            return;
        }
        llvm::Value *val = genExpr(stmt->value.get());
        llvm::Value *ptr = genLValuePtr(stmt->target.get());
        if (!val || !ptr)
            return;

        if (stmt->op == TokenKind::EQ)
        {
            TypePtr dstTy = sema_.getExprType(stmt->target.get());
            val = coerceValue(val, sema_.getExprType(stmt->value.get()), toLLVMType(dstTy), stmt->value.get(), dstTy);
            builder_->CreateStore(val, ptr);
            return;
        }

        llvm::Type *llvmTy = toLLVMType(targetTy);
        llvm::Value *cur = builder_->CreateLoad(llvmTy, ptr);
        bool isFloat = targetTy->isFloat() || targetTy->kind == TypeKind::V4F32 || targetTy->kind == TypeKind::V4F64;
        bool isUnsigned = targetTy->isUnsigned();
        llvm::Value *res = nullptr;

        switch (stmt->op)
        {
        case TokenKind::PLUS_EQ:
            if (targetTy->kind == TypeKind::SORGAL)
            {
                res = emitSorgalConcat(cur, val);
                break;
            }
            res = isFloat ? builder_->CreateFAdd(cur, val) : builder_->CreateAdd(cur, val);
            break;
        case TokenKind::MINUS_EQ:
            res = isFloat ? builder_->CreateFSub(cur, val) : builder_->CreateSub(cur, val);
            break;
        case TokenKind::STAR_EQ:
            res = isFloat ? builder_->CreateFMul(cur, val) : builder_->CreateMul(cur, val);
            break;
        case TokenKind::SLASH_EQ:
            res = isFloat ? builder_->CreateFDiv(cur, val)
                          : (isUnsigned ? builder_->CreateUDiv(cur, val) : builder_->CreateSDiv(cur, val));
            break;
        case TokenKind::PERCENT_EQ:
            res = isFloat ? builder_->CreateFRem(cur, val)
                          : (isUnsigned ? builder_->CreateURem(cur, val) : builder_->CreateSRem(cur, val));
            break;
        default:
            break;
        }
        if (res)
            builder_->CreateStore(res, ptr);
    }

    std::optional<bool> CodeGen::evalTargetCond(const Expr *cond) const
    {
        if (!cond)
            return std::nullopt;
        if (auto *bl = dynamic_cast<const BoolLitExpr *>(cond))
            return bl->value;
        if (auto *un = dynamic_cast<const UnaryExpr *>(cond))
        {
            if (un->op == TokenKind::BANG)
            {
                auto inner = evalTargetCond(un->operand.get());
                return inner ? std::optional<bool>(!*inner) : std::nullopt;
            }
            return std::nullopt;
        }
        if (auto *bin = dynamic_cast<const BinaryExpr *>(cond))
        {
            if (bin->op == TokenKind::AMP_AMP)
            {
                auto l = evalTargetCond(bin->lhs.get());
                if (l && !*l) return false;
                auto r = evalTargetCond(bin->rhs.get());
                if (l && r) return *l && *r;
                if (r && !*r) return false;
                return std::nullopt;
            }
            if (bin->op == TokenKind::PIPE_PIPE)
            {
                auto l = evalTargetCond(bin->lhs.get());
                if (l && *l) return true;
                auto r = evalTargetCond(bin->rhs.get());
                if (l && r) return *l || *r;
                if (r && *r) return true;
                return std::nullopt;
            }
            if (bin->op == TokenKind::EQ_EQ || bin->op == TokenKind::BANG_EQ)
            {
                auto evalTargetStr = [&](const Expr *e) -> std::optional<std::string>
                {
                    if (auto *sl = dynamic_cast<const StringLitExpr *>(e))
                        return sl->value;
                    if (auto *mc = dynamic_cast<const MacroCallExpr *>(e))
                    {
                        llvm::Triple trip(module_->getTargetTriple());
                        if (mc->name == "target_os")
                        {
                            std::string osName = trip.isOSWindows()  ? "windows"
                                                 : trip.isOSLinux()  ? "linux"
                                                 : trip.isOSDarwin() ? "macos"
                                                 : trip.isOSFreeBSD() ? "freebsd"
                                                                      : trip.getOSName().str();
                            return osName.empty() ? "unknown" : osName;
                        }
                        if (mc->name == "target_arch")
                        {
                            std::string arch = trip.getArchName().str();
                            return arch.empty() ? "unknown" : arch;
                        }
                    }
                    return std::nullopt;
                };
                auto ls = evalTargetStr(bin->lhs.get());
                auto rs = evalTargetStr(bin->rhs.get());
                if (ls && rs)
                {
                    bool eq = (*ls == *rs);
                    return (bin->op == TokenKind::EQ_EQ) ? eq : !eq;
                }
            }
        }
        return std::nullopt;
    }

    void CodeGen::emitPatternMatchAndBind(const Expr *pat, const TypePtr &scrTy,
                                          llvm::Value *scrVal, llvm::BasicBlock *failBB,
                                          bool allowBareIdentBind)
    {
        if (!pat || !scrTy || scrTy->kind == TypeKind::ERROR_TYPE)
            return;
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();

        if (auto *id = dynamic_cast<const IdentExpr *>(pat))
        {
            if (id->name == "_")
                return;
            if (scrTy->kind == TypeKind::ENUM && scrTy->enumVariants.count(id->name) && !lookupVar(id->name))
            {
                llvm::Value *scrTag = scrTy->isTaggedUnion()
                                          ? builder_->CreateExtractValue(scrVal, 0, "pat.tag")
                                          : scrVal;
                int64_t tVal = scrTy->enumVariants.at(id->name);
                llvm::Value *eq = builder_->CreateICmpEQ(scrTag, llvm::ConstantInt::get(i64Ty_, tVal));
                llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "pat.enum.ok", fn);
                builder_->CreateCondBr(eq, okBB, failBB);
                builder_->SetInsertPoint(okBB);
                return;
            }
            if (allowBareIdentBind)
            {
                llvm::Type *vLLVM = scrVal->getType();
                llvm::AllocaInst *alloca = createEntryAlloca(fn, vLLVM, id->name);
                builder_->CreateStore(scrVal, alloca);
                (*namedValues_.rbegin())[id->name] = VarSlot{alloca, vLLVM, scrTy};
                return;
            }
            llvm::Value *pVal = genExpr(pat);
            llvm::Value *eq = (scrTy->kind == TypeKind::SORGAL)
                                  ? emitSorgalEquals(scrVal, pVal)
                                  : builder_->CreateICmpEQ(scrVal, coerceValue(pVal, sema_.getExprType(pat), scrVal->getType(), pat, scrTy));
            llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "pat.id.ok", fn);
            builder_->CreateCondBr(eq, okBB, failBB);
            builder_->SetInsertPoint(okBB);
            return;
        }
        if (auto *tl = dynamic_cast<const TupleLitExpr *>(pat))
        {
            for (size_t i = 0; i < tl->elements.size() && i < scrTy->tupleElements.size(); ++i)
            {
                llvm::Value *elVal = builder_->CreateExtractValue(scrVal, static_cast<unsigned>(i));
                emitPatternMatchAndBind(tl->elements[i].get(), scrTy->tupleElements[i], elVal, failBB, true);
            }
            return;
        }
        if (auto *sl = dynamic_cast<const StructLitExpr *>(pat))
        {
            for (const auto &fi : sl->fields)
            {
                auto fIt = scrTy->fieldIndex.find(fi.name);
                if (fIt == scrTy->fieldIndex.end())
                    continue;
                size_t idx = fIt->second;
                llvm::Value *fVal = builder_->CreateExtractValue(scrVal, static_cast<unsigned>(idx));
                emitPatternMatchAndBind(fi.value.get(), scrTy->fields[idx].type, fVal, failBB, true);
            }
            return;
        }
        if (scrTy->kind == TypeKind::ENUM)
        {
            if (auto *call = dynamic_cast<const CallExpr *>(pat))
            {
                std::string variant;
                if (auto *mem = dynamic_cast<const MemberExpr *>(call->callee.get()))
                    variant = mem->member;
                else if (auto *cid = dynamic_cast<const IdentExpr *>(call->callee.get()))
                    variant = cid->name;
                if (!variant.empty() && scrTy->enumVariants.count(variant))
                {
                    llvm::Value *scrTag = scrTy->isTaggedUnion()
                                              ? builder_->CreateExtractValue(scrVal, 0, "pat.tag")
                                              : scrVal;
                    llvm::Value *eq = builder_->CreateICmpEQ(
                        scrTag, llvm::ConstantInt::get(i64Ty_, scrTy->enumVariants.at(variant)));
                    llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "pat.tag.ok", fn);
                    builder_->CreateCondBr(eq, okBB, failBB);
                    builder_->SetInsertPoint(okBB);

                    if (scrTy->isTaggedUnion() && scrTy->enumPayloads.count(variant) && call->args.size() == 1)
                    {
                        llvm::Type *uLLVM = toLLVMType(scrTy);
                        llvm::AllocaInst *tmp = createEntryAlloca(fn, uLLVM, "pat.union");
                        builder_->CreateStore(scrVal, tmp);
                        TypePtr pTy = scrTy->enumPayloads.at(variant);
                        llvm::Type *pLLVM = toLLVMType(pTy);
                        llvm::Value *payPtr = builder_->CreateStructGEP(uLLVM, tmp, 1);
                        llvm::Value *payVal = builder_->CreateLoad(pLLVM, payPtr);
                        emitPatternMatchAndBind(call->args[0].get(), pTy, payVal, failBB, true);
                    }
                    return;
                }
            }
            else if (auto *mem = dynamic_cast<const MemberExpr *>(pat))
            {
                if (scrTy->enumVariants.count(mem->member))
                {
                    llvm::Value *scrTag = scrTy->isTaggedUnion()
                                              ? builder_->CreateExtractValue(scrVal, 0, "pat.tag")
                                              : scrVal;
                    llvm::Value *eq = builder_->CreateICmpEQ(
                        scrTag, llvm::ConstantInt::get(i64Ty_, scrTy->enumVariants.at(mem->member)));
                    llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "pat.enum.ok", fn);
                    builder_->CreateCondBr(eq, okBB, failBB);
                    builder_->SetInsertPoint(okBB);
                    return;
                }
            }
        }
        llvm::Value *patVal = genExpr(pat);
        llvm::Value *eq = (scrTy->kind == TypeKind::SORGAL)
                              ? emitSorgalEquals(scrVal, patVal)
                              : (scrTy->isFloat()
                                     ? builder_->CreateFCmpOEQ(scrVal, coerceValue(patVal, sema_.getExprType(pat), scrVal->getType(), pat, scrTy))
                                     : builder_->CreateICmpEQ(scrVal, coerceValue(patVal, sema_.getExprType(pat), scrVal->getType(), pat, scrTy)));
        llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "pat.lit.ok", fn);
        builder_->CreateCondBr(eq, okBB, failBB);
        builder_->SetInsertPoint(okBB);
    }

    void CodeGen::genLetElseStmt(const LetElseStmt *stmt)
    {
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        TypePtr scrTy = sema_.getExprType(stmt->scrutinee.get());
        llvm::Value *scrVal = genExpr(stmt->scrutinee.get());
        llvm::BasicBlock *elseBB = llvm::BasicBlock::Create(*ctx_, "let.else", fn);
        emitPatternMatchAndBind(stmt->pattern.get(), scrTy, scrVal, elseBB, true);
        llvm::BasicBlock *contBB = llvm::BasicBlock::Create(*ctx_, "let.ok", fn);
        builder_->CreateBr(contBB);

        builder_->SetInsertPoint(elseBB);
        if (stmt->elseBlock)
            genBlock(stmt->elseBlock.get(), true);
        if (!builder_->GetInsertBlock()->hasTerminator())
            builder_->CreateUnreachable();

        builder_->SetInsertPoint(contBB);
    }

    llvm::Value *CodeGen::genIfValue(const IfStmt *stmt, const TypePtr &resultTy)
    {
        bool wantVal = (resultTy && resultTy->kind != TypeKind::INMAI);
        std::vector<const IfBranch *> activeBranches;
        bool hasAlwaysTrue = false;
        auto considerBranch = [&](const IfBranch *br)
        {
            if (hasAlwaysTrue)
                return;
            if (!br->letPattern)
            {
                auto cv = evalTargetCond(br->condition.get());
                if (cv)
                {
                    if (*cv)
                    {
                        activeBranches.push_back(br);
                        hasAlwaysTrue = true;
                    }
                    return; // skip statically false branch
                }
            }
            activeBranches.push_back(br);
        };
        considerBranch(&stmt->ifBranch);
        for (const auto &br : stmt->elseIfBranches)
            considerBranch(&br);

        if (activeBranches.empty())
        {
            return stmt->elseBranch ? genBlockValue(stmt->elseBranch.get(), resultTy, true) : nullptr;
        }
        if (activeBranches.size() == 1 && hasAlwaysTrue && !activeBranches[0]->letPattern)
        {
            return genBlockValue(activeBranches[0]->body.get(), resultTy, true);
        }

        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        llvm::Type *resLLVM = wantVal ? toLLVMType(resultTy) : nullptr;
        llvm::AllocaInst *resSlot = wantVal ? createEntryAlloca(fn, resLLVM, "enil.res") : nullptr;
        llvm::BasicBlock *mergeBB = llvm::BasicBlock::Create(*ctx_, "enil.merge", fn);

        for (size_t idx = 0; idx < activeBranches.size(); ++idx)
        {
            const IfBranch *br = activeBranches[idx];
            if (!br->letPattern)
            {
                auto cv = evalTargetCond(br->condition.get());
                if (cv && *cv)
                {
                    llvm::Value *bv = genBlockValue(br->body.get(), resultTy, true);
                    if (resSlot && bv && !builder_->GetInsertBlock()->hasTerminator())
                        builder_->CreateStore(bv, resSlot);
                    if (!builder_->GetInsertBlock()->hasTerminator())
                        builder_->CreateBr(mergeBB);
                    builder_->SetInsertPoint(mergeBB);
                    return resSlot ? builder_->CreateLoad(resLLVM, resSlot) : nullptr;
                }
            }
            llvm::BasicBlock *thenBB = llvm::BasicBlock::Create(*ctx_, idx == 0 ? "enil.then" : "allathu.then", fn);
            llvm::BasicBlock *nextBB = llvm::BasicBlock::Create(*ctx_, idx == 0 ? "enil.next" : "allathu.next", fn);
            if (br->letPattern)
            {
                TypePtr scrTy = sema_.getExprType(br->condition.get());
                llvm::Value *scrVal = genExpr(br->condition.get());
                pushScope();
                emitPatternMatchAndBind(br->letPattern.get(), scrTy, scrVal, nextBB, true);
                builder_->CreateBr(thenBB);
                builder_->SetInsertPoint(thenBB);
                llvm::Value *bv = genBlockValue(br->body.get(), resultTy, false);
                if (resSlot && bv && !builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateStore(bv, resSlot);
                popScope();
                if (!builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateBr(mergeBB);
            }
            else
            {
                llvm::Value *cond = genExpr(br->condition.get());
                builder_->CreateCondBr(cond, thenBB, nextBB);
                builder_->SetInsertPoint(thenBB);
                llvm::Value *bv = genBlockValue(br->body.get(), resultTy, true);
                if (resSlot && bv && !builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateStore(bv, resSlot);
                if (!builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateBr(mergeBB);
            }
            builder_->SetInsertPoint(nextBB);
        }

        if (stmt->elseBranch)
        {
            llvm::Value *ev = genBlockValue(stmt->elseBranch.get(), resultTy, true);
            if (resSlot && ev && !builder_->GetInsertBlock()->hasTerminator())
                builder_->CreateStore(ev, resSlot);
        }
        if (!builder_->GetInsertBlock()->hasTerminator())
            builder_->CreateBr(mergeBB);

        builder_->SetInsertPoint(mergeBB);
        return resSlot ? builder_->CreateLoad(resLLVM, resSlot) : nullptr;
    }

    void CodeGen::genIf(const IfStmt *stmt)
    {
        (void)genIfValue(stmt, nullptr);
    }

    void CodeGen::genWhile(const WhileStmt *stmt)
    {
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        llvm::BasicBlock *condBB = llvm::BasicBlock::Create(*ctx_, "varai.cond", fn);
        llvm::BasicBlock *bodyBB = llvm::BasicBlock::Create(*ctx_, "varai.body", fn);
        llvm::BasicBlock *afterBB = llvm::BasicBlock::Create(*ctx_, "varai.after", fn);

        builder_->CreateBr(condBB);
        builder_->SetInsertPoint(condBB);
        if (stmt->letPattern)
        {
            TypePtr scrTy = sema_.getExprType(stmt->condition.get());
            llvm::Value *scrVal = genExpr(stmt->condition.get());
            pushScope();
            emitPatternMatchAndBind(stmt->letPattern.get(), scrTy, scrVal, afterBB, true);
            builder_->CreateBr(bodyBB);
            builder_->SetInsertPoint(bodyBB);
            loopStack_.push_back({condBB, afterBB, stmt->label, deferScopes_.size()});
            genBlock(stmt->body.get(), true);
            loopStack_.pop_back();
            popScope();
            if (!builder_->GetInsertBlock()->hasTerminator())
                builder_->CreateBr(condBB);
            builder_->SetInsertPoint(afterBB);
            return;
        }
        llvm::Value *condVal = genExpr(stmt->condition.get());
        builder_->CreateCondBr(condVal, bodyBB, afterBB);

        builder_->SetInsertPoint(bodyBB);
        loopStack_.push_back({condBB, afterBB, stmt->label, deferScopes_.size()});
        genBlock(stmt->body.get(), true);
        loopStack_.pop_back();
        if (!builder_->GetInsertBlock()->hasTerminator())
            builder_->CreateBr(condBB);

        builder_->SetInsertPoint(afterBB);
    }

    void CodeGen::genDoWhile(const DoWhileStmt *stmt)
    {
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        llvm::BasicBlock *bodyBB = llvm::BasicBlock::Create(*ctx_, "sei.body", fn);
        llvm::BasicBlock *condBB = llvm::BasicBlock::Create(*ctx_, "sei.cond", fn);
        llvm::BasicBlock *afterBB = llvm::BasicBlock::Create(*ctx_, "sei.after", fn);

        builder_->CreateBr(bodyBB);
        builder_->SetInsertPoint(bodyBB);
        loopStack_.push_back({condBB, afterBB, stmt->label, deferScopes_.size()});
        genBlock(stmt->body.get(), true);
        loopStack_.pop_back();
        if (!builder_->GetInsertBlock()->hasTerminator())
            builder_->CreateBr(condBB);

        builder_->SetInsertPoint(condBB);
        llvm::Value *condVal = genExpr(stmt->condition.get());
        builder_->CreateCondBr(condVal, bodyBB, afterBB);

        builder_->SetInsertPoint(afterBB);
    }

    void CodeGen::genFor(const ForStmt *stmt)
    {
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        pushScope();
        if (stmt->init)
            genStmt(stmt->init.get());

        llvm::BasicBlock *condBB = llvm::BasicBlock::Create(*ctx_, "ovvoru.cond", fn);
        llvm::BasicBlock *bodyBB = llvm::BasicBlock::Create(*ctx_, "ovvoru.body", fn);
        llvm::BasicBlock *stepBB = llvm::BasicBlock::Create(*ctx_, "ovvoru.step", fn);
        llvm::BasicBlock *afterBB = llvm::BasicBlock::Create(*ctx_, "ovvoru.after", fn);

        builder_->CreateBr(condBB);
        builder_->SetInsertPoint(condBB);
        if (stmt->condition)
        {
            builder_->CreateCondBr(genExpr(stmt->condition.get()), bodyBB, afterBB);
        }
        else
        {
            builder_->CreateBr(bodyBB);
        }

        builder_->SetInsertPoint(bodyBB);
        loopStack_.push_back({stepBB, afterBB, stmt->label, deferScopes_.size()});
        genBlock(stmt->body.get(), true);
        loopStack_.pop_back();
        if (!builder_->GetInsertBlock()->hasTerminator())
            builder_->CreateBr(stepBB);

        builder_->SetInsertPoint(stepBB);
        if (stmt->step)
            genStmt(stmt->step.get());
        if (!builder_->GetInsertBlock()->hasTerminator())
            builder_->CreateBr(condBB);

        builder_->SetInsertPoint(afterBB);
        popScope();
    }

    void CodeGen::genForeach(const ForeachStmt *stmt)
    {
        TypePtr collTy = sema_.getExprType(stmt->collection.get());
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();

        auto allocLoopVars = [&](const TypePtr &elemTy, std::vector<llvm::AllocaInst *> &outAllocas) {
            auto allocBinding = [&](const std::string &name, const TypePtr &ty) {
                if (name == "_")
                {
                    outAllocas.push_back(nullptr);
                    return;
                }
                llvm::Type *lt = toLLVMType(ty);
                llvm::AllocaInst *va = createEntryAlloca(fn, lt, name);
                (*namedValues_.rbegin())[name] = VarSlot{va, lt, ty};
                outAllocas.push_back(va);
            };
            if (stmt->varNames.empty())
            {
                allocBinding(stmt->varName, elemTy);
            }
            else if (elemTy && elemTy->kind == TypeKind::TUPLE &&
                     stmt->varNames.size() == elemTy->tupleElements.size())
            {
                for (size_t i = 0; i < stmt->varNames.size(); ++i)
                {
                    allocBinding(stmt->varNames[i], elemTy->tupleElements[i]);
                }
            }
            else
            {
                allocBinding(stmt->varNames[0], types::en64());
                allocBinding(stmt->varNames[1], elemTy);
            }
        };
        auto storeLoopVars = [&](llvm::Value *iterIdxVal, llvm::Value *elemVal, const TypePtr &elemTy,
                                 const std::vector<llvm::AllocaInst *> &allocas) {
            if (stmt->varNames.empty())
            {
                if (allocas[0])
                    builder_->CreateStore(elemVal, allocas[0]);
            }
            else if (elemTy && elemTy->kind == TypeKind::TUPLE &&
                     stmt->varNames.size() == elemTy->tupleElements.size())
            {
                for (unsigned i = 0; i < stmt->varNames.size(); ++i)
                {
                    if (!allocas[i])
                        continue;
                    llvm::Value *part = builder_->CreateExtractValue(elemVal, i, "foreach.tup");
                    builder_->CreateStore(part, allocas[i]);
                }
            }
            else
            {
                if (allocas[0])
                {
                    llvm::Value *idx64 = iterIdxVal->getType() == i64Ty_
                                             ? iterIdxVal
                                             : builder_->CreateIntCast(iterIdxVal, i64Ty_, false);
                    builder_->CreateStore(idx64, allocas[0]);
                }
                if (allocas[1])
                    builder_->CreateStore(elemVal, allocas[1]);
            }
        };

        if (stmt->rangeEnd && collTy && collTy->isInteger())
        {
            llvm::Value *startVal = genExpr(stmt->collection.get());
            llvm::Value *endVal = genExpr(stmt->rangeEnd.get());
            TypePtr endTy = sema_.getExprType(stmt->rangeEnd.get());
            llvm::Type *idxLLVM = toLLVMType(collTy);
            endVal = coerceValue(endVal, endTy, idxLLVM, stmt->rangeEnd.get(), collTy);
            bool isUnsigned = collTy->isUnsigned();

            pushScope();
            llvm::AllocaInst *rangeCurAlloca = createEntryAlloca(fn, idxLLVM, "foreach.range.cur");
            builder_->CreateStore(startVal, rangeCurAlloca);
            llvm::AllocaInst *iterAlloca = createEntryAlloca(fn, i64Ty_, "foreach.iter");
            builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), iterAlloca);
            std::vector<llvm::AllocaInst *> loopAllocas;
            allocLoopVars(collTy, loopAllocas);

            llvm::BasicBlock *condBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.cond", fn);
            llvm::BasicBlock *bodyBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.body", fn);
            llvm::BasicBlock *stepBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.step", fn);
            llvm::BasicBlock *afterBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.after", fn);

            builder_->CreateBr(condBB);
            builder_->SetInsertPoint(condBB);
            llvm::Value *curVal = builder_->CreateLoad(idxLLVM, rangeCurAlloca);
            llvm::Value *cmp = stmt->rangeInclusive
                                   ? (isUnsigned ? builder_->CreateICmpULE(curVal, endVal) : builder_->CreateICmpSLE(curVal, endVal))
                                   : (isUnsigned ? builder_->CreateICmpULT(curVal, endVal) : builder_->CreateICmpSLT(curVal, endVal));
            builder_->CreateCondBr(cmp, bodyBB, afterBB);

            builder_->SetInsertPoint(bodyBB);
            llvm::Value *curIter = builder_->CreateLoad(i64Ty_, iterAlloca);
            storeLoopVars(curIter, curVal, collTy, loopAllocas);
            loopStack_.push_back({stepBB, afterBB, stmt->label, deferScopes_.size()});
            genBlock(stmt->body.get(), true);
            loopStack_.pop_back();
            if (!builder_->GetInsertBlock()->hasTerminator())
                builder_->CreateBr(stepBB);

            builder_->SetInsertPoint(stepBB);
            llvm::Value *nextVal = builder_->CreateAdd(
                builder_->CreateLoad(idxLLVM, rangeCurAlloca),
                llvm::ConstantInt::get(idxLLVM, 1));
            builder_->CreateStore(nextVal, rangeCurAlloca);
            llvm::Value *nextIter = builder_->CreateAdd(
                builder_->CreateLoad(i64Ty_, iterAlloca),
                llvm::ConstantInt::get(i64Ty_, 1));
            builder_->CreateStore(nextIter, iterAlloca);
            builder_->CreateBr(condBB);

            builder_->SetInsertPoint(afterBB);
            popScope();
            return;
        }

        TypePtr clsTy = (collTy && collTy->kind == TypeKind::POINTER && collTy->elementType) ? collTy->elementType : collTy;
        if (clsTy && (clsTy->kind == TypeKind::CLASS || clsTy->kind == TypeKind::STRUCT) &&
            clsTy->methods.count("alavuKandu") && clsTy->methods.count("edukkavum"))
        {
            llvm::Function *lenFn = module_->getFunction(clsTy->name + "__alavuKandu");
            llvm::Function *getFn = module_->getFunction(clsTy->name + "__edukkavum");
            if (lenFn && getFn)
            {
                llvm::Value *objPtr = nullptr;
                if (collTy->kind == TypeKind::POINTER)
                {
                    objPtr = genExpr(stmt->collection.get());
                }
                else
                {
                    objPtr = genLValuePtr(stmt->collection.get());
                    if (!objPtr)
                    {
                        llvm::Value *objVal = genExpr(stmt->collection.get());
                        llvm::AllocaInst *tmp = createEntryAlloca(fn, objVal->getType(), "foreach.obj");
                        builder_->CreateStore(objVal, tmp);
                        objPtr = tmp;
                    }
                }
                const TypePtr &lenIyalTy = clsTy->methods.at("alavuKandu").funcType->returnType;
                const TypePtr &idxParamTy = clsTy->methods.at("edukkavum").funcType->paramTypes[0];
                const TypePtr &elemTy = clsTy->methods.at("edukkavum").funcType->returnType;
                llvm::Type *lenLLVM = lenFn->getReturnType();
                llvm::Value *seqLen = builder_->CreateCall(lenFn, {objPtr});
                bool isUnsigned = lenIyalTy && lenIyalTy->isUnsigned();

                pushScope();
                llvm::AllocaInst *idxAlloca = createEntryAlloca(fn, lenLLVM, "foreach.idx");
                builder_->CreateStore(llvm::ConstantInt::get(lenLLVM, 0), idxAlloca);
                std::vector<llvm::AllocaInst *> loopAllocas;
                allocLoopVars(elemTy, loopAllocas);

                llvm::BasicBlock *condBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.cond", fn);
                llvm::BasicBlock *bodyBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.body", fn);
                llvm::BasicBlock *stepBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.step", fn);
                llvm::BasicBlock *afterBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.after", fn);

                builder_->CreateBr(condBB);
                builder_->SetInsertPoint(condBB);
                llvm::Value *curIdx = builder_->CreateLoad(lenLLVM, idxAlloca);
                llvm::Value *cmp = isUnsigned ? builder_->CreateICmpULT(curIdx, seqLen) : builder_->CreateICmpSLT(curIdx, seqLen);
                builder_->CreateCondBr(cmp, bodyBB, afterBB);

                builder_->SetInsertPoint(bodyBB);
                llvm::Value *callIdx = coerceValue(curIdx, lenIyalTy, getFn->getFunctionType()->getParamType(1), nullptr, idxParamTy);
                llvm::Value *elemVal = builder_->CreateCall(getFn, {objPtr, callIdx});
                storeLoopVars(curIdx, elemVal, elemTy, loopAllocas);
                loopStack_.push_back({stepBB, afterBB, stmt->label, deferScopes_.size()});
                genBlock(stmt->body.get(), true);
                loopStack_.pop_back();
                if (!builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateBr(stepBB);

                builder_->SetInsertPoint(stepBB);
                llvm::Value *nextIdx = builder_->CreateAdd(
                    builder_->CreateLoad(lenLLVM, idxAlloca),
                    llvm::ConstantInt::get(lenLLVM, 1));
                builder_->CreateStore(nextIdx, idxAlloca);
                builder_->CreateBr(condBB);

                builder_->SetInsertPoint(afterBB);
                popScope();
                return;
            }
        }

        if (!collTy || (collTy->kind != TypeKind::ARRAY && collTy->kind != TypeKind::SORGAL &&
                        collTy->kind != TypeKind::SLICE))
        {
            return;
        }

        if (collTy->kind == TypeKind::SORGAL || collTy->kind == TypeKind::SLICE)
        {
            llvm::Value *fatVal = genExpr(stmt->collection.get());
            llvm::Value *seqPtr = builder_->CreateExtractValue(fatVal, 0, "seq.ptr");
            llvm::Value *seqLen = builder_->CreateExtractValue(fatVal, 1, "seq.len");
            pushScope();
            llvm::AllocaInst *idxAlloca = createEntryAlloca(fn, i64Ty_, "foreach.idx");
            builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), idxAlloca);

            TypePtr elemTy = (collTy->kind == TypeKind::SORGAL) ? types::ezhuthu() : collTy->elementType;
            llvm::Type *elemLLVM = toLLVMType(elemTy);
            std::vector<llvm::AllocaInst *> loopAllocas;
            allocLoopVars(elemTy, loopAllocas);

            llvm::BasicBlock *condBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.cond", fn);
            llvm::BasicBlock *bodyBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.body", fn);
            llvm::BasicBlock *stepBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.step", fn);
            llvm::BasicBlock *afterBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.after", fn);

            builder_->CreateBr(condBB);
            builder_->SetInsertPoint(condBB);
            llvm::Value *curIdx = builder_->CreateLoad(i64Ty_, idxAlloca);
            builder_->CreateCondBr(builder_->CreateICmpULT(curIdx, seqLen), bodyBB, afterBB);

            builder_->SetInsertPoint(bodyBB);
            llvm::Value *elemPtr = builder_->CreateGEP(elemLLVM, seqPtr, curIdx);
            llvm::Value *elemVal = builder_->CreateLoad(elemLLVM, elemPtr);
            storeLoopVars(curIdx, elemVal, elemTy, loopAllocas);
            loopStack_.push_back({stepBB, afterBB, stmt->label, deferScopes_.size()});
            genBlock(stmt->body.get(), true);
            loopStack_.pop_back();
            if (!builder_->GetInsertBlock()->hasTerminator())
                builder_->CreateBr(stepBB);

            builder_->SetInsertPoint(stepBB);
            llvm::Value *nextIdx = builder_->CreateAdd(
                builder_->CreateLoad(i64Ty_, idxAlloca),
                llvm::ConstantInt::get(i64Ty_, 1));
            builder_->CreateStore(nextIdx, idxAlloca);
            builder_->CreateBr(condBB);

            builder_->SetInsertPoint(afterBB);
            popScope();
            return;
        }

        llvm::Value *arrPtr = genLValuePtr(stmt->collection.get());
        if (!arrPtr)
        {
            llvm::Value *arrVal = genExpr(stmt->collection.get());
            llvm::AllocaInst *tmp = createEntryAlloca(fn, arrVal->getType(), "foreach.arr");
            builder_->CreateStore(arrVal, tmp);
            arrPtr = tmp;
        }

        pushScope();
        llvm::AllocaInst *idxAlloca = createEntryAlloca(fn, i64Ty_, "foreach.idx");
        builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), idxAlloca);

        llvm::Type *elemLLVM = toLLVMType(collTy->elementType);
        std::vector<llvm::AllocaInst *> loopAllocas;
        allocLoopVars(collTy->elementType, loopAllocas);

        llvm::BasicBlock *condBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.cond", fn);
        llvm::BasicBlock *bodyBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.body", fn);
        llvm::BasicBlock *stepBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.step", fn);
        llvm::BasicBlock *afterBB = llvm::BasicBlock::Create(*ctx_, "ovvondraga.after", fn);

        builder_->CreateBr(condBB);
        builder_->SetInsertPoint(condBB);
        llvm::Value *curIdx = builder_->CreateLoad(i64Ty_, idxAlloca);
        llvm::Value *bound = llvm::ConstantInt::get(i64Ty_, collTy->arraySize);
        builder_->CreateCondBr(builder_->CreateICmpULT(curIdx, bound), bodyBB, afterBB);

        builder_->SetInsertPoint(bodyBB);
        llvm::Value *elemPtr = builder_->CreateGEP(
            toLLVMType(collTy), arrPtr,
            {llvm::ConstantInt::get(i64Ty_, 0), curIdx});
        llvm::Value *elemVal = builder_->CreateLoad(elemLLVM, elemPtr);
        storeLoopVars(curIdx, elemVal, collTy->elementType, loopAllocas);

        loopStack_.push_back({stepBB, afterBB, stmt->label, deferScopes_.size()});
        genBlock(stmt->body.get(), true);
        loopStack_.pop_back();
        if (!builder_->GetInsertBlock()->hasTerminator())
            builder_->CreateBr(stepBB);

        builder_->SetInsertPoint(stepBB);
        llvm::Value *nextIdx = builder_->CreateAdd(
            builder_->CreateLoad(i64Ty_, idxAlloca),
            llvm::ConstantInt::get(i64Ty_, 1));
        builder_->CreateStore(nextIdx, idxAlloca);
        builder_->CreateBr(condBB);

        builder_->SetInsertPoint(afterBB);
        popScope();
    }

    llvm::Value *CodeGen::genMatchValue(const MatchStmt *stmt, const TypePtr &resultTy)
    {
        bool wantVal = (resultTy && resultTy->kind != TypeKind::INMAI);
        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
        TypePtr scrTy = sema_.getExprType(stmt->scrutinee.get());
        llvm::Value *scr = genExpr(stmt->scrutinee.get());
        llvm::Type *resLLVM = wantVal ? toLLVMType(resultTy) : nullptr;
        llvm::AllocaInst *resSlot = wantVal ? createEntryAlloca(fn, resLLVM, "poruthu.res") : nullptr;
        llvm::BasicBlock *mergeBB = llvm::BasicBlock::Create(*ctx_, "poruthu.merge", fn);

        for (const auto &arm : stmt->arms)
        {
            llvm::BasicBlock *nextBB = llvm::BasicBlock::Create(*ctx_, "nilai.next", fn);
            bool isComplexPat = dynamic_cast<const TupleLitExpr *>(arm.pattern.get()) ||
                                dynamic_cast<const StructLitExpr *>(arm.pattern.get()) ||
                                (scrTy && scrTy->kind == TypeKind::ENUM && scrTy->isTaggedUnion()) ||
                                (dynamic_cast<const IdentExpr *>(arm.pattern.get()) &&
                                 static_cast<const IdentExpr *>(arm.pattern.get())->name == "_");
            if (isComplexPat && arm.extraPatterns.empty() && !arm.rangeEnd)
            {
                pushScope();
                emitPatternMatchAndBind(arm.pattern.get(), scrTy, scr, nextBB, false);
                if (arm.guard)
                {
                    llvm::Value *guardVal = genExpr(arm.guard.get());
                    llvm::BasicBlock *guardedBodyBB = llvm::BasicBlock::Create(*ctx_, "nilai.body", fn);
                    builder_->CreateCondBr(guardVal, guardedBodyBB, nextBB);
                    builder_->SetInsertPoint(guardedBodyBB);
                }
                else
                {
                    llvm::BasicBlock *armBB = llvm::BasicBlock::Create(*ctx_, "nilai.arm", fn);
                    builder_->CreateBr(armBB);
                    builder_->SetInsertPoint(armBB);
                }
                llvm::Value *av = genBlockValue(arm.body.get(), resultTy, false);
                if (resSlot && av && !builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateStore(av, resSlot);
                popScope();
                if (!builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateBr(mergeBB);
                builder_->SetInsertPoint(nextBB);
                continue;
            }

            auto evalPatternVal = [&](const Expr *patExpr) -> llvm::Value * {
                if (scrTy && scrTy->kind == TypeKind::ENUM)
                {
                    if (auto *id = dynamic_cast<const IdentExpr *>(patExpr))
                    {
                        if (scrTy->enumVariants.count(id->name) && !lookupVar(id->name))
                            return llvm::ConstantInt::get(i64Ty_, scrTy->enumVariants.at(id->name));
                    }
                    else if (auto *mem = dynamic_cast<const MemberExpr *>(patExpr))
                    {
                        if (scrTy->enumVariants.count(mem->member))
                            return llvm::ConstantInt::get(i64Ty_, scrTy->enumVariants.at(mem->member));
                    }
                }
                llvm::Value *pv = genExpr(patExpr);
                return (scrTy && scrTy->kind != TypeKind::SORGAL)
                           ? coerceValue(pv, sema_.getExprType(patExpr), scr->getType(), patExpr, scrTy)
                           : pv;
            };
            auto compareOnePattern = [&](llvm::Value *patVal) -> llvm::Value * {
                if (scrTy && scrTy->kind == TypeKind::SORGAL)
                    return emitSorgalEquals(scr, patVal);
                if (scrTy && scrTy->isFloat())
                    return builder_->CreateFCmpOEQ(scr, patVal);
                return builder_->CreateICmpEQ(scr, patVal);
            };

            llvm::Value *eq = nullptr;
            if (arm.rangeEnd)
            {
                llvm::Value *loVal = evalPatternVal(arm.pattern.get());
                llvm::Value *hiVal = evalPatternVal(arm.rangeEnd.get());
                bool isUnsigned = scrTy && scrTy->isUnsigned();
                llvm::Value *geLo = isUnsigned ? builder_->CreateICmpUGE(scr, loVal) : builder_->CreateICmpSGE(scr, loVal);
                llvm::Value *leHi = arm.rangeInclusive
                                        ? (isUnsigned ? builder_->CreateICmpULE(scr, hiVal) : builder_->CreateICmpSLE(scr, hiVal))
                                        : (isUnsigned ? builder_->CreateICmpULT(scr, hiVal) : builder_->CreateICmpSLT(scr, hiVal));
                eq = builder_->CreateAnd(geLo, leHi);
            }
            else
            {
                eq = compareOnePattern(evalPatternVal(arm.pattern.get()));
                for (const auto &ep : arm.extraPatterns)
                {
                    llvm::Value *extraEq = compareOnePattern(evalPatternVal(ep.get()));
                    eq = builder_->CreateOr(eq, extraEq);
                }
            }
            llvm::BasicBlock *armBB = llvm::BasicBlock::Create(*ctx_, "nilai.arm", fn);
            builder_->CreateCondBr(eq, armBB, nextBB);

            builder_->SetInsertPoint(armBB);
            if (arm.guard)
            {
                llvm::Value *guardVal = genExpr(arm.guard.get());
                llvm::BasicBlock *guardedBodyBB = llvm::BasicBlock::Create(*ctx_, "nilai.body", fn);
                builder_->CreateCondBr(guardVal, guardedBodyBB, nextBB);
                builder_->SetInsertPoint(guardedBodyBB);
            }
            llvm::Value *av = genBlockValue(arm.body.get(), resultTy, true);
            if (resSlot && av && !builder_->GetInsertBlock()->hasTerminator())
                builder_->CreateStore(av, resSlot);
            if (!builder_->GetInsertBlock()->hasTerminator())
                builder_->CreateBr(mergeBB);

            builder_->SetInsertPoint(nextBB);
        }

        if (stmt->defaultArm)
        {
            llvm::Value *dv = genBlockValue(stmt->defaultArm.get(), resultTy, true);
            if (resSlot && dv && !builder_->GetInsertBlock()->hasTerminator())
                builder_->CreateStore(dv, resSlot);
        }
        if (!builder_->GetInsertBlock()->hasTerminator())
            builder_->CreateBr(mergeBB);

        builder_->SetInsertPoint(mergeBB);
        return resSlot ? builder_->CreateLoad(resLLVM, resSlot) : nullptr;
    }

    void CodeGen::genMatch(const MatchStmt *stmt)
    {
        (void)genMatchValue(stmt, nullptr);
    }

    llvm::Value *CodeGen::genLValuePtr(const Expr *expr, TypePtr *outType)
    {
        if (auto *id = dynamic_cast<const IdentExpr *>(expr))
        {
            VarSlot *slot = lookupVar(id->name);
            if (!slot)
                slot = lookupVar(sema_.resolveSymbolAlias(id->name));
            if (!slot)
                return nullptr;
            if (outType)
                *outType = slot->iyalType;
            return slot->ptr;
        }
        if (dynamic_cast<const ThisExpr *>(expr))
        {
            VarSlot *slot = lookupVar("suya");
            if (!slot)
                return nullptr;
            if (outType)
                *outType = slot->iyalType;
            return slot->ptr;
        }
        if (auto *mem = dynamic_cast<const MemberExpr *>(expr))
        {
            TypePtr objTy = sema_.getExprType(mem->object.get());
            if (objTy->isSimdVec())
            {
                unsigned lane = 0;
                if (mem->member == "y")
                    lane = 1;
                else if (mem->member == "z")
                    lane = 2;
                else if (mem->member == "w")
                    lane = 3;
                return builder_->CreateExtractElement(genExpr(mem->object.get()), lane, "simd." + mem->member);
            }
            if (objTy->kind == TypeKind::MODULE)
            {
                std::string target = sema_.getResolvedSymbolName(expr);
                if (target.empty())
                    target = mem->member;
                VarSlot *slot = lookupVar(target);
                if (!slot)
                    return nullptr;
                if (outType)
                    *outType = slot->iyalType;
                return slot->ptr;
            }
            llvm::Value *basePtr = nullptr;
            TypePtr structTy = objTy;
            if (objTy->kind == TypeKind::POINTER)
            {
                basePtr = genExpr(mem->object.get());
                structTy = objTy->elementType;
            }
            else
            {
                basePtr = genLValuePtr(mem->object.get());
            }
            if (!basePtr || !structTy)
                return nullptr;
            if (structTy->kind == TypeKind::TUPLE)
            {
                unsigned idx = static_cast<unsigned>(std::stoull(mem->member));
                if (idx >= structTy->tupleElements.size())
                    return nullptr;
                if (outType)
                    *outType = structTy->tupleElements[idx];
                return builder_->CreateStructGEP(toLLVMType(structTy), basePtr, idx, "tup." + mem->member);
            }
            auto it = structTy->fieldIndex.find(mem->member);
            if (it == structTy->fieldIndex.end())
                return nullptr;
            if (outType)
                *outType = structTy->fields[it->second].type;
            return builder_->CreateStructGEP(toLLVMType(structTy), basePtr,
                                             static_cast<unsigned>(it->second), mem->member);
        }
        if (auto *idx = dynamic_cast<const IndexExpr *>(expr))
        {
            std::string getFnName = sema_.getResolvedSymbolName(expr);
            if (!getFnName.empty())
            {
                if (llvm::Function *getFn = module_->getFunction(getFnName))
                {
                    TypePtr arrTy = sema_.getExprType(idx->array.get());
                    llvm::Value *objPtr = (arrTy && arrTy->kind == TypeKind::POINTER)
                                              ? genExpr(idx->array.get())
                                              : genLValuePtr(idx->array.get());
                    if (!objPtr)
                    {
                        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                        llvm::Value *objVal = genExpr(idx->array.get());
                        llvm::AllocaInst *tmp = createEntryAlloca(fn, objVal->getType(), "get.self");
                        builder_->CreateStore(objVal, tmp);
                        objPtr = tmp;
                    }
                    llvm::Value *idxVal = genExpr(idx->index.get());
                    llvm::Type *idxParamTy = getFn->getFunctionType()->getParamType(1);
                    if (idxVal->getType() != idxParamTy)
                        idxVal = coerceValue(idxVal, sema_.getExprType(idx->index.get()), idxParamTy, idx->index.get());
                    return builder_->CreateCall(getFn, {objPtr, idxVal});
                }
            }
            TypePtr arrTy = sema_.getExprType(idx->array.get());
            llvm::Value *indexVal = genExpr(idx->index.get());
            if (arrTy->kind == TypeKind::SORGAL)
            {
                llvm::Value *sorgalVal = genExpr(idx->array.get());
                llvm::Value *ptrVal = builder_->CreateExtractValue(sorgalVal, 0, "str.ptr");
                llvm::Value *lenVal = builder_->CreateExtractValue(sorgalVal, 1, "str.len");
                emitBoundsCheck(indexVal, lenVal);
                if (outType)
                    *outType = types::ezhuthu();
                return builder_->CreateGEP(i8Ty_, ptrVal, indexVal);
            }
            if (arrTy->kind == TypeKind::SLICE)
            {
                llvm::Value *sliceVal = genExpr(idx->array.get());
                llvm::Value *ptrVal = builder_->CreateExtractValue(sliceVal, 0, "slice.ptr");
                llvm::Value *lenVal = builder_->CreateExtractValue(sliceVal, 1, "slice.len");
                emitBoundsCheck(indexVal, lenVal);
                if (outType)
                    *outType = arrTy->elementType;
                return builder_->CreateGEP(toLLVMType(arrTy->elementType), ptrVal, indexVal);
            }
            if (arrTy->kind == TypeKind::POINTER)
            {
                llvm::Value *ptrVal = genExpr(idx->array.get());
                if (outType)
                    *outType = arrTy->elementType;
                return builder_->CreateGEP(toLLVMType(arrTy->elementType), ptrVal, indexVal);
            }
            llvm::Value *arrPtr = genLValuePtr(idx->array.get());
            if (!arrPtr)
            {
                llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                llvm::Value *arrVal = genExpr(idx->array.get());
                llvm::AllocaInst *tmp = createEntryAlloca(fn, arrVal->getType(), "arr.idx.tmp");
                builder_->CreateStore(arrVal, tmp);
                arrPtr = tmp;
            }
            emitBoundsCheck(indexVal, llvm::ConstantInt::get(i64Ty_, arrTy->arraySize));
            if (outType)
                *outType = arrTy->elementType;
            return builder_->CreateGEP(toLLVMType(arrTy), arrPtr,
                                       {llvm::ConstantInt::get(i64Ty_, 0), indexVal});
        }
        if (auto *un = dynamic_cast<const UnaryExpr *>(expr))
        {
            if (un->op == TokenKind::STAR)
            {
                TypePtr ptrTy = sema_.getExprType(un->operand.get());
                if (outType && ptrTy->kind == TypeKind::POINTER)
                    *outType = ptrTy->elementType;
                return genExpr(un->operand.get());
            }
        }
        return nullptr;
    }

    llvm::Value *CodeGen::genExpr(const Expr *expr)
    {
        if (!expr)
            return nullptr;
        TypePtr ty = sema_.getExprType(expr);

        if (auto *i = dynamic_cast<const IntLitExpr *>(expr))
        {
            llvm::Type *intTy = (ty && ty->isInteger()) ? toLLVMType(ty) : i64Ty_;
            return llvm::ConstantInt::get(intTy, i->value);
        }
        if (auto *f = dynamic_cast<const FloatLitExpr *>(expr))
        {
            llvm::Type *fpTy = (ty && ty->isFloat()) ? toLLVMType(ty) : f64Ty_;
            return llvm::ConstantFP::get(fpTy, f->value);
        }
        if (auto *c = dynamic_cast<const CharLitExpr *>(expr))
        {
            return llvm::ConstantInt::get(i8Ty_, static_cast<uint8_t>(c->value));
        }
        if (auto *s = dynamic_cast<const StringLitExpr *>(expr))
        {
            llvm::Value *ptrVal = builder_->CreateGlobalString(s->value, "str");
            llvm::Value *lenVal = llvm::ConstantInt::get(i64Ty_, s->value.size());
            return packSorgal(ptrVal, lenVal);
        }
        if (auto *interp = dynamic_cast<const InterpStringExpr *>(expr))
        {
            std::vector<std::pair<llvm::Value *, llvm::Value *>> parts;
            for (size_t i = 0; i < interp->exprs.size(); ++i)
            {
                if (!interp->literals[i].empty())
                {
                    parts.push_back({builder_->CreateGlobalString(interp->literals[i], "ip.lit"),
                                     llvm::ConstantInt::get(i64Ty_, interp->literals[i].size())});
                }
                parts.push_back(formatExprToSorgalParts(interp->exprs[i].get()));
            }
            if (!interp->literals.empty() && !interp->literals.back().empty())
            {
                parts.push_back({builder_->CreateGlobalString(interp->literals.back(), "ip.lit"),
                                 llvm::ConstantInt::get(i64Ty_, interp->literals.back().size())});
            }
            auto [outPtr, totalLen] = buildSorgalPartsRaw(parts);
            return packSorgal(outPtr, totalLen);
        }
        if (auto *b = dynamic_cast<const BoolLitExpr *>(expr))
        {
            return llvm::ConstantInt::get(i1Ty_, b->value ? 1 : 0);
        }
        if (dynamic_cast<const NullLitExpr *>(expr))
        {
            return llvm::ConstantPointerNull::get(ptrTy_);
        }
        if (dynamic_cast<const ThisExpr *>(expr))
        {
            VarSlot *slot = lookupVar("suya");
            return slot ? builder_->CreateLoad(slot->llvmType, slot->ptr) : nullptr;
        }
        if (auto *id = dynamic_cast<const IdentExpr *>(expr))
        {
            std::string target = sema_.resolveSymbolAlias(id->name);
            VarSlot *slot = lookupVar(id->name);
            if (!slot && target != id->name)
                slot = lookupVar(target);
            if (slot)
            {
                return builder_->CreateLoad(slot->llvmType, slot->ptr, target);
            }
            if (llvm::Function *fn = lookupCalleeFunction(target))
            {
                return packClosure(getOrCreateFnThunk(fn), llvm::ConstantPointerNull::get(ptrTy_));
            }
            return nullptr;
        }
        if (auto *un = dynamic_cast<const UnaryExpr *>(expr))
        {
            std::string unOpFn = sema_.getResolvedSymbolName(expr);
            if (!unOpFn.empty())
            {
                if (llvm::Function *opFn = module_->getFunction(unOpFn))
                {
                    llvm::Value *selfPtr = genLValuePtr(un->operand.get());
                    if (!selfPtr)
                    {
                        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                        llvm::Value *lv = genExpr(un->operand.get());
                        llvm::AllocaInst *tmp = createEntryAlloca(fn, lv->getType(), "unop.self");
                        builder_->CreateStore(lv, tmp);
                        selfPtr = tmp;
                    }
                    return builder_->CreateCall(opFn, {selfPtr});
                }
            }
            if (un->op == TokenKind::AMP)
            {
                return genLValuePtr(un->operand.get());
            }
            if (un->op == TokenKind::STAR)
            {
                llvm::Value *ptr = genExpr(un->operand.get());
                if (sanitizeUbsan_)
                {
                    emitTrapUnless(builder_->CreateICmpNE(ptr, llvm::ConstantPointerNull::get(ptrTy_)), "ubsan.null");
                }
                return builder_->CreateLoad(toLLVMType(ty), ptr);
            }
            llvm::Value *v = genExpr(un->operand.get());
            if (un->op == TokenKind::BANG || un->op == TokenKind::TILDE)
                return builder_->CreateNot(v);
            if (un->op == TokenKind::MINUS)
            {
                bool isFlt = ty->isFloat() || ty->kind == TypeKind::V4F32 || ty->kind == TypeKind::V4F64;
                return isFlt ? builder_->CreateFNeg(v) : builder_->CreateNeg(v);
            }
        }
        if (auto *bin = dynamic_cast<const BinaryExpr *>(expr))
        {
            // User-defined operator overload call on struct/class
            std::string opFnName = sema_.getResolvedSymbolName(expr);
            if (!opFnName.empty())
            {
                if (llvm::Function *opFn = module_->getFunction(opFnName))
                {
                    llvm::Value *selfPtr = genLValuePtr(bin->lhs.get());
                    if (!selfPtr)
                    {
                        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                        llvm::Value *lv = genExpr(bin->lhs.get());
                        llvm::AllocaInst *tmp = createEntryAlloca(fn, lv->getType(), "op.self");
                        builder_->CreateStore(lv, tmp);
                        selfPtr = tmp;
                    }
                    llvm::Value *rv = genExpr(bin->rhs.get());
                    return builder_->CreateCall(opFn, {selfPtr, rv});
                }
            }

            // Null / Result coalescing (`??`)
            if (bin->op == TokenKind::QUESTION_QUESTION)
            {
                llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                TypePtr lTy = sema_.getExprType(bin->lhs.get());
            TypePtr rTy = sema_.getExprType(bin->rhs.get());
                llvm::Value *l = genExpr(bin->lhs.get());
                llvm::Type *resLLVM = toLLVMType(ty);
                llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "coal.ok", fn);
                llvm::BasicBlock *fbBB = llvm::BasicBlock::Create(*ctx_, "coal.fb", fn);
                llvm::BasicBlock *mergeBB = llvm::BasicBlock::Create(*ctx_, "coal.merge", fn);

                llvm::AllocaInst *tmpUnion = nullptr;
                if (lTy && lTy->kind == TypeKind::ENUM && lTy->isTaggedUnion())
                {
                    tmpUnion = createEntryAlloca(fn, toLLVMType(lTy), "coal.enum");
                    builder_->CreateStore(l, tmpUnion);
                    llvm::Value *tag = builder_->CreateExtractValue(l, 0, "coal.tag");
                    std::string okName = lTy->enumPayloads.count("Ok") ? "Ok" : "Ulladhu";
                    int64_t okTag = lTy->enumVariants.at(okName);
                    builder_->CreateCondBr(builder_->CreateICmpEQ(tag, llvm::ConstantInt::get(i64Ty_, okTag)),
                                           okBB, fbBB);
                }
                else
                {
                    llvm::Value *isNonNull = builder_->CreateICmpNE(l, llvm::ConstantPointerNull::get(ptrTy_));
                    builder_->CreateCondBr(isNonNull, okBB, fbBB);
                }

                builder_->SetInsertPoint(okBB);
                llvm::Value *okVal = tmpUnion
                                         ? builder_->CreateLoad(resLLVM, builder_->CreateStructGEP(toLLVMType(lTy), tmpUnion, 1))
                                         : l;
                llvm::BasicBlock *okEndBB = builder_->GetInsertBlock();
                builder_->CreateBr(mergeBB);

                builder_->SetInsertPoint(fbBB);
                llvm::Value *r = genExpr(bin->rhs.get());
                r = coerceValue(r, sema_.getExprType(bin->rhs.get()), resLLVM, bin->rhs.get(), ty);
                llvm::BasicBlock *fbEndBB = builder_->GetInsertBlock();
                builder_->CreateBr(mergeBB);

                builder_->SetInsertPoint(mergeBB);
                llvm::PHINode *phi = builder_->CreatePHI(resLLVM, 2, "coal.res");
                phi->addIncoming(okVal, okEndBB);
                phi->addIncoming(r, fbEndBB);
                return phi;
            }

            // Short-circuit && and ||
            if (bin->op == TokenKind::AMP_AMP || bin->op == TokenKind::PIPE_PIPE)
            {
                llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                llvm::Value *l = genExpr(bin->lhs.get());
                llvm::BasicBlock *lhsEndBB = builder_->GetInsertBlock();
                llvm::BasicBlock *rhsBB = llvm::BasicBlock::Create(*ctx_, "sc.rhs", fn);
                llvm::BasicBlock *mergeBB = llvm::BasicBlock::Create(*ctx_, "sc.merge", fn);

                if (bin->op == TokenKind::AMP_AMP)
                {
                    builder_->CreateCondBr(l, rhsBB, mergeBB);
                }
                else
                {
                    builder_->CreateCondBr(l, mergeBB, rhsBB);
                }

                builder_->SetInsertPoint(rhsBB);
                llvm::Value *r = genExpr(bin->rhs.get());
                llvm::BasicBlock *rhsEndBB = builder_->GetInsertBlock();
                builder_->CreateBr(mergeBB);

                builder_->SetInsertPoint(mergeBB);
                llvm::PHINode *phi = builder_->CreatePHI(i1Ty_, 2, "sc.res");
                phi->addIncoming(llvm::ConstantInt::get(i1Ty_, bin->op == TokenKind::AMP_AMP ? 0 : 1), lhsEndBB);
                phi->addIncoming(r, rhsEndBB);
                return phi;
            }

            // Flatten chained `sorgal +` trees into a single allocation before evaluating operands
            if (bin->op == TokenKind::PLUS)
            {
                TypePtr lhsTyCheck = sema_.getExprType(bin->lhs.get());
                if (lhsTyCheck && lhsTyCheck->kind == TypeKind::SORGAL)
                {
                    std::vector<const Expr *> chain;
                    std::function<void(const Expr *)> collectPlus = [&](const Expr *e) {
                        if (auto *b = dynamic_cast<const BinaryExpr *>(e);
                            b && b->op == TokenKind::PLUS &&
                            sema_.getExprType(b->lhs.get()) &&
                            sema_.getExprType(b->lhs.get())->kind == TypeKind::SORGAL)
                        {
                            collectPlus(b->lhs.get());
                            collectPlus(b->rhs.get());
                        }
                        else
                        {
                            chain.push_back(e);
                        }
                    };
                    collectPlus(bin);
                    if (chain.size() > 2)
                    {
                        std::vector<std::pair<llvm::Value *, llvm::Value *>> parts;
                        parts.reserve(chain.size());
                        for (const Expr *item : chain)
                        {
                            llvm::Value *sv = genExpr(item);
                            parts.push_back({builder_->CreateExtractValue(sv, 0),
                                             builder_->CreateExtractValue(sv, 1)});
                        }
                        auto [catPtr, catLen] = buildSorgalPartsRaw(parts);
                        return packSorgal(catPtr, catLen);
                    }
                }
            }

            llvm::Value *l = genExpr(bin->lhs.get());
            llvm::Value *r = genExpr(bin->rhs.get());
            TypePtr lTy = sema_.getExprType(bin->lhs.get());
            TypePtr rTy = sema_.getExprType(bin->rhs.get());
            if (lTy->isSimdVec())
            {
                bool isFloatVec = (lTy->kind == TypeKind::V4F32 || lTy->kind == TypeKind::V4F64);
                switch (bin->op)
                {
                case TokenKind::PLUS:
                    return isFloatVec ? builder_->CreateFAdd(l, r) : builder_->CreateAdd(l, r);
                case TokenKind::MINUS:
                    return isFloatVec ? builder_->CreateFSub(l, r) : builder_->CreateSub(l, r);
                case TokenKind::STAR:
                    return isFloatVec ? builder_->CreateFMul(l, r) : builder_->CreateMul(l, r);
                case TokenKind::SLASH:
                    return isFloatVec ? builder_->CreateFDiv(l, r) : builder_->CreateSDiv(l, r);
                case TokenKind::PERCENT:
                    return isFloatVec ? builder_->CreateFRem(l, r) : builder_->CreateSRem(l, r);
                default:
                    break;
                }
            }
            auto ptrElemType = [&](const TypePtr &pt) -> llvm::Type * {
                if (pt && pt->elementType && pt->elementType->kind != TypeKind::INMAI)
                    return toLLVMType(pt->elementType);
                return i8Ty_;
            };
            auto toI64Offset = [&](llvm::Value *v, const TypePtr &vt) -> llvm::Value * {
                if (v->getType() == i64Ty_) return v;
                return builder_->CreateIntCast(v, i64Ty_, vt ? !vt->isUnsigned() : true);
            };
            bool isFloat = lTy->isFloat();
            bool isUnsigned = lTy->isUnsigned();
            switch (bin->op)
            {
            case TokenKind::PLUS:
                if (lTy->kind == TypeKind::SORGAL)
                    return emitSorgalConcat(l, r);
                if (lTy->kind == TypeKind::POINTER)
                    return builder_->CreateGEP(ptrElemType(lTy), l, toI64Offset(r, rTy), "ptr.add");
                if (rTy->kind == TypeKind::POINTER)
                    return builder_->CreateGEP(ptrElemType(rTy), r, toI64Offset(l, lTy), "ptr.add");
                return isFloat ? builder_->CreateFAdd(l, r) : builder_->CreateAdd(l, r);
            case TokenKind::MINUS:
                if (lTy->kind == TypeKind::POINTER && rTy->kind == TypeKind::POINTER)
                    return builder_->CreatePtrDiff(ptrElemType(lTy), l, r, "ptr.diff");
                if (lTy->kind == TypeKind::POINTER)
                    return builder_->CreateGEP(ptrElemType(lTy), l,
                                               builder_->CreateNeg(toI64Offset(r, rTy)), "ptr.sub");
                return isFloat ? builder_->CreateFSub(l, r) : builder_->CreateSub(l, r);
            case TokenKind::STAR:
                return isFloat ? builder_->CreateFMul(l, r) : builder_->CreateMul(l, r);
            case TokenKind::SLASH:
                if (isFloat)
                    return builder_->CreateFDiv(l, r);
                if (sanitizeUbsan_)
                {
                    emitTrapUnless(builder_->CreateICmpNE(r, llvm::ConstantInt::get(r->getType(), 0)),
                                   "ubsan.divzero");
                }
                return isUnsigned ? builder_->CreateUDiv(l, r) : builder_->CreateSDiv(l, r);
            case TokenKind::PERCENT:
                if (isFloat)
                    return builder_->CreateFRem(l, r);
                if (sanitizeUbsan_)
                {
                    emitTrapUnless(builder_->CreateICmpNE(r, llvm::ConstantInt::get(r->getType(), 0)),
                                   "ubsan.remzero");
                }
                return isUnsigned ? builder_->CreateURem(l, r) : builder_->CreateSRem(l, r);
            case TokenKind::PIPE:
                return builder_->CreateOr(l, r);
            case TokenKind::CARET:
                return builder_->CreateXor(l, r);
            case TokenKind::AMP:
                return builder_->CreateAnd(l, r);
            case TokenKind::SHL:
                return builder_->CreateShl(l, r);
            case TokenKind::SHR:
                return isUnsigned ? builder_->CreateLShr(l, r) : builder_->CreateAShr(l, r);
            case TokenKind::EQ_EQ:
                if (lTy->kind == TypeKind::SORGAL && rTy->kind == TypeKind::SORGAL)
                    return emitSorgalEquals(l, r);
                return isFloat ? builder_->CreateFCmpOEQ(l, r) : builder_->CreateICmpEQ(l, r);
            case TokenKind::BANG_EQ:
                if (lTy->kind == TypeKind::SORGAL && rTy->kind == TypeKind::SORGAL)
                    return builder_->CreateNot(emitSorgalEquals(l, r));
                return isFloat ? builder_->CreateFCmpONE(l, r) : builder_->CreateICmpNE(l, r);
            case TokenKind::LT:
                if (isFloat)
                    return builder_->CreateFCmpOLT(l, r);
                return isUnsigned ? builder_->CreateICmpULT(l, r) : builder_->CreateICmpSLT(l, r);
            case TokenKind::LT_EQ:
                if (isFloat)
                    return builder_->CreateFCmpOLE(l, r);
                return isUnsigned ? builder_->CreateICmpULE(l, r) : builder_->CreateICmpSLE(l, r);
            case TokenKind::GT:
                if (isFloat)
                    return builder_->CreateFCmpOGT(l, r);
                return isUnsigned ? builder_->CreateICmpUGT(l, r) : builder_->CreateICmpSGT(l, r);
            case TokenKind::GT_EQ:
                if (isFloat)
                    return builder_->CreateFCmpOGE(l, r);
                return isUnsigned ? builder_->CreateICmpUGE(l, r) : builder_->CreateICmpSGE(l, r);
            default:
                break;
            }
        }
        if (auto *cast = dynamic_cast<const CastExpr *>(expr))
        {
            llvm::Value *v = genExpr(cast->expr.get());
            TypePtr srcTy = sema_.getExprType(cast->expr.get());
            llvm::Type *dstLLVM = toLLVMType(ty);
            if (srcTy->isInteger() && ty->isFloat())
            {
                return srcTy->isUnsigned() ? builder_->CreateUIToFP(v, dstLLVM) : builder_->CreateSIToFP(v, dstLLVM);
            }
            if (srcTy->isFloat() && ty->isInteger())
            {
                return ty->isUnsigned() ? builder_->CreateFPToUI(v, dstLLVM) : builder_->CreateFPToSI(v, dstLLVM);
            }
            if (srcTy->isFloat() && ty->isFloat())
            {
                return builder_->CreateFPCast(v, dstLLVM);
            }
            if ((srcTy->isInteger() || srcTy->kind == TypeKind::EZHUTHU) &&
                (ty->isInteger() || ty->kind == TypeKind::EZHUTHU))
            {
                bool isSigned = (srcTy->kind == TypeKind::EZHUTHU) ? false : !srcTy->isUnsigned();
                return builder_->CreateIntCast(v, dstLLVM, isSigned);
            }
            return builder_->CreateBitOrPointerCast(v, dstLLVM);
        }
        if (auto *mem = dynamic_cast<const MemberExpr *>(expr))
        {
            TypePtr objTy = sema_.getExprType(mem->object.get());
            if (objTy->kind == TypeKind::SORGAL && mem->member == "alavu")
            {
                return builder_->CreateExtractValue(genExpr(mem->object.get()), 1, "str.len");
            }
            if (objTy->kind == TypeKind::SLICE && mem->member == "alavu")
            {
                return builder_->CreateExtractValue(genExpr(mem->object.get()), 1, "slice.len");
            }
            if (objTy->kind == TypeKind::ARRAY && mem->member == "alavu")
            {
                return llvm::ConstantInt::get(i64Ty_, objTy->arraySize);
            }
            if (objTy->kind == TypeKind::ENUM)
            {
                int64_t tag = objTy->enumVariants.at(mem->member);
                if (!objTy->isTaggedUnion())
                {
                    return llvm::ConstantInt::get(i64Ty_, tag);
                }
                llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                llvm::Type *uTy = toLLVMType(objTy);
                llvm::AllocaInst *tmp = createEntryAlloca(fn, uTy, "union.unit");
                llvm::Value *tagPtr = builder_->CreateStructGEP(uTy, tmp, 0);
                builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, tag), tagPtr);
                return builder_->CreateLoad(uTy, tmp);
            }
            if (objTy->isSimdVec())
            {
                unsigned lane = 0;
                if (mem->member == "y")
                    lane = 1;
                else if (mem->member == "z")
                    lane = 2;
                else if (mem->member == "w")
                    lane = 3;
                return builder_->CreateExtractElement(genExpr(mem->object.get()), lane, "simd." + mem->member);
            }
            if (objTy->kind == TypeKind::MODULE)
            {
                std::string target = sema_.getResolvedSymbolName(expr);
                if (target.empty())
                    target = mem->member;
                if (VarSlot *slot = lookupVar(target))
                {
                    return builder_->CreateLoad(slot->llvmType, slot->ptr, target);
                }
                if (llvm::Function *fn = lookupCalleeFunction(target))
                {
                    return packClosure(getOrCreateFnThunk(fn), llvm::ConstantPointerNull::get(ptrTy_));
                }
                return nullptr;
            }
            if (objTy->kind == TypeKind::TUPLE)
            {
                unsigned idx = static_cast<unsigned>(std::stoull(mem->member));
                return builder_->CreateExtractValue(genExpr(mem->object.get()), idx, "tup." + mem->member);
            }
            llvm::Value *fieldPtr = genLValuePtr(expr);
            if (fieldPtr)
            {
                return builder_->CreateLoad(toLLVMType(ty), fieldPtr, mem->member);
            }
        }
        if (auto *idx = dynamic_cast<const IndexExpr *>(expr))
        {
            std::string getFnName = sema_.getResolvedSymbolName(expr);
            if (!getFnName.empty())
            {
                if (llvm::Function *getFn = module_->getFunction(getFnName))
                {
                    TypePtr arrTy = sema_.getExprType(idx->array.get());
                    llvm::Value *objPtr = (arrTy && arrTy->kind == TypeKind::POINTER)
                                              ? genExpr(idx->array.get())
                                              : genLValuePtr(idx->array.get());
                    if (!objPtr)
                    {
                        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                        llvm::Value *objVal = genExpr(idx->array.get());
                        llvm::AllocaInst *tmp = createEntryAlloca(fn, objVal->getType(), "get.self");
                        builder_->CreateStore(objVal, tmp);
                        objPtr = tmp;
                    }
                    llvm::Value *idxVal = genExpr(idx->index.get());
                    llvm::Type *idxParamTy = getFn->getFunctionType()->getParamType(1);
                    if (idxVal->getType() != idxParamTy)
                        idxVal = coerceValue(idxVal, sema_.getExprType(idx->index.get()), idxParamTy, idx->index.get());
                    return builder_->CreateCall(getFn, {objPtr, idxVal});
                }
            }
            TypePtr arrTy = sema_.getExprType(idx->array.get());
            if (arrTy && arrTy->isSimdVec())
            {
                return builder_->CreateExtractElement(genExpr(idx->array.get()), genExpr(idx->index.get()), "simd.elem");
            }
            llvm::Value *elemPtr = genLValuePtr(expr);
            if (elemPtr)
            {
                return builder_->CreateLoad(toLLVMType(ty), elemPtr);
            }
        }
        if (auto *slc = dynamic_cast<const SliceExpr *>(expr))
        {
            TypePtr tTy = sema_.getExprType(slc->target.get());
            llvm::Value *startVal = slc->start ? genExpr(slc->start.get()) : llvm::ConstantInt::get(i64Ty_, 0);
            if (startVal->getType() != i64Ty_)
                startVal = builder_->CreateIntCast(startVal, i64Ty_, true);

            llvm::Value *basePtr = nullptr;
            llvm::Value *totalLen = nullptr;
            llvm::Type *elemLLVM = nullptr;
            bool checkUpper = true;

            if (tTy->kind == TypeKind::ARRAY)
            {
                llvm::Value *arrPtr = genLValuePtr(slc->target.get());
                if (!arrPtr)
                {
                    llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                    llvm::Value *arrVal = genExpr(slc->target.get());
                    llvm::AllocaInst *tmp = createEntryAlloca(fn, arrVal->getType(), "arr.slice.tmp");
                    builder_->CreateStore(arrVal, tmp);
                    arrPtr = tmp;
                }
                basePtr = builder_->CreateGEP(toLLVMType(tTy), arrPtr,
                                              {llvm::ConstantInt::get(i64Ty_, 0), startVal});
                totalLen = llvm::ConstantInt::get(i64Ty_, tTy->arraySize);
            }
            else if (tTy->kind == TypeKind::SLICE || tTy->kind == TypeKind::SORGAL)
            {
                llvm::Value *fat = genExpr(slc->target.get());
                basePtr = builder_->CreateExtractValue(fat, 0, "slice.base");
                totalLen = builder_->CreateExtractValue(fat, 1, "slice.cap");
                elemLLVM = (tTy->kind == TypeKind::SORGAL) ? i8Ty_ : toLLVMType(tTy->elementType);
            }
            else if (tTy->kind == TypeKind::POINTER)
            {
                basePtr = genExpr(slc->target.get());
                elemLLVM = toLLVMType(tTy->elementType);
                checkUpper = false;
            }

            if (basePtr && (slc->end || totalLen))
            {
                llvm::Value *endVal = slc->end ? genExpr(slc->end.get()) : totalLen;
                if (endVal && endVal->getType() != i64Ty_)
                    endVal = builder_->CreateIntCast(endVal, i64Ty_, true);
                if (!endVal)
                    return nullptr;
                emitSliceBoundsCheck(startVal, endVal, totalLen, checkUpper);
                llvm::Value *slicePtr = elemLLVM ? builder_->CreateGEP(elemLLVM, basePtr, startVal) : basePtr;
                llvm::Value *sliceLen = builder_->CreateSub(endVal, startVal, "slice.len");
                return (tTy->kind == TypeKind::SORGAL) ? packSorgal(slicePtr, sliceLen)
                                                       : packSlice(slicePtr, sliceLen);
            }
        }
        if (auto *sl = dynamic_cast<const StructLitExpr *>(expr))
        {
            llvm::Function *fn = builder_->GetInsertBlock()->getParent();
            llvm::Type *stTy = toLLVMType(ty);
            llvm::AllocaInst *tmp = createEntryAlloca(fn, stTy, sl->typeName + ".lit");
            std::vector<bool> provided(ty->fields.size(), false);
            for (const auto &fi : sl->fields)
            {
                auto fIdx = ty->fieldIndex.at(fi.name);
                provided[fIdx] = true;
                llvm::Value *fPtr = builder_->CreateStructGEP(stTy, tmp, static_cast<unsigned>(fIdx));
                llvm::Value *fVal = genExpr(fi.value.get());
                llvm::Type *fLLVM = toLLVMType(ty->fields[fIdx].type);
                if (fVal && fVal->getType() != fLLVM)
                    fVal = coerceValue(fVal, sema_.getExprType(fi.value.get()), fLLVM, fi.value.get(), ty->fields[fIdx].type);
                builder_->CreateStore(fVal, fPtr);
            }
            for (size_t i = 0; i < ty->fields.size(); ++i)
            {
                if (provided[i]) continue;
                llvm::Value *fPtr = builder_->CreateStructGEP(stTy, tmp, static_cast<unsigned>(i));
                llvm::Type *fLLVM = toLLVMType(ty->fields[i].type);
                if (ty->fields[i].defaultValue)
                {
                    llvm::Value *dVal = genExpr(ty->fields[i].defaultValue);
                    if (dVal && dVal->getType() != fLLVM)
                        dVal = coerceValue(dVal, sema_.getExprType(ty->fields[i].defaultValue), fLLVM,
                                           ty->fields[i].defaultValue, ty->fields[i].type);
                    builder_->CreateStore(dVal, fPtr);
                }
                else
                {
                    builder_->CreateStore(llvm::Constant::getNullValue(fLLVM), fPtr);
                }
            }
            return builder_->CreateLoad(stTy, tmp);
        }
        if (auto *tl = dynamic_cast<const TupleLitExpr *>(expr))
        {
            llvm::Type *tupTy = toLLVMType(ty);
            llvm::Value *agg = llvm::UndefValue::get(tupTy);
            for (unsigned i = 0; i < tl->elements.size(); ++i)
            {
                llvm::Value *ev = genExpr(tl->elements[i].get());
                if (i < ty->tupleElements.size())
                {
                    llvm::Type *expLLVM = toLLVMType(ty->tupleElements[i]);
                    if (ev && ev->getType() != expLLVM)
                    {
                        ev = coerceValue(ev, sema_.getExprType(tl->elements[i].get()), expLLVM,
                                         tl->elements[i].get(), ty->tupleElements[i]);
                    }
                }
                if (ev)
                    agg = builder_->CreateInsertValue(agg, ev, i);
            }
            return agg;
        }
        if (auto *call = dynamic_cast<const CallExpr *>(expr))
        {
            std::string printBuiltin = sema_.getBuiltinPrintName(call);
            if (!printBuiltin.empty())
            {
                return emitBuiltinPrintCall(call, printBuiltin == "achiduVari");
            }
            auto emitClassCtor = [&](const std::string &clsName) -> llvm::Value *
            {
                llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                llvm::Type *clsLLVM = toLLVMType(ty);
                llvm::AllocaInst *tmp = createEntryAlloca(fn, clsLLVM, clsName + ".obj");
                size_t ctorIdx = sema_.getResolvedCtorIndex(call);
                llvm::Function *ctorFn = module_->getFunction(clsName + "__uruvakku_" + std::to_string(ctorIdx));
                if (ctorFn)
                {
                    std::vector<llvm::Value *> args{tmp};
                    TypePtr ctorIyalTy = (ctorIdx < ty->constructorTypes.size()) ? ty->constructorTypes[ctorIdx] : nullptr;
                    appendCallArgs(args, call, ctorFn->getFunctionType(), 1, false, ctorIyalTy);
                    builder_->CreateCall(ctorFn, args);
                }
                return builder_->CreateLoad(clsLLVM, tmp);
            };

            // Class constructor call or generic function call: Name[<T>](args...)
            if (auto *id = dynamic_cast<const IdentExpr *>(call->callee.get()))
            {
                std::string resolvedGen = sema_.getResolvedGenericName(expr);
                std::string resolvedSym = sema_.getResolvedSymbolName(expr);
                std::string targetName = !resolvedGen.empty()
                                             ? resolvedGen
                                             : (!resolvedSym.empty() ? resolvedSym : sema_.resolveSymbolAlias(id->name));
                TypePtr calleeIyalTy = sema_.getExprType(call->callee.get());
                llvm::Function *calleeFn = lookupCalleeFunction(targetName);
                if (ty && ty->kind == TypeKind::CLASS && !calleeFn &&
                    (!calleeIyalTy || calleeIyalTy->kind != TypeKind::FUNCTION))
                {
                    return emitClassCtor(targetName);
                }
                if (calleeFn)
                {
                    bool isExt = externFuncs_.count(targetName) > 0;
                    std::vector<llvm::Value *> args;
                    appendCallArgs(args, call, calleeFn->getFunctionType(), 0, isExt, calleeIyalTy);
                    return builder_->CreateCall(calleeFn, args);
                }
                // Indirect call through closure variable
                if (VarSlot *slot = lookupVar(id->name))
                {
                    if (slot->iyalType && slot->iyalType->kind == TypeKind::FUNCTION)
                    {
                        llvm::Value *clsVal = builder_->CreateLoad(slot->llvmType, slot->ptr);
                        return emitClosureCall(clsVal, slot->iyalType, getEffectiveCallArgs(call));
                    }
                }
                return nullptr;
            }
            // Tagged union constructor, module alias call, or class method call
            if (auto *mem = dynamic_cast<const MemberExpr *>(call->callee.get()))
            {
                TypePtr objTy = sema_.getExprType(mem->object.get());
                if (objTy->kind == TypeKind::ENUM && objTy->isTaggedUnion())
                {
                    llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                    llvm::Type *uTy = toLLVMType(objTy);
                    llvm::AllocaInst *tmp = createEntryAlloca(fn, uTy, "union.lit");
                    int64_t tag = objTy->enumVariants.at(mem->member);
                    llvm::Value *tagPtr = builder_->CreateStructGEP(uTy, tmp, 0);
                    builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, tag), tagPtr);
                    if (!call->args.empty())
                    {
                        llvm::Value *payloadPtr = builder_->CreateStructGEP(uTy, tmp, 1);
                        llvm::Value *argVal = genExpr(call->args[0].get());
                        builder_->CreateStore(argVal, payloadPtr);
                    }
                    return builder_->CreateLoad(uTy, tmp);
                }
                if (objTy->isSimdVec())
                {
                    unsigned lane = 0;
                    if (mem->member == "y")
                        lane = 1;
                    else if (mem->member == "z")
                        lane = 2;
                    else if (mem->member == "w")
                        lane = 3;
                    return builder_->CreateExtractElement(genExpr(mem->object.get()), lane, "simd." + mem->member);
                }
                if (objTy->kind == TypeKind::MODULE)
                {
                    std::string resolvedGen = sema_.getResolvedGenericName(expr);
                    std::string resolvedSym = sema_.getResolvedSymbolName(expr);
                    std::string targetName = !resolvedGen.empty()
                                                 ? resolvedGen
                                                 : (!resolvedSym.empty() ? resolvedSym : mem->member);
                    TypePtr modCalleeTy = sema_.getExprType(call->callee.get());
                    if (ty && ty->kind == TypeKind::CLASS &&
                        (!modCalleeTy || modCalleeTy->kind != TypeKind::FUNCTION))
                    {
                        return emitClassCtor(targetName);
                    }
                    llvm::Function *modFn = lookupCalleeFunction(targetName);
                    if (!modFn)
                        return nullptr;
                    bool isExt = externFuncs_.count(targetName) > 0;
                    std::vector<llvm::Value *> args;
                    appendCallArgs(args, call, modFn->getFunctionType(), 0, isExt, modCalleeTy);
                    return builder_->CreateCall(modFn, args);
                }
                TypePtr baseTy = (objTy->kind == TypeKind::POINTER) ? objTy->elementType : objTy;
                // Dynamic dispatch through oppu interface trait object { data_ptr, vtable_ptr }
                if (baseTy && baseTy->kind == TypeKind::INTERFACE && baseTy->methods.count(mem->member))
                {
                    llvm::Value *traitVal = (objTy->kind == TypeKind::POINTER)
                                                ? builder_->CreateLoad(getTraitObjType(), genExpr(mem->object.get()))
                                                : genExpr(mem->object.get());
                    llvm::Value *dataPtr = builder_->CreateExtractValue(traitVal, 0, "trait.data");
                    llvm::Value *vtablePtr = builder_->CreateExtractValue(traitVal, 1, "trait.vt");

                    const auto &methodNames = getVTableMethodOrder(baseTy);
                    size_t slotIdx = 0;
                    for (; slotIdx < methodNames.size(); ++slotIdx)
                    {
                        if (methodNames[slotIdx] == mem->member)
                            break;
                    }
                    llvm::Value *slotPtr = builder_->CreateGEP(ptrTy_, vtablePtr, llvm::ConstantInt::get(i64Ty_, slotIdx));
                    llvm::Value *fnPtr = builder_->CreateLoad(ptrTy_, slotPtr, mem->member + ".vfn");

                    TypePtr mFnIyalTy = baseTy->methods.at(mem->member).funcType;
                    std::vector<llvm::Type *> pTys{ptrTy_};
                    for (const auto &pt : mFnIyalTy->paramTypes)
                        pTys.push_back(toLLVMType(pt));
                    auto *fnTy = llvm::FunctionType::get(toLLVMType(mFnIyalTy->returnType), pTys, false);

                    std::vector<llvm::Value *> args{dataPtr};
                    appendCallArgs(args, call, fnTy, 1, false, mFnIyalTy);
                    return builder_->CreateCall(fnTy, fnPtr, args);
                }
                // Closure field on struct/class: obj.fn_field(args...)
                if (baseTy && baseTy->fieldIndex.count(mem->member))
                {
                    TypePtr fTy = baseTy->fields[baseTy->fieldIndex.at(mem->member)].type;
                    if (fTy && fTy->kind == TypeKind::FUNCTION)
                    {
                        llvm::Value *fnFieldPtr = genLValuePtr(call->callee.get());
                        llvm::Value *clsVal = nullptr;
                        if (fnFieldPtr)
                        {
                            clsVal = builder_->CreateLoad(getClosureType(), fnFieldPtr);
                        }
                        else
                        {
                            llvm::Value *objVal = genExpr(mem->object.get());
                            if (objVal)
                                clsVal = builder_->CreateExtractValue(
                                    objVal, static_cast<unsigned>(baseTy->fieldIndex.at(mem->member)));
                        }
                        if (clsVal)
                            return emitClosureCall(clsVal, fTy, getEffectiveCallArgs(call));
                    }
                }
                std::string resolvedGen = sema_.getResolvedGenericName(expr);
                std::string targetFnName = !resolvedGen.empty() ? resolvedGen : (baseTy->name + "__" + mem->member);
                llvm::Function *methodFn = module_->getFunction(targetFnName);
                if (!methodFn)
                    return nullptr;
                llvm::Value *selfPtr = nullptr;
                if (objTy->kind == TypeKind::POINTER)
                {
                    selfPtr = genExpr(mem->object.get());
                }
                else
                {
                    selfPtr = genLValuePtr(mem->object.get());
                    if (!selfPtr)
                    {
                        llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                        llvm::Value *objVal = genExpr(mem->object.get());
                        llvm::AllocaInst *tmp = createEntryAlloca(fn, objVal->getType(), "self.tmp");
                        builder_->CreateStore(objVal, tmp);
                        selfPtr = tmp;
                    }
                }
                std::vector<llvm::Value *> args{selfPtr};
                appendCallArgs(args, call, methodFn->getFunctionType(), 1, false, sema_.getExprType(call->callee.get()));
                return builder_->CreateCall(methodFn, args);
            }
            // Arbitrary callable expression returning a closure (e.g. make_adder(5)(10) or arr[0](x))
            TypePtr calleeTy = sema_.getExprType(call->callee.get());
            if (calleeTy && calleeTy->kind == TypeKind::FUNCTION)
            {
                llvm::Value *clsVal = genExpr(call->callee.get());
                if (clsVal)
                    return emitClosureCall(clsVal, calleeTy, getEffectiveCallArgs(call));
            }
        }

        if (auto *al = dynamic_cast<const ArrayLitExpr *>(expr))
        {
            llvm::Function *fn = builder_->GetInsertBlock()->getParent();
            llvm::Type *arrTy = toLLVMType(ty);
            llvm::AllocaInst *tmp = createEntryAlloca(fn, arrTy, "arr.lit");
            llvm::Type *elemLLVM = toLLVMType(ty->elementType);
            if (al->repeatCount && !al->elements.empty())
            {
                llvm::Value *ev = genExpr(al->elements[0].get());
                ev = coerceValue(ev, sema_.getExprType(al->elements[0].get()),
                                 elemLLVM, al->elements[0].get(), ty->elementType);
                bool usedFastMemset = false;
                if (auto *ci = llvm::dyn_cast<llvm::ConstantInt>(ev))
                {
                    uint64_t totalBytes = module_->getDataLayout().getTypeAllocSize(arrTy);
                    if (ci->isZero())
                    {
                        builder_->CreateMemSet(tmp, llvm::ConstantInt::get(i8Ty_, 0),
                                               llvm::ConstantInt::get(i64Ty_, totalBytes), llvm::Align(1));
                        usedFastMemset = true;
                    }
                    else if (elemLLVM == i8Ty_)
                    {
                        builder_->CreateMemSet(tmp, ev,
                                               llvm::ConstantInt::get(i64Ty_, totalBytes), llvm::Align(1));
                        usedFastMemset = true;
                    }
                }
                if (!usedFastMemset && ty->arraySize > 16)
                {
                    llvm::AllocaInst *idxAlloca = createEntryAlloca(fn, i64Ty_, "rep.idx");
                    builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, 0), idxAlloca);
                    llvm::BasicBlock *condBB = llvm::BasicBlock::Create(*ctx_, "rep.cond", fn);
                    llvm::BasicBlock *bodyBB = llvm::BasicBlock::Create(*ctx_, "rep.body", fn);
                    llvm::BasicBlock *doneBB = llvm::BasicBlock::Create(*ctx_, "rep.done", fn);
                    builder_->CreateBr(condBB);
                    builder_->SetInsertPoint(condBB);
                    llvm::Value *curI = builder_->CreateLoad(i64Ty_, idxAlloca);
                    builder_->CreateCondBr(
                        builder_->CreateICmpULT(curI, llvm::ConstantInt::get(i64Ty_, ty->arraySize)),
                        bodyBB, doneBB);
                    builder_->SetInsertPoint(bodyBB);
                    llvm::Value *elemPtr = builder_->CreateGEP(
                        arrTy, tmp, {llvm::ConstantInt::get(i64Ty_, 0), curI});
                    builder_->CreateStore(ev, elemPtr);
                    builder_->CreateStore(builder_->CreateAdd(curI, llvm::ConstantInt::get(i64Ty_, 1)), idxAlloca);
                    builder_->CreateBr(condBB);
                    builder_->SetInsertPoint(doneBB);
                }
                else if (!usedFastMemset)
                {
                    for (uint64_t i = 0; i < ty->arraySize; ++i)
                    {
                        llvm::Value *elemPtr = builder_->CreateGEP(
                            arrTy, tmp,
                            {llvm::ConstantInt::get(i64Ty_, 0), llvm::ConstantInt::get(i64Ty_, i)});
                        builder_->CreateStore(ev, elemPtr);
                    }
                }
            }
            else
            {
                for (size_t i = 0; i < al->elements.size(); ++i)
                {
                    llvm::Value *elemPtr = builder_->CreateGEP(
                        arrTy, tmp,
                        {llvm::ConstantInt::get(i64Ty_, 0), llvm::ConstantInt::get(i64Ty_, i)});
                    llvm::Value *ev = genExpr(al->elements[i].get());
                    ev = coerceValue(ev, sema_.getExprType(al->elements[i].get()),
                                     elemLLVM, al->elements[i].get(), ty->elementType);
                    builder_->CreateStore(ev, elemPtr);
                }
            }
            return builder_->CreateLoad(arrTy, tmp);
        }
        if (auto *sz = dynamic_cast<const SizeOfExpr *>(expr))
        {
            TypePtr resolved = sema_.lookupTypeNode(sz->targetType.get());
            uint64_t bytes = module_->getDataLayout().getTypeAllocSize(
                resolved ? toLLVMType(resolved) : typeNodeToLLVM(sz->targetType.get()));
            if (resolved && resolved->alignment > 0)
            {
                uint64_t a = resolved->alignment;
                bytes = ((bytes + a - 1) / a) * a;
            }
            return llvm::ConstantInt::get(i64Ty_, bytes);
        }
        if (auto *mc = dynamic_cast<const MacroCallExpr *>(expr))
        {
            if (mc->name == "c_sorgal" && !mc->args.empty())
            {
                if (auto *sl = dynamic_cast<const StringLitExpr *>(mc->args[0].get()))
                {
                    return builder_->CreateGlobalString(sl->value, "cstr");
                }
                llvm::Value *v = genExpr(mc->args[0].get());
                if (sema_.getExprType(mc->args[0].get())->kind == TypeKind::SORGAL)
                {
                    return builder_->CreateExtractValue(v, 0, "cstr");
                }
                return v;
            }
            if (mc->name == "sorgal" && !mc->args.empty())
            {
                llvm::Value *v = genExpr(mc->args[0].get());
                if (sema_.getExprType(mc->args[0].get())->kind == TypeKind::SORGAL)
                {
                    return v;
                }
                llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                llvm::Value *isNull = builder_->CreateIsNull(v, "sorgal.isnull");
                llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "sorgal.nonnull", fn);
                llvm::BasicBlock *nullBB = llvm::BasicBlock::Create(*ctx_, "sorgal.null", fn);
                llvm::BasicBlock *mergeBB = llvm::BasicBlock::Create(*ctx_, "sorgal.merge", fn);
                builder_->CreateCondBr(isNull, nullBB, okBB);
                builder_->SetInsertPoint(okBB);
                llvm::Value *len = builder_->CreateCall(getStrlenFn(), {v}, "len");
                llvm::Value *nonNullVal = packSorgal(v, len);
                builder_->CreateBr(mergeBB);
                builder_->SetInsertPoint(nullBB);
                llvm::Value *emptyVal = packSorgal(builder_->CreateGlobalString("", "empty"),
                                                   llvm::ConstantInt::get(i64Ty_, 0));
                builder_->CreateBr(mergeBB);
                builder_->SetInsertPoint(mergeBB);
                llvm::PHINode *phi = builder_->CreatePHI(getSorgalType(), 2, "sorgal.res");
                phi->addIncoming(nonNullVal, okBB);
                phi->addIncoming(emptyVal, nullBB);
                return phi;
            }
            if (mc->name == "urudhi" && !mc->args.empty())
            {
                llvm::Value *cond = genExpr(mc->args[0].get());
                if (cond && testMode_ && testFailGlobal_)
                {
                    llvm::Function *fn = builder_->GetInsertBlock()->getParent();
                    llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "urudhi.ok", fn);
                    llvm::BasicBlock *failBB = llvm::BasicBlock::Create(*ctx_, "urudhi.fail", fn);
                    builder_->CreateCondBr(cond, okBB, failBB);

                    builder_->SetInsertPoint(failBB);
                    builder_->CreateStore(builder_->CreateAdd(builder_->CreateLoad(i64Ty_, testFailGlobal_),
                                                              llvm::ConstantInt::get(i64Ty_, 1)),
                                          testFailGlobal_);
                    llvm::Value *fmt = builder_->CreateGlobalString("  FAIL urudhi! at %s:%u\n", "urudhi.fmt");
                    llvm::Value *fileStr = builder_->CreateGlobalString(mc->loc.filename, "urudhi.file");
                    builder_->CreateCall(getPrintfFn(), {fmt, fileStr, llvm::ConstantInt::get(i32Ty_, mc->loc.line)});
                    builder_->CreateBr(okBB);

                    builder_->SetInsertPoint(okBB);
                }
                return nullptr;
            }
            if ((mc->name == "bit_ctpop" || mc->name == "bit_clz" ||
                 mc->name == "bit_ctz" || mc->name == "bit_bswap32" ||
                 mc->name == "bit_bswap64") &&
                !mc->args.empty())
            {
                llvm::Value *v = genExpr(mc->args[0].get());
                if (!v)
                    return nullptr;
                if (mc->name == "bit_bswap32")
                {
                    llvm::Value *v32 = (v->getType() == i32Ty_) ? v : builder_->CreateIntCast(v, i32Ty_, false);
                    llvm::Function *fn = llvm::Intrinsic::getOrInsertDeclaration(
                        module_.get(), llvm::Intrinsic::bswap, {i32Ty_});
                    return builder_->CreateCall(fn, {v32}, "bswap32");
                }
                llvm::Value *v64 = (v->getType() == i64Ty_) ? v : builder_->CreateIntCast(v, i64Ty_, false);
                if (mc->name == "bit_bswap64")
                {
                    llvm::Function *fn = llvm::Intrinsic::getOrInsertDeclaration(
                        module_.get(), llvm::Intrinsic::bswap, {i64Ty_});
                    return builder_->CreateCall(fn, {v64}, "bswap64");
                }
                if (mc->name == "bit_ctpop")
                {
                    llvm::Function *fn = llvm::Intrinsic::getOrInsertDeclaration(
                        module_.get(), llvm::Intrinsic::ctpop, {i64Ty_});
                    return builder_->CreateCall(fn, {v64}, "ctpop");
                }
                llvm::Intrinsic::ID id = (mc->name == "bit_clz") ? llvm::Intrinsic::ctlz : llvm::Intrinsic::cttz;
                llvm::Function *fn = llvm::Intrinsic::getOrInsertDeclaration(module_.get(), id, {i64Ty_});
                return builder_->CreateCall(fn, {v64, llvm::ConstantInt::get(i1Ty_, 0)}, "bitz");
            }
            if (mc->name == "atomic_load" && !mc->args.empty())
            {
                llvm::Value *p = genExpr(mc->args[0].get());
                llvm::LoadInst *ld = builder_->CreateLoad(i64Ty_, p, "at.load");
                ld->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
                ld->setAlignment(llvm::Align(8));
                return ld;
            }
            if (mc->name == "atomic_store" && mc->args.size() >= 2)
            {
                llvm::Value *p = genExpr(mc->args[0].get());
                llvm::Value *v = genExpr(mc->args[1].get());
                if (v->getType() != i64Ty_)
                    v = builder_->CreateIntCast(v, i64Ty_, true);
                llvm::StoreInst *st = builder_->CreateStore(v, p);
                st->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
                st->setAlignment(llvm::Align(8));
                return nullptr;
            }
            if (mc->name == "atomic_add" && mc->args.size() >= 2)
            {
                llvm::Value *p = genExpr(mc->args[0].get());
                llvm::Value *d = genExpr(mc->args[1].get());
                if (d->getType() != i64Ty_)
                    d = builder_->CreateIntCast(d, i64Ty_, true);
                return builder_->CreateAtomicRMW(llvm::AtomicRMWInst::Add, p, d,
                                                 llvm::MaybeAlign(8), llvm::AtomicOrdering::SequentiallyConsistent);
            }
            if (mc->name == "atomic_cas" && mc->args.size() >= 3)
            {
                llvm::Value *p = genExpr(mc->args[0].get());
                llvm::Value *expV = genExpr(mc->args[1].get());
                llvm::Value *desV = genExpr(mc->args[2].get());
                if (expV->getType() != i64Ty_)
                    expV = builder_->CreateIntCast(expV, i64Ty_, true);
                if (desV->getType() != i64Ty_)
                    desV = builder_->CreateIntCast(desV, i64Ty_, true);
                auto *res = builder_->CreateAtomicCmpXchg(
                    p, expV, desV, llvm::MaybeAlign(8),
                    llvm::AtomicOrdering::SequentiallyConsistent,
                    llvm::AtomicOrdering::SequentiallyConsistent);
                return builder_->CreateExtractValue(res, 1, "cas.ok");
            }
            if (mc->name == "v4f32" || mc->name == "v4f64" || mc->name == "v4i32")
            {
                TypePtr elemIyal = ty->simdElementType();
                llvm::Type *vecLLVM = toLLVMType(ty);
                llvm::Type *elemLLVM = toLLVMType(elemIyal);
                if (mc->args.size() == 1)
                {
                    llvm::Value *v = genExpr(mc->args[0].get());
                    v = coerceValue(v, sema_.getExprType(mc->args[0].get()), elemLLVM, mc->args[0].get(), elemIyal);
                    return builder_->CreateVectorSplat(4, v, "simd.splat");
                }
                llvm::Value *vec = llvm::UndefValue::get(vecLLVM);
                for (unsigned i = 0; i < 4 && i < mc->args.size(); ++i)
                {
                    llvm::Value *ev = genExpr(mc->args[i].get());
                    ev = coerceValue(ev, sema_.getExprType(mc->args[i].get()), elemLLVM, mc->args[i].get(), elemIyal);
                    vec = builder_->CreateInsertElement(vec, ev, i);
                }
                return vec;
            }
            if ((mc->name == "simd_dot4" || mc->name == "simd_hadd") && !mc->args.empty())
            {
                TypePtr vTy = sema_.getExprType(mc->args[0].get());
                bool isFloatVec = (vTy->kind == TypeKind::V4F32 || vTy->kind == TypeKind::V4F64);
                llvm::Value *vec = genExpr(mc->args[0].get());
                if (mc->name == "simd_dot4" && mc->args.size() >= 2)
                {
                    llvm::Value *b = genExpr(mc->args[1].get());
                    vec = isFloatVec ? builder_->CreateFMul(vec, b) : builder_->CreateMul(vec, b);
                }
                llvm::Value *acc = builder_->CreateExtractElement(vec, uint64_t(0));
                for (uint64_t i = 1; i < 4; ++i)
                {
                    llvm::Value *lane = builder_->CreateExtractElement(vec, i);
                    acc = isFloatVec ? builder_->CreateFAdd(acc, lane) : builder_->CreateAdd(acc, lane);
                }
                return acc;
            }
            if ((mc->name == "asm" || mc->name == "asm_intel") && !mc->args.empty())
            {
                if (auto *tpl = dynamic_cast<const StringLitExpr *>(mc->args[0].get()))
                {
                    std::string constraints;
                    if (mc->args.size() >= 2)
                    {
                        if (auto *cs = dynamic_cast<const StringLitExpr *>(mc->args[1].get()))
                            constraints = cs->value;
                    }
                    std::vector<llvm::Value *> opVals;
                    std::vector<llvm::Type *> opTys;
                    llvm::Type *intPtrTy = module_->getDataLayout().getIntPtrType(*ctx_);
                    for (size_t i = 2; i < mc->args.size(); ++i)
                    {
                        llvm::Value *ov = genExpr(mc->args[i].get());
                        if (!ov)
                            return nullptr;
                        if (ov->getType()->isPointerTy())
                            ov = builder_->CreatePtrToInt(ov, intPtrTy, "asm.ptr");
                        opVals.push_back(ov);
                        opTys.push_back(ov->getType());
                    }
                    bool hasOutput = (constraints.find('=') != std::string::npos);
                    auto *asmFnTy = llvm::FunctionType::get(hasOutput ? i64Ty_ : voidTy_, opTys, false);
                    llvm::InlineAsm::AsmDialect dialect =
                        (mc->name == "asm_intel") ? llvm::InlineAsm::AD_Intel : llvm::InlineAsm::AD_ATT;
                    llvm::InlineAsm *ia = llvm::InlineAsm::get(asmFnTy, tpl->value, constraints, true, false, dialect);
                    llvm::Value *callRes = builder_->CreateCall(ia, opVals);
                    return hasOutput ? callRes : llvm::ConstantInt::get(i64Ty_, 0);
                }
            }
            if (mc->name == "syscall" && !mc->args.empty())
            {
                std::vector<llvm::Value *> sysArgs;
                std::vector<llvm::Type *> sysTys;
                for (const auto &a : mc->args)
                {
                    if (sysArgs.size() >= 7)
                        break;
                    llvm::Value *v = genExpr(a.get());
                    if (!v)
                        return llvm::ConstantInt::get(i64Ty_, -1);
                    TypePtr at = sema_.getExprType(a.get());
                    if (v->getType()->isPointerTy())
                        v = builder_->CreatePtrToInt(v, i64Ty_, "sys.ptr");
                    else if (v->getType() != i64Ty_)
                        v = builder_->CreateIntCast(v, i64Ty_,
                                                    at ? (!at->isUnsigned() && at->kind != TypeKind::BOOLIUM &&
                                                          at->kind != TypeKind::EZHUTHU)
                                                       : true);
                    sysArgs.push_back(v);
                    sysTys.push_back(i64Ty_);
                }
                llvm::Triple trip(module_->getTargetTriple());
                if (trip.isOSLinux() && trip.getArch() == llvm::Triple::x86_64)
                {
                    static const char *const kX64Regs[] = {"{rax}", "{rdi}", "{rsi}", "{rdx}", "{r10}", "{r8}", "{r9}"};
                    std::string cons = "={rax}";
                    for (size_t i = 0; i < sysArgs.size() && i < 7; ++i)
                    {
                        cons += ",";
                        cons += kX64Regs[i];
                    }
                    cons += ",~{rcx},~{r11},~{memory}";
                    auto *fnTy = llvm::FunctionType::get(i64Ty_, sysTys, false);
                    llvm::InlineAsm *ia = llvm::InlineAsm::get(fnTy, "syscall", cons, true);
                    return builder_->CreateCall(ia, sysArgs, "sys.ret");
                }
                if (trip.isOSLinux() && trip.getArch() == llvm::Triple::aarch64)
                {
                    static const char *const kArmRegs[] = {"{x8}", "{x0}", "{x1}", "{x2}", "{x3}", "{x4}", "{x5}"};
                    std::string cons = "={x0}";
                    for (size_t i = 0; i < sysArgs.size() && i < 7; ++i)
                    {
                        cons += ",";
                        cons += kArmRegs[i];
                    }
                    cons += ",~{memory}";
                    auto *fnTy = llvm::FunctionType::get(i64Ty_, sysTys, false);
                    llvm::InlineAsm *ia = llvm::InlineAsm::get(fnTy, "svc #0", cons, true);
                    return builder_->CreateCall(ia, sysArgs, "sys.ret");
                }
                return llvm::ConstantInt::get(i64Ty_, -1);
            }
            if (mc->name == "volatile_load" && !mc->args.empty())
            {
                llvm::Value *p = genExpr(mc->args[0].get());
                if (!p)
                    return nullptr;
                llvm::LoadInst *ld = builder_->CreateLoad(toLLVMType(ty), p, true, "vol.load");
                return ld;
            }
            if (mc->name == "volatile_store" && mc->args.size() >= 2)
            {
                llvm::Value *p = genExpr(mc->args[0].get());
                llvm::Value *v = genExpr(mc->args[1].get());
                TypePtr ptrTy = sema_.getExprType(mc->args[0].get());
                TypePtr elemTy = (ptrTy && ptrTy->elementType) ? ptrTy->elementType : nullptr;
                if (elemTy)
                    v = coerceValue(v, sema_.getExprType(mc->args[1].get()), toLLVMType(elemTy),
                                    mc->args[1].get(), elemTy);
                builder_->CreateStore(v, p, true);
                return nullptr;
            }
            if (mc->name == "memory_fence")
            {
                builder_->CreateFence(llvm::AtomicOrdering::SequentiallyConsistent);
                return nullptr;
            }
            if (mc->name == "cpu_pause")
            {
                llvm::Triple trip(module_->getTargetTriple());
                auto *voidFnTy = llvm::FunctionType::get(voidTy_, false);
                if (trip.isX86())
                {
                    llvm::InlineAsm *ia = llvm::InlineAsm::get(voidFnTy, "pause", "", true);
                    builder_->CreateCall(ia);
                }
                else if (trip.getArch() == llvm::Triple::aarch64)
                {
                    llvm::InlineAsm *ia = llvm::InlineAsm::get(voidFnTy, "yield", "", true);
                    builder_->CreateCall(ia);
                }
                return nullptr;
            }
            if (mc->name == "ptr_add" && mc->args.size() >= 2)
            {
                llvm::Value *p = genExpr(mc->args[0].get());
                llvm::Value *off = genExpr(mc->args[1].get());
                TypePtr offTy = sema_.getExprType(mc->args[1].get());
                if (off->getType() != i64Ty_)
                    off = builder_->CreateIntCast(off, i64Ty_, offTy ? !offTy->isUnsigned() : true);
                llvm::Type *elemLLVM = (ty && ty->elementType && ty->elementType->kind != TypeKind::INMAI)
                                           ? toLLVMType(ty->elementType)
                                           : i8Ty_;
                return builder_->CreateGEP(elemLLVM, p, off, "ptr.add");
            }
            if (mc->name == "ptr_diff" && mc->args.size() >= 2)
            {
                llvm::Value *a = genExpr(mc->args[0].get());
                llvm::Value *b = genExpr(mc->args[1].get());
                TypePtr aTy = sema_.getExprType(mc->args[0].get());
                llvm::Type *elemLLVM = (aTy && aTy->elementType && aTy->elementType->kind != TypeKind::INMAI)
                                           ? toLLVMType(aTy->elementType)
                                           : i8Ty_;
                return builder_->CreatePtrDiff(elemLLVM, a, b, "ptr.diff");
            }
            if (mc->name == "target_os")
            {
                llvm::Triple trip(module_->getTargetTriple());
                std::string osName = trip.isOSWindows()  ? "windows"
                                     : trip.isOSLinux()  ? "linux"
                                     : trip.isOSDarwin() ? "macos"
                                     : trip.isOSFreeBSD() ? "freebsd"
                                                          : trip.getOSName().str();
                if (osName.empty()) osName = "unknown";
                return packSorgal(builder_->CreateGlobalString(osName, "tgt.os"),
                                  llvm::ConstantInt::get(i64Ty_, osName.size()));
            }
            if (mc->name == "target_arch")
            {
                llvm::Triple trip(module_->getTargetTriple());
                std::string arch = trip.getArchName().str();
                if (arch.empty()) arch = "unknown";
                return packSorgal(builder_->CreateGlobalString(arch, "tgt.arch"),
                                  llvm::ConstantInt::get(i64Ty_, arch.size()));
            }
            if (mc->name == "type_name")
            {
                TypePtr tgt = sema_.getTryReturnType(expr);
                std::string tname = tgt ? tgt->toString() : "unknown";
                return packSorgal(builder_->CreateGlobalString(tname, "refl.tname"),
                                  llvm::ConstantInt::get(i64Ty_, tname.size()));
            }
            if (mc->name == "field_count")
            {
                TypePtr tgt = sema_.getTryReturnType(expr);
                size_t cnt = tgt ? tgt->fields.size() : 0;
                return llvm::ConstantInt::get(i64Ty_, cnt);
            }
            if (mc->name == "format" && !mc->args.empty())
            {
                std::vector<std::pair<llvm::Value *, llvm::Value *>> parts;
                if (mc->args.size() == 1)
                {
                    parts.push_back(formatExprToSorgalParts(mc->args[0].get()));
                }
                else
                {
                    auto *fmtLit = dynamic_cast<const StringLitExpr *>(mc->args[0].get());
                    auto segs = fmtLit ? SemanticAnalyzer::parsePrintFormatSegments(fmtLit->value)
                                       : std::vector<std::string>{""};
                    for (size_t i = 0; i < segs.size(); ++i)
                    {
                        if (!segs[i].empty())
                        {
                            parts.push_back({builder_->CreateGlobalString(segs[i], "fmt.lit"),
                                             llvm::ConstantInt::get(i64Ty_, segs[i].size())});
                        }
                        if (i + 1 < mc->args.size())
                        {
                            parts.push_back(formatExprToSorgalParts(mc->args[i + 1].get()));
                        }
                    }
                }
                if (parts.empty())
                {
                    return packSorgal(builder_->CreateGlobalString("", "fmt.empty"),
                                      llvm::ConstantInt::get(i64Ty_, 0));
                }
                auto [bufPtr, bufLen] = buildSorgalPartsRaw(parts);
                return packSorgal(bufPtr, bufLen);
            }
        }
        if (auto *be = dynamic_cast<const BlockExpr *>(expr))
        {
            return genBlockValue(be->block.get(), ty, true);
        }
        if (auto *ie = dynamic_cast<const IfExpr *>(expr))
        {
            return genIfValue(ie->ifStmt.get(), ty);
        }
        if (auto *me = dynamic_cast<const MatchExpr *>(expr))
        {
            return genMatchValue(me->matchStmt.get(), ty);
        }
        if (auto *te = dynamic_cast<const TryExpr *>(expr))
        {
            TypePtr innerTy = sema_.getExprType(te->expr.get());
            TypePtr retEnumTy = sema_.getTryReturnType(expr);
            llvm::Function *fn = builder_->GetInsertBlock()->getParent();
            llvm::Value *innerVal = genExpr(te->expr.get());
            llvm::Type *innerLLVM = toLLVMType(innerTy);
            llvm::AllocaInst *innerAlloca = createEntryAlloca(fn, innerLLVM, "try.tmp");
            builder_->CreateStore(innerVal, innerAlloca);

            llvm::Value *tag = builder_->CreateExtractValue(innerVal, 0, "try.tag");
            std::string okName = innerTy->enumPayloads.count("Ok")        ? "Ok"
                                 : innerTy->enumPayloads.count("Ulladhu") ? "Ulladhu"
                                                                          : "";
            if (okName.empty() || !innerTy->enumVariants.count(okName))
                return nullptr;
            int64_t okTag = innerTy->enumVariants.at(okName);

            llvm::BasicBlock *okBB = llvm::BasicBlock::Create(*ctx_, "try.ok", fn);
            llvm::BasicBlock *errBB = llvm::BasicBlock::Create(*ctx_, "try.err", fn);
            builder_->CreateCondBr(
                builder_->CreateICmpEQ(tag, llvm::ConstantInt::get(i64Ty_, okTag)), okBB, errBB);

            // Error path: propagate error variant to enclosing function return
            builder_->SetInsertPoint(errBB);
            if (retEnumTy)
            {
                llvm::Type *retLLVM = toLLVMType(retEnumTy);
                llvm::AllocaInst *retAlloca = createEntryAlloca(fn, retLLVM, "try.ret");
                builder_->CreateStore(llvm::Constant::getNullValue(retLLVM), retAlloca);
                std::string retErrName = retEnumTy->enumVariants.count("Err") ? "Err"
                                         : (retEnumTy->enumVariants.count("Illai") ? "Illai" : "");
                if (!retErrName.empty())
                {
                    int64_t errTag = retEnumTy->enumVariants.at(retErrName);
                    builder_->CreateStore(llvm::ConstantInt::get(i64Ty_, errTag),
                                          builder_->CreateStructGEP(retLLVM, retAlloca, 0));
                }
                std::string inErrName = innerTy->enumPayloads.count("Err") ? "Err"
                                        : (innerTy->enumPayloads.count("Illai") ? "Illai" : "");
                if (!inErrName.empty() && !retErrName.empty() && retEnumTy->enumPayloads.count(retErrName))
                {
                    llvm::Type *errPayTy = toLLVMType(innerTy->enumPayloads.at(inErrName));
                    llvm::Value *errPayload = builder_->CreateLoad(
                        errPayTy, builder_->CreateStructGEP(innerLLVM, innerAlloca, 1));
                    builder_->CreateStore(errPayload, builder_->CreateStructGEP(retLLVM, retAlloca, 1));
                }
                llvm::Value *retVal = builder_->CreateLoad(retLLVM, retAlloca);
                emitAllDefers(nullptr, true);
                if (!builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateRet(retVal);
            }
            else
            {
                emitAllDefers(nullptr, true);
                if (!builder_->GetInsertBlock()->hasTerminator())
                    builder_->CreateRet(llvm::Constant::getNullValue(fn->getReturnType()));
            }

            // Success path: unwrap Ok/Ulladhu payload
            builder_->SetInsertPoint(okBB);
            llvm::Type *okPayTy = toLLVMType(innerTy->enumPayloads.at(okName));
            return builder_->CreateLoad(okPayTy, builder_->CreateStructGEP(innerLLVM, innerAlloca, 1), "try.val");
        }
        if (auto *tern = dynamic_cast<const TernaryExpr *>(expr))
        {
            llvm::Function *fn = builder_->GetInsertBlock()->getParent();
            llvm::Value *condVal = genExpr(tern->cond.get());

            llvm::BasicBlock *thenBB = llvm::BasicBlock::Create(*ctx_, "tern.then", fn);
            llvm::BasicBlock *elseBB = llvm::BasicBlock::Create(*ctx_, "tern.else", fn);
            llvm::BasicBlock *mergeBB = llvm::BasicBlock::Create(*ctx_, "tern.merge", fn);
            builder_->CreateCondBr(condVal, thenBB, elseBB);

            llvm::Type *resLLVM = toLLVMType(ty);
            bool isVoid = resLLVM->isVoidTy();

            auto emitBranch = [&](const Expr *branchExpr, llvm::BasicBlock *bb,
                                  llvm::BasicBlock *&endBBOut) -> llvm::Value *
            {
                builder_->SetInsertPoint(bb);
                llvm::Value *v = genExpr(branchExpr);
                if (!isVoid && v)
                {
                    v = coerceValue(v, sema_.getExprType(branchExpr), resLLVM, branchExpr, ty);
                }
                endBBOut = builder_->GetInsertBlock();
                if (!endBBOut->hasTerminator())
                {
                    builder_->CreateBr(mergeBB);
                    return v;
                }
                endBBOut = nullptr;
                return nullptr;
            };

            llvm::BasicBlock *thenEndBB = nullptr;
            llvm::Value *thenVal = emitBranch(tern->thenExpr.get(), thenBB, thenEndBB);
            llvm::BasicBlock *elseEndBB = nullptr;
            llvm::Value *elseVal = emitBranch(tern->elseExpr.get(), elseBB, elseEndBB);

            builder_->SetInsertPoint(mergeBB);
            if (!thenEndBB && !elseEndBB)
            {
                builder_->CreateUnreachable();
                return nullptr;
            }
            if (isVoid)
                return nullptr;

            if (thenEndBB && elseEndBB)
            {
                llvm::PHINode *phi = builder_->CreatePHI(resLLVM, 2, "tern.res");
                phi->addIncoming(thenVal ? thenVal : llvm::Constant::getNullValue(resLLVM), thenEndBB);
                phi->addIncoming(elseVal ? elseVal : llvm::Constant::getNullValue(resLLVM), elseEndBB);
                return phi;
            }
            return thenEndBB ? thenVal : elseVal;
        }
        if (auto *lam = dynamic_cast<const LambdaExpr *>(expr))
        {
            return genLambda(lam, false);
        }

        return nullptr;
    }

    llvm::Value *CodeGen::genLambda(const LambdaExpr *lam, bool rawCFunction)
    {
        TypePtr ty = sema_.getExprType(lam);
        const auto &captures = sema_.getLambdaCaptures(lam);
        llvm::StructType *envStructTy = nullptr;
        llvm::Value *envPtr = llvm::ConstantPointerNull::get(ptrTy_);
        std::vector<llvm::Type *> capLLVMTys;
        if (!rawCFunction && !captures.empty())
        {
            for (const auto &c : captures)
            {
                capLLVMTys.push_back(toLLVMType(c.type));
            }
            envStructTy = llvm::StructType::get(*ctx_, capLLVMTys);
            uint64_t envBytes = module_->getDataLayout().getTypeAllocSize(envStructTy);
            if (envBytes == 0)
                envBytes = 1;
            envPtr = builder_->CreateCall(getMallocFn(), {llvm::ConstantInt::get(i64Ty_, envBytes)}, "closure.env");
            for (size_t i = 0; i < captures.size(); ++i)
            {
                VarSlot *slot = lookupVar(captures[i].name);
                if (slot)
                {
                    llvm::Value *cv = builder_->CreateLoad(slot->llvmType, slot->ptr, captures[i].name);
                    llvm::Value *dst = builder_->CreateStructGEP(envStructTy, envPtr, static_cast<unsigned>(i));
                    builder_->CreateStore(cv, dst);
                }
            }
        }

        llvm::BasicBlock *savedBB = builder_->GetInsertBlock();
        llvm::DIScope *prevDIScope = currentDIScope_;
        llvm::DebugLoc savedDebugLoc = builder_->getCurrentDebugLocation();
        TypePtr prevRetTy = currentReturnType_;
        TypePtr inferredRetIyal = (ty && ty->returnType)
                                      ? ty->returnType
                                      : (lam->returnType ? sema_.lookupTypeNode(lam->returnType.get()) : types::inmai());
        currentReturnType_ = inferredRetIyal;
        auto savedVars = std::move(namedValues_);
        auto savedDefers = std::move(deferScopes_);
        auto savedLoops = std::move(loopStack_);
        namedValues_.clear();
        deferScopes_.clear();
        loopStack_.clear();

        std::string lamName = (rawCFunction ? "__iyal_ccb_" : "__iyal_lambda_") + std::to_string(lambdaCounter_++);
        std::vector<llvm::Type *> pTys;
        if (!rawCFunction)
            pTys.push_back(ptrTy_);
        for (size_t i = 0; i < lam->params.size(); ++i)
        {
            TypePtr pIyal = (ty && i < ty->paramTypes.size() && ty->paramTypes[i])
                                ? ty->paramTypes[i]
                                : sema_.lookupTypeNode(lam->params[i].second.get());
            pTys.push_back(toLLVMType(pIyal));
        }
        llvm::Type *retTy = (inferredRetIyal && inferredRetIyal->kind != TypeKind::INMAI)
                                ? toLLVMType(inferredRetIyal)
                                : voidTy_;
        auto *fnTy = llvm::FunctionType::get(retTy, pTys, false);
        auto *lamFn = llvm::Function::Create(fnTy, llvm::Function::InternalLinkage, lamName, module_.get());

        if (diBuilder_)
        {
            currentDIScope_ = attachDebugFunction(lamFn, lamName, lam->loc.line);
            setDebugLocation(lam->loc);
        }
        else
        {
            currentDIScope_ = nullptr;
            builder_->SetCurrentDebugLocation(llvm::DebugLoc());
        }

        auto *entry = llvm::BasicBlock::Create(*ctx_, "entry", lamFn);
        builder_->SetInsertPoint(entry);
        pushScope();
        auto argIt = lamFn->arg_begin();
        if (!rawCFunction)
        {
            argIt->setName("__env");
            llvm::Value *envArg = &*argIt;
            ++argIt;
            if (!captures.empty())
            {
                for (size_t i = 0; i < captures.size(); ++i)
                {
                    llvm::Value *capPtr = builder_->CreateStructGEP(
                        envStructTy, envArg, static_cast<unsigned>(i), captures[i].name + ".cap");
                    (*namedValues_.rbegin())[captures[i].name] = VarSlot{capPtr, capLLVMTys[i], captures[i].type};
                }
            }
        }

        for (size_t i = 0; i < lam->params.size(); ++i, ++argIt)
        {
            argIt->setName(lam->params[i].first);
            llvm::AllocaInst *alloca = createEntryAlloca(lamFn, argIt->getType(), lam->params[i].first);
            builder_->CreateStore(&*argIt, alloca);
            (*namedValues_.rbegin())[lam->params[i].first] =
                VarSlot{alloca, argIt->getType(), ty && i < ty->paramTypes.size() ? ty->paramTypes[i] : types::en64()};
        }
        llvm::Value *lamTailVal = genBlockValue(lam->body.get(), ty ? ty->returnType : nullptr, false);
        if (!builder_->GetInsertBlock()->hasTerminator())
        {
            emitAllDefers();
            if (!builder_->GetInsertBlock()->hasTerminator())
            {
                if (retTy->isVoidTy())
                    builder_->CreateRetVoid();
                else if (lamTailVal && lam->body && lam->body->tailExpr)
                    builder_->CreateRet(lamTailVal);
                else
                    builder_->CreateRet(llvm::Constant::getNullValue(retTy));
            }
        }
        popScope(false);

        namedValues_ = std::move(savedVars);
        deferScopes_ = std::move(savedDefers);
        loopStack_ = std::move(savedLoops);
        currentReturnType_ = prevRetTy;
        currentDIScope_ = prevDIScope;
        builder_->SetInsertPoint(savedBB);
        builder_->SetCurrentDebugLocation(savedDebugLoc);
        return rawCFunction ? static_cast<llvm::Value *>(lamFn) : packClosure(lamFn, envPtr);
    }

    std::string CodeGen::emitIRString() const
    {
        std::string out;
        llvm::raw_string_ostream os(out);
        module_->print(os, nullptr);
        return os.str();
    }

    bool CodeGen::emitIRFile(const std::string &path, std::string &errOut) const
    {
        std::error_code ec;
        llvm::raw_fd_ostream os(path, ec, llvm::sys::fs::OF_Text);
        if (ec)
        {
            errOut = ec.message();
            return false;
        }
        module_->print(os, nullptr);
        return true;
    }

    bool CodeGen::emitObjectFile(const std::string &path, std::string &errOut) const
    {
        if (!targetMachine_)
        {
            errOut = "TargetMachine not initialized";
            return false;
        }

        std::error_code ec;
        llvm::raw_fd_ostream dest(path, ec, llvm::sys::fs::OF_None);
        if (ec)
        {
            errOut = "Could not open object output file: " + ec.message();
            return false;
        }

        llvm::legacy::PassManager pass;
        if (targetMachine_->addPassesToEmitFile(pass, dest, nullptr, llvm::CodeGenFileType::ObjectFile))
        {
            errOut = "TargetMachine cannot emit object file";
            return false;
        }
        pass.run(*module_);
        dest.flush();
        return true;
    }

    int CodeGen::runJIT(const std::vector<std::string> &args, std::string &errOut,
                        const std::vector<std::string> &extraLibs)
    {
        if (!module_ || !ctx_)
        {
            errOut = "No module available for JIT execution";
            return 1;
        }
        auto jitOrErr = llvm::orc::LLJITBuilder().create();
        if (!jitOrErr)
        {
            errOut = llvm::toString(jitOrErr.takeError());
            return 1;
        }
        auto jit = std::move(*jitOrErr);
        auto &jd = jit->getMainJITDylib();

        auto procGen = llvm::orc::DynamicLibrarySearchGenerator::GetForCurrentProcess(
            jit->getDataLayout().getGlobalPrefix());
        if (procGen)
        {
            jd.addGenerator(std::move(*procGen));
        }
        else
        {
            llvm::consumeError(procGen.takeError());
        }

        for (const auto &lib : extraLibs)
        {
            if (lib.empty())
                continue;
            std::vector<std::string> candidates{lib};
#ifdef _WIN32
            candidates.push_back(lib + ".dll");
            candidates.push_back("lib" + lib + ".dll");
#elif defined(__APPLE__)
            candidates.push_back("lib" + lib + ".dylib");
#else
            candidates.push_back("lib" + lib + ".so");
            candidates.push_back("lib" + lib + ".so.0");
#endif
            for (const auto &cand : candidates)
            {
                auto libGen = llvm::orc::DynamicLibrarySearchGenerator::Load(
                    cand.c_str(), jit->getDataLayout().getGlobalPrefix());
                if (libGen)
                {
                    jd.addGenerator(std::move(*libGen));
                    break;
                }
                llvm::consumeError(libGen.takeError());
            }
        }

        llvm::orc::SymbolMap rtSyms;
        auto bindSym = [&](const char *name, auto *fnPtr)
        {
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
        bindSym("fopen", &std::fopen);
        bindSym("fread", &std::fread);
        bindSym("fwrite", &std::fwrite);
        bindSym("fclose", &std::fclose);
        bindSym("remove", static_cast<int (*)(const char *)>(&std::remove));
#ifdef _WIN32
        bindSym("open", +[](const char *p, int f, int m) -> int { return _open(p, f, m); });
        bindSym("read", +[](int fd, void *b, unsigned int n) -> int { return _read(fd, b, n); });
        bindSym("write", +[](int fd, const void *b, unsigned int n) -> int { return _write(fd, b, n); });
        bindSym("close", &_close);
        bindSym("lseek", &_lseek);
        bindSym("getpid", &_getpid);
#else
        bindSym("open", +[](const char *p, int f, int m) -> int { return ::open(p, f, m); });
        bindSym("read", &::read);
        bindSym("write", &::write);
        bindSym("close", &::close);
        bindSym("lseek", +[](int fd, int off, int w) -> int { return static_cast<int>(::lseek(fd, off, w)); });
        bindSym("getpid", &::getpid);
#endif
        bindSym("system", &std::system);
        bindSym("getenv", &std::getenv);
        bindSym("qsort", &std::qsort);
        bindSym("iyal_net_init", &iyal_net_init);
        bindSym("iyal_net_close", &iyal_net_close);
        bindSym("iyal_net_bind_ipv4", &iyal_net_bind_ipv4);
        bindSym("iyal_net_connect_ipv4", &iyal_net_connect_ipv4);
        bindSym("iyal_net_accept", &iyal_net_accept);
        bindSym("iyal_net_resolve_ipv4", &iyal_net_resolve_ipv4);
        bindSym("iyal_net_set_nonblocking", &iyal_net_set_nonblocking);
        bindSym("iyal_net_set_nodelay", &iyal_net_set_nodelay);
        bindSym("iyal_net_set_reuseaddr", &iyal_net_set_reuseaddr);
        bindSym("iyal_net_set_timeout_ms", &iyal_net_set_timeout_ms);
        bindSym("iyal_net_getsock_port", &iyal_net_getsock_port);
        bindSym("iyal_net_sendto_ipv4", &iyal_net_sendto_ipv4);
        bindSym("iyal_net_recvfrom_ipv4", &iyal_net_recvfrom_ipv4);
        bindSym("iyal_net_poll_read", &iyal_net_poll_read);
        bindSym("iyal_net_poll_multi", &iyal_net_poll_multi);
        bindSym("iyal_thread_spawn_raw", &iyal_thread_spawn_raw);
        bindSym("iyal_thread_join", &iyal_thread_join);
        bindSym("iyal_sleep_ms", &iyal_sleep_ms);
        bindSym("iyal_time_now_ns", &iyal_time_now_ns);
        bindSym("iyal_time_unix_ms", &iyal_time_unix_ms);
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
        bindSym("iyal_fs_list_dir", &iyal_fs_list_dir);
        bindSym("iyal_env_set", &iyal_env_set);
        bindSym("iyal_os_cwd", &iyal_os_cwd);
        bindSym("iyal_exec_capture", &iyal_exec_capture);
        bindSym("iyal_mmap_anon", &iyal_mmap_anon);
        bindSym("iyal_munmap_anon", &iyal_munmap_anon);

        if (auto err = jd.define(llvm::orc::absoluteSymbols(std::move(rtSyms))))
        {
            errOut = llvm::toString(std::move(err));
            return 1;
        }

        llvm::orc::ThreadSafeModule tsm(std::move(module_), std::move(ctx_));
        if (auto err = jit->addIRModule(std::move(tsm)))
        {
            errOut = llvm::toString(std::move(err));
            return 1;
        }

        auto symOrErr = jit->lookup("main");
        if (!symOrErr)
        {
            errOut = llvm::toString(symOrErr.takeError());
            return 1;
        }

        std::vector<std::string> argCopy = args;
        if (argCopy.empty())
            argCopy.push_back("iyalc");
        std::vector<char *> argvPtrs;
        argvPtrs.reserve(argCopy.size() + 1);
        for (auto &s : argCopy)
            argvPtrs.push_back(s.data());
        argvPtrs.push_back(nullptr);

        auto mainPtr = symOrErr->toPtr<int (*)(int, char **)>();
        return mainPtr(static_cast<int>(argCopy.size()), argvPtrs.data());
    }

    void CodeGen::optimize(OptLevel level, bool enableIyalPasses)
    {
        if (level == OptLevel::O0 && !enableIyalPasses && !sanitizeAsan_)
        {
            return;
        }

        llvm::LoopAnalysisManager LAM;
        llvm::FunctionAnalysisManager FAM;
        llvm::CGSCCAnalysisManager CGAM;
        llvm::ModuleAnalysisManager MAM;

        llvm::PipelineTuningOptions pto;
        if (level >= OptLevel::O2)
        {
            pto.LoopVectorization = true;
            pto.SLPVectorization = true;
            pto.LoopUnrolling = true;
            pto.MergeFunctions = true;
        }

        llvm::PassBuilder PB(targetMachine_.get(), pto);
        PB.registerModuleAnalyses(MAM);
        PB.registerCGSCCAnalyses(CGAM);
        PB.registerFunctionAnalyses(FAM);
        PB.registerLoopAnalyses(LAM);
        PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

        llvm::ModulePassManager MPM;
        if (enableIyalPasses)
        {
            MPM.addPass(IyalPerformanceHintPass());
            MPM.addPass(llvm::createModuleToFunctionPassAdaptor(IyalEmptySeiEliminationPass()));
        }

        if (level == OptLevel::O0)
        {
            MPM.addPass(llvm::AlwaysInlinerPass());
        }
        else
        {
            llvm::OptimizationLevel llvmLvl = llvm::OptimizationLevel::O1;
            switch (level)
            {
            case OptLevel::O0:
                llvmLvl = llvm::OptimizationLevel::O0;
                break;
            case OptLevel::O1:
                llvmLvl = llvm::OptimizationLevel::O1;
                break;
            case OptLevel::O2:
                llvmLvl = llvm::OptimizationLevel::O2;
                break;
            case OptLevel::O3:
                llvmLvl = llvm::OptimizationLevel::O3;
                break;
            }
            MPM.addPass(PB.buildPerModuleDefaultPipeline(llvmLvl));
        }

        if (sanitizeAsan_)
        {
            MPM.addPass(llvm::AddressSanitizerPass(llvm::AddressSanitizerOptions{}));
        }

        MPM.run(*module_, MAM);
    }

    std::string CodeGen::generateCHeader(const Program &program) const
    {
        auto typeNodeToCType = [&](const TypeNode *n, auto &self) -> std::string
        {
            if (!n)
                return "void";
            if (auto *p = dynamic_cast<const PrimitiveTypeNode *>(n))
            {
                switch (p->kind)
                {
                case TokenKind::KW_EN64:
                case TokenKind::KW_ALAVU:
                    return "int64_t";
                case TokenKind::KW_EN32:
                    return "int32_t";
                case TokenKind::KW_EN16:
                    return "int16_t";
                case TokenKind::KW_EN8:
                    return "int8_t";
                case TokenKind::KW_UEN64:
                case TokenKind::KW_UALAVU:
                    return "uint64_t";
                case TokenKind::KW_UEN32:
                    return "uint32_t";
                case TokenKind::KW_UEN16:
                    return "uint16_t";
                case TokenKind::KW_UEN8:
                    return "uint8_t";
                case TokenKind::KW_THASAM64:
                    return "double";
                case TokenKind::KW_THASAM32:
                    return "float";
                case TokenKind::KW_EZHUTHU:
                    return "char";
                case TokenKind::KW_BOOLIUM:
                    return "bool";
                case TokenKind::KW_SORGAL:
                    return "iyal_sorgal_t";
                case TokenKind::KW_INMAI:
                    return "void";
                default:
                    return "int64_t";
                }
            }
            if (auto *nm = dynamic_cast<const NamedTypeNode *>(n))
                return nm->name;
            if (auto *ptr = dynamic_cast<const PointerTypeNode *>(n))
            {
                return self(ptr->pointee.get(), self) + "*";
            }
            return "void*";
        };

        bool hasExplicitExports = false;
        for (const auto &d : program.declarations)
        {
            if (auto *fn = dynamic_cast<const FuncDecl *>(d.get()))
            {
                if (fn->isExportC)
                {
                    hasExplicitExports = true;
                    break;
                }
            }
        }

        std::ostringstream out;
        out << "#pragma once\n"
            << "#include <stdbool.h>\n"
            << "#include <stdint.h>\n\n"
            << "#ifdef __cplusplus\n"
            << "extern \"C\" {\n"
            << "#endif\n\n"
            << "typedef struct {\n"
            << "    const char* data;\n"
            << "    int64_t alavu;\n"
            << "} iyal_sorgal_t;\n\n";

        for (const auto &d : program.declarations)
        {
            if (auto *st = dynamic_cast<const StructDecl *>(d.get()))
            {
                if (!st->isPublic || !st->typeParams.empty())
                    continue;
                out << "typedef struct";
                if (st->isPacked)
                    out << " __attribute__((packed))";
                if (st->alignment > 0)
                    out << " __attribute__((aligned(" << st->alignment << ")))";
                out << " {\n";
                for (const auto &f : st->fields)
                {
                    if (auto *arr = dynamic_cast<const ArrayTypeNode *>(f.type.get()))
                    {
                        out << "    " << typeNodeToCType(arr->elementType.get(), typeNodeToCType) << " " << f.name
                            << "[" << arr->size << "];\n";
                    }
                    else
                    {
                        out << "    " << typeNodeToCType(f.type.get(), typeNodeToCType) << " " << f.name << ";\n";
                    }
                }
                out << "} " << st->name << ";\n\n";
            }
        }

        for (const auto &d : program.declarations)
        {
            if (auto *fn = dynamic_cast<const FuncDecl *>(d.get()))
            {
                if (!fn->typeParams.empty() || fn->name == "thodakkam")
                    continue;
                if (hasExplicitExports ? !fn->isExportC : !fn->isPublic)
                    continue;
                out << typeNodeToCType(fn->returnType.get(), typeNodeToCType) << " " << fn->name << "(";
                if (fn->params.empty())
                {
                    out << "void";
                }
                else
                {
                    for (size_t i = 0; i < fn->params.size(); ++i)
                    {
                        if (i > 0)
                            out << ", ";
                        out << typeNodeToCType(fn->params[i].type.get(), typeNodeToCType) << " " << fn->params[i].name;
                    }
                }
                out << ");\n";
            }
        }

        out << "\n#ifdef __cplusplus\n"
            << "}\n"
            << "#endif\n";
        return out.str();
    }

    bool CodeGen::emitCHeaderFile(const Program &program, const std::string &path, std::string &errOut) const
    {
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs)
        {
            errOut = "Could not open C header output file '" + path + "'";
            return false;
        }
        ofs << generateCHeader(program);
        return static_cast<bool>(ofs);
    }

} // namespace iyal
