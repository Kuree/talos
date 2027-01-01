//===- PrepareTopologyRelations.cpp - Descriptor relations ----------------===//
//
// The last phases of DesignDescriptorMaterializer: cast types and interface
// prototype providers; clock, clocking, modport, defparam, port and variable
// initializer relations and scope imports; instance member bindings; statement
// and primitive terminal relations; procedural declaration typespecs.
//
//===----------------------------------------------------------------------===//

#include "DesignDescriptorMaterializer.h"

#include "PrepareExpressions.h"
#include "PrepareTopology.h"
#include "talos/Dialect/ForeachLoopMetadata.h"

#include "Detail.h"
#include "talos/Analysis/OperationAttributes.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {

void DesignDescriptorMaterializer::connectClockingBlock(
    sim::SimVPIObjectAnchorOp owner, sim::SimVPIObjectAnchorOp clock,
    reflection::VPIRelationKind selector) {
  if (!clock || clock.getVpiKind() != uint32_t(VPIKind::ClockingBlock) ||
      !reflection::findVPITraversal(owner.getVpiKind(), uint32_t(selector),
                                    reflection::VPITraversalMode::Handle))
    return;
  sim::SimVPIRelationDeclOp::create(
      builder, clock.getLoc(),
      sim::VPIObjectRefAttr::get(builder.getContext(),
                                 FlatSymbolRefAttr::get(owner)),
      uint32_t(selector), sim::VPIRelationMode::Handle, 0,
      sim::VPIObjectRefAttr::get(builder.getContext(),
                                 FlatSymbolRefAttr::get(clock)));
}

LogicalResult DesignDescriptorMaterializer::recordCastTypesAndProviders() {
  // Cast Typespecs use the same exact alias remapping as declarations. Freeze
  // these before connection expressions are materialized; procedural uses
  // consume the same metadata later, after local inventory is assigned.
  llvm::DenseSet<Attribute> castAliases = pendingTypespecSymbols;
  for (auto declaration : design.getOps<sim::SimVPITypespecDeclOp>())
    castAliases.insert(FlatSymbolRefAttr::get(declaration.getSymNameAttr()));
  semanticRoot->walk([&](semantic::SVConversionExpressionOp conversion) {
    auto implicit = conversion->getAttrOfType<BoolAttr>("is_implicit");
    auto sourceType = conversion->getAttrOfType<TypeAttr>("semantic_type");
    if (!implicit || implicit.getValue() || !sourceType ||
        !conversion->hasAttr(vpiTypedefLayersAttrName))
      return;
    Type scalar = sourceType.getValue();
    for (;;) {
      if (auto array = dyn_cast<semantic::RangedPackedArrayType>(scalar))
        scalar = array.getElementType();
      else if (auto array = dyn_cast<semantic::PackedArrayType>(scalar))
        scalar = array.getElementType();
      else
        break;
    }
    if (!isa<semantic::IntegralType, semantic::LogicType>(scalar))
      return;
    auto converted = makeVPITypeSemantics(
        sourceType.getValue(), getSemanticLocation(conversion),
        typedefLayersFor(conversion), conversion);
    if (failed(converted)) {
      invalid = true;
      return;
    }
    bool complete = true;
    AttrTypeWalker aliases;
    aliases.addWalk([&](sim::VPITypeSemanticsAttr current) {
      if (auto names = current.getTypedefAliases())
        for (Attribute name : names)
          complete &= castAliases.contains(name);
    });
    aliases.walk(*converted);
    if (complete)
      sim::set<sim::metadata::VpiDeclaredType>(conversion, *converted);
  });
  expressions.emplace(design, descriptors, builder);
  if (preserveVPIMethodBindings) {
    // Slang supplies exact provider symbols after elaborating all modport
    // exports. A synthetic dispatch stub is never a provider (IEEE 1800-2023 37.8).
    llvm::DenseMap<StringAttr, Operation *> providerSymbols;
    llvm::DenseMap<Operation *, SmallVector<sim::SimVPIObjectAnchorOp>>
        prototypesByProvider;
    for (Operation *source : anchorSources)
      if (auto routine = dyn_cast<semantic::SVSubroutineSymbolOp>(source))
        providerSymbols.try_emplace(routine.getSymNameAttr(), source);
    for (Operation *source : anchorSources) {
      auto owner = anchorDeclarations.lookup(source);
      if (owner.getVpiKind() != uint32_t(VPIKind::InterfaceTfDecl))
        continue;
      auto prototype = cast<semantic::SVMethodPrototypeSymbolOp>(source);
      for (Attribute attribute : prototype.getExternImplementationSymbols()) {
        auto reference = cast<SymbolRefAttr>(attribute);
        Operation *provider = providerSymbols.lookup(reference.getLeafReference());
        if (!provider) {
          prototype.emitOpError("VPI interface prototype has no exact implementation ")
              << reference;
          return failure();
        }
        prototypesByProvider[provider].push_back(owner);
      }
    }
    // The LRM leaves this order unspecified. Follow elaborated declaration
    // order, independent of Slang's linked-list order.
    llvm::DenseMap<Operation *, uint32_t> nextProvider;
    for (Operation *source : anchorSources) {
      auto found = prototypesByProvider.find(source);
      if (found == prototypesByProvider.end())
        continue;
      auto provider = anchorDeclarations.lookup(source);
      auto target = sim::VPIObjectRefAttr::get(
          builder.getContext(), FlatSymbolRefAttr::get(provider));
      for (auto prototype : found->second)
        sim::SimVPIRelationDeclOp::create(
            builder, prototype.getLoc(),
            sim::VPIObjectRefAttr::get(builder.getContext(),
                                       FlatSymbolRefAttr::get(prototype)),
            provider.getVpiKind(), sim::VPIRelationMode::Iterate,
            nextProvider[prototype]++, target);
    }
  }
  return success();
}

