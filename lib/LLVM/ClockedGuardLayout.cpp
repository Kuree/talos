//===- ClockedGuardLayout.cpp - Event-guard arms of clocked kernels
//--------===//

#include "talos/LLVM/ClockedGuardLayout.h"
#include "talos/LLVM/ClockedKernelOutlining.h"
#include "talos/LLVM/FunctionRoles.h"
#include "talos/LLVM/WideIntegerVectorization.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/MDBuilder.h"
#include "llvm/IR/Module.h"
#include "llvm/Passes/PassBuilder.h"

#include <algorithm>

using namespace llvm;

namespace talos {

bool ClockedGuardLayoutPass::runOnFunction(Function &function) {
  if (function.isDeclaration() ||
      !function.hasFnAttribute(kClockedKernelFnAttr))
    return false;
  DominatorTree dominance(function);
  PostDominatorTree postDominance(function);
  LoopInfo loops(dominance);
  MDBuilder metadata(function.getContext());
  auto *entry = dyn_cast<BranchInst>(function.getEntryBlock().getTerminator());
  Value *sample =
      entry && entry->isConditional() ? entry->getCondition() : nullptr;
  SmallVector<BranchInst *> diamonds;
  unsigned trueBypasses = 0, falseBypasses = 0;
  bool changed = false;
  for (BasicBlock &block : function) {
    auto *branch = dyn_cast<BranchInst>(block.getTerminator());
    if (!branch || !branch->isConditional() ||
        branch->getMetadata(LLVMContext::MD_prof))
      continue;
    BasicBlock *first = branch->getSuccessor(0);
    BasicBlock *second = branch->getSuccessor(1);
    // A loop's back edge is taken on every iteration but the last.
    if (first == second || dominance.dominates(first, &block) ||
        dominance.dominates(second, &block))
      continue;
    // The join is where both paths meet again. When it only returns, the
    // other successor is the rest of the function, not an arm.
    DomTreeNode *node = postDominance.getNode(&block);
    BasicBlock *join =
        node && node->getIDom() ? node->getIDom()->getBlock() : nullptr;
    if (!join || succ_empty(join))
      continue;
    // A join outside the branch's loop makes the branch the loop's exit test:
    // the other successor continues the loop, which is not an arm.
    if (Loop *loop = loops.getLoopFor(&block); loop && !loop->contains(join))
      continue;
    // The same sample often guards many independent register updates. A
    // diamond has no bypass of its own, but the other tests of the sample
    // provide an estimate of which successor should fall through.
    bool sameSample = sample == branch->getCondition() &&
                      !isa<Constant>(sample) && !loops.getLoopFor(&block);
    if (join != first && join != second) {
      if (sameSample)
        diamonds.push_back(branch);
      continue;
    }
    bool trueBypassesArm = join == first;
    branch->setMetadata(LLVMContext::MD_prof, metadata.createBranchWeights(
                                                  trueBypassesArm ? 1000 : 1,
                                                  trueBypassesArm ? 1 : 1000));
    if (sameSample) {
      trueBypasses += trueBypassesArm;
      falseBypasses += !trueBypassesArm;
    }
    changed = true;
  }
  // Require several bypasses with a clear majority before assigning a weight
  // to a two-sided branch. Its actual predicate stays intact.
  unsigned support = std::max(trueBypasses, falseBypasses);
  unsigned dissent = std::min(trueBypasses, falseBypasses);
  if (!diamonds.empty() && support >= 3 && support >= 3 * dissent) {
    bool likelyTrue = trueBypasses > falseBypasses;
    MDNode *weights =
        metadata.createBranchWeights(likelyTrue ? 16 : 1, likelyTrue ? 1 : 16);
    for (BranchInst *branch : diamonds)
      branch->setMetadata(LLVMContext::MD_prof, weights);
    changed = true;
  }
  return changed;
}

PreservedAnalyses ClockedGuardLayoutPass::run(Module &module,
                                              ModuleAnalysisManager &) {
  bool changed = false;
  for (Function &function : module)
    changed |= runOnFunction(function);
  return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

void registerTalosLLVMPasses(PassBuilder &builder) {
  builder.registerVectorizerStartEPCallback(
      [](FunctionPassManager &passes, OptimizationLevel) {
        passes.addPass(AssembleWideIntegerWordsPass());
        passes.addPass(LimitWideIntegerVectorizationPass());
      });
  builder.registerPipelineParsingCallback(
      [](StringRef name, FunctionPassManager &passes,
         ArrayRef<PassBuilder::PipelineElement>) {
        if (name == "talos-print-instruction-selection") {
          passes.addPass(PrintInstructionSelectionPass());
          return true;
        }
        if (name == "talos-limit-wide-integer-vectorization") {
          passes.addPass(LimitWideIntegerVectorizationPass());
          return true;
        }
        if (name == "talos-assemble-wide-integer-words") {
          passes.addPass(AssembleWideIntegerWordsPass());
          return true;
        }
        if (name == "talos-restore-wide-integer-codegen") {
          passes.addPass(RestoreWideIntegerCodegenPass());
          return true;
        }
        return false;
      });
  builder.registerPipelineParsingCallback(
      [](StringRef name, ModulePassManager &passes,
         ArrayRef<PassBuilder::PipelineElement>) {
        if (name.consume_front("talos-outline-clocked-kernels")) {
          unsigned targetSize = kClockedKernelOutlineTargetSize;
          if (!name.empty() &&
              (!name.consume_front("<") || !name.consume_back(">") ||
               name.getAsInteger(10, targetSize) || targetSize < 4 ||
               targetSize > 65536))
            return false;
          passes.addPass(ClockedKernelOutliningPass(targetSize));
          return true;
        }
        if (name != "talos-clocked-guard-layout")
          return false;
        passes.addPass(ClockedGuardLayoutPass());
        return true;
      });
}

} // namespace talos
