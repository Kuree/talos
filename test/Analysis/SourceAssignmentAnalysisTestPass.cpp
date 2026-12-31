#include "AnalysisTestPasses.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/SourceAssignmentAnalysis.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/ADT/StringMap.h"
#include <memory>

using namespace mlir;
namespace {
/// Prints the outputs of each subroutine that can keep an earlier value. Each
/// name on the left of an assignment is a write, and each other one a read. A
/// call may enter the subroutine again. The literals 0 and 1 are constants.
class SourceAssignmentAnalysisTestPass
    : public PassWrapper<SourceAssignmentAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SourceAssignmentAnalysisTestPass)
  StringRef getArgument() const final { return "test-talos-source-assignment"; }
  StringRef getDescription() const final {
    return "print the outputs that can keep a value from an earlier call";
  }
  void runOnOperation() final {
    using Analysis = talos::analysis::SourceAssignmentAnalysis;
    namespace ir = talos::ir;
    getOperation().walk([&](ir::SVSubroutineSymbolOp function) {
      llvm::StringMap<unsigned> numbers;
      SmallVector<StringRef> names;
      SmallVector<Analysis::Variable> variables;
      function.walk([&](ir::SVFormalArgumentSymbolOp formal) {
        names.push_back(formal.getName().value_or(""));
        numbers[names.back()] = variables.size();
        bool output = formal.getDirection() == ir::SVArgumentDirection::Out;
        Analysis::Variable &variable = variables.emplace_back();
        variable.assignedAtEntry = !output;
        variable.neededAtReturn = output;
      });
      SmallVector<Analysis::Access> accesses;
      llvm::DenseSet<Operation *> reentries;
      function.walk([&](Operation *op) {
        if (isa<ir::SVCallExpressionOp>(op))
          reentries.insert(op);
        auto name = dyn_cast<ir::SVNamedValueExpressionOp>(op);
        if (!name || !numbers.contains(name.getReferencedPath()))
          return;
        auto assignment =
            dyn_cast<ir::SVAssignmentExpressionOp>(op->getParentOp());
        bool isWrite = assignment && op == &op->getBlock()->front();
        accesses.push_back({isWrite ? assignment.getOperation() : op,
                            numbers[name.getReferencedPath()], isWrite});
      });
      Analysis analysis(function, variables, accesses, reentries,
                        [](Operation *condition) -> std::optional<bool> {
                          auto literal =
                              dyn_cast<ir::SVIntegerLiteralOp>(condition);
                          if (!literal)
                            return std::nullopt;
                          return literal.getConstantValue() != "0";
                        });
      llvm::errs() << function.getName().value_or("") << ":";
      for (auto [index, name] : llvm::enumerate(names))
        if (analysis.usesEarlierValue(index))
          llvm::errs() << ' ' << name;
      llvm::errs() << '\n';
    });
    markAllAnalysesPreserved();
  }
};
} // namespace

void talos::registerSourceAssignmentAnalysisTestPass() {
  PassRegistration<SourceAssignmentAnalysisTestPass>();
}
