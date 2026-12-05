//===- SlangDialect.cpp - Elaborated slang semantic AST dialect ----------===//

#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/ImplicitLoopScope.h"
#include "talos/Dialect/LetTemplateVerification.h"
#include "talos/Dialect/Slang/SlangOps.h"
#include "talos/Dialect/SourceClassMetadata.h"
#include "talos/Dialect/SourceParameterMetadata.h"

#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/Diagnostics.h"

#include "llvm/ADT/SmallSet.h"

#include <limits>
#include <optional>

using namespace mlir;

#include "talos/Dialect/Slang/SlangDialect.cpp.inc"
#include "talos/Dialect/Slang/SlangEnums.cpp.inc"

#define GET_TYPEDEF_CLASSES
#include "talos/Dialect/Slang/SlangTypes.cpp.inc"

// The op definitions are compiled by the SlangOpDefs*.cpp shards.

namespace talos::slangir {

namespace {

std::optional<uint64_t> getInclusiveRangeWidth(int64_t left, int64_t right) {
  uint64_t distance =
      left >= right
          ? static_cast<uint64_t>(left) - static_cast<uint64_t>(right)
          : static_cast<uint64_t>(right) - static_cast<uint64_t>(left);
  if (distance == std::numeric_limits<uint64_t>::max())
    return std::nullopt;
  return distance + 1;
}

bool isPackedType(Type type) {
  if (isa<IntegralType, EnumType>(type))
    return true;
  if (auto array = dyn_cast<PackedArrayType>(type))
    return isPackedType(array.getElementType());
  if (auto aggregate = dyn_cast<AggregateType>(type))
    return aggregate.getIsPacked();
  return false;
}

bool isPackedInterconnectShape(Type type) {
  if (isa<UntypedType>(type))
    return true;
  if (auto array = dyn_cast<PackedArrayType>(type))
    return isPackedInterconnectShape(array.getElementType());
  return false;
}

LogicalResult
verifySourceRange(llvm::function_ref<InFlightDiagnostic()> emitError,
                  StringAttr startFile, uint32_t startLine,
                  uint32_t startColumn, StringAttr endFile, uint32_t endLine,
                  uint32_t endColumn) {
  if (startFile.getValue().empty() || endFile.getValue().empty())
    return emitError() << "source range files must not be empty";
  if (startLine == 0 || startColumn == 0 || endLine == 0 || endColumn == 0)
    return emitError() << "source range lines and columns are one-based";
  return success();
}

} // namespace

void SlangDialect::initialize() {
  addTypes<
#define GET_TYPEDEF_LIST
#include "talos/Dialect/Slang/SlangTypes.cpp.inc"
      >();

  // Registration for the sharded op definitions. Each shard registers its
  // own slice, so no translation unit sees every op class.
  registerSlangDialectOperations(this);
}

LogicalResult
IntegralType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                     unsigned width, bool, bool, int64_t left, int64_t right,
                     IntegralFlavor) {
  if (width == 0)
    return emitError() << "integral width must be greater than zero";
  std::optional<uint64_t> rangeWidth = getInclusiveRangeWidth(left, right);
  if (!rangeWidth)
    return emitError() << "declared range width exceeds uint64_t";
  if (*rangeWidth != width)
    return emitError() << "declared range width " << *rangeWidth
                       << " does not match integral width " << width;
  return success();
}

LogicalResult
ErrorType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                  bool invalid) {
  if (invalid)
    return emitError() << "error recovery type cannot appear in valid Slang IR";
  return success();
}

LogicalResult
PackedArrayType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                        Type elementType, int64_t left, int64_t right) {
  if (!getInclusiveRangeWidth(left, right))
    return emitError() << "packed array range width exceeds uint64_t";
  // Generic interconnect leaves are unresolved, but their packed source
  // dimensions must survive import for VPI reflection.
  if (!isPackedType(elementType) && !isPackedInterconnectShape(elementType))
    return emitError() << "packed array element must be packed, got "
                       << elementType;
  return success();
}

LogicalResult
EnumType::verify(llvm::function_ref<InFlightDiagnostic()> emitError, StringAttr,
                 Type baseType) {
  if (!isPackedType(baseType))
    return emitError() << "enum base must be an integral type, got "
                       << baseType;
  return success();
}

LogicalResult
AssociativeArrayType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                             Type, Type indexType, bool wildcardIndex) {
  if (wildcardIndex != isa<UntypedType>(indexType))
    return emitError()
           << "wildcard associative index must use !slang.untyped and "
              "typed indices must not";
  return success();
}

