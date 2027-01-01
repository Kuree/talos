//===- PrepareTopologyDefinitions.cpp - Descriptor definitions ------------===//
//
// DesignDescriptorMaterializer's definition members and instances, the
// scope-owned statements and UDP definitions, the named event array anchors,
// nettype and type alias indexes, the anchor types, the definition
// specializations and the original parameter defaults.
//
//===----------------------------------------------------------------------===//

#include "DesignDescriptorMaterializer.h"

#include "PrepareTopology.h"
#include "talos/Frontend/UPF.h"

#include "Detail.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"

#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"

#include <algorithm>
#include <cmath>

using namespace mlir;

namespace talos::simlowering {

// Source defaults belong to the declaration, independently of each instance's
// effective specialization. Normalize references to declaration positions
// before comparing instances; per-instance symbol spellings are not identity.
FailureOr<ArrayAttr>
DesignDescriptorMaterializer::originalDefaultKey(Operation *parameter) {
  SmallVector<Operation *> pending;
  for (Operation *child : getChildren(parameter))
    if (isa<semantic::SVSourceParameterActualOp>(parameter) ||
        isa<semantic::SVSourceValueDefaultOp, semantic::SVSourceTypeDefaultOp,
            semantic::SVSourceTypeReferenceDefaultOp,
            semantic::SVSourceUnsupportedDefaultOp>(child))
      pending.push_back(child);
  SmallVector<Attribute> nodes;
  SymbolTableCollection symbols;
  while (!pending.empty()) {
    Operation *node = pending.pop_back_val();
    NamedAttrList key;
    key.set("kind", builder.getStringAttr(node->getName().getStringRef()));
    if (isa<semantic::SVSourceParameterReferenceOp,
            semantic::SVSourceTypeReferenceDefaultOp>(node)) {
      auto reference = node->getAttrOfType<FlatSymbolRefAttr>("parameter");
      Operation *target = symbols.lookupNearestSymbolFrom(node, reference);
      if (!target || target->getParentOp() != parameter->getParentOp())
        return node->emitError("original default requires an exact "
                               "same-definition parameter reference"),
               failure();
      uint64_t ordinal = 0;
      bool found = false;
      for (Operation &sibling : parameter->getBlock()->getOperations()) {
        if (!isa<semantic::SVParameterSymbolOp,
                 semantic::SVTypeParameterSymbolOp>(sibling))
          continue;
        if (&sibling == target) {
          found = true;
          break;
        }
        ++ordinal;
      }
      if (!found)
        return node->emitError("original default reference has no "
                               "declaration position"),
               failure();
      key.set("parameter_ordinal", builder.getI64IntegerAttr(ordinal));
    } else if (isa<semantic::SVIntegerLiteralOp, semantic::SVRealLiteralOp>(
                   node)) {
      auto frozen = freezeSemanticConstant(node);
      if (failed(frozen))
        return failure();
      key.set("value", *frozen);
      key.set("semantic_type", node->getAttr("semantic_type"));
    } else if (isa<semantic::SVSourceUnaryExpressionOp,
                   semantic::SVSourceBinaryExpressionOp>(node)) {
      key.set("operator_kind", node->getAttr("operator_kind"));
    } else if (isa<semantic::SVSourceTypeDefaultOp>(node)) {
      key.set("semantic_type", node->getAttr("semantic_type"));
    } else if (isa<semantic::SVSourceUnsupportedDefaultOp>(node)) {
      key.set("syntax", node->getAttr("syntax"));
    }
    auto children = getChildren(node);
    key.set("operand_count", builder.getI64IntegerAttr(children.size()));
    nodes.push_back(key.getDictionary(builder.getContext()));
    for (Operation *child : llvm::reverse(children))
      pending.push_back(child);
  }
  return builder.getArrayAttr(nodes);
}

LogicalResult DesignDescriptorMaterializer::planDefinitionMembers() {
  // IO declarations are source-definition members, not the per-instance
  // vpiPort connection objects that later phases emit. Preserve their
  // invariant identity once, then share effective type sets across all
  // instances with the same elaborated specialization.
  // Keep the declaration shape independent of whether an untyped parameter
  // specializes to a value that the numeric payload can represent.
  llvm::DenseMap<Attribute, llvm::DenseSet<uint64_t>> unsupportedParameters;
  semanticRoot.walk<WalkOrder::PreOrder>(
      [&](semantic::SVInstanceBodySymbolOp body) {
        if (isCompileTimeOnlyInstanceMember(body))
          return;
        uint64_t scopeId = scopes.lookup(body);
        if (scopeId >= scopes.declarations.size())
          return;
        sim::SimScopeDeclOp scope = scopes.declarations[scopeId];
        auto definition = scope.getVpiDefinitionAttr();
        if (!definition)
          return;
        uint64_t parameterOrdinal = 0;
        for (Operation &child : body.getBody().front()) {
          if (!isa<semantic::SVParameterSymbolOp,
                   semantic::SVTypeParameterSymbolOp>(child))
            continue;
          if (isa<semantic::SVParameterSymbolOp>(child)) {
            // $ is no value of a type (IEEE 1800-2023 6.20.7).
            auto value = child.getAttrOfType<StringAttr>("constant_value");
            bool supported = !value || value.getValue() != "$";
            if (supported) {
              auto type = getNormalizedSemanticType(&child);
              if (failed(type)) {
                invalid = true;
                return;
              }
              supported = sim::isVPIFrozenNumericType(*type);
            }
            if (!supported)
              unsupportedParameters[definition].insert(parameterOrdinal);
          }
          ++parameterOrdinal;
        }
      });
  if (invalid)
    return failure();
  semanticRoot.walk<WalkOrder::PreOrder>([&](semantic::SVInstanceBodySymbolOp
                                                 body) {
    if (isCompileTimeOnlyInstanceMember(body))
      return;
    uint64_t scopeId = scopes.lookup(body);
    if (scopeId >= scopes.declarations.size())
      return;
    sim::SimScopeDeclOp scope = scopes.declarations[scopeId];
    FlatSymbolRefAttr definition = scope.getVpiDefinitionAttr();
    uint32_t scopeKind = sim::vpiKindForScope(scope);
    if (!definition || (scopeKind != uint32_t(VPIKind::Module) &&
                        scopeKind != uint32_t(VPIKind::Interface) &&
                        (scopeKind != uint32_t(VPIKind::Program) ||
                         !preserveVPIMethodBindings)))
      return;

    SmallVector<DefinitionMemberSignature> signatures;
    SmallVector<Operation *> members;
    uint64_t parameterOrdinal = 0;
    for (Operation &child : body.getBody().front()) {
      DefinitionMemberSignature signature{{}, getSemanticLocation(&child)};
      auto &direction = signature.direction;
      if (isa<semantic::SVParameterSymbolOp, semantic::SVTypeParameterSymbolOp>(
              child)) {
        signature.kind = isa<semantic::SVTypeParameterSymbolOp>(child)
                             ? VPIKind::TypeParameter
                             : VPIKind::Parameter;
        uint64_t sourceOrdinal = parameterOrdinal++;
        if (signature.kind == VPIKind::Parameter &&
            unsupportedParameters[definition].contains(sourceOrdinal))
          continue;
        signature.localParam = child.hasAttr("is_local_param");
        signature.explicitRange = child.hasAttr("has_explicit_range");
        auto originalDefault = originalDefaultKey(&child);
        if (failed(originalDefault)) {
          invalid = true;
          return;
        }
        signature.originalDefault = *originalDefault;
        signature.unavailableDefault = !originalDefault->empty();
      } else if (scopeKind != uint32_t(VPIKind::Module) &&
                 !preserveVPIMethodBindings) {
        continue;
      } else if (auto port = dyn_cast<semantic::SVPortSymbolOp>(child)) {
        switch (port.getDirection()) {
        case semantic::SVArgumentDirection::In:
          direction = sim::VPIIODirection::Input;
          break;
        case semantic::SVArgumentDirection::Out:
          direction = sim::VPIIODirection::Output;
          break;
        case semantic::SVArgumentDirection::InOut:
          direction = sim::VPIIODirection::InOut;
          break;
        case semantic::SVArgumentDirection::Ref:
          direction = sim::VPIIODirection::Ref;
          break;
        }
        // IEEE 1800-2023 37.13 defines virtual-interface IO declarations
        // as directionless, irrespective of the source argument mode.
        if (auto type = child.getAttrOfType<TypeAttr>("semantic_type");
            type && isa<semantic::VirtualInterfaceType>(type.getValue()))
          direction = sim::VPIIODirection::Undefined;
      } else if (!isa<semantic::SVInterfacePortSymbolOp>(child)) {
        // A multi-port is a vpiPort association. Its leaf declarations
        // appear as ordinary SVPortSymbolOps and are the IODecl objects.
        continue;
      }
      StringRef name = getDebugName(&child);
      // Empty ordered-port slots are connectivity placeholders, not IO
      // declarations in the source definition's VPI object graph.
      if (name.empty())
        continue;
      signature.name = name.str();
      signature.location = getSemanticLocation(&child);
      signatures.push_back(signature);
      members.push_back(&child);
    }

    DefinitionMemberPlan &plan = definitionMemberPlans[definition.getValue()];
    if (!plan.initialized) {
      plan.initialized = true;
      plan.signatures = signatures;
      for (auto [ordinal, signature] : llvm::enumerate(signatures)) {
        std::string symbol = (Twine("__talos_vpi_definition_member_") +
                              Twine(nextDefinitionMemberId++))
                                 .str();
        auto declaration = sim::SimVPIDefinitionMemberDeclOp::create(
            builder, signature.location, builder.getStringAttr(symbol),
            definition,
            builder.getI32IntegerAttr(static_cast<uint32_t>(signature.kind)),
            builder.getI32IntegerAttr(static_cast<uint32_t>(ordinal)),
            builder.getStringAttr(signature.name),
            signature.kind == VPIKind::IODecl
                ? sim::VPIIODirectionAttr::get(builder.getContext(),
                                               signature.direction)
                : sim::VPIIODirectionAttr{},
            signature.localParam ? builder.getUnitAttr() : UnitAttr{},
            signature.explicitRange ? builder.getUnitAttr() : UnitAttr{},
            signature.unavailableDefault ? builder.getUnitAttr() : UnitAttr{},
            UnitAttr{}, UnitAttr{}, UnitAttr{}, UnitAttr{}, UnitAttr{},
            UnitAttr{});
        plan.memberSymbols.push_back(FlatSymbolRefAttr::get(declaration));
      }
    } else if (plan.signatures.size() != signatures.size()) {
      emitError(getSemanticLocation(body))
          << "instances of one definition disagree on declaration "
             "count";
      invalid = true;
      return;
    } else {
      for (auto [expected, actual] :
           llvm::zip_equal(plan.signatures, signatures)) {
        if (expected.name != actual.name || expected.kind != actual.kind ||
            expected.direction != actual.direction ||
            expected.localParam != actual.localParam ||
            expected.explicitRange != actual.explicitRange ||
            expected.unavailableDefault != actual.unavailableDefault ||
            expected.originalDefault != actual.originalDefault) {
          emitError(getSemanticLocation(body))
              << "instances of one definition disagree on declaration "
                 "identity";
          invalid = true;
          return;
        }
      }
    }
    if (!signatures.empty() ||
        llvm::any_of(getChildren(body), [](Operation *child) {
          return isa<semantic::SVSourceParameterActualOp>(child);
        }))
      definitionInstancePlans.push_back(
          {body, scope, definition, std::move(members)});
  });
  if (invalid)
    return failure();
  return success();
}

void DesignDescriptorMaterializer::planScopeOwnedStatements() {
  // Continuous assignments, including net declaration assignments, and net
  // aliases are scope-owned VPI statement objects even though assignments have
  // an internal
  // executable code unit. Preserve their source identity independently of
  // that executable representation. The generated traversal model decides
  // whether the exact lexical scope may expose each statement kind.
  uint64_t nextStatementId = 1;
  llvm::DenseMap<Operation *, llvm::DenseMap<uint32_t, uint64_t>>
      nextStatementOrdinal;
  auto isInUninstantiatedGenerate = [](Operation *operation) {
    for (Operation *cursor = operation; cursor;
         cursor = cursor->getParentOp()) {
      auto generate = dyn_cast<semantic::SVGenerateBlockSymbolOp>(cursor);
      if (!generate)
        continue;
      auto uninstantiated =
          generate->getAttrOfType<BoolAttr>("is_uninstantiated");
      if (uninstantiated && uninstantiated.getValue())
        return true;
    }
    return false;
  };
  semanticRoot->walk<WalkOrder::PreOrder>(
      [&](Operation *source) {
        VPIKind statementKind;
        Operation *netInitializer = nullptr;
        if (isa<semantic::SVContinuousAssignSymbolOp>(source))
          statementKind = VPIKind::ContAssign;
        else if (isa<semantic::SVNetSymbolOp>(source)) {
          auto initializers = getNetInitializerExpressions(source);
          if (initializers.size() != 1)
            return;
          statementKind = VPIKind::ContAssign;
          netInitializer = initializers.front();
        } else if (isa<semantic::SVNetAliasSymbolOp>(source))
          statementKind = VPIKind::AliasStmt;
        else
          return;
        if (isCompileTimeOnlyInstanceMember(source) ||
            isInUninstantiatedGenerate(source))
          return;

        Location location = getSemanticLocation(source);
        Operation *owner = source->getParentOp();
        while (owner && !anchorKinds.count(owner))
          owner = owner->getParentOp();
        if (!owner) {
          emitError(location)
              << "VPI scope-owned statement has no persistent lexical anchor";
          invalid = true;
          return;
        }

        uint32_t ownerKind = static_cast<uint32_t>(anchorKinds.lookup(owner));
        uint32_t selector = static_cast<uint32_t>(statementKind);
        const auto *edge = reflection::findVPITraversal(
            ownerKind, selector, reflection::VPITraversalMode::Iterate);
        if (!edge || !edge->statementContainment ||
            !reflection::vpiObjectSetContains(edge->targets, selector)) {
          emitError(location)
              << "VPI " << reflection::findVPIObjectKind(selector)->apiName
              << " is not legal in lexical owner kind " << ownerKind;
          invalid = true;
          return;
        }

        sim::SimVPIObjectAnchorOp ownerAnchor =
            anchorDeclarations.lookup(owner);
        if (!ownerAnchor) {
          emitError(location)
              << "VPI statement lexical anchor was not materialized";
          invalid = true;
          return;
        }
        sim::VPIObjectBackingAttr backing = ownerAnchor.getBackingAttr();
        bool physicalScope =
            backing && backing.getKind() == sim::VPIObjectBackingKind::Scope;
        // IEEE 1800-2023 37.76 defines an N-net alias declaration as N-1
        // alias objects, each relating one of the first N-1 nets to the final
        // net. A continuous-assignment declaration always contributes one.
        size_t statementCount = 1;
        SmallVector<Operation *> aliasOperands;
        if (isa<semantic::SVNetAliasSymbolOp>(source)) {
          aliasOperands = getChildren(source);
          size_t operandCount = aliasOperands.size();
          statementCount = operandCount > 1 ? operandCount - 1 : 0;
        }
        for (size_t statement = 0; statement != statementCount; ++statement) {
          uint64_t statementId = nextStatementId++;
          uint64_t ordinal = nextStatementOrdinal[owner][selector]++;
          auto declaration = sim::SimStatementDeclOp::create(
              builder, location, statementId, IntegerAttr{},
              scopes.lookup(source), selector, IntegerAttr{}, StringAttr{},
              UnitAttr{}, UnitAttr{});
          SmallVector<Attribute> properties;
          if (auto strengths = driverProperties(source))
            llvm::append_range(properties, strengths.getProperties());
          if (netInitializer)
            properties.push_back(sim::VPIPropertyAttr::get(
                builder.getContext(), builder.getI32IntegerAttr(43),
                builder.getBoolAttr(true))); // vpiNetDeclAssign
          if (!properties.empty())
            declaration->setAttr(
                "vpi_properties",
                sim::VPIPropertySetAttr::get(builder.getContext(),
                                             builder.getArrayAttr(properties)));
          if (statementKind == VPIKind::ContAssign)
            scopeOwnedStatementPlans.push_back(
                {source, statementId, scopes.lookup(source), statementKind,
                 nullptr, netInitializer});
          else
            scopeOwnedStatementPlans.push_back(
                {source, statementId, scopes.lookup(source), statementKind,
                 aliasOperands[statement], aliasOperands.back()});
          sim::SimVPIStatementRelationDeclOp::create(
              builder, location,
              physicalScope ? sim::VPIStatementSourceKind::Scope
                            : sim::VPIStatementSourceKind::Anchor,
              physicalScope ? backing.getId().getValue().getZExtValue()
                            : anchorInventoryIds.lookup(owner),
              ownerKind, selector, ordinal,
              uint32_t{1} << static_cast<uint32_t>(
                  reflection::VPITraversalMode::Iterate),
              statementId);
        }
      });
  nextSyntheticInventoryId = anchorSources.size();
  if (preserveVPIMethodBindings) {
    auto makeUdpAnchor = [&](Location location, VPIKind kind,
                             FlatSymbolRefAttr owner, uint64_t ordinal,
                             StringAttr name = {}, IntegerAttr inputCount = {},
                             sim::VPITypeSemanticsAttr type = {}) {
      uint64_t id = nextSyntheticInventoryId++;
      return sim::SimVPIObjectAnchorOp::create(
          builder, location, "__talos_vpi_udp_" + std::to_string(id), id,
          uint32_t(kind), /*enclosing_scope_id=*/0, owner, ordinal,
          builder.getStringAttr(""), name ? name : builder.getStringAttr(""),
          UnitAttr{}, sim::VPIObjectBackingAttr{}, DenseI64ArrayAttr{},
          DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
          inputCount, type, sim::FrozenConstantAttr{}, UnitAttr{},
          FlatSymbolRefAttr{}, UnitAttr{}, StringAttr{}, UnitAttr{});
    };
    auto addUdpDefinitionEdge = [&](sim::SimVPIObjectAnchorOp source,
                                    FlatSymbolRefAttr definition) {
      auto context = builder.getContext();
      sim::SimVPIRelationDeclOp::create(
          builder, source.getLoc(),
          sim::VPIObjectRefAttr::get(context, FlatSymbolRefAttr::get(source)),
          uint32_t(VPIKind::UdpDefn), sim::VPIRelationMode::Handle, 0,
          sim::VPIObjectRefAttr::get(context, definition));
    };
    struct UdpDefinition {
      FlatSymbolRefAttr inventory;
      FlatSymbolRefAttr handle;
    };
    DenseMap<Operation *, UdpDefinition> udpDefinitions;
    // UDPs are top-level definitions (IEEE 1800-2023 29.3).
    for (auto source : module.getOps<semantic::SVPrimitiveSymbolOp>()) {
      auto rows = sim::get<sim::metadata::VpiUdpRows>(source);
      auto udp = source->getAttrOfType<DictionaryAttr>("udp_metadata");
      if (!udp)
        continue;
      auto ports = udp.getAs<ArrayAttr>("port_names");
      auto sequential = udp.getAs<BoolAttr>("is_sequential");
      auto name = udp.getAs<StringAttr>("name");
      if (!rows || !ports || ports.size() < 2 || !sequential || !name ||
          !llvm::all_of(ports, llvm::IsaPred<StringAttr>)) {
        source.emitOpError("invalid UDP source definition for VPI reflection");
        invalid = true;
        continue;
      }
      Location location = getSemanticLocation(source);
      auto declaration = sim::SimVPIDefinitionDeclOp::create(
          builder, location,
          "__talos_vpi_udp_definition_" +
              std::to_string(nextSyntheticInventoryId),
          uint32_t(VPIKind::UdpDefn), name.getValue(), LocationAttr{},
          builder.getI32IntegerAttr(
              sequential.getValue() ? reflection::vpiSequentialUdpPrimitive
                                    : reflection::vpiCombinationalUdpPrimitive),
          IntegerAttr{}, IntegerAttr{});
      auto definition = makeUdpAnchor(
          location, VPIKind::UdpDefn, {}, nextAnchorOrdinal[nullptr]++, {},
          builder.getI64IntegerAttr(ports.size() - 1));
      auto inventory = FlatSymbolRefAttr::get(declaration);
      auto handle = FlatSymbolRefAttr::get(definition);
      udpDefinitions.try_emplace(source, UdpDefinition{inventory, handle});
      sim::SimVPIDefinitionBindingOp::create(builder, location, handle,
                                             inventory);
      // UDP ports are scalar and the first is the output (IEEE 1800-2023 29.3.1).
      auto logic =
          semantic::IntegralType::get(builder.getContext(), 1, false, true, 0,
                                      0, semantic::SVIntegralFlavor::Logic);
      auto type = makeVPITypeSemantics(logic, location, {}, source);
      if (failed(type)) {
        invalid = true;
        continue;
      }
      uint64_t ordinal = 0;
      for (auto port : ports.getAsRange<StringAttr>()) {
        auto io = makeUdpAnchor(location, VPIKind::IODecl, handle, ordinal,
                                port, {}, *type);
        sim::set<sim::metadata::VpiIODirection>(
            io, sim::VPIIODirectionAttr::get(builder.getContext(),
                                             ordinal == 0
                                                 ? sim::VPIIODirection::Output
                                                 : sim::VPIIODirection::Input));
        addUdpDefinitionEdge(io, handle);
        ++ordinal;
      }
      for (Attribute row : rows) {
        auto symbols = dyn_cast<DenseI16ArrayAttr>(row);
        if (!symbols ||
            uint64_t(symbols.size()) != ports.size() + sequential.getValue()) {
          source.emitOpError("invalid authored UDP table row");
          invalid = true;
          break;
        }
        auto entry =
            makeUdpAnchor(location, VPIKind::TableEntry, handle, ordinal++);
        sim::set<sim::metadata::VpiUdpRow>(entry, symbols);
      }
      if (auto initial = sim::get<sim::metadata::VpiUdpInitial>(source))
        makeUdpAnchor(initial, VPIKind::Initial, handle, ordinal);
    }
    for (Operation *source : anchorSources) {
      if (anchorKinds.lookup(source) != VPIKind::Udp)
        continue;
      auto reference = sim::get<sim::metadata::VpiUdpDefinition>(source);
      auto found = reference ? udpDefinitions.find(SymbolTable::lookupSymbolIn(
                                   module, reference))
                             : udpDefinitions.end();
      if (found == udpDefinitions.end()) {
        source->emitOpError("UDP instance has no retained source definition");
        invalid = true;
        continue;
      }
      auto anchor = anchorDeclarations.lookup(source);
      sim::SimVPIDefinitionBindingOp::create(builder, anchor.getLoc(),
                                             FlatSymbolRefAttr::get(anchor),
                                             found->second.inventory);
      addUdpDefinitionEdge(anchor, found->second.handle);
    }
  }
}

void DesignDescriptorMaterializer::resolveSemanticReferences() {
  for (Operation *source : anchorSources) {
    auto eventArray = namedEventArrayRanges.find(source);
    if (eventArray == namedEventArrayRanges.end())
      continue;
    ArrayRef<int64_t> ranges = eventArray->second;
    SmallVector<uint64_t> extents;
    uint64_t elementCount = 1;
    for (size_t dimension = 0; dimension != ranges.size(); dimension += 2) {
      uint64_t distance = ranges[dimension] >= ranges[dimension + 1]
                              ? static_cast<uint64_t>(ranges[dimension]) -
                                    static_cast<uint64_t>(ranges[dimension + 1])
                              : static_cast<uint64_t>(ranges[dimension + 1]) -
                                    static_cast<uint64_t>(ranges[dimension]);
      if (distance == UINT64_MAX || distance + 1 > UINT32_MAX ||
          elementCount > UINT32_MAX / (distance + 1)) {
        emitError(getSemanticLocation(source))
            << "named-event array shape exceeds VPI relation encoding";
        invalid = true;
        elementCount = 0;
        break;
      }
      extents.push_back(distance + 1);
      elementCount *= distance + 1;
    }
    for (uint64_t ordinal = 0; ordinal != elementCount; ++ordinal) {
      uint64_t remainder = ordinal;
      SmallVector<int64_t> indices(extents.size());
      for (size_t dimension = extents.size(); dimension != 0;) {
        --dimension;
        uint64_t coordinate = remainder % extents[dimension];
        remainder /= extents[dimension];
        int64_t left = ranges[dimension * 2];
        indices[dimension] = left >= ranges[dimension * 2 + 1]
                                 ? left - static_cast<int64_t>(coordinate)
                                 : left + static_cast<int64_t>(coordinate);
      }
      std::string hierarchy = getHierarchyName(source).str();
      for (int64_t index : indices)
        hierarchy += "[" + std::to_string(index) + "]";
      std::string symbolName =
          "__talos_vpi_anchor_" + std::to_string(nextSyntheticInventoryId);
      sim::SimVPIObjectAnchorOp member = sim::SimVPIObjectAnchorOp::create(
          builder, getSemanticLocation(source), symbolName,
          nextSyntheticInventoryId++,
          static_cast<uint32_t>(VPIKind::NamedEvent), scopes.lookup(source),
          anchorSymbols.lookup(source), ordinal,
          builder.getStringAttr(hierarchy),
          builder.getStringAttr(getDebugName(source)), UnitAttr{},
          sim::VPIObjectBackingAttr{}, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
          DenseI64ArrayAttr{}, builder.getDenseI64ArrayAttr(indices),
          IntegerAttr{}, sim::VPITypeSemanticsAttr{}, sim::FrozenConstantAttr{},
          UnitAttr{}, FlatSymbolRefAttr{}, UnitAttr{}, StringAttr{},
          UnitAttr{});
      if (sim::VPIPropertySetAttr properties =
              identityProperties(source, VPIKind::NamedEvent))
        member->setAttr("vpi_properties", properties);
    }
  }
  semanticRoot->walk<WalkOrder::PreOrder>([&](Operation *op) {
    if (isCompileTimeOnlyInstanceMember(op))
      return;
    auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op);
    // A non-ANSI formal port and its separate type declaration are one formal
    // (IEEE 1800-2023 13.3); the sibling SVFormalArgumentSymbolOp governs
    // whether static storage is created via isStaticFormal.
    if (variable && getMergedFormalVariable(variable))
      return;
    auto classProperty = dyn_cast<semantic::SVClassPropertySymbolOp>(op);
    bool staticVariable =
        variable &&
        (variable.getLifetime() == semantic::SVVariableLifetime::Static ||
         isStaticReturnVariable(variable));
    bool staticClassProperty =
        classProperty &&
        classProperty.getLifetime() == semantic::SVVariableLifetime::Static;
    if (isNestedInCodeUnit(op) && !staticVariable && !isStaticFormal(op))
      return;
    bool storage = (isa<semantic::SVVariableSymbolOp>(op) &&
                    !isAutomaticLocalSymbol(op)) ||
                   isStaticFormal(op) || staticClassProperty;
    if (storage || isa<semantic::SVNetSymbolOp>(op) ||
        sim::has<sim::metadata::SequenceEndpointEvent>(op) ||
        (isa<semantic::SVClockingBlockSymbolOp>(op) &&
         (op->hasAttr(clockingEventMonitorRequiredAttrName) ||
          op->hasAttr(clockingEventListAttrName))))
      designObjects.push_back(op);
  });

