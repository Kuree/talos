//===- UnitLoweringInputs.cpp - Parallel lowering inputs
//-------------------===//

#include "UnitLoweringInputs.h"
#include "Detail.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/Support/MathExtras.h"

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

void UnitOutlines::publish(sim::SimFuncOp anchor) {
  auto &ops = anchor->getBlock()->getOperations();
  if (before)
    ops.splice(anchor->getIterator(), before->getOperations());
  if (after)
    ops.splice(std::next(anchor->getIterator()), after->getOperations());
}

bool onlyTarget(Operation *op, bool includeActuals) {
  while (auto *parent = op->getParentOp()) {
    auto *outer = parent->getParentOp();
    if (auto assign = dyn_cast<ir::SVAssignmentExpressionOp>(parent)) {
      auto children = getChildren(assign);
      size_t target = assign.getHasTimingControl() ? 1 : 0;
      return children.size() > target && children[target] == op &&
             (!includeActuals ||
              !isa_and_nonnull<ir::SVCallExpressionOp>(outer)) &&
             (!assign.getOperatorKind() ||
              isa_and_nonnull<ir::SVExpressionStatementOp>(outer));
    }
    if (auto unary = dyn_cast<ir::SVUnaryExpressionOp>(parent)) {
      using Kind = ir::SVUnaryOperator;
      Kind kind = unary.getOperatorKind();
      return isa_and_nonnull<ir::SVExpressionStatementOp>(outer) &&
             (kind == Kind::Preincrement || kind == Kind::Postincrement ||
              kind == Kind::Predecrement || kind == Kind::Postdecrement);
    }
    if (!isa<ir::SVConcatenationExpressionOp>(parent) &&
        (!isa<ir::SVMemberAccessExpressionOp, ir::SVElementSelectExpressionOp,
              ir::SVRangeSelectExpressionOp>(parent) ||
         getChildren(parent).front() != op))
      break;
    op = parent;
  }
  return false;
}

namespace {
using Design = UnitLoweringInputs::Design;

static std::string readName(Operation *op) {
  auto name = op->getAttrOfType<StringAttr>("referenced_path");
  StringRef leaf = name ? name.getValue().rsplit('.').second : StringRef{};
  if (leaf.empty() && name)
    leaf = name.getValue();
  if (leaf.contains("::"))
    leaf = leaf.rsplit("::").second;
  auto children = getChildren(op);
  // An item of a modport expression has the name of the port (25.5.4).
  if (!children.empty() &&
      isa<ir::SVEmptyArgumentExpressionOp>(children.front()) &&
      isa<ir::SVMemberAccessExpressionOp, ir::SVCallExpressionOp>(op))
    for (Operation *access = op->getParentOp(); access;
         access = access->getParentOp())
      if (isModportAccess(access))
        return readName(access);
  if (auto call = dyn_cast<ir::SVCallExpressionOp>(op)) {
    StringRef args = call.getArgumentCount() ? "(...)" : "()";
    std::string method = (call.getCalleeName() + args).str();
    if (call.getHasThisClass() && !children.empty())
      return readName(children.front()) + "." + method;
    return method;
  }
  if (isa<ir::SVElementSelectExpressionOp>(op) && children.size() == 2)
    return readName(children[0]) + "[" + readName(children[1]) + "]";
  if (isa<ir::SVMemberAccessExpressionOp>(op) && !children.empty()) {
    if (auto port = op->getAttrOfType<StringAttr>(modportPortNameAttrName))
      leaf = port.getValue();
    else if (auto member = op->getAttrOfType<StringAttr>("member_name"))
      leaf = member.getValue();
    std::string base = readName(children.front());
    if (auto block = op->getAttrOfType<StringAttr>("virtual_interface_clocking_block"))
      base += "." + block.getValue().str();
    return base + "." + leaf.str();
  }
  if (isa<ir::SVConversionExpressionOp>(op) && children.size() == 1)
    return readName(children.front());
  if (isa<ir::SVConditionalExpressionOp>(op) && children.size() == 3)
    return "(" + readName(children[0]) + " ? " + readName(children[1]) + " : " +
           readName(children[2]) + ")";
  if (auto spelling = getConstantSpelling(op))
    return spelling->str();
  return leaf.empty() ? "..." : leaf.str();
}

static bool omittedRead(Operation *op) {
  if (isa<ir::SVNamedValueExpressionOp, ir::SVHierarchicalValueExpressionOp>(
          op)) {
    auto type = op->getAttrOfType<TypeAttr>("semantic_type");
    return type && isa<ir::ChandleType>(type.getValue()) && !onlyTarget(op);
  }
  auto call = dyn_cast<ir::SVCallExpressionOp>(op);
  if (call ? (!call.getHasThisClass() ||
              sim::has<sim::metadata::StaticClassReceiver>(op))
           : (!isa<ir::SVMemberAccessExpressionOp>(op) ||
              sim::has<sim::metadata::StaticClassProperty>(op)))
    return false;
  auto children = getChildren(op);
  if (children.empty())
    return false;
  Operation *base = children.front();
  auto type = base->getAttrOfType<TypeAttr>("semantic_type");
  if (!type || (!isa<ir::VirtualInterfaceType>(type.getValue()) &&
                !isClassReceiver(base)))
    return false;
  if (auto name = dyn_cast<ir::SVNamedValueExpressionOp>(base))
    if (name.getReferencedPath().ends_with(".this") ||
        name.getReferencedPath().ends_with("::this"))
      return false;
  return !onlyTarget(op);
}

} // namespace