LogicalResult AggregateType::verify(
    llvm::function_ref<InFlightDiagnostic()> emitError, StringAttr,
    bool isPacked, bool isUnion, bool isTagged, bool isSigned, bool isFourState,
    bool isSoft, uint64_t bitWidth, uint64_t selectableWidth,
    uint64_t bitstreamWidth, uint32_t tagBits, ArrayAttr fields) {
  if (isTagged && !isUnion)
    return emitError() << "only a union can be tagged";
  if (isSoft && (!isPacked || !isUnion))
    return emitError() << "only a packed union can be soft";
  if (!isTagged && tagBits != 0)
    return emitError() << "only a tagged union can reserve tag bits";
  if (isPacked && (bitWidth != selectableWidth || bitWidth != bitstreamWidth))
    return emitError() << "packed aggregate widths must agree";
  if (!isPacked && (bitWidth != 0 || isSigned || isFourState || isSoft))
    return emitError() << "unpacked aggregate has packed-only metadata";
  llvm::SmallDenseSet<StringRef> names;
  for (auto [ordinal, attribute] : llvm::enumerate(fields)) {
    auto field = dyn_cast<DictionaryAttr>(attribute);
    auto name = field ? field.getAs<StringAttr>("name") : StringAttr{};
    auto type = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
    auto index = field ? field.getAs<IntegerAttr>("ordinal") : IntegerAttr{};
    auto offset =
        field ? field.getAs<IntegerAttr>("packed_offset") : IntegerAttr{};
    auto randMode =
        field ? field.getAs<IntegerAttr>("rand_mode") : IntegerAttr{};
    if (!name || name.getValue().empty() || !type || !index || !offset)
      return emitError() << "aggregate fields require name, type, ordinal, and "
                            "packed_offset metadata";
    if (index.getValue().isNegative() ||
        index.getValue().getZExtValue() != ordinal)
      return emitError()
             << "aggregate field ordinals must be dense and ordered";
    if (offset.getValue().isNegative() ||
        (!isPacked && !offset.getValue().isZero()))
      return emitError() << "aggregate field has invalid packed offset";
    if (randMode && (randMode.getValue().isNegative() ||
                     randMode.getValue().getZExtValue() > 2))
      return emitError() << "aggregate field has invalid randomization mode";
    if (Attribute initializer = field.get("initializer");
        initializer && (!isa<StringAttr>(initializer) || isPacked || isUnion))
      return emitError() << "only an unpacked struct field can have a "
                            "constant initializer spelling";
    if (!names.insert(name.getValue()).second)
      return emitError() << "aggregate field names must be unique";
  }
  return success();
}

LogicalResult
SubroutineType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                       Type signatureType, bool isTask) {
  auto signature = dyn_cast<FunctionType>(signatureType);
  if (!signature)
    return emitError() << "subroutine signature must be a function type";
  if (isTask && signature.getNumResults() != 0)
    return emitError() << "task signature must not have a result";
  if (!isTask && signature.getNumResults() != 1)
    return emitError() << "function signature must have exactly one result";
  return success();
}

LogicalResult
SourceRangeType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                        StringAttr startFile, uint32_t startLine,
                        uint32_t startColumn, StringAttr endFile,
                        uint32_t endLine, uint32_t endColumn, StringAttr) {
  return verifySourceRange(emitError, startFile, startLine, startColumn,
                           endFile, endLine, endColumn);
}

static LogicalResult verifyBindingProvenance(Operation *op, BoolAttr isFromBind,
                                             BoolAttr isBelowBind,
                                             BoolAttr isBindTarget,
                                             StringAttr selectedCell,
                                             bool hasConfiguration = false) {
  auto requireTrue = [&](BoolAttr value, StringRef name) -> LogicalResult {
    if (value && !value.getValue())
      return op->emitOpError() << name << " must be true when present";
    return success();
  };
  if (failed(requireTrue(isFromBind, "is_from_bind")) ||
      failed(requireTrue(isBelowBind, "is_below_bind")) ||
      failed(requireTrue(isBindTarget, "is_bind_target")))
    return failure();
  unsigned provenanceCount = static_cast<bool>(isFromBind) +
                             static_cast<bool>(isBelowBind) +
                             static_cast<bool>(isBindTarget);
  if (provenanceCount > 1)
    return op->emitOpError()
           << "bind provenance flags must be mutually exclusive";

  bool hasBindProvenance = provenanceCount != 0;
  if ((hasBindProvenance || hasConfiguration) !=
      static_cast<bool>(selectedCell))
    return op->emitOpError()
           << "requires selected_cell exactly for bind or configuration "
              "provenance";
  if (selectedCell && selectedCell.getValue().empty())
    return op->emitOpError() << "selected_cell must be nonempty";
  return success();
}

