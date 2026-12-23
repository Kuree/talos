//===- PrepareCoverageFunctional.cpp - Functional coverage ----------------===//
//
// CoveragePreparation's functional coverage: each covergroup declaration's
// type, sampling event, formals, items and options, the expressions they
// evaluate, and the functional records once every covergroup is prepared.
//
//===----------------------------------------------------------------------===//

#include "CoveragePreparation.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "talos/Runtime/StableHash.h"

#include "Detail.h"
#include "LowerUnit.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallBitVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace mlir;

namespace talos {

// Functional container schemas record the runtime associative key kind.
static_assert(
    static_cast<uint32_t>(coverage::FunctionalContainerKeyKind::Unsigned) ==
    static_cast<uint32_t>(sim::AssocKeyKind::Unsigned));
static_assert(
    static_cast<uint32_t>(coverage::FunctionalContainerKeyKind::Signed) ==
    static_cast<uint32_t>(sim::AssocKeyKind::Signed));
static_assert(
    static_cast<uint32_t>(coverage::FunctionalContainerKeyKind::String) ==
    static_cast<uint32_t>(sim::AssocKeyKind::String));
static_assert(
    static_cast<uint32_t>(coverage::FunctionalContainerKeyKind::Class) ==
    static_cast<uint32_t>(sim::AssocKeyKind::Class));
static_assert(
    static_cast<uint32_t>(coverage::FunctionalContainerKeyKind::Process) ==
    static_cast<uint32_t>(sim::AssocKeyKind::Process));
static_assert(
    static_cast<uint32_t>(coverage::FunctionalContainerKeyKind::Wildcard) ==
    static_cast<uint32_t>(sim::AssocKeyKind::Wildcard));
static_assert(
    static_cast<uint32_t>(coverage::FunctionalContainerKeyKind::Element) ==
    static_cast<uint32_t>(sim::AssocKeyKind::Element));

namespace {

static Type getCoverageSetElementType(Type type) {
  if (!type)
    return {};
  if (auto array = dyn_cast<ir::RangedPackedArrayType>(type))
    return array.getElementType();
  if (auto array = dyn_cast<ir::RangedUnpackedArrayType>(type))
    return array.getElementType();
  if (auto array = dyn_cast<ir::PackedArrayType>(type))
    return array.getElementType();
  if (auto array = dyn_cast<ir::UnpackedArrayType>(type))
    return array.getElementType();
  if (auto array = dyn_cast<ir::DynArrayType>(type))
    return array.getElementType();
  if (auto queue = dyn_cast<ir::QueueType>(type))
    return queue.getElementType();
  return {};
}

static void appendFunctionalSemantics(llvm::raw_ostream &stream,
                                      Operation *operation) {
  stream << operation->getName() << '{';
  for (NamedAttribute named : operation->getAttrs()) {
    StringRef name = named.getName().strref();
    // Coverage metadata is derived by preparation; an identity must not
    // change when that metadata or its attribute names do.
    if (name == "node_id" || name == "sym_name" ||
        name == "referenced_symbol" || name == "source_range" ||
        name == "original_source_range" || name == "macro_expansion_stack" ||
        name.starts_with("coverage."))
      continue;
    stream << name << '=';
    named.getValue().print(stream);
    stream << ';';
  }
  stream << '}';
  for (Operation *child : simlowering::getChildren(operation))
    appendFunctionalSemantics(stream, child);
}

} // namespace

Operation *peelFunctionalValueCast(Operation *expression,
                                   uint64_t effectiveWidth, Type effectiveType,
                                   bool isToleranceCenter) {
  const bool pointIsReal =
      effectiveType && isa<Float32Type, Float64Type>(effectiveType);

  auto conversion = dyn_cast<ir::SVConversionExpressionOp>(expression);
  BoolAttr implicit = expression->getAttrOfType<BoolAttr>("is_implicit");
  if (!conversion || !implicit || !implicit.getValue())
    return expression;
  FailureOr<Type> normalized =
      simlowering::queryNormalizedSemanticType(expression);
  std::optional<unsigned> width =
      succeeded(normalized) ? sim::getPackedWidth(*normalized) : std::nullopt;
  SmallVector<Operation *> children = simlowering::getChildren(conversion);
  if (children.size() != 1)
    return expression;
  // Slang materializes the 19.5.7 cast to the effective
  // coverpoint type as the outer child of the bins/range
  // node. Inventory its input so runtime resolution can
  // diagnose lossy values and clip partially representable
  // ranges. Any inner expression-context conversion stays
  // intact and remains part of b's original value.
  if (width && *width == effectiveWidth)
    return children.front();
  if (pointIsReal && succeeded(normalized) && *normalized == effectiveType) {
    auto source = simlowering::queryNormalizedSemanticType(children.front());
    // The tolerance takes the type of the first operand (11.4.13), so the cast
    // of an integral one to a real type comes first: it has no loss to report,
    // and [5+/-0.5] keeps its tolerance as it does in an inside expression.
    if (succeeded(source) &&
        (isa<Float32Type, Float64Type>(*source) ||
         (!isToleranceCenter && sim::getPackedWidth(*source))))
      return children.front();
  }
  return expression;
}

coverage::Digest functionalSemanticDigest(Operation *operation) {
  std::string semantics;
  llvm::raw_string_ostream stream(semantics);
  appendFunctionalSemantics(stream, operation);
  return coverage::sha256(reinterpret_cast<const uint8_t *>(semantics.data()),
                          semantics.size());
}

uint64_t stableFunctionalEntityID(StringRef kind, uint64_t owner,
                                  Operation *operation) {
  std::string identity = simlowering::functionalSemanticIdentity(operation);
  uint64_t hash = appendText(TALOS_STABLE_HASH_OFFSET_BASIS, kind);
  hash = talos_stable_hash_append_uint_le(hash, owner, 8);
  hash = appendText(hash, identity);
  hash &= static_cast<uint64_t>(INT64_MAX);
  return hash ? hash : uint64_t{1};
}

uint64_t stableFunctionalExpressionID(
    uint64_t owner, coverage::FunctionalExpressionOwnerKind ownerKind,
    coverage::FunctionalExpressionRole role, uint32_t ownerOrdinal,
    uint32_t ownerSubordinal, Operation *operation,
    const coverage::Digest &semanticDigest, ArrayRef<PrefixMap> prefixMaps) {
  uint64_t hash =
      appendText(TALOS_STABLE_HASH_OFFSET_BASIS, "functional.expression");
  hash = talos_stable_hash_append_uint_le(hash, owner, 8);
  hash = talos_stable_hash_append_uint_le(hash,
                                          static_cast<uint32_t>(ownerKind), 4);
  hash = talos_stable_hash_append_uint_le(hash, static_cast<uint32_t>(role), 4);
  hash = talos_stable_hash_append_uint_le(hash, ownerOrdinal, 4);
  hash = talos_stable_hash_append_uint_le(hash, ownerSubordinal, 4);
  if (std::optional<SourceInfo> source = getSourceInfo(operation)) {
    hash = appendSourceRange(hash, source->expanded, prefixMaps);
    hash = appendOptionalSourceRange(hash, source->original, prefixMaps);
    for (const MacroFrame &frame : source->macroFrames) {
      hash = appendText(hash, frame.name);
      hash = appendOptionalSourceRange(hash, frame.definition, prefixMaps);
      hash = appendOptionalSourceRange(hash, frame.invocation, prefixMaps);
    }
  }
  for (uint8_t byte : semanticDigest)
    hash = talos_stable_hash_append_uint_le(hash, byte, 1);
  hash &= static_cast<uint64_t>(INT64_MAX);
  return hash ? hash : uint64_t{1};
}

CoveragePreparation::EnumIdentity
CoveragePreparation::enumIdentity(Operation *owner, Type type) {
  return {type, owner->getAttr(simlowering::vpiSourceTypeIdentityAttrName)};
}

std::string CoveragePreparation::reportName(StringRef explicitName,
                                            StringRef hierarchy) {
  if (!explicitName.empty())
    return explicitName.str();
  size_t separator = hierarchy.find_last_of(".:");
  return hierarchy.drop_front(separator == StringRef::npos ? 0 : separator + 1)
      .str();
}

void CoveragePreparation::indexFunctionalSources() {
  if (auto version = cov::get<cov::LanguageVersion>(module)) {
    uint64_t value = version.getValue().getZExtValue();
    if (value != 2017 && value != 2023) {
      module.emitError("functional coverage requires IEEE language version "
                       "2017 or 2023");
      signalPassFailure();
      return;
    }
    languageVersion = static_cast<uint32_t>(value);
  }
  hasFunctionalIncludes = llvm::any_of(
      coverageConfiguration->includes,
      [](const CoverageRule &rule) { return rule.metrics.test(2); });
  sim::forEachDesignOp(module, [&](sim::SimClassDeclOp declaration) {
    runtimeClassIDs.try_emplace(declaration.getSymNameAttr(),
                                declaration.getId());
  });
  module.walk([&](sim::SimCovergroupDeclOp declaration) {
    covergroupTypeIDs.try_emplace(declaration.getSymNameAttr(),
                                  declaration.getSchemaType());
  });
  module.walk([&](ir::SVCovergroupTypeOp covergroup) {
    auto handle =
        dyn_cast<ir::CovergroupHandleType>(covergroup.getSemanticType());
    if (!handle)
      return;
    StringAttr symbol =
        simlowering::getSimulationCovergroupSymbol(handle.getCovergroupName());
    semanticCovergroups.try_emplace(symbol.getValue(), covergroup);
  });
  // Enumerators can be imported directly into their lexical scope, without
  // an enum-type AST wrapper. Display names can coincide across compilation
  // units, so use the exact source type identity when it is available.
  module.walk([&](ir::SVEnumValueSymbolOp enumerator) {
    auto type = enumerator->getAttrOfType<TypeAttr>("semantic_type");
    if (!type || !isa<ir::EnumType>(type.getValue()))
      return;
    auto &members = enumDeclarations[enumIdentity(enumerator, type.getValue())];
    if (llvm::none_of(members, [&](auto member) {
          return simlowering::getDebugName(member) ==
                 simlowering::getDebugName(enumerator);
        }))
      members.push_back(enumerator);
  });
}

LogicalResult CoveragePreparation::addFunctionalExpression(
    Operation *expression, uint64_t owner,
    coverage::FunctionalExpressionOwnerKind ownerKind,
    coverage::FunctionalExpressionRole role,
    coverage::FunctionalExpressionEvaluationPhase phase, uint32_t ownerOrdinal,
    uint32_t ownerSubordinal,
    std::optional<coverage::FunctionalExpressionResultKind> forcedResult,
    std::optional<uint32_t> forcedBitWidth,
    std::optional<coverage::CoverageSignedness> forcedSignedness,
    uint32_t expressionFlags) {
  coverage::Digest semanticDigest = functionalSemanticDigest(expression);
  const uint64_t expressionID = stableFunctionalExpressionID(
      owner, ownerKind, role, ownerOrdinal, ownerSubordinal, expression,
      semanticDigest, prefixMaps);
  auto [previous, inserted] =
      expressionOwners.try_emplace(expressionID, expression);
  if (!inserted)
    return expression->emitError(
               "functional coverage expression ID collision with ")
           << previous->second->getLoc();

  coverage::FunctionalExpression descriptor;
  descriptor.id = expressionID;
  descriptor.owner = owner;
  descriptor.ownerKind = ownerKind;
  descriptor.role = role;
  descriptor.flags = expressionFlags;
  descriptor.semanticDigest = semanticDigest;
  descriptor.ownerOrdinal = ownerOrdinal;
  descriptor.ownerSubordinal = ownerSubordinal;
  descriptor.evaluationPhase = phase;
  switch (phase) {
  case coverage::FunctionalExpressionEvaluationPhase::Sample:
    descriptor.resultOrdinal = sampleResultOrdinal++;
    break;
  case coverage::FunctionalExpressionEvaluationPhase::Option:
    descriptor.resultOrdinal = optionResultOrdinal++;
    break;
  case coverage::FunctionalExpressionEvaluationPhase::Event:
    descriptor.resultOrdinal = eventResultOrdinal++;
    break;
  default:
    descriptor.resultOrdinal = constructorResultOrdinal++;
    break;
  }
  if (forcedResult) {
    descriptor.resultKind = *forcedResult;
    descriptor.signedness = coverage::CoverageSignedness::NotApplicable;
    if (*forcedResult == coverage::FunctionalExpressionResultKind::Set) {
      FailureOr<Type> normalized =
          simlowering::queryNormalizedSemanticType(expression);
      Type element;
      if (succeeded(normalized)) {
        if (auto packed = dyn_cast<sim::PackedArrayType>(*normalized))
          element = packed.getElementType();
        else if (auto fixed = dyn_cast<sim::UnpackedArrayType>(*normalized))
          element = fixed.getElementType();
        else if (auto dynamic = dyn_cast<sim::DynamicArrayType>(*normalized))
          element = dynamic.getElementType();
        else if (auto queue = dyn_cast<sim::QueueType>(*normalized))
          element = queue.getElementType();
      }
      if (auto real = dyn_cast<FloatType>(element)) {
        if (real.getWidth() != 32 && real.getWidth() != 64)
          return expression->emitError(
              "functional coverage set expression has an unsupported "
              "real element type");
        descriptor.bitWidth = real.getWidth();
      } else {
        std::optional<unsigned> width = sim::getPackedWidth(element);
        auto semanticType =
            expression->getAttrOfType<TypeAttr>("semantic_type");
        Type semanticElement =
            semanticType ? getCoverageSetElementType(semanticType.getValue())
                         : Type{};
        if (!width || !*width || *width > UINT32_MAX || !semanticElement)
          return expression->emitError(
              "functional coverage set expression does not have a "
              "supported element type");
        descriptor.bitWidth = static_cast<uint32_t>(*width);
        descriptor.signedness =
            simlowering::isSignedSemanticType(semanticElement)
                ? coverage::CoverageSignedness::Signed
                : coverage::CoverageSignedness::Unsigned;
        if (isa<sim::LogicType>(sim::getPackedScalarType(element)))
          descriptor.flags |= coverage::FunctionalExpressionSetElementFourState;
      }
    }
  } else {
    FailureOr<Type> normalized =
        simlowering::getNormalizedSemanticType(expression);
    if (failed(normalized))
      return failure();
    if (isa<sim::StringType>(*normalized)) {
      descriptor.resultKind = coverage::FunctionalExpressionResultKind::String;
      descriptor.signedness = coverage::CoverageSignedness::NotApplicable;
    } else if (isa<Float32Type, Float64Type>(*normalized)) {
      descriptor.resultKind =
          (*normalized).isF32()
              ? coverage::FunctionalExpressionResultKind::ShortReal
              : coverage::FunctionalExpressionResultKind::Real;
      descriptor.signedness = coverage::CoverageSignedness::NotApplicable;
    } else {
      std::optional<unsigned> width = sim::getPackedWidth(*normalized);
      if (!width || !*width || *width > UINT32_MAX)
        return expression->emitError(
            "functional coverage expression does not have a "
            "supported integral, real, or string result type");
      descriptor.resultKind =
          coverage::FunctionalExpressionResultKind::Integral;
      descriptor.bitWidth = static_cast<uint32_t>(*width);
      auto signedAttr = expression->getAttrOfType<BoolAttr>("is_signed");
      auto semanticType = expression->getAttrOfType<TypeAttr>("semantic_type");
      descriptor.signedness =
          (signedAttr ? signedAttr.getValue()
                      : semanticType && simlowering::isSignedSemanticType(
                                            semanticType.getValue()))
              ? coverage::CoverageSignedness::Signed
              : coverage::CoverageSignedness::Unsigned;
    }
  }
  if (forcedBitWidth || forcedSignedness) {
    if (!forcedBitWidth || !*forcedBitWidth || !forcedSignedness ||
        (descriptor.resultKind ==
                 coverage::FunctionalExpressionResultKind::Aggregate
             ? *forcedSignedness != coverage::CoverageSignedness::NotApplicable
             : *forcedSignedness ==
                       coverage::CoverageSignedness::NotApplicable ||
                   descriptor.resultKind !=
                       coverage::FunctionalExpressionResultKind::Integral))
      return expression->emitError(
          "functional expression has an invalid forced "
          "result type");
    descriptor.bitWidth = *forcedBitWidth;
    descriptor.signedness = *forcedSignedness;
  }
  if (role == coverage::FunctionalExpressionRole::CoverpointSample &&
      descriptor.resultKind ==
          coverage::FunctionalExpressionResultKind::Integral) {
    auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
    if (type && simlowering::isFourStateSemanticType(type.getValue()))
      descriptor.flags |= coverage::FunctionalExpressionCoverpointFourState;
  }
  schema.functionalExpressions.push_back(descriptor);
  cov::set<cov::FunctionalExpressionId>(
      expression,
      IntegerAttr::get(IntegerType::get(&getContext(), 64), expressionID));
  cov::set<cov::FunctionalExpressionOrdinal>(
      expression, IntegerAttr::get(IntegerType::get(&getContext(), 32),
                                   descriptor.resultOrdinal));
  cov::set<cov::FunctionalExpressionKind>(
      expression,
      IntegerAttr::get(IntegerType::get(&getContext(), 32),
                       static_cast<uint32_t>(descriptor.resultKind)));
  cov::set<cov::FunctionalExpressionBitWidth>(
      expression, IntegerAttr::get(IntegerType::get(&getContext(), 32),
                                   descriptor.bitWidth));
  cov::set<cov::FunctionalExpressionSignedness>(
      expression,
      IntegerAttr::get(IntegerType::get(&getContext(), 32),
                       static_cast<uint32_t>(descriptor.signedness)));
  cov::set<cov::FunctionalExpressionPhase>(
      expression,
      IntegerAttr::get(IntegerType::get(&getContext(), 32),
                       static_cast<uint32_t>(descriptor.evaluationPhase)));
  cov::set<cov::FunctionalExpressionRole>(
      expression, IntegerAttr::get(IntegerType::get(&getContext(), 32),
                                   static_cast<uint32_t>(descriptor.role)));
  return success();
}

LogicalResult CoveragePreparation::addFunctionalUpperBound(
    ir::SVValueRangeExpressionOp range, Operation *lower, Operation *upper,
    uint64_t valueSet, uint32_t atomOrdinal) {
  std::optional<coverage::FunctionalExpressionResultKind> resultKind;
  std::optional<uint32_t> bitWidth;
  std::optional<coverage::CoverageSignedness> signedness;
  if (range.getRangeKind() != ir::SVValueRangeKind::Simple) {
    resultKind = static_cast<coverage::FunctionalExpressionResultKind>(
        cov::get<cov::FunctionalExpressionKind>(lower)
            .getValue()
            .getZExtValue());
    if (*resultKind == coverage::FunctionalExpressionResultKind::Integral) {
      bitWidth = static_cast<uint32_t>(
          cov::get<cov::FunctionalExpressionBitWidth>(lower)
              .getValue()
              .getZExtValue());
      signedness = static_cast<coverage::CoverageSignedness>(
          cov::get<cov::FunctionalExpressionSignedness>(lower)
              .getValue()
              .getZExtValue());
    }
  }
  return addFunctionalExpression(
      upper, valueSet, coverage::FunctionalExpressionOwnerKind::ValueSet,
      coverage::FunctionalExpressionRole::ValueAtomUpper,
      coverage::FunctionalExpressionEvaluationPhase::Constructor, atomOrdinal,
      0, resultKind, bitWidth, signedness);
}

LogicalResult CoveragePreparation::addFunctionalOption(
    ir::SVCoverageOptionOp option, uint64_t owner,
    coverage::FunctionalConfigurationOptionOwnerKind ownerKind,
    ir::SVCoverageOptionOwnerKind expectedOwnerKind) {
  std::optional<coverage::FunctionalConfigurationOptionKind> optionKind;
  switch (option.getOptionKind()) {
  case ir::SVCoverageOptionKind::Name:
    optionKind = coverage::FunctionalConfigurationOptionKind::Name;
    break;
  case ir::SVCoverageOptionKind::Comment:
    optionKind = coverage::FunctionalConfigurationOptionKind::Comment;
    break;
  case ir::SVCoverageOptionKind::Weight:
    optionKind = coverage::FunctionalConfigurationOptionKind::Weight;
    break;
  case ir::SVCoverageOptionKind::Goal:
    optionKind = coverage::FunctionalConfigurationOptionKind::Goal;
    break;
  case ir::SVCoverageOptionKind::AtLeast:
    optionKind = coverage::FunctionalConfigurationOptionKind::AtLeast;
    break;
  case ir::SVCoverageOptionKind::AutoBinMax:
    optionKind = coverage::FunctionalConfigurationOptionKind::AutoBinMax;
    break;
  case ir::SVCoverageOptionKind::CrossNumPrintMissing:
    optionKind =
        coverage::FunctionalConfigurationOptionKind::CrossNumPrintMissing;
    break;
  case ir::SVCoverageOptionKind::DetectOverlap:
    optionKind = coverage::FunctionalConfigurationOptionKind::DetectOverlap;
    break;
  case ir::SVCoverageOptionKind::PerInstance:
    optionKind = coverage::FunctionalConfigurationOptionKind::PerInstance;
    break;
  case ir::SVCoverageOptionKind::GetInstCoverage:
    optionKind = coverage::FunctionalConfigurationOptionKind::GetInstCoverage;
    break;
  case ir::SVCoverageOptionKind::MergeInstances:
    optionKind = coverage::FunctionalConfigurationOptionKind::MergeInstances;
    break;
  case ir::SVCoverageOptionKind::DistributeFirst:
    optionKind = coverage::FunctionalConfigurationOptionKind::DistributeFirst;
    break;
  case ir::SVCoverageOptionKind::CrossRetainAutoBins:
    optionKind =
        coverage::FunctionalConfigurationOptionKind::CrossRetainAutoBins;
    break;
  case ir::SVCoverageOptionKind::RealInterval:
    optionKind = coverage::FunctionalConfigurationOptionKind::RealInterval;
    break;
  case ir::SVCoverageOptionKind::Strobe:
    optionKind = coverage::FunctionalConfigurationOptionKind::Strobe;
    break;
  }
  SmallVector<Operation *> children = simlowering::getChildren(option);
  // A definition cannot assign the same owner/scope/option twice.
  // Use that semantic key for stable identity; resultOrdinal still
  // preserves definition order for construction-time evaluation.
  const uint32_t planOrdinal =
      optionKind ? static_cast<uint32_t>(*optionKind) : 0;
  const auto expressionOwnerKind =
      ownerKind == coverage::FunctionalConfigurationOptionOwnerKind::Group
          ? coverage::FunctionalExpressionOwnerKind::Type
          : coverage::FunctionalExpressionOwnerKind::Item;
  const coverage::FunctionalOptionScopeKind scope =
      option.getScopeKind() == ir::SVCoverageOptionScopeKind::Type
          ? coverage::FunctionalOptionScopeKind::Type
          : coverage::FunctionalOptionScopeKind::Instance;
  const std::optional<coverage::FunctionalExpressionResultKind> forcedResult =
      optionKind &&
              llvm::is_contained(
                  {coverage::FunctionalConfigurationOptionKind::DetectOverlap,
                   coverage::FunctionalConfigurationOptionKind::PerInstance,
                   coverage::FunctionalConfigurationOptionKind::GetInstCoverage,
                   coverage::FunctionalConfigurationOptionKind::MergeInstances,
                   coverage::FunctionalConfigurationOptionKind::DistributeFirst,
                   coverage::FunctionalConfigurationOptionKind::Strobe,
                   coverage::FunctionalConfigurationOptionKind::
                       CrossRetainAutoBins},
                  *optionKind)
          ? std::optional(coverage::FunctionalExpressionResultKind::Boolean)
          : std::nullopt;
  if (!optionKind || option.getOwnerKind() != expectedOwnerKind ||
      children.size() != 1 ||
      failed(addFunctionalExpression(
          children.front(), owner, expressionOwnerKind,
          coverage::FunctionalExpressionRole::OptionRHS,
          coverage::FunctionalExpressionEvaluationPhase::Option, planOrdinal,
          static_cast<uint32_t>(scope), forcedResult)))
    return option.emitError("cannot build the typed functional option plan");

  const uint64_t expressionID =
      cov::get<cov::FunctionalExpressionId>(children.front())
          .getValue()
          .getZExtValue();
  schema.functionalOptionPlans.push_back(
      {owner, expressionID, ownerKind, scope, *optionKind, planOrdinal, 0});
  return success();
}

LogicalResult CoveragePreparation::inventoryFunctionalBinSource(
    Operation *sourceOwner, uint64_t binID, StringRef hierarchy) {
  std::optional<SourceInfo> source = getSourceInfo(sourceOwner);
  std::string storedPath;
  if (source) {
    auto persistRange = [&](coverage::FunctionalSourceRole role,
                            uint32_t ordinal, const SourceRange &range,
                            StringRef macroName = {}) {
      FailureOr<uint64_t> file = internFile(range.startFile);
      FailureOr<uint64_t> endFile = internFile(range.endFile);
      if (failed(file) || failed(endFile))
        return failure();
      schema.functionalSourceRanges.push_back(
          {binID, role, ordinal, *file, *endFile,
           macroName.empty() ? range.macroName : macroName.str(),
           range.startLine, range.startColumn, range.endLine, range.endColumn,
           0});
      return success();
    };
    if (failed(parseDirectiveRange(source->expanded)) ||
        failed(persistRange(coverage::FunctionalSourceRole::Expanded, 0,
                            source->expanded)) ||
        (source->original &&
         (failed(parseDirectiveRange(*source->original)) ||
          failed(persistRange(coverage::FunctionalSourceRole::Original, 0,
                              *source->original)))) ||
        llvm::any_of(
            llvm::enumerate(source->macroFrames), [&](auto indexedFrame) {
              const MacroFrame &frame = indexedFrame.value();
              uint32_t ordinal = indexedFrame.index();
              return (frame.definition &&
                      (failed(parseDirectiveRange(*frame.definition)) ||
                       failed(persistRange(
                           coverage::FunctionalSourceRole::MacroDefinition,
                           ordinal, *frame.definition, frame.name)))) ||
                     (frame.invocation &&
                      (failed(parseDirectiveRange(*frame.invocation)) ||
                       failed(persistRange(
                           coverage::FunctionalSourceRole::MacroInvocation,
                           ordinal, *frame.invocation, frame.name))));
            }))
      return failure();
    storedPath = applyPrefixMaps(source->expanded.startFile, prefixMaps);
  }
  const bool included =
      !hasFunctionalIncludes ||
      llvm::any_of(coverageConfiguration->includes,
                   [&](const CoverageRule &rule) {
                     return (!rule.file || source) &&
                            matchesRule(rule, 2, storedPath, hierarchy);
                   });
  const CoverageRule *excludingRule = nullptr;
  for (const CoverageRule &rule : coverageConfiguration->excludes)
    if ((!rule.file || source) && matchesRule(rule, 2, storedPath, hierarchy)) {
      excludingRule = &rule;
      break;
    }
  std::optional<StringRef> sourceReason;
  if (source) {
    sourceReason = directiveReason(directiveFiles, 2, source->expanded);
    if (!sourceReason && source->original)
      sourceReason = directiveReason(directiveFiles, 2, *source->original);
    for (const MacroFrame &frame : source->macroFrames) {
      if (!sourceReason && frame.definition)
        sourceReason = directiveReason(directiveFiles, 2, *frame.definition);
      if (!sourceReason && frame.invocation)
        sourceReason = directiveReason(directiveFiles, 2, *frame.invocation);
    }
  }
  if (!included || excludingRule || sourceReason) {
    StringRef reason =
        sourceReason    ? *sourceReason
        : excludingRule ? StringRef(excludingRule->reason)
                        : StringRef("not selected by coverage include rules");
    schema.exclusions.push_back(
        {binID, coverage::MetricKind::Functional, reason.str(), 0});
  }
  return success();
}

void CoveragePreparation::registerCovergroupType(
    llvm::function_ref<uint64_t(StringRef)> resolveScope) {
  typeID = declaration.getSchemaType();
  auto [typeOwner, insertedType] =
      typeOwners.try_emplace(typeID, declaration.getOperation());
  if (!insertedType) {
    declaration.emitError("functional coverage type ID collision")
        << " with " << typeOwner->second->getLoc();
    signalPassFailure();
    return;
  }
  auto source = semanticCovergroups.find(declaration.getSymName());
  if (source == semanticCovergroups.end()) {
    declaration.emitError(
        "has no semantic source for its embedded coverage schema");
    signalPassFailure();
    return;
  }
  semanticCovergroup = source->second;
  if (typeID != simlowering::stableFunctionalTypeID(semanticCovergroup)) {
    declaration.emitError(
        "schema type ID does not match its semantic covergroup");
    signalPassFailure();
    return;
  }
  typeHierarchy =
      simlowering::getDisplayHierarchyName(semanticCovergroup).str();
  if (typeHierarchy.empty())
    typeHierarchy = semanticCovergroup.getSymName().str();
  if (auto owner = semanticCovergroup->getParentOfType<ir::SVClassTypeOp>())
    for (Operation *member : simlowering::getChildren(owner)) {
      auto property = dyn_cast<ir::SVClassPropertySymbolOp>(member);
      if (property &&
          property.getSemanticType() == semanticCovergroup.getSemanticType()) {
        StringRef propertyHierarchy =
            simlowering::getDisplayHierarchyName(property);
        if (!propertyHierarchy.empty()) {
          typeHierarchy = propertyHierarchy.str();
          break;
        }
      }
    }
  uint64_t scope = resolveScope(typeHierarchy);
  if (!scope) {
    declaration.emitError(
        "cannot resolve an enclosing functional coverage scope");
    signalPassFailure();
    return;
  }
  // An embedded covergroup declares an anonymous type and an instance
  // variable (IEEE 1800-2023 19.4); reports name the type after that
  // variable, the last component of its hierarchy.
  schema.functionalTypes.push_back(
      {typeID, scope,
       reportName(declaration.getDebugName().value_or(""), typeHierarchy), 0,
       languageVersion, typeHierarchy});
  if (auto base = declaration.getBaseAttr()) {
    schema.functionalTypes.back().base =
        covergroupTypeIDs.lookup(base.getRootReference());
    if (!schema.functionalTypes.back().base) {
      declaration.emitError("cannot resolve base covergroup schema type");
      signalPassFailure();
      return;
    }
  }
}

void CoveragePreparation::inventorySamplingEvent() {
  if (semanticCovergroup.getCoverageEventKind() ==
      ir::SVCoverageEventKind::Clocking) {
    Operation *control = nullptr;
    for (Operation *child : simlowering::getChildren(semanticCovergroup))
      if (isa<ir::SVSignalEventControlOp, ir::SVEventListControlOp>(child)) {
        control = child;
        break;
      }
    SmallVector<ir::SVSignalEventControlOp> events;
    if (auto event = dyn_cast_or_null<ir::SVSignalEventControlOp>(control))
      events.push_back(event);
    else if (control)
      for (Operation *child : simlowering::getChildren(control))
        if (auto event = dyn_cast<ir::SVSignalEventControlOp>(child))
          events.push_back(event);
    for (auto [ordinal, event] : llvm::enumerate(events))
      if (failed(addFunctionalExpression(
              event, typeID, coverage::FunctionalExpressionOwnerKind::Type,
              coverage::FunctionalExpressionRole::SamplingEvent,
              coverage::FunctionalExpressionEvaluationPhase::Event,
              static_cast<uint32_t>(ordinal), 0,
              coverage::FunctionalExpressionResultKind::Boolean))) {
        event.emitError("cannot inventory the typed clocking coverage event");
        signalPassFailure();
        return;
      }
  } else if (semanticCovergroup.getCoverageEventKind() ==
             ir::SVCoverageEventKind::Block) {
    ir::SVBlockEventListControlOp control;
    for (Operation *child : simlowering::getChildren(semanticCovergroup))
      if ((control = dyn_cast<ir::SVBlockEventListControlOp>(child)))
        break;
    if (!control) {
      semanticCovergroup.emitError(
          "block-event covergroup has no typed event control");
      signalPassFailure();
      return;
    }
    SmallVector<Operation *> targets = simlowering::getChildren(control);
    ArrayAttr kinds = control.getEventKinds();
    if (targets.size() != kinds.size()) {
      control.emitError("block-event target and kind counts differ");
      signalPassFailure();
      return;
    }
    for (auto [ordinal, target] : llvm::enumerate(targets)) {
      auto kind = cast<ir::SVCoverageBlockEventKindAttr>(kinds[ordinal]);
      uint32_t flags = coverage::FunctionalExpressionSamplingEventBlock;
      if (kind.getValue() == ir::SVCoverageBlockEventKind::End)
        flags |= coverage::FunctionalExpressionSamplingEventEnd;
      if (failed(addFunctionalExpression(
              target, typeID, coverage::FunctionalExpressionOwnerKind::Type,
              coverage::FunctionalExpressionRole::SamplingEvent,
              coverage::FunctionalExpressionEvaluationPhase::Event,
              static_cast<uint32_t>(ordinal), 0,
              coverage::FunctionalExpressionResultKind::Boolean, std::nullopt,
              std::nullopt, flags))) {
        target->emitError("cannot inventory the typed block coverage event");
        signalPassFailure();
        return;
      }
    }
  }
}

void CoveragePreparation::inventoryFormals() {
  uint32_t constructorFormalOrdinal = 0;
  uint32_t sampleFormalOrdinal = 0;
  for (Operation *child : simlowering::getChildren(semanticCovergroup)) {
    auto formal = dyn_cast<ir::SVFormalArgumentSymbolOp>(child);
    if (!formal)
      continue;
    const bool sample = formal.getIsCoverageSampleFormal().value_or(false);
    uint32_t ordinal =
        sample ? sampleFormalOrdinal++ : constructorFormalOrdinal++;
    const uint64_t formalID = stableFunctionalEntityID(
        sample ? "functional.sample-formal" : "functional.constructor-formal",
        typeID, formal);
    auto [previous, inserted] =
        formalOwners.try_emplace(formalID, formal.getOperation());
    if (!inserted) {
      formal.emitError("functional coverage formal ID collision")
          << " with " << previous->second->getLoc();
      signalPassFailure();
      return;
    }
    FailureOr<Type> normalized =
        simlowering::queryNormalizedSemanticType(formal);
    if (failed(normalized)) {
      formal.emitError("cannot normalize functional formal type");
      signalPassFailure();
      return;
    }
    coverage::FunctionalFormal descriptor;
    descriptor.id = formalID;
    descriptor.type = typeID;
    descriptor.name = reportName(simlowering::getDebugName(formal),
                                 simlowering::getHierarchyName(formal));
    descriptor.kind = sample ? coverage::FunctionalFormalKind::Sample
                             : coverage::FunctionalFormalKind::Constructor;
    descriptor.direction = formal.getDirection() == ir::SVArgumentDirection::Ref
                               ? coverage::FunctionalFormalDirection::Ref
                               : coverage::FunctionalFormalDirection::Input;
    descriptor.ordinal = ordinal;
    if (isa<sim::SemaphoreType>(*normalized)) {
      descriptor.resultKind =
          coverage::FunctionalExpressionResultKind::Semaphore;
    } else if (auto handle = dyn_cast<sim::VirtualInterfaceType>(*normalized)) {
      descriptor.resultKind =
          coverage::FunctionalExpressionResultKind::VirtualInterface;
      auto [entry, inserted] = virtualTypeIDs.try_emplace(*normalized, 0);
      if (inserted) {
        auto [identity, fresh] =
            interfaceTypeIDs.try_emplace(handle.getInterfaceName(), 0);
        if (fresh) {
          identity->second =
              sim::getStableStorageTypeID(sim::VirtualInterfaceType::get(
                  formal.getContext(), handle.getInterfaceName(),
                  StringAttr::get(formal.getContext(), "")));
          auto [previousName, unique] = interfaceNamesByID.try_emplace(
              identity->second, handle.getInterfaceName());
          if (!unique && previousName->second != handle.getInterfaceName()) {
            formal.emitError("functional interface type ID collision");
            signalPassFailure();
            return;
          }
        }
        coverage::FunctionalVirtualInterfaceType layout{
            sim::getStableStorageTypeID(*normalized), identity->second};
        auto [previousType, unique] =
            virtualTypesByID.try_emplace(layout.id, *normalized);
        if (!unique && previousType->second != *normalized) {
          formal.emitError("functional virtual interface type ID collision");
          signalPassFailure();
          return;
        }
        entry->second = layout.id;
        schema.functionalVirtualInterfaceTypes.push_back(layout);
      }
      descriptor.valueType = entry->second;
    } else if (isa<sim::ProcessType>(*normalized)) {
      descriptor.resultKind = coverage::FunctionalExpressionResultKind::Process;
    } else if (auto handle = dyn_cast<sim::CovergroupHandleType>(*normalized)) {
      descriptor.resultKind =
          coverage::FunctionalExpressionResultKind::Covergroup;
      descriptor.valueType = covergroupTypeIDs.lookup(
          handle.getCovergroupName().getLeafReference());
      if (!descriptor.valueType) {
        formal.emitError("functional covergroup type is unresolved");
        signalPassFailure();
        return;
      }
    } else if (isa<sim::EventType>(*normalized)) {
      descriptor.resultKind = coverage::FunctionalExpressionResultKind::Event;
    } else if (isa<sim::ChandleType>(*normalized)) {
      descriptor.resultKind = coverage::FunctionalExpressionResultKind::Chandle;
    } else if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType,
                   sim::MailboxType>(*normalized)) {
      descriptor.resultKind =
          isa<sim::MailboxType>(*normalized)
              ? coverage::FunctionalExpressionResultKind::Mailbox
              : coverage::FunctionalExpressionResultKind::Container;
      auto [entry, inserted] = containerTypeIDs.try_emplace(*normalized, 0);
      if (inserted) {
        coverage::FunctionalContainerType layout;
        layout.id = sim::getStableStorageTypeID(*normalized);
        auto [previousType, unique] =
            containerTypesByID.try_emplace(layout.id, *normalized);
        if (!unique && previousType->second != *normalized) {
          formal.emitError("functional container type ID collision");
          signalPassFailure();
          return;
        }
        Type element;
        if (auto array = dyn_cast<sim::DynamicArrayType>(*normalized)) {
          layout.kind = coverage::FunctionalContainerKind::DynamicArray;
          element = array.getElementType();
        } else if (auto queue = dyn_cast<sim::QueueType>(*normalized)) {
          layout.kind = coverage::FunctionalContainerKind::Queue;
          layout.bound = queue.getBound();
          element = queue.getElementType();
        } else if (auto mailbox = dyn_cast<sim::MailboxType>(*normalized)) {
          layout.kind = coverage::FunctionalContainerKind::Mailbox;
          element = mailbox.getElementType();
        } else {
          auto array = cast<sim::AssocArrayType>(*normalized);
          layout.kind = coverage::FunctionalContainerKind::AssociativeArray;
          element = array.getElementType();
          std::optional<sim::AssocKeyLayout> key =
              sim::getAssocKeyLayout(array);
          if (!key) {
            formal.emitError("functional container key type has no "
                             "runtime key representation");
            signalPassFailure();
            return;
          }
          // The coverage schema mirrors the runtime key kinds.
          layout.keyKind = static_cast<coverage::FunctionalContainerKeyKind>(
              static_cast<uint32_t>(key->kind));
          layout.keyWidth = key->width;
        }
        layout.elementType = sim::getStableStorageTypeID(element);
        if (auto mailbox = dyn_cast<sim::MailboxType>(*normalized))
          layout.elementType = mailbox.getMessageTypeID();
        entry->second = layout.id;
        schema.functionalContainerTypes.push_back(layout);
      }
      descriptor.valueType = entry->second;
    } else if (auto handle = dyn_cast<sim::ClassHandleType>(*normalized)) {
      descriptor.resultKind =
          coverage::FunctionalExpressionResultKind::ClassHandle;
      auto [entry, inserted] = classTypeIDs.try_emplace(*normalized, 0);
      if (inserted) {
        coverage::FunctionalClassType layout{
            sim::getStableStorageTypeID(*normalized),
            runtimeClassIDs.lookup(handle.getClassName().getLeafReference())};
        auto [previousType, unique] =
            classTypesByID.try_emplace(layout.id, *normalized);
        if (!layout.classType ||
            (!unique && previousType->second != *normalized)) {
          formal.emitError("functional class type is unresolved or has "
                           "an ID collision");
          signalPassFailure();
          return;
        }
        entry->second = layout.id;
        schema.functionalClassTypes.push_back(layout);
      }
      descriptor.valueType = entry->second;
    } else if (sim::isAggregateType(*normalized) &&
               !sim::getPackedScalarType(*normalized)) {
      descriptor.resultKind =
          coverage::FunctionalExpressionResultKind::Aggregate;
      descriptor.signedness = coverage::CoverageSignedness::NotApplicable;
      auto [entry, inserted] = aggregateTypeIDs.try_emplace(
          *normalized, std::pair<uint64_t, uint32_t>{});
      if (inserted) {
        auto element = simlowering::describeContainerElement(
            *normalized, simlowering::getSemanticLocation(formal));
        auto width = sim::getProvenanceSpan(*normalized);
        if (failed(element) || !width || !*width || *width > UINT32_MAX) {
          formal.emitError("functional aggregate formal has no fixed layout");
          signalPassFailure();
          return;
        }
        coverage::FunctionalAggregateType layout{
            sim::getStableStorageTypeID(*normalized),
            element->typeID,
            element->valueSize,
            element->alignment,
            static_cast<uint32_t>(*width),
            static_cast<uint32_t>(element->flags)};
        auto [previousType, unique] =
            aggregateTypesByID.try_emplace(layout.id, *normalized);
        if (!unique && previousType->second != *normalized) {
          formal.emitError("functional aggregate type ID collision");
          signalPassFailure();
          return;
        }
        entry->second = {layout.id, layout.bitWidth};
        schema.functionalAggregateTypes.push_back(layout);
      }
      descriptor.valueType = entry->second.first;
      descriptor.bitWidth = entry->second.second;
    } else if (isa<sim::StringType>(*normalized)) {
      descriptor.resultKind = coverage::FunctionalExpressionResultKind::String;
      descriptor.signedness = coverage::CoverageSignedness::NotApplicable;
    } else if (isa<Float32Type, Float64Type>(*normalized)) {
      descriptor.resultKind =
          (*normalized).isF32()
              ? coverage::FunctionalExpressionResultKind::ShortReal
              : coverage::FunctionalExpressionResultKind::Real;
      descriptor.signedness = coverage::CoverageSignedness::NotApplicable;
    } else {
      std::optional<unsigned> width = sim::getPackedWidth(*normalized);
      if (!width || !*width || *width > UINT32_MAX) {
        formal.emitError("functional formal must have an integral, "
                         "real, or string typed v1 result");
        signalPassFailure();
        return;
      }
      descriptor.resultKind =
          coverage::FunctionalExpressionResultKind::Integral;
      descriptor.bitWidth = *width;
      descriptor.signedness =
          formal.getSemanticType() &&
                  simlowering::isSignedSemanticType(*formal.getSemanticType())
              ? coverage::CoverageSignedness::Signed
              : coverage::CoverageSignedness::Unsigned;
    }
    SmallVector<Operation *> defaultChildren = simlowering::getChildren(formal);
    if (!defaultChildren.empty()) {
      Operation *defaultExpression = defaultChildren.front();
      if (failed(addFunctionalExpression(
              defaultExpression, formalID,
              coverage::FunctionalExpressionOwnerKind::Formal,
              coverage::FunctionalExpressionRole::FormalDefault,
              sample
                  ? coverage::FunctionalExpressionEvaluationPhase::Sample
                  : coverage::FunctionalExpressionEvaluationPhase::Constructor,
              0, 0, descriptor.resultKind,
              descriptor.bitWidth ? std::optional<uint32_t>(descriptor.bitWidth)
                                  : std::nullopt,
              descriptor.bitWidth ? std::optional<coverage::CoverageSignedness>(
                                        descriptor.signedness)
                                  : std::nullopt))) {
        formal.emitError("cannot inventory functional formal default");
        signalPassFailure();
        return;
      }
      descriptor.flags |= coverage::FunctionalFormalHasDefault;
      descriptor.defaultExpression =
          cov::get<cov::FunctionalExpressionId>(defaultExpression)
              .getValue()
              .getZExtValue();
    }
    schema.functionalFormals.push_back(std::move(descriptor));
    cov::set<cov::FunctionalFormalId>(
        formal,
        IntegerAttr::get(IntegerType::get(&getContext(), 64), formalID));
  }
}

