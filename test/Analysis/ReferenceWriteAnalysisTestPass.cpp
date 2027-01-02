//===- ReferenceWriteAnalysisTestPass.cpp - Print reference write facts ---===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/ReferenceWriteAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/SymbolTable.h"
#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class ReferenceWriteAnalysisTestPass final
    : public PassWrapper<ReferenceWriteAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ReferenceWriteAnalysisTestPass)

  StringRef getArgument() const final { return "test-talos-reference-writes"; }
  StringRef getDescription() const final {
    return "print reference-alias write reachability and implicit descriptor "
           "writes";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    SymbolTable symbols(design);
    talos::analysis::ReferenceWriteAnalysis analysis(symbols);
    llvm::errs() << "design @" << design.getSymName() << "\n";
    for (auto function : design.getOps<talos::sim::SimFuncOp>()) {
      if (function.isExternal())
        continue;
      llvm::errs() << "  @" << function.getSymName() << "\n";
      for (auto [index, arg] : llvm::enumerate(function.getArguments())) {
        if (!talos::analysis::isReferenceType(arg.getType()))
          continue;
        llvm::errs() << "    arg " << index << " may_write="
                     << (analysis.mayWrite(arg) ? "true" : "false") << " bound="
                     << (talos::analysis::ReferenceWriteAnalysis::isBoundFormal(
                             arg)
                             ? "true"
                             : "false")
                     << "\n";
      }
      function.walk([&](Operation *op) {
        auto tag = op->getAttrOfType<StringAttr>("test.tag");
        if (!tag || op->getNumResults() != 1)
          return;
        Value result = op->getResult(0);
        if (!talos::analysis::isReferenceType(result.getType()))
          return;
        llvm::errs() << "    tag=" << tag.getValue() << " may_write="
                     << (analysis.mayWrite(result) ? "true" : "false") << "\n";
      });
    }
    talos::analysis::forEachWriteWithoutReference(
        design, [&](Operation *op, talos::schedule::ComputeResourceKind kind,
                    uint64_t id) {
          llvm::errs() << "  implicit_write op=" << op->getName()
                       << " kind=" << static_cast<unsigned>(kind)
                       << " id=" << id << "\n";
        });
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerReferenceWriteAnalysisTestPass() {
  PassRegistration<ReferenceWriteAnalysisTestPass>();
}

} // namespace talos