// Follow ordinary functions in source order for always_comb and always_latch.
// Keep the source location and spelling, since the workers lower the functions
// independently. A task and an @* contribute only their arguments (9.2.2.2.1,
// 9.4.2.2).
void Design::collectOmissions() {
  Design &design = *this;
  llvm::DenseSet<Location> controls;
  auto check = [&](Operation *control, Operation *body, bool follow) {
    llvm::SmallPtrSet<Operation *, 8> visited;
    auto first = [&](auto &&self, Operation *op) -> Operation * {
      if (op->getName().getStringRef().starts_with("talos.sv.timing.") ||
          sim::has<sim::metadata::RandomConstraintBlock>(op) ||
          isConstantSizeQueryCall(op))
        return nullptr;
      if (omittedRead(op))
        return op;
      auto children = getChildren(op);
      for (auto [i, child] : llvm::enumerate(children)) {
        if ((i && isa<ir::SVImmediateAssertionStatementOp>(op)) ||
            (!i && isa<ir::SVWaitStatementOp>(op)))
          continue;
        if (Operation *read = self(self, child))
          return read;
      }
      if (follow && isa<ir::SVCallExpressionOp>(op) &&
          !sim::has<sim::metadata::ClassInstance>(op) &&
          !sim::has<sim::metadata::IsTask>(op)) {
        auto callee = sim::get<sim::metadata::Callee>(op);
        if (auto *signature = callee ? design.getCallable(callee) : nullptr) {
          auto function = design.functions[signature->ordinal];
          if (visited.insert(function).second)
            return self(self, function);
        }
      }
      return nullptr;
    };
    if (Operation *read = first(first, body))
      if (controls.insert(getSemanticLocation(control)).second)
        design.omittedReads.try_emplace(
            control,
            Design::OmittedRead{getSemanticLocation(read), readName(read)});
  };
  for (sim::SimFuncOp fn : design.functions) {
    if (fn.getEntryKind() == sim::EntryKind::AlwaysComb ||
        fn.getEntryKind() == sim::EntryKind::AlwaysLatch)
      check(fn, fn, true);
    else
      fn.walk([&](ir::SVImplicitEventControlOp control) {
        if (auto *body = control->getNextNode())
          check(control, body, false);
      });
  }
}