void CoveragePreparation::inventoryItems() {
  // Inventory item identities in source declaration order before
  // building plans. Cross targets are sibling symbol references, so a
  // complete item map avoids making their validity depend on whether a
  // target appears textually before or after the cross.
  //
  // An item without a label or a single variable gets a name for the reports
  // only (IEEE 1800-2023 19.5), which no other item of the covergroup has.
  llvm::StringSet<> names;
  for (Operation *child : simlowering::getChildren(semanticCovergroup))
    if (isa<ir::SVCovergroupBodySymbolOp>(child))
      for (Operation *member : simlowering::getChildren(child))
        if (isa<ir::SVCoverpointSymbolOp, ir::SVCoverCrossSymbolOp>(member))
          if (StringRef name = simlowering::getDebugName(member); !name.empty())
            names.insert(name);
  for (Operation *child : simlowering::getChildren(semanticCovergroup)) {
    auto body = dyn_cast<ir::SVCovergroupBodySymbolOp>(child);
    if (!body)
      continue;
    for (Operation *member : simlowering::getChildren(body)) {
      const bool isPoint = isa<ir::SVCoverpointSymbolOp>(member);
      const bool isCross = isa<ir::SVCoverCrossSymbolOp>(member);
      if (!isPoint && !isCross)
        continue;
      std::string name = reportName(simlowering::getDebugName(member),
                                    simlowering::getHierarchyName(member));
      if (simlowering::getDebugName(member).empty()) {
        const std::string base = name;
        for (unsigned index = 1; !names.insert(name).second; ++index)
          name = (Twine(base) + "$" + Twine(index)).str();
      }
      uint32_t itemFlags = 0;
      if (cov::has<cov::InheritedOverridden>(member)) {
        itemFlags |= coverage::FunctionalItemNonAggregating;
        auto origin = cov::get<cov::InheritedOriginType>(member);
        name += (Twine("$inherited$") +
                 Twine(origin ? origin.getValue().getZExtValue() : 0))
                    .str();
      }
      const std::string hierarchy = (Twine(typeHierarchy) + "." + name).str();
      const uint64_t itemID = stableFunctionalEntityID(
          isPoint ? "functional.coverpoint" : "functional.cross", typeID,
          member);
      auto [itemOwner, insertedItem] = itemOwners.try_emplace(itemID, member);
      if (!insertedItem) {
        member->emitError("functional coverage item ID collision")
            << " with " << itemOwner->second->getLoc();
        signalPassFailure();
        return;
      }
      functionalItemIDs.try_emplace(member, itemID);
      functionalItemHierarchies.try_emplace(member, hierarchy);
      if (auto point = dyn_cast<ir::SVCoverpointSymbolOp>(member)) {
        coverpointItemIDs.try_emplace(point.getSymName(), itemID);
        coverpointOperations.try_emplace(point.getSymName(), point);
        for (Operation *pointChild : simlowering::getChildren(point)) {
          auto bin = dyn_cast<ir::SVCoverageBinSymbolOp>(pointChild);
          if (!bin)
            continue;
          const uint64_t binID =
              stableFunctionalEntityID("functional.bin", itemID, bin);
          auto [position, inserted] = coverpointBinTargets.try_emplace(
              bin.getSymName(), CoverpointBinTarget{itemID, binID, point});
          if (!inserted) {
            bin.emitError("duplicate functional coverage bin symbol")
                << " with " << position->second.coverpoint->getLoc();
            signalPassFailure();
            return;
          }
        }
      }
      schema.functionalItems.push_back(
          {itemID, typeID, name,
           isPoint ? coverage::FunctionalItemKind::Coverpoint
                   : coverage::FunctionalItemKind::Cross,
           itemFlags, 100, 1, itemOrdinal++, hierarchy});
      cov::set<cov::FunctionalItemId>(
          member,
          IntegerAttr::get(IntegerType::get(&getContext(), 64), itemID));
    }
  }
}