// Whole-declaration endpoints retain direct connectivity relations. Selected
// and computed source expressions use the shared occurrence graph below.
std::optional<DesignDescriptorMaterializer::DirectEndpoint>
DesignDescriptorMaterializer::directEndpointForPath(StringRef path) {
  auto found = descriptors.find(path);
  if (found == descriptors.end())
    return std::nullopt;
  const DescriptorInfo &descriptor = found->second;
  if ((descriptor.kind != DescriptorInfo::Kind::Storage &&
       descriptor.kind != DescriptorInfo::Kind::Net) ||
      descriptor.viewOffset != 0 || descriptor.packedViewOffset != 0 ||
      !descriptor.viewIndices.empty() || descriptor.type != descriptor.rootType)
    return std::nullopt;
  sim::VPIObjectRefAttr reference;
  uint64_t scopeId = descriptor.scopeId;
  Type endpointType = descriptor.type;
  uint32_t vpiKind = 0;
  if (descriptor.kind == DescriptorInfo::Kind::Net) {
    auto declared = declaredNets.find(path);
    if (declared == declaredNets.end())
      return std::nullopt;
    reference = declared->second.reference;
    scopeId = declared->second.scopeId;
    endpointType = declared->second.type;
    vpiKind = declared->second.vpiKind;
  } else {
    reference = sim::VPIObjectRefAttr::get(
        builder.getContext(), sim::VPIObjectRefKind::Storage,
        builder.getI64IntegerAttr(descriptor.id));
    vpiKind = sim::vpiKindForStorage(descriptor.vpiType);
  }
  return DirectEndpoint{reference, &descriptor, vpiKind, scopeId, endpointType};
}

std::optional<DesignDescriptorMaterializer::DirectEndpoint>
DesignDescriptorMaterializer::directEndpoint(Operation *expression) {
  FailureOr<StaticStorageView> view = getStaticStorageView(expression);
  if (failed(view) || !view->identity || view->offset != 0 ||
      view->packedOffset != 0 || !view->indices.empty() ||
      view->rootType != view->viewType)
    return std::nullopt;
  // A port of a modport that names a whole item of the interface is another
  // spelling of that item (IEEE 1800-2023 25.5.4).
  StringRef path = view->path;
  while (!portAliases.interfaceViews.contains(path)) {
    auto item = portAliases.interfaceAliases.find(path);
    if (item == portAliases.interfaceAliases.end())
      break;
    path = item->second;
  }
  return directEndpointForPath(path);
}

