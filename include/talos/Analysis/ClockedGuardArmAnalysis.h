//===- ClockedGuardArmAnalysis.h - Guarded arms of clocked kernels -*- C++ -*-//
//
// A clocked kernel runs once per clock event and guards each register update
// on its own condition. This analysis classifies the kernel's conditional
// branches by control-flow shape for block layout.
//
//===----------------------------------------------------------------------===//
#ifndef TALOS_ANALYSIS_CLOCKEDGUARDARMANALYSIS_H
#define TALOS_ANALYSIS_CLOCKEDGUARDARMANALYSIS_H

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Pass/AnalysisManager.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"

#include <optional>

namespace talos::analysis {

/// One conditional branch of a clocked kernel that guards an update.
struct ClockedGuard {
  mlir::LLVM::CondBrOp branch;
  /// One successor is the branch's join (its immediate post-dominator), so
  /// the other one starts an arm the branch can bypass. Otherwise both
  /// successors reach the join on separate paths: a two-sided update.
  bool oneSided = false;
  /// For a one-sided guard, whether the true successor is the join.
  bool trueBypasses = false;
};

/// Classifies the conditional branches of an `llvm.func` without branch
/// weights. Lists every one-sided guard, and a two-sided update only when it
/// tests the entry block's condition outside loops. A loop back edge, a loop
/// exit test and a branch whose join only returns guard no arm and are not
/// listed.
class ClockedGuardArmAnalysis {
public:
  explicit ClockedGuardArmAnalysis(mlir::Operation *function);
  bool isInvalidated(const mlir::AnalysisManager::PreservedAnalyses &pa) const {
    return !pa.isPreserved<ClockedGuardArmAnalysis>();
  }

  llvm::ArrayRef<ClockedGuard> getGuards() const { return guards; }

  /// The direction in which one-sided guards testing the entry block's
  /// condition bypass their arms, when at least three of them do and they
  /// outnumber the others three to one. The same condition often guards many
  /// independent updates, so its two-sided updates likely run the same way.
  std::optional<bool> getEntryConditionBypassesOnTrue() const {
    return entryConditionBypassesOnTrue;
  }

private:
  llvm::SmallVector<ClockedGuard> guards;
  std::optional<bool> entryConditionBypassesOnTrue;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_CLOCKEDGUARDARMANALYSIS_H