  // Source typedef symbols live in the semantic hierarchy, which is erased
  // at finalization. Every explicit declaration is independently traversable
  // through vpiTypedef, including declarations unused by executable storage.
  // Give all of them flat simulation symbols and remap every alias chain before
  // embedding it in immutable VPI type inventory.
  module.walk([&](semantic::SVNetTypeOp nettype) {
    if (nettype.getIsBuiltin())
      return;
    auto index = [&](SymbolRefAttr reference) {
      auto [found, inserted] =
          nettypesByReference.try_emplace(reference, nettype);
      if (!inserted && found->second != nettype) {
        emitError(getSemanticLocation(nettype))
            << "VPI nettype identity collides with another declaration "
            << reference;
        invalid = true;
      }
    };
    index(getSemanticSymbolReference(nettype, true));
    index(getSemanticSymbolReference(nettype));
    sourceNettypes.push_back(nettype);
  });
  for (auto [index, nettype] : llvm::enumerate(sourceNettypes)) {
    std::string name = "__talos_vpi_nettype_" + std::to_string(index);
    nettypeSymbols[nettype] =
        FlatSymbolRefAttr::get(builder.getContext(), name);
  }
  for (Operation *source : anchorSources) {
    anchorsBySemanticReference.try_emplace(
        getSemanticSymbolReference(source, true), source);
    anchorsBySemanticReference.try_emplace(getSemanticSymbolReference(source),
                                           source);
  }
  module.walk([&](semantic::SVTypeAliasTypeOp alias) {
    auto indexAlias = [&](SymbolRefAttr reference) {
      auto [found, inserted] =
          aliasesBySymbolReference.try_emplace(reference, alias);
      if (!inserted && found->second != alias) {
        emitError(getSemanticLocation(alias))
            << "VPI typedef identity collides with another semantic alias "
            << reference;
        invalid = true;
      }
    };
    // Native frontend IR uses the collapsed identity. Also retain the raw
    // exact path for authored MLIR and legacy producers that model wrappers as
    // identity-bearing symbols.
    indexAlias(getSemanticSymbolReference(alias, true));
    indexAlias(getSemanticSymbolReference(alias));
    if (!isCompileTimeOnlyInstanceMember(alias))
      typeAliases.push_back(alias);
  });
  auto collectAliases = [&](Operation *owner, ArrayAttr layers) {
    if (!layers)
      return;
    for (Attribute rawLayer : layers) {
      auto layer = dyn_cast<DictionaryAttr>(rawLayer);
      auto sourceAliases =
          layer ? layer.getAs<ArrayAttr>("aliases") : ArrayAttr{};
      if (!sourceAliases) {
        emitError(getSemanticLocation(owner))
            << "malformed VPI typedef-layer inventory";
        invalid = true;
        continue;
      }
      for (Attribute rawAlias : sourceAliases) {
        auto reference = dyn_cast<SymbolRefAttr>(rawAlias);
        auto alias = reference ? resolveAlias(owner, reference)
                               : semantic::SVTypeAliasTypeOp{};
        if (!alias) {
          emitError(getSemanticLocation(owner))
              << "VPI typedef inventory references an unknown alias "
              << rawAlias;
          invalid = true;
          continue;
        }
      }
    }
  };
  for (Operation *op : designObjects)
    collectAliases(op, op->getAttrOfType<ArrayAttr>(vpiTypedefLayersAttrName));
  for (semantic::SVPortConnectionOp connection : portAliases.connections)
    collectAliases(connection, connection->getAttrOfType<ArrayAttr>(
                                   vpiTypedefLayersAttrName));
  for (const auto &entry : portAliases.refViews)
    collectAliases(semanticRoot, entry.second.typedefLayers);
  for (const auto &entry : portAliases.interfaceViews)
    collectAliases(semanticRoot, entry.second.typedefLayers);