LogicalResult InstanceSymbolOp::verify() {
  auto getBool = [&](StringRef name) {
    return (*this)->getAttrOfType<BoolAttr>(name);
  };
  auto getString = [&](StringRef name) -> std::optional<StringRef> {
    if (auto attr = (*this)->getAttrOfType<StringAttr>(name))
      return attr.getValue();
    return std::nullopt;
  };
  std::optional<StringRef> configuration = getString("configuration");
  std::optional<StringRef> configurationRoot = getString("configuration_root");
  ArrayAttr configurationLiblist =
      (*this)->getAttrOfType<ArrayAttr>("configuration_liblist");
  std::optional<StringRef> ruleKind = getString("configuration_rule_kind");
  TypeAttr ruleRange =
      (*this)->getAttrOfType<TypeAttr>("configuration_rule_source_range");

  bool hasConfiguration = configuration.has_value();
  if (failed(verifyBindingProvenance(
          *this, getBool("is_from_bind"), getBool("is_below_bind"),
          getBool("is_bind_target"),
          (*this)->getAttrOfType<StringAttr>("selected_cell"),
          hasConfiguration)))
    return failure();

  bool hasRoot = configurationRoot.has_value();
  bool hasLiblist = static_cast<bool>(configurationLiblist);
  if (hasConfiguration != hasRoot || hasConfiguration != hasLiblist)
    return emitOpError() << "requires configuration, configuration_root, and "
                            "configuration_liblist together";
  if (hasConfiguration && configuration->empty())
    return emitOpError() << "configuration must be nonempty";
  if (hasRoot && configurationRoot->empty())
    return emitOpError() << "configuration_root must be nonempty";
  if (hasLiblist)
    for (Attribute library : configurationLiblist)
      if (auto name = dyn_cast<StringAttr>(library);
          name && name.getValue().empty())
        return emitOpError()
               << "configuration_liblist entries must be nonempty";

  bool hasRuleKind = ruleKind.has_value();
  bool hasRuleRange = static_cast<bool>(ruleRange);
  if (hasRuleKind != hasRuleRange)
    return emitOpError()
           << "requires configuration rule kind and source range together";
  if (hasRuleKind) {
    if (!hasConfiguration)
      return emitOpError()
             << "configuration rule metadata requires a configuration";
    StringRef kind = *ruleKind;
    if (kind != "cell" && kind != "instance")
      return emitOpError() << "has invalid configuration rule kind '" << kind
                           << "'";
    Type range = ruleRange.getValue();
    if (!isa<SourceRangeType>(range))
      return emitOpError()
             << "configuration rule source range must be !slang.source_range";
  }
  return success();
}

LogicalResult CheckerInstanceSymbolOp::verify() {
  auto getBool = [&](StringRef name) {
    return (*this)->getAttrOfType<BoolAttr>(name);
  };
  StringAttr selectedCell = (*this)->getAttrOfType<StringAttr>("selected_cell");
  return verifyBindingProvenance(*this, getBool("is_from_bind"),
                                 getBool("is_below_bind"),
                                 getBool("is_bind_target"), selectedCell);
}

static uint64_t astBodySize(Operation *operation) {
  if (operation->getNumRegions() != 1 || operation->getRegion(0).empty())
    return 0;
  return static_cast<uint64_t>(
      std::distance(operation->getRegion(0).front().begin(),
                    operation->getRegion(0).front().end()));
}

static LogicalResult verifyFlags(Operation *operation, ArrayRef<int64_t> flags,
                                 uint64_t expected, StringRef name,
                                 uint64_t &setCount) {
  if (flags.size() != expected)
    return operation->emitOpError()
           << name << " must contain one entry per inventory item";
  setCount = 0;
  for (int64_t flag : flags) {
    if (flag != 0 && flag != 1)
      return operation->emitOpError() << name << " entries must be zero or one";
    setCount += flag;
  }
  return success();
}

static LogicalResult addInventory(Operation *operation, uint64_t amount,
                                  uint64_t &total, StringRef name) {
  if (amount > std::numeric_limits<uint64_t>::max() - total)
    return operation->emitOpError() << name << " inventory overflows";
  total += amount;
  return success();
}

LogicalResult ConditionalStatementOp::verify() {
  uint64_t patterns = 0;
  if (failed(verifyFlags(*this, getConditionPatternFlags(), getConditionCount(),
                         "condition_pattern_flags", patterns)))
    return failure();
  if (getConditionCount() == 0)
    return emitOpError("must contain at least one condition");
  uint64_t expected = getConditionCount();
  if (failed(
          addInventory(*this, patterns, expected, "condition and statement")) ||
      failed(addInventory(*this, 1, expected, "condition and statement")) ||
      failed(addInventory(*this, getHasElse(), expected,
                          "condition and statement")))
    return failure();
  if (astBodySize(*this) != expected)
    return emitOpError("malformed condition and statement inventory");
  return success();
}

LogicalResult ConditionalExpressionOp::verify() {
  if (getConditionCountAttr().getValue().isNegative())
    return emitOpError("condition_count must be nonnegative");
  uint64_t patterns = 0;
  if (failed(verifyFlags(*this, getConditionPatternFlags(), getConditionCount(),
                         "condition_pattern_flags", patterns)))
    return failure();
  if (getConditionCount() == 0)
    return emitOpError("must contain at least one condition");
  uint64_t expected = getConditionCount();
  if (failed(addInventory(*this, patterns, expected,
                          "conditional-expression child")) ||
      failed(addInventory(*this, 2, expected, "conditional-expression child")))
    return failure();
  if (astBodySize(*this) != expected)
    return emitOpError("malformed conditional-expression child inventory");
  return success();
}