LogicalResult
DesignDescriptorMaterializer::emitClockingDefparamsAndPortConnections() {
  SymbolTableCollection clockingSymbols;
  for (auto [owner, clock] : defaultClocks)
    connectClockingBlock(owner,
                         anchorDeclarations.lookup(
                             clockingSymbols.lookupSymbolIn(module, clock)),
                         reflection::VPIRelationKind::DefaultClockingRel);
  for (auto [owner, clock] : globalClocks)
    connectClockingBlock(owner, clock,
                         reflection::VPIRelationKind::GlobalClockingRel);
  auto emitAnchorExpression = [&](Operation *source,
                                    sim::SimVPIObjectAnchorOp anchor,
                                    reflection::VPIRelationKind selector) {
    auto owner = sim::VPIObjectRefAttr::get(builder.getContext(),
                                            FlatSymbolRefAttr::get(anchor));
    auto resolved =
        expressions->resolve(source, owner, anchor.getVpiKind(),
                             anchor.getEnclosingScopeId(), uint32_t(selector));
    if (failed(resolved)) {
      invalid = true;
      return;
    }
    if (*resolved)
      sim::SimVPIRelationDeclOp::create(
          builder, getSemanticLocation(source), owner, uint32_t(selector),
          sim::VPIRelationMode::Handle, 0, (*resolved)->reference);
  };
  for (auto [event, anchor] : clockingEvents)
    emitAnchorExpression(event, anchor,
                           reflection::VPIRelationKind::ClockingEventRel);
  // IEEE 1800-2023 37.48 detail 4. The bound expression can refer to a
  // signal whose name differs from the clocking IO declaration.
  for (auto [expression, anchor] : clockingExpressions)
    emitAnchorExpression(expression, anchor,
                           reflection::VPIRelationKind::ExprRel);
  for (auto [delay, anchor, selector] : clockingSkews)
    emitAnchorExpression(delay, anchor, selector);
  for (auto [expression, anchor] : modportExpressions)
    emitAnchorExpression(expression, anchor, reflection::VPIRelationKind::ExprRel);
  // Lexical anchors supply module and generate-scope iteration (IEEE 1800-2023 37.5, 37.85). Bind each side separately (37.28).
  SymbolTableCollection defparamSymbols;
  for (auto [assignment, anchor] : defparams) {
    auto occurrence = sim::VPIObjectRefAttr::get(
        builder.getContext(), FlatSymbolRefAttr::get(anchor));
    auto *parameter =
        defparamSymbols.lookupSymbolIn(module, assignment.getTargetAttr());
    auto lhs = parameter
                   ? sim::get<sim::metadata::VpiDefinitionMember>(parameter)
                   : sim::VPIObjectRefAttr{};
    if (lhs)
      sim::SimVPIRelationDeclOp::create(
          builder, anchor.getLoc(), occurrence,
          uint32_t(reflection::VPIRelationKind::LhsRel),
          sim::VPIRelationMode::Handle, 0, lhs);
    else
      assignment.emitWarning(
          "defparam target has no VPI parameter representation");
    auto children = getChildren(assignment);
    if (children.size() != 1)
      return assignment.emitOpError("requires one source RHS expression"),
             failure();
    auto *rhs = children.front();
    uint32_t rhsSelector = uint32_t(reflection::VPIRelationKind::RhsRel);
    auto resolved =
        expressions->resolve(rhs, occurrence, anchor.getVpiKind(),
                             anchor.getEnclosingScopeId(), rhsSelector);
    if (failed(resolved))
      return failure();
    if (*resolved)
      sim::SimVPIRelationDeclOp::create(
          builder, getSemanticLocation(rhs), occurrence, rhsSelector,
          sim::VPIRelationMode::Handle, 0, (*resolved)->reference);
    else
      assignment.emitWarning(
          "defparam RHS has no VPI expression representation");
  }
  // Both variable and net ports retain the exact higher-side expression.
  // Electrical collapse does not decide the identity of the declaration that
  // appeared in source; named variables and independently resolved nets are
  // equally valid connections (37.14). Computed connections use shared
  // expression recipes with distinct occurrence identities in the instantiating
  // scope.
  const auto *highConnection = reflection::findVPITraversal(
      static_cast<uint32_t>(VPIKind::Port),
      static_cast<uint32_t>(reflection::VPIRelationKind::HighConnRel),
      reflection::VPITraversalMode::Handle);
  for (auto [port, connection] : declaredPorts) {
    Operation *actual = getPortActualLValue(connection);
    if (!actual)
      continue;
    auto instance = scopeDeclarationsById.find(port.getScopeId());
    if (instance == scopeDeclarationsById.end() ||
        !instance->second.getParent())
      continue;
    auto source = sim::VPIObjectRefAttr::get(
        builder.getContext(), sim::VPIObjectRefKind::Port, port.getIdAttr());
    auto resolved = expressions->resolve(
        actual, source, static_cast<uint32_t>(VPIKind::Port),
        *instance->second.getParent(),
        static_cast<uint32_t>(reflection::VPIRelationKind::HighConnRel));
    if (failed(resolved)) {
      invalid = true;
      continue;
    }
    auto high = *resolved;
    if (!high || !highConnection ||
        !reflection::vpiObjectSetContains(highConnection->targets, high->kind))
      continue;
    sim::SimVPIRelationDeclOp::create(
        builder, getSemanticLocation(connection), source,
        static_cast<uint32_t>(reflection::VPIRelationKind::HighConnRel),
        sim::VPIRelationMode::Handle, 0, high->reference);
    for (auto selector : {reflection::VPIRelationKind::PortInstRel,
                          reflection::VPIRelationKind::UseRel}) {
      auto *edge = reflection::findVPITraversal(
          high->kind, static_cast<uint32_t>(selector),
          reflection::VPITraversalMode::Iterate);
      if (!edge || !reflection::vpiObjectSetContains(
                       edge->targets, static_cast<uint32_t>(VPIKind::Port)))
        continue;
      reverseRelations.push_back({high->reference,
                                  static_cast<uint32_t>(selector), source,
                                  getSemanticLocation(connection)});
    }
  }

  // The initializer is a source relation of the variable, regardless of
  // whether lowering uses an executable helper (IEEE 1800-2023 37.17).
  if (preserveVPIMethodBindings)
    for (Operation *source : designObjects) {
      if (!isa<semantic::SVVariableSymbolOp>(source))
        continue;
      auto initializer = getChildren(source);
      if (initializer.size() != 1)
        continue;
      StringRef path = getHierarchyName(source);
      if (portAliases.aliases.contains(path))
        continue;
      auto variable = directEndpointForPath(path);
      if (!variable || variable->descriptor->kind != DescriptorInfo::Kind::Storage)
        continue;
      const auto selector = uint32_t(reflection::VPIRelationKind::ExprRel);
      if (!reflection::findVPITraversal(
              variable->vpiKind, selector,
              reflection::VPITraversalMode::Handle))
        continue;
      auto resolved =
          expressions->resolve(initializer.front(), variable->reference,
                               variable->vpiKind, variable->scopeId, selector);
      if (failed(resolved)) {
        invalid = true;
        continue;
      }
      if (*resolved)
        sim::SimVPIRelationDeclOp::create(
            builder, getSemanticLocation(initializer.front()),
            variable->reference, selector, sim::VPIRelationMode::Handle, 0,
            (*resolved)->reference);
    }

  // IEEE 1800-2023 37.12 detail 4. Each import exposes the original package
  // declaration, including its ownership and any live storage.
  SymbolTableCollection importTargets;
  for (auto &[scope, targets] : scopeImports) {
    PreparedScopedDeclarations::Imports imports{scope, {}};
    for (Operation *target : targets) {
      sim::VPIObjectRefAttr reference;
      uint32_t kind = 0;
      FlatSymbolRefAttr symbol;
      if (auto anchor = anchorDeclarations.lookup(target)) {
        symbol = FlatSymbolRefAttr::get(anchor);
        kind = anchor.getVpiKind();
      } else if (auto alias = aliasSymbols.lookup(target)) {
        if (auto type = importTargets.lookupSymbolIn<sim::SimVPITypespecDeclOp>(
                design, alias)) {
          symbol = alias;
          kind = sim::vpiKindForTypespec(type.getTargetType()).value_or(0);
        }
      } else if (auto nettype = nettypeSymbols.lookup(target)) {
        symbol = nettype;
        kind = uint32_t(VPIKind::NettypeDecl);
      } else if (auto literal =
                     scopedDeclarations.enumConstants.lookup(target)) {
        // Retained enum declarations can be renumbered during statement
        // inventory. Bind the final ID when emitting the relation.
        imports.targets.emplace_back(literal);
        continue;
      } else if (isa<semantic::SVVariableSymbolOp, semantic::SVNetSymbolOp>(
                     target)) {
        if (auto endpoint = directEndpointForPath(getHierarchyName(target))) {
          reference = endpoint->reference;
          kind = endpoint->vpiKind;
        }
      }
      if (symbol)
        reference = sim::VPIObjectRefAttr::get(builder.getContext(), symbol);
      if (reference &&
          reflection::vpiObjectSetContains(
              reflection::VPIObjectSetID::ImportedDeclarationObjects, kind))
        imports.targets.emplace_back(reference);
    }
    if (!imports.targets.empty())
      scopedDeclarations.imports.push_back(std::move(imports));
  }
  return success();
}

