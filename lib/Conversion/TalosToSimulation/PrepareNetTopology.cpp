//===- PrepareNetTopology.cpp - Net connection and driver planning -------===//
//
// Freezes static net equivalences and the driver inventory shared by native
// and bytecode execution.
//
//===----------------------------------------------------------------------===//

#include "PrepareNetTopology.h"
#include "PrepareCaptures.h"

#include "Detail.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/STLExtras.h"

#include <functional>
#include <map>

using namespace mlir;

namespace talos::simlowering {

static sim::Strength lowerDriveStrength(semantic::SVDriveStrength strength) {
  switch (strength) {
  case semantic::SVDriveStrength::Supply:
    return sim::Strength::Supply;
  case semantic::SVDriveStrength::Strong:
    return sim::Strength::Strong;
  case semantic::SVDriveStrength::Pull:
    return sim::Strength::Pull;
  case semantic::SVDriveStrength::Weak:
    return sim::Strength::Weak;
  case semantic::SVDriveStrength::HighZ:
    return sim::Strength::HighZ;
  }
  llvm_unreachable("unknown SystemVerilog drive strength");
}

static std::pair<sim::Strength, sim::Strength>
getDriverStrengths(Operation *unit) {
  // IEEE 1800-2017 10.3.4 and 28.3.2 specify strong as the default for
  // continuous assignments and ordinary gates. Pull sources instead default
  // to pull strength (28.10).
  sim::Strength defaultStrength = sim::Strength::Strong;
  bool pullup = false;
  bool pulldown = false;
  bool resistiveMos = false;
  if (auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit)) {
    auto name = primitive->getAttrOfType<StringAttr>("primitive_name");
    pullup = name && name.getValue() == "pullup";
    pulldown = name && name.getValue() == "pulldown";
    resistiveMos =
        name && (name.getValue() == "rnmos" || name.getValue() == "rpmos" ||
                 name.getValue() == "rcmos");
    if (pullup || pulldown)
      defaultStrength = sim::Strength::Pull;
    // A resistive MOS device reduces the ordinary strong source level to the
    // pull level for its static output driver.
    if (resistiveMos)
      defaultStrength = sim::Strength::Pull;
  }
  sim::Strength strength0 = defaultStrength;
  sim::Strength strength1 = defaultStrength;
  std::optional<semantic::SVDriveStrength> semanticStrength0;
  std::optional<semantic::SVDriveStrength> semanticStrength1;
  auto readStrengths = [&](auto op) {
    semanticStrength0 = op.getDriveStrength0();
    semanticStrength1 = op.getDriveStrength1();
  };
  if (auto assignment = dyn_cast<semantic::SVContinuousAssignSymbolOp>(unit))
    readStrengths(assignment);
  else if (auto primitive =
               dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit))
    readStrengths(primitive);
  else if (auto net = dyn_cast<semantic::SVNetSymbolOp>(unit))
    readStrengths(net);
  else if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit))
    readStrengths(connection);
  if (semanticStrength0)
    strength0 = lowerDriveStrength(*semanticStrength0);
  if (semanticStrength1)
    strength1 = lowerDriveStrength(*semanticStrength1);
  // IEEE 1800-2017 28.10: only the strength1 of a pullup and strength0 of a
  // pulldown has meaning. Canonicalize the ignored polarity instead of
  // retaining source metadata that must never become observable.
  if (pullup)
    strength0 = sim::Strength::Pull;
  if (pulldown)
    strength1 = sim::Strength::Pull;
  return {strength0, strength1};
}

static bool usesStrengthBanks(Operation *unit) {
  auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto name = primitive ? primitive->getAttrOfType<StringAttr>("primitive_name")
                        : StringAttr{};
  return name && (name.getValue() == "bufif0" || name.getValue() == "bufif1" ||
                  name.getValue() == "notif0" || name.getValue() == "notif1" ||
                  name.getValue() == "nmos" || name.getValue() == "pmos" ||
                  name.getValue() == "cmos" || name.getValue() == "rnmos" ||
                  name.getValue() == "rpmos" || name.getValue() == "rcmos");
}

static bool isControlledPassSwitch(Operation *unit) {
  auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto name = primitive ? primitive->getAttrOfType<StringAttr>("primitive_name")
                        : StringAttr{};
  return name &&
         (name.getValue() == "tranif0" || name.getValue() == "tranif1" ||
          name.getValue() == "rtranif0" || name.getValue() == "rtranif1");
}

// Whether two expressions of the source are the same but for the identity of
// their nodes.
static bool isSameSourceExpression(Operation *left, Operation *right) {
  if (left->getName() != right->getName())
    return false;
  NamedAttrList leftAttrs(left->getAttrDictionary());
  NamedAttrList rightAttrs(right->getAttrDictionary());
  leftAttrs.erase("node_id");
  rightAttrs.erase("node_id");
  if (leftAttrs.getDictionary(left->getContext()) !=
      rightAttrs.getDictionary(right->getContext()))
    return false;
  SmallVector<Operation *> leftChildren = getChildren(left);
  SmallVector<Operation *> rightChildren = getChildren(right);
  return leftChildren.size() == rightChildren.size() &&
         llvm::all_of(llvm::zip_equal(leftChildren, rightChildren),
                      [](auto pair) {
                        return isSameSourceExpression(std::get<0>(pair),
                                                      std::get<1>(pair));
                      });
}

static bool isPassSwitch(Operation *unit) {
  auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto name = primitive ? primitive->getAttrOfType<StringAttr>("primitive_name")
                        : StringAttr{};
  return name &&
         (name.getValue() == "tran" || name.getValue() == "rtran" ||
          name.getValue() == "tranif0" || name.getValue() == "tranif1" ||
          name.getValue() == "rtranif0" || name.getValue() == "rtranif1");
}

static bool isMosSwitch(Operation *unit) {
  auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto name = primitive ? primitive->getAttrOfType<StringAttr>("primitive_name")
                        : StringAttr{};
  return name && (name.getValue() == "nmos" || name.getValue() == "pmos" ||
                  name.getValue() == "cmos" || name.getValue() == "rnmos" ||
                  name.getValue() == "rpmos" || name.getValue() == "rcmos");
}

/// The clocking variable of which a synchronous drive selects bits, elements or
/// members (IEEE 1800-2023 14.16).
static Operation *peelClockingOutputSelects(Operation *destination) {
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(destination) ||
         (isa<semantic::SVMemberAccessExpressionOp>(destination) &&
          destination->hasAttr("field_ordinal"))) {
    SmallVector<Operation *> children = getChildren(destination);
    if (children.empty())
      return nullptr;
    destination = children.front();
  }
  return destination;
}

