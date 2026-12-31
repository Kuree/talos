//===- UnitLoweringInputs.cpp - Parallel lowering inputs
//-------------------===//

#include "UnitLoweringInputs.h"
#include "Detail.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationResources.h"
#include "talos/Dialect/Simulation/WaitReadTable.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/MathExtras.h"

#include <functional>

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/IRMapping.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMPREPAREUNITLOWERINGPASS
#define GEN_PASS_DEF_TALOSSIMMERGEUNITOUTLINESPASS
#include "talos/Conversion/Passes.h.inc"

namespace simlowering {

OpBuilder UnitOutlines::builder(MLIRContext *context, bool insertAfter) {
  auto &block = insertAfter ? after : before;
  if (!block)
    block = std::make_unique<Block>();
  OpBuilder builder(context);
  builder.setInsertionPoint(block.get(),
                            insertAfter ? block->begin() : block->end());
  return builder;
}

void UnitOutlines::publish(sim::SimFuncOp anchor, UnitOutlines *owner) {
  auto &ops = anchor->getBlock()->getOperations();
  if (before)
    ops.splice(anchor->getIterator(), before->getOperations());
  if (after)
    ops.splice(std::next(anchor->getIterator()), after->getOperations());
  if (owner)
    llvm::append_range(owner->unsatisfiable, unsatisfiable);
}

/// Warns at each randomize() call that no other function had to be known for,
/// now that every function is lowered.
static void
reportUnsatisfiableRandomize(ArrayRef<UnsatisfiableRandomize> proofs) {
  llvm::DenseMap<StringAttr, const UnsatisfiableRandomize *> helpers;
  for (const UnsatisfiableRandomize &proof : proofs)
    if (proof.helper)
      helpers[proof.helper] = &proof;
  // A helper calls only helpers of plans nested deeper than its own.
  llvm::DenseMap<StringAttr, bool> proven;
  std::function<bool(const UnsatisfiableRandomize &)> holds =
      [&](const UnsatisfiableRandomize &proof) {
        return proof.proven &&
               llvm::all_of(proof.helpers, [&](StringAttr name) {
                 if (auto known = proven.find(name); known != proven.end())
                   return known->second;
                 auto helper = helpers.find(name);
                 bool result =
                     helper != helpers.end() && holds(*helper->second);
                 proven[name] = result;
                 return result;
               });
      };
  // A production can be lowered at several uses, a module or class with
  // several parameter values, and a helper can serve several source calls. The
  // warning is about the source line, so the proof must hold for each of them.
  // The original call location includes the column, even after cloning.
  llvm::MapVector<Location, bool> places;
  for (const UnsatisfiableRandomize &proof : proofs) {
    if (proof.helper)
      continue;
    bool never = holds(proof);
    if (isa<UnknownLoc>(proof.location)) {
      if (never)
        warnUnsatisfiableRandomize(proof.location);
      continue;
    }
    places.try_emplace(proof.location, true).first->second &= never;
  }
  for (auto [location, never] : places)
    if (never)
      warnUnsatisfiableRandomize(location);
}

void warnUnsatisfiableRandomize(Location location) {
  emitWarning(location) << "these constraints cannot all hold";
}

UnitLoweringInputs::Design::Design(sim::SimDesignOp design)
    : displayPaths(design) {
  auto addInterfaceMember = [this](Operation &op) {
    Operation *copy = op.clone();
    declarations.push_back(copy);
    interfaceMembers.push_back(copy);
  };
  for (Operation &op : design.getBody().front()) {
#ifndef NDEBUG
    originalOrder.push_back(&op);
#endif
    if (auto unit = dyn_cast<sim::SimCodeUnitDeclOp>(op))
      codeUnits.try_emplace(unit.getId(), CodeUnit{unit.getScopeId(),
                                                   unit.getHierarchicalName()});
    else if (auto scope = dyn_cast<sim::SimScopeDeclOp>(op)) {
      if (scope.getInterfaceTypeAttr())
        addInterfaceMember(op);
      if (auto name = scope.getHierarchicalNameAttr()) {
        scopeHierarchies.try_emplace(scope.getId(), name);
        scopes.try_emplace(name, Scope{scope.getId(), !scope.getParent(),
                                       scope->getAttrOfType<IntegerAttr>(
                                           "dpi_unit_femtoseconds"),
                                       scope->getAttrOfType<IntegerAttr>(
                                           "dpi_precision_femtoseconds")});
      }
    } else if (auto storage = dyn_cast<sim::SimStorageDeclOp>(op)) {
      storageTypes.try_emplace(storage.getId(), storage.getType());
      if (auto name = storage.getHierarchicalNameAttr())
        storagesByHierarchy.try_emplace(name, storage.getId());
      if (sim::has<sim::metadata::VirtualInterfaceMember>(storage)) {
        addInterfaceMember(op);
        interfaceStorage.insert(storage.getId());
      }
    } else if (isa<sim::SimNetDeclOp, sim::SimVPINetIdentityDeclOp,
                   sim::SimDriverDeclOp>(op)) {
      if (sim::has<sim::metadata::VirtualInterfaceMember>(&op))
        addInterfaceMember(op);
    } else if (auto member = dyn_cast<sim::SimVPIClassMemberDeclOp>(op)) {
      if (auto storage = member.getStaticStorage())
        staticFieldStorages.try_emplace(member.getFieldAttr().getAttr(),
                                        *storage);
    } else if (auto function = dyn_cast<sim::SimFuncOp>(op)) {
      if (function.getEntryKind() == sim::EntryKind::RootInitializer) {
        function.walk([&](sim::SimProceduralPathRegisterOp reg) {
          // A site groups paths. The reference identifies the storage.
          Value ref = reg.getDestination();
          if (isa<sim::NetType>(ref.getType()))
            return;
          if (auto storage = ref.getDefiningOp<sim::SimContextStorageOp>()) {
            proceduralTimingPathStorages.insert(storage.getId());
            return;
          }
          auto root = analysis::HandleDataflowAnalysis(function)
                          .derive(function)
                          .lookup(ref);
          if (root.resource == schedule::ComputeResourceKind::Storage &&
              root.descriptor)
            proceduralTimingPathStorages.insert(*root.descriptor);
          else
            unknownPathDestination = true;
        });
        if (hasVariablePaths())
          function.walk([&](sim::SimCallOp call) {
            rootInitializerCallees.insert(call.getCalleeAttr().getAttr());
          });
      }
      callables.try_emplace(
          function.getSymNameAttr(),
          Callable{function.getFunctionType(),
                   sim::has<sim::metadata::VoidFunction>(function),
                   dpi::get<dpi::ScopeId>(function),
                   static_cast<unsigned>(functions.size()),
                   function.getArgAttrsAttr()});
      functions.push_back(function);
    } else if (isa<sim::SimClassDeclOp, sim::SimClassFieldDeclOp,
                   sim::SimClassMethodDeclOp, sim::SimCovergroupDeclOp,
                   sim::SimRandomConstraintTemplateOp, sim::SimVPICallDeclOp,
                   sim::SimVPILocalDeclOp>(op)) {
      Operation *copy = op.clone();
      declarations.push_back(copy);
      symbols.try_emplace(SymbolTable::getSymbolName(copy), copy);
      if (auto field = dyn_cast<sim::SimClassFieldDeclOp>(copy)) {
        fields.push_back(field);
        classFieldsByOrdinal.try_emplace(
            {field.getOwnerAttr().getAttr(), field.getOrdinal()}, field);
      }
    }
  }
  outputs.resize(functions.size());

  // Both tiers use the same per-context table for static.once. Allocate
  // after the static initializers, before parallel lowering copies any
  // productions. The source column distinguishes constraints on one line.
  uint64_t lastSite = 0;
  SmallVector<Location> sites;
  design.walk([&](Operation *op) {
    if (auto site = sim::get<sim::metadata::StaticSiteId>(op))
      lastSite = std::max(lastSite, site.getValue().getZExtValue());
    if (auto site = dyn_cast<sim::SimStaticOnceOp>(op))
      lastSite = std::max(lastSite, site.getId());
    if (isa<semantic::SVExpressionConstraintOp,
            semantic::SVImplicationConstraintOp,
            semantic::SVConditionalConstraintOp,
            semantic::SVUniquenessConstraintOp>(op))
      sites.push_back(getSemanticLocation(op));
  });
  for (Location site : sites)
    constraintSites.try_emplace(site, lastSite + constraintSites.size() + 1);
}

void UnitLoweringInputs::saveOutlines(sim::SimFuncOp function,
                                      UnitOutlines outlines) {
  auto &design = *designs.find(function->getParentOp())->second;
  const auto &callables = design.callables;
  unsigned ordinal = callables.find(function.getSymNameAttr())->second.ordinal;
  // The nested pass adaptor verifies the design before the next design
  // pass runs. Leave a valid declaration until we can publish the body
  // and every symbol it references together.
  auto result = std::make_unique<Design::Result>();
  result->outlines = std::move(outlines);
  if (!result->outlines.hasOperations()) {
    design.outputs[ordinal] = std::move(result);
    return;
  }
  result->body.takeBody(function.getBody());
  result->visibility = function.getSymVisibilityAttr();
  SymbolTable::setSymbolVisibility(function, SymbolTable::Visibility::Private);
  design.outputs[ordinal] = std::move(result);
}

// Decide before inlining and scheduling change which calls and processes
// remain (18.14.2). A detached helper needs no number if it cannot draw,
// expose its own handle, or seed another activation. Treat calls, including
// observer callbacks, conservatively. A used spawn result can name the child
// even if the child itself never calls process::self (9.7).
static void markStreamlessHelpers(sim::SimDesignOp design) {
  llvm::DenseMap<StringAttr, sim::SimFuncOp> helpers;
  for (auto fn : design.getOps<sim::SimFuncOp>()) {
    if ((!schedule::has<schedule::Field::DetachedControls>(fn) &&
         !schedule::has<schedule::Field::DetachedRandom>(fn)) ||
        fn.isExternal())
      continue;
    auto usesStream = fn.getBody().walk([](Operation *op) {
      if (isa<sim::SimProcessCurrentOp, CallOpInterface, sim::SimDPICallOp,
              sim::SimObserverBindOp, sim::SimCovergroupClockingSpawnOp>(op))
        return WalkResult::interrupt();
      auto interface = dyn_cast<MemoryEffectOpInterface>(op);
      if (!interface)
        return WalkResult::interrupt();
      SmallVector<MemoryEffects::EffectInstance> effects;
      interface.getEffects(effects);
      for (const auto &effect : effects)
        if (effect.getResource() == sim::RNGResource::get())
          return WalkResult::interrupt();
      return WalkResult::advance();
    });
    if (!usesStream.wasInterrupted())
      helpers.try_emplace(fn.getSymNameAttr(), fn);
  }
  if (helpers.empty())
    return;
  design.walk([&](sim::SimSpawnOp spawn) {
    if (!spawn.getProcess().use_empty())
      helpers.erase(spawn.getCalleeAttr().getAttr());
  });
  for (auto &helper : helpers)
    schedule::set<schedule::Field::NoRandomStream>(
        helper.second, UnitAttr::get(design.getContext()));
}

void UnitLoweringInputs::mergeOutlines(sim::SimDesignOp design) {
  Design &snapshot = *designs.find(design)->second;
#ifndef NDEBUG
  assert(llvm::equal(snapshot.originalOrder,
                     llvm::map_range(design.getBody().front(),
                                     [](Operation &op) { return &op; })) &&
         "a unit worker changed the shared design block");
#endif
  SmallVector<UnsatisfiableRandomize, 0> unsatisfiable;
  for (auto [function, result] :
       llvm::zip_equal(snapshot.functions, snapshot.outputs)) {
    if (!result)
      continue;
    llvm::append_range(unsatisfiable, result->outlines.unsatisfiable);
    if (!result->outlines.hasOperations()) {
      result.reset();
      continue;
    }
    result->outlines.publish(function);
    function.getBody().takeBody(result->body);
    if (result->visibility)
      function.setSymVisibilityAttr(result->visibility);
    else
      function.removeSymVisibilityAttr();
    result.reset();
  }
  markStreamlessHelpers(design);
  reportUnsatisfiableRandomize(unsatisfiable);
}

const UnitLoweringInputs::VPIStatement *
UnitLoweringInputs::getVPIStatement(sim::SimDesignOp design,
                                    uint64_t id) const {
  auto owner = vpiStatements.find(design);
  if (owner == vpiStatements.end())
    return nullptr;
  auto found = owner->second.find(id);
  return found == owner->second.end() ? nullptr : &found->second;
}

UnitLoweringInputs::UnitLoweringInputs(Operation *module)
    : semanticTypes(module), powerIntent(hasPowerIntent(module)),
      lockedSymbols(symbols) {
  ScopedSemanticTypeIndex semanticTypeScope(semanticTypes);
  symbols.getSymbolTable(module);
  module->walk<WalkOrder::PreOrder>([&](Operation *operation) {
    if (auto names = sim::get<sim::metadata::InferredWait>(operation)) {
      for (auto name : names.getAsRange<sim::WaitNameAttr>()) {
        auto spec = sim::lookupWaitUse(name.getUse().getValue());
        if (spec && spec->requiresSite && !histories.count(name.getSite()))
          histories[name.getSite()] = std::make_unique<HistorySite>();
      }
      if (isa<ir::SVAssignmentExpressionOp>(operation))
        if (auto paths = sim::get<sim::metadata::CalleeReadCaptures>(operation))
          for (auto path : paths.getAsRange<ArrayAttr>())
            for (Attribute step : path)
              if (auto index = dyn_cast<ArrayAttr>(step))
                for (auto item : index)
                  if (auto id = dyn_cast<IntegerAttr>(item))
                    receiverIndices.try_emplace(id, nullptr);
    }
    // Only variables named at @* need owner notifications. A task ref
    // can denote any such variable, including one in another frame.
    if (isa<ir::SVImplicitEventControlOp>(operation)) {
      auto names = sim::get<sim::metadata::InferredWait>(operation);
      auto fn = operation->getParentOfType<sim::SimFuncOp>();
      if (fn && names && !names.empty()) {
        hasImplicitEvent = true;
        if (auto bindings = sim::get<sim::metadata::Bindings>(fn)) {
          llvm::StringSet<> watchedPaths;
          for (auto name : names.getAsRange<sim::WaitNameAttr>())
            watchedPaths.insert(name.getRoot().getValue());
          for (Attribute attr : bindings) {
            if (!watchedPaths.contains(sim::getUnitBindingPath(attr)))
              continue;
            if (auto desc = dyn_cast<sim::DescriptorBindingAttr>(attr))
              implicitEventStorage.insert(desc.getDescriptor());
            if (auto arg = dyn_cast<sim::ArgumentBindingAttr>(attr)) {
              auto n = arg.getArgument();
              if (auto id = fn.getArgAttrOfType<IntegerAttr>(
                      n, sim::metadata::DescriptorId::getNameStr()))
                implicitEventStorage.insert(id.getUInt());
              else if (isa<sim::RefType, sim::ArgumentRefType>(
                           fn.getArgument(n).getType()))
                waitsThroughArgument = true;
            }
          }
        }
      }
    }
    if (auto call = dyn_cast<ir::SVCallExpressionOp>(operation)) {
      suspendsProcesses |= call.getCalleeName() == "suspend";
      turnsMonitorOff |= call.getCalleeName() == "$monitoroff";
    }
    if (auto design = dyn_cast<sim::SimDesignOp>(operation)) {
      symbols.getSymbolTable(design);
      if (auto names = sim::get<sim::metadata::UnknownBitReferences>(design)) {
        unionsShareUnknownBits = true;
        for (auto name : names.getAsRange<StringAttr>())
          unknownBitReferences.insert(name);
      }
      designs.try_emplace(design, std::make_unique<Design>(design));
    }
    if (auto statement = dyn_cast<sim::SimStatementDeclOp>(operation))
      if (auto owner = statement.getCodeUnitId())
        vpiStatements[statement->getParentOp()].try_emplace(
            statement.getId(),
            VPIStatement{*owner, statement.getIsScope().value_or(false)});
    if (auto scope = dyn_cast<sim::SimScopeDeclOp>(operation)) {
      auto design = dyn_cast<sim::SimDesignOp>(scope->getParentOp());
      auto hierarchy = scope.getHierarchicalName();
      auto coverageID = scope.getCoverageId();
      if (design && hierarchy && coverageID &&
          (scope.getId() == 0 || scope.getDefinitionName()))
        coverageInstances[design].try_emplace(*hierarchy, *coverageID);
    }
    if (auto member = dyn_cast<ir::SVMemberAccessExpressionOp>(operation)) {
      auto children = getChildren(member);
      if (children.size() != 1)
        return WalkResult::advance();
      // A covergroup item has no value type and no aggregate members;
      // normalizing it would diagnose the receiver of its option access.
      auto baseType =
          children.front()->getAttrOfType<TypeAttr>("semantic_type");
      if (!baseType || isa<ir::VoidType>(baseType.getValue()))
        return WalkResult::advance();
      auto normalized = queryNormalizedSemanticType(children.front());
      if (failed(normalized) || !sim::isAggregateType(*normalized))
        return WalkResult::advance();
      Type type = *normalized;
      auto [entry, inserted] = aggregateMembers.try_emplace(type);
      if (!inserted)
        return WalkResult::advance();
      if (auto choice = dyn_cast<sim::UnpackedUnionType>(type))
        unionsShareUnknownBits |=
            !choice.getIsTagged() && sim::containsFourStateLeaf(choice) &&
            llvm::any_of(choice.getFields().getAsRange<sim::FieldAttr>(),
                         [](sim::FieldAttr field) {
                           return hasTwoStateBits(field.getType());
                         });
      auto owner = describeContainerElement(type, member.getLoc());
      if (failed(owner))
        return WalkResult::advance();
      entry->second.owner = *owner;
      for (unsigned index = 0; index < sim::getAggregateNumElements(type);
           ++index) {
        Type child = sim::getAggregateElementType(type, index);
        auto [element, fresh] = memberElements.try_emplace(child);
        if (fresh) {
          auto descriptor = describeContainerElement(child, member.getLoc());
          if (failed(descriptor))
            break;
          element->second =
              std::make_unique<ContainerElementDescriptor>(*descriptor);
        }
        if (!element->second)
          break;
        auto slice = sim::getAggregateProvenanceSubelement(type, index);
        if (!slice)
          break;
        entry->second.members.push_back({slice->first, element->second.get()});
      }
    }
    if (auto group = dyn_cast<ir::SVCovergroupTypeOp>(operation)) {
      auto entry = covergroups.try_emplace(group.getSemanticType(), operation);
      if (!entry.second)
        entry.first->second = nullptr; // Ambiguous identities never alias.
      auto nameEntry =
          covergroupsByName.try_emplace(group.getSymName(), operation);
      if (!nameEntry.second)
        nameEntry.first->second = nullptr;
      if (auto base = cov::get<cov::BaseGroup>(group))
        derivedCovergroups[base.getValue()].push_back(operation);
    }
    return WalkResult::advance();
  });
  if (!receiverIndices.empty())
    module->walk([&](Operation *index) {
      if (index->hasTrait<OpTrait::SemanticExpressionNode>()) {
        auto id = index->getAttrOfType<IntegerAttr>("node_id");
        auto found = receiverIndices.find(id);
        if (found != receiverIndices.end() && !found->second) {
          found->second = index->clone();
          indexExpressions.push_back(found->second);
        }
      }
    });
}

const UnitLoweringInputs::AggregateMembers *
UnitLoweringInputs::getAggregateMembers(Type type) const {
  auto found = aggregateMembers.find(type);
  return found == aggregateMembers.end() ? nullptr : &found->second;
}

const UnitLoweringInputs::Callable *
UnitLoweringInputs::Design::getCallable(FlatSymbolRefAttr symbol) const {
  auto found = callables.find(symbol.getAttr());
  return found == callables.end() ? nullptr : &found->second;
}

Operation *UnitLoweringInputs::getCovergroup(Type handle) const {
  auto found = covergroups.find(handle);
  return found == covergroups.end() ? nullptr : found->second;
}

Operation *UnitLoweringInputs::getCovergroup(StringRef symbolName) const {
  return covergroupsByName.lookup(symbolName);
}

ArrayRef<Operation *>
UnitLoweringInputs::getDerivedCovergroups(Type baseHandle) const {
  auto found = derivedCovergroups.find(baseHandle);
  if (found == derivedCovergroups.end())
    return {};
  return found->second;
}

std::optional<uint64_t>
UnitLoweringInputs::getCoverageInstanceID(sim::SimDesignOp design,
                                          StringRef hierarchy) const {
  auto found = coverageInstances.find(design);
  if (found == coverageInstances.end())
    return std::nullopt;
  auto instance = found->second.find(hierarchy);
  if (instance == found->second.end())
    return std::nullopt;
  return instance->second;
}

} // namespace simlowering