  // `module.walk` is source order for the semantic inventory.  Do not rebuild
  // this list from the DenseSet: hand-authored IR may reuse source node IDs,
  // and declaration order is part of VPI traversal semantics.
  for (auto [index, alias] : llvm::enumerate(typeAliases)) {
    std::string name = "__talos_vpi_typespec_" + std::to_string(index);
    aliasSymbols[alias] = FlatSymbolRefAttr::get(builder.getContext(), name);
  }
  // The body that types a virtual interface is no instance and owns no typedef
  // (IEEE 1800-2023 25.9). The members it types name the typedef of an
  // instance of that interface, if the design has one.
  indexInterfaceTypedefs();
  for (const auto &[symbol, alias] : aliasesBySymbolReference)
    if (Operation *typedefInInstance = typedefInInstanceFor(alias))
      aliasSymbols[alias] = aliasSymbols.lookup(typedefInInstance);
}

LogicalResult DesignDescriptorMaterializer::completeAnchorTypes() {
  for (Operation *source : anchorSources) {
    if (!isa<semantic::SVModportPortSymbolOp>(source))
      continue;
    // The semantic type still carries authored integral flavors under
    // two-state projection. Normalized storage types have erased them.
    auto type = source->getAttrOfType<TypeAttr>("semantic_type");
    if (!type)
      return source->emitError("modport IO declaration has no source type"),
             failure();
    auto semantic = makeVPITypeSemantics(
        type.getValue(), getSemanticLocation(source), typedefLayersFor(source),
        source);
    if (failed(semantic))
      return failure();
    anchorDeclarations.lookup(source).setVpiTypeAttr(*semantic);
  }

  // Preserve canonical types and typedef aliases on assertion declarations.
  auto recordAssertionDeclarationTypes = [&](Operation *declaration) {
    for (Operation *child : getChildren(declaration)) {
      if (!isa<semantic::SVAssertionPortSymbolOp>(child) &&
          !(isa<semantic::SVLocalAssertionVarSymbolOp>(child) &&
            child->hasAttrOfType<UnitAttr>("assertion_local_declaration")))
        continue;
      auto type = child->getAttrOfType<TypeAttr>("semantic_type");
      if (!type || isa<semantic::UntypedType>(type.getValue()))
        continue;
      auto converted =
          makeVPITypeSemantics(type.getValue(), getSemanticLocation(child),
                               typedefLayersFor(child), child);
      if (failed(converted)) {
        invalid = true;
        continue;
      }
      assertions.assertionDeclarationTypes[child] = *converted;
    }
  };
  for (const auto &declaration : assertions.propertyDeclarations)
    recordAssertionDeclarationTypes(declaration.first);
  for (const auto &declaration : assertions.sequenceDeclarations)
    recordAssertionDeclarationTypes(declaration.first);
  for (const auto &declaration : assertions.letDeclarations)
    recordAssertionDeclarationTypes(declaration.first);

  // Parameter payloads are prepared before typedef symbols are inventoried.
  // Complete their declared type now so vpiTypespec preserves alias identity.
  for (size_t index : parameterIndices) {
    Operation *source = anchorSources[index];
    if (!source->hasAttr(vpiTypedefLayersAttrName))
      continue;
    auto semanticType = source->getAttrOfType<TypeAttr>("semantic_type");
    auto converted = makeVPITypeSemantics(semanticType.getValue(),
                                          getSemanticLocation(source),
                                          typedefLayersFor(source), source);
    if (failed(converted)) {
      invalid = true;
      continue;
    }
    anchorDeclarations.lookup(source).setVpiTypeAttr(*converted);
  }
  return success();
}

