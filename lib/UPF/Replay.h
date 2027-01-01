#ifndef TALOS_UPF_REPLAY_H
#define TALOS_UPF_REPLAY_H

#include "ControlValue.h"
#include "llvm/ADT/MapVector.h"

namespace talos::upf_detail {
// A controller selects the replay edge, while the owning domain regulates
// the lifetime of each spawned invocation. A null owner is always on.
using ReplayDomainPair = std::pair<mlir::Operation *, mlir::Operation *>;
using ReplayPlans =
    llvm::MapVector<ReplayDomainPair, llvm::SmallVector<sim::SimSpawnOp>>;

mlir::FailureOr<ReplayPlans>
planReplays(sim::SimDesignOp design, sim::SimFuncOp root,
            llvm::ArrayRef<upf::UPFReplayOp> declarations,
            llvm::ArrayRef<upf::UPFDomainOp> domains);

mlir::LogicalResult replayInitial(mlir::OpBuilder &builder, mlir::Location loc,
                                  mlir::Value context, sim::SimFuncOp root,
                                  sim::SimSpawnOp startup);
} // namespace talos::upf_detail
#endif
