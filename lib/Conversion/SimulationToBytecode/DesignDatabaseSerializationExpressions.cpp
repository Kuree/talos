//===- DesignDatabaseSerializationExpressions.cpp - Values, expressions ---===//
//
// Freezing immutable object values, building the expression tables, and
// collecting the fixed properties and net runs.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseSerializer.h"

#include "BytecodeSerialization.h"

#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/Runtime.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <tuple>

using namespace mlir;

namespace talos::bytecode {

using namespace talos::reflection;

LogicalResult DesignDatabaseSerializer::freezeValuesAndBuildExpressions() {
  // Freeze immutable object values only after anchor identities have their
  // final physical table/index. Values are hash-consed separately from sparse
  // source bindings so later definition specializations can reuse this pool.
  // Packed planes are emitted bytewise so the image is host-endian independent.
  if (includeStatements) {
    auto appendPlane = [](SmallVectorImpl<uint8_t> &payload,
                          const llvm::APInt &plane, uint64_t bytes) {
      for (uint64_t byte = 0; byte != bytes; ++byte) {
        unsigned firstBit = static_cast<unsigned>(byte * 8);
        unsigned bits = std::min<unsigned>(8, plane.getBitWidth() - firstBit);
        payload.push_back(
            static_cast<uint8_t>(plane.extractBitsAsZExtValue(bits, firstBit)));
      }
    };
    llvm::StringMap<uint32_t> frozenValueIndices;
    SmallVector<
        std::tuple<Operation *, sim::FrozenConstantAttr, ImageObjectRef>>
        immutableSources;
    for (sim::SimVPIObjectAnchorOp anchor : anchors)
      if (auto frozen = anchor.getImmutableValueAttr()) {
        auto reference = anchorRefs.find(anchor);
        if (reference == anchorRefs.end()) {
          anchor.emitOpError("immutable VPI value source was not serialized");
          return failure();
        }
        immutableSources.emplace_back(anchor, frozen, reference->second);
      }
    for (sim::SimVPIEnumConstDeclOp constant : enumConstants)
      if (auto frozen = constant.getImmutableValueAttr()) {
        auto index = objectIndices.find(constant);
        if (index == objectIndices.end()) {
          constant.emitOpError(
              "immutable enum value source was not serialized");
          return failure();
        }
        immutableSources.emplace_back(
            constant, frozen,
            ImageObjectRef{TableKind::Object, index->second,
                           static_cast<uint32_t>(VPIObjectKind::EnumConst)});
      }
    auto internFrozenBytes =
        [&](Operation *source, uint32_t kindAndFlags, uint64_t width,
            ArrayRef<uint8_t> payload,
            StringAttr spelling) -> std::optional<uint32_t> {
      if (frozenValuePayload.size() > UINT64_MAX - payload.size()) {
        source->emitOpError("immutable VPI value payload exceeds image limits");
        return std::nullopt;
      }

      // StringMap owns arbitrary byte keys, including NULs. Prefixing the
      // canonical payload with fixed little-endian metadata makes equality
      // exact rather than relying on a hash collision policy.
      std::string key;
      key.reserve(12 + payload.size());
      for (unsigned byte = 0; byte != 4; ++byte)
        key.push_back(static_cast<char>(kindAndFlags >> (byte * 8)));
      for (unsigned byte = 0; byte != 8; ++byte)
        key.push_back(static_cast<char>(width >> (byte * 8)));
      key.append(reinterpret_cast<const char *>(payload.data()),
                 payload.size());
      if (spelling)
        key.append(spelling.getValue().data(), spelling.getValue().size());
      auto [entry, inserted] = frozenValueIndices.try_emplace(
          key, static_cast<uint32_t>(frozenValues.size()));
      if (inserted) {
        FrozenValueRecord record;
        record.kindAndFlags = kindAndFlags;
        record.bitWidth = width;
        record.payloadOffset = frozenValuePayload.size();
        record.payloadSize = payload.size();
        record.literalSpelling = spelling;
        frozenValues.push_back(record);
        llvm::append_range(frozenValuePayload, payload);
      }
      return entry->second;
    };
    auto internFrozenValue =
        [&](Operation *source,
            sim::FrozenConstantAttr frozen) -> std::optional<uint32_t> {
      auto semantic = semanticForObject(source);
      if (!semantic) {
        source->emitOpError("immutable VPI value has no source type");
        return std::nullopt;
      }
      uint32_t kindAndFlags = 0;
      uint64_t width = 0;
      SmallVector<uint8_t> payload;
      auto spelling =
          source->getAttrOfType<StringAttr>("time_literal_spelling");
      bool timeLiteral = bool(spelling);
      if (!spelling)
        spelling = source->getAttrOfType<StringAttr>("real_literal_spelling");
      auto anchor = dyn_cast<sim::SimVPIObjectAnchorOp>(source);
      bool attribute =
          anchor && anchor.getVpiKind() == uint32_t(VPIObjectKind::Attribute);
      bool specparam =
          anchor && anchor.getVpiKind() == uint32_t(VPIObjectKind::SpecParam);
      if (spelling) {
        auto value = dyn_cast<FloatAttr>(frozen.getValue());
        if (!isa<sim::SimVPIExpressionDeclOp>(source) || !value ||
            !value.getType().isF64() ||
            semantic.getKind() != (timeLiteral ? sim::VPITypeKind::Realtime
                                               : sim::VPITypeKind::Real)) {
          source->emitOpError(
              "floating literal requires an exact frozen f64 value");
          return std::nullopt;
        }
        kindAndFlags = uint32_t(timeLiteral ? FrozenValueKind::TimeLiteral
                                            : FrozenValueKind::RealLiteral);
        width = 64;
        appendPlane(payload, value.getValue().bitcastToAPInt(), 8);
      } else if (auto value = dyn_cast<FloatAttr>(frozen.getValue())) {
        auto bits = value.getValue().bitcastToAPInt();
        width = bits.getBitWidth();
        kindAndFlags = uint32_t(FrozenValueKind::Real);
        appendPlane(payload, bits, width / 8);
      } else if ((attribute || specparam) &&
                 isa<StringAttr>(frozen.getValue())) {
        StringRef value = cast<StringAttr>(frozen.getValue()).getValue();
        width = uint64_t(value.size()) * 8;
        kindAndFlags = uint32_t(FrozenValueKind::String);
        llvm::append_range(payload, value.bytes());
      } else {
        auto planes = dyn_cast<ArrayAttr>(frozen.getValue());
        width = sim::getPackedWidth(frozen.getType()).value_or(0);
        if (!planes || planes.size() != 2 || !width) {
          source->emitOpError(
              "immutable VPI value is not a fixed packed value");
          return std::nullopt;
        }
        kindAndFlags = uint32_t(FrozenValueKind::Packed) |
                       (frozen.getIsSigned() ? frozenValueSigned : 0) |
                       (semantic.getIsFourState() ? frozenValueFourState : 0);
        uint64_t planeBytes = (width + 7) / 8;
        payload.reserve(static_cast<size_t>(planeBytes * 2));
        appendPlane(payload, cast<IntegerAttr>(planes[0]).getValue(),
                    planeBytes);
        appendPlane(payload, cast<IntegerAttr>(planes[1]).getValue(),
                    planeBytes);
      }
      return internFrozenBytes(source, kindAndFlags, width, payload, spelling);
    };
    for (auto [source, frozen, reference] : immutableSources) {
      uint32_t packedSource = 0;
      if (!tryPackTableIndex(reference.table, reference.index, packedSource)) {
        source->emitOpError("immutable VPI value source cannot be packed");
        return failure();
      }
      auto value = internFrozenValue(source, frozen);
      if (!value)
        return failure();
      frozenValueBindings.push_back({packedSource, *value});
    }
    for (auto anchor : anchors) {
      auto row = sim::get<sim::metadata::VpiUdpRow>(anchor);
      if (!row)
        continue;
      auto owner = anchorsBySymbol.lookup(anchor.getParentAttr().getValue());
      uint32_t packedOwner = 0, packedEntry = 0;
      auto ownerRef = anchorRefs.lookup(owner);
      auto entryRef = anchorRefs.lookup(anchor);
      if (!tryPackTableIndex(ownerRef.table, ownerRef.index, packedOwner) ||
          !tryPackTableIndex(entryRef.table, entryRef.index, packedEntry) ||
          !definitionForSource.count(packedOwner)) {
        anchor.emitOpError(
            "UDP table entry requires a bound source definition");
        return failure();
      }
      auto definition =
          definitions[definitionForSource.lookup(packedOwner)].declaration;
      bool sequential =
          definition.getPrimitiveType() == vpiSequentialUdpPrimitive;
      if (uint64_t(row.size()) !=
          *owner.getPrimitiveInputCount() + 1 + sequential) {
        anchor.emitOpError("UDP row size disagrees with the source definition");
        return failure();
      }
      SmallVector<uint8_t> payload;
      for (uint16_t symbol : row.asArrayRef()) {
        payload.push_back(symbol >> 8);
        payload.push_back(symbol & 0xff);
      }
      auto value = internFrozenBytes(anchor,
                                     uint32_t(FrozenValueKind::UdpTableEntry) |
                                         (sequential ? udpTableSequential : 0),
                                     payload.size() * 8, payload, {});
      if (!value)
        return failure();
      frozenValueBindings.push_back({packedEntry, *value});
    }
    for (auto anchor : anchors) {
      auto timing =
          anchor->getAttrOfType<sim::VPIPathTimingAttr>("vpi_path_timing");
      if (!timing)
        continue;
      auto reference = anchorRefs.lookup(anchor);
      uint32_t packedSource = 0;
      if (reference.table != TableKind::StaticObject ||
          reference.vpiKind != uint32_t(VPIObjectKind::ModPath) ||
          !tryPackTableIndex(reference.table, reference.index, packedSource)) {
        anchor.emitOpError("VPI module-path timing has no compact anchor");
        return failure();
      }
      uint32_t flags =
          uint32_t(FrozenValueKind::PathTiming) |
          (timing.getReject() ? pathTimingReject : 0) |
          (timing.getError() ? pathTimingError : 0) |
          (timing.getDelayInvariant() ? pathTimingDelayInvariant : 0) |
          (timing.getPulseInvariant() ? pathTimingPulseInvariant : 0);
      SmallVector<ArrayRef<int64_t>, 12> banks;
      for (auto bank :
           {timing.getDelays(), timing.getReject(), timing.getError()})
        if (bank)
          banks.push_back(bank.asArrayRef());
      uint64_t cornerMap = 0;
      if (timing.getDelayCorners() || timing.getRejectCorners() ||
          timing.getErrorCorners()) {
        flags |= pathTimingCornerMap;
        const std::array cornerBanks{timing.getDelayCorners(),
                                     timing.getRejectCorners(),
                                     timing.getErrorCorners()};
        for (auto [role, values] : llvm::enumerate(cornerBanks)) {
          bool invariant =
              role ? timing.getPulseInvariant() : timing.getDelayInvariant();
          size_t count = timing.getDelays().size();
          for (unsigned corner = 0; corner != 3; ++corner) {
            unsigned index = pathTimingMissingCorner;
            if (values) {
              auto bank = values.asArrayRef().slice(corner * count, count);
              auto existing = llvm::find(banks, bank);
              index = existing - banks.begin();
              if (existing == banks.end())
                banks.push_back(bank);
            } else if (invariant)
              index = pathTimingBankIndex(flags, role);
            cornerMap |= uint64_t(index) << pathTimingCornerShift(role, corner);
          }
        }
      }
      SmallVector<uint8_t, 12 * 3 * 8> payload;
      for (auto bank : banks)
        for (int64_t tick : bank)
          appendPlane(payload, APInt(64, uint64_t(tick)), 8);
      if (flags & pathTimingCornerMap)
        appendPlane(payload, APInt(64, cornerMap), 8);
      if (auto row = anchor->getAttrOfType<IntegerAttr>("sdf_row")) {
        flags |= pathTimingSDF;
        appendPlane(payload, APInt(64, row.getUInt()), 8);
      }
      auto value = internFrozenBytes(
          anchor, flags, timing.getDelays().size() * 64, payload, StringAttr{});
      if (!value)
        return failure();
      frozenValueBindings.push_back({packedSource, *value});
    }
    for (auto anchor : anchors) {
      auto primitive = sim::get<sim::metadata::VpiPrimitiveDelays>(anchor);
      auto limits = primitive
                        ? primitive
                        : sim::get<sim::metadata::VpiTimingCheckLimits>(anchor);
      if (!limits)
        continue;
      auto reference = anchorRefs.lookup(anchor);
      uint32_t packedSource = 0;
      if (reference.table !=
              (primitive ? TableKind::Object : TableKind::StaticObject) ||
          reference.vpiKind !=
              uint32_t(primitive ? VPIObjectKind::Gate : VPIObjectKind::Tchk) ||
          !tryPackTableIndex(reference.table, reference.index, packedSource)) {
        anchor.emitOpError("VPI delays have no exact object record");
        return failure();
      }
      uint32_t flags = primitive ? primitiveTimingKind : timingCheckLimitsKind;
      if (profile & kDatabaseProfileWrite)
        if (auto policy =
                primitive
                    ? sim::get<sim::metadata::VpiPrimitiveDelayWritePolicy>(
                          anchor)
                    : sim::get<sim::metadata::VpiTimingCheckWritePolicy>(
                          anchor))
          flags |= policy.getUInt();
      auto ticks = limits.asArrayRef();
      auto retained = primitive
                          ? sim::get<sim::metadata::VpiPrimitiveDelayCorners>(
                                anchor)
                          : sim::get<sim::metadata::VpiTimingCheckLimitCorners>(
                                anchor);
      if (retained) {
        auto banks = retained.asArrayRef().drop_front();
        if (banks.take_front(ticks.size()) == ticks &&
            banks.slice(ticks.size(), ticks.size()) == ticks &&
            banks.take_back(ticks.size()) == ticks) {
          flags |= timingCheckLimitsInvariant;
        } else {
          flags |= (retained.asArrayRef().front() + 1)
                   << timingCheckActiveShift;
          ticks = banks;
        }
      }
      SmallVector<uint8_t, 72> payload;
      for (int64_t tick : ticks)
        appendPlane(payload, APInt(64, uint64_t(tick)), 8);
      auto value = internFrozenBytes(anchor, flags, limits.size() * 64, payload,
                                     StringAttr{});
      if (!value)
        return failure();
      frozenValueBindings.push_back({packedSource, *value});
    }
    for (auto [index, binding] :
         llvm::enumerate(definitionSpecializationBindings))
      if (auto frozen = binding.declaration.getImmutableValueAttr()) {
        auto value = internFrozenValue(binding.declaration, frozen);
        if (!value)
          return failure();
        definitionParameterValues.push_back(
            {static_cast<uint32_t>(index), *value});
      }
    // Intern syntax independently of its concrete declaration bindings. Every
    // node ordinal is a source occurrence: equal sibling subtrees stay
    // distinct.
    DenseMap<uint64_t, uint32_t> expressionScopeBindings;
    DenseMap<uint64_t, sim::SimScopeDeclOp> expressionScopes;
    for (auto scope : scopes)
      expressionScopes[scope.getId()] = scope;
    for (auto [index, binding] : llvm::enumerate(definitionBindings))
      if (unpackTableIndexKind(binding.sourceIndexAndTable) == TableKind::Scope)
        expressionScopeBindings
            [scopes[unpackTableIndex(binding.sourceIndexAndTable)].getId()] =
                index;
    llvm::StringMap<uint32_t> expressionTemplateIndices;
    auto append32 = [](std::string &key, uint32_t value) {
      for (unsigned byte = 0; byte != 4; ++byte)
        key.push_back(static_cast<char>(value >> (byte * 8)));
    };
    auto contextScope = [&](ImageObjectRef owner,
                            uint32_t selector) -> std::optional<uint64_t> {
      uint64_t id;
      switch (owner.table) {
      case TableKind::Statement:
        id = statements[owner.index].declaration.getScopeId();
        break;
      case TableKind::Object:
        id = objects[owner.index].scope;
        break;
      case TableKind::StaticObject:
        id = staticObjects[owner.index].scope;
        break;
      default:
        return std::nullopt;
      }
      if (owner.vpiKind == uint32_t(VPIObjectKind::Port) &&
          selector == uint32_t(VPIRelationKind::HighConnRel)) {
        auto scope = expressionScopes.lookup(id);
        if (!scope || !scope.getParent())
          return std::nullopt;
        id = *scope.getParent();
      }
      return id;
    };
    auto leaf =
        [&](Operation *use, sim::VPIObjectRefAttr reference, uint64_t context,
            ExpressionLeafShapeRecord &shape) -> std::optional<uint32_t> {
      if (auto member = definitionMemberFor(reference)) {
        auto index = definitionMemberIndices.find(member);
        if (context != UINT64_MAX || index == definitionMemberIndices.end() ||
            index->second >= (uint32_t{1} << 30))
          return std::nullopt;
        shape = {UINT32_MAX, uint16_t(member.getVpiKind())};
        return index
            ->second; // Definition-local declaration, contextual at query.
      }
      if (reference.getKind() == sim::VPIObjectRefKind::DefinitionMember) {
        auto instance = expressionScopeBindings.find(
            reference.getId().getValue().getZExtValue());
        auto member =
            definitionMembersBySymbol.find(reference.getSymbol().getValue());
        if (instance == expressionScopeBindings.end() ||
            member == definitionMembersBySymbol.end() ||
            !definitionMemberIndices.count(member->second))
          return std::nullopt;
        uint32_t memberIndex = definitionMemberIndices.lookup(member->second);
        const auto &binding = definitionBindings[instance->second];
        if (binding.specialization == UINT32_MAX ||
            binding.definition != definitionMembers[memberIndex].definition)
          return std::nullopt;
        const auto &specialization =
            definitionSpecializations[binding.specialization];
        bool found = false;
        for (uint32_t offset = 0; offset != specialization.bindingCount;
             ++offset) {
          const auto &effective =
              definitionSpecializationBindings[specialization.firstBinding +
                                               offset];
          if (effective.member != memberIndex)
            continue;
          shape = {effective.semanticType,
                   uint16_t(member->second.getVpiKind())};
          found = true;
          break;
        }
        if (!found || memberIndex >= (uint32_t{1} << 30))
          return std::nullopt;
        if (reference.getId().getValue().getZExtValue() == context)
          return memberIndex; // LocalDefinitionMember.
        auto pair = std::make_pair(instance->second, memberIndex);
        auto [entry, inserted] =
            boundMemberIndices.try_emplace(pair, expressionBoundMembers.size());
        if (inserted)
          expressionBoundMembers.push_back(pair);
        if (entry->second >= (uint32_t{1} << 30))
          return std::nullopt;
        return (uint32_t{2} << 30) | entry->second;
      }
      auto object = resolvePhysicalReference(use, reference, "expression leaf");
      if (object && object->table == TableKind::Scope &&
          vpiObjectSetContains(VPIObjectSetID::DefinitionInstanceObjects,
                               object->vpiKind)) {
        // IEEE 1800-2023 37.42: a whole instance is a system-task argument
        // next to any other argument. Reuse the exact instance binding.
        auto instance =
            expressionScopeBindings.find(scopes[object->index].getId());
        if (instance == expressionScopeBindings.end())
          return std::nullopt;
        auto pair = std::make_pair(instance->second, expressionWholeInstance);
        auto [entry, inserted] =
            boundMemberIndices.try_emplace(pair, expressionBoundMembers.size());
        if (inserted)
          expressionBoundMembers.push_back(pair);
        if (entry->second >= (uint32_t{1} << 30))
          return std::nullopt;
        shape = {UINT32_MAX, uint16_t(object->vpiKind)};
        return (uint32_t{2} << 30) | entry->second;
      }
      if (!object ||
          (object->table != TableKind::Object &&
           object->table != TableKind::StaticObject) ||
          object->index >= (uint32_t{1} << 30))
        return std::nullopt;
      Operation *identity = object->table == TableKind::Object
                                ? objects[object->index].identity
                                : staticObjects[object->index].identity;
      uint32_t type = UINT32_MAX;
      auto relation = dyn_cast<sim::SimVPIRelationDeclOp>(use);
      bool calledFunction =
          relation &&
          relation.getSelector() == uint32_t(VPIObjectKind::Function) &&
          object->vpiKind == uint32_t(VPIObjectKind::Function);
      bool scopeObject =
          vpiObjectSetContains(VPIObjectSetID::InstanceObjects,
                               object->vpiKind) ||
          vpiObjectSetContains(VPIObjectSetID::InstanceArrayObjects,
                               object->vpiKind);
      if (!calledFunction && !scopeObject &&
          object->vpiKind != uint32_t(VPIObjectKind::SequenceDecl)) {
        auto semantic = semanticForObject(identity);
        auto index = semantic ? addSemanticType(semantic) : std::nullopt;
        // A match-item call (a task or void function) is an untyped leaf.
        // Any other call leaf is a typed function call; the validator rejects
        // an untyped one.
        auto call = dyn_cast_if_present<sim::SimVPICallDeclOp>(identity);
        if (!index && (semantic || !(isVPIAssertionFormal(object->vpiKind) ||
                                     (call && call.getIsMatchItem()))))
          return std::nullopt;
        type = index.value_or(UINT32_MAX);
      }
      shape = {type, uint16_t(object->vpiKind)};
      return ((object->table == TableKind::Object ? uint32_t{1} : uint32_t{3})
              << 30) |
             object->index;
    };
    constexpr uint64_t expressionCursorLimit = uint64_t{1} << 30;
    using RootKey = std::tuple<uint32_t, uint16_t, uint16_t, uint32_t>;
    auto rootKey = [](const ExpressionRootRecord &root) -> RootKey {
      return {root.owner, root.selector, root.mode, root.ordinal};
    };
    SmallVector<std::pair<RootKey, ExpressionAttributeRecord>>
        pendingAttributes;
    for (auto relation : expressionRootDeclarations) {
      if (expressionRoots.size() >= expressionCursorLimit) {
        relation.emitOpError(
            "expression root count exceeds the compact cursor limit");
        return failure();
      }
      auto memberOwner = definitionMemberFor(relation.getSource());
      std::optional<uint64_t> context;
      uint32_t packedOwner = 0, definition = UINT32_MAX;
      uint16_t rootMode = uint16_t(relation.getMode());
      if (memberOwner) {
        if (!definitionMemberIndices.count(memberOwner))
          return failure();
        packedOwner = definitionMemberIndices.lookup(memberOwner);
        definition = definitionMembers[packedOwner].definition;
        context = UINT64_MAX; // Deliberately no instance scope.
        rootMode |= expressionRootDefinitionMember;
      } else {
        auto owner = resolvePhysicalReference(relation, relation.getSource(),
                                              "expression owner");
        context =
            owner ? contextScope(*owner, relation.getSelector()) : std::nullopt;
        if (!owner || !context ||
            !tryPackTableIndex(owner->table, owner->index, packedOwner)) {
          relation.emitOpError(
              "expression root requires an exact retained source context");
          return failure();
        }
        if (auto instance = expressionScopeBindings.find(*context);
            instance != expressionScopeBindings.end())
          definition = definitionBindings[instance->second].definition;
      }
      std::optional<uint32_t> lexicalCallScope;
      auto callScope = [&]() -> std::optional<uint32_t> {
        if (lexicalCallScope)
          return lexicalCallScope;
        auto ownerName = relation.getSource().getSymbol();
        auto assertion = ownerName
                             ? anchorsBySymbol.lookup(ownerName.getValue())
                             : sim::SimVPIObjectAnchorOp{};
        if (assertion &&
            assertion.getVpiKind() == uint32_t(VPIObjectKind::PropertySpec) &&
            assertion.getParentAttr())
          assertion =
              anchorsBySymbol.lookup(assertion.getParentAttr().getValue());
        if (!assertion || !assertion.getParentAttr())
          return std::nullopt;
        auto parent =
            anchorsBySymbol.lookup(assertion.getParentAttr().getValue());
        if (!parent)
          return std::nullopt;
        auto scope = anchorRefs.lookup(parent);
        const auto *edge = findVPITraversal(uint32_t(VPIObjectKind::FuncCall),
                                            uint32_t(VPIRelationKind::ScopeRel),
                                            VPITraversalMode::Handle);
        uint32_t packed = UINT32_MAX;
        if (vpiObjectSetContains(edge->targets, scope.vpiKind) &&
            tryPackTableIndex(scope.table, scope.index, packed))
          lexicalCallScope = packed;
        return lexicalCallScope;
      };
      SmallVector<ExpressionNodeRecord> nodes;
      SmallVector<uint32_t> operands, leaves;
      SmallVector<ExpressionLeafShapeRecord> shapes;
      SmallVector<sim::SimVPIExpressionDeclOp> order;
      DenseMap<Operation *, uint32_t> ordinals;
      auto root = expressionFor(relation.getTarget());
      if (root) {
        SmallVector<sim::SimVPIExpressionDeclOp> work{root};
        while (!work.empty()) {
          auto node = work.pop_back_val();
          if (ordinals.contains(node)) {
            node.emitOpError("expression occurrence is shared or cyclic");
            return failure();
          }
          if (order.size() >= expressionCursorLimit) {
            node.emitOpError(
                "expression node count exceeds the compact cursor limit");
            return failure();
          }
          ordinals[node] = static_cast<uint32_t>(order.size());
          order.push_back(node);
          auto &children = expressionChildren[node];
          auto assertionSlots =
              vpiAssertionOperandRanges(node.getVpiKind(), children.size());
          auto rank = [&](sim::SimVPIRelationDeclOp child) {
            uint32_t selector = child.getSelector();
            if (node.getMatchedSubjectAttr())
              return uint64_t(child.getOrdinal());
            if (isVPIMatchAssignment(node.getVpiKind()))
              return uint64_t(selector == uint32_t(VPIRelationKind::RhsRel));
            if (assertionSlots[0].count)
              return uint64_t{selector == assertionSlots[0].selector
                                  ? assertionSlots[0].first
                                  : assertionSlots[1].first} +
                     child.getOrdinal();
            if (node.getVpiKind() == uint32_t(VPIObjectKind::Operation))
              return uint64_t(child.getOrdinal());
            if (selector == uint32_t(VPIRelationKind::ParentRel))
              return uint64_t{0};
            if (selector == uint32_t(VPIRelationKind::IndexRel))
              return uint64_t{1} + child.getOrdinal();
            if (selector == uint32_t(VPIRelationKind::LeftRangeRel) ||
                selector == uint32_t(VPIRelationKind::BaseExprRel))
              return uint64_t{1};
            return uint64_t{2};
          };
          auto before = [&](auto left, auto right) {
            return rank(left) < rank(right);
          };
          if (!assertionSlots[0].count || !llvm::is_sorted(children, before))
            llvm::sort(children, before);
          for (auto child : llvm::reverse(children))
            if (child.getSelector() != uint32_t(VPIRelationKind::UseRel))
              if (auto expression = expressionFor(child.getTarget()))
                work.push_back(expression);
          if (auto subject = node.getMatchedSubjectAttr())
            if (auto expression = expressionFor(subject))
              work.push_back(expression);
        }
        for (auto node : order) {
          uint32_t enumIdentity = UINT32_MAX;
          if (auto enumTypespec =
                  sim::get<sim::metadata::VpiEnumTypespec>(node)) {
            auto target = typespecsBySymbol.lookup(enumTypespec.getValue());
            auto found = typespecRefs.find(target);
            if (found == typespecRefs.end() ||
                !packSemanticObject(found->second, enumIdentity)) {
              node.emitOpError("enum constant typespec was not serialized");
              return failure();
            }
          }
          auto semantic =
              node.getSourceOnly()
                  ? std::optional<uint32_t>(UINT32_MAX)
                  : internSemanticType(node.getVpiTypeAttr(), enumIdentity);
          auto frozen =
              node.getImmutableValueAttr()
                  ? internFrozenValue(node, node.getImmutableValueAttr())
                  : std::optional<uint32_t>(UINT32_MAX);
          if (!semantic || !frozen)
            return failure();
          uint16_t code = node.getVpiKind() == uint32_t(VPIObjectKind::Constant)
                              ? (node.getSourceOnly() ? 10 : vpiIntegerConstant)
                              : uint16_t(node.getOpType().value_or(
                                    node.getIndexedDirection().value_or(0)));
          if (node->hasAttr("time_literal_spelling"))
            code = vpiTimeConstant;
          else if (node->hasAttr("real_literal_spelling"))
            code = vpiRealConstant;
          else if (auto spelling = node->getAttrOfType<StringAttr>(
                       "unbased_literal_spelling"))
            code = vpiUnbasedLiteralCode(spelling.getValue());
          if (auto flags = node.getSourceFlags(); flags && *flags)
            frozen = *flags;
          if (node.getVpiKind() == uint32_t(VPIObjectKind::Constant) &&
              node.getSourceOnly() && frozen == expressionOneStep) {
            code = vpiOneStepConstant;
            frozen = UINT32_MAX;
          }
          if (node.getVpiKind() == uint32_t(VPIObjectKind::Constant) &&
              node.getSourceOnly() && frozen == expressionNullConstant) {
            code = vpiNullConstant;
            frozen = UINT32_MAX;
          }
          if (sim::get<sim::metadata::VpiStringConstant>(node))
            code = vpiStringConstant;
          if (auto member =
                  sim::get<sim::metadata::VpiExpressionMemberIndex>(node))
            code = uint16_t(member.getUInt() + 1);
          auto subject = node.getMatchedSubjectAttr();
          if (subject) {
            code = 0;
            frozen = expressionMatchProjection;
          }
          auto systemCall =
              node->getAttrOfType<StringAttr>("lexical_system_call");
          if (operands.size() >= expressionCursorLimit ||
              expressionChildren[node].size() + bool(subject) +
                      bool(systemCall) >=
                  expressionCursorLimit - operands.size()) {
            node.emitOpError(
                "expression operands exceed the compact cursor limit");
            return failure();
          }
          uint32_t first = static_cast<uint32_t>(operands.size());
          if (systemCall) {
            auto timeQuery = vpiTimeQuery(systemCall.getValue());
            auto scope = callScope();
            if (timeQuery != VPITimeQuery::None) {
              code = uint16_t(timeQuery);
              auto index = scopeIndices.find(*context);
              uint32_t packed = 0;
              if (index != scopeIndices.end() &&
                  tryPackTableIndex(TableKind::Scope, index->second, packed))
                scope = packed;
            }
            if (!scope || leaves.size() >= (uint32_t{1} << 31)) {
              node.emitOpError("lexical system call has no exact scope");
              return failure();
            }
            // No function declaration exists for a built-in. Reserve one
            // private leaf slot for its spelling and exact lexical scope.
            operands.push_back((uint32_t{1} << 31) | uint32_t(leaves.size()));
            leaves.push_back(UINT32_MAX);
            shapes.push_back({*scope, 0, systemCall});
          }
          auto appendOperand = [&](Operation *use,
                                   sim::VPIObjectRefAttr reference,
                                   StringAttr identifier) -> LogicalResult {
            if (auto expression = expressionFor(reference)) {
              operands.push_back(ordinals.lookup(expression));
              return success();
            }
            ExpressionLeafShapeRecord shape;
            auto target = leaf(use, reference, *context, shape);
            if (!target || leaves.size() >= (uint32_t{1} << 31))
              return use->emitOpError(
                  "expression leaf has no exact compact declaration binding");
            shape.identifier = identifier;
            if (node.getVpiKind() == uint32_t(VPIObjectKind::FuncCall) &&
                shape.kind == uint32_t(VPIObjectKind::Function)) {
              auto scope = callScope();
              if (!scope)
                return use->emitOpError(
                    "lexical function call has no exact scope");
              shape.semantic = *scope;
            }
            operands.push_back((uint32_t{1} << 31) | uint32_t(leaves.size()));
            leaves.push_back(*target);
            shapes.push_back(shape);
            return success();
          };
          if (subject &&
              failed(appendOperand(
                  node, subject,
                  sim::get<sim::metadata::VpiExpressionIdentifier>(node))))
            return failure();
          for (auto child : expressionChildren[node]) {
            if (child.getSelector() == uint32_t(VPIRelationKind::UseRel))
              continue;
            if (failed(appendOperand(
                    child, child.getTarget(),
                    sim::get<sim::metadata::VpiExpressionIdentifier>(child))))
              return failure();
          }
          nodes.push_back(
              {uint16_t(node.getVpiKind()), code, *semantic, first,
               uint32_t(operands.size() - first), sourceFor(node), *frozen,
               node->getAttrOfType<StringAttr>("clocking_reference_name")});
        }
      } else {
        ExpressionLeafShapeRecord shape;
        auto target = leaf(relation, relation.getTarget(), *context, shape);
        if (!target) {
          relation.emitOpError(
              "contextual root has no exact declaration binding");
          return failure();
        }
        leaves.push_back(*target);
      }
      uint32_t templateIndex = UINT32_MAX;
      if (root) {
        std::string key;
        append32(key, definition);
        // Source defaults have declaration-owned occurrence identity even when
        // two declarations contain equal syntax and source coordinates.
        append32(key, memberOwner ? packedOwner : UINT32_MAX);
        append32(key, nodes.size());
        append32(key, operands.size());
        append32(key, shapes.size());
        for (const auto &node : nodes) {
          append32(key, node.kind);
          append32(key, node.code);
          append32(key, node.semantic);
          append32(key, node.firstOperand);
          append32(key, node.operandCount);
          append32(key, node.source.file.size());
          key.append(node.source.file);
          append32(key, node.source.lineColumn >> 32);
          append32(key, node.source.lineColumn);
          append32(key, node.frozen);
          if (node.clockingName) {
            StringRef name = node.clockingName.getValue();
            append32(key, name.size());
            key.append(name.data(), name.size());
          }
        }
        for (auto operand : operands)
          append32(key, operand);
        for (const auto &shape : shapes) {
          append32(key, shape.semantic);
          append32(key, shape.kind);
          StringRef name =
              shape.identifier ? shape.identifier.getValue() : StringRef{};
          append32(key, name.size());
          key.append(name.str());
        }
        auto [entry, inserted] = expressionTemplateIndices.try_emplace(
            key, expressionTemplates.size());
        templateIndex = entry->second;
        if (inserted) {
          if (expressionTemplates.size() >= UINT32_MAX ||
              nodes.size() > UINT32_MAX - expressionNodes.size() ||
              expressionOperands.size() >= expressionCursorLimit ||
              operands.size() >=
                  expressionCursorLimit - expressionOperands.size() ||
              shapes.size() > UINT32_MAX - expressionLeafShapes.size()) {
            relation.emitOpError(
                "expression template pools exceed their compact limits");
            return failure();
          }
          expressionTemplates.push_back(
              {definition, uint32_t(expressionNodes.size()),
               uint32_t(nodes.size()), uint32_t(expressionOperands.size()),
               uint32_t(operands.size()), uint32_t(leaves.size()),
               uint32_t(expressionLeafShapes.size())});
          llvm::append_range(expressionNodes, nodes);
          llvm::append_range(expressionOperands, operands);
          llvm::append_range(expressionLeafShapes, shapes);
        }
      }
      if (leaves.size() > UINT32_MAX - expressionLeaves.size()) {
        relation.emitOpError(
            "expression leaf bindings exceed the compact limit");
        return failure();
      }
      expressionRoots.push_back({packedOwner,
                                 templateIndex,
                                 uint32_t(expressionLeaves.size()),
                                 uint16_t(relation.getSelector()),
                                 rootMode,
                                 uint32_t(relation.getOrdinal()),
                                 {}});
      if (!expressionAttributeGroups.empty()) {
        for (auto [ordinal, node] : llvm::enumerate(order)) {
          auto found = expressionAttributeGroups.find(node);
          if (found == expressionAttributeGroups.end())
            continue;
          if (memberOwner) {
            node.emitOpError("requires attributes on an elaborated expression");
            return failure();
          }
          for (auto [index, object] : found->second)
            pendingAttributes.push_back(
                {rootKey(expressionRoots.back()),
                 {0, uint32_t(ordinal), index, object}});
          expressionAttributeGroups.erase(found);
        }
      }
      llvm::append_range(expressionLeaves, leaves);
    }
    for (auto original : design.getOps<sim::SimVPIDefinitionTypeDefaultOp>()) {
      auto member =
          classMemberSymbols.lookupSymbolIn<sim::SimVPIDefinitionMemberDeclOp>(
              design, original.getMemberAttr());
      auto semantic = addSemanticType(original.getOriginalType());
      if (!member || !definitionMemberIndices.count(member) || !semantic ||
          expressionRoots.size() >= expressionCursorLimit) {
        original.emitOpError(
            "original type default has no compact source root");
        return failure();
      }
      Source source = sourceFor(original);
      expressionRoots.push_back(
          {definitionMemberIndices.lookup(member), *semantic, 0,
           uint16_t(member.getVpiKind() == uint32_t(VPIObjectKind::ParamAssign)
                        ? VPIRelationKind::RhsRel
                        : VPIRelationKind::ExprRel),
           uint16_t(expressionRootDefinitionMember |
                    expressionRootConcreteTypeDefault),
           uint32_t(source.lineColumn >> 32), source});
    }
    llvm::sort(expressionRoots, [&](const auto &left, const auto &right) {
      return rootKey(left) < rootKey(right);
    });
    if (!expressionAttributeGroups.empty()) {
      design.emitOpError(
          "expression attribute owner has no retained occurrence");
      return failure();
    }
    if (pendingAttributes.size() >= UINT32_MAX) {
      design.emitOpError("too many VPI expression attributes");
      return failure();
    }
    for (auto [key, attribute] : pendingAttributes) {
      auto root = llvm::lower_bound(
          expressionRoots, key,
          [&](const auto &row, const auto &key) { return rootKey(row) < key; });
      if (root == expressionRoots.end() || rootKey(*root) != key)
        return failure();
      attribute.root = static_cast<uint32_t>(root - expressionRoots.begin());
      expressionAttributeRecords.push_back(attribute);
    }
    llvm::sort(expressionAttributeRecords,
               [](const auto &left, const auto &right) {
                 return std::tie(left.root, left.node, left.ordinal) <
                        std::tie(right.root, right.node, right.ordinal);
               });
    for (uint32_t index = 0; index != expressionAttributeRecords.size();
         ++index)
      expressionAttributeReverse.push_back(index);
    llvm::sort(expressionAttributeReverse, [&](uint32_t left, uint32_t right) {
      return expressionAttributeRecords[left].object <
             expressionAttributeRecords[right].object;
    });
    llvm::sort(frozenValueBindings, [](const FrozenValueBindingRecord &left,
                                       const FrozenValueBindingRecord &right) {
      return left.sourceIndexAndTable < right.sourceIndexAndTable;
    });
    if (std::adjacent_find(
            frozenValueBindings.begin(), frozenValueBindings.end(),
            [](const FrozenValueBindingRecord &left,
               const FrozenValueBindingRecord &right) {
              return left.sourceIndexAndTable == right.sourceIndexAndTable;
            }) != frozenValueBindings.end()) {
      design.emitOpError("duplicate immutable VPI value binding");
      return failure();
    }
  }
  return success();
}

LogicalResult DesignDatabaseSerializer::collectFixedProperties() {
  // Resolve immutable property ownership only after the physical tables have
  // reached their deterministic order. A backed source anchor aliases a scope
  // or code-unit record. Both operations may contribute disjoint metadata;
  // duplicate selectors must agree and the anchor is processed last so any
  // contradiction is diagnosed on the authoritative source identity.
  struct PropertySource {
    SmallVector<Operation *, 2> operations;
    uint32_t vpiKind = 0;
  };
  DenseMap<uint32_t, PropertySource> propertySources;
  llvm::DenseSet<StringRef> virtualClockingNames;
  for (const auto &node : expressionNodes)
    if (node.kind == uint32_t(VPIObjectKind::ClockingBlock) &&
        node.clockingName)
      virtualClockingNames.insert(node.clockingName.getValue());
  auto rememberPropertySource = [&](TableKind table, uint32_t index,
                                    uint32_t vpiKind,
                                    Operation *operation) -> LogicalResult {
    uint32_t packed = 0;
    if (!tryPackTableIndex(table, index, packed))
      return operation->emitError(
          "fixed VPI property source index cannot be packed");
    PropertySource &source = propertySources[packed];
    source.operations.clear();
    source.operations.push_back(operation);
    source.vpiKind = vpiKind;
    return success();
  };
  if (includeStatements) {
    for (auto [index, scope] : llvm::enumerate(scopes))
      if (failed(rememberPropertySource(TableKind::Scope,
                                        static_cast<uint32_t>(index),
                                        sim::vpiKindForScope(scope), scope)))
        return failure();
    for (auto [index, object] : llvm::enumerate(objects))
      if (object.identity &&
          failed(rememberPropertySource(TableKind::Object,
                                        static_cast<uint32_t>(index),
                                        object.vpiKind, object.identity)))
        return failure();
    for (auto [index, object] : llvm::enumerate(staticObjects))
      if (failed(rememberPropertySource(TableKind::StaticObject,
                                        static_cast<uint32_t>(index),
                                        object.vpiKind, object.identity)))
        return failure();
    for (auto [index, statement] : llvm::enumerate(statements))
      if (failed(rememberPropertySource(
              TableKind::Statement, static_cast<uint32_t>(index),
              statement.declaration.getVpiKind(), statement.declaration)))
        return failure();

    for (const auto &[anchorOperation, reference] : anchorRefs) {
      auto anchor = cast<sim::SimVPIObjectAnchorOp>(anchorOperation);
      uint32_t packed = 0;
      if (!tryPackTableIndex(reference.table, reference.index, packed)) {
        anchor.emitOpError("backed VPI property source index cannot be packed");
        return failure();
      }
      auto found = propertySources.find(packed);
      if (found == propertySources.end()) {
        anchor.emitOpError("backed VPI property source was not serialized");
        return failure();
      }
      found->second.vpiKind = reference.vpiKind;
      if (found->second.operations.front() != anchorOperation)
        found->second.operations.push_back(anchorOperation);
    }

    DenseSet<Operation *> acceptedMetadataSources;
    for (Operation *operation : explicitlyHandledFixedMetadata)
      acceptedMetadataSources.insert(operation);
    for (const auto &[packedSource, source] : propertySources)
      if (source.vpiKind != 0)
        for (Operation *operation : source.operations)
          acceptedMetadataSources.insert(operation);
    WalkResult metadataWalk = design.walk([&](Operation *operation) {
      if (hasFixedReflectionMetadata(operation) &&
          !acceptedMetadataSources.contains(operation)) {
        operation->emitError(
            "fixed VPI metadata has no concrete serialized property source");
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    if (metadataWalk.wasInterrupted())
      return failure();
  }

  DenseMap<uint64_t, unsigned> fixedPropertyIndices;
  auto addFixedProperty = [&](Operation *operation, uint32_t packedSource,
                              uint32_t exactKind, uint32_t selector,
                              Attribute value) -> LogicalResult {
    const VPIPropertyDescriptor *descriptor =
        findVPIProperty(exactKind, selector);
    if (!descriptor ||
        (descriptor->realization != VPIPropertyRealization::FixedImage &&
         descriptor->realization != VPIPropertyRealization::DefinitionImage &&
         descriptor->realization != VPIPropertyRealization::OptionalImage) ||
        selector > UINT16_MAX)
      return operation->emitError(
          "immutable property is not an encodable image property for "
          "its exact VPI kind");
    if (descriptor->realization == VPIPropertyRealization::DefinitionImage) {
      auto binding = definitionForSource.find(packedSource);
      if (binding != definitionForSource.end()) {
        DefinitionRecord &definition = definitions[binding->second];
        bool agrees = false;
        if (selector == 9) {
          auto string = dyn_cast<StringAttr>(value);
          agrees = string && string.getValue() ==
                                 definition.declaration.getDefinitionName();
        } else if (selector == 13 || selector == 14) {
          auto integer = dyn_cast<IntegerAttr>(value);
          auto directive = selector == 13
                               ? definition.declaration.getDefaultNetType()
                               : definition.declaration.getUnconnectedDrive();
          agrees = integer && directive && *directive == integer.getUInt();
        } else if (selector == 15) {
          auto string = dyn_cast<StringAttr>(value);
          agrees = string && !definition.source.file.empty() &&
                   string.getValue() == definition.source.file;
        } else if (selector == 16) {
          auto integer = dyn_cast<IntegerAttr>(value);
          agrees = integer && definition.source.lineColumn >> 32 ==
                                  integer.getValue().getZExtValue();
        } else if (selector == 33) {
          auto integer = dyn_cast<IntegerAttr>(value);
          agrees = integer && definition.declaration.getPrimitiveType() &&
                   *definition.declaration.getPrimitiveType() ==
                       integer.getValue().getZExtValue();
        }
        if (!agrees)
          return operation->emitError(
              "instance property conflicts with its shared VPI definition");
        return success();
      }
    }
    FixedPropertyRecord record;
    record.sourceIndexAndTable = packedSource;
    record.optionalImage =
        descriptor->realization == VPIPropertyRealization::OptionalImage;
    record.selector = static_cast<uint16_t>(selector);
    record.kindAndFlags = static_cast<uint16_t>(descriptor->valueKind);
    switch (descriptor->valueKind) {
    case VPIPropertyValueKind::Boolean:
      if (!isa<BoolAttr>(value))
        return operation->emitError("fixed Boolean VPI property is not bool");
      record.payload = cast<BoolAttr>(value).getValue();
      break;
    case VPIPropertyValueKind::Integer:
      if (!isa<IntegerAttr>(value) ||
          !cast<IntegerAttr>(value).getType().isSignlessInteger(32))
        return operation->emitError("fixed integer VPI property is not i32");
      record.payload = static_cast<uint64_t>(
          cast<IntegerAttr>(value).getValue().getSExtValue());
      if (hasVPIIntegerPropertyDomain(selector) &&
          !findVPIIntegerPropertyValue(selector,
                                       static_cast<uint32_t>(record.payload)))
        return operation->emitError(
            "fixed integer VPI property value is outside its generated "
            "domain");
      break;
    case VPIPropertyValueKind::Int64:
      if (!isa<IntegerAttr>(value) ||
          !cast<IntegerAttr>(value).getType().isSignlessInteger(64))
        return operation->emitError("fixed int64 VPI property is not i64");
      record.payload = static_cast<uint64_t>(
          cast<IntegerAttr>(value).getValue().getSExtValue());
      break;
    case VPIPropertyValueKind::String:
      if (!isa<StringAttr>(value))
        return operation->emitError("fixed string VPI property is not string");
      record.stringPayload = cast<StringAttr>(value).getValue().str();
      if (StringRef(record.stringPayload).contains('\0'))
        return operation->emitError(
            "fixed string VPI property contains an embedded NUL");
      break;
    }
    uint64_t key = (uint64_t{packedSource} << 16) | record.selector;
    auto [entry, inserted] = fixedPropertyIndices.try_emplace(
        key, static_cast<unsigned>(fixedProperties.size()));
    if (!inserted) {
      const FixedPropertyRecord &existing = fixedProperties[entry->second];
      if (existing.kindAndFlags != record.kindAndFlags ||
          existing.payload != record.payload ||
          existing.stringPayload != record.stringPayload)
        return operation->emitError(
            "conflicting immutable VPI property values for one physical "
            "object");
      return success();
    }
    fixedProperties.push_back(std::move(record));
    return success();
  };
  if (includeStatements) {
    Builder builder(design.getContext());
    auto addOperationProperties = [&](Operation *operation,
                                      uint32_t packedSource,
                                      uint32_t exactKind) -> LogicalResult {
      if (auto anchor = dyn_cast<sim::SimVPIObjectAnchorOp>(operation);
          anchor && anchor.getIsCompilationUnitAttr() &&
          failed(addFixedProperty(operation, packedSource, exactKind, 602,
                                  builder.getBoolAttr(true))))
        return failure();
      if (auto anchor = dyn_cast<sim::SimVPIObjectAnchorOp>(operation);
          anchor &&
          (exactKind == static_cast<uint32_t>(VPIObjectKind::IODecl) ||
           exactKind == static_cast<uint32_t>(VPIObjectKind::Parameter) ||
           exactKind == static_cast<uint32_t>(VPIObjectKind::SpecParam) ||
           exactKind == static_cast<uint32_t>(VPIObjectKind::Task) ||
           exactKind == static_cast<uint32_t>(VPIObjectKind::Function) ||
           (exactKind == static_cast<uint32_t>(VPIObjectKind::ClassDefn) &&
            llvm::any_of(sourceInheritance,
                         [&](Operation *declaration) {
                           auto type =
                               dyn_cast<sim::SimVPILexicalClassTypespecDeclOp>(
                                   declaration);
                           return type && type.getDefinitionAttr().getValue() ==
                                              anchor.getSymName();
                         }))) &&
          !anchor.getDebugName().empty())
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    anchor.getDebugNameAttr())))
          return failure();
      if (auto unit = dyn_cast<sim::SimCodeUnitDeclOp>(operation);
          unit && interfaceDeclarationIDs.contains(unit.getId()) &&
          sim::isVPIVisibleCodeUnit(unit))
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    unit.getDebugNameAttr())))
          return failure();
      if (auto constant = dyn_cast<sim::SimVPIEnumConstDeclOp>(operation))
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    constant.getNameAttr())))
          return failure();
      if (auto typespec = dyn_cast<sim::SimVPITypespecDeclOp>(operation);
          typespec && typespec.getOrigin() == sim::VPITypespecOrigin::Typedef)
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    typespec.getDebugNameAttr())))
          return failure();
      if (auto assignment =
              dyn_cast<sim::SimVPIClassParameterAssignDeclOp>(operation))
        if (assignment.getIsNamedAttr() &&
            failed(addFixedProperty(operation, packedSource, exactKind, 21,
                                    BoolAttr::get(design.getContext(), true))))
          return failure();
      if (auto type =
              dyn_cast<sim::SimVPILexicalClassTypespecDeclOp>(operation))
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    type.getDebugNameAttr())))
          return failure();
      if (auto alias =
              dyn_cast<sim::SimVPIUnresolvedTypeAliasDeclOp>(operation))
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    alias.getDebugNameAttr())))
          return failure();
      if (auto member = dyn_cast<sim::SimVPIClassMemberDeclOp>(operation))
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    member.getDebugNameAttr())))
          return failure();
      if (auto row = sim::get<sim::metadata::VpiUdpRow>(operation)) {
        constexpr uint32_t vpiSizeSelector = 4;
        auto count = IntegerAttr::get(IntegerType::get(design.getContext(), 32),
                                      row.size());
        if (failed(addFixedProperty(operation, packedSource, exactKind,
                                    vpiSizeSelector, count)))
          return failure();
      }
      // Most declaration names are the final hierarchy component. Keep a
      // sparse exact override only when that legacy derivation loses an
      // authoritative identifier (for example an escaped dotted name).
      auto needsExactName = [](StringAttr debugName,
                               std::optional<StringRef> hierarchy) {
        if (!debugName || debugName.getValue().empty())
          return false;
        StringRef leaf = hierarchy.value_or(debugName.getValue());
        size_t dot = leaf.rfind('.'), colon = leaf.rfind("::");
        if (colon != StringRef::npos && (dot == StringRef::npos || colon > dot))
          leaf = leaf.drop_front(colon + 2);
        else if (dot != StringRef::npos)
          leaf = leaf.drop_front(dot + 1);
        if (!leaf.consume_front(debugName.getValue()))
          return true;
        // Flattened array elements retain their declared subscripts in the
        // hierarchy. Those suffixes belong to vpiName, too.
        while (leaf.consume_front("[")) {
          int64_t index;
          if (leaf.consumeInteger(10, index) || !leaf.consume_front("]"))
            return true;
        }
        return !leaf.empty();
      };
      if (!virtualClockingNames.empty() &&
          exactKind == uint32_t(VPIObjectKind::ClockingBlock)) {
        auto block = cast<sim::SimVPIObjectAnchorOp>(operation);
        auto parent =
            block.getParentAttr()
                ? anchorsBySymbol.lookup(block.getParentAttr().getValue())
                : sim::SimVPIObjectAnchorOp{};
        if (parent &&
            parent.getVpiKind() == uint32_t(VPIObjectKind::Interface) &&
            virtualClockingNames.contains(block.getDebugName()) &&
            failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    block.getDebugNameAttr())))
          return failure();
      }
      if (auto storage = dyn_cast<sim::SimStorageDeclOp>(operation);
          storage && (staticLocalBindings.contains(storage.getId()) ||
                      anchoredVariableStorageIDs.contains(storage.getId()) ||
                      needsExactName(storage.getDebugNameAttr(),
                                     storage.getHierarchicalName())))
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    storage.getDebugNameAttr())))
          return failure();
      if (auto net = dyn_cast<sim::SimNetDeclOp>(operation);
          net &&
          needsExactName(net.getDebugNameAttr(), net.getHierarchicalName()))
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    net.getDebugNameAttr())))
          return failure();
      if (isa<sim::SimVPIForeachDeclOp>(operation))
        if (failed(addFixedProperty(operation, packedSource, exactKind, 39,
                                    builder.getI32IntegerAttr(36))))
          return failure();
      if (auto local = dyn_cast<sim::SimVPILocalDeclOp>(operation)) {
        if (failed(addFixedProperty(operation, packedSource, exactKind, 2,
                                    local.getDebugNameAttr())))
          return failure();
        if (findVPIProperty(exactKind, 50) &&
            failed(addFixedProperty(operation, packedSource, exactKind, 50,
                                    builder.getBoolAttr(true))))
          return failure();
      }
      if (auto member = dyn_cast<sim::SimVPIClassMemberDeclOp>(operation);
          member && member.getFieldAttr() &&
          (exactKind == static_cast<uint32_t>(VPIObjectKind::NamedEvent) ||
           exactKind == static_cast<uint32_t>(VPIObjectKind::NamedEventArray)))
        if (failed(addFixedProperty(
                operation, packedSource, exactKind, 50,
                builder.getBoolAttr(
                    !classMemberFields.lookup(member).getIsStatic()))))
          return failure();
      if (operation->hasAttr("is_protected") &&
          failed(addFixedProperty(operation, packedSource, exactKind, 74,
                                  builder.getBoolAttr(true))))
        return failure();
      if (auto location = dyn_cast_or_null<FileLineColLoc>(
              operation->getAttr("definition_loc"))) {
        if (location.getLine() > INT32_MAX)
          return operation->emitError(
              "definition_loc line exceeds the VPI 32-bit integer range");
        if (failed(addFixedProperty(
                operation, packedSource, exactKind, 15,
                builder.getStringAttr(location.getFilename().getValue()))) ||
            failed(addFixedProperty(
                operation, packedSource, exactKind, 16,
                builder.getI32IntegerAttr(location.getLine()))))
          return failure();
      }
      if (auto properties = operation->getAttrOfType<sim::VPIPropertySetAttr>(
              "vpi_properties")) {
        for (Attribute attribute : properties.getProperties()) {
          auto property = cast<sim::VPIPropertyAttr>(attribute);
          uint32_t selector = static_cast<uint32_t>(
              property.getSelector().getValue().getZExtValue());
          if ((isa<sim::SimStatementDeclOp>(operation) &&
               (statementAssertionFlag(selector) || selector == 603 ||
                (selector == 41 &&
                 exactKind == uint32_t(VPIObjectKind::EventStmt)))) ||
              (unpackTableIndexKind(packedSource) == TableKind::StaticObject &&
               (concurrentAssertionPropertyBits(selector).known ||
                isVPIClockingEdgeProperty(selector) ||
                (exactKind == uint32_t(VPIObjectKind::ModPath) &&
                 isModulePathProperty(selector)) ||
                (exactKind == uint32_t(VPIObjectKind::PathTerm) &&
                 isPathTermProperty(selector)) ||
                (exactKind == uint32_t(VPIObjectKind::Tchk) &&
                 selector == 38 /* vpiTchkType */) ||
                (exactKind == uint32_t(VPIObjectKind::TchkTerm) &&
                 selector == 36 /* vpiEdge */) ||
                (selector == 55 &&
                 exactKind == uint32_t(VPIObjectKind::Attribute)) ||
                (hasVPILocalDeclarationDirection(exactKind) &&
                 selector == 20))))
            continue;
          if (failed(addFixedProperty(operation, packedSource, exactKind,
                                      selector, property.getValue())))
            return failure();
        }
      }
      return success();
    };
    auto addCodeUnitProperties = [&](Operation *operation,
                                     uint32_t packedSource,
                                     uint32_t exactKind) -> LogicalResult {
      auto codeUnit = dyn_cast<sim::SimCodeUnitDeclOp>(operation);
      if (!codeUnit ||
          exactKind != static_cast<uint32_t>(VPIObjectKind::Always))
        return success();
      uint32_t alwaysType = 0;
      switch (codeUnit.getCodeUnitKind()) {
      case sim::EntryKind::Always:
        alwaysType = 1;
        break;
      case sim::EntryKind::AlwaysComb:
        alwaysType = 2;
        break;
      case sim::EntryKind::AlwaysFF:
        alwaysType = 3;
        break;
      case sim::EntryKind::AlwaysLatch:
        alwaysType = 4;
        break;
      default:
        return codeUnit.emitOpError(
            "VPI always object has a non-always code-unit kind");
      }
      return addFixedProperty(operation, packedSource, exactKind, 624,
                              builder.getI32IntegerAttr(alwaysType));
    };
    for (const auto &[packedSource, source] : propertySources) {
      if (source.vpiKind == 0)
        continue;
      for (Operation *operation : source.operations)
        if (failed(addOperationProperties(operation, packedSource,
                                          source.vpiKind)) ||
            failed(
                addCodeUnitProperties(operation, packedSource, source.vpiKind)))
          return failure();
    }
    for (auto [index, call] : llvm::enumerate(callDeclarations)) {
      const auto *property = reflection::findVPIProperty(call.getVpiKind(), 2);
      if (property &&
          failed(addFixedProperty(call, callSiteBindings[index].object,
                                  call.getVpiKind(), 2, call.getNameAttr())))
        return failure();
    }
    // Required image Booleans encode false by absence. Optional image facts
    // retain explicit false because absence requests the derived fallback.
    fixedProperties.erase(
        std::remove_if(
            fixedProperties.begin(), fixedProperties.end(),
            [](const FixedPropertyRecord &property) {
              return property.kindAndFlags ==
                         static_cast<uint16_t>(VPIPropertyValueKind::Boolean) &&
                     property.payload == 0 && !property.optionalImage;
            }),
        fixedProperties.end());
    llvm::sort(fixedProperties, [](const FixedPropertyRecord &left,
                                   const FixedPropertyRecord &right) {
      return std::tie(left.sourceIndexAndTable, left.selector) <
             std::tie(right.sourceIndexAndTable, right.selector);
    });

    // Freeze the exact post-collapse net subtype per physical bit. Execution
    // deliberately canonicalizes wand/triand and wor/trior into common
    // resolution categories, so the VPI image must follow the dominating
    // declaration's original selector-22 value instead. Isolated ranges stay
    // compact: only bits named by a connection split the declaration-wide
    // default run.
    analysis::NetConnectivityAnalysis connectivity(design);
    DenseMap<uint64_t, std::pair<sim::SimNetDeclOp, uint32_t>> netObjects;
    for (auto [objectIndex, object] : llvm::enumerate(objects))
      if (object.kind == TALOS_RT_DESIGN_RECORD_NET)
        if (auto net = dyn_cast_if_present<sim::SimNetDeclOp>(object.identity))
          netObjects[net.getId()] = {net, static_cast<uint32_t>(objectIndex)};
    auto declaredNetType = [&](uint64_t netID) -> std::optional<uint32_t> {
      auto found = netObjects.find(netID);
      if (found == netObjects.end())
        return std::nullopt;
      uint32_t packedSource = 0;
      if (!tryPackTableIndex(TableKind::Object, found->second.second,
                             packedSource))
        return std::nullopt;
      auto property = std::lower_bound(
          fixedProperties.begin(), fixedProperties.end(),
          std::pair{packedSource, uint16_t{22}},
          [](const FixedPropertyRecord &record, const auto &key) {
            return std::pair{record.sourceIndexAndTable, record.selector} < key;
          });
      if (property == fixedProperties.end() ||
          property->sourceIndexAndTable != packedSource ||
          property->selector != 22 ||
          property->kindAndFlags !=
              static_cast<uint16_t>(VPIPropertyValueKind::Integer))
        return std::nullopt;
      return static_cast<uint32_t>(property->payload);
    };
    auto appendResolvedRun = [&](uint32_t objectIndex, uint64_t firstBit,
                                 uint64_t bitCount,
                                 std::optional<uint32_t> netType) {
      if (bitCount == 0 || !netType)
        return;
      if (!resolvedNetRuns.empty()) {
        ResolvedNetRunRecord &previous = resolvedNetRuns.back();
        if (previous.objectIndex == objectIndex &&
            previous.netType == *netType &&
            previous.firstBit + previous.bitCount == firstBit) {
          previous.bitCount += bitCount;
          return;
        }
      }
      resolvedNetRuns.push_back({objectIndex, *netType, firstBit, bitCount});
    };
    constexpr uint32_t interconnectNetType = 16;
    auto commonTypedNetType =
        [&](ArrayRef<analysis::NetBit> bits) -> std::optional<uint32_t> {
      std::optional<uint32_t> type;
      for (analysis::NetBit bit : bits) {
        std::optional<uint32_t> candidate = declaredNetType(bit.net);
        if (candidate == interconnectNetType)
          continue;
        if (!candidate || (type && type != candidate))
          return std::nullopt;
        type = candidate;
      }
      return type;
    };
    ArrayRef<analysis::NetBit> connected = connectivity.getConnectedBits();
    for (const auto &[netID, entry] : netObjects) {
      sim::SimNetDeclOp net = entry.first;
      uint32_t objectIndex = entry.second;
      std::optional<uint64_t> width = connectivity.getNetWidth(netID);
      if (!width)
        continue;
      std::optional<uint32_t> ownType = declaredNetType(netID);
      if (ownType == interconnectNetType)
        ownType.reset();
      auto bit = std::lower_bound(connected.begin(), connected.end(),
                                  analysis::NetBit{netID, 0});
      uint64_t position = 0;
      while (bit != connected.end() && bit->net == netID) {
        if (bit->offset >= *width) {
          net.emitOpError("connected net bit exceeds its declared width");
          return failure();
        }
        appendResolvedRun(objectIndex, position, bit->offset - position,
                          ownType);
        std::optional<uint32_t> resolvedType;
        analysis::NetDominance dominance = connectivity.getDominance(*bit);
        if (dominance.kind == analysis::NetDominanceKind::Isolated) {
          resolvedType = ownType;
        } else if (dominance.kind == analysis::NetDominanceKind::Unique ||
                   dominance.kind == analysis::NetDominanceKind::Ambiguous) {
          ArrayRef<analysis::NetBit> dominators =
              connectivity.getDominatingBits(*bit);
          // A generic interconnect contributes connectivity but cannot
          // supply the post-elaboration type (IEEE 1800-2023 23.3.3.7.1). The
          // execution graph can terminate at its wire-shaped descriptor.
          // If all sinks are generic, use the component's common typed
          // declaration. A component without a unique family has no run.
          bool genericSinks =
              !dominators.empty() &&
              llvm::all_of(dominators, [&](auto dominator) {
                return declaredNetType(dominator.net) == interconnectNetType;
              });
          resolvedType = commonTypedNetType(
              genericSinks ? connectivity.getComponent(*bit) : dominators);
        }
        appendResolvedRun(objectIndex, bit->offset, 1, resolvedType);
        position = bit->offset + 1;
        ++bit;
      }
      appendResolvedRun(objectIndex, position, *width - position, ownType);
    }
    llvm::sort(resolvedNetRuns, [](const ResolvedNetRunRecord &left,
                                   const ResolvedNetRunRecord &right) {
      return std::tie(left.objectIndex, left.firstBit) <
             std::tie(right.objectIndex, right.firstBit);
    });

    // Freeze the effective delay of every reflected net bit. Missing delay
    // metadata and the canonical all--1 per-bit marker both mean immediate
    // propagation and are represented by gaps. Every net query remains total
    // without touching execution state or scheduler structures.
    auto appendNetDelayRun = [&](uint32_t objectIndex, uint64_t firstBit,
                                 uint64_t bitCount,
                                 std::array<int64_t, 3> delays) {
      if (bitCount == 0 || delays == std::array<int64_t, 3>{})
        return;
      if (!netDelayRuns.empty()) {
        NetDelayRunRecord &previous = netDelayRuns.back();
        if (previous.objectIndex == objectIndex && previous.delays == delays &&
            previous.firstBit + previous.bitCount == firstBit) {
          previous.bitCount += bitCount;
          return;
        }
      }
      netDelayRuns.push_back({objectIndex, firstBit, bitCount, delays});
    };
    for (auto [objectIndex, object] : llvm::enumerate(objects)) {
      if (object.kind != TALOS_RT_DESIGN_RECORD_NET)
        continue;
      auto net = dyn_cast_if_present<sim::SimNetDeclOp>(object.identity);
      std::optional<uint64_t> width = simulationWidth(object.type);
      if (!net || !width)
        continue;
      ArrayRef<int64_t> encoded;
      if (auto delays = net.getPropagationDelays())
        encoded = *delays;
      if (encoded.empty())
        continue;
      if (encoded.size() == 3) {
        std::array<int64_t, 3> delays{};
        if (encoded[0] != -1)
          delays = {encoded[0], encoded[1], encoded[2]};
        appendNetDelayRun(static_cast<uint32_t>(objectIndex), 0, *width,
                          delays);
        continue;
      }
      for (uint64_t bit = 0; bit != *width; ++bit) {
        std::array<int64_t, 3> delays{};
        size_t base = bit * 3;
        if (encoded[base] != -1)
          delays = {encoded[base], encoded[base + 1], encoded[base + 2]};
        appendNetDelayRun(static_cast<uint32_t>(objectIndex), bit, 1, delays);
      }
    }

    // Collapsed declared-net identities intentionally do not duplicate these
    // per-bit runs. Cold VPI queries follow their generated vpiSimNet edge to
    // the canonical physical net, keeping image size linear in the physical
    // design rather than in the number of declared alias spellings.
    llvm::sort(netDelayRuns, [](const NetDelayRunRecord &left,
                                const NetDelayRunRecord &right) {
      return std::tie(left.objectIndex, left.firstBit) <
             std::tie(right.objectIndex, right.firstBit);
    });
  }
  return success();
}

} // namespace talos::bytecode
