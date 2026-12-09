//===- PrepareCoverageToggle.cpp - Toggle coverage ------------------------===//
//
// CoveragePreparation's toggle coverage of static variables and nets, and the
// toggle bit layouts of their types.
//
//===----------------------------------------------------------------------===//

#include "CoveragePreparation.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallBitVector.h"
#include "llvm/Support/MathExtras.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace mlir;

namespace talos {

namespace {

struct ToggleBindingSegment {
  uint64_t objectLow = 0;
  uint64_t stateLow = 0;
  uint64_t width = 0;
};

struct ToggleTypePlan {
  SmallVector<ToggleBindingSegment> bindings;
  SmallVector<uint8_t> fourState;
  SmallVector<coverage::ToggleDimension> dimensions;
};

struct ToggleCandidate {
  Operation *operation = nullptr;
  Operation *canonical = nullptr;
  SourceInfo source;
  uint64_t scope = 0;
  uint64_t sourceLow = 0;
  uint64_t width = 0;
  std::string hierarchy;
  std::string name;
  Type type;
  ToggleTypePlan plan;
  bool fourState = false;
  bool excluded = false;
  coverage::ToggleObject object;
};

static void setPackedBit(SmallVectorImpl<uint8_t> &plane, uint64_t bit,
                         bool value) {
  if (!value)
    return;
  plane[bit / 8] |= uint8_t{1} << (bit % 8);
}

static bool appendBinding(SmallVectorImpl<ToggleBindingSegment> &bindings,
                          uint64_t objectLow, uint64_t stateLow,
                          uint64_t width) {
  if (!width || objectLow > UINT64_MAX - width || stateLow > UINT64_MAX - width)
    return false;
  if (!bindings.empty()) {
    ToggleBindingSegment &last = bindings.back();
    if (last.objectLow + last.width == objectLow &&
        last.stateLow + last.width == stateLow) {
      last.width += width;
      return true;
    }
  }
  bindings.push_back({objectLow, stateLow, width});
  return true;
}

static uint32_t getUnionTagBits(Type type) {
  if (auto packed = dyn_cast<sim::PackedUnionType>(type))
    return packed.getIsTagged() ? packed.getTagBits() : 0;
  if (auto unpacked = dyn_cast<sim::UnpackedUnionType>(type)) {
    if (unpacked.getIsTagged())
      return llvm::Log2_64_Ceil(
          static_cast<uint64_t>(sim::getAggregateNumElements(type)) + 1);
  }
  return 0;
}

/// Build the dense obligation layout independently of ABI padding. Physical
/// offsets come exclusively from the shared provenance-layout API.
static FailureOr<ToggleTypePlan> buildToggleLayout(Type type,
                                                   unsigned depth = 0) {
  if (depth > 256)
    return failure();
  ToggleTypePlan result;
  if (std::optional<unsigned> width = sim::getPackedWidth(type)) {
    if (!*width || !appendBinding(result.bindings, 0, 0, *width))
      return failure();
    // IEEE 1800-2017 7.2.1 and 7.3.1 define a packed struct or union
    // containing any four-state member as one four-state vector. This also
    // makes the tag and any bits viewed through two-state members four-state.
    result.fourState.resize(*width,
                            analysis::containsFourStateLogic(type) ? 1 : 0);
    return result;
  }
  if (!sim::isAggregateType(type))
    return result;

  auto appendChild = [&](Type childType, uint64_t stateLow) -> LogicalResult {
    FailureOr<ToggleTypePlan> child = buildToggleLayout(childType, depth + 1);
    if (failed(child))
      return failure();
    uint64_t objectLow = result.fourState.size();
    if (child->fourState.size() > UINT64_MAX - objectLow)
      return failure();
    llvm::append_range(result.fourState, child->fourState);
    for (const ToggleBindingSegment &binding : child->bindings) {
      if (binding.objectLow > UINT64_MAX - objectLow ||
          binding.stateLow > UINT64_MAX - stateLow ||
          !appendBinding(result.bindings, objectLow + binding.objectLow,
                         stateLow + binding.stateLow, binding.width))
        return failure();
    }
    return success();
  };

  if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
    for (unsigned index = 0, end = sim::getAggregateNumElements(type);
         index != end; ++index) {
      std::optional<std::pair<uint64_t, uint64_t>> physical =
          sim::getAggregateProvenanceSubelement(type, index);
      if (!physical ||
          failed(appendChild(sim::getAggregateElementType(type, index),
                             physical->first)))
        return failure();
    }
    return result;
  }

