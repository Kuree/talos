#include "talos/Dialect/Schedule/ScheduleFields.h"
//===- PrepareUnits.cpp - Simulation code-unit planning -------------------===//

#include "PrepareDeclarations.h"
#include "PrepareExpressions.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "UnitLoweringInputs.h"
#include "talos/Dialect/NamedProcess.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/UPF/UPFOps.h"

#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/Support/FormatVariadic.h"

#include <functional>
#include <set>

using namespace mlir;

namespace talos::simlowering {

static bool isAddressableTimingExpression(Operation *op) {
  // A clocking variable reads the value its clocking block sampled, not
  // storage (IEEE 1800-2023 14.13).
  if (op->hasAttr(clockingVariableAttrName) ||
      op->hasAttr("virtual_interface_clocking"))
    return false;
  if (isa<semantic::SVNamedValueExpressionOp,
          semantic::SVHierarchicalValueExpressionOp>(op))
    return true;
  if (isa<semantic::SVMemberAccessExpressionOp>(op)) {
    SmallVector<Operation *> children = getChildren(op);
    return !children.empty() && isAddressableTimingExpression(children.front());
  }
  if (!isa<semantic::SVElementSelectExpressionOp,
           semantic::SVRangeSelectExpressionOp>(op))
    return false;
  SmallVector<Operation *> children = getChildren(op);
  size_t expected = isa<semantic::SVElementSelectExpressionOp>(op) ? 2u : 3u;
  if (children.size() != expected ||
      !isAddressableTimingExpression(children.front()))
    return false;
  return llvm::all_of(
      ArrayRef<Operation *>(children).drop_front(), [](Operation *index) {
        return isa<semantic::SVIntegerLiteralOp,
                   semantic::SVUnbasedUnsizedIntegerLiteralOp>(index);
      });
}

static FailureOr<sim::EntryKind> getEntryKind(Operation *op) {
  if (isa<semantic::SVSystemTimingCheckSymbolOp>(op) &&
      sim::has<sim::metadata::BasicTimingCheck>(op))
    return sim::EntryKind::Always;
  if (sim::has<sim::metadata::SequenceEndpointEvent>(op))
    return sim::EntryKind::Always;
  if (isa<semantic::SVClockingBlockSymbolOp>(op) &&
      (op->hasAttr(clockingEventMonitorRequiredAttrName) ||
       op->hasAttr(clockingEventListAttrName)))
    return sim::EntryKind::Always;
  if (isa<semantic::SVVariableSymbolOp>(op))
    return sim::EntryKind::Function;
  if (auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(op);
      property &&
      property.getLifetime() == semantic::SVVariableLifetime::Static)
    return sim::EntryKind::Function;
  if (isa<semantic::SVNetSymbolOp>(op))
    return sim::EntryKind::Continuous;
  if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(op)) {
    if (connection.getDirection() == semantic::SVArgumentDirection::Out)
      return sim::EntryKind::PortOutput;
    if (connection.getDirection() == semantic::SVArgumentDirection::In) {
      if (connection.getProvenance() ==
              semantic::SVPortConnectionKind::Default ||
          connection.getActualIsConstant())
        return sim::EntryKind::PortInitialize;
      return sim::EntryKind::PortInput;
    }
    emitError(getSemanticLocation(op))
        << "non-static inout and ref port connections cannot be spawned";
    return failure();
  }
  if (isa<semantic::SVContinuousAssignSymbolOp,
          semantic::SVPrimitiveInstanceSymbolOp>(op))
    return sim::EntryKind::Continuous;
  if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(op))
    return !subroutine.getIsDpiImport().value_or(false) &&
                   subroutine.getSubroutineKind() ==
                       semantic::SVSubroutineKind::Task
               ? sim::EntryKind::Task
               : sim::EntryKind::Function;
  switch (cast<semantic::SVProceduralBlockSymbolOp>(op).getProcedureKind()) {
  case semantic::SVProceduralBlockKind::Initial:
    return sim::EntryKind::Initial;
  case semantic::SVProceduralBlockKind::Final:
    return sim::EntryKind::Final;
  case semantic::SVProceduralBlockKind::Always:
    return sim::EntryKind::Always;
  case semantic::SVProceduralBlockKind::AlwaysComb:
    return sim::EntryKind::AlwaysComb;
  case semantic::SVProceduralBlockKind::AlwaysLatch:
    return sim::EntryKind::AlwaysLatch;
  case semantic::SVProceduralBlockKind::AlwaysFF:
    return sim::EntryKind::AlwaysFF;
  }
  emitError(getSemanticLocation(op)) << "unknown procedural block kind";
  return failure();
}

static std::string getCodeUnitHierarchy(Operation *op) {
  if (isa<semantic::SVSystemTimingCheckSymbolOp>(op)) {
    auto nodeID = op->getAttrOfType<IntegerAttr>("node_id");
    return (getHierarchyName(op) + ".$timing_check_" +
            Twine(nodeID.getValue().getZExtValue()))
        .str();
  }
  if (sim::has<sim::metadata::SequenceEndpointEvent>(op))
    return (getHierarchyName(op) + ".$sequence_endpoint").str();
  if (isa<semantic::SVClockingBlockSymbolOp>(op) &&
      (op->hasAttr(clockingEventMonitorRequiredAttrName) ||
       op->hasAttr(clockingEventListAttrName)))
    return (getHierarchyName(op) + ".$event_monitor").str();
  if (isa<semantic::SVVariableSymbolOp, semantic::SVClassPropertySymbolOp>(op))
    return (getHierarchyName(op) + ".$static_initializer").str();
  if (isa<semantic::SVNetSymbolOp>(op))
    return (getHierarchyName(op) + ".$net_initializer").str();
  if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(op)) {
    Operation *instance = connection->getParentOp();
    return (getHierarchyName(instance) + ".$port_connection_" +
            Twine(connection.getFormalOrdinal()))
        .str();
  }
  StringRef lexical = getHierarchyName(op);
  if (isa<semantic::SVSubroutineSymbolOp>(op))
    return lexical.str();
  auto nodeID = op->getAttrOfType<IntegerAttr>("node_id");
  return (lexical + ".$code_unit_" + Twine(nodeID.getValue().getZExtValue()))
      .str();
}

Operation *PreparedUnits::resolveDirectCallee(
    semantic::SVCallExpressionOp call,
    const llvm::StringMap<Operation *> &symbols) const {
  auto resolveExtern = [&](Operation *source) {
    if (externCalleeTargets.empty())
      return source;
    auto target = externCalleeTargets.find(source);
    return target == externCalleeTargets.end() ? source : target->second;
  };
  // Prefer the elaborator's symbol identity. Paths can differ in spelling for
  // defaulted constructors and out-of-block class methods.
  if (SymbolRefAttr reference = call.getReferencedSymbolAttr()) {
    auto symbol = symbols.find(reference.getLeafReference());
    if (symbol != symbols.end()) {
      Operation *source = resolveExtern(symbol->second);
      if (directCalleeNames.count(source))
        return source;
    }
  }
  if (std::optional<StringRef> path = call.getReferencedPath()) {
    auto source = directCalleeSources.find(*path);
    if (source != directCalleeSources.end()) {
      Operation *target = resolveExtern(source->second);
      if (directCalleeNames.count(target))
        return target;
    }
  }
  return nullptr;
}

SmallVector<const PreparedVirtualInterfaceCallee *>
PreparedUnits::resolveVirtualInterfaceCallees(
    semantic::SVCallExpressionOp call) const {
  SmallVector<Operation *> children = getChildren(call);
  if (!call.getHasThisClass() || children.empty())
    return {};
  auto typeAttr = children.front()->getAttrOfType<TypeAttr>("semantic_type");
  auto interface =
      typeAttr ? dyn_cast<semantic::VirtualInterfaceType>(typeAttr.getValue())
               : semantic::VirtualInterfaceType{};
  if (!interface)
    return {};
  SymbolRefAttr identity = interface.getInterfaceName();
  if (auto receiverMembers =
          sim::get<sim::metadata::VirtualInterfaceReceiverMembers>(call);
      receiverMembers && !receiverMembers.empty())
    identity = cast<sim::VirtualInterfaceMemberAttr>(
                   receiverMembers[receiverMembers.size() - 1])
                   .getInterface();
  StringRef selectedModport = interface.getModport().getValue();
  // IEEE 1800-2023 25.9: compatibility depends on the exact nominal type
  // and parameters, not on the top-level instance containing the caller.
  auto methodCandidates =
      virtualInterfaceCalleeIndex.find(getVirtualInterfaceCalleeMember(call));
  if (methodCandidates == virtualInterfaceCalleeIndex.end())
    return {};
  auto identityCandidates = methodCandidates->second.find(identity);
  if (identityCandidates == methodCandidates->second.end())
    return {};
  const SmallVector<unsigned> *candidateIndices = &identityCandidates->second;
  SmallVector<const PreparedVirtualInterfaceCallee *> result;
  for (unsigned index : *candidateIndices) {
    const PreparedVirtualInterfaceCallee &candidate =
        virtualInterfaceCallees[index];
    // An import modport consumes either an ordinary interface method or an
    // extern implemented by a provider's export modport. An export access can
    // only name the latter.
    bool selected = selectedModport.empty() ||
                    call->hasAttr("virtual_interface_call_import") ||
                    (candidate.externExport &&
                     call->hasAttr("virtual_interface_call_export"));
    if (selected)
      result.push_back(&candidate);
  }
  return result;
}

