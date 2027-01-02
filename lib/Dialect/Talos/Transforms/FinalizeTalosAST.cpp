//===- FinalizeTalosAST.cpp - Prune uninstantiated AST and reject errors --===//

#include "talos/Dialect/Talos/Transforms/Passes.h"

#include "talos/Dialect/Talos/TalosOps.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/BuiltinTypes.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_FINALIZETALOSASTPASS
#include "talos/Dialect/Talos/Transforms/Passes.h.inc"

namespace {

/// Finalizes an imported `talos.sv` semantic AST in place in one pre-order
/// walk: erases uninstantiated generate branches and checking instances,
/// removes opt-in binding provenance attributes, and rejects any surviving
/// `!talos.error` type or invalid semantic sentinel.
class TalosASTFinalizer {
public:
  LogicalResult run(ModuleOp module, bool &changed) {
    if (!hasLegalTypesAndAttributes(module))
      return module.emitError(
          "module attribute contains an unresolved error type");
    for (Operation &nested : llvm::make_early_inc_range(*module.getBody()))
      if (failed(visit(&nested, changed)))
        return failure();
    return success();
  }

  LogicalResult verifyOnly(ModuleOp module) {
    if (!hasLegalTypesAndAttributes(module))
      return module.emitError(
          "module attribute contains an unresolved error type");
    return module.walk([&](Operation *op) {
                   if (op == module.getOperation())
                     return WalkResult::advance();
                   if (op->hasTrait<ir::OpTrait::RejectInvalidSemanticNode>() ||
                       !hasLegalTypesAndAttributes(op)) {
                     op->emitError()
                         << "failed to finalize operation '" << op->getName()
                         << "': unresolved error type or invalid semantic "
                            "sentinel";
                     return WalkResult::interrupt();
                   }
                   return WalkResult::advance();
                 }).wasInterrupted()
               ? failure()
               : success();
  }

private:
  static bool containsErrorType(Type type) {
    if (!type)
      return false;
    return type
        .walk([](Type nested) {
          return isa<ir::ErrorType>(nested) ? WalkResult::interrupt()
                                            : WalkResult::advance();
        })
        .wasInterrupted();
  }

  bool isLegalAttribute(Attribute attribute) {
    if (!attribute || isa<IntegerAttr, UnitAttr, FlatSymbolRefAttr>(attribute))
      return true;
    if (auto string = dyn_cast<StringAttr>(attribute);
        string && isa<NoneType>(string.getType()))
      return true;
    auto [entry, inserted] = legalAttributes.try_emplace(attribute, true);
    if (!inserted)
      return entry->second;
    bool legal = !attribute
                      .walk([](Type type) {
                        return isa<ir::ErrorType>(type)
                                   ? WalkResult::interrupt()
                                   : WalkResult::advance();
                      })
                      .wasInterrupted();
    entry->second = legal;
    return legal;
  }

  bool stripBindingProvenance(ir::SVInstanceSymbolOp instance) {
    bool stripped = false;
    auto strip = [&](auto getter, auto remover) {
      if ((instance.*getter)()) {
        (instance.*remover)();
        stripped = true;
      }
    };
    strip(&ir::SVInstanceSymbolOp::getIsFromBindAttr,
          &ir::SVInstanceSymbolOp::removeIsFromBindAttr);
    strip(&ir::SVInstanceSymbolOp::getIsBelowBindAttr,
          &ir::SVInstanceSymbolOp::removeIsBelowBindAttr);
    strip(&ir::SVInstanceSymbolOp::getIsBindTargetAttr,
          &ir::SVInstanceSymbolOp::removeIsBindTargetAttr);
    strip(&ir::SVInstanceSymbolOp::getSelectedCellAttr,
          &ir::SVInstanceSymbolOp::removeSelectedCellAttr);
    strip(&ir::SVInstanceSymbolOp::getConfigurationAttr,
          &ir::SVInstanceSymbolOp::removeConfigurationAttr);
    strip(&ir::SVInstanceSymbolOp::getConfigurationRootAttr,
          &ir::SVInstanceSymbolOp::removeConfigurationRootAttr);
    strip(&ir::SVInstanceSymbolOp::getConfigurationLiblistAttr,
          &ir::SVInstanceSymbolOp::removeConfigurationLiblistAttr);
    strip(&ir::SVInstanceSymbolOp::getConfigurationRuleKindAttr,
          &ir::SVInstanceSymbolOp::removeConfigurationRuleKindAttr);
    strip(&ir::SVInstanceSymbolOp::getConfigurationRuleSourceRangeAttr,
          &ir::SVInstanceSymbolOp::removeConfigurationRuleSourceRangeAttr);
    return stripped;
  }