  if (isa<sim::UnpackedUnionType>(type)) {
    SmallVector<std::pair<uint64_t, uint8_t>> physicalBits;
    for (unsigned index = 0, end = sim::getAggregateNumElements(type);
         index != end; ++index) {
      std::optional<std::pair<uint64_t, uint64_t>> physical =
          sim::getAggregateProvenanceSubelement(type, index);
      FailureOr<ToggleTypePlan> child = buildToggleLayout(
          sim::getAggregateElementType(type, index), depth + 1);
      if (!physical || failed(child))
        return failure();
      for (const ToggleBindingSegment &binding : child->bindings) {
        if (binding.stateLow > UINT64_MAX - physical->first ||
            binding.width > UINT64_MAX - physical->first - binding.stateLow)
          return failure();
        for (uint64_t bit = 0; bit != binding.width; ++bit)
          physicalBits.push_back({physical->first + binding.stateLow + bit,
                                  child->fourState[binding.objectLow + bit]});
      }
    }
    sortCoverageRecords(physicalBits, [](const auto &entry) {
      return coverageOrderKey(entry.first);
    });
    uint64_t previous = UINT64_MAX;
    for (const auto &[stateBit, fourState] : physicalBits) {
      if (stateBit == previous) {
        result.fourState.back() |= fourState;
        continue;
      }
      uint64_t objectBit = result.fourState.size();
      if (!appendBinding(result.bindings, objectBit, stateBit, 1))
        return failure();
      result.fourState.push_back(fourState);
      previous = stateBit;
    }
    uint32_t tagBits = getUnionTagBits(type);
    if (tagBits) {
      std::optional<uint64_t> payloadSpan = sim::getProvenanceSpan(type);
      uint64_t objectLow = result.fourState.size();
      if (!payloadSpan ||
          !appendBinding(result.bindings, objectLow, *payloadSpan, tagBits))
        return failure();
      // An unpacked tagged union uses an unknown plane exactly when one of
      // its payload types does. The default value then leaves the tag
      // undefined too (11.9), matching the aggregate lowering.
      result.fourState.resize(
          objectLow + tagBits,
          analysis::containsFourStateLogic(type) ? uint8_t{1} : uint8_t{0});
    }
    return result;
  }
  return result;
}

static uint64_t toggleWidth(Type type) {
  FailureOr<ToggleTypePlan> plan = buildToggleLayout(type);
  return succeeded(plan) ? plan->fourState.size() : 0;
}

/// Project a type-local physical layout into the root object's dense toggle
/// index space. A source member can have ABI padding or overlap another union
/// member, so declaration order and the sum of leaf widths are not sufficient
/// to determine its report span.
static FailureOr<std::pair<uint64_t, uint64_t>>
getDenseSpan(const ToggleTypePlan &rootPlan, const ToggleTypePlan &localPlan,
             uint64_t stateBase) {
  uint64_t first = UINT64_MAX;
  uint64_t last = 0;
  uint64_t mapped = 0;
  for (const ToggleBindingSegment &local : localPlan.bindings) {
    if (local.stateLow > UINT64_MAX - stateBase ||
        local.width > UINT64_MAX - stateBase - local.stateLow)
      return failure();
    const uint64_t localLow = stateBase + local.stateLow;
    const uint64_t localEnd = localLow + local.width;
    for (const ToggleBindingSegment &root : rootPlan.bindings) {
      const uint64_t rootEnd = root.stateLow + root.width;
      const uint64_t overlapLow = std::max(localLow, root.stateLow);
      const uint64_t overlapEnd = std::min(localEnd, rootEnd);
      if (overlapLow >= overlapEnd)
        continue;
      const uint64_t denseLow = root.objectLow + overlapLow - root.stateLow;
      const uint64_t denseEnd = denseLow + overlapEnd - overlapLow;
      first = std::min(first, denseLow);
      last = std::max(last, denseEnd);
      if (overlapEnd - overlapLow > UINT64_MAX - mapped)
        return failure();
      mapped += overlapEnd - overlapLow;
    }
  }
  if (!mapped || mapped != localPlan.fourState.size() || first >= last)
    return failure();
  return std::pair<uint64_t, uint64_t>{first, last - first};
}

static FailureOr<uint32_t>
appendToggleTypeTree(Type type, Type sourceType, uint64_t stateBase,
                     uint32_t parent, const ToggleTypePlan &rootPlan,
                     SmallVectorImpl<coverage::ToggleDimension> &dimensions,
                     unsigned depth = 0);

static Type getSourceElementType(Type type) {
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
  if (auto array = dyn_cast<sim::PackedArrayType>(type))
    return array.getElementType();
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return array.getElementType();
  return {};
}

static Type getSourceFieldType(Type type, StringRef name, uint32_t ordinal) {
  if (!type)
    return {};
  if (auto aggregate = dyn_cast<ir::SourceAggregateType>(type)) {
    for (Attribute attribute : aggregate.getFields()) {
      auto field = dyn_cast<DictionaryAttr>(attribute);
      auto fieldName = field ? field.getAs<StringAttr>("name") : StringAttr{};
      auto fieldOrdinal =
          field ? field.getAs<IntegerAttr>("ordinal") : IntegerAttr{};
      auto fieldType = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
      if (fieldName && fieldOrdinal && fieldType &&
          fieldName.getValue() == name &&
          fieldOrdinal.getValue().getZExtValue() == ordinal)
        return fieldType.getValue();
    }
    return {};
  }
  ArrayAttr simulationFields;
  if (auto aggregate = dyn_cast<sim::PackedStructType>(type))
    simulationFields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<sim::UnpackedStructType>(type))
    simulationFields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<sim::PackedUnionType>(type))
    simulationFields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<sim::UnpackedUnionType>(type))
    simulationFields = aggregate.getFields();
  if (simulationFields)
    for (Attribute attribute : simulationFields) {
      auto field = cast<sim::FieldAttr>(attribute);
      if (field.getName().getValue() == name && field.getOrdinal() == ordinal)
        return field.getType();
    }
  DictionaryAttr fields;
  if (auto aggregate = dyn_cast<ir::PackedStructType>(type))
    fields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<ir::UnpackedStructType>(type))
    fields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<ir::PackedUnionType>(type))
    fields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<ir::UnpackedUnionType>(type))
    fields = aggregate.getFields();
  if (fields)
    if (auto field = dyn_cast_or_null<TypeAttr>(fields.get(name)))
      return field.getValue();
  return {};
}