FailureOr<ContinuousDriverMap>
materializeNetTopology(SmallVectorImpl<Operation *> &sourceUnits,
                       const PreparedPortAliases &ports,
                       ArrayRef<semantic::SVSystemTimingCheckSymbolOp>
                           delayedSignalCopies,
                       const llvm::StringMap<Operation *> &semanticSymbols,
                       llvm::StringMap<DescriptorInfo> &descriptors,
                       const PreparedScopeDeclarations &scopes,
                       OpBuilder &builder) {
  struct NetRun {
    DescriptorInfo descriptor;
    uint64_t offset;
    uint64_t width;
    std::string path;
    std::optional<uint64_t> nodeId;
    Operation *primitiveTerminalSource = nullptr;
    /// Bits that a select names and that do not exist.
    bool missing = false;
    /// The bits that are driven, as offset and width; null when not known.
    std::optional<std::pair<uint64_t, uint64_t>> reachable =
        std::pair(offset, width);
  };
  // The bits of a net, or of the part of one that a modport expression names
  // (IEEE 1800-2023 25.5.4), as a run of bits of the whole net.
  auto appendNetRun = [&](const DescriptorInfo &descriptor, StringRef path,
                          std::optional<uint64_t> nodeId,
                          SmallVectorImpl<NetRun> &runs) {
    std::optional<unsigned> width =
        analysis::getSimulationStorageBitWidth(descriptor.type);
    if (width)
      runs.push_back(
          {descriptor, descriptor.viewOffset, *width, path.str(), nodeId});
    return width.has_value();
  };
  auto appendInterconnectLeaves = [&](StringRef root,
                                      SmallVectorImpl<NetRun> &runs) {
    auto symbol = semanticSymbols.find(root);
    auto net = symbol == semanticSymbols.end()
                   ? semantic::SVNetSymbolOp{}
                   : dyn_cast<semantic::SVNetSymbolOp>(symbol->second);
    auto definitions =
        net ? sim::get<sim::metadata::InterconnectLeaves>(net) : ArrayAttr{};
    if (!definitions) {
      std::string prefix = (root + Twine("[")).str();
      SmallVector<std::pair<StringRef, const DescriptorInfo *>> matches;
      for (const auto &entry : descriptors)
        if (entry.getKey().starts_with(prefix) &&
            entry.second.kind == DescriptorInfo::Kind::Net)
          matches.push_back({entry.getKey(), &entry.second});
      llvm::sort(matches, [](const auto &lhs, const auto &rhs) {
        return lhs.second->id < rhs.second->id;
      });
      for (const auto &[path, descriptor] : matches)
        if (!appendNetRun(*descriptor, path, std::nullopt, runs))
          return false;
      return !matches.empty();
    }
    for (auto definition :
         definitions.getAsRange<sim::InterconnectLeafAttr>()) {
      StringAttr path = definition.getPath();
      auto descriptor = descriptors.find(path.getValue());
      if (descriptor == descriptors.end() ||
          descriptor->second.kind != DescriptorInfo::Kind::Net)
        return false;
      if (!appendNetRun(descriptor->second, path.getValue(), std::nullopt,
                        runs))
        return false;
    }
    return !runs.empty();
  };
  // The value of a constant index, or null when it is not constant. It holds
  // no number when that cannot name an element: an x or z, or a huge one.
  auto constantIndex =
      [&](Operation *node) -> std::optional<std::optional<int64_t>> {
    // Elaboration folds generate-time index arithmetic such as `chain[i+1]`,
    // so a folded spelling names the driven bits as exactly as a literal.
    std::optional<StringRef> spelling = getElaboratedConstantSpelling(node);
    if (!spelling)
      if (auto reference =
              node->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
        if (auto symbol = semanticSymbols.find(reference.getLeafReference());
            symbol != semanticSymbols.end())
          if (auto constant =
                  symbol->second->getAttrOfType<StringAttr>("constant_value"))
            spelling = constant.getValue();
    if (!spelling)
      return std::nullopt;
    auto value = parseConstantIndex(node, *spelling, getSemanticLocation(node));
    if (failed(value))
      return std::nullopt;
    if (!*value || !(**value).isSignedIntN(62))
      return std::optional<int64_t>();
    return std::optional<int64_t>((**value).getSExtValue());
  };
  auto totalWidth = [](ArrayRef<NetRun> runs) {
    uint64_t width = 0;
    for (const NetRun &run : runs)
      width += run.width;
    return width;
  };
  // Appends the bits [low, low + width) of `runs`, which start at the LSB, and
  // returns whether all of them exist.
  auto sliceRuns = [](ArrayRef<NetRun> runs, uint64_t low, uint64_t width,
                      SmallVectorImpl<NetRun> &result) {
    size_t before = result.size();
    uint64_t cursor = 0;
    for (const NetRun &run : runs) {
      if (width == 0)
        break;
      if (cursor + run.width <= low) {
        cursor += run.width;
        continue;
      }
      uint64_t inside = low > cursor ? low - cursor : 0;
      uint64_t selected = std::min(width, run.width - inside);
      NetRun &part = result.emplace_back(run);
      part.offset += inside;
      part.width = selected;
      part.reachable = std::pair(part.offset, selected);
      low += selected;
      width -= selected;
      cursor += run.width;
    }
    if (width != 0)
      result.truncate(before);
    return width == 0;
  };
  std::function<bool(Operation *, SmallVectorImpl<NetRun> &)> flattenNetExpr;
  // Whether the runs of `expression` start at its LSB. The leaves of an
  // interconnect, which have no node, are in the order of their declaration,
  // and the elements of an unpacked value start at the first.
  auto startsAtLSB = [](Operation *expression, ArrayRef<NetRun> runs) {
    if (runs.size() == 1)
      return true;
    FailureOr<Type> type = queryNormalizedSemanticType(expression);
    return succeeded(type) && sim::getPackedWidth(*type).has_value() &&
           llvm::all_of(runs, [](const NetRun &run) {
             return run.nodeId.has_value() || run.missing;
           });
  };
  // Appends the runs that `flatten` finds for the operands of a concatenation
  // or of a packed assignment pattern, which is the concatenation of its
  // elements (10.9). Null for another expression.
  auto flattenOperands =
      [&](Operation *expression, SmallVectorImpl<NetRun> &runs,
          function_ref<bool(Operation *, SmallVectorImpl<NetRun> &)> flatten)
      -> std::optional<bool> {
    SmallVector<Operation *> children = getChildren(expression);
    if (isa<semantic::SVConcatenationExpressionOp>(expression))
      return llvm::all_of(llvm::reverse(children), [&](Operation *child) {
        return flatten(child, runs);
      });
    if (!isa<semantic::SVSimpleAssignmentPatternExpressionOp>(expression))
      return std::nullopt;
    FailureOr<Type> type = queryNormalizedSemanticType(expression);
    std::optional<unsigned> width =
        succeeded(type) ? sim::getPackedWidth(*type) : std::nullopt;
    // A single operand can also stand for the whole value.
    bool whole = children.size() == 1;
    if (!width ||
        (!whole && children.size() != sim::getAggregateNumElements(*type)))
      return false;
    for (unsigned ordinal = children.size(); ordinal-- != 0;) {
      uint64_t expected = *width;
      if (!whole) {
        auto element = sim::getAggregateProvenanceSubelement(*type, ordinal);
        if (!element)
          return false;
        expected = element->second;
      }
      SmallVector<NetRun> operand;
      if (!flatten(getPatternOperand(children[ordinal]), operand) ||
          totalWidth(operand) != expected)
        return false;
      llvm::append_range(runs, operand);
    }
    return true;
  };
  flattenNetExpr = [&](Operation *expression,
                       SmallVectorImpl<NetRun> &runs) -> bool {
    if (!expression)
      return false;
    if (auto leafPath =
            sim::get<sim::metadata::InterconnectLeafPath>(expression)) {
      auto descriptor = descriptors.find(leafPath.getValue());
      if (descriptor == descriptors.end() ||
          descriptor->second.kind != DescriptorInfo::Kind::Net)
        return false;
      std::optional<uint64_t> nodeId;
      if (auto id = expression->getAttrOfType<IntegerAttr>("node_id"))
        nodeId = id.getValue().getZExtValue();
      return appendNetRun(descriptor->second, leafPath.getValue(), nodeId,
                          runs);
    }
    if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(expression)) {
      auto descriptor = descriptors.find(named.getReferencedPath());
      if (descriptor == descriptors.end())
        return appendInterconnectLeaves(named.getReferencedPath(), runs);
      if (descriptor->second.kind != DescriptorInfo::Kind::Net)
        return false;
      std::optional<uint64_t> nodeId;
      if (auto id = named->getAttrOfType<IntegerAttr>("node_id"))
        nodeId = id.getValue().getZExtValue();
      return appendNetRun(descriptor->second, named.getReferencedPath(), nodeId,
                          runs);
    }
    if (auto hierarchical =
            dyn_cast<semantic::SVHierarchicalValueExpressionOp>(expression)) {
      auto descriptor = descriptors.find(hierarchical.getReferencedPath());
      if (descriptor == descriptors.end())
        return appendInterconnectLeaves(hierarchical.getReferencedPath(), runs);
      if (descriptor->second.kind != DescriptorInfo::Kind::Net)
        return false;
      std::optional<uint64_t> nodeId;
      if (auto id = hierarchical->getAttrOfType<IntegerAttr>("node_id"))
        nodeId = id.getValue().getZExtValue();
      return appendNetRun(descriptor->second, hierarchical.getReferencedPath(),
                          nodeId, runs);
    }
    if (std::optional<bool> flattened =
            flattenOperands(expression, runs, flattenNetExpr))
      return *flattened;
    if (auto member =
            dyn_cast<semantic::SVMemberAccessExpressionOp>(expression)) {
      SmallVector<Operation *> children = getChildren(expression);
      if (children.empty())
        return false;
      SmallVector<NetRun> base;
      if (!flattenNetExpr(children.front(), base) ||
          !startsAtLSB(children.front(), base))
        return false;
      FailureOr<Type> sourceType =
          queryNormalizedSemanticType(children.front());
      auto ordinal = member->getAttrOfType<IntegerAttr>("field_ordinal");
      if (failed(sourceType) || !ordinal || ordinal.getValue().isNegative() ||
          ordinal.getValue().getActiveBits() > 32)
        return false;
      auto subelement = sim::getAggregateProvenanceSubelement(
          *sourceType, static_cast<unsigned>(ordinal.getInt()));
      FailureOr<Type> resultType = queryNormalizedSemanticType(expression);
      std::optional<unsigned> resultWidth =
          succeeded(resultType)
              ? analysis::getSimulationStorageBitWidth(*resultType)
              : std::nullopt;
      return subelement && resultWidth &&
             sliceRuns(base, subelement->first, *resultWidth, runs);
    }
    if (!isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(expression))
      return false;

    SmallVector<Operation *> children = getChildren(expression);
    // Collapsing a port connection would skip evaluation of its index
    // on every change of the source (4.9.1, 23.3.3).
    if (children.size() < 2 || hasRuntimePrefixIndex(expression))
      return false;
    SmallVector<NetRun> base;
    if (!flattenNetExpr(children.front(), base) ||
        !startsAtLSB(children.front(), base))
      return false;
    const uint64_t baseWidth = totalWidth(base);
    auto literalValue = [&](Operation *node) -> std::optional<int64_t> {
      return constantIndex(node).value_or(std::nullopt);
    };
    std::optional<int64_t> first = literalValue(children[1]);
    if (!first)
      return false;
    FailureOr<Type> normalizedSource =
        queryNormalizedSemanticType(children.front());
    FailureOr<Type> resultType = queryNormalizedSemanticType(expression);
    std::optional<unsigned> width =
        succeeded(resultType)
            ? analysis::getSimulationStorageBitWidth(*resultType)
            : std::nullopt;
    if (failed(normalizedSource) || !width)
      return false;

    if (isa<semantic::SVElementSelectExpressionOp>(expression) &&
        isa<sim::PackedArrayType, sim::UnpackedArrayType>(*normalizedSource)) {
      std::optional<unsigned> ordinal =
          sim::getArrayElementOrdinal(*normalizedSource, *first);
      if (!ordinal)
        return false;
      auto subelement =
          sim::getAggregateProvenanceSubelement(*normalizedSource, *ordinal);
      return subelement && sliceRuns(base, subelement->first, *width, runs);
    }

    auto sourceType =
        children.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!sourceType)
      return false;
    std::optional<int64_t> right;
    bool descending = true;
    if (auto integral =
            dyn_cast<semantic::IntegralType>(sourceType.getValue())) {
      right = integral.getRight();
      descending = integral.getLeft() >= integral.getRight();
    } else if (auto packed = dyn_cast<semantic::RangedPackedArrayType>(
                   sourceType.getValue())) {
      right = packed.getRight();
      descending = packed.getLeft() >= packed.getRight();
    } else if (isa<sim::PackedStructType, sim::PackedUnionType>(
                   *normalizedSource)) {
      // A packed record can be selected as a vector with range [N-1:0].
      right = 0;
    }
    if (!right)
      return false;
    uint64_t elementSpan = 1;
    if (auto packed = dyn_cast<sim::PackedArrayType>(*normalizedSource)) {
      std::optional<uint64_t> span =
          sim::getProvenanceSpan(packed.getElementType());
      if (!span || *span == 0)
        return false;
      elementSpan = *span;
    }
    auto physical = [&](int64_t index) -> std::optional<uint64_t> {
      llvm::APInt selected(65, static_cast<uint64_t>(index), true);
      llvm::APInt boundary(65, static_cast<uint64_t>(*right), true);
      llvm::APInt offset =
          descending ? selected - boundary : boundary - selected;
      if (offset.isNegative() || offset.getActiveBits() > 64)
        return std::nullopt;
      uint64_t scalarOffset = offset.getZExtValue();
      if (scalarOffset != 0 && elementSpan > UINT64_MAX / scalarOffset)
        return std::nullopt;
      return scalarOffset * elementSpan;
    };
    std::optional<uint64_t> low = physical(*first);
    if (!low)
      return false;
    auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(expression);
    if (range &&
        range.getSelectionKind() == semantic::SVRangeSelectionKind::Simple) {
      std::optional<int64_t> second = literalValue(children[2]);
      if (!second)
        return false;
      std::optional<uint64_t> other = physical(*second);
      if (!other)
        return false;
      low = std::min(*low, *other);
    } else if (range) {
      bool baseNamesHighBit =
          (descending && range.getSelectionKind() ==
                             semantic::SVRangeSelectionKind::IndexedDown) ||
          (!descending && range.getSelectionKind() ==
                              semantic::SVRangeSelectionKind::IndexedUp);
      if (baseNamesHighBit) {
        if (*width < elementSpan || *low < *width - elementSpan)
          return false;
        *low -= *width - elementSpan;
      }
    }
    return *low <= baseWidth && *width <= baseWidth - *low &&
           sliceRuns(base, *low, *width, runs);
  };

  std::function<bool(Operation *)> referencesUWireNet;
  referencesUWireNet = [&](Operation *expression) {
    if (!expression)
      return false;
    if (isa<semantic::SVNamedValueExpressionOp,
            semantic::SVHierarchicalValueExpressionOp>(expression)) {
      auto path = expression->getAttrOfType<StringAttr>("referenced_path");
      auto descriptor =
          path ? descriptors.find(path.getValue()) : descriptors.end();
      return descriptor != descriptors.end() &&
             descriptor->second.kind == DescriptorInfo::Kind::Net &&
             descriptor->second.netKind == sim::NetResolutionKind::UWire;
    }
    SmallVector<Operation *> children = getChildren(expression);
    if (isa<semantic::SVAssignmentExpressionOp,
            semantic::SVMemberAccessExpressionOp,
            semantic::SVElementSelectExpressionOp,
            semantic::SVRangeSelectExpressionOp>(expression))
      return !children.empty() && referencesUWireNet(children.front());
    if (isa<semantic::SVConcatenationExpressionOp,
            semantic::SVStreamingConcatenationExpressionOp,
            semantic::SVSimpleAssignmentPatternExpressionOp>(expression))
      return llvm::any_of(children, referencesUWireNet);
    return false;
  };

  bool invalid = false;
  // Keep the net pair ahead of offsets in the sort key. This lets a wide port
  // collapse become one run even when the same declaration connects to
  // several other declarations; sorting by the lhs bit first would interleave
  // those peers and expand every real/vector connection into scalar records.
  using StaticEdgeKey = std::tuple<uint64_t, uint64_t, uint64_t, uint64_t>;
  struct StaticEdgeMetadata {
    uint64_t scopeId;
    std::string provenance;
    Location location;
    bool rhsDominates;
  };
  std::map<StaticEdgeKey, StaticEdgeMetadata> staticEdges;
  auto portDominance = [&](sim::NetResolutionKind internal,
                           sim::NetResolutionKind external) {
    // IEEE 1800-2017 Table 23-1. `tri`, `triand`, and `trior` have already
    // been canonicalized to their functionally identical resolution kinds.
    bool internalDominates = false;
    bool warn = false;
    switch (internal) {
    case sim::NetResolutionKind::Wire:
    case sim::NetResolutionKind::Tri:
      break;
    case sim::NetResolutionKind::WAnd:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri;
      warn = external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::TriReg ||
             external == sim::NetResolutionKind::Tri0 ||
             external == sim::NetResolutionKind::Tri1 ||
             external == sim::NetResolutionKind::UWire;
      break;
    case sim::NetResolutionKind::WOr:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::TriReg ||
             external == sim::NetResolutionKind::Tri0 ||
             external == sim::NetResolutionKind::Tri1 ||
             external == sim::NetResolutionKind::UWire;
      break;
    case sim::NetResolutionKind::Tri0:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri ||
                          external == sim::NetResolutionKind::TriReg;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::Tri1 ||
             external == sim::NetResolutionKind::UWire;
      break;
    case sim::NetResolutionKind::Tri1:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri ||
                          external == sim::NetResolutionKind::TriReg;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::Tri0 ||
             external == sim::NetResolutionKind::UWire;
      break;
    case sim::NetResolutionKind::UWire:
      internalDominates = external != sim::NetResolutionKind::UWire &&
                          external != sim::NetResolutionKind::Supply0 &&
                          external != sim::NetResolutionKind::Supply1;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::TriReg ||
             external == sim::NetResolutionKind::Tri0 ||
             external == sim::NetResolutionKind::Tri1;
      break;
    case sim::NetResolutionKind::Supply0:
      internalDominates = external != sim::NetResolutionKind::Supply0 &&
                          external != sim::NetResolutionKind::Supply1;
      warn = external == sim::NetResolutionKind::Supply1;
      break;
    case sim::NetResolutionKind::Supply1:
      internalDominates = external != sim::NetResolutionKind::Supply0 &&
                          external != sim::NetResolutionKind::Supply1;
      warn = external == sim::NetResolutionKind::Supply0;
      break;
    case sim::NetResolutionKind::TriReg:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::UWire;
      break;
    }
    return std::pair(!internalDominates, warn);
  };
  // `source` is the port connection or alias that joins `lhs` to `rhs`; only
  // an inout port may leave bits of either side unjoined.
  auto appendStaticConnections =
      [&](Operation *source, StringRef provenance, bool allowPartial,
          ArrayRef<NetRun> lhs, ArrayRef<NetRun> rhs) -> std::optional<bool> {
    size_t lhsIndex = 0, rhsIndex = 0;
    uint64_t lhsConsumed = 0, rhsConsumed = 0;
    bool emittedNetTypeWarning = false;
    while (lhsIndex != lhs.size() && rhsIndex != rhs.size()) {
      const NetRun &left = lhs[lhsIndex];
      const NetRun &right = rhs[rhsIndex];
      uint64_t width =
          std::min(left.width - lhsConsumed, right.width - rhsConsumed);
      uint64_t leftOffset = left.offset + lhsConsumed;
      uint64_t rightOffset = right.offset + rhsConsumed;
      for (uint64_t bit = 0; bit != width; ++bit) {
        StaticEdgeKey edge{left.descriptor.id, right.descriptor.id,
                           leftOffset + bit, rightOffset + bit};
        StaticEdgeKey reverse{right.descriptor.id, left.descriptor.id,
                              rightOffset + bit, leftOffset + bit};
        // IEEE 1800-2017 Table 23-1. `left` is the internal endpoint and
        // `right` is the external actual here.
        auto [rhsDominates, warn] =
            portDominance(left.descriptor.netKind, right.descriptor.netKind);
        if (warn && !emittedNetTypeWarning) {
          emitWarning(getSemanticLocation(source))
              << "dissimilar net types require a port-collapse warning";
          emittedNetTypeWarning = true;
        }
        if (reverse < edge) {
          edge = reverse;
          rhsDominates = !rhsDominates;
        }
        if (std::get<0>(edge) == std::get<1>(edge) &&
            std::get<2>(edge) == std::get<3>(edge))
          continue;
        StaticEdgeMetadata metadata{scopes.lookup(source), provenance.str(),
                                    getSemanticLocation(source), rhsDominates};
        auto [found, inserted] = staticEdges.try_emplace(edge, metadata);
        if (!inserted && found->second.rhsDominates != metadata.rhsDominates) {
          emitError(getSemanticLocation(source))
              << "static net connection has conflicting dominating sides";
          invalid = true;
          return std::nullopt;
        }
        if (!inserted &&
            std::tie(metadata.scopeId, metadata.provenance) <
                std::tie(found->second.scopeId, found->second.provenance))
          found->second = std::move(metadata);
      }
      lhsConsumed += width;
      rhsConsumed += width;
      if (lhsConsumed == left.width) {
        ++lhsIndex;
        lhsConsumed = 0;
      }
      if (rhsConsumed == right.width) {
        ++rhsIndex;
        rhsConsumed = 0;
      }
    }
    bool fullyMerged = lhsIndex == lhs.size() && rhsIndex == rhs.size();
    if (!fullyMerged && !allowPartial) {
      emitError(getSemanticLocation(source))
          << "static net connection has incompatible endpoint widths";
      invalid = true;
      return std::nullopt;
    }
    return fullyMerged;
  };

  // The leaves of an interconnect array are separate nets (IEEE 1800-2023
  // 6.6.8), so an unpacked-array net connected to them pairs element by
  // element (23.3.3) instead of across its padded storage.
  std::function<void(const NetRun &, Type, uint64_t, SmallVectorImpl<NetRun> &)>
      appendElementRuns;
  appendElementRuns = [&](const NetRun &run, Type type, uint64_t offset,
                          SmallVectorImpl<NetRun> &runs) {
    if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
      for (unsigned ordinal = 0, count = sim::getAggregateNumElements(array);
           ordinal != count; ++ordinal)
        if (auto subelement =
                sim::getAggregateProvenanceSubelement(array, ordinal))
          appendElementRuns(run, sim::getAggregateElementType(array, ordinal),
                            offset + subelement->first, runs);
      return;
    }
    NetRun element = run;
    element.offset = offset;
    element.width = analysis::getSimulationStorageBitWidth(type).value_or(0);
    runs.push_back(std::move(element));
  };
  auto splitUnpackedArrayRuns = [&](SmallVectorImpl<NetRun> &runs) {
    SmallVector<NetRun> split;
    for (const NetRun &run : runs) {
      std::optional<unsigned> width =
          analysis::getSimulationStorageBitWidth(run.descriptor.type);
      if (isa<sim::UnpackedArrayType>(run.descriptor.type) &&
          run.offset == run.descriptor.viewOffset && width &&
          run.width == *width)
        appendElementRuns(run, run.descriptor.type, run.offset, split);
      else
        split.push_back(run);
    }
    runs.assign(split.begin(), split.end());
  };

  for (auto connection : ports.connections) {
    StringRef internalPath = connection.getInternalPath().value_or(StringRef{});
    // The port is the variable it connects to.
    if (connection.getDirection() == semantic::SVArgumentDirection::Ref ||
        ports.refViews.contains(internalPath))
      continue;
    auto internalDescriptor = descriptors.find(internalPath);
    SmallVector<NetRun> implicitInternalLeaves;
    bool hasImplicitInternalLeaves =
        internalDescriptor == descriptors.end() &&
        appendInterconnectLeaves(internalPath, implicitInternalLeaves);
    if (internalDescriptor == descriptors.end() && !hasImplicitInternalLeaves) {
      if (connection.getInterfaceInstanceSymbol() ||
          isa<semantic::UntypedType, semantic::VoidType>(
              connection.getFormalType()))
        continue;
      emitError(getSemanticLocation(connection))
          << "port internal endpoint has no flattened descriptor";
      invalid = true;
      continue;
    }
    Operation *actual = getPortActualLValue(connection);
    if (!actual) {
      if (connection.getUnconnectedDriveValue())
        sourceUnits.push_back(connection);
      continue;
    }

    SmallVector<NetRun> lhs, rhs;
    Operation *internalExpression =
        getSingleRegionRoot(connection.getInternal());
    bool internalNet = false;
    if (internalExpression) {
      internalNet = flattenNetExpr(internalExpression, lhs);
    } else if (hasImplicitInternalLeaves) {
      lhs = std::move(implicitInternalLeaves);
      internalNet = true;
    } else if (internalDescriptor != descriptors.end() &&
               internalDescriptor->second.kind == DescriptorInfo::Kind::Net) {
      internalNet = appendNetRun(internalDescriptor->second, internalPath,
                                 std::nullopt, lhs);
    }
    Operation *staticActual = actual;
    if (connection.getDirection() == semantic::SVArgumentDirection::InOut) {
      auto conversion = dyn_cast<semantic::SVConversionExpressionOp>(actual);
      auto implicit = conversion
                          ? conversion->getAttrOfType<BoolAttr>("is_implicit")
                          : BoolAttr{};
      if (conversion && implicit && implicit.getValue()) {
        SmallVector<Operation *> converted = getChildren(conversion);
        if (converted.size() == 1) {
          FailureOr<Type> source =
              queryNormalizedSemanticType(converted.front());
          FailureOr<Type> target = queryNormalizedSemanticType(conversion);
          Type sourceScalar =
              succeeded(source) ? sim::getPackedScalarType(*source) : Type{};
          Type targetScalar =
              succeeded(target) ? sim::getPackedScalarType(*target) : Type{};
          // Port coercion can leave an assignment-sized wrapper around an
          // otherwise direct net actual. For the non-strength-reducing
          // transistor connection required by 23.3.3, only the overlapping
          // low bits are merged; an extension or truncation is not an
          // executable conversion. Limit this peel to representation-equal
          // two-state or four-state packed scalars.
          if ((isa<IntegerType>(sourceScalar) &&
               isa<IntegerType>(targetScalar)) ||
              (isa<sim::LogicType>(sourceScalar) &&
               isa<sim::LogicType>(targetScalar)))
            staticActual = converted.front();
        }
      }
    }
    bool actualNet = flattenNetExpr(staticActual, rhs);
    bool hasUWireSide =
        (internalDescriptor != descriptors.end() &&
         internalDescriptor->second.kind == DescriptorInfo::Kind::Net &&
         internalDescriptor->second.netKind == sim::NetResolutionKind::UWire) ||
        referencesUWireNet(actual);
    // IEEE 1800-2023 32.4.4: an SDF-annotated interconnect delay separates the
    // load port's net from the net that drives it, so the connection is a
    // delayed driver and not a collapse (23.3.3.7).
    // A selected isolation connection retains an executable output actor
    // even if both endpoints are nets (IEEE 1801-2018 9.8, upf.txt:14929-14951).
    bool isolated = ports.isolationConnections.contains(connection);
    if (internalNet && actualNet && !isolated &&
        !connection->hasAttr("sdf_interconnect")) {
      if (totalWidth(lhs) != totalWidth(rhs)) {
        splitUnpackedArrayRuns(lhs);
        splitUnpackedArrayRuns(rhs);
      }
      std::optional<bool> fullyMerged = appendStaticConnections(
          connection,
          semantic::stringifySVPortConnectionKind(connection.getProvenance()),
          connection.getDirection() == semantic::SVArgumentDirection::InOut,
          lhs, rhs);
      if (fullyMerged && !*fullyMerged && hasUWireSide)
        emitWarning(getSemanticLocation(connection))
            << "uwire port connection was not fully merged into a single "
               "simulated net";
      continue;
    }
    if (connection.getDirection() == semantic::SVArgumentDirection::InOut) {
      emitError(getSemanticLocation(connection))
          << "inout port requires a representation-compatible static net "
             "connection";
      invalid = true;
      continue;
    }
    if (hasUWireSide && !isolated)
      emitWarning(getSemanticLocation(connection))
          << "uwire port connection was not fully merged into a single "
             "simulated net";
    sourceUnits.push_back(connection);
  }

  // IEEE 1800-2023 10.11: the members of an alias share the physical nets of
  // their bits. Join every member to the first one bit by bit; the overlay
  // follows packed-union rules, so both sides count from their LSB.
  for (auto alias : ports.partialNetAliases) {
    SmallVector<Operation *> members = getChildren(alias);
    SmallVector<NetRun> first;
    if (members.size() < 2 || !flattenNetExpr(members.front(), first)) {
      emitError(getSemanticLocation(alias))
          << "net alias member is not a static net selection";
      invalid = true;
      continue;
    }
    for (Operation *member : ArrayRef(members).drop_front()) {
      SmallVector<NetRun> runs;
      if (!flattenNetExpr(member, runs) ||
          totalWidth(runs) != totalWidth(first)) {
        emitError(getSemanticLocation(member))
            << "net alias member is not a static net selection of the same "
               "width";
        invalid = true;
        break;
      }
      if (!appendStaticConnections(alias, "alias", /*allowPartial=*/false,
                                   first, runs))
        break;
    }
  }

  // IEEE 1800-2023 31.9.4: a delayed reference or data signal that carries no
  // delay is a copy of the original, so it shares that signal's net.
  for (semantic::SVSystemTimingCheckSymbolOp check : delayedSignalCopies) {
    auto children = check->getAttrOfType<DenseI64ArrayAttr>(
        "timing_check_arg_expression_children");
    SmallVector<Operation *> roots = getChildren(check);
    for (auto [original, delayed] : {std::pair{0u, 7u}, std::pair{1u, 8u}}) {
      if (!children || delayed >= children.size() ||
          children[original] < 0 || children[delayed] < 0)
        continue;
      SmallVector<NetRun> first, copy;
      // Slang binds a delayed signal as the output of the check, so it arrives
      // as the left side of an assignment.
      Operation *delayedRoot = roots[children[delayed]];
      if (isa<semantic::SVAssignmentExpressionOp>(delayedRoot))
        delayedRoot = getChildren(delayedRoot).front();
      bool a = flattenNetExpr(roots[children[original]], first);
      bool b = flattenNetExpr(delayedRoot, copy);
      if (!a || !b ||
          totalWidth(first) != totalWidth(copy)) {
        emitError(getSemanticLocation(check))
            << "IEEE 1800-2023 31.9.4 delayed signal must be a net of the "
               "same width as its original";
        invalid = true;
        break;
      }
      if (!appendStaticConnections(check, "alias", /*allowPartial=*/false,
                                   first, copy))
        break;
    }
  }

  // IEEE 1800-2017 28.8 and 28.12: a tran-family channel is
  // electrical topology, not two continuously evaluated feedback processes.
  // Preserve the terminal nets as distinct nodes so terminal-local strength
  // and driver introspection remain observable.
  uint64_t nextPassSwitchId = 0;
  llvm::DenseMap<Operation *, SmallVector<Operation *>> passArrayMembers;
  for (Operation *unit : sourceUnits)
    if (isPassSwitch(unit))
      if (Operation *parent = unit->getParentOp();
          isa_and_nonnull<semantic::SVInstanceArraySymbolOp>(parent))
        passArrayMembers[parent].push_back(unit);
  // IEEE 1800-2023 28.3.6: a control of one bit controls every element of an
  // array, and one of a bit per element gives each its own.
  llvm::DenseMap<Operation *, bool> sharedArrayControls;
  auto hasSharedArrayControl = [&](Operation *array,
                                   ArrayRef<Operation *> members) {
    auto [entry, inserted] = sharedArrayControls.try_emplace(array, false);
    if (inserted) {
      auto control = [](Operation *member) -> Operation * {
        SmallVector<Operation *> roots = getChildren(member);
        llvm::erase_if(roots, [](Operation *root) {
          return isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(
              root);
        });
        return roots.size() == 3 ? roots.back() : nullptr;
      };
      Operation *first = control(members.front());
      entry->second =
          first && llvm::all_of(members.drop_front(), [&](Operation *member) {
            Operation *other = control(member);
            return other && isSameSourceExpression(first, other);
          });
    }
    return entry->second;
  };
  llvm::DenseMap<Operation *, uint64_t> sharedArrayControlGroups;
  std::set<
      std::tuple<Operation *, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t>>
      sharedArrayEdges;
  SmallVector<Operation *> executableUnits;
  executableUnits.reserve(sourceUnits.size());
  for (Operation *unit : sourceUnits) {
    auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
    auto isDelay = [](Operation *operation) {
      return isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(
          operation);
    };
    auto getTerminals = [&]() {
      SmallVector<Operation *> terminals = getChildren(unit);
      llvm::erase_if(terminals, isDelay);
      return terminals;
    };
    bool runtimeDelay = primitive && getRuntimePropagationDelay(unit);
    auto name = primitive
                    ? primitive->getAttrOfType<StringAttr>("primitive_name")
                    : StringAttr{};
    bool controlled = isControlledPassSwitch(unit);
    bool topologyMos = false;
    if (isMosSwitch(unit)) {
      SmallVector<Operation *> roots = getTerminals();
      bool complementary =
          name && (name.getValue() == "cmos" || name.getValue() == "rcmos");
      if (roots.size() == (complementary ? 4u : 3u)) {
        auto output = dyn_cast<semantic::SVAssignmentExpressionOp>(roots[0]);
        SmallVector<Operation *> outputChildren =
            output ? getChildren(output) : SmallVector<Operation *>{};
        SmallVector<NetRun> outputRuns, sourceRuns;
        topologyMos = !outputChildren.empty() &&
                      flattenNetExpr(outputChildren.front(), outputRuns) &&
                      flattenNetExpr(roots[1], sourceRuns);
      }
    }
    controlled |= topologyMos;
    bool resistive =
        name && (name.getValue() == "rtran" || name.getValue() == "rtranif0" ||
                 name.getValue() == "rtranif1" ||
                 (topologyMos &&
                  (name.getValue() == "rnmos" || name.getValue() == "rpmos" ||
                   name.getValue() == "rcmos")));
    if (!name || (name.getValue() != "tran" && !resistive && !controlled &&
                  !topologyMos)) {
      executableUnits.push_back(unit);
      continue;
    }
    if (auto delays = primitive.getDelayFs()) {
      if (topologyMos) {
        if (delays->empty() || delays->size() > 3) {
          emitError(getSemanticLocation(unit))
              << "MOS/CMOS propagation delay must contain one to three values";
          invalid = true;
          continue;
        }
      }
      if (!topologyMos && !controlled) {
        emitError(getSemanticLocation(unit))
            << "tran and rtran primitives cannot have delays";
        invalid = true;
        continue;
      }
      if (!topologyMos && (delays->empty() || delays->size() > 2)) {
        emitError(getSemanticLocation(unit))
            << "controlled pass-switch delay must contain one or two values";
        invalid = true;
        continue;
      }
    }
    SmallVector<Operation *> roots = getTerminals();
    SmallVector<NetRun> terminals[2];
    bool invalidTerminal = false;
    bool complementaryMos = topologyMos && (name.getValue() == "cmos" ||
                                            name.getValue() == "rcmos");
    if (roots.size() !=
        (topologyMos ? (complementaryMos ? 4u : 3u) : (controlled ? 3u : 2u))) {
      emitError(getSemanticLocation(unit))
          << "tran-family primitive requires two terminals"
          << (controlled ? " and one control" : "");
      invalid = true;
      continue;
    }
    for (unsigned terminal = 0; terminal != 2; ++terminal) {
      Operation *expression = roots[terminal];
      // Slang represents every bidirectional tran-family connection as an
      // assignment-shaped port expression with an empty RHS.  Older imports
      // wrapped only the first terminal, so accepting the wrapper on one side
      // alone makes otherwise ordinary `tran(a, b)` depend on frontend
      // version and terminal order.
      if (auto assignment =
              dyn_cast<semantic::SVAssignmentExpressionOp>(expression)) {
        SmallVector<Operation *> children = getChildren(assignment);
        expression = children.empty() ? nullptr : children.front();
      }
      if (!expression || !flattenNetExpr(expression, terminals[terminal])) {
        emitError(getSemanticLocation(roots[terminal]))
            << (topologyMos ? "MOS source and output terminals"
                            : "tran/rtran terminal")
            << " must be a statically selected net";
        invalid = true;
        invalidTerminal = true;
        break;
      }
    }
    if (invalidTerminal)
      continue;

    // IEEE 1800-2017 28.2 primitive arrays arrive from Slang as one elaborated
    // child per element, with a vector control already reduced to the bit of
    // the element.  Preserve every child edge (a scalar terminal may
    // intentionally make parallel devices), but publish a control that all
    // elements share as one frozen runtime group and one executable process.
    ArrayRef<Operation *> arrayMembers;
    size_t arrayOrdinal = 0;
    Operation *arrayParent = nullptr;
    if (Operation *parent = unit->getParentOp()) {
      auto array = passArrayMembers.find(parent);
      if (array != passArrayMembers.end()) {
        arrayParent = parent;
        arrayMembers = array->second;
        auto member = llvm::find(arrayMembers, unit);
        if (member != arrayMembers.end())
          arrayOrdinal = static_cast<size_t>(member - arrayMembers.begin());
      }
    }
    bool sharedArrayControl = controlled && !topologyMos && arrayParent &&
                              hasSharedArrayControl(arrayParent, arrayMembers);

    // Some Slang primitive-array forms expose an already-selected scalar
    // terminal on each child, while controlled forms can retain the complete
    // vector expression.  Normalize the latter to this child's distributed
    // slice.  A scalar remains repeated on every array element.
    if (!arrayMembers.empty()) {
      // The members come from the lowest index on. The element of the right
      // index of the range takes the least significant bit (28.3.6).
      auto range = cast<semantic::SVInstanceArraySymbolOp>(arrayParent)
                       .getArrayRangeAttr();
      const bool ascending = range && range.size() == 2 && range[0] < range[1];
      const size_t position =
          ascending ? arrayMembers.size() - 1 - arrayOrdinal : arrayOrdinal;
      for (unsigned terminal = 0; terminal != 2; ++terminal) {
        uint64_t width = totalWidth(terminals[terminal]);
        if (width == 1)
          continue;
        if (width != arrayMembers.size()) {
          emitError(getSemanticLocation(roots[terminal]))
              << "tran/rtran terminal width differs from its instance-array "
                 "size";
          invalid = true;
          invalidTerminal = true;
          break;
        }
        SmallVector<NetRun> selected;
        if (!sliceRuns(terminals[terminal], position, 1, selected)) {
          emitError(getSemanticLocation(roots[terminal]))
              << "could not distribute tran/rtran array terminal";
          invalid = true;
          invalidTerminal = true;
          break;
        }
        terminals[terminal] = std::move(selected);
      }
      if (invalidTerminal)
        continue;
    }
    std::optional<uint64_t> controlGroup;
    if (sharedArrayControl)
      if (auto group = sharedArrayControlGroups.find(arrayParent);
          group != sharedArrayControlGroups.end())
        controlGroup = group->second;

    size_t lhsIndex = 0, rhsIndex = 0;
    uint64_t lhsConsumed = 0, rhsConsumed = 0;
    SmallVector<int64_t> passSwitchIds;
    while (lhsIndex != terminals[0].size() && rhsIndex != terminals[1].size()) {
      const NetRun &lhs = terminals[0][lhsIndex];
      const NetRun &rhs = terminals[1][rhsIndex];
      uint64_t width =
          std::min(lhs.width - lhsConsumed, rhs.width - rhsConsumed);
      if (sharedArrayControl) {
        auto edge = std::make_tuple(arrayParent, lhs.descriptor.id,
                                    lhs.offset + lhsConsumed, rhs.descriptor.id,
                                    rhs.offset + rhsConsumed, width);
        if (!sharedArrayEdges.insert(edge).second)
          // Parallel scalar-terminal array elements must retain distinct
          // pass IDs for validation and driver introspection.  Their one
          // executable control process publishes each ID; the common vector
          // case still takes the single grouped fast path.
          controlGroup.reset();
      }
      uint64_t passSwitchId = nextPassSwitchId++;
      if (!controlGroup)
        controlGroup = passSwitchId;
      auto pass = sim::SimPassSwitchDeclOp::create(
          builder, getSemanticLocation(unit), passSwitchId, scopes.lookup(unit),
          lhs.descriptor.id, lhs.offset + lhsConsumed, rhs.descriptor.id,
          rhs.offset + rhsConsumed, width, false);
      if (resistive)
        pass->setAttr("resistive", builder.getBoolAttr(true));
      if (topologyMos)
        pass->setAttr("directed", builder.getBoolAttr(true));
      if (topologyMos)
        if (auto delays = primitive.getDelayFs();
            runtimeDelay || (delays && llvm::any_of(*delays, [](int64_t delay) {
              return delay != 0;
            })))
          pass->setAttr("delayed", builder.getBoolAttr(true));
      if (controlled) {
        pass->setAttr("controlled", builder.getBoolAttr(true));
        pass->setAttr("control_group",
                      builder.getI64IntegerAttr(*controlGroup));
      }
      lhsConsumed += width;
      rhsConsumed += width;
      if (lhsConsumed == lhs.width) {
        ++lhsIndex;
        lhsConsumed = 0;
      }
      if (rhsConsumed == rhs.width) {
        ++rhsIndex;
        rhsConsumed = 0;
      }
    }
    if (lhsIndex != terminals[0].size() || rhsIndex != terminals[1].size()) {
      emitError(getSemanticLocation(unit))
          << "tran/rtran terminals have incompatible widths";
      invalid = true;
    }
    if (controlled) {
      if (controlGroup) {
        if (sharedArrayControl)
          sharedArrayControlGroups.try_emplace(arrayParent, *controlGroup);
        passSwitchIds.push_back(static_cast<int64_t>(*controlGroup));
      }
      if (sharedArrayControl) {
        Operation *representative = arrayMembers.front();
        SmallVector<int64_t> representativeIds;
        if (auto existing =
                sim::get<sim::metadata::PassSwitchIds>(representative))
          llvm::append_range(representativeIds, existing.asArrayRef());
        for (int64_t id : passSwitchIds)
          if (!llvm::is_contained(representativeIds, id))
            representativeIds.push_back(id);
        sim::set<sim::metadata::PassSwitchIds>(
            representative, builder.getDenseI64ArrayAttr(representativeIds));
        if (arrayOrdinal == 0)
          executableUnits.push_back(representative);
      } else {
        DenseI64ArrayAttr ids = builder.getDenseI64ArrayAttr(passSwitchIds);
        if (topologyMos)
          sim::set<sim::metadata::MosTopologyIds>(unit, ids);
        else
          sim::set<sim::metadata::PassSwitchIds>(unit, ids);
        executableUnits.push_back(unit);
      }
    }
  }
  sourceUnits.clear();
  llvm::append_range(sourceUnits, executableUnits);
  if (invalid)
    return failure();

  uint64_t nextConnectionId = 0;
  for (auto edge = staticEdges.begin(); edge != staticEdges.end();) {
    auto [lhsNet, rhsNet, lhsOffset, rhsOffset] = edge->first;
    const StaticEdgeMetadata metadata = edge->second;
    uint64_t width = 1;
    int direction = 0;
    auto next = std::next(edge);
    while (next != staticEdges.end()) {
      auto [nextLhsNet, nextRhsNet, nextLhsOffset, nextRhsOffset] = next->first;
      if (next->second.scopeId != metadata.scopeId ||
          next->second.provenance != metadata.provenance ||
          next->second.rhsDominates != metadata.rhsDominates ||
          nextLhsNet != lhsNet || nextRhsNet != rhsNet ||
          nextLhsOffset != lhsOffset + width)
        break;
      int candidateDirection = 0;
      if (nextRhsOffset == rhsOffset + width)
        candidateDirection = 1;
      else if (rhsOffset >= width && nextRhsOffset == rhsOffset - width)
        candidateDirection = -1;
      if (candidateDirection == 0 ||
          (direction != 0 && candidateDirection != direction))
        break;
      direction = candidateDirection;
      ++width;
      ++next;
    }
    sim::SimNetConnectDeclOp::create(
        builder, metadata.location, nextConnectionId++, metadata.scopeId,
        lhsNet, lhsOffset, rhsNet, rhsOffset, width, direction < 0,
        builder.getStringAttr(metadata.provenance),
        builder.getBoolAttr(metadata.rhsDominates));
    edge = next;
  }

  // Preserve the external/internal direction long enough to apply the LRM
  // 23.3.3.7 dominating net's delay to every declaration participating in
  // the collapsed simulated net. Mixed vector components use one encoded
  // triple per bit; an all--1 triple denotes a bit with no net delay.
  auto design =
      dyn_cast<sim::SimDesignOp>(builder.getInsertionBlock()->getParentOp());
  if (!design)
    return failure();
  analysis::NetConnectivityAnalysis connectivity(design);
  DenseMap<uint64_t, sim::SimNetDeclOp> netDeclarations;
  for (sim::SimNetDeclOp net : design.getBody().getOps<sim::SimNetDeclOp>())
    netDeclarations[net.getId()] = net;
  using DelayTriple = std::array<int64_t, 3>;
  auto declaredDelay = [&](analysis::NetBit bit) -> std::optional<DelayTriple> {
    auto found = netDeclarations.find(bit.net);
    if (found == netDeclarations.end())
      return std::nullopt;
    auto delays =
        found->second->getAttrOfType<DenseI64ArrayAttr>("propagation_delays");
    if (!delays)
      return std::nullopt;
    ArrayRef<int64_t> values = delays.asArrayRef();
    size_t index = values.size() == 3 ? 0 : static_cast<size_t>(bit.offset) * 3;
    if (index + 3 > values.size() || values[index] == -1)
      return std::nullopt;
    return DelayTriple{values[index], values[index + 1], values[index + 2]};
  };
  auto delayEvaluator = [&](analysis::NetBit bit) -> std::optional<uint64_t> {
    auto found = netDeclarations.find(bit.net);
    if (found != netDeclarations.end() &&
        sim::has<sim::metadata::RuntimePropagationUnitDelay>(found->second))
      return bit.net;
    return std::nullopt;
  };
  // An unpacked array of nets has a delay on every bit of its elements too
  // (10.3.3). It can be large, so look at its bits only if there are delays.
  bool delayedNets = llvm::any_of(netDeclarations, [](const auto &entry) {
    return static_cast<bool>(
        sim::SimNetDeclOp(entry.second).getPropagationDelays());
  });
  DenseMap<uint64_t, SmallVector<std::optional<DelayTriple>>> effectiveDelays;
  llvm::DenseSet<uint64_t> runtimeDelays;
  for (auto entry : netDeclarations) {
    uint64_t netId = entry.first;
    sim::SimNetDeclOp declaration = entry.second;
    std::optional<unsigned> width = sim::getPackedWidth(declaration.getType());
    if (!width && delayedNets &&
        isa<sim::UnpackedArrayType, sim::UnpackedStructType>(
            declaration.getType()))
      width = analysis::getSimulationStorageBitWidth(declaration.getType());
    if (!width)
      continue;
    effectiveDelays[netId].resize(*width);
    for (uint64_t bit = 0; bit != *width; ++bit) {
      ArrayRef<analysis::NetBit> component =
          connectivity.getComponent({netId, bit});
      bool componentHasDelay =
          llvm::any_of(component, [&](analysis::NetBit member) {
            return declaredDelay(member).has_value();
          });
      analysis::NetDominance dominance =
          connectivity.getDominance({netId, bit});
      ArrayRef<analysis::NetBit> dominatingBits =
          connectivity.getDominatingBits({netId, bit});
      if (componentHasDelay &&
          (dominance.kind == analysis::NetDominanceKind::Incomplete ||
           dominatingBits.empty())) {
        declaration.emitError(
            dominance.kind == analysis::NetDominanceKind::Incomplete
                ? "delayed collapsed net is missing port-dominance direction"
                : "delayed collapsed net has ambiguous port dominance");
        return failure();
      }
      if (componentHasDelay &&
          llvm::any_of(dominatingBits, [&](analysis::NetBit member) {
            analysis::NetBit first = dominatingBits.front();
            return declaredDelay(member) != declaredDelay(first) ||
                   delayEvaluator(member) != delayEvaluator(first);
          })) {
        declaration.emitError(
            "delayed collapsed net has ambiguous dominating delays");
        return failure();
      }
      analysis::NetBit effective =
          dominatingBits.empty() ? dominance.bit : dominatingBits.front();
      effectiveDelays[netId][bit] = declaredDelay(effective);
      if (delayEvaluator(effective))
        runtimeDelays.insert(netId);
    }
  }
  for (auto entry : netDeclarations) {
    uint64_t netId = entry.first;
    sim::SimNetDeclOp declaration = entry.second;
    sim::remove<sim::metadata::RuntimePropagationUnitDelay>(declaration);
    auto foundDelays = effectiveDelays.find(netId);
    if (foundDelays == effectiveDelays.end())
      continue;
    ArrayRef<std::optional<DelayTriple>> delays = foundDelays->second;
    bool anyDelay = llvm::any_of(
        delays, [](const auto &delay) { return delay.has_value(); });
    if (!anyDelay) {
      declaration->removeAttr("propagation_delays");
      continue;
    }
    bool uniform = llvm::all_of(
        delays, [&](const auto &delay) { return delay == delays.front(); });
    SmallVector<int64_t> encoded;
    if (uniform) {
      llvm::append_range(encoded, *delays.front());
    } else {
      for (const auto &delay : delays) {
        if (delay)
          llvm::append_range(encoded, *delay);
        else
          encoded.append(3, -1);
      }
    }
    declaration->setAttr("propagation_delays",
                         builder.getDenseI64ArrayAttr(encoded));
  }
  for (auto &[path, descriptor] : descriptors)
    if (descriptor.kind == DescriptorInfo::Kind::Net) {
      auto found = effectiveDelays.find(descriptor.id);
      if (found != effectiveDelays.end())
        descriptor.delayedNet = llvm::any_of(
            found->second, [](const auto &delay) { return delay.has_value(); });
    }

  ContinuousDriverMap continuousDrivers;
  uint64_t nextDriverId = 0;
  // A driver of a net, or of the same part of it that `net` names.
  auto makeDriver = [](const DescriptorInfo &net, uint64_t id,
                       uint64_t scopeId) {
    DescriptorInfo driver{DescriptorInfo::Kind::Driver, id, scopeId, net.type,
                          net.netKind};
    driver.rootType = net.rootType;
    driver.viewOffset = net.viewOffset;
    driver.packedViewOffset = net.packedViewOffset;
    driver.viewIndices = net.viewIndices;
    driver.aggregateViewType = net.aggregateViewType;
    driver.delayedNet = net.delayedNet;
    return driver;
  };
  // The bits of its operand that a select names. A constant index outside the
  // declared range names none (IEEE 1800-2023 11.5.1, 7.4.5). They follow
  // `before` missing bits of the select.
  struct SelectedBits {
    uint64_t before = 0, low = 0, width = 0;
  };
  // Null when not known. `total` is the width of the select.
  auto getSelectedBits = [&](Operation *expression,
                             uint64_t total) -> std::optional<SelectedBits> {
    auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(expression);
    SmallVector<Operation *> children = getChildren(expression);
    if ((!range && !isa<semantic::SVElementSelectExpressionOp>(expression)) ||
        children.size() < (range ? 3u : 2u))
      return std::nullopt;
    FailureOr<Type> source = queryNormalizedSemanticType(children.front());
    if (failed(source))
      return std::nullopt;
    int64_t left, right;
    bool array = true;
    if (auto packed = dyn_cast<sim::PackedArrayType>(*source)) {
      std::tie(left, right) = std::pair(packed.getLeft(), packed.getRight());
    } else if (auto unpacked = dyn_cast<sim::UnpackedArrayType>(*source)) {
      std::tie(left, right) =
          std::pair(unpacked.getLeft(), unpacked.getRight());
    } else if (std::optional<unsigned> width = sim::getPackedWidth(*source)) {
      // A concatenation or a packed record is a vector [width-1:0].
      array = false;
      std::tie(left, right) = std::pair(int64_t(*width) - 1, int64_t(0));
      if (auto type =
              children.front()->getAttrOfType<TypeAttr>("semantic_type"))
        if (auto vector = dyn_cast<semantic::IntegralType>(type.getValue()))
          std::tie(left, right) =
              std::pair(vector.getLeft(), vector.getRight());
    } else {
      return std::nullopt;
    }
    const SelectedBits nothing{total, 0, 0};
    std::optional<std::optional<int64_t>> first = constantIndex(children[1]);
    std::optional<std::optional<int64_t>> second =
        range ? constantIndex(children[2]) : first;
    if (!first || !second)
      return std::nullopt;
    if (!*first || !*second)
      return nothing;
    int64_t low = std::min(**first, **second);
    int64_t high = std::max(**first, **second);
    if (range &&
        range.getSelectionKind() != semantic::SVRangeSelectionKind::Simple) {
      bool up =
          range.getSelectionKind() == semantic::SVRangeSelectionKind::IndexedUp;
      low = up ? **first : **first - **second + 1;
      high = up ? **first + **second - 1 : **first;
    }
    // The elements beyond each end of the range.
    uint64_t below = 0, above = 0;
    if (int64_t end = std::min(left, right); low < end) {
      below = end - low;
      low = end;
    }
    if (int64_t end = std::max(left, right); high > end) {
      above = high - end;
      high = end;
    }
    if (low > high)
      return nothing;
    // The LSB of a packed value is at its right bound, and an unpacked array
    // starts at its left bound.
    bool startsBelow = (left >= right) != isa<sim::UnpackedArrayType>(*source);
    uint64_t missing = startsBelow ? below : above;
    if (!array)
      return SelectedBits{missing,
                          uint64_t(left >= right ? low - right : right - high),
                          uint64_t(high - low) + 1};
    uint64_t begin = UINT64_MAX, end = 0;
    for (int64_t index : {low, high}) {
      std::optional<unsigned> ordinal =
          sim::getArrayElementOrdinal(*source, index);
      auto element =
          ordinal ? sim::getAggregateProvenanceSubelement(*source, *ordinal)
                  : std::nullopt;
      if (!element)
        return std::nullopt;
      begin = std::min<uint64_t>(begin, element->first);
      end = std::max<uint64_t>(end, element->first + element->second);
    }
    uint64_t span = 0;
    if (missing) {
      std::optional<uint64_t> whole = sim::getProvenanceSpan(*source);
      if (!whole)
        return std::nullopt;
      span = *whole /
             (uint64_t(std::max(left, right)) - std::min(left, right) + 1);
    }
    return SelectedBits{missing * span, begin, end - begin};
  };
  // The runs of the target of a driver, with those of missing bits. Returns
  // false if they are not known.
  std::function<bool(Operation *, SmallVectorImpl<NetRun> &)> flattenTarget;
  flattenTarget = [&](Operation *expression, SmallVectorImpl<NetRun> &runs) {
    size_t before = runs.size();
    if (flattenNetExpr(expression, runs))
      return true;
    runs.truncate(before);
    if (std::optional<bool> flattened =
            flattenOperands(expression, runs, flattenTarget))
      return *flattened;
    SmallVector<Operation *> children = getChildren(expression);
    FailureOr<Type> type = queryNormalizedSemanticType(expression);
    std::optional<unsigned> total =
        succeeded(type) ? analysis::getSimulationStorageBitWidth(*type)
                        : std::nullopt;
    SmallVector<NetRun> operand;
    if (!total ||
        !isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(expression) ||
        children.empty() || !selectsPart(expression) ||
        !flattenTarget(children.front(), operand) ||
        !startsAtLSB(children.front(), operand))
      return false;
    if (isa<semantic::SVMemberAccessExpressionOp>(expression)) {
      auto window = getStaticSelectWindow(expression);
      return window && sliceRuns(operand, window->first, window->second, runs);
    }
    auto bits = getSelectedBits(expression, *total);
    if (!bits || bits->before + bits->width > *total)
      return false;
    auto appendMissing = [&](uint64_t width) {
      if (!width)
        return;
      NetRun &run = runs.emplace_back();
      run.offset = 0;
      run.width = width;
      run.missing = true;
    };
    appendMissing(bits->before);
    if (!sliceRuns(operand, bits->low, bits->width, runs))
      return false;
    appendMissing(*total - bits->before - bits->width);
    return true;
  };
  // Every target has a driver. One that names no bit of its nets has drivers
  // that drive nothing.
  std::function<void(Operation *, SmallVectorImpl<NetRun> &)> appendEmptyRuns;
  appendEmptyRuns = [&](Operation *expression, SmallVectorImpl<NetRun> &runs) {
    while (isa<semantic::SVMemberAccessExpressionOp,
               semantic::SVElementSelectExpressionOp,
               semantic::SVRangeSelectExpressionOp>(expression))
      expression = getChildren(expression).front();
    if (isa<semantic::SVConcatenationExpressionOp,
            semantic::SVSimpleAssignmentPatternExpressionOp>(expression)) {
      for (Operation *child : getChildren(expression))
        appendEmptyRuns(getPatternOperand(child), runs);
      return;
    }
    SmallVector<NetRun> operand;
    if (!flattenNetExpr(expression, operand))
      return;
    for (NetRun &run : operand) {
      run.width = 0;
      run.reachable = std::pair(run.offset, uint64_t(0));
      runs.push_back(run);
    }
  };
  std::function<void(Operation *, SmallVectorImpl<NetRun> &)> collectDriverRuns;
  collectDriverRuns = [&](Operation *expression,
                          SmallVectorImpl<NetRun> &runs) {
    if (!expression)
      return;
    // Every member of a concatenation or of a left-hand assignment pattern
    // (IEEE 1800-2023 10.9) is driven.
    if (isa<semantic::SVConcatenationExpressionOp,
            semantic::SVSimpleAssignmentPatternExpressionOp>(expression)) {
      for (Operation *child : getChildren(expression))
        collectDriverRuns(child, runs);
      return;
    }
    // So is every operand of a streaming concatenation (11.4.14). One with a
    // `with` range is followed by the selection of that range.
    if (auto streaming =
            dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(
                expression)) {
      SmallVector<Operation *> children = getChildren(expression);
      size_t next = 0;
      for (int64_t hasRange : streaming.getStreamWithFlags()) {
        next += hasRange ? 1 : 0;
        if (next < children.size())
          collectDriverRuns(children[next], runs);
        ++next;
      }
      return;
    }
    size_t first = runs.size();
    if (flattenTarget(expression, runs)) {
      // A select that is partly out of range drives only the bits that exist.
      runs.erase(std::remove_if(runs.begin() + first, runs.end(),
                                [](const NetRun &run) { return run.missing; }),
                 runs.end());
      if (runs.size() == first)
        appendEmptyRuns(expression, runs);
      return;
    }
    runs.truncate(first);
    for (Operation *child : getChildren(expression)) {
      size_t before = runs.size();
      collectDriverRuns(child, runs);
      if (runs.size() == before)
        continue;
      // It is not known which of the bits this select of them drives.
      for (NetRun &run : MutableArrayRef<NetRun>(runs).drop_front(before))
        if (run.width != 0)
          run.reachable = std::nullopt;
      return;
    }
  };
  for (Operation *unit : sourceUnits) {
    if (isControlledPassSwitch(unit) ||
        sim::has<sim::metadata::MosTopologyIds>(unit))
      continue;
    bool continuous =
        isa<semantic::SVContinuousAssignSymbolOp,
            semantic::SVPrimitiveInstanceSymbolOp, semantic::SVNetSymbolOp>(
            unit);
    auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit);
    if (!continuous && !connection)
      continue;
    auto [strength0, strength1] = getDriverStrengths(unit);
    SmallVector<NetRun> sinks;
    if (connection &&
        connection.getDirection() == semantic::SVArgumentDirection::In) {
      Operation *internal = getSingleRegionRoot(connection.getInternal());
      if (internal) {
        collectDriverRuns(internal, sinks);
      } else {
        StringRef path = connection.getInternalPath().value_or(StringRef{});
        auto target = descriptors.find(path);
        if (target == descriptors.end()) {
          emitError(getSemanticLocation(unit))
              << "connection target is not a flattened design object: " << path;
          invalid = true;
          continue;
        }
        if (target->second.kind == DescriptorInfo::Kind::Net &&
            !appendNetRun(target->second, path, std::nullopt, sinks)) {
          emitError(getSemanticLocation(unit))
              << "net connection target has no fixed storage width";
          invalid = true;
          continue;
        }
      }
    } else if (auto net = dyn_cast<semantic::SVNetSymbolOp>(unit)) {
      auto target = descriptors.find(getHierarchyName(net));
      if (target == descriptors.end() ||
          target->second.kind != DescriptorInfo::Kind::Net) {
        emitError(getSemanticLocation(unit))
            << "net initializer target has no flattened net descriptor";
        invalid = true;
        continue;
      }
      std::optional<unsigned> width =
          analysis::getSimulationStorageBitWidth(target->second.type);
      if (!width) {
        emitError(getSemanticLocation(unit))
            << "net initializer target has no fixed storage width";
        invalid = true;
        continue;
      }
      sinks.push_back({target->second, 0, *width, getHierarchyName(net).str(),
                       std::nullopt});
    } else if (isa<semantic::SVPrimitiveInstanceSymbolOp>(unit)) {
      for (Operation *root : getChildren(unit)) {
        auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(root);
        if (!assignment)
          break;
        SmallVector<Operation *> children = getChildren(assignment);
        if (children.empty()) {
          emitError(getSemanticLocation(unit))
              << "primitive output has no resolved assignment lvalue";
          invalid = true;
          break;
        }
        size_t first = sinks.size();
        collectDriverRuns(children.front(), sinks);
        for (NetRun &sink : MutableArrayRef<NetRun>(sinks).drop_front(first))
          sink.primitiveTerminalSource = root;
      }
      if (invalid)
        continue;
    } else {
      Operation *assignmentRoot = nullptr;
      if (connection) {
        assignmentRoot = getSingleRegionRoot(connection.getActual());
      } else {
        SmallVector<Operation *> roots = getChildren(unit);
        if (!roots.empty())
          assignmentRoot = roots.front();
      }
      auto assignment =
          dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(assignmentRoot);
      SmallVector<Operation *> children =
          assignment ? getChildren(assignment) : SmallVector<Operation *>{};
      if (!assignment || children.size() != 2) {
        emitError(getSemanticLocation(unit))
            << "connection source has no resolved assignment lvalue";
        invalid = true;
        continue;
      }
      collectDriverRuns(children.front(), sinks);
    }

    // Static-source MOS devices were converted to topology edges above. The
    // remaining MOS devices need the same asymmetric banks as conditional
    // gates to represent source-or-Z strength ranges exactly.
    bool strengthBanks = usesStrengthBanks(unit);
    for (const NetRun &sink : sinks) {
      unsigned bankCount = strengthBanks ? 2 : 1;
      uint64_t strengthGroup = nextDriverId;
      for (unsigned bank = 0; bank != bankCount; ++bank) {
        uint64_t id = nextDriverId++;
        uint64_t scopeId = scopes.lookup(unit);
        DescriptorInfo info = makeDriver(sink.descriptor, id, scopeId);
        info.runtimeNetDelay = runtimeDelays.contains(sink.descriptor.id);
        continuousDrivers[unit].push_back(
            {sink.path, info, sink.nodeId, sink.offset, sink.width,
             strengthBanks ? std::optional<unsigned>(bank) : std::nullopt,
             sink.primitiveTerminalSource, sink.reachable});
        auto driver = sim::SimDriverDeclOp::create(
            builder, getSemanticLocation(unit), id, scopeId, sink.descriptor.id,
            sink.descriptor.rootType, sim::Lifetime::Design,
            builder.getStringAttr(sink.path),
            builder.getStringAttr(connection ? "port connection"
                                  : isa<semantic::SVNetSymbolOp>(unit)
                                      ? "net initializer"
                                      : "continuous"),
            builder.getI64IntegerAttr(sink.offset),
            builder.getI64IntegerAttr(sink.width));
        sim::Strength driverStrength0 =
            strengthBanks && bank == 1 ? sim::Strength::HighZ : strength0;
        sim::Strength driverStrength1 =
            strengthBanks && bank == 0 ? sim::Strength::HighZ : strength1;
        driver->setAttr(
            "strength0",
            sim::StrengthAttr::get(builder.getContext(), driverStrength0));
        driver->setAttr(
            "strength1",
            sim::StrengthAttr::get(builder.getContext(), driverStrength1));
        if (strengthBanks) {
          sim::set<sim::metadata::StrengthGroup>(
              driver, builder.getI64IntegerAttr(strengthGroup));
          sim::set<sim::metadata::StrengthBank>(
              driver, builder.getI32IntegerAttr(bank));
        }
      }
    }
  }

  // A clocking output that names a net contributes one procedural driver per
  // clocking-block output. Every syntactic drive site captures that shared
  // driver by its own lvalue node ID, while ordinary reads remain bound to the
  // resolved net itself.
  llvm::DenseSet<Operation *> sourceUnitSet(sourceUnits.begin(),
                                            sourceUnits.end());
  // Visits what `unit` executes: its own operations without those of a nested
  // unit, and the productions of its randsequence statements, which are
  // declared beside the statement (IEEE 1800-2023 18.17).
  auto walkUnit = [&](Operation *unit,
                      function_ref<WalkResult(Operation *)> visit) {
    llvm::SmallPtrSet<Operation *, 4> visited;
    SmallVector<Operation *> roots{unit};
    while (!roots.empty()) {
      Operation *root = roots.pop_back_val();
      WalkResult result =
          root->walk<WalkOrder::PreOrder>([&](Operation *nested) -> WalkResult {
            if (nested != root && sourceUnitSet.contains(nested))
              return WalkResult::skip();
            if (isa<semantic::SVRandSeqProductionSymbolOp>(nested) &&
                !visited.insert(nested).second)
              return WalkResult::skip();
            if (isa<semantic::SVRandSequenceStatementOp>(nested))
              if (auto first =
                      nested->getAttrOfType<SymbolRefAttr>("first_production"))
                if (Operation *production =
                        semanticSymbols.lookup(first.getLeafReference()))
                  for (Operation *child :
                       getChildren(production->getParentOp()))
                    if (isa<semantic::SVRandSeqProductionSymbolOp>(child))
                      roots.push_back(child);
            return visit(nested);
          });
      if (result.wasInterrupted())
        return;
    }
  };
  llvm::StringMap<DescriptorInfo> staticClockingDrivers;
  llvm::StringMap<sim::SimDriverDeclOp> staticClockingDriverDecls;
  for (Operation *unit : sourceUnits) {
    walkUnit(unit, [&](Operation *nested) -> WalkResult {
      auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(nested);
      if (!assignment)
        return WalkResult::advance();
      SmallVector<Operation *> children = getChildren(assignment);
      size_t destinationIndex = assignment.getHasTimingControl() ? 1 : 0;
      if (children.size() <= destinationIndex)
        return WalkResult::advance();
      Operation *destination =
          peelClockingOutputSelects(children[destinationIndex]);
      if (!destination)
        return WalkResult::advance();
      auto direction =
          destination->getAttrOfType<semantic::SVArgumentDirectionAttr>(
              clockingAccessDirectionAttrName);
      if (!destination->hasAttr(clockingVariableAttrName) || !direction ||
          direction.getValue() == semantic::SVArgumentDirection::In)
        return WalkResult::advance();
      auto path =
          destination->getAttrOfType<StringAttr>(clockingSourcePathAttrName);
      auto clockingPath =
          destination->getAttrOfType<StringAttr>("referenced_path");
      auto node = destination->getAttrOfType<IntegerAttr>("node_id");
      if (!clockingPath || !node)
        return WalkResult::advance();
      SmallVector<std::pair<StringAttr, uint64_t>> netLeaves;
      // IEEE 1800-2023 14.16: the created driver is updated as if by a
      // continuous assignment to the output expression, so it drives only
      // the bits that expression selects. A net leaf with one exact run keeps
      // that run; any other leaf drives its whole net.
      DenseMap<uint64_t, std::optional<NetRun>> leafRuns;
      if (path) {
        netLeaves.emplace_back(path, node.getValue().getZExtValue());
      } else {
        auto reference =
            destination->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        semantic::SVClockVarSymbolOp declaration;
        if (reference)
          destination->getParentOfType<ModuleOp>().walk(
              [&](semantic::SVClockVarSymbolOp candidate) {
                if (!declaration && candidate.getSymName() ==
                                        reference.getLeafReference().getValue())
                  declaration = candidate;
              });
        SmallVector<Operation *> declarationChildren =
            declaration ? getChildren(declaration) : SmallVector<Operation *>{};
        // An explicit skew is a delay control beside the output expression.
        llvm::erase_if(declarationChildren, [](Operation *child) {
          return !child->getAttrOfType<TypeAttr>("semantic_type");
        });
        if (declarationChildren.size() == 1) {
          SmallVector<NetRun> runs;
          collectDriverRuns(declarationChildren.front(), runs);
          for (NetRun &run : runs)
            if (run.nodeId) {
              auto [entry, inserted] = leafRuns.try_emplace(*run.nodeId, run);
              if (!inserted)
                entry->second.reset();
            }
          declarationChildren.front()->walk([&](Operation *expression) {
            auto leafPath =
                expression->getAttrOfType<StringAttr>("referenced_path");
            auto leafNode = expression->getAttrOfType<IntegerAttr>("node_id");
            if (!leafPath || !leafNode)
              return;
            auto descriptor = descriptors.find(leafPath.getValue());
            if (descriptor != descriptors.end() &&
                descriptor->second.kind == DescriptorInfo::Kind::Net)
              netLeaves.emplace_back(leafPath,
                                     leafNode.getValue().getZExtValue());
          });
        }
      }
      for (auto [leafPath, leafNode] : netLeaves) {
        auto sink = descriptors.find(leafPath.getValue());
        if (sink == descriptors.end() ||
            sink->second.kind != DescriptorInfo::Kind::Net)
          continue;
        std::optional<unsigned> width =
            analysis::getSimulationStorageBitWidth(sink->second.type);
        if (!width) {
          emitError(getSemanticLocation(destination))
              << "clocking output net has no fixed storage width";
          invalid = true;
          return WalkResult::interrupt();
        }
        uint64_t drivenLow = sink->second.viewOffset;
        uint64_t drivenWidth = *width;
        auto leafRun = leafRuns.find(leafNode);
        if (leafRun != leafRuns.end() && leafRun->second &&
            leafRun->second->path == leafPath.getValue()) {
          drivenLow = leafRun->second->offset;
          drivenWidth = leafRun->second->width;
        }
        std::string driverKey =
            (Twine(clockingPath.getValue()) + "\n" + leafPath.getValue() +
             "\n" + Twine(drivenLow) + "\n" + Twine(drivenWidth))
                .str();
        auto shared = staticClockingDrivers.find(driverKey);
        if (shared == staticClockingDrivers.end()) {
          uint64_t id = nextDriverId++;
          DescriptorInfo info =
              makeDriver(sink->second, id, sink->second.scopeId);
          shared = staticClockingDrivers.try_emplace(driverKey, info).first;
          staticClockingDriverDecls[driverKey] = sim::SimDriverDeclOp::create(
              builder, getSemanticLocation(destination), id,
              sink->second.scopeId, sink->second.id, sink->second.rootType,
              sim::Lifetime::Design, leafPath,
              builder.getStringAttr("clocking output"),
              builder.getI64IntegerAttr(drivenLow),
              builder.getI64IntegerAttr(drivenWidth));
        } else if (shared->second.type != sink->second.type ||
                   shared->second.scopeId != sink->second.scopeId) {
          emitError(getSemanticLocation(destination))
              << "clocking output net resolves to inconsistent targets";
          invalid = true;
          return WalkResult::interrupt();
        }
        continuousDrivers[unit].push_back({leafPath.getValue().str(),
                                           shared->second, leafNode, drivenLow,
                                           drivenWidth});
      }
      return WalkResult::advance();
    });
    if (invalid)
      break;
  }
  if (invalid)
    return failure();

  // A virtual-interface clocking output can select any elaborated interface
  // instance at runtime. Give each syntactic output site one driver in every
  // matching instance; unit lowering selects the driver by the handle's scope.
  DenseMap<uint64_t, StringAttr> interfaceScopes;
  DenseMap<uint64_t, StringRef> interfaceScopePaths;
  // A net member of one interface instance, under the name it has there. A
  // port connection may merge it with a net of another scope.
  struct InterfaceNet {
    uint64_t scopeID;
    StringRef path;
    sim::SimNetDeclOp net;
  };
  llvm::StringMap<SmallVector<InterfaceNet>> interfaceNets;
  Block *inventory = builder.getInsertionBlock();
  for (Operation &operation : *inventory)
    if (auto scope = dyn_cast<sim::SimScopeDeclOp>(operation))
      if (StringAttr identity = scope.getInterfaceTypeAttr()) {
        interfaceScopes[scope.getId()] = identity;
        interfaceScopePaths[scope.getId()] =
            scope.getHierarchicalName().value_or(StringRef{});
      }
  DenseMap<uint64_t, sim::SimNetDeclOp> netsByID;
  auto addInterfaceNet = [&](Operation *declaration, uint64_t scopeID,
                             std::optional<StringRef> path,
                             sim::SimNetDeclOp net) {
    auto scope = interfaceScopes.find(scopeID);
    StringAttr member =
        sim::get<sim::metadata::VirtualInterfaceMember>(declaration);
    if (scope == interfaceScopes.end() || !member || !net)
      return;
    std::string key =
        (Twine(scope->second.getValue()) + "\n" + member.getValue()).str();
    interfaceNets[key].push_back({scopeID, path.value_or(StringRef{}), net});
  };
  for (Operation &operation : *inventory)
    if (auto net = dyn_cast<sim::SimNetDeclOp>(operation)) {
      netsByID[net.getId()] = net;
      addInterfaceNet(net, net.getScopeId(), net.getHierarchicalName(), net);
    }
  for (Operation &operation : *inventory)
    if (auto alias = dyn_cast<sim::SimVPINetIdentityDeclOp>(operation))
      addInterfaceNet(alias, alias.getScopeId(), alias.getHierarchicalName(),
                      netsByID.lookup(alias.getBackingNetId()));

  struct VirtualClockingDriver {
    DescriptorInfo descriptor;
    uint64_t netID;
  };
  llvm::StringMap<VirtualClockingDriver> virtualClockingDrivers;
  for (Operation *unit : sourceUnits) {
    walkUnit(unit, [&](Operation *nested) -> WalkResult {
      auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(nested);
      if (!assignment)
        return WalkResult::advance();
      SmallVector<Operation *> children = getChildren(assignment);
      size_t destinationIndex = assignment.getHasTimingControl() ? 1 : 0;
      if (children.size() <= destinationIndex)
        return WalkResult::advance();
      auto destination = dyn_cast_or_null<semantic::SVMemberAccessExpressionOp>(
          peelClockingOutputSelects(children[destinationIndex]));
      if (!destination || !destination->hasAttr("virtual_interface_clocking"))
        return WalkResult::advance();
      auto direction =
          destination->getAttrOfType<semantic::SVArgumentDirectionAttr>(
              "virtual_interface_access_direction");
      auto member = destination->getAttrOfType<StringAttr>("member_name");
      if (auto source = destination->getAttrOfType<StringAttr>(
              "virtual_interface_clocking_signal_member"))
        member = source;
      // An output that names bits of a net drives only those (14.16).
      std::optional<uint64_t> outputLow;
      if (auto source = destination->getAttrOfType<StringAttr>(
              "virtual_interface_clocking_output_member")) {
        member = source;
        outputLow = destination
                        ->getAttrOfType<IntegerAttr>(
                            "virtual_interface_clocking_output_low")
                        .getValue()
                        .getZExtValue();
      }
      auto node = destination->getAttrOfType<IntegerAttr>("node_id");
      auto block = destination->getAttrOfType<StringAttr>(
          "virtual_interface_clocking_block");
      auto clockvar = destination->getAttrOfType<StringAttr>("member_name");
      SmallVector<Operation *> receiver = getChildren(destination);
      size_t expectedReceiverChildren =
          (destination->hasAttr("virtual_interface_clock_event_has_iff") ? 3
                                                                         : 1) +
          size_t(destination->hasAttr(
              "virtual_interface_clocking_source_expression"));
      FailureOr<Type> receiverType =
          receiver.size() == expectedReceiverChildren
              ? getNormalizedSemanticType(receiver.front())
              : FailureOr<Type>(failure());
      auto interfaceType =
          succeeded(receiverType)
              ? dyn_cast<sim::VirtualInterfaceType>(*receiverType)
              : sim::VirtualInterfaceType{};
      if (!direction ||
          direction.getValue() == semantic::SVArgumentDirection::In ||
          !member || !node || !block || !clockvar || !interfaceType)
        return WalkResult::advance();
      // Every handle that selects an instance names the same output of it.
      StringAttr output =
          builder.getStringAttr(block.getValue() + "." + clockvar.getValue());
      freezeVirtualInterfaceReceiverMembers(destination, receiver.front(),
                                            destination.getReferencedSymbol(),
                                            semanticSymbols, builder);
      std::optional<std::string> key =
          getVirtualInterfaceKey(destination, member.getValue());
      if (!key)
        return WalkResult::advance();
      auto targets = interfaceNets.find(*key);
      if (targets == interfaceNets.end())
        return WalkResult::advance();
      for (auto [scopeID, path, net] : targets->second) {
        std::optional<unsigned> width =
            analysis::getSimulationStorageBitWidth(net.getType());
        if (!width) {
          emitError(getSemanticLocation(destination))
              << "virtual clocking output net has no fixed storage width";
          invalid = true;
          return WalkResult::interrupt();
        }
        uint64_t drivenLow = outputLow.value_or(0);
        uint64_t drivenWidth = *width;
        if (outputLow) {
          FailureOr<Type> bits = queryNormalizedSemanticType(destination);
          std::optional<unsigned> bitWidth =
              succeeded(bits) ? sim::getPackedWidth(*bits) : std::nullopt;
          if (!bitWidth || drivenLow > *width ||
              *bitWidth > *width - drivenLow) {
            emitError(getSemanticLocation(destination))
                << "virtual clocking output selects bits outside its net";
            invalid = true;
            return WalkResult::interrupt();
          }
          drivenWidth = *bitWidth;
        }
        // IEEE 1800-2023 14.16.2: a clocking output drives one value, the
        // last one driven, whether the drive names the instance's block or
        // reaches it through a virtual interface.
        StringRef scopePath = interfaceScopePaths.lookup(scopeID);
        if (!scopePath.empty()) {
          std::string staticKey =
              (Twine(scopePath) + "." + block.getValue() + "." +
               clockvar.getValue() + "\n" + path + "\n" + Twine(drivenLow) +
               "\n" + Twine(drivenWidth))
                  .str();
          auto declared = staticClockingDrivers.find(staticKey);
          sim::SimDriverDeclOp decl =
              staticClockingDriverDecls.lookup(staticKey);
          if (declared != staticClockingDrivers.end() && decl) {
            // Unit lowering finds the driver of a virtual clocking output
            // by these marks and the scope of the interface.
            decl.setScopeId(scopeID);
            sim::set<sim::metadata::VirtualInterfaceMember>(decl, member);
            sim::set<sim::metadata::VirtualInterfaceClockingOutput>(decl,
                                                                    output);
            continuousDrivers[destination].push_back(
                {path.str(), declared->second, std::nullopt, drivenLow,
                 drivenWidth});
            continue;
          }
        }
        std::string driverKey =
            (Twine(output.getValue()) + "\n" + Twine(scopeID)).str();
        auto shared = virtualClockingDrivers.find(driverKey);
        if (shared == virtualClockingDrivers.end()) {
          uint64_t id = nextDriverId++;
          DescriptorInfo info{DescriptorInfo::Kind::Driver, id, scopeID,
                              net.getType(), net.getResolutionKind()};
          info.rootType = net.getType();
          info.delayedNet = static_cast<bool>(net.getPropagationDelays());
          shared = virtualClockingDrivers
                       .try_emplace(driverKey,
                                    VirtualClockingDriver{info, net.getId()})
                       .first;
          std::string hierarchy =
              (Twine(path) + ".$clocking_output." + output.getValue()).str();
          auto driver = sim::SimDriverDeclOp::create(
              builder, getSemanticLocation(destination), id, scopeID,
              net.getId(), net.getType(), sim::Lifetime::Design,
              builder.getStringAttr(hierarchy),
              builder.getStringAttr("virtual clocking output"),
              builder.getI64IntegerAttr(drivenLow),
              builder.getI64IntegerAttr(drivenWidth));
          sim::set<sim::metadata::VirtualInterfaceMember>(driver, member);
          sim::set<sim::metadata::VirtualInterfaceClockingOutput>(driver,
                                                                  output);
        } else if (shared->second.netID != net.getId() ||
                   shared->second.descriptor.type != net.getType()) {
          emitError(getSemanticLocation(destination))
              << "virtual clocking output resolves to inconsistent targets";
          invalid = true;
          return WalkResult::interrupt();
        }
        continuousDrivers[destination].push_back(
            {path.str(), shared->second.descriptor, std::nullopt, drivenLow,
             drivenWidth});
      }
      return WalkResult::advance();
    });
    if (invalid)
      break;
  }
  if (invalid)
    return failure();
  return continuousDrivers;
}

} // namespace talos::simlowering
