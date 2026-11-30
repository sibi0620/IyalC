#pragma once

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/PassManager.h>

namespace iyal {

/// Iyal-specific LLVM Function Pass:
/// Eliminates empty `varai.sei` post-loop blocks (when the `sei { }` block is empty,
/// redirecting `varai.cond`'s false edge directly to `varai.after`).
class IyalEmptySeiEliminationPass : public llvm::PassInfoMixin<IyalEmptySeiEliminationPass> {
public:
    llvm::PreservedAnalyses run(llvm::Function& F, llvm::FunctionAnalysisManager& /*FAM*/) {
        bool changed = false;
        std::vector<llvm::BasicBlock*> toErase;

        for (llvm::BasicBlock& BB : F) {
            if (!BB.getName().starts_with("varai.sei")) continue;
            // Empty sei block has only a single unconditional branch
            if (BB.size() == 1) {
                if (auto* br = llvm::dyn_cast<llvm::BranchInst>(BB.getTerminator())) {
                    if (br->isUnconditional()) {
                        llvm::BasicBlock* target = br->getSuccessor(0);
                        BB.replaceAllUsesWith(target);
                        toErase.push_back(&BB);
                        changed = true;
                    }
                }
            }
        }

        for (llvm::BasicBlock* BB : toErase) {
            BB->eraseFromParent();
        }

        return changed ? llvm::PreservedAnalyses::none() : llvm::PreservedAnalyses::all();
    }
};

} // namespace iyal