LogicalResult DesignDescriptorMaterializer::specializeDefinitionInstances() {
  for (semantic::SVPortConnectionOp connection : portAliases.connections)
    connectionsByFormalSymbol.try_emplace(connection.getFormalSymbolAttr(),
                                          connection);

  // Type identities can only be frozen after source typedef references have
  // been remapped to persistent simulation symbols. Keep template discovery
  // above independent of that ordering, then hash-cons the complete effective
  // type vector here into one specialization shared by equivalent instances.
  for (DefinitionInstancePlan &instance : definitionInstancePlans) {
    SmallVector<sim::VPITypeSemanticsAttr> effectiveTypes;
    SmallVector<sim::FrozenConstantAttr> effectiveValues;
    SmallVector<Operation *> memberSources;
    effectiveTypes.reserve(definitionMemberPlans[instance.definition.getValue()]
                               .signatures.size());
    memberSources.reserve(definitionMemberPlans[instance.definition.getValue()]
                              .signatures.size());
    for (Operation *member : instance.members) {
      sim::VPITypeSemanticsAttr effectiveType;
      if (auto semanticType =
              member->getAttrOfType<TypeAttr>("semantic_type")) {
        FailureOr<sim::VPITypeSemanticsAttr> converted = makeVPITypeSemantics(
            semanticType.getValue(), getSemanticLocation(member),
            typedefLayersFor(member), member);
        if (failed(converted)) {
          invalid = true;
          break;
        }
        effectiveType = *converted;
      } else if (isa<semantic::SVInterfacePortSymbolOp>(member)) {
        auto connection =
            connectionsByFormalSymbol.find(getSemanticSymbolReference(member));
        if (connection == connectionsByFormalSymbol.end())
          connection = connectionsByFormalSymbol.find(
              getSemanticSymbolReference(member, true));
        if (connection != connectionsByFormalSymbol.end()) {
          FailureOr<sim::VPITypeSemanticsAttr> converted = makeVPITypeSemantics(
              connection->second.getFormalType(), getSemanticLocation(member),
              typedefLayersFor(connection->second), connection->second);
          if (failed(converted)) {
            invalid = true;
            break;
          }
          effectiveType = *converted;
        }
      }
      if (!effectiveType) {
        emitError(getSemanticLocation(member))
            << "VPI definition member is missing semantic type metadata";
        invalid = true;
        break;
      }
      sim::FrozenConstantAttr value;
      if (isa<semantic::SVParameterSymbolOp>(member)) {
        auto frozen = freezeSemanticConstant(member);
        if (failed(frozen)) {
          invalid = true;
          break;
        }
        value = *frozen;
      }
      effectiveTypes.push_back(effectiveType);
      effectiveValues.push_back(value);
      memberSources.push_back(member);
    }
    if (invalid)
      continue;

    DefinitionMemberPlan &plan =
        definitionMemberPlans[instance.definition.getValue()];
    SmallVector<Attribute> keyElements;
    keyElements.reserve(effectiveTypes.size() * 2);
    for (auto [type, value] :
         llvm::zip_equal(effectiveTypes, effectiveValues)) {
      keyElements.push_back(type);
      keyElements.push_back(value ? Attribute(value)
                                  : Attribute(builder.getUnitAttr()));
    }
    ArrayAttr key = builder.getArrayAttr(keyElements);
    FlatSymbolRefAttr specialization = plan.specializations.lookup(key);
    if (!specialization) {
      std::string symbol = (Twine("__talos_vpi_definition_specialization_") +
                            Twine(nextDefinitionSpecializationId++))
                               .str();
      auto declaration = sim::SimVPIDefinitionSpecializationDeclOp::create(
          builder, getSemanticLocation(instance.body),
          builder.getStringAttr(symbol), instance.definition);
      specialization = FlatSymbolRefAttr::get(declaration);
      plan.specializations.try_emplace(key, specialization);
      for (auto [member, type, value, source] :
           llvm::zip_equal(plan.memberSymbols, effectiveTypes, effectiveValues,
                           memberSources)) {
        auto binding = sim::SimVPIDefinitionMemberSpecializationOp::create(
            builder, getSemanticLocation(instance.body), specialization, member,
            type, value);
        if (auto identity = source->getAttrOfType<IntegerAttr>(
                vpiSourceTypeIdentityAttrName))
          sim::set<sim::metadata::VpiSourceTypeIdentity>(binding, identity);
      }
    }
    instance.scope.setVpiSpecializationAttr(specialization);
    for (auto [source, member] :
         llvm::zip_equal(instance.members, plan.memberSymbols))
      if (isa<semantic::SVParameterSymbolOp, semantic::SVTypeParameterSymbolOp>(
              source))
        sim::set<sim::metadata::VpiDefinitionMember>(
            source,
            sim::VPIObjectRefAttr::get(builder.getContext(),
                                       sim::VPIObjectRefKind::DefinitionMember,
                                       instance.scope.getIdAttr(), member));
  }
  if (invalid)
    return failure();
  return success();
}