LogicalResult StructuredAssignmentPatternExpressionOp::verify() {
  uint64_t memberCount = getMemberSetterCount();
  uint64_t typeCount = getTypeSetterCount();
  uint64_t indexCount = getIndexSetterCount();
  auto memberOrdinals = getMemberSetterOrdinals();
  auto typeSetterTypes = getTypeSetterTypes();
  if (memberCount != 0 && !memberOrdinals)
    return emitOpError("member setters require ordinal metadata");
  if (memberOrdinals && memberOrdinals->size() != memberCount)
    return emitOpError("member setter ordinal inventory does not match count");
  if (memberOrdinals) {
    for (auto [index, ordinal] : llvm::enumerate(*memberOrdinals)) {
      if (ordinal < 0)
        return emitOpError("member setter ordinal must be nonnegative");
      for (int64_t previous : memberOrdinals->take_front(index))
        if (previous == ordinal)
          return emitOpError("member setter ordinals must be unique");
    }
  }
  if (typeCount != 0 && !typeSetterTypes)
    return emitOpError("type setters require type metadata");
  if (typeSetterTypes && typeSetterTypes->size() != typeCount)
    return emitOpError("type setter type inventory does not match count");
  uint64_t childCount = getBody().front().getOperations().size();
  uint64_t expected = memberCount + typeCount;
  if (indexCount > (std::numeric_limits<uint64_t>::max() - expected) / 2)
    return emitOpError("setter inventory overflows");
  expected += indexCount * 2;
  if (getHasDefaultSetter()) {
    if (expected == std::numeric_limits<uint64_t>::max())
      return emitOpError("setter inventory overflows");
    ++expected;
  }
  if (childCount != expected)
    return emitOpError("setter inventory describes ")
           << expected << " children but body contains " << childCount;
  return success();
}

LogicalResult StreamingConcatenationExpressionOp::verify() {
  if (getStreamCountAttr().getValue().isNegative() ||
      getSliceSizeAttr().getValue().isNegative() ||
      getBitstreamWidthAttr().getValue().isNegative())
    return emitOpError("stream counts, widths, and slice sizes must be "
                       "nonnegative");
  if (getStreamWithFlags().size() != getStreamCount())
    return emitOpError("stream with-clause flags must match stream count");
  uint64_t children = 0;
  for (int64_t flag : getStreamWithFlags()) {
    if (flag != 0 && flag != 1)
      return emitOpError("stream with-clause flags must be zero or one");
    if (children > std::numeric_limits<uint64_t>::max() - 1 - flag)
      return emitOpError("stream child inventory overflows");
    children += 1 + flag;
  }
  if (astBodySize(*this) != children)
    return emitOpError("stream metadata does not match child inventory");
  if (getIsFixedSize() && getBitstreamWidth() == 0)
    return emitOpError("a fixed-size stream must have nonzero width");
  return success();
}

LogicalResult ForLoopStatementOp::verify() {
  if (getHasLocalVariables() && getInitializerCount() != 0)
    return emitOpError("local loop declarations and expression initializers "
                       "are mutually exclusive");
  if (getInitializerCountAttr().getValue().isNegative())
    return emitOpError("initializer_count must be nonnegative");
  if (getStepCountAttr().getValue().isNegative())
    return emitOpError("step_count must be nonnegative");

  uint64_t expected = 1;
  if (failed(addInventory(*this, getInitializerCount(), expected,
                          "for-loop child")) ||
      failed(
          addInventory(*this, getHasCondition(), expected, "for-loop child")) ||
      failed(addInventory(*this, getStepCount(), expected, "for-loop child")))
    return failure();
  if (astBodySize(*this) != expected)
    return emitOpError("malformed for-loop child inventory");
  return success();
}

LogicalResult BlockStatementOp::verify() {
  return loop_scope::verify<ForLoopStatementOp, ForeachLoopStatementOp,
                            StatementListOp, VariableDeclStatementOp>(*this);
}

LogicalResult ForeachLoopStatementOp::verify() {
  if (astBodySize(*this) != 2)
    return emitOpError(
        "foreach loop must contain an array expression and body");
  return foreach_metadata::verify(getLoopDimensions(),
                                  [&] { return emitOpError(); });
}

LogicalResult CaseStatementOp::verify() {
  if (getItemLabelCounts().size() != getItemCount())
    return emitOpError(
        "item_label_counts must contain one entry per case item");
  uint64_t labels = 0;
  for (int64_t count : getItemLabelCounts()) {
    if (count <= 0)
      return emitOpError("every case item must contain at least one label");
    if (static_cast<uint64_t>(count) >
        std::numeric_limits<uint64_t>::max() - labels)
      return emitOpError("case item label inventory overflows");
    labels += static_cast<uint64_t>(count);
  }
  uint64_t expected = 1;
  if (failed(addInventory(*this, getItemCount(), expected, "case item")) ||
      failed(addInventory(*this, getHasDefault(), expected, "case item")) ||
      failed(addInventory(*this, labels, expected, "case item")))
    return failure();
  if (astBodySize(*this) != expected)
    return emitOpError("malformed case item inventory");
  return success();
}