static FailureOr<uint32_t> appendToggleField(
    StringRef name, Type type, Type sourceType, uint64_t stateBase,
    uint32_t parent, const ToggleTypePlan &rootPlan,
    SmallVectorImpl<coverage::ToggleDimension> &dimensions, unsigned depth) {
  FailureOr<ToggleTypePlan> localPlan = buildToggleLayout(type, depth + 1);
  if (failed(localPlan))
    return failure();
  FailureOr<std::pair<uint64_t, uint64_t>> span =
      getDenseSpan(rootPlan, *localPlan, stateBase);
  if (failed(span) || dimensions.size() >= UINT32_MAX)
    return failure();
  uint32_t index = dimensions.size();
  dimensions.push_back({0, parent, coverage::ToggleDimensionKind::Field,
                        UINT32_MAX, 0, 0, 0, span->first, span->second,
                        name.str(), 0});
  FailureOr<uint32_t> child = appendToggleTypeTree(
      type, sourceType, stateBase, index, rootPlan, dimensions, depth + 1);
  if (failed(child))
    return failure();
  coverage::ToggleDimension &field = dimensions[index];
  field.firstChild = *child;
  field.childCount = dimensions.size() - index - 1;
  return index;
}

static FailureOr<uint32_t>
appendToggleTypeTree(Type type, Type sourceType, uint64_t stateBase,
                     uint32_t parent, const ToggleTypePlan &rootPlan,
                     SmallVectorImpl<coverage::ToggleDimension> &dimensions,
                     unsigned depth) {
  if (depth > 256 || dimensions.size() >= UINT32_MAX)
    return failure();
  FailureOr<ToggleTypePlan> localPlan = buildToggleLayout(type, depth + 1);
  if (failed(localPlan))
    return failure();
  FailureOr<std::pair<uint64_t, uint64_t>> span =
      getDenseSpan(rootPlan, *localPlan, stateBase);
  if (failed(span))
    return failure();
  const uint64_t bitOffset = span->first;
  const uint64_t width = span->second;

  // Keep every declared enum boundary in the report tree, including enums
  // nested below arrays and aggregate fields. The normalized simulation type
  // intentionally erases that typedef identity, so recurse through the same
  // physical type after inserting a source-semantic enum node.
  if (auto enumeration = dyn_cast_or_null<ir::EnumType>(sourceType)) {
    uint32_t index = dimensions.size();
    dimensions.push_back({0, parent, coverage::ToggleDimensionKind::Enum,
                          UINT32_MAX, 0, static_cast<int64_t>(width - 1), 0,
                          bitOffset, width,
                          enumeration.getName().getValue().str(), 0});
    FailureOr<uint32_t> child =
        appendToggleTypeTree(type, enumeration.getBaseType(), stateBase, index,
                             rootPlan, dimensions, depth + 1);
    if (failed(child))
      return failure();
    coverage::ToggleDimension &node = dimensions[index];
    node.firstChild = *child;
    node.childCount = dimensions.size() - index - 1;
    return index;
  }

  uint32_t index = dimensions.size();
  coverage::ToggleDimensionKind kind = coverage::ToggleDimensionKind::Scalar;
  int64_t left = width - 1;
  int64_t right = 0;
  if (auto array = dyn_cast<sim::PackedArrayType>(type)) {
    kind = coverage::ToggleDimensionKind::PackedArray;
    left = array.getLeft();
    right = array.getRight();
  } else if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
    kind = coverage::ToggleDimensionKind::UnpackedArray;
    left = array.getLeft();
    right = array.getRight();
  } else if (isa<sim::PackedStructType>(type)) {
    kind = coverage::ToggleDimensionKind::PackedStruct;
  } else if (isa<sim::UnpackedStructType>(type)) {
    kind = coverage::ToggleDimensionKind::UnpackedStruct;
  } else if (isa<sim::PackedUnionType>(type)) {
    kind = coverage::ToggleDimensionKind::PackedUnion;
  } else if (isa<sim::UnpackedUnionType>(type)) {
    kind = coverage::ToggleDimensionKind::UnpackedUnion;
  }
  dimensions.push_back(
      {0, parent, kind, UINT32_MAX, 0, left, right, bitOffset, width, {}, 0});

  if (auto array = dyn_cast<sim::PackedArrayType>(type)) {
    unsigned element = sim::getAggregateNumElements(type) - 1;
    std::optional<std::pair<uint64_t, uint64_t>> physical =
        sim::getAggregateProvenanceSubelement(type, element);
    if (!physical || physical->first > UINT64_MAX - stateBase ||
        failed(appendToggleTypeTree(array.getElementType(),
                                    getSourceElementType(sourceType),
                                    stateBase + physical->first, index,
                                    rootPlan, dimensions, depth + 1)))
      return failure();
  } else if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
    std::optional<std::pair<uint64_t, uint64_t>> physical =
        sim::getAggregateProvenanceSubelement(type, 0);
    if (!physical || physical->first > UINT64_MAX - stateBase ||
        failed(appendToggleTypeTree(array.getElementType(),
                                    getSourceElementType(sourceType),
                                    stateBase + physical->first, index,
                                    rootPlan, dimensions, depth + 1)))
      return failure();
  } else {
    ArrayAttr fields;
    if (auto aggregate = dyn_cast<sim::PackedStructType>(type)) {
      fields = aggregate.getFields();
    } else if (auto aggregate = dyn_cast<sim::UnpackedStructType>(type)) {
      fields = aggregate.getFields();
    } else if (auto aggregate = dyn_cast<sim::PackedUnionType>(type)) {
      fields = aggregate.getFields();
    } else if (auto aggregate = dyn_cast<sim::UnpackedUnionType>(type)) {
      fields = aggregate.getFields();
    }
    if (fields) {
      for (auto [fieldIndex, attribute] : llvm::enumerate(fields)) {
        auto field = cast<sim::FieldAttr>(attribute);
        if (!toggleWidth(field.getType()))
          continue;
        std::optional<std::pair<uint64_t, uint64_t>> physical =
            sim::getAggregateProvenanceSubelement(type, fieldIndex);
        if (!physical || physical->first > UINT64_MAX - stateBase ||
            failed(appendToggleField(
                field.getName().getValue(), field.getType(),
                getSourceFieldType(sourceType, field.getName().getValue(),
                                   field.getOrdinal()),
                stateBase + physical->first, index, rootPlan, dimensions,
                depth + 1)))
          return failure();
      }
      const uint32_t tagBits = getUnionTagBits(type);
      if (tagBits) {
        std::optional<uint64_t> payloadSpan;
        if (auto packed = dyn_cast<sim::PackedUnionType>(type)) {
          std::optional<unsigned> packedWidth = sim::getPackedWidth(type);
          if (packedWidth && tagBits <= *packedWidth)
            payloadSpan = *packedWidth - tagBits;
        } else {
          payloadSpan = sim::getProvenanceSpan(type);
        }
        ToggleTypePlan tagPlan;
        if (!payloadSpan || *payloadSpan > UINT64_MAX - stateBase ||
            !appendBinding(tagPlan.bindings, 0, 0, tagBits))
          return failure();
        tagPlan.fourState.resize(tagBits);
        FailureOr<std::pair<uint64_t, uint64_t>> tagSpan =
            getDenseSpan(rootPlan, tagPlan, stateBase + *payloadSpan);
        if (failed(tagSpan) || dimensions.size() >= UINT32_MAX)
          return failure();
        dimensions.push_back({0, index, coverage::ToggleDimensionKind::Tag,
                              UINT32_MAX, 0, static_cast<int64_t>(tagBits - 1),
                              0, tagSpan->first, tagSpan->second, "$tag", 0});
      }
    }
  }
  coverage::ToggleDimension &node = dimensions[index];
  if (dimensions.size() != index + 1) {
    node.firstChild = index + 1;
    node.childCount = dimensions.size() - index - 1;
  }
  return index;
}