void CoveragePreparation::prepareItems() {
  for (Operation *child : simlowering::getChildren(semanticCovergroup)) {
    auto body = dyn_cast<ir::SVCovergroupBodySymbolOp>(child);
    if (!body)
      continue;
    for (Operation *member : simlowering::getChildren(body)) {
      if (auto option = dyn_cast<ir::SVCoverageOptionOp>(member)) {
        if (failed(addFunctionalOption(
                option, typeID,
                coverage::FunctionalConfigurationOptionOwnerKind::Group,
                ir::SVCoverageOptionOwnerKind::Covergroup))) {
          signalPassFailure();
          return;
        }
        continue;
      }
      if (auto cross = dyn_cast<ir::SVCoverCrossSymbolOp>(member)) {
        prepareCross(cross);
        if (hasFailed())
          return;
        continue;
      }
      auto coverpoint = dyn_cast<ir::SVCoverpointSymbolOp>(member);
      if (!coverpoint)
        continue;
      prepareCoverpoint(coverpoint);
      if (hasFailed())
        return;
    }
  }
}

void CoveragePreparation::prepareCovergroup(
    sim::SimCovergroupDeclOp covergroup,
    llvm::function_ref<uint64_t(StringRef)> resolveScope) {
  // Each declaration starts from a fresh state.
  static_cast<CovergroupState &>(*this) = CovergroupState();
  declaration = covergroup;

  registerCovergroupType(resolveScope);
  if (hasFailed())
    return;

  inventorySamplingEvent();
  if (hasFailed())
    return;

  inventoryFormals();
  if (hasFailed())
    return;

  inventoryItems();
  if (hasFailed())
    return;

  prepareItems();
}

