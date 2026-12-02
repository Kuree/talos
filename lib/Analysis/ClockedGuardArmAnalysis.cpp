//===- ClockedGuardArmAnalysis.cpp - Guarded arms of clocked kernels ------===//

#include "talos/Analysis/ClockedGuardArmAnalysis.h"

#include "mlir/Analysis/CFGLoopInfo.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/Matchers.h"

#include <algorithm>

using namespace mlir;

namespace talos::analysis {

ClockedGuardArmAnalysis::ClockedGuardArmAnalysis(Operation *operation) {
  auto function = dyn_cast<LLVM::LLVMFuncOp>(operation);
  if (!function || function.isExternal())
    return;
  Region &body = function.getBody();
  // A single block can only branch to itself: no guard.
  if (body.hasOneBlock())
    return;
  DominanceInfo dominance(function);
  PostDominanceInfo postDominance(function);
  CFGLoopInfo loops(dominance.getDomTree(&body));
  auto entry = dyn_cast<LLVM::CondBrOp>(body.front().getTerminator());
  Value entryCondition =
      entry && !matchPattern(entry.getCondition(), m_Constant())
          ? entry.getCondition()
          : Value();
  unsigned trueBypasses = 0, falseBypasses = 0;
  for (Block &block : body) {
    // A branch that already carries weights keeps them, and its direction
    // does not count toward the entry condition's.
    auto branch = dyn_cast<LLVM::CondBrOp>(block.getTerminator());
    if (!branch || branch.getBranchWeights())
      continue;
    Block *trueDest = branch.getTrueDest();
    Block *falseDest = branch.getFalseDest();
    // A loop's back edge is taken on every iteration but the last.
    if (trueDest == falseDest || dominance.dominates(trueDest, &block) ||
        dominance.dominates(falseDest, &block))
      continue;
    // The join is where both paths meet again. When it only returns, the
    // other successor is the rest of the activation, not an arm.
    DominanceInfoNode *node = postDominance.getNode(&block);
    Block *join =
        node && node->getIDom() ? node->getIDom()->getBlock() : nullptr;
    if (!join || join->getNumSuccessors() == 0)
      continue;
    // A join outside the branch's loop makes the branch the loop's exit
    // test: the other successor continues the loop, which is not an arm.
    CFGLoop *loop = loops.getLoopFor(&block);
    if (loop && !loop->contains(join))
      continue;
    bool testsEntryCondition =
        entryCondition && branch.getCondition() == entryCondition && !loop;
    if (join != trueDest && join != falseDest) {
      if (testsEntryCondition)
        guards.push_back({branch, /*oneSided=*/false, false});
      continue;
    }
    bool bypassOnTrue = join == trueDest;
    guards.push_back({branch, /*oneSided=*/true, bypassOnTrue});
    if (testsEntryCondition)
      ++(bypassOnTrue ? trueBypasses : falseBypasses);
  }
  unsigned support = std::max(trueBypasses, falseBypasses);
  unsigned dissent = std::min(trueBypasses, falseBypasses);
  if (support >= 3 && support >= 3 * dissent)
    entryConditionBypassesOnTrue = trueBypasses > falseBypasses;
}

} // namespace talos::analysis