static LogicalResult validateBackgroundFunctionCallers(
    const PreparedUnits &result,
    const llvm::StringMap<Operation *> &semanticSymbols) {
  // IEEE 1800-2023 13.4.4: background work requires a thread created by
  // initial/always or its fork. Use Slang's override identities, including
  // out-of-block prototypes, so a pure virtual base cannot hide that effect.
  llvm::DenseMap<Operation *, SmallVector<Operation *>> overrides,
      virtualTargets;
  auto resolveOverride = [&](SymbolRefAttr symbol) -> Operation * {
    auto found = semanticSymbols.find(symbol.getLeafReference());
    if (found == semanticSymbols.end())
      return nullptr;
    Operation *source = found->second;
    if (auto external = result.externCalleeTargets.find(source);
        external != result.externCalleeTargets.end())
      source = external->second;
    if (isa<semantic::SVMethodPrototypeSymbolOp>(source))
      for (auto *child : getChildren(source))
        if (isa<semantic::SVSubroutineSymbolOp>(child))
          return child;
    return source;
  };
  for (const PreparedUnit &unit : result.units)
    if (auto method = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source)) {
      auto overridden = method.getOverrideSymbol();
      if (!overridden)
        if (auto prototype =
                method->getParentOfType<semantic::SVMethodPrototypeSymbolOp>())
          overridden = prototype.getOverrideSymbol();
      if (overridden)
        if (auto *base = resolveOverride(*overridden))
          overrides[base].push_back(method);
    }
  struct CallSite {
    Operation *call;
    Operation *caller;
    SmallVector<Operation *> targets;
    bool procedural;
  };
  SmallVector<CallSite> calls;
  llvm::DenseMap<Operation *, SmallVector<Operation *>> callers;
  // Slang keeps instance-property initializers on declarations and may omit
  // constructor calls for implicit new/super.new. Model each class's complete
  // construction as a synthetic effect node, without treating ordinary method
  // bodies as property initialization or rejecting the property definition.
  SmallVector<PreparedUnit> analysisUnits(result.units);
  llvm::StringMap<semantic::SVClassTypeOp> classes;
  for (const auto &entry : semanticSymbols)
    if (auto type = dyn_cast<semantic::SVClassTypeOp>(entry.second))
      if (auto handle =
              dyn_cast<semantic::ClassHandleType>(type.getSemanticType()))
        classes.try_emplace(handle.getClassName().getLeafReference(), type);
  llvm::DenseSet<Operation *> properties;
  for (const auto &entry : classes) {
    auto type = entry.second;
    if (auto base = type.getBaseClass())
      if (auto handle = dyn_cast<semantic::ClassHandleType>(*base))
        if (auto parent =
                classes.lookup(handle.getClassName().getLeafReference()))
          callers[parent].push_back(type);
    for (auto *child : getChildren(type)) {
      if (auto method = getClassMethod(child);
          method && method.getIsConstructor().value_or(false))
        callers[method].push_back(type);
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(child);
      if (!property ||
          property.getLifetime() == semantic::SVVariableLifetime::Static ||
          getChildren(property).empty())
        continue;
      callers[property].push_back(type);
      properties.insert(property);
      analysisUnits.push_back(
          {property, 0, sim::EntryKind::Function, {}, {}, {}});
    }
  }
  auto constructedClass = [&](semantic::SVNewClassExpressionOp construct) {
    std::optional<Type> type;
    if (construct.getIsSuperClass()) {
      if (auto owner = construct->getParentOfType<semantic::SVClassTypeOp>())
        type = owner.getBaseClass();
    } else if (auto attr = construct->getAttrOfType<TypeAttr>("semantic_type"))
      type = attr.getValue();
    auto handle = type ? dyn_cast<semantic::ClassHandleType>(*type)
                       : semantic::ClassHandleType{};
    return handle ? classes.lookup(handle.getClassName().getLeafReference())
                  : semantic::SVClassTypeOp{};
  };
  llvm::DenseSet<Operation *> requiresProcess;
  llvm::DenseSet<Operation *> potentialDispatch;
  SmallVector<Operation *> work;
  uint64_t dispatchWork = 0;
  for (const PreparedUnit &unit : analysisUnits) {
    bool subroutine = isa<semantic::SVSubroutineSymbolOp>(unit.source);
    bool procedural = subroutine || properties.contains(unit.source) ||
                      unit.entryKind == sim::EntryKind::Initial ||
                      unit.entryKind == sim::EntryKind::Always ||
                      unit.entryKind == sim::EntryKind::AlwaysComb ||
                      unit.entryKind == sim::EntryKind::AlwaysFF ||
                      unit.entryKind == sim::EntryKind::AlwaysLatch ||
                      unit.entryKind == sim::EntryKind::Fork;
    WalkResult valid = unit.source->walk([&](Operation *op) {
      if (subroutine) {
        auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(op);
        auto trigger = dyn_cast<semantic::SVEventTriggerStatementOp>(op);
        auto block = dyn_cast<semantic::SVBlockStatementOp>(op);
        if ((assignment && assignment.getAssignmentKind() ==
                               semantic::SVAssignmentKind::Nonblocking) ||
            (trigger && trigger.getIsNonblocking()) ||
            (block &&
             block.getBlockKind() == semantic::SVStatementBlockKind::JoinNone))
          if (requiresProcess.insert(unit.source).second)
            work.push_back(unit.source);
      }
      if (auto construct = dyn_cast<semantic::SVNewClassExpressionOp>(op))
        if (auto type = constructedClass(construct)) {
          callers[type].push_back(unit.source);
          calls.push_back({construct, unit.source, {type}, procedural});
        }
      auto call = dyn_cast<semantic::SVCallExpressionOp>(op);
      if (!call || call.getIsSystemCall())
        return WalkResult::advance();
      SmallVector<Operation *> targets;
      if (auto *target = result.resolveDirectCallee(call, semanticSymbols)) {
        auto method = dyn_cast<semantic::SVSubroutineSymbolOp>(target);
        if (method && method.getIsVirtual().value_or(false) &&
            !(call.getIsSuperClass() && !call.getHasThisClass())) {
          potentialDispatch.insert(unit.source);
          auto known = virtualTargets.find(target);
          if (known == virtualTargets.end()) {
            SmallVector<Operation *> pending{target}, implementations;
            llvm::DenseSet<Operation *> seen;
            while (!pending.empty()) {
              auto *implementation = pending.pop_back_val();
              if (!seen.insert(implementation).second)
                continue;
              if (++dispatchWork > (1u << 20)) {
                emitError(getSemanticLocation(call))
                    << "function background dispatch analysis exceeds "
                       "supported work";
                return WalkResult::interrupt();
              }
              implementations.push_back(implementation);
              llvm::append_range(pending, overrides[implementation]);
            }
            known =
                virtualTargets.try_emplace(target, std::move(implementations))
                    .first;
          }
          targets = known->second;
        } else
          targets.push_back(target);
      }
      for (auto *candidate : result.resolveVirtualInterfaceCallees(call)) {
        potentialDispatch.insert(unit.source);
        targets.push_back(candidate->source);
      }
      dispatchWork += targets.size();
      if (dispatchWork > (1u << 20)) {
        emitError(getSemanticLocation(call))
            << "function background dispatch analysis exceeds supported work";
        return WalkResult::interrupt();
      }
      for (auto *target : targets)
        callers[target].push_back(unit.source);
      calls.push_back({call, unit.source, std::move(targets), procedural});
      return WalkResult::advance();
    });
    if (valid.wasInterrupted())
      return failure();
  }
  while (!work.empty()) {
    auto *target = work.pop_back_val();
    for (auto *caller : callers[target])
      if ((isa<semantic::SVSubroutineSymbolOp, semantic::SVClassTypeOp>(
               caller) ||
           properties.contains(caller)) &&
          requiresProcess.insert(caller).second)
        work.push_back(caller);
  }
  // Override-family effects are conservative until the receiver's allocation
  // is proved. Propagate that uncertainty through helper/construction closures
  // and diagnose an unsupported proof, rather than an actual LRM violation.
  llvm::append_range(work, potentialDispatch);
  while (!work.empty()) {
    auto *target = work.pop_back_val();
    for (auto *caller : callers[target])
      if (potentialDispatch.insert(caller).second)
        work.push_back(caller);
  }
  for (auto &site : calls)
    if (!site.procedural && llvm::any_of(site.targets, [&](Operation *target) {
          return requiresProcess.contains(target);
        })) {
      if (potentialDispatch.contains(site.caller)) {
        emitError(getSemanticLocation(site.call))
            << "nonprocedural call with potential background dispatch is not "
               "implemented; exact virtual receiver analysis is required "
               "(IEEE 1800-2023 13.4.4)";
        return failure();
      }
      emitError(getSemanticLocation(site.call))
          << "function scheduling background work requires an initial, always "
             "or fork thread (IEEE 1800-2023 13.4.4)";
      return failure();
    }
  return success();
}

/// Whether a $monitor argument of this type, which is no scalar, is watched by
/// comparing it with a copy of the displayed value.
static bool comparesWithDisplayed(Type type) {
  if (isa<sim::StringType, sim::ClassHandleType, FloatType, sim::EventType,
          sim::ChandleType, sim::VirtualInterfaceType, sim::ProcessType,
          sim::SemaphoreType, sim::MailboxType, sim::CovergroupHandleType>(
          type) ||
      sim::getPackedScalarType(type))
    return true;
  if (auto array = dyn_cast<sim::DynamicArrayType>(type))
    return comparesWithDisplayed(array.getElementType());
  if (auto queue = dyn_cast<sim::QueueType>(type))
    return comparesWithDisplayed(queue.getElementType());
  if (auto array = dyn_cast<sim::AssocArrayType>(type))
    return comparesWithDisplayed(array.getElementType());
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType,
           sim::UnpackedUnionType>(type))
    return false;
  unsigned count = sim::getAggregateNumElements(type);
  if (isa<sim::UnpackedArrayType>(type))
    count = std::min(count, 1u);
  for (unsigned index = 0; index != count; ++index)
    if (!comparesWithDisplayed(sim::getAggregateElementType(type, index)))
      return false;
  return true;
}

static SmallVector<Operation *>
getRandSequenceProductions(semantic::SVRandSequenceStatementOp statement,
                           const llvm::StringMap<Operation *> &symbols) {
  SmallVector<Operation *> productions;
  auto first = statement->getAttrOfType<SymbolRefAttr>("first_production");
  if (Operation *production =
          first ? symbols.lookup(first.getLeafReference()) : nullptr)
    for (Operation *sibling : getChildren(production->getParentOp()))
      if (isa<semantic::SVRandSeqProductionSymbolOp>(sibling))
        productions.push_back(sibling);
  return productions;
}

// A single named delay can be read in place on either a data or control
// transition (28.16). A parameter already contributes constant ticks.
// An automatic function whose entire body returns the same signal without
// conversion or arguments has exactly that read and no other effect (13.4).
static Operation *
directMosDelay(Operation *delay, const PreparedUnits &units,
               const llvm::StringMap<Operation *> &symbols,
               const llvm::StringMap<DescriptorInfo> &descriptors) {
  auto expressions = getChildren(delay);
  if (expressions.size() != 1)
    return nullptr;
  Operation *source = expressions.front();
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(source)) {
    if (call.getIsSystemCall() || call.getHasThisClass() ||
        !getChildren(call).empty())
      return nullptr;
    auto callee = dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
        units.resolveDirectCallee(call, symbols));
    if (!callee ||
        callee.getDefaultLifetime() !=
            semantic::SVVariableLifetime::Automatic ||
        callee.getIsDpiImport().value_or(false))
      return nullptr;
    auto body = getChildren(callee);
    llvm::erase_if(body, [](Operation *op) {
      auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op);
      return variable && variable.getIsCompilerGenerated() &&
             getChildren(op).empty();
    });
    if (body.size() != 1 || !isa<semantic::SVReturnStatementOp>(body.front()))
      return nullptr;
    auto result = getChildren(body.front());
    if (result.size() != 1 || result.front()->getAttr("semantic_type") !=
                                  source->getAttr("semantic_type"))
      return nullptr;
    source = result.front();
  }
  if (!isa<semantic::SVNamedValueExpressionOp,
           semantic::SVHierarchicalValueExpressionOp>(source) ||
      !isAddressableTimingExpression(source))
    return nullptr;
  auto binding = getBindingReference(source);
  auto found = binding ? descriptors.find(binding->path) : descriptors.end();
  if (found == descriptors.end())
    return nullptr;
  const auto &signal = found->second;
  if ((signal.kind != DescriptorInfo::Kind::Storage &&
       signal.kind != DescriptorInfo::Kind::Net) ||
      (signal.rootType && signal.rootType != signal.type) ||
      signal.viewOffset || signal.packedViewOffset || !signal.viewIndices.empty() ||
      (!sim::getPackedWidth(signal.type) && !signal.type.isF32() &&
       !signal.type.isF64()))
    return nullptr;
  return source;
}

