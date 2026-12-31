//===- SourceNameAnalysisTestPass.cpp - Print inferred waits --------------===//

#include "AnalysisTestPasses.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/ADT/StringExtras.h"

using namespace mlir;
using namespace talos;
namespace {
void printPart(raw_ostream &os, sim::VariableReadAttr read) {
  ArrayRef<int64_t> parts = read.getParts();
  for (unsigned i = 0; i < parts.size(); i += 2) {
    if (i) {
      Attribute key = read.getKeys()[i / 2 - 1];
      os << "[";
      if (auto number = dyn_cast<IntegerAttr>(key))
        number.getValue().print(os, true);
      else
        os << key;
      os << "]";
    }
    if (parts[i + 1] < 0)
      os << " bits";
    if (std::abs(parts[i + 1]) != INT64_MAX &&
        (i + 2 == parts.size() || parts[i]))
      os << "<" << parts[i] << "+" << std::abs(parts[i + 1]) << ">";
  }
}

struct SourceNameAnalysisTestPass
    : PassWrapper<SourceNameAnalysisTestPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SourceNameAnalysisTestPass)
  StringRef getArgument() const final { return "test-talos-inferred-waits"; }
  StringRef getDescription() const final {
    return "print the names in each inferred event control";
  }
  void runOnOperation() final {
    getOperation()->walk<WalkOrder::PreOrder>([](Operation *op) {
      ArrayAttr names = sim::get<sim::metadata::InferredWait>(op);
      if (!names)
        return;
      auto fn = dyn_cast<sim::SimFuncOp>(op);
      if (!fn && !op->getParentOfType<sim::SimFuncOp>())
        return;
      StringRef kind = !fn ? "@*"
                       : fn.getEntryKind() == sim::EntryKind::AlwaysLatch
                           ? "always_latch"
                           : "always_comb";
      if (auto assign = dyn_cast_or_null<ir::SVProceduralAssignStatementOp>(
              op->getParentOp()))
        kind = assign.getIsForce() ? "force" : "assign";
      SmallVector<std::string> items;
      for (auto name : names.getAsRange<sim::WaitNameAttr>()) {
        llvm::raw_string_ostream os(items.emplace_back());
        if (name.getUse() != "value")
          os << (name.getUse() == "history" ? "sample"
                                            : name.getUse().getValue())
             << " ";
        os << name.getRoot().getValue();
        printPart(os, name.getPart());
        if (auto holes = name.getExcept())
          for (auto hole : holes.getAsRange<sim::VariableReadAttr>()) {
            os << " except ";
            printPart(os, hole);
          }
      }
      llvm::sort(items);
      llvm::outs() << kind << " {" << llvm::join(items, ", ") << "}\n";
    });
    markAllAnalysesPreserved();
  }
};
} // namespace

void talos::registerSourceNameAnalysisTestPass() {
  PassRegistration<SourceNameAnalysisTestPass>();
}