LogicalResult PatternCaseStatementOp::verify() {
  if (getConditionKind() == CaseCondition::Inside)
    return emitOpError("pattern case cannot use the case-inside matching mode");
  uint64_t filters = 0;
  if (failed(verifyFlags(*this, getItemFilterFlags(), getItemCount(),
                         "item_filter_flags", filters)))
    return failure();
  uint64_t expected = 1;
  if (failed(
          addInventory(*this, getItemCount(), expected, "pattern case item")) ||
      failed(
          addInventory(*this, getItemCount(), expected, "pattern case item")) ||
      failed(addInventory(*this, filters, expected, "pattern case item")) ||
      failed(
          addInventory(*this, getHasDefault(), expected, "pattern case item")))
    return failure();
  if (astBodySize(*this) != expected)
    return emitOpError("malformed pattern case item inventory");
  return success();
}

LogicalResult RandCaseStatementOp::verify() {
  if (getItemCount() == 0)
    return emitOpError("randcase must contain at least one item");
  // Every item contributes one weight expression and one statement, and the
  // importer emits all weights before all statements.
  uint64_t expected = 0;
  if (failed(
          addInventory(*this, getItemCount(), expected, "randcase weight")) ||
      failed(addInventory(*this, getItemCount(), expected, "randcase item")))
    return failure();
  if (astBodySize(*this) != expected)
    return emitOpError("malformed randcase item inventory");
  return success();
}

LogicalResult SourceClassDefinitionSymbolOp::verify() {
  return sourceclass::verifyDefinition<
      GenericClassDefSymbolOp, SourceClassDefinitionSymbolOp,
      SourceClassPropertySymbolOp, SourceClassTypeAliasSymbolOp,
      SourceClassMethodSymbolOp, SourceClassExtendsOp,
      SourceClassConstraintSymbolOp, SourceTypeParameterSymbolOp,
      SourceValueParameterSymbolOp>(*this);
}

LogicalResult ClassTypeOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return sourceclass::verifyLexicalDefinition<
      SourceClassDefinitionSymbolOp, GenericClassDefSymbolOp, ClassTypeOp>(
      *this, symbols);
}

LogicalResult
GenericClassDefSymbolOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return sourceclass::verifyLexicalDefinition<
      SourceClassDefinitionSymbolOp, GenericClassDefSymbolOp, ClassTypeOp>(
      *this, symbols);
}

LogicalResult SourceClassPropertySymbolOp::verify() {
  return sourceclass::verifyDataDeclaration<
      GenericClassDefSymbolOp, SourceClassDefinitionSymbolOp,
      SourceDeclaredTypeOp, SourceDeclaredTypeReferenceOp,
      SourceUnavailableTypeOp, SourceClassPropertySymbolOp,
      SourceClassTypeAliasSymbolOp, SourceClassMethodSymbolOp,
      SourceTypeParameterSymbolOp, SourceValueParameterSymbolOp>(*this);
}

LogicalResult SourceClassTypeAliasSymbolOp::verify() {
  return sourceclass::verifyDataDeclaration<
      GenericClassDefSymbolOp, SourceClassDefinitionSymbolOp,
      SourceDeclaredTypeOp, SourceDeclaredTypeReferenceOp,
      SourceUnavailableTypeOp, SourceClassPropertySymbolOp,
      SourceClassTypeAliasSymbolOp, SourceClassMethodSymbolOp,
      SourceTypeParameterSymbolOp, SourceValueParameterSymbolOp>(*this);
}

LogicalResult SourceDeclaredTypeOp::verify() {
  if (failed(sourceclass::verifyDeclaredTypeOwner<SourceClassPropertySymbolOp,
                                                  SourceClassTypeAliasSymbolOp>(
          *this, true)))
    return failure();
  bool unresolved = false;
  getSemanticType().walk([&](Type type) {
    unresolved |=
        isa<ErrorType, UntypedType, UnboundedType, TypeReferenceType>(type);
  });
  if (unresolved)
    return emitOpError(
        "concrete declared type cannot contain an unresolved type");
  return success();
}

LogicalResult SourceDeclaredTypeReferenceOp::verify() {
  return sourceclass::verifyDeclaredTypeOwner<SourceClassPropertySymbolOp,
                                              SourceClassTypeAliasSymbolOp>(
      *this, false);
}

LogicalResult SourceDeclaredTypeReferenceOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  return sourceclass::verifyDeclaredTypeReference<SourceTypeParameterSymbolOp,
                                                  SourceClassTypeAliasSymbolOp>(
      *this, symbols);
}