FailureOr<PreparedUnits> materializeCodeUnitDeclarations(
    ModuleOp module, semantic::SVRootSymbolOp semanticRoot,
    ArrayRef<Operation *> sourceUnits,
    const llvm::StringMap<Operation *> &semanticSymbols,
    const PreparedScopeDeclarations &scopes, OpBuilder &builder,
    const llvm::StringMap<DescriptorInfo> &descriptors,
    llvm::function_ref<bool(Operation *)> valueDeterminesStrength) {
  MLIRContext *context = builder.getContext();
  bool invalid = false;
  bool powerIntent = hasPowerIntent(module);
  PreparedUnits result;
  SymbolTableCollection processSymbols;
  result.units.reserve(sourceUnits.size());
  llvm::DenseMap<uint64_t, Operation *> codeUnitIDs;
  SmallVector<semantic::SVSubroutineSymbolOp> interfaceExterns;

  for (auto [index, source] : llvm::enumerate(sourceUnits)) {
    if (auto exported =
            source->getAttrOfType<StringAttr>("dpi_export_c_identifier")) {
      auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(source);
      if (!subroutine || exported.getValue().empty()) {
        emitError(getSemanticLocation(source))
            << "DPI export is missing its resolved function and C identifier";
        invalid = true;
        continue;
      }
    }
    FailureOr<sim::EntryKind> entryKind = getEntryKind(source);
    if (failed(entryKind)) {
      invalid = true;
      continue;
    }
    if ((*entryKind == sim::EntryKind::Function ||
         *entryKind == sim::EntryKind::Task) &&
        !isa<semantic::SVVariableSymbolOp, semantic::SVClassPropertySymbolOp>(
            source)) {
      auto subroutine = cast<semantic::SVSubroutineSymbolOp>(source);
      bool dpiImport = subroutine.getIsDpiImport().value_or(false);
      if (*entryKind == sim::EntryKind::Function && !dpiImport &&
          subroutine.getSubroutineKind() !=
              semantic::SVSubroutineKind::Function) {
        emitError(getSemanticLocation(source))
            << "only static zero-time SystemVerilog functions are supported";
        invalid = true;
        continue;
      }
      if (dpiImport && !subroutine.getDpiCIdentifierAttr()) {
        emitError(getSemanticLocation(source))
            << "DPI import is missing its resolved C identifier";
        invalid = true;
        continue;
      }
      bool hasTiming = false;
      source->walk<WalkOrder::PreOrder>([&](Operation *nested) {
        if (auto block = dyn_cast<semantic::SVBlockStatementOp>(nested);
            block && block.getBlockKind() !=
                         semantic::SVStatementBlockKind::Sequential) {
          // IEEE 1800 permits fork...join_none in a function because the
          // function itself returns without blocking. Its branches become
          // independent fork code units below, so their timing controls do
          // not make the enclosing function a suspending code unit.
          if (block.getBlockKind() == semantic::SVStatementBlockKind::JoinNone)
            return WalkResult::skip();

          // fork...join and fork...join_any block the caller and therefore
          // remain illegal in a zero-time function even if a particular set
          // of branches happens to complete in the current time slot.
          hasTiming = true;
          return WalkResult::skip();
        }
        if (isa<semantic::SVDelayControlOp, semantic::SVSignalEventControlOp,
                semantic::SVEventListControlOp>(nested)) {
          // IEEE 1800-2023 13.4.4 permits nonblocking assignments and event
          // triggers in functions: their intra-assignment controls schedule
          // background work without suspending the calling function.
          Operation *parent = nested->getParentOp();
          // Clocking events on sampled value functions ($past/$rose/...) are
          // non-blocking sampling clocks, not procedural waits (16.9.3).
          if (isa_and_nonnull<semantic::SVClockingEventExpressionOp,
                              semantic::SVCallExpressionOp>(parent))
            return WalkResult::skip();
          if (auto assignment =
                  dyn_cast<semantic::SVAssignmentExpressionOp>(parent);
              assignment && assignment.getHasTimingControl() &&
              assignment.getAssignmentKind() ==
                  semantic::SVAssignmentKind::Nonblocking)
            return WalkResult::skip();
          if (auto trigger =
                  dyn_cast<semantic::SVEventTriggerStatementOp>(parent);
              trigger && trigger.getHasTimingControl() &&
              trigger.getIsNonblocking())
            return WalkResult::skip();
          hasTiming = true;
        }
        return hasTiming ? WalkResult::interrupt() : WalkResult::advance();
      });
      if (*entryKind == sim::EntryKind::Function && !dpiImport && hasTiming) {
        emitError(getSemanticLocation(source))
            << "zero-time function contains a blocking timing control";
        invalid = true;
        continue;
      }
    }
    std::string symbol = llvm::formatv("unit_{0}", index).str();
    StringRef hierarchy = isa<semantic::SVPortConnectionOp>(source)
                              ? getHierarchyName(source->getParentOp())
                              : getHierarchyName(source);
    if (hierarchy.empty()) {
      emitError(getSemanticLocation(source))
          << "code unit has no elaborated hierarchical name";
      invalid = true;
      continue;
    }
    std::string codeUnitHierarchy = getCodeUnitHierarchy(source);
    uint64_t id = stableCodeUnitID(codeUnitHierarchy);
    // A class prototype has the same lexical name in different parameter
    // specializations (25.9). Keep that name for VPI and distinguish the
    // code units by the elaborated class symbol.
    if (auto owner = source->getParentOfType<semantic::SVClassTypeOp>();
        owner && isCompileTimeOnlyInstanceMember(owner->getParentOp()))
      id = stableCodeUnitID((Twine(codeUnitHierarchy) + ".$" +
                             SymbolTable::getSymbolName(owner).getValue())
                                .str());
    auto [collision, inserted] = codeUnitIDs.try_emplace(id, source);
    if (!inserted) {
      emitError(getSemanticLocation(source))
          << "stable code-unit ID collision for '" << codeUnitHierarchy << "'";
      emitRemark(getSemanticLocation(collision->second))
          << "colliding code unit is here";
      invalid = true;
      continue;
    }
    result.units.push_back({source,
                            id,
                            *entryKind,
                            symbol,
                            std::move(codeUnitHierarchy),
                            {},
                            ObserverResult::None});
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(source)) {
      if (subroutine.getIsInterfaceExtern().value_or(false))
        interfaceExterns.push_back(subroutine);
      // Only the interface's own members participate in virtual-interface
      // dispatch; methods of a nested class have a different receiver ABI.
      if (auto body = getInterfaceMemberOwner(subroutine);
          body && !subroutine.getIsInterfaceExtern().value_or(false))
        result.virtualInterfaceCallees.push_back(
            {source, source,
             body->getAttrOfType<SymbolRefAttr>("virtual_interface_identity"),
             getInstanceMemberPath(subroutine).str(), false});
    }
    if (!isa<semantic::SVPortConnectionOp, semantic::SVVariableSymbolOp,
             semantic::SVNetSymbolOp, semantic::SVClassPropertySymbolOp,
             semantic::SVSequenceSymbolOp, semantic::SVClockingBlockSymbolOp>(
            source)) {
      result.directCalleeSources[hierarchy] = source;
      result.directCalleeNames[source] = symbol;
    }
  }

  struct SubroutineABI {
    semantic::SVSubroutineKind kind;
    FunctionType signature;
    SmallVector<semantic::SVArgumentDirection> directions;
  };
  auto getSubroutineABI = [context](semantic::SVSubroutineSymbolOp subroutine)
      -> FailureOr<SubroutineABI> {
    std::optional<Type> type = subroutine.getSemanticType();
    auto subroutineType = type ? dyn_cast<semantic::SubroutineType>(*type)
                               : semantic::SubroutineType{};
    auto signature = subroutineType
                         ? dyn_cast<FunctionType>(subroutineType.getSignature())
                         : FunctionType{};
    if (!signature) {
      emitError(getSemanticLocation(subroutine))
          << "subroutine has no resolved function signature";
      return failure();
    }
    SmallVector<Type> inputs;
    SmallVector<Type> results;
    inputs.reserve(signature.getNumInputs());
    results.reserve(signature.getNumResults());
    auto normalize = [&](Type source) -> FailureOr<Type> {
      if (isa<semantic::VoidType>(source))
        return source;
      return normalizeSemanticType(source, getSemanticLocation(subroutine),
                                   subroutine);
    };
    for (Type source : signature.getInputs()) {
      FailureOr<Type> normalized = normalize(source);
      if (failed(normalized))
        return failure();
      inputs.push_back(*normalized);
    }
    for (Type source : signature.getResults()) {
      FailureOr<Type> normalized = normalize(source);
      if (failed(normalized))
        return failure();
      results.push_back(*normalized);
    }
    SmallVector<semantic::SVArgumentDirection> directions;
    for (Operation *child : getChildren(subroutine))
      if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
        directions.push_back(formal.getDirection());
    if (directions.size() != inputs.size()) {
      emitError(getSemanticLocation(subroutine))
          << "subroutine signature and formal inventory disagree";
      return failure();
    }
    return SubroutineABI{subroutine.getSubroutineKind(),
                         FunctionType::get(context, inputs, results),
                         std::move(directions)};
  };
  auto compatibleABI = [](const SubroutineABI &lhs, const SubroutineABI &rhs) {
    return lhs.kind == rhs.kind && lhs.signature == rhs.signature &&
           lhs.directions == rhs.directions;
  };

  auto resolveExternImplementation =
      [&](semantic::SVMethodPrototypeSymbolOp prototype,
          semantic::SVSubroutineSymbolOp stub, Attribute symbolAttr,
          Attribute pathAttr) -> FailureOr<semantic::SVSubroutineSymbolOp> {
    auto implementationRef = dyn_cast<SymbolRefAttr>(symbolAttr);
    auto implementationPath = dyn_cast<StringAttr>(pathAttr);
    auto implementation =
        implementationRef
            ? semanticSymbols.find(implementationRef.getLeafReference())
            : semanticSymbols.end();
    auto target =
        implementation == semanticSymbols.end()
            ? semantic::SVSubroutineSymbolOp{}
            : dyn_cast<semantic::SVSubroutineSymbolOp>(implementation->second);
    auto pathTarget =
        implementationPath
            ? result.directCalleeSources.find(implementationPath.getValue())
            : result.directCalleeSources.end();
    if (!target || pathTarget == result.directCalleeSources.end() ||
        pathTarget->second != target ||
        !result.directCalleeNames.count(target)) {
      emitError(getSemanticLocation(prototype))
          << "modport-exported interface extern implementation does not "
             "resolve by matching symbol and path to one executable "
             "subroutine";
      return failure();
    }
    FailureOr<SubroutineABI> stubABI = getSubroutineABI(stub);
    FailureOr<SubroutineABI> targetABI = getSubroutineABI(target);
    if (failed(stubABI) || failed(targetABI))
      return failure();
    if (!compatibleABI(*stubABI, *targetABI)) {
      emitError(getSemanticLocation(target))
          << "modport-exported interface extern implementation has an "
             "incompatible subroutine ABI";
      emitRemark(getSemanticLocation(prototype)) << "extern prototype is here";
      return failure();
    }
    return target;
  };

  auto addExternVirtualCandidate =
      [&](semantic::SVSubroutineSymbolOp stub, Operation *source,
          semantic::SVMethodPrototypeSymbolOp prototype) -> LogicalResult {
    auto body = prototype->getParentOfType<semantic::SVInstanceBodySymbolOp>();
    auto identity =
        body ? body->getAttrOfType<SymbolRefAttr>("virtual_interface_identity")
             : SymbolRefAttr{};
    if (!identity) {
      emitError(getSemanticLocation(prototype))
          << "modport-exported interface extern has no interface identity";
      return failure();
    }
    std::string method = stub.getName().value_or("").str();
    bool duplicate =
        llvm::any_of(result.virtualInterfaceCallees,
                     [&](const PreparedVirtualInterfaceCallee &candidate) {
                       return candidate.dispatchSource == stub.getOperation() &&
                              candidate.interfaceIdentity == identity &&
                              candidate.method == method;
                     });
    if (!duplicate)
      result.virtualInterfaceCallees.push_back(PreparedVirtualInterfaceCallee{
          source, stub.getOperation(), identity, std::move(method), true});
    return success();
  };

  // A modport export provides the implementation of an interface extern from
  // the connected module. Slang freezes the exact elaborated implementation
  // inventory on the prototype. A sole ordinary extern redirects directly to
  // that code unit. A fork/join extern retains its stub as a compile-time
  // aggregator; preparation later materializes one ordinary task-call branch
  // per provider and joins those branches without runtime dispatch.
  for (semantic::SVSubroutineSymbolOp stub : interfaceExterns) {
    auto prototype = dyn_cast_or_null<semantic::SVMethodPrototypeSymbolOp>(
        stub->getParentOp());
    if (!prototype) {
      emitError(getSemanticLocation(stub))
          << "interface extern subroutine has no method prototype";
      invalid = true;
      continue;
    }
    int64_t count = prototype.getExternImplementationCount();
    ArrayAttr symbols = prototype.getExternImplementationSymbols();
    ArrayAttr paths = prototype.getExternImplementationPaths();
    bool forkJoin = prototype.getIsForkJoin().value_or(false);
    if (forkJoin) {
      if (stub.getSubroutineKind() != semantic::SVSubroutineKind::Task) {
        emitError(getSemanticLocation(prototype))
            << "only an interface extern task may use fork/join aggregation";
        invalid = true;
        continue;
      }
      if (count < 0 || !symbols || !paths ||
          static_cast<int64_t>(symbols.size()) != count ||
          static_cast<int64_t>(paths.size()) != count) {
        emitError(getSemanticLocation(prototype))
            << "modport-exported interface extern fork/join task has "
               "inconsistent implementation metadata";
        invalid = true;
        continue;
      }
      // A compile-time-only virtual-interface type inventory is not an
      // executable receiver. A real zero-provider instance remains legal and
      // receives the Clause 25.7.4 runtime-error aggregator below.
      if (count == 0 && isCompileTimeOnlyInstanceMember(stub))
        continue;
      SmallVector<Operation *> targets;
      llvm::SmallPtrSet<Operation *, 4> seenTargets;
      bool aggregationInvalid = false;
      for (int64_t index = 0; index != count; ++index) {
        FailureOr<semantic::SVSubroutineSymbolOp> target =
            resolveExternImplementation(prototype, stub, symbols[index],
                                        paths[index]);
        if (failed(target)) {
          invalid = true;
          aggregationInvalid = true;
          break;
        }
        if (!seenTargets.insert(target->getOperation()).second) {
          emitError(getSemanticLocation(prototype))
              << "modport-exported interface extern fork/join task repeats "
                 "one implementation";
          invalid = true;
          aggregationInvalid = true;
          break;
        }
        targets.push_back(target->getOperation());
      }
      if (aggregationInvalid)
        continue;
      llvm::sort(targets, [](Operation *lhs, Operation *rhs) {
        return getHierarchyName(lhs) < getHierarchyName(rhs);
      });
      result.externForkJoinTargets[stub] = std::move(targets);
      if (failed(addExternVirtualCandidate(stub, stub, prototype)))
        invalid = true;
      continue;
    }
    if (count == 0) {
      // Compile-time-only virtual-interface type inventories do not represent
      // an executable interface instance. Every real non-fork/join extern
      // must have one provider, even when no call names it.
      if (!isCompileTimeOnlyInstanceMember(stub)) {
        emitError(getSemanticLocation(prototype))
            << "modport-exported interface extern has no implementation";
        invalid = true;
      }
      continue;
    }
    if (count != 1) {
      emitError(getSemanticLocation(prototype))
          << "modport-exported interface extern has " << count
          << " implementations; exactly one is executable";
      invalid = true;
      continue;
    }
    if (!symbols || symbols.size() != 1 || !paths || paths.size() != 1) {
      emitError(getSemanticLocation(prototype))
          << "modport-exported interface extern has inconsistent "
             "implementation metadata";
      invalid = true;
      continue;
    }
    FailureOr<semantic::SVSubroutineSymbolOp> target =
        resolveExternImplementation(prototype, stub, symbols[0], paths[0]);
    if (failed(target)) {
      invalid = true;
      continue;
    }
    result.externCalleeTargets[stub] = *target;
    if (failed(addExternVirtualCandidate(stub, *target, prototype)))
      invalid = true;
  }
  for (auto [index, candidate] :
       llvm::enumerate(result.virtualInterfaceCallees)) {
    result
        .virtualInterfaceCalleeIndex[candidate.method]
                                    [candidate.interfaceIdentity]
        .push_back(index);
  }
  for (auto [index, lhsRecord] :
       llvm::enumerate(result.virtualInterfaceCallees)) {
    const SmallVector<unsigned> &candidateIndices =
        result.virtualInterfaceCalleeIndex[lhsRecord.method]
                                          [lhsRecord.interfaceIdentity];
    // Each candidate appears in exactly one group and groups retain insertion
    // order. Compare every member with the first normalized ABI once instead
    // of performing a quadratic all-pairs scan.
    if (candidateIndices.empty() || candidateIndices.front() != index)
      continue;
    auto lhs = cast<semantic::SVSubroutineSymbolOp>(lhsRecord.source);
    FailureOr<SubroutineABI> lhsABI = getSubroutineABI(lhs);
    if (failed(lhsABI)) {
      invalid = true;
      continue;
    }
    for (unsigned rhsIndex : ArrayRef(candidateIndices).drop_front()) {
      const PreparedVirtualInterfaceCallee &rhsRecord =
          result.virtualInterfaceCallees[rhsIndex];
      auto rhs = cast<semantic::SVSubroutineSymbolOp>(rhsRecord.source);
      FailureOr<SubroutineABI> rhsABI = getSubroutineABI(rhs);
      if (failed(rhsABI)) {
        invalid = true;
        continue;
      }
      if (!compatibleABI(*lhsABI, *rhsABI)) {
        emitError(getSemanticLocation(rhs))
            << "virtual-interface call candidates have incompatible "
               "subroutine ABIs";
        emitRemark(getSemanticLocation(lhs)) << "other candidate is here";
        invalid = true;
      }
    }
  }
  if (invalid)
    return failure();

  if (failed(validateBackgroundFunctionCallers(result, semanticSymbols)))
    return failure();

  struct ObserverCandidate {
    Operation *expression;
    ObserverResult result;
    std::string label;
    uint64_t parentID;
    std::string parentHierarchy;
    bool sampled = false;
  };
  SmallVector<ObserverCandidate> observerCandidates;
  // A member read through a class handle or a virtual interface also depends
  // on that receiver, which can later select another object or interface
  // instance (IEEE 1800-2023 9.4.3, 25.9). Watching only the storage selected
  // when the process suspends would miss that change. A method naming an
  // instance property without a receiver reads it through `this` (8.11).
  auto readsThroughDynamicHandle = [&](Operation *expression) {
    WalkResult result = expression->walk([&](Operation *nested) {
      if (isa<semantic::SVNamedValueExpressionOp>(nested)) {
        auto reference =
            nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        auto symbol = reference
                          ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
        auto property =
            symbol != semanticSymbols.end()
                ? dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second)
                : semantic::SVClassPropertySymbolOp{};
        // So does a ref formal of an instance method, which names its actual
        // through an argument reference (13.5.2).
        auto formal =
            symbol != semanticSymbols.end()
                ? dyn_cast<semantic::SVFormalArgumentSymbolOp>(symbol->second)
                : semantic::SVFormalArgumentSymbolOp{};
        auto method =
            formal && formal.getDirection() == semantic::SVArgumentDirection::Ref
                ? formal->getParentOfType<semantic::SVSubroutineSymbolOp>()
                : semantic::SVSubroutineSymbolOp{};
        bool instanceMethodRef = method && getOwningClass(method) &&
                                 !method.getIsStatic().value_or(false);
        return instanceMethodRef ||
                       (property && property.getLifetime() !=
                                        semantic::SVVariableLifetime::Static)
                   ? WalkResult::interrupt()
                   : WalkResult::advance();
      }
      auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(nested);
      SmallVector<Operation *> children =
          member ? getChildren(member) : SmallVector<Operation *>{};
      if (children.empty())
        return WalkResult::advance();
      FailureOr<Type> receiver = queryNormalizedSemanticType(children.front());
      return succeeded(receiver) &&
                     isa<sim::ClassHandleType, sim::VirtualInterfaceType>(
                         *receiver)
                 ? WalkResult::interrupt()
                 : WalkResult::advance();
    });
    return result.wasInterrupted();
  };
  // The value of a string parameter is known here already, so that no observer
  // samples it below.
  semanticRoot->walk([&](Operation *reference) {
    auto type = reference->getAttrOfType<TypeAttr>("semantic_type");
    if (!type || !isa<semantic::StringType>(type.getValue()) ||
        !isa<semantic::SVNamedValueExpressionOp,
             semantic::SVHierarchicalValueExpressionOp,
             semantic::SVMemberAccessExpressionOp>(reference))
      return;
    auto symbol = reference->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    if (auto parameter = symbol
                             ? dyn_cast_or_null<semantic::SVParameterSymbolOp>(
                                   semanticSymbols.lookup(
                                       symbol.getLeafReference().getValue()))
                             : semantic::SVParameterSymbolOp{})
      copyConstantSymbolValue(reference, parameter);
  });
  auto isSampledFn = [](StringRef callee) {
    return isSampledValueFunction(callee) || isGlobalSampledFunction(callee);
  };
  llvm::SmallPtrSet<Operation *, 16> sampledDynamicOutlined;
  // Whether an expression reads only static variables and nets, so that a
  // process of its own can evaluate it.
  auto readsOnlyStatics = [&](Operation *expression) {
    return !expression
                ->walk([&](Operation *nested) {
                  if (isa<semantic::SVAssertionInstanceExpressionOp>(nested) &&
                      nested->hasAttr("referenced_path"))
                    return WalkResult::skip();
                  if (isConstCast(nested) ||
                      sim::has<sim::metadata::ClassField>(nested) ||
                      nested->hasAttr("virtual_interface_clocking") ||
                      isa<semantic::SVAssignmentExpressionOp>(nested))
                    return WalkResult::interrupt();
                  auto named =
                      dyn_cast<semantic::SVNamedValueExpressionOp>(nested);
                  auto symbol =
                      named ? named.getReferencedSymbolAttr() : SymbolRefAttr{};
                  Operation *declaration =
                      symbol ? semanticSymbols.lookup(symbol.getLeafReference())
                             : nullptr;
                  if (isa_and_nonnull<semantic::SVFormalArgumentSymbolOp,
                                      semantic::SVLocalAssertionVarSymbolOp,
                                      semantic::SVAssertionPortSymbolOp>(
                          declaration))
                    return WalkResult::interrupt();
                  auto variable =
                      dyn_cast_or_null<semantic::SVVariableSymbolOp>(
                          declaration);
                  return variable && variable.getLifetime() !=
                                         semantic::SVVariableLifetime::Static
                             ? WalkResult::interrupt()
                             : WalkResult::advance();
                })
                .wasInterrupted();
  };
  // IEEE 1800-2023 16.5.1, 16.9.3: past values of event .triggered and
  // sequence .triggered/.matched are sampled in the Postponed region of the
  // prior clock tick, not in Active or Observed.
  auto isPostponedEventProperty = [](semantic::SVCallExpressionOp call) {
    if (!call.getIsBuiltinMethod() && !call.getIsSystemCall())
      return false;
    StringRef callee = call.getCalleeName();
    return callee == "triggered" || callee == "matched";
  };
  auto readsPostponedEventProperty = [&](Operation *expression) {
    return expression
        ->walk([&](semantic::SVCallExpressionOp call) {
          return isPostponedEventProperty(call) ? WalkResult::interrupt()
                                                : WalkResult::advance();
        })
        .wasInterrupted();
  };
  // IEEE 1800-2023 16.9.3: the history of an expression has its sampled value
  // at each tick of the clock, whether or not the procedure evaluates the call
  // there. Operators apply to the histories of their operands. A call may read
  // more than its arguments, and a nested history, a stream or an input of a
  // clocking block has no variable to keep, so the sampler evaluates these.
  auto needsTickEvaluation = [&](Operation *expression) {
    return expression
        ->walk([&](Operation *nested) {
          if (isa<semantic::SVStreamingConcatenationExpressionOp>(nested) ||
              nested->hasAttr(clockingVariableAttrName))
            return WalkResult::interrupt();
          auto call = dyn_cast<semantic::SVCallExpressionOp>(nested);
          if (!call)
            return WalkResult::advance();
          if (isPostponedEventProperty(call))
            return WalkResult::interrupt();
          if (call.getIsBuiltinMethod())
            return WalkResult::advance();
          return !call.getIsSystemCall() ||
                         (isSampledFn(call.getCalleeName()) &&
                          call.getCalleeName() != "$sampled")
                     ? WalkResult::interrupt()
                     : WalkResult::advance();
        })
        .wasInterrupted();
  };
  // Whether a concurrent assertion evaluates `operation` at its own ticks.
  auto isAssertionPredicate = [](Operation *operation) {
    for (Operation *child = operation, *parent = child->getParentOp(); parent;
         child = parent, parent = parent->getParentOp()) {
      auto assertion =
          dyn_cast<semantic::SVConcurrentAssertionStatementOp>(parent);
      if (!assertion)
        continue;
      SmallVector<Operation *> children = getChildren(assertion);
      size_t actions = static_cast<size_t>(assertion.getHasPassAction()) +
                       static_cast<size_t>(assertion.getHasFailAction());
      return !llvm::is_contained(
          ArrayRef<Operation *>(children).take_back(actions), child);
    }
    return false;
  };
  auto outlineSampledDynamic = [&](Operation *root, uint64_t unitID,
                                   const std::string &hierarchy,
                                   bool requireStaticOnly) {
    auto isStaticDynamicExpr = [&](Operation *expr) {
      return !expr->walk([&](Operation *sub) {
                    if (isConstCast(sub))
                      return WalkResult::interrupt();
                    if (auto nestedCall =
                            dyn_cast<semantic::SVCallExpressionOp>(sub);
                        nestedCall && nestedCall.getIsSystemCall() &&
                        isSampledFn(nestedCall.getCalleeName()))
                      return WalkResult::interrupt();
                    if (auto named =
                            dyn_cast<semantic::SVNamedValueExpressionOp>(sub)) {
                      if (named->hasAttr(clockingVariableAttrName) ||
                          named->hasAttr("virtual_interface_clocking") ||
                          sim::has<sim::metadata::ClassField>(named))
                        return WalkResult::interrupt();
                      auto ref = named.getReferencedSymbolAttr();
                      if (!ref)
                        return WalkResult::advance();
                      auto it = semanticSymbols.find(ref.getLeafReference());
                      if (it == semanticSymbols.end())
                        return WalkResult::advance();
                      if (isa<semantic::SVFormalArgumentSymbolOp,
                              semantic::SVLocalAssertionVarSymbolOp,
                              semantic::SVAssertionPortSymbolOp>(it->second))
                        return WalkResult::interrupt();
                      if (auto var = dyn_cast<semantic::SVVariableSymbolOp>(
                              it->second))
                        if (var.getLifetime() !=
                            semantic::SVVariableLifetime::Static)
                          return WalkResult::interrupt();
                    }
                    return WalkResult::advance();
                  })
                  .wasInterrupted();
    };
    root->walk<WalkOrder::PreOrder>([&](Operation *expression) {
      if (isConstCast(expression))
        return WalkResult::skip();
      if (auto disabled =
              dyn_cast<semantic::SVDisableIffAssertionExprOp>(expression)) {
        SmallVector<Operation *> operands = getChildren(disabled);
        if (operands.size() == 2)
          operands.back()->walk<WalkOrder::PreOrder>([&](Operation *inner) {
            if (isConstCast(inner))
              return WalkResult::skip();
            if (!readsDynamicContainerValue(inner))
              return WalkResult::advance();
            if (requireStaticOnly && !isStaticDynamicExpr(inner))
              return WalkResult::advance();
            if (sampledDynamicOutlined.insert(inner).second)
              observerCandidates.push_back({inner, ObserverResult::Value,
                                            "sampled_dynamic", unitID,
                                            hierarchy});
            return WalkResult::skip();
          });
        return WalkResult::skip();
      }
      if (!readsDynamicContainerValue(expression))
        return WalkResult::advance();
      if (requireStaticOnly && !isStaticDynamicExpr(expression))
        return WalkResult::advance();
      if (sampledDynamicOutlined.insert(expression).second)
        observerCandidates.push_back({expression, ObserverResult::Value,
                                      "sampled_dynamic", unitID, hierarchy});
      return WalkResult::skip();
    });
  };
  const size_t ordinaryUnitCount = result.units.size();
  for (size_t unitIndex = 0; unitIndex != ordinaryUnitCount; ++unitIndex) {
    PreparedUnit &unit = result.units[unitIndex];
    // IEEE 1800-2023 16.5.1, 16.13.6: a sequence endpoint monitor samples the
    // sequence's expressions as an assertion does, so a packed value read
    // from a dynamic container is sampled through an observer. Only the
    // expanded body is evaluated; the instance's other children are inventory.
    if (sim::has<sim::metadata::SequenceEndpointEvent>(unit.source))
      for (Operation *child : getChildren(unit.source)) {
        auto instance =
            dyn_cast<semantic::SVAssertionInstanceExpressionOp>(child);
        SmallVector<Operation *> instanceChildren =
            instance && instance.getHasExpandedBody() ? getChildren(instance)
                                                      : SmallVector<Operation *>{};
        if (instanceChildren.empty())
          continue;
        outlineSampledDynamic(instanceChildren.front(), unit.id, unit.hierarchy,
                              /*requireStaticOnly=*/false);
      }
    auto collectObservers = [&](Operation *nested) {
      if (auto override =
              dyn_cast<semantic::SVProceduralAssignStatementOp>(nested)) {
        SmallVector<Operation *> statementChildren = getChildren(override);
        auto assignment = statementChildren.size() == 1
                              ? dyn_cast<semantic::SVAssignmentExpressionOp>(
                                    statementChildren.front())
                              : semantic::SVAssignmentExpressionOp{};
        SmallVector<Operation *> assignmentChildren =
            assignment ? getChildren(assignment) : SmallVector<Operation *>{};
        if (assignmentChildren.size() != 2) {
          emitError(getSemanticLocation(override))
              << "procedural force/assign has no binary assignment expression";
          invalid = true;
          return;
        }
        FailureOr<Type> targetType =
            getNormalizedSemanticType(assignmentChildren.front());
        if (failed(targetType)) {
          invalid = true;
          return;
        }
        Type observerType = *targetType;
        if (!analysis::getSimulationStorageBitWidth(observerType)) {
          emitError(getSemanticLocation(override))
              << "procedural override target has no fixed executable value";
          invalid = true;
          return;
        }
        Operation *rhs = assignmentChildren.back();
        sim::set<sim::metadata::ObserverCoercedType>(
            rhs, TypeAttr::get(observerType));
        observerCandidates.push_back({rhs, ObserverResult::Value,
                                      "override_rhs", unit.id, unit.hierarchy});
        return;
      }
      if (auto assertion =
              dyn_cast<semantic::SVConcurrentAssertionStatementOp>(nested)) {
        SmallVector<Operation *> children = getChildren(assertion);
        if (assertion.getHasDefaultDisable() && !children.empty())
          observerCandidates.push_back({children.front(), ObserverResult::Truth,
                                        "disable", unit.id, unit.hierarchy});
        // IEEE 1800-2023 16.5.1: the Preponed snapshot holds no dynamic
        // container contents, so a packed value read from one is sampled
        // through an observer. Action blocks and disable conditions read
        // current values.
        size_t actions = static_cast<size_t>(assertion.getHasPassAction()) +
                         static_cast<size_t>(assertion.getHasFailAction());
        size_t defaultDisable =
            static_cast<size_t>(assertion.getHasDefaultDisable());
        if (children.size() < actions + defaultDisable)
          return;
        for (Operation *child : ArrayRef<Operation *>(children)
                                    .drop_front(defaultDisable)
                                    .drop_back(actions))
          outlineSampledDynamic(child, unit.id, unit.hierarchy,
                                /*requireStaticOnly=*/false);
        // Action blocks run procedurally; only $sampled/$past calls inside
        // them sample dynamic containers.
        for (Operation *action :
             ArrayRef<Operation *>(children).take_back(actions))
          action->walk([&](semantic::SVCallExpressionOp call) {
            if (!call.getIsSystemCall())
              return;
            StringRef callee = call.getCalleeName();
            if (!isSampledFn(callee))
              return;
            SmallVector<Operation *> args = getChildren(call);
            if (!args.empty())
              outlineSampledDynamic(args.front(), unit.id, unit.hierarchy,
                                    /*requireStaticOnly=*/true);
          });
        return;
      }
      if (auto disabled =
              dyn_cast<semantic::SVDisableIffAssertionExprOp>(nested)) {
        SmallVector<Operation *> children = getChildren(disabled);
        if (!children.empty())
          observerCandidates.push_back({children.front(), ObserverResult::Truth,
                                        "disable", unit.id, unit.hierarchy});
        return;
      }
      if (auto abort = dyn_cast<semantic::SVAbortAssertionExprOp>(nested)) {
        SmallVector<Operation *> children = getChildren(abort);
        if (!abort.getIsSynchronous() && !children.empty())
          observerCandidates.push_back({children.front(), ObserverResult::Truth,
                                        "abort", unit.id, unit.hierarchy});
        return;
      }
      if (auto wait = dyn_cast<semantic::SVWaitStatementOp>(nested)) {
        SmallVector<Operation *> children = getChildren(wait);
        if (children.size() == 2 &&
            (!isAddressableTimingExpression(children.front()) ||
             readsThroughDynamicHandle(children.front()) ||
             readsDynamicContainerValueWithin(children.front()) ||
             !storageDecidesTruth(children.front())))
          observerCandidates.push_back({children.front(), ObserverResult::Truth,
                                        "wait", unit.id, unit.hierarchy});
        return;
      }
      bool staticClockingVariableIff =
          nested->hasAttr(clockingVariableAttrName) &&
          nested->hasAttr(clockingEventHasIffAttrName);
      bool virtualClockingVariableIff =
          nested->hasAttr("virtual_interface_clocking") &&
          nested->hasAttr("virtual_interface_clock_event_has_iff");
      bool staticClockingSource = nested->hasAttr(clockingVariableAttrName) &&
                                  nested->hasAttr("clocking_source_expression");
      bool virtualClockingSource =
          nested->hasAttr("virtual_interface_clocking") &&
          nested->hasAttr("virtual_interface_clocking_source_expression");
      if (staticClockingVariableIff || virtualClockingVariableIff ||
          staticClockingSource || virtualClockingSource) {
        SmallVector<Operation *> children = getChildren(nested);
        bool virtualClocking =
            virtualClockingVariableIff || virtualClockingSource;
        size_t expressionOffset = virtualClocking ? 1 : 0;
        size_t sourceCount =
            static_cast<size_t>(staticClockingSource || virtualClockingSource);
        size_t iffCount = static_cast<size_t>(staticClockingVariableIff ||
                                              virtualClockingVariableIff) *
                          2;
        if (children.size() != expressionOffset + sourceCount + iffCount) {
          emitError(getSemanticLocation(nested))
              << "clocking variable has an invalid frozen source/event "
                 "expression inventory";
          invalid = true;
          return;
        }
        if (sourceCount) {
          // A dynamic container and an input of a clocking block are not in the
          // Preponed snapshot: the clocking sampler reads such a source
          // through a helper that keeps its value at the end of each time step
          // (14.13, 16.5.1). So it does for a
          // virtual interface: the evaluator is shared by the instances and
          // names no one signal of the snapshot.
          bool sampled =
              nested->hasAttr(clockingInputSkewOneStepAttrName) &&
              !virtualClockingSource &&
              !readsUnsnapshottedClockingSource(children[expressionOffset]);
          observerCandidates.push_back(
              {children[expressionOffset], ObserverResult::Value,
               "clocking_source", unit.id, unit.hierarchy, sampled});
          expressionOffset += sourceCount;
        }
        if (iffCount) {
          observerCandidates.push_back(
              {children[expressionOffset], ObserverResult::Value,
               "clocking_primary", unit.id, unit.hierarchy});
          observerCandidates.push_back({children[expressionOffset + 1],
                                        ObserverResult::Truth, "clocking_iff",
                                        unit.id, unit.hierarchy});
        }
        return;
      }
      if (auto cycle = dyn_cast<semantic::SVCycleDelayControlOp>(nested)) {
        if (!cycle->hasAttr(clockingEventHasIffAttrName))
          return;
        SmallVector<Operation *> children = getChildren(cycle);
        if (children.size() != 3) {
          emitError(getSemanticLocation(cycle))
              << "cycle delay with iff has no frozen clock and condition "
                 "expressions";
          invalid = true;
          return;
        }
        observerCandidates.push_back({children[1], ObserverResult::Value,
                                      "clocking_primary", unit.id,
                                      unit.hierarchy});
        observerCandidates.push_back({children[2], ObserverResult::Truth,
                                      "clocking_iff", unit.id, unit.hierarchy});
        return;
      }
      if (auto call = dyn_cast<semantic::SVCallExpressionOp>(nested);
          call && call.getIsSystemCall()) {
        StringRef name = call.getCalleeName();
        bool fileMonitor = name == "$fmonitor" || name == "$fmonitorb" ||
                           name == "$fmonitoro" || name == "$fmonitorh";
        bool monitor = fileMonitor || name == "$monitor" ||
                       name == "$monitorb" || name == "$monitoro" ||
                       name == "$monitorh";
        if (monitor) {
          SmallVector<Operation *> arguments = getChildren(call);
          SmallVector<Operation *> observedArguments;
          SmallVector<Operation *> classArguments;
          // The arguments whose value is no scalar, such as a string. Their
          // observers compare with the value that was displayed.
          SmallVector<Operation *> differingArguments;
          SmallVector<Operation *> strengthArguments;
          // IEEE 1800-2023 21.2.3: the end of a time step evaluates all the
          // arguments once, and the display shows these values. Without a call
          // or an assignment among them, it can read the variables again.
          bool keepsValues = llvm::any_of(
              ArrayRef(arguments).drop_front(fileMonitor), mayHaveEffect);
          auto refuse = [&](Operation *argument) {
            emitError(getSemanticLocation(argument))
                << "'" << name << "' does not support an argument of this type";
            invalid = true;
          };
          // What the literal format before an argument prints it with.
          SmallVector<char> conversions;
          size_t conversion = 0;
          for (Operation *argument :
               ArrayRef(arguments).drop_front(fileMonitor ? 1 : 0)) {
            char specifier = conversion < conversions.size()
                                 ? conversions[conversion++]
                                 : '\0';
            if (auto format = getOutputLiteral(argument);
                format && !specifier) {
              conversions.clear();
              conversion = 0;
              (void)parseOutputConversions(format.getConstantValue(),
                                           conversions);
              continue;
            }
            if (isa<semantic::SVEmptyArgumentExpressionOp>(argument))
              continue;
            // An explicit cast (6.24.1) makes an expression of a bare
            // time function, so the exception in 21.2.3 no longer applies.
            bool explicitCast = false;
            Operation *spelling = argument;
            while (isa<semantic::SVConversionExpressionOp>(spelling)) {
              auto implicit = spelling->getAttrOfType<BoolAttr>("is_implicit");
              explicitCast |= !implicit || !implicit.getValue();
              SmallVector<Operation *> converted = getChildren(spelling);
              if (converted.size() != 1)
                break;
              spelling = converted.front();
            }
            if (isa<semantic::SVStringLiteralOp, semantic::SVIntegerLiteralOp,
                    semantic::SVUnbasedUnsizedIntegerLiteralOp,
                    semantic::SVRealLiteralOp, semantic::SVTimeLiteralOp,
                    semantic::SVNullLiteralOp>(spelling) ||
                sim::has<sim::metadata::ConstantValue>(spelling))
              continue;
            if (auto system = dyn_cast<semantic::SVCallExpressionOp>(spelling);
                !explicitCast && system && system.getIsSystemCall() &&
                (system.getCalleeName() == "$time" ||
                 system.getCalleeName() == "$stime" ||
                 system.getCalleeName() == "$realtime"))
              continue;
            FailureOr<Type> normalized = queryNormalizedSemanticType(argument);
            if (failed(normalized)) {
              refuse(argument);
              return;
            }
            // The strength of a net can change while its value stays (IEEE
            // 1800-2023 21.2.1.4), so the text of %v is what is compared.
            if (specifier == 'v' &&
                (keepsValues || !valueDeterminesStrength(argument))) {
              strengthArguments.push_back(argument);
              differingArguments.push_back(argument);
              continue;
            }
            if (isa<sim::ClassHandleType>(*normalized))
              classArguments.push_back(argument);
            else if (!isa<FloatType>(*normalized) &&
                     !sim::getPackedScalarType(*normalized)) {
              if (Type bits = getComparedBitsType(*normalized)) {
                sim::set<sim::metadata::ObserverCoercedType>(
                    argument, TypeAttr::get(bits));
                observedArguments.push_back(argument);
                continue;
              }
              if (!comparesWithDisplayed(*normalized)) {
                refuse(argument);
                return;
              }
              differingArguments.push_back(argument);
              continue;
            }
            observedArguments.push_back(argument);
          }
          keepsValues |= !strengthArguments.empty();
          for (Operation *argument : classArguments)
            sim::set<sim::metadata::ObserverCoercedType>(
                argument,
                TypeAttr::get(IntegerType::get(module.getContext(), 64)));
          for (Operation *argument : strengthArguments)
            sim::set<sim::metadata::ObserverCoercedType>(
                argument,
                TypeAttr::get(sim::StringType::get(module.getContext())));
          for (Operation *argument : observedArguments)
            observerCandidates.push_back({argument, ObserverResult::Value,
                                          "monitor", unit.id, unit.hierarchy});
          for (Operation *argument : differingArguments)
            observerCandidates.push_back({argument, ObserverResult::Differs,
                                          "monitor", unit.id, unit.hierarchy});
          if (keepsValues)
            for (Operation *argument : llvm::concat<Operation *>(
                     observedArguments, differingArguments))
              sim::mark<sim::metadata::ObserverKeepsValue>(argument);
        }
        if (isSampledFn(name)) {
          SmallVector<Operation *> args = getChildren(call);
          if (!args.empty() && name != "$sampled") {
            bool postponedProperty = readsPostponedEventProperty(args.front());
            if ((!isGlobalSampledFunction(name) ||
                 (postponedProperty && isGlobalPastSampledFunction(name))) &&
                needsTickEvaluation(args.front())) {
              if (readsOnlyStatics(args.front()) &&
                  (!isAssertionPredicate(call) || postponedProperty)) {
                observerCandidates.push_back(
                    {args.front(), ObserverResult::Value, "sampled_expression",
                     unit.id, unit.hierarchy, /*sampled=*/true});
              } else if (postponedProperty) {
                args.front()->walk([&](semantic::SVCallExpressionOp sub) {
                  if (isPostponedEventProperty(sub) && readsOnlyStatics(sub))
                    observerCandidates.push_back(
                        {sub, ObserverResult::Value, "sampled_expression",
                         unit.id, unit.hierarchy, /*sampled=*/true});
                });
              }
            }
          }
          if (!args.empty())
            outlineSampledDynamic(args.front(), unit.id, unit.hierarchy,
                                  /*requireStaticOnly=*/true);
        }
        if (name == "$past") {
          SmallVector<Operation *> args = getChildren(call);
          uint64_t argCount = call.getArgumentCount();
          if (argCount >= 3 && args.size() >= 3 &&
              !isa<semantic::SVEmptyArgumentExpressionOp>(args[2])) {
            Operation *gate = args[2];
            bool usesAssertionLocal =
                gate->walk([&](semantic::SVNamedValueExpressionOp named) {
                      auto ref = named.getReferencedSymbolAttr();
                      if (!ref)
                        return WalkResult::advance();
                      auto it = semanticSymbols.find(ref.getLeafReference());
                      if (it != semanticSymbols.end() &&
                          isa<semantic::SVLocalAssertionVarSymbolOp,
                              semantic::SVAssertionPortSymbolOp>(it->second))
                        return WalkResult::interrupt();
                      return WalkResult::advance();
                    })
                    .wasInterrupted();
            if (!usesAssertionLocal)
              observerCandidates.push_back({gate, ObserverResult::Truth,
                                            "past_gate", unit.id,
                                            unit.hierarchy});
          }
        }
      }
      auto event = dyn_cast<semantic::SVSignalEventControlOp>(nested);
      if (!event)
        return;
      SmallVector<Operation *> children = getChildren(event);
      if (children.empty())
        return;
      if (auto instance = dyn_cast<semantic::SVAssertionInstanceExpressionOp>(
              children.front()))
        if (auto type = instance->getAttrOfType<TypeAttr>("semantic_type");
            type && isa<semantic::SequenceType>(type.getValue()))
          return;
      // A clocking-block event is lowered directly to its selected clock
      // descriptor. Its void-typed surface expression is therefore never a
      // value observer. A monitored event with an additional iff only needs
      // an observer for that additional condition; lowering supplies the
      // event-primary evaluator over the selected descriptor.
      if (children.front()->hasAttr("virtual_interface_clocking_block_event") ||
          denotesClockingEvent(children.front())) {
        bool monitoredClockingEvent =
            children.front()->hasAttr(clockingEventMonitorRequiredAttrName) ||
            children.front()->hasAttr(clockingEventListAttrName) ||
            children.front()->hasAttr(
                "virtual_interface_clock_event_monitor") ||
            children.front()->hasAttr("virtual_interface_clock_event_list");
        // $global_clock names the event of its clocking block (14.14), so that
        // its condition is evaluated as that of any other event.
        auto call = dyn_cast<semantic::SVCallExpressionOp>(children.front());
        bool globalClock = call && call.getCalleeName() == "$global_clock";
        if ((monitoredClockingEvent || globalClock) && event.getHasIff()) {
          if (children.size() != 2) {
            emitError(getSemanticLocation(event))
                << "clocking-block event with iff has no condition";
            invalid = true;
            return;
          }
          observerCandidates.push_back({children[1], ObserverResult::Truth,
                                        "clocking_event_iff", unit.id,
                                        unit.hierarchy});
          return;
        }
        bool virtualClockingIff =
            children.front()->hasAttr("virtual_interface_clock_event_has_iff");
        bool staticClockingIff =
            children.front()->hasAttr(clockingEventHasIffAttrName);
        if (virtualClockingIff || staticClockingIff) {
          SmallVector<Operation *> clockingChildren =
              getChildren(children.front());
          size_t expressionOffset = virtualClockingIff ? 1 : 0;
          if (clockingChildren.size() != expressionOffset + 2) {
            emitError(getSemanticLocation(children.front()))
                << "clocking-block event with iff has no frozen clock and "
                   "condition expressions";
            invalid = true;
            return;
          }
          observerCandidates.push_back(
              {clockingChildren[expressionOffset], ObserverResult::Value,
               "clocking_primary", unit.id, unit.hierarchy});
          observerCandidates.push_back({clockingChildren[expressionOffset + 1],
                                        ObserverResult::Truth, "clocking_iff",
                                        unit.id, unit.hierarchy});
        }
        return;
      }
      ObserverResult primaryResult = ObserverResult::Value;
      FailureOr<Type> primaryType =
          children.front()->hasAttr("virtual_interface_clocking_block_event")
              ? FailureOr<Type>(sim::LogicType::get(module.getContext(), 1))
              : queryNormalizedSemanticType(children.front());
      // Direct string variables already publish a signal occurrence only
      // when their contents change.  Subscribe to that descriptor instead of
      // outlining a value observer: string handles are not value identity,
      // and retaining a previous heap string in every waiter would add both
      // scheduler work and lifetime traffic to this common exact case.
      // In an event list another member may need an observer, and then every
      // member has one.
      if (!event.getHasIff() &&
          event.getEdgeKind() == semantic::EdgeKind::Change &&
          succeeded(primaryType) && isa<sim::StringType>(*primaryType) &&
          isa<semantic::SVNamedValueExpressionOp,
              semantic::SVHierarchicalValueExpressionOp>(children.front()) &&
          isAddressableTimingExpression(children.front()) &&
          !isa<semantic::SVEventListControlOp>(event->getParentOp()) &&
          !readsThroughDynamicHandle(children.front()))
        return;
      if (succeeded(primaryType) && isa<sim::EventType>(*primaryType))
        primaryResult = ObserverResult::Event;
      else if (succeeded(primaryType) &&
               isa<sim::ClassHandleType>(*primaryType))
        // Event expressions compare class-handle identity, not object
        // contents. Observers operate on packed values, so carry the stable
        // non-address object ID across their comparison boundary.
        sim::set<sim::metadata::ObserverCoercedType>(
            children.front(),
            TypeAttr::get(IntegerType::get(module.getContext(), 64)));
      else if (succeeded(primaryType) && isa<sim::StringType>(*primaryType))
        // A string is no packed value: compare it with the one that the wait
        // starts from. With an iff condition a change may leave the process
        // waiting, and the next one is a change from another value.
        primaryResult =
            event.getHasIff() ? ObserverResult::Flips : ObserverResult::Differs;
      observerCandidates.push_back({children.front(), primaryResult, "primary",
                                    unit.id, unit.hierarchy});
      if (event.getHasIff() && children.size() == 2)
        observerCandidates.push_back({children[1], ObserverResult::Truth, "iff",
                                      unit.id, unit.hierarchy});
    };
    unit.source->walk<WalkOrder::PreOrder>(collectObservers);
    // The productions of a randsequence are declared beside the statement (IEEE
    // 1800-2023 18.17), which runs their code blocks.
    llvm::SetVector<Operation *> productions;
    unit.source->walk([&](semantic::SVRandSequenceStatementOp statement) {
      for (Operation *production :
           getRandSequenceProductions(statement, semanticSymbols))
        if (!unit.source->isAncestor(production))
          productions.insert(production);
    });
    for (Operation *production : productions)
      production->walk<WalkOrder::PreOrder>(collectObservers);
  }

  // A covergroup declaration is not itself an executable code unit, but its
  // automatic sampling event has the same computed-expression semantics as a
  // procedural event control. Outline the primary and iff expressions here so
  // the detached sampler can bind the ordinary observer ABI after the group is
  // constructed. For an embedded group, capture analysis adds the owning
  // object as the observer's explicit `this` argument.
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    if (!covergroup.getHasCoverageEvent() ||
        covergroup.getCoverageEventKind() !=
            semantic::SVCoverageEventKind::Clocking)
      return;
    std::string hierarchy = getHierarchyName(covergroup).str();
    uint64_t parentID =
        stableCodeUnitID((Twine(hierarchy) + ".$coverage_event").str());
    SmallVector<semantic::SVSignalEventControlOp> events;
    for (Operation *child : getChildren(covergroup)) {
      if (auto event = dyn_cast<semantic::SVSignalEventControlOp>(child)) {
        events.push_back(event);
        break;
      }
      if (auto list = dyn_cast<semantic::SVEventListControlOp>(child)) {
        for (Operation *member : getChildren(list))
          if (auto event = dyn_cast<semantic::SVSignalEventControlOp>(member))
            events.push_back(event);
        break;
      }
    }
    for (semantic::SVSignalEventControlOp event : events) {
      SmallVector<Operation *> children = getChildren(event);
      if (children.empty())
        continue;
      // Named-event primaries are bound directly from their event handle at
      // covergroup construction (IEEE 1800-2023 19.3, 15.5.5.1).
      FailureOr<Type> primaryType =
          queryNormalizedSemanticType(children.front());
      if (!succeeded(primaryType) || !isa<sim::EventType>(*primaryType))
        observerCandidates.push_back({children.front(), ObserverResult::Value,
                                      "coverage_event_primary", parentID,
                                      hierarchy});
      if (event.getHasIff() && children.size() == 2)
        observerCandidates.push_back({children[1], ObserverResult::Truth,
                                      "coverage_event_iff", parentID,
                                      hierarchy});
    }
  });

  // System timing checks are static actors rather than procedural expression
  // owners. Outline only a computed Clause 31.7 operand; direct handles keep
  // the compact clock-wait predicate path and its ordinary AOT fanout.
  semanticRoot->walk([&](semantic::SVSystemTimingCheckSymbolOp check) {
    if (!sim::has<sim::metadata::BasicTimingCheck>(check))
      return;
    auto conditionChildren = check->getAttrOfType<DenseI64ArrayAttr>(
        "timing_check_arg_condition_children");
    auto predicates = check->getAttrOfType<DenseI32ArrayAttr>(
        "timing_check_arg_condition_predicates");
    if (!conditionChildren)
      return;
    SmallVector<Operation *> roots = getChildren(check);
    for (auto [index, child] :
         llvm::enumerate(conditionChildren.asArrayRef())) {
      if (child < 0 || static_cast<size_t>(child) >= roots.size())
        continue;
      int32_t predicate = predicates ? predicates[index] : 0;
      Operation *operand = getTimingConditionOperand(roots[child], predicate);
      if (!operand) {
        emitError(getSemanticLocation(roots[child]))
            << "timing-check condition has no normalized operand";
        invalid = true;
        continue;
      }
      SmallVector<StringRef, 2> sources;
      operand->walk([&](semantic::SVNamedValueExpressionOp named) {
        StringRef path = named.getReferencedPath();
        if (!llvm::is_contained(sources, path))
          sources.push_back(path);
      });
      if (sources.size() > 1) {
        emitError(getSemanticLocation(operand))
            << "IEEE 1800-2017 31.7 timing-check condition must use at most "
               "one packed signal; combine multiple conditioning signals "
               "outside the specify block";
        invalid = true;
        continue;
      }
      if (isAddressableTimingExpression(operand))
        continue;
      FailureOr<Type> normalized = queryNormalizedSemanticType(operand);
      Type scalar = succeeded(normalized)
                        ? sim::getPackedScalarType(*normalized)
                        : Type{};
      if (!scalar) {
        emitError(getSemanticLocation(operand))
            << "timing-check condition operand is not packed";
        invalid = true;
        continue;
      }
      Type resultType = isa<sim::LogicType>(scalar)
                            ? Type(sim::LogicType::get(context, 1))
                            : Type(IntegerType::get(context, 1));
      sim::set<sim::metadata::ObserverCoercedType>(operand,
                                                   TypeAttr::get(resultType));
      uint64_t nodeID = check.getNodeId();
      std::string hierarchy =
          (getHierarchyName(check) + ".$timing_condition." + Twine(index))
              .str();
      observerCandidates.push_back({operand, ObserverResult::Value,
                                    "timing_condition", nodeID,
                                    std::move(hierarchy)});
    }
  });

  // A specify condition is not part of an executable driver actor in the
  // semantic tree, but it is evaluated synchronously when that path's source
  // changes. Outline it with the same compact truth-evaluator ABI used by
  // event iff expressions. ifnone paths intentionally have no evaluator.
  semanticRoot->walk([&](semantic::SVTimingPathSymbolOp path) {
    if (!path->hasAttr("talos.simple_timing_path") ||
        !path->hasAttr("timing_condition"))
      return;
    auto operands = getSpecifyPathOperands(path);
    if (!operands || !operands->condition) {
      emitError(getSemanticLocation(path))
          << "conditional specify path has no unique frozen condition";
      invalid = true;
      return;
    }
    uint64_t nodeID = path.getNodeId();
    std::string hierarchy =
        (getHierarchyName(path) + ".$timing_path." + Twine(nodeID)).str();
    observerCandidates.push_back({operands->condition, ObserverResult::Truth,
                                  "specify_condition", nodeID,
                                  std::move(hierarchy)});
  });

  semanticRoot->walk([&](semantic::SVNetSymbolOp net) {
    if (isCompileTimeOnlyInstanceMember(net))
      return;
    if (Operation *delay = getRuntimeNetDelay(net))
      observerCandidates.push_back({delay, ObserverResult::NetDelay,
                                    "net_delay", net.getNodeId(),
                                    getHierarchyName(net).str()});
  });

  // A directed channel transfers source strength during net resolution.
  // Its data can change independently of its control (28.7, 28.9, 28.16).
  for (PreparedUnit &unit : result.units) {
    if (!sim::has<sim::metadata::MosTopologyIds>(unit.source))
      continue;
    if (auto *delay = getRuntimePropagationDelay(unit.source)) {
      unit.mosDelaySource =
          directMosDelay(delay, result, semanticSymbols, descriptors);
      if (!unit.mosDelaySource)
        observerCandidates.push_back({delay, ObserverResult::NetDelay,
                                      "mos_delay", unit.id, unit.hierarchy});
    }
  }

  llvm::DenseSet<Operation *> outlinedObservers;
  for (ObserverCandidate &candidate : observerCandidates) {
    if (!outlinedObservers.insert(candidate.expression).second)
      continue;
    auto nodeID = candidate.expression->getAttrOfType<IntegerAttr>("node_id");
    if (!nodeID) {
      candidate.expression->emitError(
          "timing observer expression is missing node_id");
      invalid = true;
      continue;
    }
    uint64_t ordinal = nodeID.getValue().getZExtValue();
    std::string hierarchy = (Twine(candidate.parentHierarchy) + ".$observer." +
                             Twine(ordinal) + "." + candidate.label)
                                .str();
    uint64_t id = stableCodeUnitID(hierarchy);
    auto [collision, inserted] =
        codeUnitIDs.try_emplace(id, candidate.expression);
    if (!inserted) {
      emitError(getSemanticLocation(candidate.expression))
          << "stable observer code-unit ID collision for '" << hierarchy << "'";
      emitRemark(getSemanticLocation(collision->second))
          << "colliding code unit is here";
      invalid = true;
      continue;
    }
    std::string symbol =
        llvm::formatv("observer_{0}_{1}", candidate.parentID, ordinal).str();
    sim::set<sim::metadata::Observer>(candidate.expression,
                                      FlatSymbolRefAttr::get(context, symbol));
    sim::set<sim::metadata::ObserverResult>(
        candidate.expression,
        builder.getI32IntegerAttr(static_cast<uint32_t>(candidate.result)));
    if (candidate.label == "primary" ||
        candidate.label == "coverage_event_primary")
      prepareClockingIndices(candidate.expression);
    if (candidate.label == "override_rhs")
      ::talos::schedule::set<::talos::schedule::Field::OverrideEvaluator>(
          candidate.expression, builder.getUnitAttr());
    if (candidate.label == "abort" || candidate.sampled)
      sim::mark<sim::metadata::SampledObserver>(candidate.expression);
    // A waiting process watches what these expressions read.
    static constexpr llvm::StringLiteral waitLabels[] = {"wait",
                                                         "monitor",
                                                         "primary",
                                                         "iff",
                                                         "past_gate",
                                                         "clocking_source",
                                                         "clocking_primary",
                                                         "clocking_iff",
                                                         "clocking_event_iff",
                                                         "sampled_dynamic"};
    if (llvm::is_contained(waitLabels, candidate.label))
      sim::mark<sim::metadata::ReportsManagedReads>(candidate.expression);
    result.units.push_back({candidate.expression,
                            id,
                            sim::EntryKind::Observer,
                            std::move(symbol),
                            std::move(hierarchy),
                            {},
                            candidate.result});
  }
  if (invalid)
    return failure();

  result.rootID = stableCodeUnitID("__talos_root");
  if (auto collision = codeUnitIDs.find(result.rootID);
      collision != codeUnitIDs.end()) {
    emitError(getSemanticLocation(collision->second))
        << "stable code-unit ID collides with the root initializer";
    return failure();
  }
  codeUnitIDs[result.rootID] = semanticRoot;

  // A nonblocking assignment or `->>` trigger with an event control acts in
  // a detached process once the control occurs (9.4.5, 15.5.1).
  auto assignDeferredEventCodeUnit = [&](Operation *owner, uint64_t nodeID,
                                         StringRef parentHierarchy) {
    std::string hierarchy =
        (Twine(parentHierarchy) + ".$nba_event." + Twine(nodeID)).str();
    uint64_t id = stableCodeUnitID(hierarchy);
    auto [collision, inserted] = codeUnitIDs.try_emplace(id, owner);
    if (!inserted) {
      emitError(getSemanticLocation(owner))
          << "stable deferred-NBA code-unit ID collision for '" << hierarchy
          << "'";
      emitRemark(getSemanticLocation(collision->second))
          << "colliding code unit is here";
      invalid = true;
      return;
    }
    sim::set<sim::metadata::NbaEventCodeUnitId>(
        owner, IntegerAttr::get(IntegerType::get(context, 64), id));
    sim::set<sim::metadata::NbaEventHierarchy>(
        owner, builder.getStringAttr(hierarchy));
  };
  std::function<void(Operation *, StringRef)> assignForkCodeUnits;
  assignForkCodeUnits = [&](Operation *operation, StringRef parentHierarchy) {
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(operation);
        assignment && assignment.getHasTimingControl() &&
        assignment.getAssignmentKind() ==
            semantic::SVAssignmentKind::Nonblocking) {
      SmallVector<Operation *> children = getChildren(assignment);
      if (children.size() == 3 &&
          !isa<semantic::SVDelayControlOp>(children.front()))
        assignDeferredEventCodeUnit(assignment, assignment.getNodeId(),
                                    parentHierarchy);
    }
    if (auto trigger = dyn_cast<semantic::SVEventTriggerStatementOp>(operation);
        trigger && trigger.getHasTimingControl() &&
        trigger.getIsNonblocking()) {
      SmallVector<Operation *> children = getChildren(trigger);
      if (children.size() == 2 && !isa<semantic::SVDelayControlOp>(children[1]))
        assignDeferredEventCodeUnit(trigger, trigger.getNodeId(),
                                    parentHierarchy);
    }
    if (auto fork = dyn_cast<semantic::SVBlockStatementOp>(operation);
        fork &&
        fork.getBlockKind() != semantic::SVStatementBlockKind::Sequential) {
      SmallVector<Operation *> branches = getChildren(fork);
      if (branches.size() == 1 &&
          isa<semantic::SVStatementListOp>(branches.front()))
        branches = getChildren(branches.front());
      while (!branches.empty() &&
             isa<semantic::SVVariableDeclStatementOp>(branches.front()))
        branches.erase(branches.begin());
      auto nodeID = fork->getAttrOfType<IntegerAttr>("node_id");
      for (auto [index, branch] : llvm::enumerate(branches)) {
        std::string hierarchy =
            (Twine(parentHierarchy) + ".$fork." +
             Twine(nodeID.getValue().getZExtValue()) + "." + Twine(index))
                .str();
        uint64_t id = stableCodeUnitID(hierarchy);
        auto [collision, inserted] = codeUnitIDs.try_emplace(id, branch);
        if (!inserted) {
          emitError(getSemanticLocation(branch))
              << "stable fork code-unit ID collision for '" << hierarchy << "'";
          emitRemark(getSemanticLocation(collision->second))
              << "colliding code unit is here";
          invalid = true;
          continue;
        }
        sim::set<sim::metadata::ForkCodeUnitId>(
            branch, IntegerAttr::get(IntegerType::get(context, 64), id));
        assignForkCodeUnits(branch, hierarchy);
      }
      return;
    }
    // The productions of a randsequence are declared beside the statement (IEEE
    // 1800-2023 18.17), which runs their code blocks.
    if (auto statement =
            dyn_cast<semantic::SVRandSequenceStatementOp>(operation))
      for (Operation *production :
           getRandSequenceProductions(statement, semanticSymbols))
        for (Operation *child : getChildren(production))
          assignForkCodeUnits(child, parentHierarchy);
    // In a task or function they are also children of a scope walked here.
    for (Operation *child : getChildren(operation))
      if (!isa<semantic::SVRandSeqProductionSymbolOp>(child))
        assignForkCodeUnits(child, parentHierarchy);
  };
  for (PreparedUnit &unit : result.units) {
    assignForkCodeUnits(unit.source, unit.hierarchy);
    // A delayed continuous assignment of a value that the runtime can't keep
    // as bits makes the update in a detached process, too (10.3.3).
    if (!isa<semantic::SVContinuousAssignSymbolOp>(unit.source))
      continue;
    auto delays = unit.source->getAttrOfType<DenseI64ArrayAttr>("delay_fs");
    if (!getRuntimePropagationDelay(unit.source) &&
        (!delays || llvm::all_of(delays.asArrayRef(),
                                 [](int64_t delay) { return delay == 0; })))
      continue;
    for (Operation *child : getChildren(unit.source))
      if (auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(child))
        if (Operation *target = getChildren(assignment).front();
            isa<semantic::SVStreamingConcatenationExpressionOp>(target) ||
            writesHandleStorage(target))
          assignDeferredEventCodeUnit(assignment, assignment.getNodeId(),
                                      unit.hierarchy);
  }
  if (invalid)
    return failure();

  sim::SimCodeUnitDeclOp::create(
      builder, module.getLoc(), result.rootID, uint64_t{0},
      sim::EntryKind::RootInitializer, builder.getStringAttr("__talos_root"),
      builder.getStringAttr("root initializer"), builder.getUnitAttr());
  std::set<std::pair<uint64_t, uint64_t>> reflectedPorts;
  if (powerIntent)
    sim::forEachDesignOp(module, [&](sim::SimPortDeclOp port) {
      reflectedPorts.emplace(port.getScopeId(), port.getOrdinal());
    });
  for (PreparedUnit &unit : result.units) {
    auto declaration = sim::SimCodeUnitDeclOp::create(
        builder, getSemanticLocation(unit.source), unit.id,
        scopes.lookup(unit.source), unit.entryKind,
        builder.getStringAttr(unit.hierarchy),
        builder.getStringAttr(getDebugName(unit.source)),
        (isa<semantic::SVPortConnectionOp, semantic::SVVariableSymbolOp,
             semantic::SVClassPropertySymbolOp>(unit.source) ||
         !sim::isVPIVisibleEntryKind(unit.entryKind))
            ? builder.getUnitAttr()
            : UnitAttr{});
    result.declarations[unit.source] = declaration;
    if (powerIntent)
      if (auto connection =
              dyn_cast<semantic::SVPortConnectionOp>(unit.source)) {
        std::optional<uint64_t> childScope;
        for (Operation *member : getChildren(connection->getParentOp()))
          if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(member)) {
            if (auto found = scopes.ids.find(body); found != scopes.ids.end())
              childScope = found->second;
            break;
          }
        if (!childScope) {
          connection.emitError(
              "UPF port binding requires its declared child scope");
          return failure();
        }
        upf::UPFPortBindingOp::create(
            builder, getSemanticLocation(connection), *childScope,
            connection.getFormalOrdinal(), unit.id,
            !reflectedPorts.count(
                {*childScope, connection.getFormalOrdinal()}));
      }
    if (powerIntent && isa<semantic::SVProceduralBlockSymbolOp>(unit.source)) {
      auto body =
          getNamedProcessBody<semantic::SVTimedStatementOp,
                              semantic::SVBlockStatementOp>(unit.source);
      if (body) {
        auto block =
            processSymbols.lookupSymbolIn<semantic::SVStatementBlockSymbolOp>(
                module, body.getBlockSymbolAttr());
        if (!block ||
            getHierarchyName(block) != body.getBlockPathAttr().getValue()) {
          body.emitError("named process body has inconsistent symbol and path");
          return failure();
        }
        declaration.setSourceProcessAttr(body.getBlockPathAttr());
      }
    }
    // Preserve the original connection computation in the immutable inventory:
    // later port projection can inline it into consumers and erase its actor.
    // IEEE 1801-2018 6.20/9.5.3 assign this inferred logic to the parent scope.
    auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit.source);
    if (!powerIntent || !connection ||
        connection.getDirection() != semantic::SVArgumentDirection::In)
      continue;
    Operation *actual = getSingleRegionRoot(connection.getActual());
    // Parameter names are syntactically addressable too, but a constant
    // connection still represents a powered tie value and must restore.
    if (connection.getActualIsConstant() ||
        connection.getProvenance() == semantic::SVPortConnectionKind::Default ||
        (actual && !isAddressableTimingExpression(actual)))
      sim::mark<sim::metadata::ComputedPortInput>(declaration);
  }
  return result;
}

} // namespace talos::simlowering
