//===- ClockedGuardArmAnalysisTestPass.cpp - Print guard arm shapes -------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/ClockedGuardArmAnalysis.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class ClockedGuardArmAnalysisTestPass final
    : public PassWrapper<ClockedGuardArmAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ClockedGuardArmAnalysisTestPass)

  StringRef getArgument() const final {
    return "test-talos-clocked-guard-arms";
  }
  StringRef getDescription() const final {
    return "print clocked kernel conditional guard arm classifications";
  }

  void runOnOperation() final {
    for (LLVM::LLVMFuncOp function :
         getOperation().getOps<LLVM::LLVMFuncOp>()) {
      if (function.isExternal())
        continue;
      talos::analysis::ClockedGuardArmAnalysis analysis(function);
      llvm::errs() << "@" << function.getSymName() << " entry_bypasses=";
      if (auto dir = analysis.getEntryConditionBypassesOnTrue())
        llvm::errs() << (*dir ? "true" : "false");
      else
        llvm::errs() << "none";
      llvm::errs() << " guards=" << analysis.getGuards().size() << "\n";
      for (const talos::analysis::ClockedGuard &guard : analysis.getGuards()) {
        llvm::errs() << "  guard";
        if (auto tag = guard.branch->getAttrOfType<StringAttr>("test.tag"))
          llvm::errs() << " tag=" << tag.getValue();
        llvm::errs() << " one_sided=" << (guard.oneSided ? "true" : "false")
                     << " true_bypasses="
                     << (guard.trueBypasses ? "true" : "false") << "\n";
      }
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerClockedGuardArmAnalysisTestPass() {
  PassRegistration<ClockedGuardArmAnalysisTestPass>();
}

} // namespace talos