LogicalResult SourceUnavailableTypeOp::verify() {
  if (getSyntax().empty())
    return emitOpError(
        "unavailable declared type requires original source text");
  return sourceclass::verifyDeclaredTypeOwner<SourceClassPropertySymbolOp,
                                              SourceClassTypeAliasSymbolOp>(
      *this, false);
}

LogicalResult SourceClassExtendsOp::verify() {
  return sourceclass::verifyExtends<GenericClassDefSymbolOp,
                                    SourceClassDefinitionSymbolOp, ClassTypeOp,
                                    SourceClassParameterActualOp>(*this);
}

LogicalResult
SourceClassExtendsOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return sourceclass::verifyExtendsReference<
      GenericClassDefSymbolOp, SourceClassDefinitionSymbolOp, ClassTypeOp>(
      *this, symbols);
}

LogicalResult SourceParameterActualOp::verify() {
  return sourceparameter::verifyInstanceActual<
      InstanceBodySymbolOp, SourceTypeDefaultOp, SourceTypeReferenceDefaultOp,
      SourceUnaryExpressionOp, SourceBinaryExpressionOp,
      SourceConditionalExpressionOp, SourceParameterReferenceOp,
      IntegerLiteralOp, RealLiteralOp>(*this);
}

LogicalResult
SourceParameterActualOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return sourceparameter::verifyInstanceActualTarget<
      InstanceSymbolOp, InstanceBodySymbolOp, ParameterSymbolOp,
      TypeParameterSymbolOp, SourceTypeDefaultOp, SourceTypeReferenceDefaultOp>(
      *this, symbols);
}

LogicalResult SourceClassParameterActualOp::verify() {
  return sourceclass::verifyParameterActual<
      SourceClassExtendsOp, SourceTypeDefaultOp, SourceTypeReferenceDefaultOp,
      SourceUnaryExpressionOp, SourceBinaryExpressionOp,
      SourceConditionalExpressionOp, SourceParameterReferenceOp,
      IntegerLiteralOp>(*this);
}

LogicalResult
SourceClassParameterActualOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return sourceclass::verifyParameterActualReference<
      SourceClassExtendsOp, SourceValueParameterSymbolOp, ParameterSymbolOp,
      SourceTypeParameterSymbolOp, TypeParameterSymbolOp, SourceTypeDefaultOp,
      SourceTypeReferenceDefaultOp>(*this, symbols);
}

LogicalResult SourceClassConstraintSymbolOp::verify() {
  return sourceclass::verifyConstraint<
      GenericClassDefSymbolOp, SourceClassDefinitionSymbolOp,
      SourceClassPropertySymbolOp, SourceClassTypeAliasSymbolOp,
      SourceClassMethodSymbolOp, SourceTypeParameterSymbolOp,
      SourceValueParameterSymbolOp>(*this);
}

LogicalResult SourceClassMethodSymbolOp::verify() {
  return sourceclass::verifyMethod<
      GenericClassDefSymbolOp, SourceClassDefinitionSymbolOp,
      SourceValueParameterSymbolOp, SourceTypeParameterSymbolOp>(
      *this, getSubroutineKind() == SubroutineKind::Task);
}

LogicalResult SourceTypeParameterSymbolOp::verify() {
  return sourceparameter::verifyTypeParameter<
      GenericClassDefSymbolOp, SourceClassDefinitionSymbolOp,
      SourceTypeDefaultOp, SourceTypeReferenceDefaultOp,
      SourceUnsupportedDefaultOp, SourceValueParameterSymbolOp>(*this);
}

LogicalResult SourceValueParameterSymbolOp::verify() {
  return sourceparameter::verifyValueParameter<
      GenericClassDefSymbolOp, SourceClassDefinitionSymbolOp,
      SourceTypeParameterSymbolOp, SourceValueDefaultOp,
      SourceUnsupportedDefaultOp>(*this);
}

LogicalResult SourceValueDefaultOp::verify() {
  if (failed(sourceparameter::verifyUniqueOriginalDefault<
             SourceValueDefaultOp, SourceTypeDefaultOp,
             SourceTypeReferenceDefaultOp, SourceUnsupportedDefaultOp>(*this)))
    return failure();
  if ((*this)->hasAttr("semantic_type"))
    return emitOpError("unbound source default cannot carry an effective type");
  if (!isa_and_nonnull<SourceValueParameterSymbolOp, ParameterSymbolOp>(
          (*this)->getParentOp()))
    return emitOpError(
        "original value default requires a value parameter owner");
  if (sourceparameter::childCount(*this) != 1)
    return emitOpError(
        "original value default requires exactly one expression");
  if (!isa<SourceUnaryExpressionOp, SourceBinaryExpressionOp,
           SourceConditionalExpressionOp, SourceParameterReferenceOp,
           IntegerLiteralOp, RealLiteralOp>(getBody().front().front()))
    return emitOpError(
        "original value default requires a supported typed expression");
  return success();
}