LogicalResult DesignDescriptorMaterializer::emitInstanceMemberRelations() {
  // Emit only exact whole formal objects here. Ref/interface selections use
  // the dedicated compact view/ref-object layer added in the following
  // chunk; never collapse them onto an unrelated backing root.
  const auto *memberExprEdge = reflection::findVPITraversal(
      static_cast<uint32_t>(VPIKind::IODecl),
      static_cast<uint32_t>(reflection::VPIRelationKind::ExprRel),
      reflection::VPITraversalMode::Handle);
  const auto *refActualEdge = reflection::findVPITraversal(
      static_cast<uint32_t>(VPIKind::RefObj),
      static_cast<uint32_t>(reflection::VPIRelationKind::ActualRel),
      reflection::VPITraversalMode::Handle);
  for (DefinitionInstancePlan &instance : definitionInstancePlans) {
    DefinitionMemberPlan &plan =
        definitionMemberPlans[instance.definition.getValue()];
    uint32_t ordinal = 0;
    for (Operation *sourceMember : instance.members) {
      Operation &child = *sourceMember;
      if (!isa<semantic::SVPortSymbolOp, semantic::SVInterfacePortSymbolOp>(
              child)) {
        ++ordinal;
        continue;
      }
      if (ordinal >= plan.memberSymbols.size()) {
        emitError(getSemanticLocation(&child))
            << "VPI definition member endpoint ordinal is out of range";
        invalid = true;
        break;
      }
      auto connection =
          connectionsByFormalSymbol.find(getSemanticSymbolReference(&child));
      if (connection == connectionsByFormalSymbol.end())
        connection = connectionsByFormalSymbol.find(
            getSemanticSymbolReference(&child, true));
      if (connection == connectionsByFormalSymbol.end()) {
        ++ordinal;
        continue;
      }
      sim::VPIIODirection direction = plan.signatures[ordinal].direction;
      // A ref declaration denotes the caller's ultimate actual object, not
      // the scope-local formal alias.  Keeping that one instance-specific
      // word beside the shared definition member lets the runtime synthesize
      // the RefObj identity without materializing another object record.
      Operation *internalExpression =
          getSingleRegionRoot(direction == sim::VPIIODirection::Ref
                                  ? connection->second.getActual()
                                  : connection->second.getInternal());
      std::optional<DirectEndpoint> endpoint;
      if (internalExpression) {
        endpoint = directEndpoint(internalExpression);
      } else if (direction != sim::VPIIODirection::Ref) {
        StringRef internal = connection->second.getInternalPath().value_or(
            connection->second.getFormalPath());
        endpoint = directEndpointForPath(internal);
      }
      bool virtualInterface =
          endpoint && endpoint->vpiKind ==
                          static_cast<uint32_t>(VPIKind::VirtualInterfaceVar);
      bool compatibleDirection =
          virtualInterface ? direction == sim::VPIIODirection::Undefined ||
                                 direction == sim::VPIIODirection::Ref
                           : direction == sim::VPIIODirection::Input ||
                                 direction == sim::VPIIODirection::Output ||
                                 direction == sim::VPIIODirection::InOut ||
                                 direction == sim::VPIIODirection::Ref;
      bool compatibleScope =
          direction == sim::VPIIODirection::Ref ||
          (endpoint && endpoint->scopeId == instance.scope.getId());
      bool legalEndpoint =
          endpoint && memberExprEdge &&
          (direction == sim::VPIIODirection::Ref
               ? endpoint->descriptor->kind == DescriptorInfo::Kind::Storage &&
                     refActualEdge &&
                     reflection::vpiObjectSetContains(
                         memberExprEdge->targets,
                         static_cast<uint32_t>(VPIKind::RefObj)) &&
                     reflection::vpiObjectSetContains(refActualEdge->targets,
                                                      endpoint->vpiKind)
               : reflection::vpiObjectSetContains(memberExprEdge->targets,
                                                  endpoint->vpiKind));
      if (legalEndpoint && compatibleScope && compatibleDirection)
        sim::SimVPIDefinitionMemberInstanceBindingOp::create(
            builder, getSemanticLocation(&child), instance.scope.getIdAttr(),
            plan.memberSymbols[ordinal], endpoint->reference);
      ++ordinal;
    }
  }
  if (invalid)
    return failure();
  return success();
}

