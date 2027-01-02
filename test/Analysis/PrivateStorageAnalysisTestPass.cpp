//===- PrivateStorageAnalysisTestPass.cpp - Print private storage roots ---===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/PrivateStorageAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class PrivateStorageAnalysisTestPass final
    : public PassWrapper<PrivateStorageAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(PrivateStorageAnalysisTestPass)

  StringRef getArgument() const final { return "test-talos-private-storage"; }
  StringRef getDescription() const final {
    return "print canonical storage roots proved exclusive to one function";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    talos::analysis::PrivateStorageAnalysis analysis(design);
    SmallVector<uint64_t> ids;
    for (const auto &entry : analysis.getRoots())
      ids.push_back(entry.first);
    llvm::sort(ids);
    llvm::errs() << "design @" << design.getSymName()
                 << " private_roots=" << ids.size() << "\n";
    for (uint64_t id : ids) {
      const auto &accesses = analysis.getRoots().find(id)->second;
      talos::sim::SimFuncOp owner = accesses.owner;
      llvm::errs() << "  storage " << id << " owner=@" << owner.getSymName()
                   << " loads=" << accesses.loads.size()
                   << " stores=" << accesses.stores.size() << " promotable="
                   << (accesses.promotableViews ? "true" : "false") << "\n";
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerPrivateStorageAnalysisTestPass() {
  PassRegistration<PrivateStorageAnalysisTestPass>();
}

} // namespace talos
