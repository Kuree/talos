#ifndef TALOS_UPF_REPLAY_H
#define TALOS_UPF_REPLAY_H

#include "ControlValue.h"
#include "llvm/ADT/MapVector.h"

namespace talos::upf_detail {
// A controller selects the replay edge, while the owning domain regulates
// the lifetime of each spawned invocation. A null owner is always on.
using ReplayDomainPair = std::pair<Operation *, Operation *>;
using ReplayPlans =
    llvm::MapVector<ReplayDomainPair, SmallVector<sim::SimSpawnOp>>;

FailureOr<ReplayPlans> planReplays(sim::SimDesignOp design, sim::SimFuncOp root,
                                   ArrayRef<upf::UPFReplayOp> declarations,
                                   ArrayRef<upf::UPFDomainOp> domains);

LogicalResult replayInitial(OpBuilder &builder, Location loc, Value context,
                            sim::SimFuncOp root, sim::SimSpawnOp startup);
} // namespace talos::upf_detail
#endif