LogicalResult DesignDescriptorMaterializer::materializeDefinitionDefaults() {
  // Preserve each definition's original defaults once. All effective
  // instances were compared above; no selected specialization supplies syntax.
  DenseSet<Attribute> defaultsMaterialized;
  uint64_t nextSharedExpressionId = 0;
  for (auto expression : design.getOps<sim::SimVPIExpressionDeclOp>())
    nextSharedExpressionId =
        std::max(nextSharedExpressionId, uint64_t(expression.getId()) + 1);
  SymbolTableCollection defaultSymbols;
  auto materializeOriginalValue =
      [&](Operation *original, sim::SimVPIDefinitionMemberDeclOp member,
          ArrayRef<Operation *> sourceMembers,
          ArrayRef<FlatSymbolRefAttr> memberSymbols, size_t leafLimit,
          reflection::VPIRelationKind rootSelector) -> LogicalResult {
    struct DefaultNode {
      Operation *source;
      uint32_t parent;
      uint32_t ordinal;
      uint32_t code = 0;
      FlatSymbolRefAttr reference{};
      sim::VPITypeSemanticsAttr semantic{};
      sim::FrozenConstantAttr frozen{};
    };
    SmallVector<DefaultNode> nodes;
    SmallVector<DefaultNode> pending{{original, UINT32_MAX, 0}};
    bool supported = true;
    while (!pending.empty()) {
      DefaultNode node = pending.pop_back_val();
      auto children = getChildren(node.source);
      if (auto reference =
              dyn_cast<semantic::SVSourceParameterReferenceOp>(node.source)) {
        Operation *target = defaultSymbols.lookupNearestSymbolFrom(
            reference, reference.getParameterAttr());
        auto found = llvm::find(sourceMembers, target);
        if (found == sourceMembers.end() ||
            !isa_and_nonnull<semantic::SVParameterSymbolOp>(target) ||
            size_t(found - sourceMembers.begin()) >= leafLimit ||
            !children.empty()) {
          supported = false;
          break;
        }
        node.reference = memberSymbols[found - sourceMembers.begin()];
      } else if (isa<semantic::SVIntegerLiteralOp, semantic::SVRealLiteralOp>(
                     node.source)) {
        auto semantic = makeVPITypeSemantics(
            node.source->getAttrOfType<TypeAttr>("semantic_type").getValue(),
            getSemanticLocation(node.source), {}, node.source);
        auto frozen = freezeSemanticConstant(node.source);
        if (failed(semantic) || failed(frozen))
          return failure();
        node.semantic = *semantic;
        node.frozen = *frozen;
      } else {
        const reflection::VPISourceOperatorDescriptor *operation = nullptr;
        if (auto unary =
                dyn_cast<semantic::SVSourceUnaryExpressionOp>(node.source)) {
          auto name =
              semantic::stringifySVUnaryOperator(unary.getOperatorKind());
          operation = reflection::findVPISourceOperator(
              std::string_view(name.data(), name.size()), 1);
        } else if (auto binary = dyn_cast<semantic::SVSourceBinaryExpressionOp>(
                       node.source)) {
          auto name =
              semantic::stringifySVBinaryOperator(binary.getOperatorKind());
          operation = reflection::findVPISourceOperator(
              std::string_view(name.data(), name.size()), 2);
        } else if (isa<semantic::SVSourceConditionalExpressionOp>(node.source))
          operation = reflection::findVPISourceOperator("conditional", 3);
        if (!operation || children.size() != operation->arity) {
          supported = false;
          break;
        }
        node.code = operation->value;
      }
      if (nodes.size() >= UINT32_MAX)
        return node.source->emitError("original default tree is too large"),
               failure();
      uint32_t parent = nodes.size();
      nodes.push_back(node);
      for (size_t ordinal = children.size(); ordinal != 0;)
        pending.push_back({children[--ordinal], parent, uint32_t(ordinal)});
    }
    if (!supported)
      return success();
    SmallVector<uint64_t> ids(nodes.size(), 0);
    for (auto [index, node] : llvm::enumerate(nodes)) {
      if (node.reference)
        continue;
      for (;;) {
        if (nextSharedExpressionId > uint64_t(INT64_MAX))
          return node.source->emitError(
                     "original default expression IDs exhausted"),
                 failure();
        ids[index] = nextSharedExpressionId++;
        auto candidate = FlatSymbolRefAttr::get(builder.getContext(),
                                                "__talos_vpi_shared_default_" +
                                                    std::to_string(ids[index]));
        if (!defaultSymbols.lookupSymbolIn(design, candidate)) {
          nodes[index].reference = candidate;
          break;
        }
      }
    }
    if (member.getVpiKind() == uint32_t(VPIKind::ParamAssign)) {
      member.removeUnavailableRhsAttr();
      member.setHasOriginalRhsAttr(builder.getUnitAttr());
    } else {
      member.removeUnavailableDefaultAttr();
      member.setHasOriginalDefaultAttr(builder.getUnitAttr());
    }
    for (auto [index, node] : llvm::enumerate(nodes)) {
      auto owner = node.parent == UINT32_MAX ? FlatSymbolRefAttr::get(member)
                                             : nodes[node.parent].reference;
      uint32_t selector = uint32_t(
          node.parent == UINT32_MAX ? rootSelector
                                    : reflection::VPIRelationKind::OperandRel);
      auto mode = node.parent == UINT32_MAX ? sim::VPIRelationMode::Handle
                                            : sim::VPIRelationMode::Iterate;
      auto ownerRef = sim::VPIObjectRefAttr::get(builder.getContext(), owner);
      bool leaf = isa<semantic::SVSourceParameterReferenceOp>(node.source);
      if (!leaf) {
        auto expression = sim::SimVPIExpressionDeclOp::create(
            builder, getSemanticLocation(node.source),
            node.reference.getValue(), ids[index],
            uint32_t(node.frozen ? VPIKind::Constant : VPIKind::Operation),
            IntegerAttr{}, ownerRef, selector, mode, node.ordinal,
            node.frozen ? TypeAttr::get(node.frozen.getType()) : TypeAttr{},
            node.semantic, node.frozen,
            node.code ? builder.getI32IntegerAttr(node.code) : IntegerAttr{},
            IntegerAttr{}, !node.frozen, member.getDefinitionAttr(),
            IntegerAttr{}, sim::VPIObjectRefAttr{});
        if (auto spelling =
                node.source->getAttrOfType<StringAttr>("real_literal_spelling"))
          expression->setAttr("real_literal_spelling", spelling);
      }
      auto relation = sim::SimVPIRelationDeclOp::create(
          builder, getSemanticLocation(node.source), ownerRef, selector, mode,
          node.ordinal,
          sim::VPIObjectRefAttr::get(builder.getContext(), node.reference));
      if (leaf && node.parent != UINT32_MAX) {
        auto target =
            defaultSymbols.lookupSymbolIn<sim::SimVPIDefinitionMemberDeclOp>(
                design, node.reference);
        sim::set<sim::metadata::VpiExpressionIdentifier>(
            relation, target.getMemberNameAttr());
      }
    }
    return success();
  };
  for (auto instance : definitionInstancePlans) {
    if (!defaultsMaterialized.insert(instance.definition).second)
      continue;
    auto &definitionPlan =
        definitionMemberPlans[instance.definition.getValue()];
    for (auto [memberOrdinal, source] : llvm::enumerate(instance.members)) {
      if (isa<semantic::SVTypeParameterSymbolOp>(source)) {
        auto member =
            defaultSymbols.lookupSymbolIn<sim::SimVPIDefinitionMemberDeclOp>(
                design, definitionPlan.memberSymbols[memberOrdinal]);
        bool retained = false;
        for (Operation *child : getChildren(source)) {
          if (auto reference =
                  dyn_cast<semantic::SVSourceTypeReferenceDefaultOp>(child)) {
            Operation *target = defaultSymbols.lookupNearestSymbolFrom(
                reference, reference.getParameterAttr());
            auto found = llvm::find(instance.members, target);
            if (found == instance.members.end() ||
                !isa_and_nonnull<semantic::SVTypeParameterSymbolOp>(target) ||
                size_t(found - instance.members.begin()) >= memberOrdinal)
              continue;
            auto leaf =
                definitionPlan.memberSymbols[found - instance.members.begin()];
            sim::SimVPIRelationDeclOp::create(
                builder, getSemanticLocation(reference),
                sim::VPIObjectRefAttr::get(builder.getContext(),
                                           FlatSymbolRefAttr::get(member)),
                uint32_t(reflection::VPIRelationKind::ExprRel),
                sim::VPIRelationMode::Handle, 0,
                sim::VPIObjectRefAttr::get(builder.getContext(), leaf));
            retained = true;
          } else if (auto concrete =
                         dyn_cast<semantic::SVSourceTypeDefaultOp>(child)) {
            auto semantic = makeVPITypeSemantics(
                concrete.getSemanticType(), getSemanticLocation(concrete),
                typedefLayersFor(concrete), concrete);
            if (failed(semantic))
              return failure();
            if (!sim::isVPIOriginalBuiltinTypeDefault(*semantic))
              continue;
            sim::SimVPIDefinitionTypeDefaultOp::create(
                builder, getSemanticLocation(concrete),
                FlatSymbolRefAttr::get(member), *semantic);
            retained = true;
          }
        }
        if (retained) {
          member.removeUnavailableDefaultAttr();
          member.setHasOriginalDefaultAttr(builder.getUnitAttr());
        }
        continue;
      }
      if (!isa<semantic::SVParameterSymbolOp>(source))
        continue;
      Operation *defaultSource = nullptr;
      for (Operation *child : getChildren(source))
        if (isa<semantic::SVSourceValueDefaultOp>(child))
          defaultSource = child;
      if (!defaultSource)
        continue;
      auto original = getChildren(defaultSource);
      if (original.size() != 1)
        continue;
      auto member =
          defaultSymbols.lookupSymbolIn<sim::SimVPIDefinitionMemberDeclOp>(
              design, definitionPlan.memberSymbols[memberOrdinal]);
      if (failed(materializeOriginalValue(
              original.front(), member, instance.members,
              definitionPlan.memberSymbols, memberOrdinal,
              reflection::VPIRelationKind::ExprRel)))
        return failure();
    }
  }

  // Explicit actuals belong to the instantiating definition. Share their
  // syntax once and retain only an exact contextual child endpoint per parent.
  struct AssignmentPlan {
    SmallVector<ArrayAttr> signatures;
    SmallVector<FlatSymbolRefAttr> members;
  };
  DenseMap<Attribute, AssignmentPlan> assignmentPlans;
  for (auto instance : definitionInstancePlans) {
    uint32_t parentKind = sim::vpiKindForScope(instance.scope);
    if (parentKind != uint32_t(VPIKind::Module) &&
        parentKind != uint32_t(VPIKind::Interface))
      continue;
    auto &declarations = definitionMemberPlans[instance.definition.getValue()];
    SmallVector<semantic::SVSourceParameterActualOp> actuals;
    SmallVector<sim::VPIObjectRefAttr> targets;
    SmallVector<ArrayAttr> signatures;
    for (auto actual : instance.body.getBody()
                           .front()
                           .getOps<semantic::SVSourceParameterActualOp>()) {
      Operation *target =
          defaultSymbols.lookupSymbolIn(module, actual.getParameterAttr());
      auto endpoint = target
                          ? sim::get<sim::metadata::VpiDefinitionMember>(target)
                          : sim::VPIObjectRefAttr{};
      if (!endpoint)
        continue; // An unsupported target declaration has no fabricated Lhs.
      Operation *childBody = target->getParentOp();
      Operation *childInstance = childBody->getParentOp();
      if (!isa<semantic::SVInstanceBodySymbolOp>(childBody) ||
          !isa<semantic::SVInstanceSymbolOp>(childInstance) ||
          childInstance->getParentOp() != instance.body)
        return actual.emitOpError(
            "requires an exact direct child instance target");
      uint64_t childOrdinal = 0, parameterOrdinal = 0;
      for (Operation *sibling : getChildren(instance.body)) {
        if (sibling == childInstance)
          break;
        childOrdinal += isa<semantic::SVInstanceSymbolOp>(sibling);
      }
      for (Operation *sibling : getChildren(childBody)) {
        if (sibling == target)
          break;
        parameterOrdinal += isa<semantic::SVParameterSymbolOp,
                                semantic::SVTypeParameterSymbolOp>(sibling);
      }
      auto original = originalDefaultKey(actual);
      if (failed(original))
        return failure();
      signatures.push_back(builder.getArrayAttr(
          {builder.getI64IntegerAttr(actual.getOrdinal()),
           builder.getI64IntegerAttr(childOrdinal),
           builder.getI64IntegerAttr(parameterOrdinal),
           builder.getBoolAttr(bool(actual.getIsNamed())),
           builder.getBoolAttr(bool(actual.getUseDefault())),
           builder.getBoolAttr(isa<semantic::SVTypeParameterSymbolOp>(target)),
           actual.getUnavailableRhsAttr()
               ? Attribute(actual.getUnavailableRhsAttr())
               : Attribute(builder.getUnitAttr()),
           *original}));
      actuals.push_back(actual);
      targets.push_back(endpoint);
    }
    auto [entry, first] = assignmentPlans.try_emplace(instance.definition);
    auto &plan = entry->second;
    if (!first && plan.signatures != signatures)
      return instance.body.emitOpError("instances of one definition disagree "
                                       "on original parameter assignments");
    if (first) {
      plan.signatures = signatures;
      for (auto [index, actual] : llvm::enumerate(actuals)) {
        if (declarations.memberSymbols.size() + index > uint64_t(INT32_MAX))
          return actual.emitOpError(
              "parameter assignment member ordinal is not encodable");
        auto name = "__talos_vpi_definition_member_" +
                    std::to_string(nextDefinitionMemberId++);
        auto member = sim::SimVPIDefinitionMemberDeclOp::create(
            builder, getSemanticLocation(actual), builder.getStringAttr(name),
            instance.definition,
            builder.getI32IntegerAttr(uint32_t(VPIKind::ParamAssign)),
            builder.getI32IntegerAttr(declarations.memberSymbols.size() +
                                      index),
            builder.getStringAttr(""), sim::VPIIODirectionAttr{}, UnitAttr{},
            UnitAttr{}, UnitAttr{}, UnitAttr{},
            actual.getIsNamed() ? builder.getUnitAttr() : UnitAttr{},
            cast<BoolAttr>(signatures[index][5]).getValue()
                ? builder.getUnitAttr()
                : UnitAttr{},
            actual.getUseDefault() ? builder.getUnitAttr() : UnitAttr{},
            builder.getUnitAttr(), UnitAttr{});
        plan.members.push_back(FlatSymbolRefAttr::get(member));
        auto children = getChildren(actual);
        if (children.size() != 1 || actual.getUseDefault() ||
            actual.getUnavailableRhsAttr())
          continue;
        Operation *original = children.front();
        if (auto type = dyn_cast<semantic::SVSourceTypeDefaultOp>(original)) {
          auto semantic = makeVPITypeSemantics(type.getSemanticType(),
                                               getSemanticLocation(type),
                                               typedefLayersFor(type), type);
          if (failed(semantic))
            return failure();
          if (!sim::isVPIOriginalBuiltinTypeDefault(*semantic))
            continue;
          sim::SimVPIDefinitionTypeDefaultOp::create(
              builder, getSemanticLocation(type),
              FlatSymbolRefAttr::get(member), *semantic);
          member.removeUnavailableRhsAttr();
          member.setHasOriginalRhsAttr(builder.getUnitAttr());
        } else if (auto reference =
                       dyn_cast<semantic::SVSourceTypeReferenceDefaultOp>(
                           original)) {
          auto target = defaultSymbols.lookupNearestSymbolFrom(
              reference, reference.getParameterAttr());
          auto found = llvm::find(instance.members, target);
          if (found == instance.members.end() ||
              !isa_and_nonnull<semantic::SVTypeParameterSymbolOp>(target))
            continue;
          sim::SimVPIRelationDeclOp::create(
              builder, getSemanticLocation(reference),
              sim::VPIObjectRefAttr::get(builder.getContext(),
                                         FlatSymbolRefAttr::get(member)),
              uint32_t(reflection::VPIRelationKind::RhsRel),
              sim::VPIRelationMode::Handle, 0,
              sim::VPIObjectRefAttr::get(
                  builder.getContext(),
                  declarations
                      .memberSymbols[found - instance.members.begin()]));
          member.removeUnavailableRhsAttr();
          member.setHasOriginalRhsAttr(builder.getUnitAttr());
        } else if (failed(materializeOriginalValue(
                       original, member, instance.members,
                       declarations.memberSymbols, instance.members.size(),
                       reflection::VPIRelationKind::RhsRel)))
          return failure();
      }
    }
    for (auto [member, target] : llvm::zip_equal(plan.members, targets))
      sim::SimVPIDefinitionMemberInstanceBindingOp::create(
          builder, getSemanticLocation(instance.body),
          instance.scope.getIdAttr(), member, target);
  }
  return success();
}

} // namespace talos::simlowering