LogicalResult SourceParameterReferenceOp::verify() {
  return sourceparameter::verifyValueExpression<
      SourceValueDefaultOp, SourceClassParameterActualOp,
      SourceUnaryExpressionOp, SourceBinaryExpressionOp,
      SourceConditionalExpressionOp, SourceParameterReferenceOp,
      IntegerLiteralOp, RealLiteralOp, SourceParameterActualOp>(*this, 0);
}

LogicalResult
SourceParameterReferenceOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if ((*this)->getParentOfType<SourceParameterActualOp>())
    return sourceparameter::verifyInstanceActualLeaf<SourceParameterActualOp,
                                                     ParameterSymbolOp>(
        *this, symbols);

  return sourceparameter::verifyValueReference<SourceValueParameterSymbolOp,
                                               ParameterSymbolOp,
                                               SourceClassParameterActualOp>(
      *this, symbols);
}

LogicalResult LetTemplateOp::verify() {
  return letsource::verifyTemplate<
      LetDeclSymbolOp, AssertionPortSymbolOp, LetFormalReferenceOp,
      SourceUnaryExpressionOp, SourceBinaryExpressionOp,
      SourceConditionalExpressionOp, SourceConcatenationOp>(*this);
}

LogicalResult LetFormalReferenceOp::verify() {
  return letsource::verifyExpression<
      LetTemplateOp, LetFormalReferenceOp, SourceUnaryExpressionOp,
      SourceBinaryExpressionOp, SourceConditionalExpressionOp,
      SourceConcatenationOp>(*this, 0);
}

LogicalResult
LetFormalReferenceOp::verifySymbolUses(SymbolTableCollection &symbols) {
  return letsource::verifyFormalReference<LetTemplateOp, LetDeclSymbolOp,
                                          AssertionPortSymbolOp>(*this,
                                                                 symbols);
}

LogicalResult SourceUnaryExpressionOp::verify() {
  switch (getOperatorKind()) {
  case UnaryOperator::Preincrement:
  case UnaryOperator::Predecrement:
  case UnaryOperator::Postincrement:
  case UnaryOperator::Postdecrement:
    return emitOpError("original default requires a pure unary operation");
  default:
    break;
  }
  if ((*this)->getParentOfType<LetTemplateOp>())
    return letsource::verifyExpression<
        LetTemplateOp, LetFormalReferenceOp, SourceUnaryExpressionOp,
        SourceBinaryExpressionOp, SourceConditionalExpressionOp,
        SourceConcatenationOp>(*this, 1);
  return sourceparameter::verifyValueExpression<
      SourceValueDefaultOp, SourceClassParameterActualOp,
      SourceUnaryExpressionOp, SourceBinaryExpressionOp,
      SourceConditionalExpressionOp, SourceParameterReferenceOp,
      IntegerLiteralOp, RealLiteralOp, SourceParameterActualOp>(*this, 1);
}

LogicalResult SourceBinaryExpressionOp::verify() {
  if (getOperatorKind() == BinaryOperator::LogicalEquivalence)
    return emitOpError(
        "original default operator has no VPI expression encoding");
  if ((*this)->getParentOfType<LetTemplateOp>())
    return letsource::verifyExpression<
        LetTemplateOp, LetFormalReferenceOp, SourceUnaryExpressionOp,
        SourceBinaryExpressionOp, SourceConditionalExpressionOp,
        SourceConcatenationOp>(*this, 2);
  return sourceparameter::verifyValueExpression<
      SourceValueDefaultOp, SourceClassParameterActualOp,
      SourceUnaryExpressionOp, SourceBinaryExpressionOp,
      SourceConditionalExpressionOp, SourceParameterReferenceOp,
      IntegerLiteralOp, RealLiteralOp, SourceParameterActualOp>(*this, 2);
}

LogicalResult SourceConditionalExpressionOp::verify() {
  if ((*this)->getParentOfType<LetTemplateOp>())
    return letsource::verifyExpression<
        LetTemplateOp, LetFormalReferenceOp, SourceUnaryExpressionOp,
        SourceBinaryExpressionOp, SourceConditionalExpressionOp,
        SourceConcatenationOp>(*this, 3);
  return sourceparameter::verifyValueExpression<
      SourceValueDefaultOp, SourceClassParameterActualOp,
      SourceUnaryExpressionOp, SourceBinaryExpressionOp,
      SourceConditionalExpressionOp, SourceParameterReferenceOp,
      IntegerLiteralOp, RealLiteralOp, SourceParameterActualOp>(*this, 3);
}

LogicalResult SourceConcatenationOp::verify() {
  return letsource::verifyExpression<
      LetTemplateOp, LetFormalReferenceOp, SourceUnaryExpressionOp,
      SourceBinaryExpressionOp, SourceConditionalExpressionOp,
      SourceConcatenationOp>(*this, getReplicated() ? 2 : 1, true);
}