void DesignDescriptorMaterializer::emitStatementAndTerminalRelations() {
  auto statementReference = [&](uint64_t id) {
    return sim::VPIObjectRefAttr::get(builder.getContext(),
                                      sim::VPIObjectRefKind::Statement,
                                      builder.getI64IntegerAttr(id));
  };
  auto selectorValue = [](reflection::VPIRelationKind relation) {
    return static_cast<uint32_t>(relation);
  };
  auto addReverse = [&](const DirectEndpoint &source, uint32_t selector,
                        const ScopeOwnedStatementPlan &target) {
    const auto *edge = reflection::findVPITraversal(
        source.vpiKind, selector, reflection::VPITraversalMode::Iterate);
    if (!edge || edge->statementContainment ||
        edge->automaticRelation != reflection::VPIAutomaticRelation::None ||
        !reflection::vpiObjectSetContains(edge->targets,
                                          static_cast<uint32_t>(target.kind)))
      return;
    reverseRelations.push_back({source.reference, selector,
                                statementReference(target.statementId),
                                getSemanticLocation(target.source)});
  };
  auto forPhysicalNetSpelling = [&](const DirectEndpoint &source,
                                    auto &&callback) {
    if (source.descriptor->kind != DescriptorInfo::Kind::Net) {
      callback(source);
      return;
    }
    auto aliases = declaredNetsByBacking.find(source.descriptor->id);
    if (aliases == declaredNetsByBacking.end()) {
      callback(source);
      return;
    }
    for (const DeclaredNetObject &declared : aliases->second)
      callback(DirectEndpoint{declared.reference, source.descriptor,
                              declared.vpiKind, declared.scopeId,
                              declared.type});
  };
  llvm::DenseMap<uint64_t, std::optional<uint64_t>> moduleScopeCache;
  std::function<std::optional<uint64_t>(uint64_t)> moduleInstanceScope =
      [&](uint64_t id) -> std::optional<uint64_t> {
    if (auto cached = moduleScopeCache.find(id);
        cached != moduleScopeCache.end())
      return cached->second;
    auto found = scopeDeclarationsById.find(id);
    if (found == scopeDeclarationsById.end())
      return moduleScopeCache[id] = std::nullopt;
    uint32_t kind = sim::vpiKindForScope(found->second);
    if (kind == static_cast<uint32_t>(VPIKind::Module) ||
        kind == static_cast<uint32_t>(VPIKind::Interface) ||
        kind == static_cast<uint32_t>(VPIKind::Program))
      return moduleScopeCache[id] = id;
    if (!found->second.getParent())
      return moduleScopeCache[id] = std::nullopt;
    return moduleScopeCache[id] =
               moduleInstanceScope(*found->second.getParent());
  };

  for (const ScopeOwnedStatementPlan &plan : scopeOwnedStatementPlans) {
    SmallVector<Operation *> lhsRhs;
    bool netInitializer = isa<semantic::SVNetSymbolOp>(plan.source);
    if (plan.kind == VPIKind::AliasStmt || netInitializer) {
      lhsRhs = {plan.lhs, plan.rhs};
    } else {
      SmallVector<Operation *> children = getChildren(plan.source);
      if (children.size() != 1)
        continue;
      auto assignment =
          dyn_cast<semantic::SVAssignmentExpressionOp>(children.front());
      if (!assignment)
        continue;
      lhsRhs = getChildren(assignment);
    }
    if (lhsRhs.size() != 2)
      continue;

    std::optional<DirectEndpoint> lhs =
        netInitializer ? directEndpointForPath(getHierarchyName(plan.source))
                       : directEndpoint(lhsRhs[0]);
    std::optional<DirectEndpoint> rhs = directEndpoint(lhsRhs[1]);
    sim::VPIObjectRefAttr statement = statementReference(plan.statementId);
    auto emitRelation = [&](sim::VPIObjectRefAttr target, uint32_t targetKind,
                            reflection::VPIRelationKind selector) {
      uint32_t selectorNumber = selectorValue(selector);
      const auto *edge = reflection::findVPITraversal(
          static_cast<uint32_t>(plan.kind), selectorNumber,
          reflection::VPITraversalMode::Handle);
      if (!edge || edge->statementContainment ||
          edge->automaticRelation != reflection::VPIAutomaticRelation::None ||
          !reflection::vpiObjectSetContains(edge->targets, targetKind))
        return;
      sim::SimVPIRelationDeclOp::create(
          builder, getSemanticLocation(plan.source), statement, selectorNumber,
          sim::VPIRelationMode::Handle, 0, target);
    };
    auto emitForward = [&](Operation *expression,
                           reflection::VPIRelationKind selector) {
      uint32_t selectorNumber = selectorValue(selector);
      auto resolved = expressions->resolve(expression, statement,
                                           static_cast<uint32_t>(plan.kind),
                                           plan.scopeId, selectorNumber);
      if (failed(resolved)) {
        invalid = true;
        return;
      }
      auto target = *resolved;
      if (!target)
        return;
      emitRelation(target->reference, target->kind, selector);
    };
    if (netInitializer) {
      // The left side is the declaration itself, not a fabricated source
      // expression or a substitute for its retained declaration identity.
      if (lhs)
        emitRelation(lhs->reference, lhs->vpiKind,
                     reflection::VPIRelationKind::LhsRel);
    } else {
      emitForward(lhsRhs[0], reflection::VPIRelationKind::LhsRel);
    }
    emitForward(lhsRhs[1], reflection::VPIRelationKind::RhsRel);

    if (plan.kind == VPIKind::AliasStmt)
      continue;

    // IEEE 1800-2023 37.46 and 37.58 define the continuous-assignment
    // connectivity relations below.
    std::optional<uint64_t> statementModule = moduleInstanceScope(plan.scopeId);
    if (lhs) {
      forPhysicalNetSpelling(*lhs, [&](const DirectEndpoint &spelling) {
        addReverse(spelling,
                   selectorValue(reflection::VPIRelationKind::DriverRel), plan);
        std::optional<uint64_t> objectModule =
            moduleInstanceScope(spelling.scopeId);
        if (spelling.descriptor->kind == DescriptorInfo::Kind::Net &&
            statementModule && objectModule &&
            *statementModule == *objectModule)
          addReverse(spelling,
                     selectorValue(reflection::VPIRelationKind::LocalDriverRel),
                     plan);
        std::optional<uint64_t> width = sim::getPackedWidth(spelling.type);
        if (spelling.descriptor->kind == DescriptorInfo::Kind::Net && width &&
            *width == 1)
          addReverse(spelling, static_cast<uint32_t>(VPIKind::ContAssign),
                     plan);
      });
      addReverse(*lhs, selectorValue(reflection::VPIRelationKind::UseRel),
                 plan);
      // IEEE 1800-2023 37.16 restricts vpiContAssign iteration from a net to
      // scalar nets and bit-selects. Variables have their own driver model in
      // 37.17 and 37.21 and expose whole-variable continuous assignments.
      if (lhs->descriptor->kind == DescriptorInfo::Kind::Storage)
        addReverse(*lhs, static_cast<uint32_t>(VPIKind::ContAssign), plan);
    }
    if (rhs) {
      forPhysicalNetSpelling(*rhs, [&](const DirectEndpoint &spelling) {
        addReverse(spelling,
                   selectorValue(reflection::VPIRelationKind::LoadRel), plan);
        std::optional<uint64_t> objectModule =
            moduleInstanceScope(spelling.scopeId);
        if (spelling.descriptor->kind == DescriptorInfo::Kind::Net &&
            statementModule && objectModule &&
            *statementModule == *objectModule)
          addReverse(spelling,
                     selectorValue(reflection::VPIRelationKind::LocalLoadRel),
                     plan);
      });
      addReverse(*rhs, selectorValue(reflection::VPIRelationKind::UseRel),
                 plan);
    }
  }
  // A terminal is an occurrence, even when two terminals name the same net.
  // Preserve source order and the assignment wrapper's lvalue identity;
  // selected and compound expressions use their own occurrence graph.
  for (Operation *source : anchorSources) {
    auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(source);
    if (!primitive)
      continue;
    auto parent = anchorDeclarations.lookup(source);
    if (!parent)
      continue;
    auto primitiveModule = moduleInstanceScope(parent.getEnclosingScopeId());
    auto terminalSources = getChildren(source);
    for (auto terminalItem : llvm::enumerate(terminalSources)) {
      size_t index = terminalItem.index();
      Operation *terminalSource = terminalItem.value();
      uint32_t direction =
          primitiveTerminalDirection(primitive, index, terminalSource);
      Operation *expression = terminalSource;
      if (isa<semantic::SVAssignmentExpressionOp>(terminalSource)) {
        auto children = getChildren(terminalSource);
        if (children.empty())
          continue;
        expression = children.front();
      }
      std::string symbol =
          "__talos_vpi_terminal_" + std::to_string(nextSyntheticInventoryId);
      auto terminal = sim::SimVPIObjectAnchorOp::create(
          builder, getSemanticLocation(terminalSource),
          builder.getStringAttr(symbol), nextSyntheticInventoryId++,
          static_cast<uint32_t>(VPIKind::PrimTerm),
          parent.getEnclosingScopeId(),
          FlatSymbolRefAttr::get(parent.getSymNameAttr()), index,
          builder.getStringAttr(""), builder.getStringAttr(""), UnitAttr{},
          sim::VPIObjectBackingAttr{}, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
          DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, IntegerAttr{},
          sim::VPITypeSemanticsAttr{}, sim::FrozenConstantAttr{}, UnitAttr{},
          FlatSymbolRefAttr{}, UnitAttr{}, StringAttr{}, UnitAttr{});
      if (direction == 2 &&
          (parent.getVpiKind() == static_cast<uint32_t>(VPIKind::Gate) ||
           parent.getVpiKind() == static_cast<uint32_t>(VPIKind::Udp)))
        primitiveTerminals[terminalSource] =
            FlatSymbolRefAttr::get(terminal.getSymNameAttr());
      SmallVector<Attribute> properties;
      for (auto [selector, value] :
           {std::pair<uint32_t, uint32_t>{20, direction}})
        properties.push_back(sim::VPIPropertyAttr::get(
            builder.getContext(), builder.getI32IntegerAttr(selector),
            builder.getI32IntegerAttr(value)));
      terminal->setAttr(
          "vpi_properties",
          sim::VPIPropertySetAttr::get(builder.getContext(),
                                       builder.getArrayAttr(properties)));
      auto terminalRef = sim::VPIObjectRefAttr::get(
          builder.getContext(), sim::VPIObjectRefKind::Symbol, {},
          FlatSymbolRefAttr::get(terminal.getSymNameAttr()));
      auto resolved = expressions->resolve(
          expression, terminalRef, static_cast<uint32_t>(VPIKind::PrimTerm),
          parent.getEnclosingScopeId(),
          selectorValue(reflection::VPIRelationKind::ExprRel));
      if (failed(resolved)) {
        invalid = true;
        continue;
      }
      if (auto target = *resolved)
        sim::SimVPIRelationDeclOp::create(
            builder, getSemanticLocation(terminalSource), terminalRef,
            selectorValue(reflection::VPIRelationKind::ExprRel),
            sim::VPIRelationMode::Handle, 0, target->reference);
      auto endpoint = directEndpoint(expression);
      if (!endpoint)
        continue;
      auto reverse = [&](const DirectEndpoint &spelling, uint32_t selector) {
        const auto *edge = reflection::findVPITraversal(
            spelling.vpiKind, selector, reflection::VPITraversalMode::Iterate);
        if (edge &&
            reflection::vpiObjectSetContains(
                edge->targets, static_cast<uint32_t>(VPIKind::PrimTerm)))
          reverseRelations.push_back({spelling.reference, selector, terminalRef,
                                      getSemanticLocation(terminalSource)});
      };
      forPhysicalNetSpelling(*endpoint, [&](const DirectEndpoint &spelling) {
        auto width = sim::getPackedWidth(spelling.type);
        if (spelling.descriptor->kind == DescriptorInfo::Kind::Net &&
            (!width || *width != 1))
          return; // 37.16: terminal connectivity is scalar/bit-select only.
        reverse(spelling, static_cast<uint32_t>(VPIKind::PrimTerm));
        bool local = primitiveModule &&
                     moduleInstanceScope(spelling.scopeId) == primitiveModule;
        if (direction != 1) {
          reverse(spelling,
                  selectorValue(reflection::VPIRelationKind::DriverRel));
          if (local && spelling.descriptor->kind == DescriptorInfo::Kind::Net)
            reverse(spelling,
                    selectorValue(reflection::VPIRelationKind::LocalDriverRel));
        }
        if (direction != 2) {
          reverse(spelling,
                  selectorValue(reflection::VPIRelationKind::LoadRel));
          if (local && spelling.descriptor->kind == DescriptorInfo::Kind::Net)
            reverse(spelling,
                    selectorValue(reflection::VPIRelationKind::LocalLoadRel));
        }
      });
      reverse(*endpoint, selectorValue(reflection::VPIRelationKind::UseRel));
    }
  }
  llvm::sort(reverseRelations, [](const ReverseRelation &left,
                                  const ReverseRelation &right) {
    auto targetKey = [](sim::VPIObjectRefAttr reference) {
      return std::tuple(
          reference.getKind(),
          reference.getId() ? reference.getId().getValue().getZExtValue() : 0,
          reference.getSymbol() ? reference.getSymbol().getValue()
                                : StringRef{});
    };
    return std::make_tuple(targetKey(left.source), left.selector,
                           targetKey(left.target)) <
           std::make_tuple(targetKey(right.source), right.selector,
                           targetKey(right.target));
  });
  reverseRelations.erase(std::unique(reverseRelations.begin(),
                                     reverseRelations.end(),
                                     [](const ReverseRelation &left,
                                        const ReverseRelation &right) {
                                       return left.source == right.source &&
                                              left.selector == right.selector &&
                                              left.target == right.target;
                                     }),
                         reverseRelations.end());
  sim::VPIObjectRefAttr previousSource;
  uint32_t previousSelector = 0;
  uint64_t ordinal = 0;
  for (const ReverseRelation &relation : reverseRelations) {
    if (relation.source != previousSource ||
        relation.selector != previousSelector) {
      previousSource = relation.source;
      previousSelector = relation.selector;
      ordinal = 0;
    }
    sim::SimVPIRelationDeclOp::create(
        builder, relation.location, relation.source, relation.selector,
        sim::VPIRelationMode::Iterate, ordinal++, relation.target);
  }
}

