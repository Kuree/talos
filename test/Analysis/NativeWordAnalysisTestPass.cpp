//===- NativeWordAnalysisTestPass.cpp - Print native word lane facts ------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/BoundedLoopAnalysis.h"
#include "talos/Analysis/NativeWordAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/AsmState.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

StringRef kindName(talos::analysis::WordLaneKind kind) {
  using Kind = talos::analysis::WordLaneKind;
  switch (kind) {
  case Kind::Unknown:
    return "unknown";
  case Kind::Uniform:
    return "uniform";
  case Kind::Index:
    return "index";
  case Kind::ReverseIndex:
    return "reverse_index";
  case Kind::Reference:
    return "reference";
  case Kind::ReverseReference:
    return "reverse_reference";
  case Kind::Logic:
    return "logic";
  }
  return "unknown";
}

class NativeWordAnalysisTestPass final
    : public PassWrapper<NativeWordAnalysisTestPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(NativeWordAnalysisTestPass)

  StringRef getArgument() const final { return "test-talos-native-words"; }
  StringRef getDescription() const final {
    return "print native word range and lane classification facts for bounded "
           "loops";
  }

  void runOnOperation() final {
    getOperation().walk([&](talos::sim::SimFuncOp function) {
      auto loops = talos::analysis::analyzeBoundedLoops(function.getBody());
      if (loops.empty())
        return;
      talos::analysis::NativeWordRangeAnalysis ranges(function);
      AsmState names(function);
      llvm::errs() << "@" << function.getSymName() << "\n";
      for (auto [index, loop] : llvm::enumerate(loops)) {
        talos::analysis::NativeWordAnalysis words(function, loop, ranges);
        llvm::errs() << "  loop " << index << " init=" << loop.init
                     << " limit=" << loop.limit << " stride=" << loop.stride
                     << "\n";
        for (Block *block : loop.blocks) {
          for (Value arg : block->getArguments()) {
            llvm::errs() << "    ";
            arg.printAsOperand(llvm::errs(), names);
            llvm::errs() << " kind=" << kindName(words.get(arg)) << "\n";
          }
          for (Operation &op : *block) {
            if (auto tag = op.getAttrOfType<StringAttr>("test.tag")) {
              llvm::errs() << "    tag=" << tag.getValue()
                           << " op=" << op.getName();
              if (op.getNumResults() == 1) {
                Value result = op.getResult(0);
                llvm::errs() << " kind=" << kindName(words.get(result));
                if (words.hasDisjointIterations(result))
                  llvm::errs() << " disjoint";
              }
              if (isa<talos::sim::SimRefDynExtractOp,
                      talos::sim::SimDriverDynExtractOp>(&op))
                llvm::errs()
                    << " contains_slice="
                    << (ranges.containsPackedSlice(&op) ? "true" : "false");
              llvm::errs() << "\n";
            }
          }
        }
      }
    });
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerNativeWordAnalysisTestPass() {
  PassRegistration<NativeWordAnalysisTestPass>();
}

} // namespace talos