static FailureOr<ToggleTypePlan> buildToggleTypePlan(Type type,
                                                     Type sourceType = {}) {
  FailureOr<ToggleTypePlan> plan = buildToggleLayout(type);
  if (failed(plan) || plan->fourState.empty())
    return failure();
  plan->dimensions.push_back({0,
                              UINT32_MAX,
                              coverage::ToggleDimensionKind::Root,
                              1,
                              0,
                              0,
                              0,
                              0,
                              plan->fourState.size(),
                              {},
                              0});
  if (failed(appendToggleTypeTree(type, sourceType, 0, 0, *plan,
                                  plan->dimensions, 0)))
    return failure();
  plan->dimensions[0].childCount = plan->dimensions.size() - 1;
  return plan;
}

} // namespace

void CoveragePreparation::prepareToggleCoverage() {
  SmallVector<ToggleCandidate, 0> toggles;
  for (sim::SimDesignOp design : module.getOps<sim::SimDesignOp>()) {
    ScopeInventory &scopeInventory =
        scopeInventories.find(design.getOperation())->second;
    llvm::DenseMap<uint64_t, Operation *> storages;
    llvm::DenseMap<uint64_t, Operation *> nets;
    auto addCandidate = [&](Operation *operation, Operation *canonical,
                            uint64_t scopeSourceID, uint64_t sourceLow,
                            Type type, StringRef hierarchy,
                            StringRef debugName) {
      auto scope = scopeInventory.ids.find(scopeSourceID);
      Type sourceType = type;
      if (auto sourceTypeAttr = cov::get<cov::SourceType>(operation))
        sourceType = sourceTypeAttr.getValue();
      FailureOr<ToggleTypePlan> plan = buildToggleTypePlan(type, sourceType);
      if (scope == scopeInventory.ids.end() || failed(plan) ||
          plan->fourState.size() > UINT32_MAX / 4 || hierarchy.empty())
        return;
      uint32_t scopeKind = scopeInventory.kinds.lookup(scope->second);
      using VPIKind = reflection::VPIObjectKind;
      // IEEE 1800-2017 6.21 and Clause 23 make variables and nets declared in
      // module, interface, and program scopes static design objects. Class,
      // package, and subroutine storage is outside toggle instrumentation.
      if (scopeKind != static_cast<uint16_t>(VPIKind::Module) &&
          scopeKind != static_cast<uint16_t>(VPIKind::Interface) &&
          scopeKind != static_cast<uint16_t>(VPIKind::Program))
        return;
      std::optional<SourceInfo> source = getSourceInfo(operation);
      if (!source) {
        std::optional<SourceRange> site = getSiteRange(operation);
        if (!site)
          return;
        source = SourceInfo{std::move(*site), std::nullopt, {}};
      }
      std::string name = debugName.empty() ? hierarchy.str() : debugName.str();
      toggles.push_back({operation,
                         canonical,
                         std::move(*source),
                         scope->second,
                         sourceLow,
                         plan->fourState.size(),
                         hierarchy.str(),
                         std::move(name),
                         type,
                         std::move(*plan),
                         false,
                         false,
                         {}});
      ToggleCandidate &candidate = toggles.back();
      candidate.fourState = llvm::any_of(
          candidate.plan.fourState, [](uint8_t value) { return value != 0; });
    };

    for (sim::SimStorageDeclOp declaration :
         design.getBody().front().getOps<sim::SimStorageDeclOp>()) {
      storages[declaration.getId()] = declaration;
      if (declaration.getLifetime() != sim::Lifetime::Design ||
          sim::has<sim::metadata::SubroutineStorage>(declaration) ||
          !cov::has<cov::SourceAuthored>(declaration))
        continue;
      addCandidate(declaration, declaration, declaration.getScopeId(), 0,
                   declaration.getType(),
                   declaration.getHierarchicalName().value_or(StringRef{}),
                   declaration.getDebugName().value_or(StringRef{}));
    }
    for (sim::SimNetDeclOp declaration :
         design.getBody().front().getOps<sim::SimNetDeclOp>()) {
      nets[declaration.getId()] = declaration;
      if (declaration.getLifetime() != sim::Lifetime::Design ||
          declaration->hasAttr("internal") ||
          !cov::has<cov::SourceAuthored>(declaration))
        continue;
      addCandidate(declaration, declaration, declaration.getScopeId(), 0,
                   declaration.getType(),
                   declaration.getHierarchicalName().value_or(StringRef{}),
                   declaration.getDebugName().value_or(StringRef{}));
    }
    for (sim::SimPortDeclOp declaration :
         design.getBody().front().getOps<sim::SimPortDeclOp>()) {
      if (!cov::has<cov::SourceAuthored>(declaration))
        continue;
      Operation *canonical = declaration.getSourceIsNet()
                                 ? nets.lookup(declaration.getSourceId())
                                 : storages.lookup(declaration.getSourceId());
      if (!canonical)
        continue;
      addCandidate(declaration, canonical, declaration.getScopeId(),
                   declaration.getSourceLow(), declaration.getType(),
                   declaration.getHierarchicalName(),
                   declaration.getDebugName().value_or(StringRef{}));
    }
  }

  const bool hasToggleIncludes = llvm::any_of(
      coverageConfiguration->includes,
      [](const CoverageRule &rule) { return rule.metrics.test(1); });
  llvm::DenseMap<uint64_t, Operation *> toggleOwners;
  for (ToggleCandidate &candidate : toggles) {
    const SourceRange &expanded = candidate.source.expanded;
    FailureOr<uint64_t> file = internFile(expanded.startFile);
    if (failed(file)) {
      signalPassFailure();
      return;
    }
    uint64_t hash = appendText(TALOS_STABLE_HASH_OFFSET_BASIS, "toggle");
    hash = talos_stable_hash_append_uint_le(hash, candidate.scope, 8);
    hash = appendText(hash, candidate.hierarchy);
    hash = appendSourceRange(hash, expanded, prefixMaps);
    hash = talos_stable_hash_append_uint_le(hash, candidate.sourceLow, 8);
    hash = talos_stable_hash_append_uint_le(hash, candidate.width, 8);
    hash = appendText(hash, candidate.operation->getName().getStringRef());
    if (!hash)
      hash = 1;
    auto [owner, inserted] =
        toggleOwners.try_emplace(hash, candidate.operation);
    if (!inserted) {
      candidate.operation->emitError("coverage toggle-object ID hash collision")
          << " with " << owner->second->getLoc();
      signalPassFailure();
      return;
    }
    candidate.object = {hash,
                        candidate.scope,
                        *file,
                        candidate.name,
                        UINT32_MAX,
                        candidate.width,
                        expanded.startLine,
                        expanded.startColumn,
                        expanded.endLine,
                        expanded.endColumn,
                        candidate.fourState ? coverage::ToggleObjectFourState
                                            : uint32_t{0}};

    const std::string storedPath =
        applyPrefixMaps(expanded.startFile, prefixMaps);
    const bool included =
        !hasToggleIncludes ||
        llvm::any_of(
            coverageConfiguration->includes, [&](const CoverageRule &rule) {
              return matchesRule(rule, 1, storedPath, candidate.hierarchy);
            });
    const CoverageRule *excludingRule = nullptr;
    for (const CoverageRule &rule : coverageConfiguration->excludes)
      if (matchesRule(rule, 1, storedPath, candidate.hierarchy)) {
        excludingRule = &rule;
        break;
      }
    std::optional<StringRef> sourceReason =
        directiveReason(directiveFiles, 1, expanded);
    if (!sourceReason && candidate.source.original)
      sourceReason =
          directiveReason(directiveFiles, 1, *candidate.source.original);
    for (const MacroFrame &frame : candidate.source.macroFrames) {
      if (!sourceReason && frame.definition)
        sourceReason = directiveReason(directiveFiles, 1, *frame.definition);
      if (!sourceReason && frame.invocation)
        sourceReason = directiveReason(directiveFiles, 1, *frame.invocation);
    }
    candidate.excluded = !included || excludingRule || sourceReason;
    if (candidate.excluded) {
      StringRef reason =
          sourceReason    ? *sourceReason
          : excludingRule ? StringRef(excludingRule->reason)
                          : StringRef("not selected by coverage include rules");
      schema.exclusions.push_back(
          {hash, coverage::MetricKind::Toggle, reason.str(), 0});
    }
  }

  sortCoverageRecords(toggles, [](const ToggleCandidate &entry) {
    return coverageOrderKey(entry.object.id);
  });
  Builder builder(&getContext());
  llvm::DenseMap<Operation *, SmallVector<Attribute>> bindings;
  uint64_t base = 0;
  for (ToggleCandidate &candidate : toggles) {
    if (candidate.width > UINT64_MAX - base) {
      candidate.operation->emitError("coverage toggle inventory is too large");
      signalPassFailure();
      return;
    }
    if (schema.toggleDimensions.size() > UINT32_MAX ||
        candidate.plan.dimensions.size() >
            UINT32_MAX - schema.toggleDimensions.size()) {
      candidate.operation->emitError(
          "coverage toggle type inventory is too large");
      signalPassFailure();
      return;
    }
    candidate.object.typeRoot = schema.toggleDimensions.size();
    schema.toggleObjects.push_back(candidate.object);
    uint32_t dimensionBase = schema.toggleDimensions.size();
    for (coverage::ToggleDimension dimension : candidate.plan.dimensions) {
      dimension.object = candidate.object.id;
      if (dimension.parent != UINT32_MAX)
        dimension.parent += dimensionBase;
      if (dimension.firstChild != UINT32_MAX)
        dimension.firstChild += dimensionBase;
      schema.toggleDimensions.push_back(std::move(dimension));
    }
    if (!candidate.excluded) {
      for (const ToggleBindingSegment &segment : candidate.plan.bindings) {
        if (segment.stateLow > UINT64_MAX - candidate.sourceLow) {
          candidate.operation->emitError(
              "coverage toggle binding offset is too large");
          signalPassFailure();
          return;
        }
        bindings[candidate.canonical].push_back(cov::ToggleBindingAttr::get(
            &getContext(), base + segment.objectLow,
            candidate.sourceLow + segment.stateLow, segment.width));
      }
      cov::mark<cov::ToggleObservable>(candidate.canonical);
    }
    base += candidate.width;
  }

  SmallVector<uint8_t> initialValue((base + 7) / 8, 0);
  SmallVector<uint8_t> initialUnknown((base + 7) / 8, 0);
  uint64_t initialBase = 0;
  for (const ToggleCandidate &candidate : toggles) {
    std::optional<sim::NetResolutionKind> resolution;
    if (auto net = dyn_cast<sim::SimNetDeclOp>(candidate.canonical))
      resolution = net.getResolutionKind();
    for (uint64_t bit = 0; bit != candidate.width; ++bit) {
      const bool fourState = candidate.plan.fourState[bit] != 0;
      bool value = false;
      bool unknown = fourState;
      if (resolution) {
        switch (*resolution) {
        case sim::NetResolutionKind::Tri0:
        case sim::NetResolutionKind::Supply0:
          unknown = false;
          break;
        case sim::NetResolutionKind::Tri1:
        case sim::NetResolutionKind::Supply1:
          value = true;
          unknown = false;
          break;
        case sim::NetResolutionKind::Wire:
        case sim::NetResolutionKind::Tri:
        case sim::NetResolutionKind::UWire:
        case sim::NetResolutionKind::WAnd:
        case sim::NetResolutionKind::WOr:
          // An undriven four-state net starts at Z. Two-state nets coerce
          // the same language value to zero.
          value = fourState;
          unknown = fourState;
          break;
        case sim::NetResolutionKind::TriReg:
          // An uninitialized charge store is X; two-state storage coerces
          // it to zero.
          value = false;
          unknown = fourState;
          break;
        }
      }
      setPackedBit(initialValue, initialBase + bit, value);
      setPackedBit(initialUnknown, initialBase + bit, unknown);
    }
    initialBase += candidate.width;
  }
  for (auto &[operation, values] : bindings)
    cov::set<cov::ToggleBindings>(operation, builder.getArrayAttr(values));
  cov::set<cov::ToggleBitCount>(module, builder.getI64IntegerAttr(base));
  cov::set<cov::ToggleInitialValue>(
      module,
      DenseI8ArrayAttr::get(&getContext(),
                            ArrayRef<int8_t>(reinterpret_cast<const int8_t *>(
                                                 initialValue.data()),
                                             initialValue.size())));
  cov::set<cov::ToggleInitialUnknown>(
      module,
      DenseI8ArrayAttr::get(&getContext(),
                            ArrayRef<int8_t>(reinterpret_cast<const int8_t *>(
                                                 initialUnknown.data()),
                                             initialUnknown.size())));
}

} // namespace talos