LogicalResult SourceTypeDefaultOp::verify() {
  if (failed(sourceparameter::verifyUniqueOriginalDefault<
             SourceValueDefaultOp, SourceTypeDefaultOp,
             SourceTypeReferenceDefaultOp, SourceUnsupportedDefaultOp>(*this)))
    return failure();
  if (failed(sourceparameter::verifyDefaultOwner<
             SourceTypeParameterSymbolOp, TypeParameterSymbolOp,
             SourceClassParameterActualOp, SourceParameterActualOp>(*this)))
    return failure();
  bool unresolved = false;
  getSemanticType().walk([&](Type type) {
    unresolved |=
        isa<ErrorType, UntypedType, UnboundedType, TypeReferenceType>(type);
  });
  if (unresolved)
    return emitOpError(
        "concrete source default cannot contain an unresolved type");
  return success();
}

LogicalResult SourceTypeReferenceDefaultOp::verify() {
  if (failed(sourceparameter::verifyUniqueOriginalDefault<
             SourceValueDefaultOp, SourceTypeDefaultOp,
             SourceTypeReferenceDefaultOp, SourceUnsupportedDefaultOp>(*this)))
    return failure();
  if ((*this)->hasAttr("semantic_type"))
    return emitOpError("unbound source default cannot carry an effective type");
  return sourceparameter::verifyDefaultOwner<
      SourceTypeParameterSymbolOp, TypeParameterSymbolOp,
      SourceClassParameterActualOp, SourceParameterActualOp>(*this);
}

LogicalResult
SourceTypeReferenceDefaultOp::verifySymbolUses(SymbolTableCollection &symbols) {
  if ((*this)->getParentOfType<SourceParameterActualOp>())
    return sourceparameter::verifyInstanceActualLeaf<SourceParameterActualOp,
                                                     TypeParameterSymbolOp>(
        *this, symbols);

  return sourceparameter::verifyTypeReference<SourceClassParameterActualOp,
                                              SourceTypeParameterSymbolOp,
                                              TypeParameterSymbolOp>(*this,
                                                                     symbols);
}

LogicalResult SourceUnsupportedDefaultOp::verify() {
  if (failed(sourceparameter::verifyUniqueOriginalDefault<
             SourceValueDefaultOp, SourceTypeDefaultOp,
             SourceTypeReferenceDefaultOp, SourceUnsupportedDefaultOp>(*this)))
    return failure();
  if ((*this)->hasAttr("semantic_type"))
    return emitOpError("unbound source default cannot carry an effective type");
  if (failed(sourceparameter::verifyDefaultOwner<
             SourceTypeParameterSymbolOp, TypeParameterSymbolOp,
             SourceValueParameterSymbolOp, ParameterSymbolOp>(*this)))
    return failure();
  if (getSyntax().empty() || getReason().empty())
    return emitOpError(
        "unsupported default requires source syntax and a reason");
  return success();
}

LogicalResult InsideExpressionOp::verify() {
  if (getItemCount() == 0)
    return emitOpError("inside set must contain at least one item");
  uint64_t expected = 1;
  if (failed(addInventory(*this, getItemCount(), expected, "inside item")))
    return failure();
  if (astBodySize(*this) != expected)
    return emitOpError("malformed inside item inventory");
  return success();
}

LogicalResult ValueRangeExpressionOp::verify() {
  if (astBodySize(*this) != 2)
    return emitOpError("value range must contain exactly two endpoints");
  return success();
}

LogicalResult StructurePatternOp::verify() {
  if (getFieldOrdinals().size() != astBodySize(*this))
    return emitOpError("field_ordinals must contain one entry per pattern");
  llvm::SmallDenseSet<int64_t> ordinals;
  for (int64_t ordinal : getFieldOrdinals())
    if (ordinal < 0 || !ordinals.insert(ordinal).second)
      return emitOpError(
          "structure pattern field ordinals must be nonnegative and unique");
  return success();
}

LogicalResult VariablePatternOp::verify() {
  if (getReferencedPath().empty())
    return emitOpError("pattern variable must have a resolved binding path");
  if (getFieldOrdinalAttr() || getPackedOffsetAttr())
    return emitOpError("pattern variable cannot carry field metadata");
  if (astBodySize(*this) != 0)
    return emitOpError("pattern variable cannot contain nested patterns");
  return success();
}

LogicalResult TaggedPatternOp::verify() {
  if (getReferencedPath().empty())
    return emitOpError("tagged pattern must have a resolved member path");
  auto ordinal = getFieldOrdinalAttr();
  auto offset = getPackedOffsetAttr();
  if (!ordinal || ordinal.getValue().isNegative())
    return emitOpError("tagged pattern must have a nonnegative field ordinal");
  if (!offset || offset.getValue().isNegative())
    return emitOpError("tagged pattern must have a nonnegative packed offset");
  if (astBodySize(*this) > 1)
    return emitOpError("tagged pattern can contain at most one nested pattern");
  return success();
}

} // namespace talos::slangir