namespace {

class TalosSimPrepareUnitLoweringPass
    : public impl::TalosSimPrepareUnitLoweringPassBase<
          TalosSimPrepareUnitLoweringPass> {
public:
  void runOnOperation() override {
    auto &inputs = getAnalysis<simlowering::UnitLoweringInputs>();
    // The VPI binding verifier can follow lexical owners through design
    // declarations. Check these while we still own the whole module.
    for (auto design : getOperation().getOps<sim::SimDesignOp>())
      for (auto function : inputs.getDesign(design).functions)
        if (!sim::has<sim::metadata::Lowered>(function) &&
            function.getEntryKind() != sim::EntryKind::RootInitializer &&
            !function.getBody().empty() &&
            failed(sim::verifyUnitBindings(function, inputs.getSymbolTables())))
          return signalPassFailure();
    markAllAnalysesPreserved();
  }
};

class TalosSimMergeUnitOutlinesPass
    : public impl::TalosSimMergeUnitOutlinesPassBase<
          TalosSimMergeUnitOutlinesPass> {
public:
  void runOnOperation() override {
    auto inputs = getCachedParentAnalysis<simlowering::UnitLoweringInputs>(
        getOperation()->getParentOfType<ModuleOp>());
    if (!inputs) {
      getOperation().emitError("missing talos-sim-prepare-unit-lowering");
      return signalPassFailure();
    }
    inputs->get().mergeOutlines(getOperation());
    sim::remove<sim::metadata::UnknownBitReferences>(getOperation());
  }
};

} // namespace
} // namespace talos