void DesignDescriptorMaterializer::freezeProceduralTypespecs() {
  // Freeze procedural declarations with the same typedef remapping as
  // static inventory. Their exact callable/statement scopes are assigned
  // after statement inventory; no display-name reconstruction is needed.
  if (preserveVPIMethodBindings) {
    llvm::DenseSet<Attribute> materializedAliases = pendingTypespecSymbols;
    for (auto declaration : design.getOps<sim::SimVPITypespecDeclOp>())
      materializedAliases.insert(
          FlatSymbolRefAttr::get(declaration.getSymNameAttr()));
    // A process's block symbols are siblings of its executable declaration.
    // Resolve actual declaration statements instead of requiring the variable
    // symbol itself to be physically nested in the code-unit operation.
    llvm::DenseSet<Operation *> proceduralDeclarations;
    SymbolTableCollection declarationSymbols;
    semanticRoot->walk([&](semantic::SVVariableDeclStatementOp declaration) {
      if (!isNestedInCodeUnit(declaration))
        return;
      if (auto variable = dyn_cast_or_null<semantic::SVVariableSymbolOp>(
              declarationSymbols.lookupSymbolIn(
                  module, declaration.getReferencedSymbolAttr())))
        proceduralDeclarations.insert(variable);
    });
    semanticRoot->walk([&](semantic::SVForeachLoopStatementOp loop) {
      if (!isNestedInCodeUnit(loop) ||
          llvm::any_of(loop.getLoopDimensions(), [](Attribute attribute) {
            return !cast<DictionaryAttr>(attribute)
                        .getAs<BoolAttr>(foreach_metadata::hasStaticRange)
                        .getValue();
          }))
        return;
      for (Attribute attribute : loop.getLoopDimensions()) {
        auto reference = cast<DictionaryAttr>(attribute).getAs<SymbolRefAttr>(
            foreach_metadata::iteratorSymbol);
        if (reference)
          if (auto iterator = dyn_cast_or_null<semantic::SVIteratorSymbolOp>(
                  declarationSymbols.lookupSymbolIn(module, reference)))
            proceduralDeclarations.insert(iterator);
      }
    });
    semanticRoot->walk([&](Operation *source) {
      if (!isa<semantic::SVVariableSymbolOp, semantic::SVFormalArgumentSymbolOp,
               semantic::SVIteratorSymbolOp>(source) ||
          (!isNestedInCodeUnit(source) &&
           !proceduralDeclarations.contains(source)))
        return;
      auto type = source->getAttrOfType<TypeAttr>("semantic_type");
      if (!type)
        return;
      auto converted =
          makeVPITypeSemantics(type.getValue(), getSemanticLocation(source),
                               typedefLayersFor(source), source);
      if (failed(converted)) {
        invalid = true;
        return;
      }
      bool complete = true;
      AttrTypeWalker aliases;
      aliases.addWalk([&](sim::VPITypeSemanticsAttr current) {
        if (auto names = current.getTypedefAliases())
          for (Attribute name : names)
            complete &= materializedAliases.contains(name);
        if (current.getKind() == sim::VPITypeKind::Enum &&
            !current.getTypedefAliases())
          complete &= enumTypespecsByIdentity.count(
                          getEnumIdentity(source, current)) != 0;
      });
      aliases.walk(*converted);
      // Block-owned types are frozen here and assigned their exact statement
      // owner after statement inventory. No alias layer is erased.
      if (complete)
        sim::set<sim::metadata::VpiDeclaredType>(source, *converted);
    });
  }
  // Gather first, then emit: creating declarations inside the IR walk would
  // invalidate its operation iterator. AttrTypeWalker memoizes the attribute
  // DAG, so shared nested semantic types are visited once in deterministic
  // declaration/attribute/child order.
  SmallVector<std::pair<sim::VPITypeSemanticsAttr, Operation *>>
      observedBuiltins;
  Operation *observedOwner = nullptr;
  AttrTypeWalker semanticWalker;
  semanticWalker.addWalk([&](sim::VPITypeSemanticsAttr type) {
    if (isBuiltinVPIClass(type.getKind()))
      observedBuiltins.emplace_back(type, observedOwner);
  });
  design.walk([&](Operation *operation) {
    observedOwner = operation;
    for (NamedAttribute attribute : analysis::collectAttributes(operation))
      semanticWalker.walk(attribute.getValue());
  });
  semanticRoot->walk([&](Operation *source) {
    if (auto declared = sim::get<sim::metadata::VpiDeclaredType>(source)) {
      observedOwner = source;
      semanticWalker.walk(declared);
    }
  });
  for (auto [semantic, owner] : observedBuiltins)
    internBuiltinTypespec(semantic, owner, /*requireSource=*/false);
}

} // namespace talos::simlowering