void CoveragePreparation::prepareCovergroups() {
  for (sim::SimDesignOp design : module.getOps<sim::SimDesignOp>()) {
    ScopeInventory &scopeInventory =
        scopeInventories.find(design.getOperation())->second;
    auto resolveScope = [&](StringRef hierarchy) -> uint64_t {
      uint64_t root = 0;
      uint64_t best = 0;
      size_t bestLength = 0;
      for (const auto &[id, name] : scopeInventory.hierarchies) {
        if (name == "$root")
          root = id;
        bool prefix = hierarchy == name;
        if (!prefix && hierarchy.starts_with(name) &&
            hierarchy.size() > name.size()) {
          StringRef remainder = hierarchy.drop_front(name.size());
          prefix = remainder.starts_with(".") || remainder.starts_with("::");
        }
        if (prefix && name.size() > bestLength) {
          best = id;
          bestLength = name.size();
        }
      }
      return best ? best : root;
    };

    for (sim::SimCovergroupDeclOp declaration :
         design.getBody().front().getOps<sim::SimCovergroupDeclOp>()) {
      prepareCovergroup(declaration, resolveScope);
      if (hasFailed())
        return;
    }
  }
}

void CoveragePreparation::finishFunctionalRecords() {
  // One shared row per relevant elaborated instance, independent of the
  // number of covergroups or modport views that reference its specialization.
  sim::forEachDesignOp(module, [&](sim::SimScopeDeclOp scope) {
    auto found = interfaceTypeIDs.find(scope.getInterfaceTypeAttr());
    if (found != interfaceTypeIDs.end())
      schema.functionalVirtualInterfaceScopes.push_back(
          {scope.getId(), found->second});
  });
  sortCoverageRecords(
      schema.functionalVirtualInterfaceTypes,
      [](const auto &entry) { return coverageOrderKey(entry.id); });
  sortCoverageRecords(
      schema.functionalVirtualInterfaceScopes,
      [](const auto &entry) { return coverageOrderKey(entry.id); });
  sortCoverageRecords(schema.functionalTypes, [](const auto &entry) {
    return coverageOrderKey(entry.id);
  });
  sortCoverageRecords(schema.functionalItems, [](const auto &entry) {
    return coverageOrderKey(entry.id);
  });
  sortCoverageRecords(schema.functionalBins, [](const auto &entry) {
    return coverageOrderKey(entry.id);
  });
  sortCoverageRecords(schema.functionalContainerTypes, [](const auto &entry) {
    return coverageOrderKey(entry.id);
  });
  sortCoverageRecords(schema.functionalAggregateTypes, [](const auto &entry) {
    return coverageOrderKey(entry.id);
  });
  sortCoverageRecords(schema.functionalClassTypes, [](const auto &entry) {
    return coverageOrderKey(entry.id);
  });
  sortCoverageRecords(schema.functionalFormals, [](const auto &entry) {
    return coverageOrderKey(entry.type, entry.kind, entry.ordinal);
  });
  sortCoverageRecords(schema.functionalExpressions, [](const auto &entry) {
    return coverageOrderKey(entry.id);
  });
  sortCoverageRecords(schema.functionalBinPlans, [](const auto &entry) {
    return coverageOrderKey(entry.bin);
  });
  sortCoverageRecords(schema.crossPredicateNodes, [](const auto &entry) {
    return coverageOrderKey(entry.selector, entry.ordinal);
  });
  // Sorting the nodes permutes their operand ranges. Repack the pooled
  // IDs once so every range stays canonical, without per-node allocation.
  auto oldPredicateOperands = std::move(schema.crossPredicateOperands);
  schema.crossPredicateOperands.clear();
  schema.crossPredicateOperands.reserve(oldPredicateOperands.size());
  for (coverage::CrossPredicateNode &node : schema.crossPredicateNodes) {
    uint32_t first = node.firstOperand;
    node.firstOperand = schema.crossPredicateOperands.size();
    for (uint32_t i = 0; i != node.operandCount; ++i)
      schema.crossPredicateOperands.push_back(oldPredicateOperands[first + i]);
  }
  sortCoverageRecords(schema.crossSelectorNodes, [](const auto &entry) {
    return coverageOrderKey(entry.cross, entry.ordinal);
  });
  sortCoverageRecords(schema.functionalOptionPlans, [](const auto &entry) {
    return coverageOrderKey(entry.ownerKind, entry.owner, entry.scope,
                            entry.option, entry.ordinal);
  });
  sortCoverageRecords(pendingValueSets, [](const auto &entry) {
    return coverageOrderKey(entry.set.id);
  });
  for (PendingValueSet &pending : pendingValueSets) {
    pending.set.firstAtom = schema.functionalValueAtoms.size();
    pending.set.atomCount = pending.atoms.size();
    schema.functionalValueSets.push_back(pending.set);
    for (coverage::FunctionalValueAtom &atom : pending.atoms) {
      atom.firstLimb += schema.functionalValueLimbs.size();
      schema.functionalValueAtoms.push_back(atom);
    }
    schema.functionalValueLimbs.insert(schema.functionalValueLimbs.end(),
                                       pending.limbs.begin(),
                                       pending.limbs.end());
  }
  sortCoverageRecords(schema.functionalSourceRanges, [](const auto &entry) {
    return coverageOrderKey(entry.bin, entry.role, entry.ordinal);
  });
}

void CoveragePreparation::prepareFunctionalCoverage() {
  indexFunctionalSources();
  if (hasFailed())
    return;

  prepareCovergroups();
  if (hasFailed())
    return;

  appendCrossPlans();
  if (hasFailed())
    return;

  appendTransitionPrograms();
  if (hasFailed())
    return;

  finishFunctionalRecords();
}

} // namespace talos
