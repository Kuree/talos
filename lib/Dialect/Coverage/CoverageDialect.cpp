//===- CoverageDialect.cpp - Coverage metadata ----------------------------===//

#include "talos/Dialect/Coverage/CoverageDialect.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/DialectImplementation.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;
using namespace talos::cov;

#include "talos/Dialect/Coverage/CoverageDialect.cpp.inc"

#define GET_ATTRDEF_CLASSES
#include "talos/Dialect/Coverage/CoverageAttrs.cpp.inc"

void CoverageDialect::initialize() {
  addAttributes<
#define GET_ATTRDEF_LIST
#include "talos/Dialect/Coverage/CoverageAttrs.cpp.inc"
      >();
}

LogicalResult
CoverageDialect::verifyOperationAttribute(Operation *operation,
                                          NamedAttribute attribute) {
  if (failed(discardable::verify<
             Metrics, Config, PrefixMaps, SourceFiles, LanguageVersion,
             LinePointCount, ToggleBitCount, LinePointIndex,
             AssertionPointCount, AssertionPointIndex, ToggleObservable,
             ToggleBindings, ToggleInitialValue, ToggleInitialUnknown,
             FunctionalExpressionId, FunctionalExpressionOrdinal,
             FunctionalExpressionKind, FunctionalExpressionBitWidth,
             FunctionalExpressionSignedness, FunctionalExpressionPhase,
             FunctionalExpressionRole, FunctionalFormalId, FunctionalItemId,
             RetainedSymbols, BaseGroup, InheritedOriginType,
             InheritedOverridden, InheritedCopy, EffectiveTargetSymbol,
             EffectiveTargetSymbols, SourceAuthored, SourceType,
             TypeOptionConstant, FieldStorageType, BlockEventTargetId,
             BlockEventInstanceMethod, WithExpressionIds,
             WithExpressionOrdinals, WithCandidateValues, WithIteratorPath,
             CrossWithScalar, CrossWithTupleType, CrossWithSelectorId,
             CrossWithTargetPaths, FsmBindings>(operation, attribute)))
    return failure();
  StringRef name = attribute.getName().strref();
  Attribute value = attribute.getValue();
  auto error = [&]() {
    return operation->emitOpError("attribute '") << name << "' ";
  };
  bool moduleOption =
      name == Metrics::getNameStr() || name == Config::getNameStr() ||
      name == PrefixMaps::getNameStr() || name == SourceFiles::getNameStr() ||
      name == LanguageVersion::getNameStr() ||
      name == LinePointCount::getNameStr() ||
      name == ToggleBitCount::getNameStr() ||
      name == AssertionPointCount::getNameStr();
  if (moduleOption && !isa<ModuleOp>(operation))
    return error() << "belongs on a module";
  if ((name == Metrics::getNameStr() || name == PrefixMaps::getNameStr() ||
       name == SourceFiles::getNameStr()) &&
      !llvm::all_of(cast<ArrayAttr>(value), llvm::IsaPred<StringAttr>))
    return error() << "must contain only strings";
  if (name == ToggleBindings::getNameStr() &&
      !llvm::all_of(cast<ArrayAttr>(value), llvm::IsaPred<ToggleBindingAttr>))
    return error() << "must contain only #coverage.toggle_binding entries";
  if (name == FsmBindings::getNameStr() &&
      !llvm::all_of(cast<ArrayAttr>(value), llvm::IsaPred<FsmBindingAttr>))
    return error() << "must contain only #coverage.fsm_binding entries";
  return success();
}

LogicalResult
FsmBindingAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                       uint64_t machine, uint64_t shift, int64_t low,
                       uint64_t width) {
  if (machine == 0)
    return emitError() << "FSM binding must name a machine";
  if (width == 0 || shift >= 64 || width > 64 - shift)
    return emitError() << "FSM binding must cover bits of a 64-bit vector";
  if (low < 0)
    return emitError() << "FSM binding must start at a nonnegative bit";
  return success();
}

LogicalResult
ToggleBindingAttr::verify(function_ref<InFlightDiagnostic()> emitError,
                          uint64_t base, int64_t low, uint64_t width) {
  if (width == 0)
    return emitError() << "toggle binding must cover at least one bit";
  if (low < 0)
    return emitError() << "toggle binding must start at a nonnegative bit";
  return success();
}