void UnitLoweringInputs::Design::warnOmittedRead(Operation *control,
                                                 StringRef kind,
                                                 bool empty) const {
  auto found = omittedReads.find(control);
  if (found == omittedReads.end() || std::exchange(found->second.warned, true))
    return;
  auto warning = emitWarning(found->second.location);
  if (!empty)
    warning << kind << " does";
  else if (kind == "@*")
    warning << "this block never runs, because it does";
  else
    warning << "this " << kind << " runs only once, because it does";
  warning << " not react to changes of '" << found->second.name << "'";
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

  // Compute transitive real-bit observation (IEEE 1800-2023 6.12, 20.5) before
  // parallel unit lowering mutates function bodies. Only functions and tasks
  // can be invoked as callees.
  llvm::DenseMap<StringAttr, SmallVector<StringAttr, 2>> reverseCallers;
  SmallVector<StringAttr, 8> worklist;
  SmallVector<StringAttr, 4> virtualCallers;
  for (sim::SimFuncOp function : functions) {
    sim::EntryKind kind = function.getEntryKind();
    if (kind != sim::EntryKind::Function && kind != sim::EntryKind::Task)
      continue;
    StringAttr callerName = function.getSymNameAttr();
    bool direct = false;
    function.walk([&](semantic::SVCallExpressionOp call) {
      if (call.getIsSystemCall()) {
        StringRef name = call.getCalleeName();
        if (name == "$realtobits" || name == "$shortrealtobits")
          direct = true;
        return;
      }
      if (dpi::has<dpi::ImportId>(call)) {
        direct = true;
        return;
      }
      if (sim::has<sim::metadata::ClassVirtual>(call))
        virtualCallers.push_back(callerName);
      if (auto callee = sim::get<sim::metadata::Callee>(call))
        reverseCallers[callee.getAttr()].push_back(callerName);
      if (auto vcallees =
              sim::get<sim::metadata::VirtualInterfaceCallees>(call))
        for (auto vc : vcallees.getAsRange<sim::VirtualInterfaceCalleeAttr>())
          reverseCallers[vc.getCallee().getAttr()].push_back(callerName);
    });
    if (direct) {
      auto it = callables.find(callerName);
      if (it != callables.end() && !it->second.observesRealBits) {
        it->second.observesRealBits = true;
        worklist.push_back(callerName);
      }
    }
  }
  if (!worklist.empty()) {
    auto drainWorklist = [&] {
      while (!worklist.empty()) {
        StringAttr callee = worklist.pop_back_val();
        auto found = reverseCallers.find(callee);
        if (found == reverseCallers.end())
          continue;
        for (StringAttr caller : found->second) {
          auto it = callables.find(caller);
          if (it != callables.end() && !it->second.observesRealBits) {
            it->second.observesRealBits = true;
            worklist.push_back(caller);
          }
        }
      }
    };
    drainWorklist();
    for (Operation &op : declarations) {
      auto method = dyn_cast<sim::SimClassMethodDeclOp>(op);
      if (!method || !method.getIsVirtual())
        continue;
      auto impl = method.getImplementationAttr();
      if (!impl)
        continue;
      auto it = callables.find(impl.getAttr());
      if (it != callables.end() && it->second.observesRealBits) {
        anyVirtualMethodObservesRealBits = true;
        break;
      }
    }
    if (anyVirtualMethodObservesRealBits) {
      for (StringAttr caller : virtualCallers) {
        auto it = callables.find(caller);
        if (it != callables.end() && !it->second.observesRealBits) {
          it->second.observesRealBits = true;
          worklist.push_back(caller);
        }
      }
      drainWorklist();
    }
  }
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
  bool omitsReads = false;
  module->walk<WalkOrder::PreOrder>([&](Operation *operation) {
    omitsReads = omitsReads || omittedRead(operation);
    // A wait can refer to any storage captured by its enclosing unit.
    // A ref argument may name a part of any variable (13.5.2).
    if (isa<ir::SVImplicitEventControlOp>(operation)) {
      hasImplicitEvent = true;
      if (auto fn = operation->getParentOfType<sim::SimFuncOp>()) {
        if (auto bindings = sim::get<sim::metadata::Bindings>(fn))
          for (Attribute attr : bindings)
            if (auto desc = dyn_cast<sim::DescriptorBindingAttr>(attr))
              implicitEventStorage.insert(desc.getDescriptor());
        for (auto arg : fn.getArguments()) {
          if (isa<sim::ArgumentRefType>(arg.getType()))
            waitsThroughArgument = true;
          if (auto id = fn.getArgAttrOfType<IntegerAttr>(
                  arg.getArgNumber(),
                  sim::metadata::DescriptorId::getNameStr()))
            implicitEventStorage.insert(id.getUInt());
          else if (isa<sim::RefType>(arg.getType()))
            waitsThroughArgument = true;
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
  if (omitsReads)
    for (auto &design : designs)
      design.second->collectOmissions();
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

static void materializeSampledCallStubs(sim::SimDesignOp design) {
  SmallVector<sim::SimFuncOp> stubs;
  for (auto fn : design.getOps<sim::SimFuncOp>())
    if (sim::has<sim::metadata::SampledCallTarget>(fn))
      stubs.push_back(fn);
  if (stubs.empty())
    return;

  SymbolTable symTable(design);
  llvm::DenseMap<std::pair<StringAttr, ArrayAttr>, FlatSymbolRefAttr>
      materialized;
  for (sim::SimFuncOp stub : stubs) {
    auto target = sim::get<sim::metadata::SampledCallTarget>(stub);
    auto reads = sim::get<sim::metadata::SampledCallReads>(stub);
    if (target && reads)
      materialized.try_emplace({target.getAttr(), reads},
                               FlatSymbolRefAttr::get(stub.getSymNameAttr()));
  }

  auto usesBoundDescriptor = [&](sim::SimFuncOp fn,
                                 const llvm::DenseMap<uint64_t, Value> &storages,
                                 const llvm::DenseMap<uint64_t, Value> &nets) {
    llvm::DenseSet<Operation *> visited;
    SmallVector<sim::SimFuncOp> worklist{fn};
    while (!worklist.empty()) {
      sim::SimFuncOp cur = worklist.pop_back_val();
      if (!visited.insert(cur).second || cur.getBody().empty())
        continue;
      for (BlockArgument arg : cur.getBody().front().getArguments()) {
        DictionaryAttr attrs = cur.getArgAttrDict(arg.getArgNumber());
        if (!attrs)
          continue;
        auto kind = dyn_cast_or_null<sim::CaptureKindAttr>(
            attrs.get(sim::metadata::CaptureKind::getNameStr()));
        auto id = attrs.getAs<IntegerAttr>(
            sim::metadata::DescriptorId::getNameStr());
        if (!kind || !id)
          continue;
        uint64_t descID = id.getValue().getZExtValue();
        if (kind.getValue() == sim::CaptureKind::Storage &&
            storages.contains(descID))
          return true;
        if (kind.getValue() == sim::CaptureKind::Net && nets.contains(descID))
          return true;
      }
      bool found = false;
      cur.walk([&](Operation *op) {
        if (auto st = dyn_cast<sim::SimContextStorageOp>(op);
            st && storages.contains(st.getId())) {
          found = true;
          return WalkResult::interrupt();
        }
        if (auto net = dyn_cast<sim::SimContextNetOp>(op);
            net && nets.contains(net.getId())) {
          found = true;
          return WalkResult::interrupt();
        }
        if (auto call = dyn_cast<sim::SimCallOp>(op))
          if (auto callee =
                  symTable.lookup<sim::SimFuncOp>(call.getCalleeAttr().getAttr()))
            worklist.push_back(callee);
        return WalkResult::advance();
      });
      if (found)
        return true;
    }
    return false;
  };

  auto rewriteBody = [&](auto &&self, sim::SimFuncOp stub,
                         sim::SimFuncOp target, ArrayAttr reads) -> void {
    IRMapping mapping;
    target.getBody().cloneInto(&stub.getBody(), mapping);
    Block &entry = stub.getBody().front();
    Location loc = stub.getLoc();

    llvm::DenseMap<uint64_t, Value> boundStorages;
    llvm::DenseMap<uint64_t, Value> boundNets;
    SmallVector<Value> extraArgs;
    llvm::DenseMap<uint64_t, Value> selected;
    OpBuilder setup = OpBuilder::atBlockBegin(&entry);
    for (Attribute entryAttr : reads) {
      auto dict = cast<DictionaryAttr>(entryAttr);
      uint64_t id = dict.getAs<IntegerAttr>("id").getValue().getZExtValue();
      bool isNet = dict.getAs<BoolAttr>("is_net").getValue();
      Type elemType = cast<TypeAttr>(dict.get("type")).getValue();
      BlockArgument arg = entry.addArgument(elemType, loc);
      extraArgs.push_back(arg);
      // The call only uses these constant projections. Give it a private
      // variable with the selected elements populated from their histories.
      if (auto indices = dict.getAs<DenseI64ArrayAttr>("indices")) {
        auto [it, fresh] = selected.try_emplace(id);
        if (fresh) {
          Type type = dict.getAs<TypeAttr>("root_type").getValue();
          Value initial = simlowering::createDefaultValue(setup, loc, type);
          it->second = sim::SimRefAllocOp::create(
              setup, loc, sim::RefType::get(setup.getContext(), type), initial);
          boundStorages.try_emplace(id, it->second);
        }
        Value part = sim::SimRefSubelementOp::create(
            setup, loc, sim::RefType::get(setup.getContext(), elemType),
            it->second, indices);
        sim::SimRefStoreOp::create(setup, loc, arg, part);
        continue;
      }
      if (isNet)
        boundNets[id] = arg;
      else
        boundStorages[id] = arg;
    }

    llvm::DenseMap<uint64_t, Value> localRefs;
    auto getLocalRef = [&](uint64_t id, Type refType, Value initialVal) -> Value {
      auto [it, inserted] = localRefs.try_emplace(id, Value{});
      if (inserted) {
        OpBuilder entryBuilder = OpBuilder::atBlockBegin(&entry);
        it->second =
            sim::SimRefAllocOp::create(entryBuilder, loc, refType, initialVal)
                .getResult();
      }
      return it->second;
    };

    auto replaceStorageHandle = [&](uint64_t id, Value handle,
                                    Value replacementVal, bool eraseHandle) {
      bool loadsOnly = llvm::all_of(handle.getUsers(), [](Operation *user) {
        return isa<sim::SimRefLoadOp>(user);
      });
      if (isa<sim::RefType>(replacementVal.getType())) {
        handle.replaceAllUsesWith(replacementVal);
      } else if (loadsOnly) {
        for (Operation *user : llvm::make_early_inc_range(handle.getUsers())) {
          user->getResult(0).replaceAllUsesWith(replacementVal);
          user->erase();
        }
      } else {
        Value localRef = getLocalRef(id, handle.getType(), replacementVal);
        handle.replaceAllUsesWith(localRef);
      }
      if (eraseHandle && handle.use_empty())
        if (Operation *def = handle.getDefiningOp())
          def->erase();
    };

    auto replaceNetHandle = [&](Value handle, Value replacementVal,
                                bool eraseHandle) {
      for (Operation *user : llvm::make_early_inc_range(handle.getUsers())) {
        if (auto read = dyn_cast<sim::SimNetReadOp>(user)) {
          read.replaceAllUsesWith(replacementVal);
          read.erase();
        } else if (auto extract = dyn_cast<sim::SimNetExtractOp>(user)) {
          uint64_t lowBit = extract.getLowBit();
          for (Operation *subUser :
               llvm::make_early_inc_range(extract.getResult().getUsers())) {
            auto subRead = dyn_cast<sim::SimNetReadOp>(subUser);
            if (!subRead)
              continue;
            OpBuilder b(subRead);
            Value extracted;
            if (isa<sim::LogicType>(replacementVal.getType())) {
              extracted = sim::SimLogicExtractOp::create(
                  b, subRead.getLoc(), subRead.getType(), replacementVal,
                  lowBit);
            } else if (auto intType =
                           dyn_cast<IntegerType>(replacementVal.getType())) {
              Value shifted = replacementVal;
              if (lowBit != 0) {
                Value shiftAmt = arith::ConstantOp::create(
                    b, subRead.getLoc(), intType,
                    b.getIntegerAttr(intType, lowBit));
                shifted = arith::ShRUIOp::create(b, subRead.getLoc(),
                                                 replacementVal, shiftAmt);
              }
              extracted = shifted.getType() == subRead.getType()
                              ? shifted
                              : Value(arith::TruncIOp::create(
                                    b, subRead.getLoc(), subRead.getType(),
                                    shifted));
            }
            if (extracted) {
              subRead.replaceAllUsesWith(extracted);
              subRead.erase();
            }
          }
          if (extract.use_empty())
            extract.erase();
        }
      }
      if (eraseHandle && handle.use_empty())
        if (Operation *def = handle.getDefiningOp())
          def->erase();
    };

    // Replace captured original arguments that refer to bound descriptors.
    unsigned originalArgCount = target.getNumArguments();
    for (unsigned idx = 0; idx < originalArgCount; ++idx) {
      DictionaryAttr attrs = target.getArgAttrDict(idx);
      if (!attrs)
        continue;
      auto kind = dyn_cast_or_null<sim::CaptureKindAttr>(
          attrs.get(sim::metadata::CaptureKind::getNameStr()));
      auto id = attrs.getAs<IntegerAttr>(
          sim::metadata::DescriptorId::getNameStr());
      if (!kind || !id)
        continue;
      uint64_t descID = id.getValue().getZExtValue();
      if (kind.getValue() == sim::CaptureKind::Storage) {
        if (Value val = boundStorages.lookup(descID))
          replaceStorageHandle(descID, entry.getArgument(idx), val,
                               /*eraseHandle=*/false);
      } else if (kind.getValue() == sim::CaptureKind::Net) {
        if (Value val = boundNets.lookup(descID))
          replaceNetHandle(entry.getArgument(idx), val, /*eraseHandle=*/false);
      }
    }

    SmallVector<sim::SimContextStorageOp> ctxStorages;
    SmallVector<sim::SimContextNetOp> ctxNets;
    SmallVector<sim::SimCallOp> nestedCalls;
    stub.walk([&](Operation *op) {
      if (auto st = dyn_cast<sim::SimContextStorageOp>(op);
          st && boundStorages.contains(st.getId()))
        ctxStorages.push_back(st);
      else if (auto net = dyn_cast<sim::SimContextNetOp>(op);
               net && boundNets.contains(net.getId()))
        ctxNets.push_back(net);
      else if (auto call = dyn_cast<sim::SimCallOp>(op))
        nestedCalls.push_back(call);
    });
    for (sim::SimContextStorageOp st : ctxStorages)
      replaceStorageHandle(st.getId(), st.getResult(),
                           boundStorages.lookup(st.getId()),
                           /*eraseHandle=*/true);
    for (sim::SimContextNetOp net : ctxNets)
      replaceNetHandle(net.getResult(), boundNets.lookup(net.getId()),
                       /*eraseHandle=*/true);

    // Specialize any transitive direct callees that also read bound descriptors.
    for (sim::SimCallOp call : nestedCalls) {
      auto calleeFn =
          symTable.lookup<sim::SimFuncOp>(call.getCalleeAttr().getAttr());
      if (!calleeFn || calleeFn.getBody().empty() ||
          !usesBoundDescriptor(calleeFn, boundStorages, boundNets))
        continue;
      auto key = std::make_pair(calleeFn.getSymNameAttr(), reads);
      FlatSymbolRefAttr specializedSym = materialized.lookup(key);
      if (!specializedSym) {
        OpBuilder b(stub);
        b.setInsertionPointAfter(stub);
        SmallVector<Type> inputs(calleeFn.getArgumentTypes());
        SmallVector<DictionaryAttr> argAttrs;
        for (unsigned i = 0; i < calleeFn.getNumArguments(); ++i)
          argAttrs.push_back(calleeFn.getArgAttrDict(i)
                                 ? calleeFn.getArgAttrDict(i)
                                 : b.getDictionaryAttr({}));
        for (Value extra : extraArgs) {
          inputs.push_back(extra.getType());
          argAttrs.push_back(
              simlowering::captureMetadata(b, sim::CaptureKind::Value));
        }
        std::string childName =
            (stub.getSymName() + "." + calleeFn.getSymName()).str();
        unsigned suffix = 0;
        while (symTable.lookup(childName))
          childName = (stub.getSymName() + "." + calleeFn.getSymName() + "." +
                       Twine(++suffix))
                          .str();
        uint64_t childCodeUnitID = simlowering::stableCodeUnitID(
            (Twine("$sampled_call_fn|") + childName).str());
        sim::SimCodeUnitDeclOp::create(
            b, calleeFn.getLoc(), childCodeUnitID, uint64_t{0},
            sim::EntryKind::Function, b.getStringAttr(childName),
            b.getStringAttr("sampled call"), b.getUnitAttr());
        SmallVector<NamedAttribute> attrs{
            b.getNamedAttr("internal", b.getUnitAttr()),
            b.getNamedAttr("code_unit_id",
                           b.getI64IntegerAttr(childCodeUnitID)),
            b.getNamedAttr("home_region",
                           sim::EventRegionAttr::get(b.getContext(),
                                                     sim::EventRegion::Active)),
            b.getNamedAttr("domain",
                           sim::ExecutionDomainAttr::get(
                               b.getContext(), sim::ExecutionDomain::Design)),
            sim::named<sim::metadata::HierarchicalName>(
                b.getStringAttr(childName)),
        };
        if (sim::has<sim::metadata::VoidFunction>(calleeFn))
          attrs.push_back(
              sim::named<sim::metadata::VoidFunction>(b.getUnitAttr()));
        sim::SimFuncOp child = sim::SimFuncOp::create(
            b, calleeFn.getLoc(), childName,
            FunctionType::get(b.getContext(), inputs,
                              calleeFn.getResultTypes()),
            sim::EntryKind::Function, attrs, argAttrs);
        SymbolTable::setSymbolVisibility(child,
                                         SymbolTable::Visibility::Private);
        child.getBody().getBlocks().clear();
        sim::mark<sim::metadata::Lowered>(child);
        symTable.insert(child);
        specializedSym = FlatSymbolRefAttr::get(child.getSymNameAttr());
        materialized[key] = specializedSym;
        self(self, child, calleeFn, reads);
      }
      SmallVector<Value> newOperands(call.getOperands());
      llvm::append_range(newOperands, extraArgs);
      OpBuilder b(call);
      auto updated = sim::SimCallOp::create(
          b, call.getLoc(), call.getResultTypes(), specializedSym, newOperands,
          call.getArgAttrsAttr(), call.getResAttrsAttr());
      call.replaceAllUsesWith(updated.getResults());
      call.erase();
    }

    sim::remove<sim::metadata::SampledCallTarget>(stub);
    sim::remove<sim::metadata::SampledCallReads>(stub);
  };

  for (sim::SimFuncOp stub : stubs) {
    auto targetSym = sim::get<sim::metadata::SampledCallTarget>(stub);
    auto reads = sim::get<sim::metadata::SampledCallReads>(stub);
    if (!targetSym || !reads)
      continue;
    auto targetFn = symTable.lookup<sim::SimFuncOp>(targetSym.getAttr());
    if (!targetFn || targetFn.getBody().empty())
      continue;
    rewriteBody(rewriteBody, stub, targetFn, reads);
  }
}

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
    materializeSampledCallStubs(getOperation());
  }
};

} // namespace
} // namespace talos
