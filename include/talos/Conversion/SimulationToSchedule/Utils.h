//===- Utils.h - Shared simulation transformation helpers ----*- C++ -*-===//

#ifndef TALOS_CONVERSION_SIMULATIONTOSCHEDULE_UTILS_H
#define TALOS_CONVERSION_SIMULATIONTOSCHEDULE_UTILS_H

#include "mlir/IR/Builders.h"
#include "talos/Analysis/GraphAlgorithms.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationCFG.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/ProcessCleanup.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"

#include <algorithm>
#include <optional>

namespace talos::simlowering {

namespace sim = ::talos::sim;

using ::talos::analysis::computeStronglyConnectedComponents;
using ::talos::analysis::getReexecutingBlocks;
using ::talos::analysis::ReexecutingBlockSet;
using ::talos::sim::isSuspensionTerminator;
using ::talos::sim::removeEffectFreeProcesses;

/// Shared suspension/action metadata access. Keeping the operation family in
/// one place prevents graph construction and verification from drifting when
/// a new suspension form is introduced.
schedule::ComputeActionKind
getFragmentActionKind(::mlir::Operation *terminator);
schedule::ContinuationSiteAttr
getContinuationSite(::mlir::Operation *operation);
void setContinuationSite(::mlir::Operation *operation,
                         schedule::ContinuationSiteAttr site);

using HandleFact = ::talos::analysis::HandleFact;
using HandleFacts = ::talos::analysis::HandleFacts;

} // namespace talos::simlowering

#endif // TALOS_CONVERSION_SIMULATIONTOSCHEDULE_UTILS_H
