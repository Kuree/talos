//===- ClockedGuardLayout.h - Event-guard arms of clocked kernels
//----------===//
//
// LLVM IR passes that run on the generated design during optimization and
// codegen. They are linked into the driver and also built as an `opt` plugin
// (TalosLLVMPassPlugin) so each pass is tested on LLVM IR directly.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LLVM_CLOCKEDGUARDLAYOUT_H
#define TALOS_LLVM_CLOCKEDGUARDLAYOUT_H

#include "llvm/ADT/StringRef.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class PassBuilder;
} // namespace llvm

namespace talos {

// The suffix is a physical bit offset. The signed strength gives the
// predicted bit (positive = one) and branch weight. The holder attribute
// describes the pointed-to plane, never the bytes of the pointer itself.
inline constexpr llvm::StringLiteral kNBAResetBit = "talos.nba.reset.bit.";
inline constexpr llvm::StringLiteral kNBAResetBaseBit =
    "talos.nba.reset.base.bit.";

/// A fused clocked kernel (every function holding its code carries
/// kClockedKernelFnAttr, see talos/LLVM/FunctionRoles.h) runs a chain of
/// guards once per clock edge: the register updates of one event, and the
/// publication of each register whose value changed. Few events occur and few
/// registers change on a given edge, so the arms are rarely taken. Laid out in
/// source order an arm follows its guard, every edge on which it is not taken
/// jumps over it, and the hot path uses a fraction of each line it fetches.
///
/// The arm of a branch is the successor that is not the branch's join, its
/// immediate post-dominator; arms may share tail blocks, as consecutive
/// publications do. The pass gives the arm edge an unlikely weight, so block
/// placement keeps the guard chain contiguous and moves the arms out of line.
/// Loop back edges and exit tests, and branches whose join only returns (the
/// other successor is then the rest of the function), keep their layout. A
/// two-sided diamond using the same entry sample can inherit the majority
/// direction of that sample's bypass arms. For two-sided updates, the clocked
/// NBA analysis can also infer the usual direction from the register's
/// deasserted reset level.
/// Only conditions determined by those bits receive a hardware-derived hint.
/// Combinational kernels keep the default layout: their arms are value
/// selections taken on most evaluations.
///
/// Before LLVM optimization, the MLIR pass weight-native-clocked-guards gives
/// the arms and entry-condition diamonds of the lowered kernel a weaker hint
/// (ClockedGuardArmAnalysis), so every partition gets it, including those
/// ThinLTO optimizes. This pass runs after the driver's own optimization of a
/// partition and skips branches that carry weights: it weights branches
/// optimization created and gives reset-level hints to two-sided updates the
/// MLIR pass left unweighted.
struct ClockedGuardLayoutPass : llvm::PassInfoMixin<ClockedGuardLayoutPass> {
  llvm::PreservedAnalyses run(llvm::Module &module,
                              llvm::ModuleAnalysisManager &analyses);
  /// Marks the arms of one function; true when a branch changed.
  static bool runOnFunction(llvm::Function &function);
};

/// Registers the LLVM passes under their `opt` names and installs the default
/// pipeline's wide-integer vectorization guard.
void registerTalosLLVMPasses(llvm::PassBuilder &builder);

} // namespace talos

#endif // TALOS_LLVM_CLOCKEDGUARDLAYOUT_H
