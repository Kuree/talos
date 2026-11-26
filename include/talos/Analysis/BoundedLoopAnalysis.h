//===- BoundedLoopAnalysis.h - Finite SSA induction proofs --------*- C++
//-*-===//
#ifndef TALOS_ANALYSIS_BOUNDEDLOOPANALYSIS_H
#define TALOS_ANALYSIS_BOUNDEDLOOPANALYSIS_H
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Interfaces/InferIntRangeInterface.h"
#include "llvm/ADT/DenseSet.h"
#include <optional>
namespace talos::analysis {
struct BoundedLoop {
  mlir::Block *header;
  mlir::BlockArgument induction;
  mlir::cf::CondBranchOp condition;
  mlir::cf::BranchOp entry;
  mlir::cf::BranchOp latch;
  mlir::Block *exit;
  llvm::SmallVector<mlir::Block *> blocks;
  llvm::DenseSet<mlir::Block *> members;
  size_t operations = 0;
  /// Exact initializer, or the earliest possible start along the recurrence.
  llvm::APInt init;
  mlir::Value initValue;
  llvm::APInt initMin, initMax;
  /// Exact constant bound, or the most permissive endpoint of an invariant
  /// bound (maximum for increasing loops, minimum for decreasing loops).
  llvm::APInt limit;
  /// Non-null only for an invariant bound. Consumers requiring an exact trip
  /// count must reject both initValue and limitValue; range/termination
  /// consumers may use the interval certificate.
  mlir::Value limitValue;
  llvm::APInt limitMin, limitMax;
  llvm::APInt stride;
  mlir::arith::CmpIPredicate predicate = mlir::arith::CmpIPredicate::slt;
  bool isAdd = false;
  bool signedCompare = false;
};
/// Validate the CFG, invariant induction and finite fixed-width termination.
/// Marking admits early exits; replication requires all values to be
/// repairable. Either mode may return invariant initValue/limitValue envelopes;
/// replication must resolve them to exact constants before removing any test.
std::optional<BoundedLoop>
recognizeBoundedLoop(mlir::Block *header,
                     const llvm::DenseSet<mlir::Operation *> &provenBackedges,
                     bool forMarking = false,
                     llvm::ArrayRef<BoundedLoop> enclosing = {});
/// Global induction bounds include the final header value. Body bounds exclude
/// that value. Modular equality loops have no narrower interval certificate.
std::optional<mlir::ConstantIntRanges>
getInductionRange(const BoundedLoop &loop, bool includeExit);
llvm::SmallVector<BoundedLoop, 0> analyzeBoundedLoops(mlir::Region &region);
/// A closed, nonsuspending CFG whose every cycle has a validated induction
/// latch. This is a control-flow proof only; callers check callee effects and
/// callee termination separately.
bool hasFiniteControlFlow(mlir::Region &region);
/// Discover loops in the initial nonsuspending activation, cutting suspension
/// edges on a disposable CFG. Results refer to the original IR. This does not
/// prove termination or identical induction bounds on subsequent activations;
/// a caller applying the facts there must separately prove resume equivalence.
llvm::SmallVector<BoundedLoop, 0>
analyzeActivationBoundedLoops(mlir::Region &region);
/// hasFiniteControlFlow for `loops`, the region's analyzeBoundedLoops result.
bool hasFiniteControlFlow(mlir::Region &region,
                          llvm::ArrayRef<BoundedLoop> loops);
/// The recognizer requires a loop's backedge to be a plain cf.br from a latch
/// block. Canonicalization folds a latch that holds only that branch into the
/// branch reaching it whenever the step is computed before the latch: in
/// `for (i...; ++i) for (j = i + 1; ...)` CSE merges `++i` with the inner
/// initializer, so the outer backedge becomes the inner header's exit edge;
/// `a[i + 1] = ...` in the body has the same effect, as do a `break` test or a
/// `case` arm right before the step and a loop whose body is its header. Give
/// every conditional (cf.cond_br or cf.switch) backedge into a candidate header
/// (a block with arguments that ends in cf.cond_br) a block holding just that
/// branch again. This only splits CFG edges: every path runs the same
/// operations in the same order. Each backedge gets its own latch, so a loop
/// with two backedges (e.g. a body ending in a one-armed `if`) still has two
/// and stays unrecognized. Returns the latch branches created.
llvm::SmallVector<mlir::cf::BranchOp>
createDedicatedLatches(mlir::Region &region);
/// Whether createDedicatedLatches would create a latch. Changes no IR.
bool hasConditionalBackedges(mlir::Region &region);
/// Fold latch blocks made by createDedicatedLatches back into the branch that
/// reaches them, restoring that branch's original successor and operands.
void removeDedicatedLatches(llvm::ArrayRef<mlir::cf::BranchOp> latches);
/// createDedicatedLatches, keeping only latches of loops the recognizer proves
/// bounded on the final CFG; the others are removed again, so a region without
/// such a loop is left exactly as it was. Returns the region's bounded loops
/// (analyzeActivationBoundedLoops when `activation`, for a region whose
/// suspensions must be cut, else analyzeBoundedLoops). A four-state loop with
/// an invariant (non-constant) initializer, such as `j = i + 1`, is still not
/// proven.
llvm::SmallVector<BoundedLoop, 0>
createProvenDedicatedLatches(mlir::Region &region, bool activation = false);
} // namespace talos::analysis
#endif
