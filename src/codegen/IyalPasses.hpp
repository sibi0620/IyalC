#pragma once

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/PassManager.h>
#include <llvm/Transforms/Utils/BasicBlockUtils.h>

namespace iyal {

/// Iyal-specific LLVM Function Pass:
/// Cleans up trivial empty `varai.sei` forwarding blocks and eliminates unreachable CFG blocks.
class IyalEmptySeiEliminationPass : public llvm::PassInfoMixin<IyalEmptySeiEliminationPass> {
public:
    llvm::PreservedAnalyses run(llvm::Function& F, llvm::FunctionAnalysisManager& /*FAM*/) {
        bool changed = false;
        std::vector<llvm::BasicBlock*> toErase;

        for (llvm::BasicBlock& BB : F) {
            if (!BB.getName().starts_with("varai.sei")) continue;
            if (BB.size() == 1 && BB.hasTerminator()) {
                if (auto* br = llvm::dyn_cast<llvm::UncondBrInst>(BB.getTerminator())) {
                    llvm::BasicBlock* target = br->getSuccessor(0);
                    BB.replaceAllUsesWith(target);
                    toErase.push_back(&BB);
                    changed = true;
                }
            }
        }

        for (llvm::BasicBlock* BB : toErase) {
            BB->eraseFromParent();
        }

        if (!F.isDeclaration() && llvm::EliminateUnreachableBlocks(F)) {
            changed = true;
        }

        return changed ? llvm::PreservedAnalyses::none() : llvm::PreservedAnalyses::all();
    }
};

/// Iyal-specific LLVM Module Pass:
/// Marks Iyal-defined functions `nounwind` and adds `inlinehint` to small helpers
/// so LLVM's default pipeline inlines stdlib/OOP wrappers aggressively.
class IyalPerformanceHintPass : public llvm::PassInfoMixin<IyalPerformanceHintPass> {
public:
    llvm::PreservedAnalyses run(llvm::Module& M, llvm::ModuleAnalysisManager& /*MAM*/) {
        bool changed = false;
        for (llvm::Function& F : M) {
            if (F.isDeclaration()) continue;
            if (!F.doesNotThrow()) {
                F.setDoesNotThrow();
                changed = true;
            }
            if (F.getName() != "main" && F.getName() != "__iyal_thodakkam" &&
                !F.hasFnAttribute(llvm::Attribute::NoInline) &&
                !F.hasFnAttribute(llvm::Attribute::Naked) &&
                F.getInstructionCount() <= 32) {
                if (!F.hasFnAttribute(llvm::Attribute::InlineHint)) {
                    F.addFnAttr(llvm::Attribute::InlineHint);
                    changed = true;
                }
            }
        }
        return changed ? llvm::PreservedAnalyses::none() : llvm::PreservedAnalyses::all();
    }
};

} // namespace iyal
