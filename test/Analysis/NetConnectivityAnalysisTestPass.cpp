//===- NetConnectivityAnalysisTestPass.cpp - Print net topology facts -----===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

StringRef dominanceName(talos::analysis::NetDominanceKind kind) {
  using Kind = talos::analysis::NetDominanceKind;
  switch (kind) {
  case Kind::Isolated:
    return "isolated";
  case Kind::Unique:
    return "unique";
  case Kind::Incomplete:
    return "incomplete";
  case Kind::Ambiguous:
    return "ambiguous";
  }
  return "isolated";
}

void printSortedSet(StringRef label, const llvm::DenseSet<uint64_t> &values) {
  SmallVector<uint64_t> sorted(values.begin(), values.end());
  llvm::sort(sorted);
  llvm::errs() << " " << label << "=[";
  for (auto [index, id] : llvm::enumerate(sorted)) {
    if (index)
      llvm::errs() << ",";
    llvm::errs() << id;
  }
  llvm::errs() << "]";
}

class NetConnectivityAnalysisTestPass final
    : public PassWrapper<NetConnectivityAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(NetConnectivityAnalysisTestPass)

  StringRef getArgument() const final { return "test-talos-net-connectivity"; }
  StringRef getDescription() const final {
    return "print net collapse components, dominance, and isolated wire "
           "topology";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    auto topology = talos::analysis::getIsolatedWireDriverTopology(design);
    llvm::errs() << "design @" << design.getSymName();
    printSortedSet("single", topology->singleDriverNets);
    printSortedSet("partitioned", topology->partitionedDriverNets);
    llvm::errs() << "\n";
    talos::analysis::NetConnectivityAnalysis connectivity(design);
    for (talos::analysis::NetBit bit : connectivity.getConnectedBits()) {
      talos::analysis::NetBit canonical = connectivity.getCanonical(bit);
      talos::analysis::NetDominance dom = connectivity.getDominance(bit);
      llvm::errs() << "  bit " << bit.net << "[" << bit.offset
                   << "] canonical=" << canonical.net << "[" << canonical.offset
                   << "] dominance=" << dominanceName(dom.kind);
      if (dom.kind == talos::analysis::NetDominanceKind::Unique)
        llvm::errs() << "(" << dom.bit.net << "[" << dom.bit.offset << "])";
      llvm::errs() << "\n";
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerNetConnectivityAnalysisTestPass() {
  PassRegistration<NetConnectivityAnalysisTestPass>();
}

} // namespace talos
