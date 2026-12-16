//===- UnitLoweringInputs.cpp - Parallel lowering inputs
//-------------------===//

#include "UnitLoweringInputs.h"
#include "Detail.h"
#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/Support/MathExtras.h"

#include "mlir/IR/BuiltinOps.h"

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

void UnitOutlines::publish(sim::SimFuncOp anchor) {
  auto &ops = anchor->getBlock()->getOperations();
  if (before)
    ops.splice(anchor->getIterator(), before->getOperations());
  if (after)
    ops.splice(std::next(anchor->getIterator()), after->getOperations());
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
      if (auto name = scope.getHierarchicalNameAttr())
        scopes.try_emplace(name, Scope{scope.getId(), !scope.getParent(),
                                       scope->getAttrOfType<IntegerAttr>(
                                           "dpi_unit_femtoseconds"),
                                       scope->getAttrOfType<IntegerAttr>(
                                           "dpi_precision_femtoseconds")});
    } else if (auto storage = dyn_cast<sim::SimStorageDeclOp>(op)) {
      storageTypes.try_emplace(storage.getId(), storage.getType());
      if (sim::has<sim::metadata::VirtualInterfaceMember>(storage))
        addInterfaceMember(op);
    } else if (isa<sim::SimNetDeclOp, sim::SimDriverDeclOp>(op)) {
      if (sim::has<sim::metadata::VirtualInterfaceMember>(&op))
        addInterfaceMember(op);
    } else if (auto function = dyn_cast<sim::SimFuncOp>(op)) {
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
      if (auto field = dyn_cast<sim::SimClassFieldDeclOp>(copy))
        fields.push_back(field);
    }
  }
  outputs.resize(functions.size());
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
  result->body.takeBody(function.getBody());
  result->visibility = function.getSymVisibilityAttr();
  SymbolTable::setSymbolVisibility(function, SymbolTable::Visibility::Private);
  design.outputs[ordinal] = std::move(result);
}

void UnitLoweringInputs::mergeOutlines(sim::SimDesignOp design) {
  Design &snapshot = *designs.find(design)->second;
#ifndef NDEBUG
  assert(llvm::equal(snapshot.originalOrder,
                     llvm::map_range(design.getBody().front(),
                                     [](Operation &op) { return &op; })) &&
         "a unit worker changed the shared design block");
#endif
  for (auto [function, result] :
       llvm::zip_equal(snapshot.functions, snapshot.outputs)) {
    if (!result)
      continue;
    result->outlines.publish(function);
    function.getBody().takeBody(result->body);
    if (result->visibility)
      function.setSymVisibilityAttr(result->visibility);
    else
      function.removeSymVisibilityAttr();
    result.reset();
  }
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
    if (auto design = dyn_cast<sim::SimDesignOp>(operation)) {
      symbols.getSymbolTable(design);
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
      auto normalized = getNormalizedSemanticType(children.front());
      if (failed(normalized) || !sim::isAggregateType(*normalized))
        return WalkResult::advance();
      Type type = *normalized;
      auto [entry, inserted] = aggregateMembers.try_emplace(type);
      if (!inserted)
        return WalkResult::advance();
      auto owner = describeContainerElement(type, member.getLoc());
      if (failed(owner))
        return WalkResult::advance();
      entry->second.owner = *owner;
      uint64_t next = 0;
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
        uint64_t offset = 0;
        auto record = dyn_cast<sim::UnpackedStructType>(type);
        auto unionType = dyn_cast<sim::UnpackedUnionType>(type);
        if (record || (unionType && unionType.getIsTagged())) {
          Attribute layoutAttr = record ? record.getLayout() : Attribute{};
          if (auto layout =
                  dyn_cast_or_null<sim::StorageLayoutAttr>(layoutAttr)) {
            offset = layout.getOffsets()[index] * 8;
          } else {
            auto alignment = sim::getProvenanceAlignment(child);
            if (!alignment || !*alignment ||
                next > UINT64_MAX - (*alignment - 1))
              break;
            offset = llvm::alignTo(next, *alignment);
            uint64_t span = element->second->bitWidth
                                ? element->second->bitWidth
                                : element->second->valueSize * 8;
            if (auto tagged = dyn_cast<sim::UnpackedUnionType>(child);
                tagged && tagged.getIsTagged()) {
              uint64_t tagBits = llvm::Log2_64_Ceil(
                  uint64_t{sim::getAggregateNumElements(child)} + 1);
              if (span > UINT64_MAX - tagBits)
                break;
              span += tagBits;
            }
            if (span > UINT64_MAX - offset)
              break;
            next = offset + span;
          }
        } else {
          // Packed fields carry their offset; unpacked unions overlap.
          auto slice = sim::getAggregateProvenanceSubelement(type, index);
          if (!slice)
            break;
          offset = slice->first;
        }
        entry->second.members.push_back({offset, element->second.get()});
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
  }
};

} // namespace
} // namespace talos