  bool stripBindingProvenance(ir::SVCheckerInstanceSymbolOp checker) {
    bool stripped = false;
    auto strip = [&](auto getter, auto remover) {
      if ((checker.*getter)()) {
        (checker.*remover)();
        stripped = true;
      }
    };
    strip(&ir::SVCheckerInstanceSymbolOp::getIsFromBindAttr,
          &ir::SVCheckerInstanceSymbolOp::removeIsFromBindAttr);
    strip(&ir::SVCheckerInstanceSymbolOp::getIsBelowBindAttr,
          &ir::SVCheckerInstanceSymbolOp::removeIsBelowBindAttr);
    strip(&ir::SVCheckerInstanceSymbolOp::getIsBindTargetAttr,
          &ir::SVCheckerInstanceSymbolOp::removeIsBindTargetAttr);
    strip(&ir::SVCheckerInstanceSymbolOp::getSelectedCellAttr,
          &ir::SVCheckerInstanceSymbolOp::removeSelectedCellAttr);
    return stripped;
  }

  bool hasLegalTypesAndAttributes(Operation *op) {
    if (llvm::any_of(op->getOperandTypes(), containsErrorType) ||
        llvm::any_of(op->getResultTypes(), containsErrorType))
      return false;
    for (Region &region : op->getRegions())
      for (Block &block : region)
        if (llvm::any_of(block.getArgumentTypes(), containsErrorType))
          return false;
    for (NamedAttribute attribute : op->getRawDictionaryAttrs())
      if (!isLegalAttribute(attribute.getValue()))
        return false;
    if (op->getPropertiesStorageSize()) {
      if (std::optional<RegisteredOperationName> info = op->getRegisteredInfo())
        for (StringAttr name : info->getAttributeNames())
          if (std::optional<Attribute> value =
                  op->getInherentAttr(name.getValue());
              value && *value && !isLegalAttribute(*value))
            return false;
    }
    return true;
  }

  LogicalResult visit(Operation *op, bool &changed) {
    if (auto instance = dyn_cast<ir::SVInstanceSymbolOp>(op)) {
      if (instance.getIsUninstantiated().value_or(false)) {
        // Slang retains synthetic uninstantiated instances for semantic
        // checking (IEEE 1800-2023 6.20). They are not part of the elaborated
        // design and may contain intentionally unset parameters or error types.
        op->erase();
        changed = true;
        return success();
      }
    } else if (isa<ir::SVGenerateBlockSymbolOp>(op)) {
      if (auto inactive = op->getAttrOfType<BoolAttr>("is_uninstantiated");
          inactive && inactive.getValue()) {
        op->erase();
        changed = true;
        return success();
      }
    }

    if (op->hasTrait<ir::OpTrait::RejectInvalidSemanticNode>() ||
        !hasLegalTypesAndAttributes(op)) {
      return op->emitError()
             << "failed to finalize operation '" << op->getName()
             << "': unresolved error type or invalid semantic sentinel";
    }

    if (auto instance = dyn_cast<ir::SVInstanceSymbolOp>(op)) {
      // Binding provenance is an opt-in frontend report surface. Drop it so
      // executable IR is identical whether or not reporting was requested.
      changed |= stripBindingProvenance(instance);
    } else if (auto checker = dyn_cast<ir::SVCheckerInstanceSymbolOp>(op)) {
      changed |= stripBindingProvenance(checker);
    }

    for (Region &region : op->getRegions())
      for (Block &block : region)
        for (Operation &nested : llvm::make_early_inc_range(block))
          if (failed(visit(&nested, changed)))
            return failure();
    return success();
  }

  DenseMap<Attribute, bool> legalAttributes;
};

class FinalizeTalosASTPass
    : public impl::FinalizeTalosASTPassBase<FinalizeTalosASTPass> {
public:
  void runOnOperation() override {
    TalosASTFinalizer finalizer;
    bool changed = false;
    if (failed(finalizer.run(getOperation(), changed))) {
      signalPassFailure();
      return;
    }
    if (!changed)
      markAllAnalysesPreserved();
  }
};

} // namespace

LogicalResult verifyFinalizedTalosAST(ModuleOp module) {
  TalosASTFinalizer finalizer;
  return finalizer.verifyOnly(module);
}

} // namespace talos
